// The rest of what the runtime needs from Horizon: the start, the end, the
// applet's messages, the window and the network.
#include "horizon.h"
#include "clock_choice.h"
#include "../load_boost.h"
#include "home.h"
#include "../log.h"
#include "../report.h"
#include "../run.h"
#include "../graphics_preset.h"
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
#include <cstdarg>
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

    // The clocks the game runs at: clock_choice.h has the choices and their
    // rates. An application gets 1020 MHz of CPU and, in the hand, 307.2 to
    // 460.8 MHz of GPU; the console's own are the default, and the game then
    // sets none. Nintendo's highest (the CPU's boost rate, the GPU's 921.6
    // MHz, 768 being its docked one) ran a multiplayer match at 56 fps;
    // Horizon-OC's CPU and GPU defaults for every Mariko console (V2, Lite,
    // OLED), the overclock, a tenth more frames at full quality. The memory
    // stays at 1600 MHz (see HocTopMemoryHz). The system's are put back on
    // every way out (RestoreClocks).
    struct Clock
    {
        PcvModuleId module;
        u32 hocModule;          // hoc-clk's SysClkModule
        ClkrstSession session{};
        clocks::Held held{};
        u32 before = 0;         // as the game found it
        u32 seen = 0;
        bool open = false;
    };
    Clock g_clocks[clocks::kModules] = { { PcvModuleId_CpuBus, 0 }, { PcvModuleId_GPU, 1 }, { PcvModuleId_EMC, 2 } };
    const char* ClockName(const Clock& clock) { return clocks::kRows[&clock - g_clocks].name; }
    clocks::Choice g_choice = clocks::Choice::Console;
    bool g_clkrst = false;                    // the sessions are open, to read the rates at least
    // The clocks the game changed and has not given back, a bit each
    // (load_boost.h's Bit): MW2_CLOCKS=max's or oc's all three, or what a
    // boost holds.
    std::atomic<uint32_t> g_clocksSet{ 0 };
    constexpr uint32_t kAllClocks = (1u << clocks::kModules) - 1;
    u64 g_clockCheck = 0;

    // clock_choice.h's Left: there while the game holds changed clocks.
    const char* LeftFile() { return home::At("clocks.txt"); }
    clocks::Left g_left;   // as the file was last written

    void WriteLeft(const clocks::Left& left)
    {
        if (FILE* file = std::fopen(LeftFile(), "w"))
        {
            const std::string text = clocks::Write(left);
            std::fwrite(text.data(), 1, text.size(), file);
            std::fclose(file);
            g_left = left;
        }
    }

    // Horizon-OC's hoc-clk puts every clock it did not set itself back to
    // stock on its next tick, 300 ms on: set behind its back, the GPU spent
    // most of a match at 307.2 MHz (29 fps). Where it runs the game asks it
    // instead, with the temporary override its overlay uses, and gives back
    // at exit the override that was in place before -- the player's own from
    // the overlay, or none. Its own caps and thermal and power limits apply.
    Service g_hoc{};
    bool g_hocOpen = false;
    constexpr u32 kHocGetApiVersion = 0, kHocGetContext = 2, kHocSetOverride = 8;
    u32 g_hocBefore[clocks::kModules]{};   // the overrides in place before the game's (0: none)
    int g_clockChanges = 0;   // the changes logged (KeepClocks)

    // MW2_CLOCKS_TURN=<frames>, for a console to measure a choice against its
    // own clocks in one run: the chosen rates and the console's own take
    // turns every so many world frames, each second's report line saying
    // which. The frames are counted on the renderer's thread
    // (horizon::ClocksFrame); the clocks are changed where they are kept.
    // It changes the clocks in the middle of play, and what it gives back
    // rests on a rate read for a mode read beside it, two calls a dock change
    // can come between; no console has run it. So it is in a build made to
    // measure (-DAW_NX_CLOCKS_TURN=ON) and in no player's: there the setting
    // is refused with a line and the choice holds for the whole run.
#ifdef MW2_CLOCKS_TURN_TOOL
    constexpr bool kTurnTool = true;
#else
    constexpr bool kTurnTool = false;
