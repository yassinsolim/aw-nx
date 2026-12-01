// The rest of what the runtime needs from Horizon: the start, the end, the
// applet's messages, the window and the network.
#include "horizon.h"
#include "home.h"
#include "../log.h"
#include "../run.h"
#include "../online/service.h"

#include <switch.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <vector>

namespace
{
    std::atomic<bool> g_running{ true };
    std::atomic<bool> g_focus{ true };
    bool g_sockets = false;
    bool g_nifm = false;

    // Where the game's files, its switches and its logs are kept.
    const char* Home() { return home::At(""); }
    // The title the launcher is to start next (horizon::HandOver).
    const char* NextTitleFile() { return home::At("next.txt"); }

    // mw2::Run runs the title's main thread on the thread that calls it, and
    // the recompiled code keeps its frames on the host stack: a Linux main
    // thread has 8 MB, and the first thread Horizon gives a program far less.
    constexpr size_t kGuestStack = 32u << 20;

    struct RunArguments
    {
        int argc;
        char** argv;
        int result;
    };

    void* RunGuest(void* raw)
    {
        auto* run = static_cast<RunArguments*>(raw);
        run->result = mw2::Run(run->argc, run->argv);
        return nullptr;
    }

    // The clocks the game runs at. An application gets 1020 MHz of CPU and, in
    // the hand, 307.2 to 460.8 MHz of GPU: the recompiled title's main and
    // render threads are each a core's work, and the menus alone came to 36
    // frames a second. The stock rates are the highest of the console's own
    // tables -- the CPU's boost rate, the GPU's 921.6 MHz (768 is its docked
    // one) -- and a multiplayer match ran 56 fps on them. The overclocked ones
    // are Horizon-OC's CPU and GPU defaults for every Mariko console (V2,
    // Lite, OLED), a tenth more frames at full quality; without its loader
    // they land on the stock ones, so they are the default. The memory stays
    // at 1600 MHz (see HocTopMemoryHz). The system's are put back at exit.
    struct Clock
    {
        PcvModuleId module;
        u32 hocModule;          // hoc-clk's SysClkModule
        const char* name;
        const char* setting;
        u32 stock, overclock;   // MHz, unless the setting says otherwise
        ClkrstSession session{};
        u32 before = 0, wanted = 0, seen = 0;
        bool open = false;
    };
    Clock g_clocks[] = {
        { PcvModuleId_CpuBus, 0, "CPU", "MW2_CPU_MHZ", 1785, 1963 },
        { PcvModuleId_GPU, 1, "GPU", "MW2_GPU_MHZ", 922, 1075 },
        { PcvModuleId_EMC, 2, "memory", "MW2_EMC_MHZ", 1600, 1600 },
    };
    std::atomic<bool> g_clocksSet{ false };
    u64 g_clockCheck = 0;
    bool g_overclock = true;

    u32 WantedMhz(const Clock& clock)
    {
        const char* text = std::getenv(clock.setting);
        const long mhz = text ? std::strtol(text, nullptr, 10) : 0;
        return mhz > 0 ? u32(mhz) : g_overclock ? clock.overclock : clock.stock;
    }

    // Horizon-OC's hoc-clk puts every clock it did not set itself back to
    // stock on its next tick, 300 ms on: set behind its back, the GPU spent
    // most of a match at 307.2 MHz (29 fps). Where it runs the game asks it
    // instead, with the temporary override its overlay uses, and clears that
    // at exit. Its own caps and thermal and power limits then apply.
    Service g_hoc{};
    bool g_hocOpen = false;
    constexpr u32 kHocSetOverride = 8;
    int g_hocChanges = 0;

    // A request for a service no one has registered waits until one does;
    // Atmosphère's sm answers whether it is there (65100).
    bool HasService(const char* name)
    {
        const SmServiceName encoded = smEncodeName(name);
        u8 has = 0;
        const Result rc = hosversionAtLeast(12, 0, 0)
                              ? tipcDispatchInOut(smGetServiceSessionTipc(), 65100, encoded, has)
                              : serviceDispatchInOut(smGetServiceSession(), 65100, encoded, has);
        return R_SUCCEEDED(rc) && has;
    }