#endif
    u32 g_turnEvery = 0;
    std::atomic<u32> g_turnFrames{ 0 };
    bool g_turnOwn = false;   // the console's own are in place for this turn
    u64 g_guardCheck = 0;
    clocks::TestBattery g_testBattery;   // MW2_CLOCKS_TEST_BATTERY (clock_choice.h)
    u64 g_clocksStart = 0;               // SetClocks' tick: the test's seconds count from it

    // The clocks are changed by one thread at a time: the pump's (a turn, a
    // rate set again after the system put its own back, the battery's guard)
    // and whichever thread is on its way out (RestoreClocks). Without that a
    // turn or a check that had seen the clocks held could set the chosen rate
    // after they were given back, and the console would keep it.
    std::atomic<bool> g_clocksBusy{ false };
    bool TakeClocks(u32 milliseconds)
    {
        for (u32 waited = 0;; ++waited)
        {
            bool busy = false;
            if (g_clocksBusy.compare_exchange_strong(busy, true, std::memory_order_acquire)) return true;
            if (waited >= milliseconds) return false;
            svcSleepThread(1000000);
        }
    }
    void LeaveClocks() { g_clocksBusy.store(false, std::memory_order_release); }
    void GiveClocksBack();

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

    // The overrides hoc-clk holds now (clock_choice.h's HocOverrides); false
    // when its answer is not one whose layout is known.
    bool ReadHocOverrides(u32 out[clocks::kModules])
    {
        u32 api = 0;
        if (R_FAILED(serviceDispatchOut(&g_hoc, kHocGetApiVersion, api))) return false;
        static u8 context[clocks::kHocContextBytes];
        std::memset(context, 0, sizeof context);
        SfDispatchParams params{};
        params.buffer_attrs.attr0 = SfBufferAttr_HipcAutoSelect | SfBufferAttr_Out;
        params.buffers[0] = { context, sizeof context };
        if (R_FAILED(serviceDispatchImpl(&g_hoc, kHocGetContext, nullptr, 0, nullptr, 0, params))) return false;
        return clocks::HocOverrides(api, context, sizeof context, out);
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

    // What clocks.txt says while the game holds the clocks.
    clocks::Left Holding()
    {
        clocks::Left left;
        left.hoc = g_hocOpen;
        left.docked = horizon::Docked();
        for (int m = 0; m < clocks::kModules; m++)
        {
            left.system[m] = g_hocOpen ? g_hocBefore[m] : g_clocks[m].held.system[left.docked];
            left.set[m] = g_clocks[m].held.wanted;
        }
        return left;
    }

    // Gives back what the game holds of the clocks in `mask` (a bit each,
    // load_boost.h's Bit): hoc-clk's override to the one in place before the
    // game's (none, or the player's, and one the player changed since stays
    // his), a rate set through clkrst to the system's latest own. A clock it
    // did not take is the system's and is not touched. False: it held none of
    // them. First on every way out (RestoreClocks, every clock), and when the
    // load boost or the film boost ends (theirs); clocks.txt goes once the
    // game holds nothing.
    bool PutClocksBack(uint32_t mask)
    {
        const uint32_t mine = g_clocksSet.fetch_and(~mask) & mask;
        if (!mine) return false;
        const bool docked = horizon::Docked();
        u32 now[clocks::kModules]{};
        const bool read = g_hocOpen && ReadHocOverrides(now);
        const clocks::Left held = Holding();
        for (Clock& clock : g_clocks)
        {
            const clocks::Module module = clocks::Module(&clock - g_clocks);
            if (!(mine & loadboost::Bit(module)) || !clock.open || !clock.held.wanted) continue;
            u32 before = g_hocBefore[module];
            if (g_hocOpen)
            {
                if (!read || clocks::UndoHoc(held, module, now[module], before)) HocOverride(clock, before);
            }
            else if (const u32 hz = clocks::GiveBack(clock.held, docked))
                clkrstSetClockRate(&clock.session, hz);
        }
        if (!g_clocksSet.load()) std::remove(LeftFile());
        return true;
    }

    // The load boost and the film boost (runtime/load_boost.h): the CPU, and
    // while a movie with sound plays in the hand the graphics chip and the
    // memory, at Nintendo's highest, taken and given back with the code above
    // and SetClocks's, so they are held, kept, written to clocks.txt and given
    // back on every way out as the max choice's clocks are. They may run when
    // the player left the clocks to the console; g_clocksEnding: RestoreClocks
    // has run, and nothing is taken again.
    bool g_boost = false;
    std::atomic<bool> g_clocksEnding{ false };
    bool g_boostHocTried = false;
    uint32_t g_boostHeld = 0;     // the clocks a boost holds now, a bit each
    uint32_t g_boostDenied = 0;   // the clocks whose override was found to be the player's (said once)
    // hoc-clk's overrides as the player set them, remembered from before the
    // boost raised anything (load_boost.h's PlayersClock): what hoc-clk shows
    // right after a give-back is still the boost's own rate.
    loadboost::PlayersClock g_boostPlayer[clocks::kModules];
    u64 g_boostGaveAt[clocks::kModules]{};   // armGetSystemTick of the last give-back asked of hoc-clk

    int Say(char* line, size_t size, int at, const char* format, ...) __attribute__((format(printf, 4, 5)));
    int Say(char* line, size_t size, int at, const char* format, ...)
    {
        if (at < 0 || size_t(at) >= size) return at;
        va_list args;
        va_start(args, format);
        const int n = std::vsnprintf(line + at, size - size_t(at), format, args);
        va_end(args);
        return n < 0 ? at : std::min(int(size) - 1, at + n);
    }

    // Takes the clocks of `mask` that the game does not hold yet, at their
    // loadboost::RateHz, and writes what it did into `line` ("the GPU 307.2 ->
    // 921.6 MHz, the memory ..."). A clock whose override in hoc-clk is the
    // player's (his overlay's slider) stays his. Returns the clocks taken.
    uint32_t BoostTake(uint32_t mask, char* line, size_t size)
    {
        line[0] = 0;
        if (!g_boost || g_clocksEnding.load()) return 0;
        if (!g_boostHocTried)
        {
            // Opened when the boost first wants it, not at the start: with
            // the console's own clocks and no boost the game opens none.
            g_boostHocTried = true;
            const char* noHoc = std::getenv("MW2_CLOCKS_NO_HOC");
            g_hocOpen = !(noHoc && std::strcmp(noHoc, "1") == 0) && HasService("hoc:clk") &&
                        R_SUCCEEDED(smGetService(&g_hoc, "hoc:clk"));
        }
        u32 shown[clocks::kModules]{};
        if (g_hocOpen && !ReadHocOverrides(shown))
        {
            // What a boost holds is given back as it was asked; nothing more
            // is taken.
            if (g_boostHeld) return 0;
            LOGW("clocks: Horizon-OC's hoc-clk answers in a way not known here, so what it holds could not be"
                 " given back: no load boost");
            serviceClose(&g_hoc);
            g_hocOpen = false;
            g_boost = false;
            return 0;
        }
        uint32_t take = 0, leftovers = 0;
        for (Clock& clock : g_clocks)
        {
            const clocks::Module module = clocks::Module(&clock - g_clocks);
            const uint32_t bit = loadboost::Bit(module);
            if (!(mask & bit) || (g_clocksSet.load() & bit) || !clock.open) continue;
            if (g_hocOpen)
            {
                loadboost::PlayersClock& players = g_boostPlayer[module];
                const bool leftover = players.Leftover(shown[module]);
                if (const u32 player = players.Before(shown[module]))
                {
                    if (!(g_boostDenied & bit))
                        LOGI("clocks: hoc-clk holds a %s override of %.1f MHz, the player's: the load boost leaves it",
                             ClockName(clock), player / 1e6);
                    g_boostDenied |= bit;
                    continue;
                }
                if (leftover)
                {
                    LOGI("clocks: hoc-clk still shows the load boost's own %.1f MHz for the %s, given back %.0f ms ago:"
                         " not the player's, who holds none", shown[module] / 1e6, ClockName(clock),
                         armTicksToNs(armGetSystemTick() - g_boostGaveAt[module]) / 1e6);
                    leftovers |= bit;
                }
                // What it gets back: the player's none.
                g_hocBefore[module] = 0;
            }
            take |= bit;
        }
        if (!take) return 0;
        const bool docked = horizon::Docked();
        for (Clock& clock : g_clocks)
        {
            const clocks::Module module = clocks::Module(&clock - g_clocks);
            if (!(take & loadboost::Bit(module))) continue;
            u32 before = 0;
            clkrstGetClockRate(&clock.session, &before);
            // A raise that comes before hoc-clk's next tick (300 ms) has put
            // the last give-back in place reads the boost's own rate here, not
            // the console's: the log's "from" and its next "own" keep the
            // console's own as the raise before read it (hoc-clk's override
            // is what is given back, so this figure is only said).
            if ((leftovers & loadboost::Bit(module)) && clock.before) before = clock.before;
            clock.held = clocks::Held{};
            clock.before = before;
            clock.held.wanted = loadboost::RateHz(module);
            clock.held.system[docked] = before;
        }
        // Written before anything else can fail: a run the system ends now
        // leaves the next this to give back.
        g_clocksSet.fetch_or(take);
        WriteLeft(Holding());
        bool moved = false;
        int at = 0;
        for (Clock& clock : g_clocks)
        {
            const clocks::Module module = clocks::Module(&clock - g_clocks);
            if (!(take & loadboost::Bit(module))) continue;
            if (g_hocOpen)
            {
                HocOverride(clock, clock.held.wanted);
                g_boostPlayer[module].Raised(clock.held.wanted);
            }
            else
            {
                u32 landed = 0;
                if (R_SUCCEEDED(clkrstSetClockRate(&clock.session, clock.held.wanted)))
                    clkrstGetClockRate(&clock.session, &landed);
                // A rate between two of the table's lands on one of them: that is what is kept.
                if (landed && landed != clock.held.wanted)
                {
                    clock.held.wanted = landed;
                    moved = true;
                }
            }
            // What the clock then does is logged by KeepClocks if it is not
            // this (hoc-clk's caps, a clock tool's own).
            clock.seen = clock.held.wanted;
            at = Say(line, size, at, "%sthe %s %.1f -> %.1f MHz", at ? ", " : "", ClockName(clock), clock.before / 1e6,
                     clock.held.wanted / 1e6);
        }
        if (moved) WriteLeft(Holding());
        g_boostHeld |= take;
        g_clockCheck = armGetSystemTick();
        return take;
    }

    // Gives back the clocks of `mask` that a boost holds, and writes what they
    // are again into `line` ("the GPU's own 307.2, ..."). Returns the clocks
    // given back.
    uint32_t BoostReturn(uint32_t mask, char* line, size_t size)
    {
        line[0] = 0;
        const uint32_t give = g_boostHeld & mask;
        if (!give) return 0;
        g_boostHeld &= ~give;
        PutClocksBack(give);
        int at = 0;
        for (Clock& clock : g_clocks)
        {
            const clocks::Module module = clocks::Module(&clock - g_clocks);
            if (!(give & loadboost::Bit(module))) continue;
            if (g_hocOpen)
            {
                g_boostPlayer[module].GaveBack();
                g_boostGaveAt[module] = armGetSystemTick();
            }
            clock.held = clocks::Held{};
            clock.seen = clock.before;
            at = Say(line, size, at, "%sthe %s's own %.1f", at ? ", " : "", ClockName(clock), clock.before / 1e6);
        }
        // What a boost still holds stays in clocks.txt.
        if (g_clocksSet.load()) WriteLeft(Holding());
        g_clockCheck = armGetSystemTick();
        return give;
    }

    bool BoostRaise(const char* why, uint32_t number)
    {
        char line[160];
        if (!BoostTake(loadboost::Bit(loadboost::kModule), line, sizeof line)) return false;
        LOGI("clocks: raised for %s (raise %u): %s%s", why, number, line,
             g_hocOpen ? ", asked of Horizon-OC's hoc-clk" : "");
        return true;
    }

    bool BoostGiveBack(const char* why, uint32_t number, double seconds)
    {
        char line[160];
        if (!BoostReturn(loadboost::Bit(loadboost::kModule), line, sizeof line)) return false;
        LOGI("clocks: given back, %s (raise %u): %s MHz again, held %.1f s", why, number, line, seconds);
        return true;
    }

    bool FilmRaise(const char* why, uint32_t number)
    {
        char line[160];
        if (!BoostTake(loadboost::kFilmModules, line, sizeof line)) return false;
        LOGI("clocks: raised for %s (film raise %u): %s%s", why, number, line,
             g_hocOpen ? ", asked of Horizon-OC's hoc-clk" : "");
        return true;
    }

    bool FilmGiveBack(const char* why, uint32_t number, double seconds)
    {
        char line[160];
        if (!BoostReturn(loadboost::kFilmModules, line, sizeof line)) return false;
        LOGI("clocks: given back, %s (film raise %u): %s MHz again, held %.1f s", why, number, line, seconds);
        return true;
    }

    // MW2_CLOCKS=gpu460, the launcher's Handheld boost: the graphics chip at
    // 460.8 MHz instead of 307.2 while the console is in the hand. It is the
    // system's own configuration for a game that needs the chip there
    // (clock_choice.h's kHandheldBoost), asked of apm for the hand alone
    // (apm keeps a configuration for each of its two modes, and the dock's is
    // not touched): the game sets no clock, and the CPU and the memory stay
    // as they are. It is asked once, at the start, in the hand or docked.
    // That the system then has it in place whenever the console is in the
    // hand -- taken out of the dock, after sleep -- is how its per-mode
    // configurations are made to be used, and no console has shown it for
    // this game yet: KeepClocks logs every change of rate. A clock tool's own
    // override or profile (hoc-clk's, sys-clk's) goes over it as over any
    // game's request. The configuration the session had before comes back at
    // exit, or at the next start (clocks.txt, UndoApm).
    // (g_handheld*: g_boost* above are the load boost's and the film boost's.)
    std::atomic<bool> g_handheldHeld{ false };
    u32 g_handheldBefore = 0;

    bool Near(u32 hz, u32 rate) { return (hz > rate ? hz - rate : rate - hz) <= 1000000u; }

    // The GPU's rate once it is at `rate` (`leaves`: once it is no longer
    // there), or after so many milliseconds: apm hands a configuration to
    // pcv, and the clock follows some tenths of a second later.
    u32 GpuOnce(u32 rate, bool leaves, u32 milliseconds, u32& took)
    {
        Clock& gpu = g_clocks[clocks::kGpu];
        u32 hz = 0;
        for (took = 0;; took += 50)
        {
            if (!gpu.open || R_FAILED(clkrstGetClockRate(&gpu.session, &hz))) return 0;
            if (Near(hz, rate) != leaves || took >= milliseconds) return hz;
            svcSleepThread(50000000);
        }
    }

    // The configuration the system says is in place now, for the log alone
    // (0: it does not say). A clock tool sets its rates past it, so where
    // the chip is elsewhere it tells whose rate that is.
    u32 InPlace()
    {
        u32 now = 0;
        return R_SUCCEEDED(appletGetCurrentPerformanceConfiguration(&now)) ? now : 0;
    }

    // True: the system holds the game's request, which is to be given back.
    bool AskHandheld()
    {
        u32 before = 0;
        Result rc = apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, &before);
        if (R_FAILED(rc) || !before)
        {
            LOGW("clocks: the handheld boost is asked of the system's apm, which does not answer (result %08X): the"
                 " console's own clocks", unsigned(rc));
            return false;
        }
        if (before == clocks::kHandheldBoost)
        {
            LOGI("clocks: the handheld boost: the system's configuration for the hand is %08X already; nothing is"
                 " asked, and nothing is given back at exit", unsigned(before));
            return false;
        }
        clocks::Left left;
        left.apm = true;
        left.before = before;
        left.asked = clocks::kHandheldBoost;
        // Written before it is asked: a run the system ends in between is
        // undone as one that had asked.
        g_handheldBefore = before;
        g_handheldHeld.store(true);
        WriteLeft(left);
        rc = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, clocks::kHandheldBoost);
        if (R_FAILED(rc))
        {
            g_handheldHeld.store(false);
            std::remove(LeftFile());
            LOGW("clocks: the system's apm does not take the handheld configuration %08X (result %08X%s): the"
                 " console's own clocks", unsigned(clocks::kHandheldBoost), unsigned(rc),
                 horizon::Docked() ? ", asked while docked" : "");
            return false;
        }
        const u32 wanted = clocks::Find(clocks::kHandheldBoost)->gpuHz;
        if (horizon::Docked())
        {
            LOGI("clocks: the handheld boost is asked of the system (apm configuration %08X for the hand, %08X before"
                 " it): docked, nothing changes now; in the hand it is the GPU at %.1f MHz",
                 unsigned(clocks::kHandheldBoost), unsigned(before), wanted / 1e6);
            return true;
        }
        u32 took = 0;
        const u32 hz = GpuOnce(wanted, false, 1500, took);
        if (Near(hz, wanted))
            LOGI("clocks: the handheld boost is asked of the system (apm configuration %08X for the hand, %08X before"
                 " it): the GPU at %.1f MHz %u ms on, with %08X in place by the system's word",
                 unsigned(clocks::kHandheldBoost), unsigned(before), hz / 1e6, took, unsigned(InPlace()));
        else
            LOGW("clocks: the handheld boost is asked of the system (apm configuration %08X for the hand, %08X before"
                 " it) and the GPU is at %.1f MHz, not %.1f, %u ms on, with %08X in place by the system's word: %s",
                 unsigned(clocks::kHandheldBoost), unsigned(before), hz / 1e6, wanted / 1e6, took, unsigned(InPlace()),
                 HasService("hoc:clk")   ? "Horizon-OC's hoc-clk has a setting of its own for the GPU (an override, a"
                                           " profile or its governor), which goes over a game's request; the request"
                                           " shows when that is cleared"
                 : HasService("sys:clk") ? "sys-clk has a setting of its own for the GPU (an override or a profile),"
                                           " which goes over a game's request; the request shows when that is cleared"
                                         : "the system has not applied it");
        return true;
    }

    // With RestoreClocks, first on every way out: the session's
    // configuration for the hand as it was before the game's. clocks.txt
    // stays where the system does not take it, for the next start to ask.
    void GiveHandheldBack()
    {
        if (!g_handheldHeld.exchange(false)) return;
        const Result rc = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, g_handheldBefore);
        if (R_FAILED(rc))
        {
            LOGW("clocks: the system did not take its handheld configuration %08X back (result %08X); the next start"
                 " asks again", unsigned(g_handheldBefore), unsigned(rc));
            return;
        }
        std::remove(LeftFile());
        if (horizon::Docked())
        {
            LOGI("clocks: given back to the system: its handheld configuration %08X again (docked: no clock changes)",
                 unsigned(g_handheldBefore));
            return;
        }
        // Read back for the log: until the GPU leaves the boost's rate, a
        // second at most.
        u32 took = 0;
        const u32 hz = GpuOnce(clocks::Find(clocks::kHandheldBoost)->gpuHz, true, 1000, took);
        LOGI("clocks: given back to the system: its handheld configuration %08X again; the GPU at %.1f MHz %u ms on",
             unsigned(g_handheldBefore), hz / 1e6, took);
    }

    // clocks.txt at the start: the last run changed the clocks and the
    // system ended it before it gave them back. hoc-clk's override goes back
    // to the one before that run's, and a clock set through clkrst to the
    // system's rate, each only where it is still that run's
    // (clock_choice.h's UndoHoc and Undo); the configuration asked of apm for
    // the hand goes back to the one before it (UndoApm). Done whatever this
    // run's choice: it is the last run's exit, finished.
    void PutBackLeft()
    {
        FILE* file = std::fopen(LeftFile(), "r");
        if (!file) return;
        char text[160]{};
        std::fread(text, 1, sizeof text - 1, file);
        std::fclose(file);
        std::remove(LeftFile());
        clocks::Left left;
        if (!clocks::Read(text, left))
        {
            LOGW("clocks: %s is not one this game wrote; removed", LeftFile());
            return;
        }
        if (left.apm)
        {
            u32 ask[2]{};
            const bool docked = horizon::Docked();
            // A clock tool may hold the GPU at any rate, the hand's own too.
            const bool tool = HasService("hoc:clk") || HasService("sys:clk");
            const u32 was = g_clocks[clocks::kGpu].before, placed = InPlace();
            if (!clocks::UndoApm(left, docked, tool, was, ask))
            {
                LOGI("clocks: the last run ended holding the system's handheld configuration %08X, and the GPU is at"
                     " %.1f MHz (%08X in place by the system's word): the system has its own in place again, nothing"
                     " is asked",
                     unsigned(left.asked), was / 1e6, unsigned(placed));
                return;
            }
            const Result first = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, ask[0]);
            const Result then = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, ask[1]);
            // Not taken (no session with apm in this start): kept for the next.
            if (R_FAILED(then)) WriteLeft(left);
            // The rates this run finds are read once the clock has followed,
            // where it was at that run's rate: a clock tool's over it stays.
            const clocks::Configuration* own = clocks::Find(ask[1]);
            const clocks::Configuration* run = clocks::Find(ask[0]);
            u32 took = 0;
            if (own && run && Near(was, run->gpuHz) && R_SUCCEEDED(then) && !docked)
                GpuOnce(own->gpuHz, false, 1500, took);
            for (Clock& clock : g_clocks)
                if (clock.open) clkrstGetClockRate(&clock.session, &clock.before);
            LOGW("clocks: the last run ended holding the system's handheld configuration %08X; asked once more, then"
                 " %08X again (results %08X, %08X); the GPU was at %.1f MHz with %08X in place by the system's word,"
                 " and is at %.1f MHz %u ms on%s",
                 unsigned(ask[0]), unsigned(ask[1]), unsigned(first), unsigned(then), was / 1e6, unsigned(placed),
                 g_clocks[clocks::kGpu].before / 1e6, took,
                 docked ? " (docked: the hand's rate does not show)"
                 : tool ? " (a clock tool runs, whose rate this may be)"
                        : "");
            return;
        }
        if (left.hoc)
        {
            if (!HasService("hoc:clk") || R_FAILED(smGetService(&g_hoc, "hoc:clk"))) return;
            u32 now[clocks::kModules]{};
            if (!ReadHocOverrides(now))
                LOGW("clocks: the last run ended holding an override in hoc-clk, whose answers are not known here:"
                     " left as it is");
            else
                for (Clock& clock : g_clocks)
                {
                    const clocks::Module module = clocks::Module(&clock - g_clocks);
                    u32 before = 0;
                    if (!clocks::UndoHoc(left, module, now[module], before)) continue;
                    HocOverride(clock, before);
                    LOGW("clocks: the last run ended with hoc-clk's %s override at its %.1f MHz; %s again",
                         ClockName(clock), now[module] / 1e6, before ? "the one before it" : "none");
                }
            serviceClose(&g_hoc);
            return;
        }
        const bool docked = horizon::Docked();
        for (Clock& clock : g_clocks)
        {
            const clocks::Module module = clocks::Module(&clock - g_clocks);
            u32 hz = 0;
            if (!clock.open || R_FAILED(clkrstGetClockRate(&clock.session, &hz))) continue;
            if (const u32 system = clocks::Undo(left, module, docked, hz))
            {
                clkrstSetClockRate(&clock.session, system);
                clkrstGetClockRate(&clock.session, &clock.before);
                LOGW("clocks: the last run ended with the %s at its %.1f MHz; the system's %.1f again", ClockName(clock),
                     hz / 1e6, clock.before / 1e6);
            }
        }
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
            at += std::snprintf(rates + at, sizeof rates - size_t(at), "%s%s %.1f", at ? ", " : "", ClockName(clock),
                                hz / 1e6);
        }
        LOGI("power: SoC %.0f C, board %.0f C, battery %u%%, charger %s; %s MHz", soc, board, charge,
             charger == PsmChargerType_Unconnected ? "none" :
             charger == PsmChargerType_EnoughPower ? "enough power" : "low power", rates);
    }

    // The battery's guard (clock_choice.h), for the clocks MW2_CLOCKS chose:
    // whether it holds now, with what was read (or a test's battery).
    bool Guards(u32& charge, bool& enough)
    {
        PsmChargerType charger = PsmChargerType_Unconnected;
        charge = 0;
        bool known = g_psm && R_SUCCEEDED(psmGetBatteryChargePercentage(&charge)) &&
                     R_SUCCEEDED(psmGetChargerType(&charger));
        enough = charger == PsmChargerType_EnoughPower;
        clocks::WithTestBattery(g_testBattery, u32(armTicksToNs(armGetSystemTick() - g_clocksStart) / 1000000000ull),
                                known, charge, enough);
        return clocks::Guarded(g_choice, known, charge, enough);
    }

    // The other turn's rates (MW2_CLOCKS_TURN), with the clocks taken. The
    // console's own: hoc-clk's override as it was before the game's, or the
    // system's rate for the mode the console is in where that is known
    // (clock_choice.h's TurnOwn; not known, the clock is left, the system's
    // being in place). The chosen again: what is read first is the system's
    // for this mode where none is known yet (Learn), so that every mode the
    // chosen rate is set in has a rate to give back at exit.
    void TakeTurn()
    {
        g_turnOwn = !g_turnOwn;
        const bool docked = horizon::Docked();
        bool learned = false;
        for (Clock& clock : g_clocks)
        {
            if (!clock.open) continue;
            const clocks::Module module = clocks::Module(&clock - g_clocks);
            if (g_hocOpen)
            {
                HocOverride(clock, g_turnOwn ? g_hocBefore[module] : clock.held.wanted);
                continue;
            }
            if (g_turnOwn)
            {
                if (const u32 hz = clocks::TurnOwn(clock.held, docked)) clkrstSetClockRate(&clock.session, hz);
                continue;
            }
            u32 hz = 0;
            if (R_SUCCEEDED(clkrstGetClockRate(&clock.session, &hz))) learned |= clocks::Learn(clock.held, docked, hz);
            if (clock.held.wanted) clkrstSetClockRate(&clock.session, clock.held.wanted);
        }
        if (learned) WriteLeft(Holding());
        report::Variant(g_turnOwn ? "clocks: the console's own" : "clocks: the chosen");
    }

    // With the clocks taken (KeepClocks), every pass of the presenter's loop:
    // a turn's change (MW2_CLOCKS_TURN) and the boosts' rules
    // (runtime/load_boost.h); the rest is at most once every two seconds. The
    // console's own rates and hoc-clk's are only logged as they change; what
    // the system put back over the game's -- after sleep, or the console
    // docked or taken out -- is set again, and its rate is the one given back
    // at exit. A clock the game did not take (the load boost holds the CPU
    // alone, the film boost the graphics chip and the memory beside it) is
    // the system's, and is only followed.
    void KeepClocksTaken(u64 now)
    {
        if (kTurnTool && g_turnEvery && g_clocksSet.load() &&
            g_turnFrames.load(std::memory_order_relaxed) >= g_turnEvery)
        {
            g_turnFrames.store(0, std::memory_order_relaxed);
            TakeTurn();
        }
        if (g_boost) loadboost::Poll();
        if (now - g_clockCheck < armNsToTicks(2000000000ull)) return;
        g_clockCheck = now;
        // A boost's give-back has landed once hoc-clk no longer shows its rate
        // (load_boost.h's PlayersClock): from then on an override of that
        // clock is the player's again, whatever it is.
        if (g_hocOpen && std::any_of(std::begin(g_boostPlayer), std::end(g_boostPlayer),
                                     [](const loadboost::PlayersClock& players) { return players.Pending(); }))
        {
            u32 overrides[clocks::kModules]{};
            if (ReadHocOverrides(overrides))
                for (int m = 0; m < clocks::kModules; m++) g_boostPlayer[m].Seen(overrides[m]);
        }
        // The guard again every half minute while the game holds the clocks:
        // a battery that has fallen under it gets the console's own back.
        if (g_clocksSet.load() && now - g_guardCheck >= armNsToTicks(30000000000ull))
        {
            g_guardCheck = now;
            u32 charge = 0;
            bool enough = false;
            if (Guards(charge, enough))
            {
                LOGW("clocks: the battery is at %u%% without a charger that gives enough: under %u%% %s is given"
                     " up, and the console's own clocks are back for the rest of this run",
                     charge, clocks::kGuardPercent, clocks::Name(g_choice));
                report::Variant(nullptr);
                GiveClocksBack();
                return;
            }
        }
        const bool holding = g_clocksSet.load() && !g_hocOpen && !g_turnOwn;
        bool moved = false;
        u32 had[clocks::kModules]{};   // what the system had put back, by clock; 0, nothing to set again
        for (Clock& clock : g_clocks)
        {
            u32 hz = 0;
            if (!clock.open || R_FAILED(clkrstGetClockRate(&clock.session, &hz))) continue;
            if (!holding)
            {
                // A turn of the console's own: what is read is the system's
                // for this mode, where none is known yet.
                if (g_turnOwn && !g_hocOpen && g_clocksSet.load())
                    moved |= clocks::Learn(clock.held, horizon::Docked(), hz);
                // A turn's own changes are the report line's to say.
                if (hz != clock.seen && g_clockChanges < 40 && !g_turnEvery)
                {
                    LOGI("clocks: %s has the %s at %.1f MHz%s", g_hocOpen ? "hoc-clk" : "the console", ClockName(clock),
                         hz / 1e6, ++g_clockChanges == 40 ? " (no more of these are logged)" : "");
                }
                clock.seen = hz;
                continue;
            }
            if (!clock.held.wanted)
            {
                clock.seen = hz;
                continue;
            }
            const bool docked = horizon::Docked();
            const clocks::Held was = clock.held;
            if (clocks::Observe(clock.held, docked, hz)) had[&clock - g_clocks] = hz;
            moved |= clock.held.system[docked] != was.system[docked];
        }
        // clocks.txt first, the game's rates after it. The file names the mode
        // a run the system ends is put back in, so it is written for the mode
        // the console is in -- one whose own rate is news, or one the file
        // does not name (clock_choice.h's Stale) -- before the game's rates
        // are set again there: a run the system ends in between still has
        // the system's own on those clocks. hoc-clk's file is of no mode.
        if (!g_hocOpen && g_clocksSet.load() && clocks::Stale(g_left, horizon::Docked(), moved)) WriteLeft(Holding());
        for (Clock& clock : g_clocks)
        {
            const u32 hz = had[&clock - g_clocks];
            // Given back meanwhile (RestoreClocks, on the way out): nothing more.
            if (!hz || !(g_clocksSet.load() & loadboost::Bit(clocks::Module(&clock - g_clocks)))) continue;
            clkrstSetClockRate(&clock.session, clock.held.wanted);
            LOGI("clocks: the system had the %s at %.1f MHz; %.1f again", ClockName(clock), hz / 1e6,
                 clock.held.wanted / 1e6);
        }
    }

    void KeepClocks()
    {
        if (!g_clkrst) return;
        const u64 now = armGetSystemTick();
        if (g_powerEvery && now - g_powerLast >= g_powerEvery)
        {
            g_powerLast = now;
            LogPower();
        }
        // Not while another thread gives the clocks back: there is nothing
        // to keep after that.
        if (!TakeClocks(0)) return;
        KeepClocksTaken(now);
        LeaveClocks();
    }
}