    Result HocOverride(const Clock& clock, u32 hz)
    {
        const struct { u32 module, hz; } args{ clock.hocModule, hz };
        return serviceDispatchIn(&g_hoc, kHocSetOverride, args);
    }

    // The memory's highest rate, above 1600 MHz only with Horizon-OC's loader
    // overclocking it. On an OLED with it at 1866 (its default) the graphics
    // chip faulted (2520-0000, the Vulkan device lost) in three of four
    // full-quality matches -- one at 1600, which the loader moves into the
    // 1331.2 MHz table -- and in none of five with it at 1600, so the game
    // does not ask for it and says so when it is on.
    u32 HocTopMemoryHz()
    {
        constexpr u32 kHocGetFreqList = 11;
        u32 list[32]{}, count = 0;
        const struct { u32 module, maxCount; } args{ 2, 32 };
        SfDispatchParams params{};
        params.buffer_attrs.attr0 = SfBufferAttr_HipcAutoSelect | SfBufferAttr_Out;
        params.buffers[0] = { list, sizeof list };
        if (R_FAILED(serviceDispatchImpl(&g_hoc, kHocGetFreqList, &args, sizeof args, &count, sizeof count, params)))
            return 0;
        u32 top = 0;
        for (u32 i = 0; i < count && i < 32; i++) top = std::max(top, list[i]);
        return top;
    }

    // The console's warmth and charge, every MW2_POWER_LOG seconds (60; 0 never).
    bool g_ts = false, g_psm = false;
    TsSession g_soc{}, g_board{};
    u64 g_powerEvery = 0, g_powerLast = 0;

    void LogPower()
    {
        float soc = 0.f, board = 0.f;
        if (g_ts)
        {
            tsSessionGetTemperature(&g_soc, &soc);
            tsSessionGetTemperature(&g_board, &board);
        }
        u32 charge = 0;
        PsmChargerType charger = PsmChargerType_Unconnected;
        if (g_psm)
        {
            psmGetBatteryChargePercentage(&charge);
            psmGetChargerType(&charger);
        }
        char rates[96];
        int at = 0;
        for (Clock& clock : g_clocks)
        {
            u32 hz = 0;
            if (clock.open) clkrstGetClockRate(&clock.session, &hz);
            at += std::snprintf(rates + at, sizeof rates - size_t(at), "%s%s %.1f", at ? ", " : "", clock.name, hz / 1e6);
        }
        LOGI("power: SoC %.0f C, board %.0f C, battery %u%%, charger %s; %s MHz", soc, board, charge,
             charger == PsmChargerType_Unconnected ? "none" :
             charger == PsmChargerType_EnoughPower ? "enough power" : "low power", rates);
    }

    // What the system put back -- after sleep, or the console docked or
    // taken out -- is set again, at most once every two seconds. hoc-clk
    // keeps the override itself; what it does with it is only logged.
    void KeepClocks()
    {
        if (!g_clocksSet.load(std::memory_order_relaxed)) return;
        const u64 now = armGetSystemTick();
        if (g_powerEvery && now - g_powerLast >= g_powerEvery)
        {
            g_powerLast = now;
            LogPower();
        }
        if (now - g_clockCheck < armNsToTicks(2000000000ull)) return;
        g_clockCheck = now;
        for (Clock& clock : g_clocks)
        {
            u32 hz = 0;
            if (!clock.open || R_FAILED(clkrstGetClockRate(&clock.session, &hz))) continue;
            if (g_hocOpen)
            {
                if (hz != clock.seen && g_hocChanges < 40)
                {
                    LOGI("clocks: hoc-clk has the %s at %.1f MHz%s", clock.name, hz / 1e6,
                         ++g_hocChanges == 40 ? " (no more of these are logged)" : "");
                }
                clock.seen = hz;
            }
            else if (hz + 1000000 < clock.wanted)
            {
                clkrstSetClockRate(&clock.session, clock.wanted);
                LOGI("clocks: the system had the %s at %.1f MHz; %.1f again", clock.name, hz / 1e6,
                     clock.wanted / 1e6);
            }
        }
    }
}