void horizon::ApplyDefaults()
{
    mkdir(home::At("cache"), 0777);
    // The graphics level the player chose, if any (graphics_preset.h), is read
    // here once and owns the rows below that are its; each default after it is
    // the port's own for a row it does not own, which is how it was before
    // there were levels. In a networked multiplayer program a level's Sight
    // rows are not its (graphics_preset.h's Plan).
#if defined(AW_TITLE_MP)
    constexpr bool kMultiplayerProgram = true;
#else
    constexpr bool kMultiplayerProgram = false;
#endif
    const char* const online = std::getenv("MW2_PRESET_ONLINE");
    const graphics_preset::Plan plan = graphics_preset::Resolve(
        std::getenv("MW2_PRESET"), std::getenv("MW2_PRESET_TURN"), std::getenv("MW2_NETWORK"),
        online && *online && std::strcmp(online, "0") != 0, kMultiplayerProgram);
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
    // (gpu/d3d_hooks.cpp). MW2_POST=full keeps them. A graphics level that owns
    // the screen effects asks for them itself, and gives MW2_POST no default
    // here, so an MW2_POST left in .env is the player's own word and decides.
    if (!plan.Owns(graphics_preset::Cut::ScreenEffects)) setenv("MW2_POST", "light", 0);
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
    // The Switch 1's clock tables and Horizon-OC are not this console's: the
    // game reads and sets no clock (SetClocks), whatever .env says.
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
    if (plan.Owns(graphics_preset::Cut::ModelDetail))
    {
        // The level's own number, whether the frame is adaptive or not; an
        // MW2_LOD_BIAS left in .env is the more specific word and decides.
        char bias[16];
        std::snprintf(bias, sizeof bias, "%g", graphics_preset::DetailAt(plan.level));
        setenv("MW2_LOD_BIAS", bias, 0);
    }
    else if (std::strcmp(std::getenv("MW2_ADAPTIVE"), "0") != 0)
        setenv("MW2_LOD_BIAS", "4", 0);
#ifndef MW2_SWITCH2
    // What the graphics chip need not be asked for (gpu/draw_cuts.h): this
    // console drew both on 4 December 2026, in turn with neither, with the
    // same picture and 0.8 to 2.6 ms less of the chip a frame. A
    // MW2_CHIP_CUTS line in .env stays what it says (0: neither).
    setenv("MW2_CHIP_CUTS", "all", 0);
#endif
#if !defined(AW_TITLE_MP)
    // .env is the multiplayer's as well (the launcher writes one for both);
    // the campaign plays with no network, as the Android app's does.
    for (const char* name : { "MW2_NETWORK", "MW2_SERVER", "MW2_SERVER_PASSWORD", "MW2_LIVE", "MW2_BOTS" })
        unsetenv(name);
    // The launcher's Campaign picture row: a lower floor for the dynamic
    // scene (MW2_SCENE_FLOOR), the campaign's alone. On this console, 4
    // December 2026, 46% for 58% gave Recovery 40.4 frames a second for 37.5
    // and a match nothing. A MW2_SCENE_FLOOR line in .env is its own word.
    if (const char* floor = std::getenv("MW2_CAMPAIGN_SCENE_FLOOR"); floor && *floor)
        setenv("MW2_SCENE_FLOOR", floor, 0);
#endif
    LOGI("switch: pipeline cache %s, shader cache %s, async pipelines %s, post effects %s, no MSAA %s, no shadow %s,"
         " host-order vertices %s, adaptive %s, detail bias %s, graphics level %s",
         std::getenv("MW2_PIPELINE_CACHE"), std::getenv("MW2_SHADER_CACHE"), std::getenv("MW2_ASYNC_PIPELINES"),
         std::getenv("MW2_POST") ? std::getenv("MW2_POST") : "the level's", std::getenv("MW2_NO_MSAA"),
         std::getenv("MW2_NO_SHADOW"), std::getenv("MW2_HOST_ORDER"), std::getenv("MW2_ADAPTIVE"),
         std::getenv("MW2_LOD_BIAS") ? std::getenv("MW2_LOD_BIAS") : "1",
         !plan.active ? "none (the port's own defaults)" : graphics_preset::Info(plan.level).key);
}

void horizon::SetClocks()
{
#if defined(MW2_SWITCH2)
    return;
#else
    // MW2_CLOCKS (clock_choice.h): the console's own unless the player chose
    // Nintendo's highest ("max") or the overclock ("oc"). With the handheld
    // boost ("gpu460") no clock is set either: the system is asked for its
    // own configuration for the hand (AskHandheld).
    if (g_clkrst) return;
    const char* setting = std::getenv("MW2_CLOCKS");
    g_choice = clocks::Parse(setting);
    if (!clocks::Known(setting))
        LOGW("clocks: MW2_CLOCKS=%s is not console, gpu460, max or oc: the console's own clocks", setting);
    if (R_FAILED(clkrstInitialize()))
    {
        LOGW("clocks: clkrst is not available; the system's clocks stay");
        return;
    }
    g_clkrst = true;
    for (Clock& clock : g_clocks)
    {
        if (R_FAILED(clkrstOpenSession(&clock.session, clock.module, 3))) continue;
        clock.open = true;
        clkrstGetClockRate(&clock.session, &clock.before);
    }
    PutBackLeft();
    g_psm = R_SUCCEEDED(psmInitialize());
    g_clocksStart = armGetSystemTick();
    g_testBattery = clocks::ParseTestBattery(std::getenv("MW2_CLOCKS_TEST_BATTERY"));
    if (g_testBattery.set && g_choice != clocks::Choice::Console)
        LOGW("clocks: MW2_CLOCKS_TEST_BATTERY=%s (a test): from %u s into the run the battery's guard is asked with a"
             " battery at %u%% and no charger that gives enough",
             std::getenv("MW2_CLOCKS_TEST_BATTERY"), g_testBattery.fromSeconds, g_testBattery.percent);
    char line[200];
    int at = 0;
    bool leave = g_choice == clocks::Choice::Console;
    u32 charge = 0;
    bool enough = false;
    if (!leave && Guards(charge, enough))
    {
        // In the log only: the game has nowhere on screen to say it.
        LOGW("clocks: the battery is at %u%% without a charger that gives enough: under %u%% %s is not asked"
             " for, and this run keeps the console's own clocks",
             charge, clocks::kGuardPercent, clocks::Name(g_choice));
        leave = true;
    }
    if (!leave)
    {
        // MW2_CLOCKS_NO_HOC=1, for a test only: the clkrst path of a console
        // without Horizon-OC, on one with it. hoc-clk puts its own rates back
        // on its next tick, and KeepClocks sets the game's again; a player
        // never wants it.
        const char* noHoc = std::getenv("MW2_CLOCKS_NO_HOC");
        const bool skipHoc = noHoc && std::strcmp(noHoc, "1") == 0;
        if (skipHoc)
            LOGW("clocks: MW2_CLOCKS_NO_HOC=1 (a test): set through clkrst, as without Horizon-OC; hoc-clk, if it"
                 " runs, puts its own back on its next tick");
        g_hocOpen = !skipHoc && HasService("hoc:clk") && R_SUCCEEDED(smGetService(&g_hoc, "hoc:clk"));
        // What hoc-clk holds now is what it gets back at exit; not known, it
        // is not asked for anything (its override would be lost).
        if (g_hocOpen && !ReadHocOverrides(g_hocBefore))
        {
            LOGW("clocks: Horizon-OC's hoc-clk answers in a way not known here, so what it holds now could not be"
                 " given back at exit: %s is not asked for, and the clocks stay Horizon-OC's",
                 clocks::Name(g_choice));
            serviceClose(&g_hoc);
            g_hocOpen = false;
            leave = true;
        }
        else if (g_hocOpen && (g_hocBefore[clocks::kCpu] || g_hocBefore[clocks::kGpu] || g_hocBefore[clocks::kMemory]))
            LOGI("clocks: hoc-clk already holds an override (CPU %.1f, GPU %.1f, memory %.1f MHz; 0, none): the"
                 " game's takes its place while it plays, and it comes back at exit",
                 g_hocBefore[clocks::kCpu] / 1e6, g_hocBefore[clocks::kGpu] / 1e6, g_hocBefore[clocks::kMemory] / 1e6);
    }
    const bool handheld = clocks::AsksHandheldBoost(setting) && AskHandheld();
    if (leave)
    {
        // Read, never set: sys-clk, Horizon-OC and the system keep them.
        for (Clock& clock : g_clocks)
        {
            if (!clock.open) continue;
            clkrstGetClockRate(&clock.session, &clock.seen);
            at += std::snprintf(line + at, sizeof line - size_t(at), "%s%s %.1f", at ? ", " : "", ClockName(clock),
                                clock.seen / 1e6);
        }
        if (handheld)
            LOGI("clocks: the handheld boost, the system's own configuration for the hand, with no clock set by the"
                 " game: %s MHz (%s); the configuration before it comes back at exit", line,
                 Docked() ? "docked" : "handheld");
        else
            LOGI("clocks: the console's own, which the game does not change: %s MHz (%s)", line,
                 Docked() ? "docked" : "handheld");
    }
    else
    {
        for (Clock& clock : g_clocks)
        {
            if (!clock.open) continue;
            const clocks::Module module = clocks::Module(&clock - g_clocks);
            clock.held.wanted = clocks::WantedHz(g_choice, module, std::getenv(clocks::kRows[module].setting));
            clock.held.system[Docked()] = clock.before;
            if (g_hocOpen)
                HocOverride(clock, clock.held.wanted);
            else
            {
                u32 now = 0;
                if (R_SUCCEEDED(clkrstSetClockRate(&clock.session, clock.held.wanted)))
                    clkrstGetClockRate(&clock.session, &now);
                // A rate between two of the table's lands on one of them: that is what is kept.
                if (now) clock.held.wanted = now;
            }
        }
        // Written before anything else can fail: a run the system ends now
        // leaves the next one this to give back.
        uint32_t set = 0;
        for (Clock& clock : g_clocks)
            if (clock.open) set |= loadboost::Bit(clocks::Module(&clock - g_clocks));
        g_clocksSet.store(set);
        WriteLeft(Holding());
        // hoc-clk sets an override on its next tick.
        for (int wait = 0; g_hocOpen && wait < 30; ++wait)
        {
            bool landed = true;
            for (Clock& clock : g_clocks)
            {
                u32 hz = 0;
                if (clock.open && clock.before != clock.held.wanted &&
                    R_SUCCEEDED(clkrstGetClockRate(&clock.session, &hz)) && hz == clock.before)
                    landed = false;
            }
            if (landed) break;
            svcSleepThread(50000000);
        }
        for (Clock& clock : g_clocks)
        {
            if (!clock.open) continue;
            clkrstGetClockRate(&clock.session, &clock.seen);
            at += std::snprintf(line + at, sizeof line - size_t(at), "%s%s %.1f -> %.1f MHz", at ? ", " : "",
                                ClockName(clock), clock.before / 1e6, clock.seen / 1e6);
        }
        LOGI("clocks: %s (%s, %s, chosen in MW2_CLOCKS%s; the console's own come back at exit)", line,
             Docked() ? "docked" : "handheld", clocks::Name(g_choice),
             g_hocOpen ? ", asked of Horizon-OC's hoc-clk" : "");
        if (g_hocOpen)
        {
            for (Clock& clock : g_clocks)
            {
                const clocks::Row& row = clocks::kRows[&clock - g_clocks];
                if (clock.open && clock.seen + 1000000 < clock.held.wanted && clock.seen < row.maxHz)
                    LOGW("clocks: hoc-clk holds the %s at %.1f MHz, under Nintendo's highest %.1f: its overlay's"
                         " Uncapped Clocks lifts its cap in the hand", row.name, clock.seen / 1e6, row.maxHz / 1e6);
            }
            if (const u32 top = HocTopMemoryHz(); top > 1600000000u)
                LOGW("clocks: Horizon-OC's loader overclocks the memory to %.1f MHz, and with that on the graphics"
                     " chip faulted mid-match (the Vulkan device lost) at any memory rate; mariko_emc_max_clock=1600000"
                     " in sdmc:/config/horizon-oc/config.ini turns it off at the next boot", top / 1e6);
            else if (top)
                LOGI("clocks: Horizon-OC's memory overclock is off (its rates go to %.1f MHz)", top / 1e6);
        }
        const char* turn = std::getenv("MW2_CLOCKS_TURN");
        const u32 asked = turn ? u32(std::strtoul(turn, nullptr, 10)) : 0;
        g_turnEvery = kTurnTool ? asked : 0;
        if (g_turnEvery)
        {
            LOGI("clocks: MW2_CLOCKS_TURN=%u: %s and the console's own take turns every %u world frames", g_turnEvery,
                 clocks::Name(g_choice), g_turnEvery);
            report::Variant("clocks: the chosen");
        }
        else if (asked)
            LOGW("clocks: MW2_CLOCKS_TURN is a measuring tool that this build does not have (-DAW_NX_CLOCKS_TURN=ON"
                 " makes one that does): %s for the whole run", clocks::Name(g_choice));
    }
    g_clockCheck = g_guardCheck = armGetSystemTick();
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
    // The load boost (runtime/load_boost.h): only where the player left the
    // clocks to the console -- no choice in MW2_CLOCKS, the handheld boost
    // among them, whose clocks.txt line a boost's would write over
    // (EnabledFor) -- and not told otherwise. The first raise is the
    // start-up's, now. The film boost runs beside it unless MW2_FILM_BOOST=0.
    const char* boost = std::getenv("MW2_LOAD_BOOST");
    if (!loadboost::Known(boost))
        LOGW("clocks: MW2_LOAD_BOOST=%s is not 0 or 1: the load boost stays on", boost);
    const char* film = std::getenv("MW2_FILM_BOOST");
    if (!loadboost::Known(film))
        LOGW("clocks: MW2_FILM_BOOST=%s is not 0 or 1: the film boost stays on", film);
    g_boost = loadboost::EnabledFor(setting, boost) && g_clocks[clocks::kCpu].open;
    const bool filmBoost = g_boost && loadboost::FilmOn(film) && g_clocks[clocks::kGpu].open &&
                           g_clocks[clocks::kMemory].open;
    if (g_boost)
    {
        LOGI("clocks: the load boost is on: the CPU goes to %.1f MHz, Nintendo's highest, while the game starts up,"
             " loads a level, plays a movie or shows an in-engine cutscene, and back to the console's own after"
             " (MW2_LOAD_BOOST=0 turns it off)",
             loadboost::RateHz(loadboost::kModule) / 1e6);
        if (filmBoost)
            LOGI("clocks: the film boost is on: while a movie with sound plays in the hand, the GPU goes to %.1f and"
                 " the memory to %.1f MHz as well, and back to the console's own after; docked they are not raised"
                 " (MW2_FILM_BOOST=0 turns it off)",
                 loadboost::RateHz(clocks::kGpu) / 1e6, loadboost::RateHz(clocks::kMemory) / 1e6);
        else
            LOGI("clocks: no film boost (%s)", !loadboost::FilmOn(film) ? "MW2_FILM_BOOST=0"
                                                                         : "the GPU's or the memory's clock cannot be reached");
        loadboost::Begin(filmBoost);
    }
    else
        LOGI("clocks: no load boost (%s)",
             !loadboost::EnabledFor(setting, nullptr) ? "the clocks were chosen in MW2_CLOCKS"
             : !loadboost::On(boost)                  ? "MW2_LOAD_BOOST=0"
                                                      : "the CPU's clock cannot be reached");
#endif
}