void horizon::ApplyDefaults()
{
    mkdir(home::At("cache"), 0777);
    // Overwrite 0: a line in .env (settings::Load) is already set and wins.
    // The vertex shaders differ with the vertices' byte order and with where
    // they load their float constants from (below), and so do the driver's
    // pipelines made from them: each kind keeps a file of its own, so the
    // others' are not loaded with it. Playing the default kind removes the
    // files of the kinds before it -- the guest order's of 0.1.0 and the host
    // order's with its constants in the arena -- which are 60 to 250 MB of
    // the card a few matches in.
    const auto said = [](const char* name, const char* value) {
        const char* text = std::getenv(name);
        return text && std::strcmp(text, value) == 0;
    };
    const bool guestOrder = said("MW2_HOST_ORDER", "0") || said("MW2_NO_SHADOW", "0");
    const bool arenaConstants = said("MW2_VERTEX_UNIFORMS", "0");
    if (!std::getenv("MW2_PIPELINE_CACHE") && !guestOrder && !arenaConstants)
    {
        for (const char* old : { home::At("cache/pipeline.vkcache"), home::At("cache/pipeline.vkcache.index"),
                                 home::At("cache/pipeline-host.vkcache"),
                                 home::At("cache/pipeline-host.vkcache.index") })
            std::remove(old);
    }
    setenv("MW2_PIPELINE_CACHE", guestOrder ? home::At("cache/pipeline.vkcache")
                                 : arenaConstants ? home::At("cache/pipeline-host.vkcache")
                                                  : home::At("cache/pipeline-uniform.vkcache"), 0);
    setenv("MW2_SHADER_CACHE", home::At("cache/shaders.bin"), 0);
    // NVK compiles a pipeline in tens to hundreds of milliseconds on these
    // cores; at its first draw, a level's first frames stop for minutes.
    setenv("MW2_ASYNC_PIPELINES", "1", 0);
    // The graphics chip is the limit in a level: the title's depth of field,
    // glow, veil, chromatic aberration and distortion are 13% of its frame
    // (gpu/d3d_hooks.cpp). MW2_POST=full keeps them.
    setenv("MW2_POST", "light", 0);
    // The title's 2x and 4x surfaces at one sample, as on Android; every
    // figure in docs/switches.md was taken so. MW2_NO_MSAA=0 multisamples.
    setenv("MW2_NO_MSAA", "1", 0);
    // The 512 MB shadow of guest memory behind the frame arena was a sixth of
    // the heap, and a level ran out of the rest. Horizon has no page
    // protection to watch memory with; the recompiled stores mark the pages
    // they write instead (gpu/memory_watch.cpp, MW2_WATCH=0 stops it), which
    // keeps vertex copies and unchanged textures without the shadow. With no
    // shadow the copy exchanges the vertices' bytes and the shaders load them
    // as they lie: the campaign's opening went from 49.0 to 50.3 fps, the
    // graphics chip 1.3 ms and the renderer's thread 3.3 ms lighter.
    // MW2_HOST_ORDER=0 keeps them in the guest's order.
    setenv("MW2_NO_SHADOW", "1", 0);
    setenv("MW2_HOST_ORDER", "1", 0);
    // As on Android: the scene is drawn at 92 to 58% of its width as the
    // frame needs (MW2_SCENE_DYNAMIC follows this unless set), and the
    // governor turns the shadow map off and on. A multiplayer match at full
    // quality was 42 to 44 fps at the stock clocks, 50 so. The launcher's
    // Graphics setting writes MW2_ADAPTIVE=0 for the whole frame.
    setenv("MW2_ADAPTIVE", "1", 0);
    // With it, models change to their coarser meshes 4 times nearer
    // (model_detail.cpp); where the last mesh stops being drawn stays the
    // console's, so nothing disappears sooner. The campaign's opening went
    // from 44.7 to 49.5 fps on the same views, the graphics chip 2.5 ms and
    // the renderer's thread 3.7 ms lighter (fewer indices to convert); a
    // multiplayer match kept its rate and drew the scene larger. 2 gave 1.6 fps.
#ifdef MW2_SWITCH2
    // The Nintendo Switch 2: a fixed resolution, docked as well as in the
    // hand, with no dynamic resolution. Advanced Warfare's frame is the
    // console's 1280x720 (render_size.cpp: the title takes no other frame)
    // and the renderer draws it a whole number of times larger. By default
    // once: 720p in a 1280x720 window, which the system scales to the screen.
    // MW2_SCALE=2 (the launcher's Resolution) draws it twice as wide and tall
    // -- 2560x1440, the title's every pass -- and the presenter takes that down
    // to a 1920x1080 window (ScreenSize). The adaptive governor and the
    // dynamic scene are off whatever .env or the launcher says, and the scene
    // is the console's own share of the frame.
    setenv("MW2_ADAPTIVE", "0", 1);
    setenv("MW2_SCENE_DYNAMIC", "0", 1);
    unsetenv("MW2_SCENE");
    unsetenv("MW2_SCENE_SHARE");
    unsetenv("MW2_RENDER");
    setenv("MW2_SCALE", "1", 0);
    // The title draws its frame with no multisampling; MW2_FXAA=1 (the
    // launcher's Anti-aliasing) smooths its edges on the way to the window
    // (gpu/vulkan/sharpen.cpp). Off by default.
    // The Switch 1's clock tables and Horizon-OC are not this console's.
    setenv("MW2_CLOCKS", "0", 1);
    // Mesa's own disk cache of shaders (sdmc:/config/mesa/shader-cache) is
    // read whole as the device is made: 466 MB after a few sessions, which
    // with the pipeline cache's 300 MB was most of the black screen before
    // the first frame. The pipeline cache (MW2_PIPELINE_CACHE) holds the same
    // compiled shaders and NVK takes them from it, so Mesa's is not kept.
    setenv("MESA_SHADER_CACHE_DISABLE", "true", 0);
    {
        uint32_t width = 0, height = 0;
        horizon::ScreenSize(width, height);
        nwindowSetModeDimensions(nwindowGetDefault(), width, height, width, height);
    }
#endif
    if (std::strcmp(std::getenv("MW2_ADAPTIVE"), "0") != 0)
        setenv("MW2_LOD_BIAS", "4", 0);
#if !defined(AW_TITLE_MP)
    // .env is the multiplayer's as well (the launcher writes one for both);
    // the campaign plays with no network, as the Android app's does.
    for (const char* name : { "MW2_NETWORK", "MW2_SERVER", "MW2_SERVER_PASSWORD", "MW2_LIVE", "MW2_BOTS" })
        unsetenv(name);
#endif
    LOGI("switch: pipeline cache %s, shader cache %s, async pipelines %s, post effects %s, no MSAA %s, no shadow %s,"
         " host-order vertices %s, adaptive %s, detail bias %s",
         std::getenv("MW2_PIPELINE_CACHE"), std::getenv("MW2_SHADER_CACHE"), std::getenv("MW2_ASYNC_PIPELINES"),
         std::getenv("MW2_POST"), std::getenv("MW2_NO_MSAA"), std::getenv("MW2_NO_SHADOW"),
         std::getenv("MW2_HOST_ORDER"), std::getenv("MW2_ADAPTIVE"),
         std::getenv("MW2_LOD_BIAS") ? std::getenv("MW2_LOD_BIAS") : "1");
}