namespace
{
    // The rates once a give-back has landed, for the log. hoc-clk puts its
    // own rates back on its next tick (300 ms): until the CPU -- the graphics
    // chip where the CPU was not held -- leaves the game's rate, a second at
    // most.
    void SayGivenBack()
    {
        const bool docked = horizon::Docked();
        Clock& watched = g_clocks[clocks::kCpu].held.wanted ? g_clocks[clocks::kCpu] : g_clocks[clocks::kGpu];
        for (int wait = 0; g_hocOpen && watched.open && watched.held.wanted && wait < 20; ++wait)
        {
            u32 hz = 0;
            if (R_FAILED(clkrstGetClockRate(&watched.session, &hz)) || hz + 1000000 < watched.held.wanted) break;
            svcSleepThread(50000000);
        }
        char line[160];
        int at = 0;
        for (Clock& clock : g_clocks)
        {
            u32 hz = 0;
            if (clock.open) clkrstGetClockRate(&clock.session, &hz);
            at += std::snprintf(line + at, sizeof line - size_t(at), "%s%s %.1f", at ? ", " : "", ClockName(clock),
                                hz / 1e6);
        }
        LOGI("clocks: given back%s: %s MHz (%s)", g_hocOpen ? " to hoc-clk" : "", line,
             docked ? "docked" : "handheld");
    }