void horizon::SetClocks()
{
    // MW2_CLOCKS: unset or oc, the overclocked rates (the stock ones where
    // the console has no overclock); stock, the stock ones; 0, the system's.
    const char* setting = std::getenv("MW2_CLOCKS");
    if ((setting && setting[0] == '0') || g_clocksSet.load()) return;
    g_overclock = !(setting && std::strcmp(setting, "stock") == 0);
    if (R_FAILED(clkrstInitialize()))
    {
        LOGW("clocks: clkrst is not available; the system's clocks stay");
        return;
    }
    g_hocOpen = HasService("hoc:clk") && R_SUCCEEDED(smGetService(&g_hoc, "hoc:clk"));
    char line[200];
    int at = 0;
    for (Clock& clock : g_clocks)
    {
        if (R_FAILED(clkrstOpenSession(&clock.session, clock.module, 3))) continue;
        clock.open = true;
        clkrstGetClockRate(&clock.session, &clock.before);
        clock.wanted = WantedMhz(clock) * 1000000u;
        if (g_hocOpen)
            HocOverride(clock, clock.wanted);
        else
        {
            u32 now = 0;
            if (R_SUCCEEDED(clkrstSetClockRate(&clock.session, clock.wanted)))
                clkrstGetClockRate(&clock.session, &now);
            // A rate between two of the table's lands on one of them: that is what is kept.
            if (now) clock.wanted = now;
        }
    }
    // hoc-clk sets an override on its next tick.
    for (int wait = 0; g_hocOpen && wait < 30; ++wait)
    {
        bool landed = true;
        for (Clock& clock : g_clocks)
        {
            u32 hz = 0;
            if (clock.open && clock.before != clock.wanted && R_SUCCEEDED(clkrstGetClockRate(&clock.session, &hz)) &&
                hz == clock.before)
                landed = false;
        }
        if (landed) break;
        svcSleepThread(50000000);
    }
    for (Clock& clock : g_clocks)
    {
        if (!clock.open) continue;
        u32 now = 0;
        clkrstGetClockRate(&clock.session, &now);
        clock.seen = now;
        at += std::snprintf(line + at, sizeof line - size_t(at), "%s%s %.1f -> %.1f MHz", at ? ", " : "",
                            clock.name, clock.before / 1e6, now / 1e6);
    }
    g_clocksSet.store(true);
    g_clockCheck = armGetSystemTick();
    LOGI("clocks: %s (%s, %s rates%s)", line, Docked() ? "docked" : "handheld", g_overclock ? "overclocked" : "stock",
         g_hocOpen ? ", asked of Horizon-OC's hoc-clk" : "");
    if (g_hocOpen)
    {
        for (Clock& clock : g_clocks)
            if (clock.open && clock.seen + 1000000 < clock.wanted && clock.seen < clock.stock * 1000000u)
                LOGW("clocks: hoc-clk holds the %s at %.1f MHz, under the stock %u: its overlay's Uncapped"
                     " Clocks lifts its cap in the hand", clock.name, clock.seen / 1e6, clock.stock);
        if (const u32 top = HocTopMemoryHz(); top > 1600000000u)
            LOGW("clocks: Horizon-OC's loader overclocks the memory to %.1f MHz, and with that on the graphics chip"
                 " faulted mid-match (the Vulkan device lost) at any memory rate; mariko_emc_max_clock=1600000 in"
                 " sdmc:/config/horizon-oc/config.ini turns it off at the next boot", top / 1e6);
        else if (top)
            LOGI("clocks: Horizon-OC's memory overclock is off (its rates go to %.1f MHz)", top / 1e6);
    }
    g_psm = R_SUCCEEDED(psmInitialize());
    if (R_SUCCEEDED(tsInitialize()))
    {
        g_ts = R_SUCCEEDED(tsOpenSession(&g_soc, TsDeviceCode_LocationExternal));
        if (g_ts && R_FAILED(tsOpenSession(&g_board, TsDeviceCode_LocationInternal)))
        {
            tsSessionClose(&g_soc);
            g_ts = false;
        }
    }
    const char* every = std::getenv("MW2_POWER_LOG");
    const long seconds = every ? std::strtol(every, nullptr, 10) : 60;
    g_powerEvery = seconds > 0 ? armNsToTicks(u64(seconds) * 1000000000ull) : 0;
    g_powerLast = armGetSystemTick();
    LogPower();
}