    // Everything the game holds of the clocks given back (PutClocksBack, every
    // clock), and said. With the clocks taken: the battery's guard has given
    // the choice up (RestoreClocks gives back the same way, the boosts' reports
    // between).
    void GiveClocksBack()
    {
        if (PutClocksBack(kAllClocks)) SayGivenBack();
    }
}

// First on every way out (crash_switch.cpp), before anything that may fail:
// the system's configuration for the hand as it was before the handheld
// boost; then hoc-clk's override back to the one in place before the game's
// (none, or the player's), or the system's latest own rate set again. An
// override the player changed in the overlay meanwhile is his, and stays.
// What the load boost and the film boost hold goes back the same way, and
// they take nothing again. A turn, a check or a boost's raise in flight on
// the pump's thread ends first, in milliseconds; the wait has an end because
// the thread on its way out may be the one that holds the clocks (a fault
// inside the check), and they are given back all the same.
// The sessions stay open; the process is ending.
void horizon::RestoreClocks()
{
    const bool taken = TakeClocks(1000);
    g_clocksEnding.store(true);
    loadboost::Stop();
    GiveHandheldBack();
    const bool held = PutClocksBack(kAllClocks);
    loadboost::Report();
    if (held) SayGivenBack();
    if (taken) LeaveClocks();
}

void horizon::ClocksFrame(bool world)
{
    if (world && g_turnEvery) g_turnFrames.fetch_add(1, std::memory_order_relaxed);
}

// The load boost's raise and give-back, and the film boost's
// (runtime/load_boost.h), through the clock code the max choice uses.
bool horizon::LoadBoost(bool raise, const char* why, uint32_t number, double seconds)
{
    return raise ? BoostRaise(why, number) : BoostGiveBack(why, number, seconds);
}

bool horizon::FilmBoost(bool raise, const char* why, uint32_t number, double seconds)
{
    return raise ? FilmRaise(why, number) : FilmGiveBack(why, number, seconds);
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
        // The process is a game's, taken over (hbloader on the Switch, kaiHEN
        // on the Switch 2). Ended without asking the system to close the
        // application, it was a crash to the HOME menu -- "The software was
        // closed because an error occurred." at every close from there,
        // after the game had exited cleanly (bo2-switch-port met the same).
        // ISelfController's Exit asks, as libnx's own exit does for a program
        // that is the application, and the system ends the process meanwhile.
        appletUnlockExit();
        if (R_SUCCEEDED(serviceDispatch(appletGetServiceSession_SelfController(), 0)))
            svcSleepThread(20'000'000'000ll);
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