void horizon::RestoreClocks()
{
    if (!g_clocksSet.exchange(false)) return;
    for (Clock& clock : g_clocks)
        if (clock.open)
        {
            if (g_hocOpen)
                HocOverride(clock, 0);
            else if (clock.before)
                clkrstSetClockRate(&clock.session, clock.before);
            clkrstCloseSession(&clock.session);
            clock.open = false;
        }
    if (g_hocOpen)
    {
        serviceClose(&g_hoc);
        g_hocOpen = false;
    }
    clkrstExit();
}

void horizon::Initialise(int, char**)
{
    // The LAN service's sockets. Without a network it still starts; a game
    // then finds no one.
    g_sockets = R_SUCCEEDED(socketInitializeDefault());
    g_nifm = R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
    // A game is not a menu left alone: no dimming, no sleeping, while it runs.
    appletSetMediaPlaybackState(true);
    // Closing from the HOME menu otherwise ends the process there and then,
    // the pipelines compiled since the last save lost with it. Held, the close
    // is an exit request (Pump), the caches are written on the way out, and
    // the system still ends the process itself 15 seconds on.
    if (appletGetAppletType() == AppletType_Application && R_FAILED(appletLockExit()))
        LOGW("the HOME menu's close cannot be held: what was compiled since the last save is lost with it");
}

void horizon::StartRecording()
{
    // The system keeps video of what an application draws only when asked:
    // the capture button's clips and SysDVR's stream both need it. The
    // recorder takes 96 MB, which MW2_NO_RECORDING=1 keeps for the game.
    static bool started = false;
    if (started) return;
    started = true;
    const char* noRecording = std::getenv("MW2_NO_RECORDING");
    if (noRecording && noRecording[0] == '1') return;
    const Result rc = appletInitializeGamePlayRecording();
    if (R_SUCCEEDED(rc)) appletSetGamePlayRecordingState(true);
    LOGI("recording: %s (result %08X)", R_SUCCEEDED(rc) ? "the system may capture video" : "unavailable", unsigned(rc));
}

void horizon::Shutdown()
{
    appletSetMediaPlaybackState(false);
    if (g_nifm) nifmExit();
    if (g_sockets) socketExit();
}

bool horizon::Pump()
{
    if (!appletMainLoop()) g_running.store(false, std::memory_order_relaxed);
    g_focus.store(appletGetFocusState() == AppletFocusState_InFocus, std::memory_order_relaxed);
    KeepClocks();
    return g_running.load(std::memory_order_relaxed);
}

bool horizon::Running() { return g_running.load(std::memory_order_relaxed); }
bool horizon::InFocus() { return g_focus.load(std::memory_order_relaxed); }

void* horizon::Window() { return nwindowGetDefault(); }

// The Switch: 720p docked as well as in the hand: the dock scales it to the
// television, and the GPU has nothing to spare for 1080p. The Switch 2:
// 1080p in both (ApplyDefaults sets the window's size for each mode).
void horizon::ScreenSize(uint32_t& width, uint32_t& height)
{
#ifdef MW2_SWITCH2
    // 720p by default, 1080p for the frame drawn at 2x (ApplyDefaults).
    const char* scale = std::getenv("MW2_SCALE");
    const bool large = scale && std::atoi(scale) >= 2;
    width = large ? 1920 : 1280;
    height = large ? 1080 : 720;
#else
    width = 1280;
    height = 720;
#endif
}

bool horizon::Docked() { return appletGetOperationMode() == AppletOperationMode_Console; }

bool horizon::NetworkAddress(uint32_t& address, uint32_t& netmask)
{
    if (!g_nifm) return false;
    u32 current = 0, mask = 0, gateway = 0, dns1 = 0, dns2 = 0;
    if (R_FAILED(nifmGetCurrentIpConfigInfo(&current, &mask, &gateway, &dns1, &dns2)) || !current) return false;
    address = ntohl(current);
    netmask = ntohl(mask);
    return true;
}

uint64_t horizon::ThreadCpuNanoseconds()
{
    // Sub-id -1: the thread's time summed over every core.
    u64 ticks = 0;
    if (R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, UINT64_MAX))) return 0;
    return armTicksToNs(ticks);
}

void horizon::RestartProgram()
{
    // Under hbloader the application is another title's, taken over: started
    // again, it would be that game rather than this program.
    if (!envIsNso() || appletGetAppletType() != AppletType_Application) return;
    std::fflush(nullptr);
    const Result rc = appletRestartProgram(nullptr, 0);
    LOGW("the application could not be restarted (result %08X)", unsigned(rc));
}

void horizon::HandOver(const char* xex)
{
    if (FILE* file = std::fopen(NextTitleFile(), "w"))
    {
        std::fprintf(file, "%s\n", xex);
        std::fclose(file);
    }
    else LOGW("next title: cannot write %s", NextTitleFile());
    std::fflush(nullptr);

#if defined(AW_TITLE_MP)
    const bool same = std::strcmp(xex, "default_mp.xex") == 0;
#else
    const bool same = std::strcmp(xex, "default.xex") == 0;
#endif
    const bool multiplayer = std::strcmp(xex, "default_mp.xex") == 0;
    const char* dialog = same ? "Advanced Warfare has to start again."
                       : multiplayer ? "Advanced Warfare closes to start its multiplayer."
                                     : "Advanced Warfare closes to start its campaign.";
    char details[512];
    std::snprintf(details, sizeof details,
                  "%s\n\nOpen Advanced Warfare from the Homebrew Menu again (hold R while starting a game) and it "
                  "carries on %s.",
                  dialog, same ? "where it left off" : multiplayer ? "in multiplayer" : "in the campaign");
    ErrorApplicationConfig config;
    if (R_SUCCEEDED(errorApplicationCreate(&config, dialog, details))) errorApplicationShow(&config);
}

// Steam is the PC's. service.cpp asks for it only when told to; here there is
// nothing to make, and nothing to enter.
std::unique_ptr<online::Service> online::MakeSteam() { return nullptr; }
bool online::EnterSteamNamespace(int&) { return true; }

// Every way out -- main returning, exit(), _exit() -- comes here. libnx would
// go back to hbloader, which carries on in this process with every other thread
// still running the game; the whole process ends instead.
extern "C" void aw_nx_report_exit(const char* how, int code);

namespace
{
    [[noreturn]] void EndProcess()
    {
#if defined(__SWITCH2__)
        // Under kaiHEN the process is a game's, taken over: ended without
        // asking the system to close the application, it was a crash at the
        // HOME menu (bo2-switch-port met the same). ISelfController's Exit
        // asks, and the system ends the process meanwhile.
        appletUnlockExit();
        if (R_SUCCEEDED(serviceDispatch(appletGetServiceSession_SelfController(), 0)))
            svcSleepThread(20'000'000'000ll);
#endif
        svcExitProcess();
        __builtin_unreachable();
    }
}

extern "C" [[noreturn]] void __libnx_exit(int code)
{
    aw_nx_report_exit("exit", code);
    std::fflush(nullptr);
    EndProcess();
}

void horizon::CloseNow(const char* why)
{
    static std::atomic<bool> once{ false };
    if (once.exchange(true))
        for (;;) svcSleepThread(1'000'000'000ll);   // the first caller is ending it
    LOGI("--------------------------------------------------");
    LOGI("exiting: %s; closing at once (the caches are saved as the game goes)", why);
    std::fflush(nullptr);
    EndProcess();
}

// abort() and an exception nobody caught: newlib's abort raises a signal no
// one handles and goes straight to _exit, which says nothing.
extern "C" [[noreturn]] void abort(void) noexcept
{
    aw_nx_report_exit("abort()", 134);
    std::fflush(nullptr);
    svcExitProcess();
    __builtin_unreachable();
}

namespace
{
    [[noreturn]] void Terminate()
    {
        const char* what = "std::terminate";
#if defined(__cpp_exceptions)
        static char text[256];
        if (const std::exception_ptr pending = std::current_exception())
        {
            try { std::rethrow_exception(pending); }
            catch (const std::exception& e)
            {
                std::snprintf(text, sizeof text, "uncaught exception: %s", e.what());
                what = text;
            }
            catch (...) { what = "uncaught exception of an unknown type"; }
        }
#endif
        aw_nx_report_exit(what, 134);
        std::fflush(nullptr);
        svcExitProcess();
        __builtin_unreachable();
    }
}

int main(int argc, char** argv)
{
    std::set_terminate(&Terminate);
    horizon::Initialise(argc, argv);
    chdir(Home());

    // As a development run is started on a desktop: the image and the game's
    // folder. Arguments from the loader replace them, for a test of another layout.
#if defined(AW_TITLE_TU17)
    static char name[] = "awmp17";
#elif defined(AW_TITLE_MP)
    static char name[] = "awmp";
#else
    static char name[] = "aw";
#endif
#if defined(AW_TITLE_MP)
    static std::string image = std::string(home::At("game")) + "/default_mp.xex";
#else
    static std::string image = std::string(home::At("game")) + "/default.xex";
#endif
    static std::string game = home::At("game");
    std::vector<char*> args;
    if (argc > 1) args.assign(argv, argv + argc);
    else args = { name, image.data(), game.data() };
    args.push_back(nullptr);
    RunArguments run{ int(args.size() - 1), args.data(), 1 };

    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, kGuestStack);
    pthread_t thread{};
    if (pthread_create(&thread, &attributes, &RunGuest, &run) != 0)
    {
        std::fprintf(stderr, "[E] the guest's thread (%zu MB stack) could not be started\n", kGuestStack >> 20);
        run.result = 1;
    }
    else pthread_join(thread, nullptr);
    pthread_attr_destroy(&attributes);
    horizon::Shutdown();
    return run.result;
}
