// The rest of what the runtime needs from Horizon: the start, the end, the
// applet's messages, the window and the network.
#include "horizon.h"
#include "clock_choice.h"
#include "../load_boost.h"
#include "home.h"
#include "home_watch.h"
#include "../platform.h"
#include "../log.h"
#include "../run.h"
#include "../online/service.h"
#include "../install/launch_data.h"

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
#include <mutex>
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

    int64_t SteadyMs() { return int64_t(armTicksToNs(armGetSystemTick()) / 1000000ull); }

    // What the file says now ("" with none): a give-back whose clocks stay
    // named until hoc-clk is seen to have taken them writes nothing anew.
    // A fixed buffer and no std::string: the way out after a fault comes
    // through here on the faulting thread, where the heap is not to be
    // trusted, and with the file as it should be it then only compares.
    char g_leftText[clocks::kLeftBytes]{};

    void WriteLeft(const clocks::Left& left)
    {
        char text[clocks::kLeftBytes];
        const size_t size = clocks::Write(left, text, sizeof text);
        if (std::strcmp(text, g_leftText) == 0) return;
        if (FILE* file = std::fopen(LeftFile(), "w"))
        {
            std::fwrite(text, 1, size, file);
            std::fclose(file);
            std::memcpy(g_leftText, text, sizeof text);
        }
    }

    void RemoveLeft()
    {
        std::remove(LeftFile());
        g_leftText[0] = 0;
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
    // The give-backs asked of hoc-clk that no look has yet shown taken
    // (clock_choice.h's HocGiveBack), a clock each.
    clocks::HocGiveBack g_hocGiven[clocks::kModules];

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

    // What clocks.txt says: the clocks the game holds, and those it has
    // asked hoc-clk to take back and not yet seen taken.
    clocks::Left Holding()
    {
        clocks::Left left;
        left.hoc = g_hocOpen;
        left.docked = horizon::Docked();
        const uint32_t held = g_clocksSet.load();
        for (int m = 0; m < clocks::kModules; m++)
        {
            if (held & loadboost::Bit(clocks::Module(m)))
            {
                left.system[m] = g_hocOpen ? g_hocBefore[m] : g_clocks[m].held.system[left.docked];
                left.set[m] = g_clocks[m].held.wanted;
            }
            else if (g_hocOpen)
                g_hocGiven[m].Name(left, clocks::Module(m));
        }
        return left;
    }

    // clocks.txt as Holding has it, and none once that names no clock.
    void KeepLeft()
    {
        const clocks::Left left = Holding();
        if (left.set[clocks::kCpu] || left.set[clocks::kGpu] || left.set[clocks::kMemory]) WriteLeft(left);
        else RemoveLeft();
    }

    // MW2_CLOCKS=gpu384 and gpu460, the launcher's two handheld boosts: the
    // graphics chip at 384 or 460.8 MHz instead of 307.2 while the console is
    // in the hand. Each is the system's own configuration for a game that asks
    // (clock_choice.h's HandheldAsked), asked of apm for the hand alone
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
    std::atomic<bool> g_handheldHeld{ false };
    u32 g_handheldBefore = 0, g_handheldAsked = 0;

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

    // `asked`: one of clock_choice.h's handheld configurations. True: the
    // system holds the game's request, which is to be given back.
    bool AskHandheld(u32 asked)
    {
        u32 before = 0;
        Result rc = apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, &before);
        if (R_FAILED(rc) || !before)
        {
            LOGW("clocks: the handheld boost is asked of the system's apm, which does not answer (result %08X): the"
                 " console's own clocks", unsigned(rc));
            return false;
        }
        if (before == asked)
        {
            LOGI("clocks: the handheld boost: the system's configuration for the hand is %08X already; nothing is"
                 " asked, and nothing is given back at exit", unsigned(before));
            return false;
        }
        clocks::Left left;
        left.apm = true;
        left.before = before;
        left.asked = asked;
        // Written before it is asked: a run the system ends in between is
        // undone as one that had asked.
        g_handheldBefore = before;
        g_handheldAsked = asked;
        g_handheldHeld.store(true);
        WriteLeft(left);
        rc = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, asked);
        if (R_FAILED(rc))
        {
            g_handheldHeld.store(false);
            RemoveLeft();
            LOGW("clocks: the system's apm does not take the handheld configuration %08X (result %08X%s): the"
                 " console's own clocks", unsigned(asked), unsigned(rc),
                 horizon::Docked() ? ", asked while docked" : "");
            return false;
        }
        const u32 wanted = clocks::Find(asked)->gpuHz;
        if (horizon::Docked())
        {
            LOGI("clocks: the handheld boost is asked of the system (apm configuration %08X for the hand, %08X before"
                 " it): docked, nothing changes now; in the hand it is the GPU at %.1f MHz",
                 unsigned(asked), unsigned(before), wanted / 1e6);
            return true;
        }
        u32 took = 0;
        const u32 hz = GpuOnce(wanted, false, 1500, took);
        if (Near(hz, wanted))
            LOGI("clocks: the handheld boost is asked of the system (apm configuration %08X for the hand, %08X before"
                 " it): the GPU at %.1f MHz %u ms on, with %08X in place by the system's word",
                 unsigned(asked), unsigned(before), hz / 1e6, took, unsigned(InPlace()));
        else
            LOGW("clocks: the handheld boost is asked of the system (apm configuration %08X for the hand, %08X before"
                 " it) and the GPU is at %.1f MHz, not %.1f, %u ms on, with %08X in place by the system's word: %s",
                 unsigned(asked), unsigned(before), hz / 1e6, wanted / 1e6, took, unsigned(InPlace()),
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
        RemoveLeft();
        if (horizon::Docked())
        {
            LOGI("clocks: given back to the system: its handheld configuration %08X again (docked: no clock changes)",
                 unsigned(g_handheldBefore));
            return;
        }
        // Read back for the log: until the GPU leaves the boost's rate, a
        // second at most.
        u32 took = 0;
        const u32 hz = GpuOnce(clocks::Find(g_handheldAsked)->gpuHz, true, 1000, took);
        LOGI("clocks: given back to the system: its handheld configuration %08X again; the GPU at %.1f MHz %u ms on",
             unsigned(g_handheldBefore), hz / 1e6, took);
    }

    // Gives back what the game holds of the clocks in `mask` (a bit each,
    // load_boost.h's Bit): hoc-clk's override to the one in place before the
    // game's (none, or the player's, and one the player changed since stays
    // his), a rate set through clkrst to the system's latest own. A clock it
    // did not take is the system's and is not touched. False: it held none of
    // them. First on every way out (RestoreClocks, every clock), and when the
    // load boost or the film boost ends (theirs). What is asked of hoc-clk
    // stays in clocks.txt until a look a tick later has shown it taken
    // (ConfirmGiveBacks); the file goes once the game holds nothing.
    bool PutClocksBack(uint32_t mask)
    {
        const uint32_t mine = g_clocksSet.fetch_and(~mask) & mask;
        if (!mine) return false;
        const bool docked = horizon::Docked();
        u32 now[clocks::kModules]{};
        const bool read = g_hocOpen && ReadHocOverrides(now);
        for (Clock& clock : g_clocks)
        {
            const clocks::Module module = clocks::Module(&clock - g_clocks);
            if (!(mine & loadboost::Bit(module)) || !clock.open || !clock.held.wanted) continue;
            const u32 before = g_hocBefore[module];
            if (g_hocOpen)
            {
                if (!read || clocks::GiveBackHoc(clock.held.wanted, before, now[module]))
                {
                    HocOverride(clock, before);
                    g_hocGiven[module].Asked(clock.held.wanted, before, SteadyMs());
                }
            }
            else if (const u32 hz = clocks::GiveBack(clock.held, docked))
                clkrstSetClockRate(&clock.session, hz);
        }
        KeepLeft();
        return true;
    }

    // The look a tick after a give-back was asked of hoc-clk (clock_choice.h's
    // HocGiveBack): the game's rate still shown there is asked away once
    // more, and clocks.txt goes once nothing of the game's is left. `wait`:
    // until the looks are due and have shown the end, on the way behind the
    // HOME menu and on the way out, after which no frame comes to look again.
    void ConfirmGiveBacks(bool wait)
    {
        if (!g_hocOpen) return;
        for (;;)
        {
            int64_t soonest = -1, latest = -1;
            const int64_t from = SteadyMs();
            for (const clocks::HocGiveBack& given : g_hocGiven)
            {
                const int64_t in = given.DueIn(from);
                if (in < 0) continue;
                soonest = soonest < 0 ? in : std::min(soonest, in);
                latest = std::max(latest, in);
            }
            if (latest < 0) return;
            if (wait)
            {
                if (latest > 0) svcSleepThread(latest * 1000000ll);
            }
            else if (soonest > 0)
                return;
            u32 shown[clocks::kModules]{};
            // Not readable: clocks.txt stays, for the next start.
            if (!ReadHocOverrides(shown)) return;
            const int64_t now = SteadyMs();
            bool again = false;
            for (Clock& clock : g_clocks)
            {
                const clocks::Module module = clocks::Module(&clock - g_clocks);
                clocks::HocGiveBack& given = g_hocGiven[module];
                if (given.DueIn(now) != 0) continue;
                u32 value = 0;
                switch (given.Look(shown[module], now, value))
                {
                case clocks::HocGiveBack::Seen::Gone:
                    break;
                case clocks::HocGiveBack::Seen::AskAgain:
                    HocOverride(clock, value);
                    again = true;
                    LOGW("clocks: hoc-clk still showed the game's %s override of %.1f MHz a tick after it was asked"
                         " to take it back; asked again (request %d)",
                         ClockName(clock), shown[module] / 1e6, given.Asks());
                    break;
                case clocks::HocGiveBack::Seen::Left:
                    LOGW("clocks: hoc-clk still shows the game's %s override of %.1f MHz, asked %d times to take it"
                         " back; clocks.txt is kept, and the next start asks again",
                         ClockName(clock), shown[module] / 1e6, given.Asks());
                    break;
                }
            }
            KeepLeft();
            if (!again || !wait) return;
        }
    }

    // The load boost and the film boost (runtime/load_boost.h): the CPU, and
    // while a level loads or a movie with sound plays in the hand the
    // graphics chip and the memory, at Nintendo's highest, taken and given
    // back with the code above and SetClocks's, so they are held, kept,
    // written to clocks.txt and given back on every way out as the max
    // choice's clocks are. They may run when the player left the clocks to
    // the console; g_clocksEnding: RestoreClocks has run, and nothing is
    // taken again.
    bool g_boost = false;
    std::atomic<bool> g_clocksEnding{ false };
    bool g_boostHocTried = false;
    uint32_t g_boostHeld = 0;     // the clocks a boost holds now, a bit each
    uint32_t g_boostDenied = 0;   // the clocks whose override was found to be the player's (said once)
    // hoc-clk's overrides as the player set them, remembered from before the
    // boost raised anything (load_boost.h's PlayersClock): what hoc-clk shows
    // right after a give-back is still the boost's own rate.
    loadboost::PlayersClock g_boostPlayer[clocks::kModules];

    // The overrides hoc-clk held before the game's, which a give-back asks
    // for again: what it shows, less a last run's leftover that this start
    // has asked it to drop and that it shows until its next tick
    // (PutBackLeft, PlayersClock's Undone).
    bool ReadHocBefore(u32 out[clocks::kModules])
    {
        if (!ReadHocOverrides(out)) return false;
        for (int m = 0; m < clocks::kModules; m++) out[m] = g_boostPlayer[m].Before(out[m]);
        return true;
    }

    u64 g_boostGaveAt[clocks::kModules]{};   // armGetSystemTick of the last give-back asked of hoc-clk
    // The clocks' state is the presenter's (KeepClocks, the boosts' rules)
    // and the HOME menu's thread's (WatchHome's give-back): one at a time.
    std::mutex g_clockLock;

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
                g_hocGiven[module].Raised();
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
        // The way out began on another thread while this raise was on its
        // way (a fault or an exit there: RestoreClocks waits for no lock,
        // as the thread it runs on may be the one that holds it). Its
        // give-back may have gone out before the requests above, and the
        // last request is the one that stays: so the thread that asked for
        // the raise takes it back itself, and looks at it as every way out
        // does. RestoreClocks stores g_clocksEnding before it gives back,
        // and this reads it after the raise is asked: in whichever order
        // the two threads ran, a give-back follows the raise
        // (clock_choice.h's RaisedIntoTheEnd, every order in
        // tests/clock_choice_test.cpp).
        if (clocks::RaisedIntoTheEnd(g_clocksEnding, g_clocksSet, take))
        {
            PutClocksBack(take);
            ConfirmGiveBacks(true);
            LOGW("clocks: the game began to end while a raise was on its way (%s): taken back at once", line);
            line[0] = 0;
            return 0;
        }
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

    uint32_t FilmRaise(const char* why, uint32_t number)
    {
        char line[160];
        const uint32_t taken = BoostTake(loadboost::kFilmModules, line, sizeof line);
        if (taken)
            LOGI("clocks: raised for %s (film raise %u): %s%s", why, number, line,
                 g_hocOpen ? ", asked of Horizon-OC's hoc-clk" : "");
        return taken;
    }

    uint32_t FilmGiveBack(const char* why, uint32_t number, double seconds)
    {
        char line[160];
        const uint32_t given = BoostReturn(loadboost::kFilmModules, line, sizeof line);
        if (given) LOGI("clocks: given back, %s (film raise %u): %s MHz again, held %.1f s", why, number, line, seconds);
        return given;
    }

    // clocks.txt at the start: the last run changed the clocks and the
    // system ended it before it gave them back. hoc-clk's override goes back
    // to the one before that run's, and a clock set through clkrst to the
    // system's rate, each only where it is still that run's
    // (clock_choice.h's UndoHoc and Undo). Done whatever this run's choice:
    // it is the last run's exit, finished.
    void PutBackLeft()
    {
        FILE* file = std::fopen(LeftFile(), "r");
        if (!file) return;
        char text[160]{};
        std::fread(text, 1, sizeof text - 1, file);
        std::fclose(file);
        RemoveLeft();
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
                    g_boostPlayer[module].Undone(now[module], before);
                    // What BoostTake's "given back ... ms ago" counts from.
                    g_boostGaveAt[module] = armGetSystemTick();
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

    // The boosts' rules are asked every pass of the presenter's loop
    // (runtime/load_boost.h); the rest is at most once every two seconds. The
    // console's own rates and hoc-clk's are only logged as they change; what
    // the system put back over the game's -- after sleep, or the console
    // docked or taken out -- is set again, and its rate is the one given back
    // at exit. A clock the game did not take (the load boost holds the CPU
    // alone, the film boost the graphics chip and the memory beside it) is
    // the system's, and is only followed.
    void KeepClocks()
    {
        if (!g_clkrst) return;
        std::lock_guard lock(g_clockLock);
        const u64 now = armGetSystemTick();
        if (g_powerEvery && now - g_powerLast >= g_powerEvery)
        {
            g_powerLast = now;
            LogPower();
        }
        if (g_boost) loadboost::Poll();
        // Not once the way out has begun: it looks at its give-backs itself,
        // on its own thread, and two threads must not work on one look.
        if (!g_clocksEnding.load()) ConfirmGiveBacks(false);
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
        const bool holding = g_clocksSet.load() && !g_hocOpen;
        bool moved = false;
        for (Clock& clock : g_clocks)
        {
            u32 hz = 0;
            if (!clock.open || R_FAILED(clkrstGetClockRate(&clock.session, &hz))) continue;
            if (!holding)
            {
                if (hz != clock.seen && g_clockChanges < 40)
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
            const bool again = clocks::Observe(clock.held, docked, hz);
            moved |= clock.held.system[docked] != was.system[docked];
            // Given back meanwhile (RestoreClocks, on the way out): nothing more.
            if (!again || !(g_clocksSet.load() & loadboost::Bit(clocks::Module(&clock - g_clocks)))) continue;
            clkrstSetClockRate(&clock.session, clock.held.wanted);
            LOGI("clocks: the system had the %s at %.1f MHz; %.1f again", ClockName(clock), hz / 1e6,
                 clock.held.wanted / 1e6);
        }
        if (moved && g_clocksSet.load()) WriteLeft(Holding());
    }

    // ---- the HOME menu (home_watch.h) --------------------------------------
    //
    // Once a boost may hold a clock, the applet's messages are a thread's own
    // (horizon::Pump leaves them): a present the HOME menu holds up does not
    // hold them up too, and what the boosts hold is given back in the pass
    // that hears of the HOME menu, before the system is let suspend the game.
    std::atomic<bool> g_watching{ false };

    // The time the process has spent suspended, up to a constant; -1 where
    // the system does not count it.
    int64_t SuspendedMs()
    {
        u64 active = 0;
        if (R_FAILED(appletGetProgramTotalActiveTime(&active))) return -1;
        return int64_t((armTicksToNs(armGetSystemTick()) - active) / 1000000ull);
    }

    // The game is going behind the HOME menu: under the clocks' lock, so that
    // the presenter's pass cannot come between, horizon::InFocus says so and
    // what the boosts hold goes back in this pass (the rules give back both
    // holds at once with the game not in front). Then the clocks are read
    // until what was given back -- now, or in the second before by the
    // presenter -- has left the boost's rate (hoc-clk puts it in place at its
    // next tick, 300 ms on; through clkrst at once), a second at most, and the
    // log says what they are as the system is let suspend the game. Returns
    // whether the game was in front.
    bool GiveBackForHome()
    {
        std::lock_guard lock(g_clockLock);
        const bool was = g_focus.exchange(false, std::memory_order_relaxed);
        const uint32_t held = g_boostHeld;
        if (g_boost) loadboost::Poll();
        uint32_t given = held & ~g_boostHeld;
        const u64 from = armGetSystemTick();
        for (int m = 0; m < clocks::kModules; m++)
            if (g_boostGaveAt[m] && from - g_boostGaveAt[m] < armNsToTicks(1000000000ull))
                given |= loadboost::Bit(clocks::Module(m));
        for (int wait = 0; given && wait < 20; ++wait)
        {
            bool landed = true;
            for (Clock& clock : g_clocks)
            {
                const clocks::Module module = clocks::Module(&clock - g_clocks);
                u32 hz = 0;
                if ((given & loadboost::Bit(module)) && clock.open &&
                    R_SUCCEEDED(clkrstGetClockRate(&clock.session, &hz)) && hz + 1000000 >= loadboost::RateHz(module))
                    landed = false;
            }
            if (landed) break;
            svcSleepThread(50000000);
        }
        // Within a tick of the raise hoc-clk had yet to show it, and no rate
        // had risen for the loop above to see fall: the look a tick after the
        // give-back is taken here, as no frame comes once the system has
        // suspended the game.
        ConfirmGiveBacks(true);
        char hocText[80] = "";
        u32 hocNow[clocks::kModules]{};
        if (g_hocOpen && ReadHocOverrides(hocNow))
            std::snprintf(hocText, sizeof hocText, "; hoc-clk's overrides %.1f / %.1f / %.1f MHz (0: none)",
                          hocNow[clocks::kCpu] / 1e6, hocNow[clocks::kGpu] / 1e6, hocNow[clocks::kMemory] / 1e6);
        char rates[96];
        int at = 0;
        for (Clock& clock : g_clocks)
        {
            u32 hz = 0;
            if (clock.open) clkrstGetClockRate(&clock.session, &hz);
            at = Say(rates, sizeof rates, at, "%s%s %.1f", at ? ", " : "", ClockName(clock), hz / 1e6);
        }
        if (given)
            LOGI("clocks: behind the HOME menu: %s MHz, read %.0f ms after the give-back%s; the system may suspend"
                 " the game now", rates, armTicksToNs(armGetSystemTick() - from) / 1e6, hocText);
        else
            LOGI("clocks: behind the HOME menu: %s MHz, nothing raised%s; the system may suspend the game now", rates,
                 hocText);
        return was;
    }

    void AskHandling(homewatch::Handling handling)
    {
        const bool told = handling == homewatch::Handling::NoSuspend;
        const Result rc = appletSetFocusHandlingMode(told ? AppletFocusHandlingMode_NoSuspend
                                                          : AppletFocusHandlingMode_SuspendHomeSleep);
        if (R_FAILED(rc))
            LOGW("focus: the system could not be asked %s behind the HOME menu (result %08X)",
                 told ? "to tell the game and let it run" : "to suspend the game", unsigned(rc));
    }

    void WatchHome(void*)
    {
        Event* messages = appletGetMessageEvent();
        homewatch::Watch watch;
        auto focus = homewatch::Focus(appletGetFocusState());
        int64_t lookIn = -1, awayAt = -1;
        bool suspended = false;
        for (;;)
        {
            const Result waited = eventWait(messages, lookIn < 0 ? UINT64_MAX : u64(lookIn) * 1000000ull);
            if (R_FAILED(waited) && R_VALUE(waited) != KERNELRESULT(TimedOut))
            {
                LOGW("focus: the applet's messages cannot be waited for (result %08X); the presenter reads them again",
                     unsigned(waited));
                g_watching.store(false, std::memory_order_release);
                return;
            }
            bool heard = false;
            u32 message = 0;
            while (R_SUCCEEDED(appletGetMessage(&message)))
            {
                heard = true;
                if (!appletProcessMessage(message)) g_running.store(false, std::memory_order_relaxed);
                if (message == AppletMessage_FocusStateChanged) focus = homewatch::Focus(appletGetFocusState());
            }
            // Closing (the HOME menu's Close Software): nothing more is asked of the system.
            if (!g_running.load(std::memory_order_relaxed))
            {
                lookIn = -1;
                continue;
            }
            // Woken with nothing to read and no look due.
            if (R_SUCCEEDED(waited) && !heard && lookIn < 0)
            {
                svcSleepThread(5000000);
                continue;
            }
            for (;;)
            {
                const int64_t now = SteadyMs();
                const homewatch::Step step = watch.Update(focus, now, SuspendedMs());
                const bool was = step.giveBack ? GiveBackForHome() : g_focus.exchange(step.front, std::memory_order_relaxed);
                if (was && !step.front) awayAt = now;
                suspended |= step.back;
                if (step.gaveUp)
                    LOGW("focus: the system has not suspended the game %.0f s after it was asked to",
                         double(homewatch::kGiveUpMs) / 1000.0);
                if (!was && step.front && awayAt >= 0)
                {
                    LOGI("focus: in front again, %.1f s after the HOME menu%s", double(now - awayAt) / 1000.0,
                         suspended ? "" : " (the game was not suspended)");
                    awayAt = -1;
                    suspended = false;
                }
                if (step.ask)
                {
                    if (step.handling == homewatch::Handling::SuspendHomeSleep) watch.Asking(SteadyMs(), SuspendedMs());
                    AskHandling(step.handling);
                }
                lookIn = step.lookInMs;
                if (!step.readAgain) break;
                // The focus as the system has it now (libnx reads it as for its message).
                appletProcessMessage(AppletMessage_FocusStateChanged);
                focus = homewatch::Focus(appletGetFocusState());
            }
        }
    }

    // Once a boost may hold a clock: the system asked to tell the game of the
    // HOME menu and let it run until it has given back, and the applet's
    // messages read by WatchHome.
    void StartHomeWatch()
    {
        if (appletGetAppletType() != AppletType_Application) return;
        if (const Result rc = appletSetFocusHandlingMode(AppletFocusHandlingMode_NoSuspend); R_FAILED(rc))
        {
            LOGW("focus: the system cannot be asked to tell the game of the HOME menu (result %08X): what a boost holds"
                 " may stay raised behind it", unsigned(rc));
            return;
        }
        g_watching.store(true, std::memory_order_release);
        if (!platform::StartThread(&WatchHome, nullptr, 64 * 1024, "HOME watch"))
        {
            g_watching.store(false, std::memory_order_release);
            appletSetFocusHandlingMode(AppletFocusHandlingMode_SuspendHomeSleep);
            return;
        }
        LOGI("focus: the game hears of the HOME menu before the system suspends it there: what the boosts hold is given"
             " back and read back first");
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
    // The title draws near opaque surfaces twice, their depth first. That
    // spares a console's pixels; here the draws cost more than the pixels:
    // 510 of 2766 of them and 1.5 ms of 30.6 in a Terrace match, on the same
    // stretch of play (gpu/depth_prepass.h). MW2_DEPTH_PREPASS=near keeps it.
    setenv("MW2_DEPTH_PREPASS", "none", 0);
    // A map's own fixed models under 24 of 720 lines tall are not drawn: 168
    // draws and 0.8 ms of Terrace's frame, 277 and 1.4 of Exo Zombies'
    // (small_models.h). MW2_SMALL_MODELS=0 draws them.
    setenv("MW2_SMALL_MODELS", "24", 0);
    // What to stream is worked out every second frame: 0.7 ms of Terrace's
    // (stream_rate.cpp). MW2_STREAM_EVERY=1 is the console's.
    setenv("MW2_STREAM_EVERY", "2", 0);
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
    if (std::strcmp(std::getenv("MW2_ADAPTIVE"), "0") != 0)
        setenv("MW2_LOD_BIAS", "4", 0);
#if !defined(AW_TITLE_MP)
    // .env is the multiplayer's as well (the launcher writes one for both);
    // the campaign plays with no network, as the Android app's does.
    for (const char* name : { "MW2_NETWORK", "MW2_SERVER", "MW2_SERVER_PASSWORD", "MW2_LIVE", "MW2_BOTS" })
        unsetenv(name);
    // The graphics chip is what holds the campaign's heavy views back: the frame
    // Induction's first checkpoint holds under its dialog, in the drop pod, took
    // 57.8 ms of the chip at the console's own clock (18 fps). Three levers that
    // leave the picture as it was, measured on the console taking turns in one
    // launch on that same frame: a draw wholly outside the view is not made
    // (MW2_VIEW_CULL, -8.65 ms), the post effects run at the scene's size and
    // are stretched over the frame once (MW2_POST_SCENE, -3.7 ms), and the
    // colour table in one pass with no clear of an untouched depth target
    // (MW2_CHIP_CUTS, -0.9 ms): 44.6 ms and 23 fps together. Where the
    // renderer's thread holds the frame back instead (the street below the
    // owner's checkpoint, 31 fps) the rate stays as it was. The multiplayer
    // programs' own measurements are with their defaults, below. A line in
    // .env with 0 turns each off.
    setenv("MW2_VIEW_CULL", "1", 0);
    setenv("MW2_POST_SCENE", "1", 0);
    setenv("MW2_CHIP_CUTS", "all", 0);
    // A vertex shader drawn in the form made for its draw: the interpolators
    // its pixel shader reads and no others, no record or point size where
    // nothing takes them, no window transform where the viewport's is on
    // (MW2_LEAN_VS, renderer_draw.cpp). Writing every output from every vertex
    // was most of a vertex's cost on the console: the frame Induction's first
    // checkpoint holds went from 46.6 to 39.3 ms of the chip (22 to 26 fps)
    // and Atlas's funeral 21.6 to 19.1 (46 to 50 fps), with the same picture
    // (8 Dec 2026): the trees' leaves above the grave, a form's pipeline being
    // drawn only as its optimised link (FormPipeline), and the drop pod's crew
    // close-up, a form's work waiting behind every fast link's (job_order.h).
    // 0 in .env turns it off.
    setenv("MW2_LEAN_VS", "1", 0);
    // The renderer's own thread, which holds the frames back where the chip
    // does not (at Nintendo's highest clocks, or the chip raised in the hand):
    // measured on the console taking turns in one launch at the street and at
    // Atlas's funeral, December 2026, each the renderer's time a frame.
    // Let-go textures destroyed on a thread of their own
    // (MW2_TEXTURE_DESTROYER, -0.7 ms at the street, where the title streams a
    // texture or two a frame), a texture rewritten in a few pages taken as
    // changed without signing all of it (MW2_TEXTURE_TRUST_WATCH, -1.0 ms at
    // Atlas), the write watch asked sixteen pages at a time (MW2_WATCH_WIDE,
    // -0.5 ms), and the cull's least and kept indices following whichever of
    // the thread and the chip holds the frames back (MW2_BALANCE: -2.1 ms at
    // Atlas, -1 to -1.5 at the street, on the thread's side). All of them,
    // against none: the street 34.7 -> 28.5 ms and 27.7 -> 30.1 fps, Atlas
    // 17.7 -> 13.9 ms and 49.8 -> 53.6 fps, the chip's time +0.1 ms, the same
    // picture. At the console's own clocks the street is the chip's (40.8 ms
    // of it against 33 of the thread), and the balance stayed on its side.
    setenv("MW2_TEXTURE_DESTROYER", "1", 0);
    setenv("MW2_TEXTURE_TRUST_WATCH", "1", 0);
    setenv("MW2_WATCH_WIDE", "1", 0);
    setenv("MW2_BALANCE", "1", 0);
    // The scene's part sharpened at its own size before its stretch over the
    // frame, where the chip has room for it (MW2_SCENE_SHARPEN,
    // renderer_postscene.cpp): walls and the ground crisper at 58 to 84% of
    // the scene's width. Measured on the console in the hand, December 2026:
    // 0.45 ms of the chip a frame; Induction's street, where the title's
    // threads set the pace, 35.8 frames a second in play against 35.6
    // without, and where the chip sets it (Atlas's play, 48 frames a second)
    // it waits for room the chip does not have. 0 in .env turns it off.
    setenv("MW2_SCENE_SHARPEN", "40", 0);
#else
    // The multiplayer programs and Exo Zombies (awmp, awmp17). The graphics
    // chip holds their frames back at the console's own clocks as well, so
    // they take three of the campaign's levers: the vertex shaders' forms
    // (MW2_LEAN_VS, above), the post effects at the scene's size
    // (MW2_POST_SCENE) and the colour table in one pass with no clear of a
    // depth target nothing was drawn into (MW2_CHIP_CUTS). Measured on the
    // console taking turns, the three and none, in one launch (handheld,
    // 14 December 2026, 47 and 77 cycles of turns): Exo Zombies' Outbreak
    // 6.6 +- 0.9 ms off the chip's 28.5 a frame and 2.3 +- 0.9 off the
    // frame's 30.3, the seconds under 30 frames a second 44% to 27%;
    // multiplayer on Terrace and Retreat 3.7 +- 0.3 ms off the chip's 18.9
    // and 0.6 +- 0.3 off the frame's 21.4, its slowest seconds not faster,
    // where the renderer's own thread holds the frame back. No draw is left
    // out or added, and the forms and the colour table change nothing at
    // rest; the post effects at the scene's size move the picture, 0.6 to 1.1
    // pixels up and to the left, to where a whole-size scene puts it (frames
    // the game dumped standing still with the scene at 58% of its width). Not
    // measured lever by lever in play: single-lever turns drew scenes of
    // other sizes than the turns they were compared with. 0 in .env turns
    // each off.
    setenv("MW2_LEAN_VS", "1", 0);
    setenv("MW2_POST_SCENE", "1", 0);
    setenv("MW2_CHIP_CUTS", "all", 0);
    // The renderer's own thread holds the multiplayer's frames back where a
    // view is heavy in draws: standing on Terrace at the console's own clocks
    // it took 33.9 ms a frame against the chip's 25.6 (2826 draws). Sampled
    // there (MW2_PROFILE=2), no stage of it is a large one: textures looked
    // up and bound 6.3 ms, constants and vertex data 5.7, indices converted
    // 3.0, let-go images destroyed 0.8. Two levers for it: draws keep their
    // indices from frame to frame (MW2_INDEX_CACHE) and let-go textures are
    // destroyed on a thread of their own (MW2_TEXTURE_DESTROYER). The kept
    // indices followed MW2_BALANCE here before, and in Exo Zombies' first
    // round, the thread about level with the chip, the balance never turned
    // them on (a fifth over in two windows of play is its rule). Always kept,
    // standing there at the console's own clocks, four alternated pairs of
    // launches, 23 December 2026: the thread 28.0 -> 26.9 ms a frame (its own
    // work 26.7 -> 24.7), 34.6 -> 35.4 frames a second, the chip's 26 ms as
    // before, and no picture difference seen in the screenshots. Multiplayer
    // was not compared in pairs this way. 0 in .env turns each off, and
    // MW2_BALANCE=1 there has the indices follow the balance again.
    setenv("MW2_INDEX_CACHE", "1", 0);
    setenv("MW2_TEXTURE_DESTROYER", "1", 0);
    // The write watch asks sixteen pages at a time here as in the campaign
    // (MW2_WATCH_WIDE, docs/switches.md): asked a page at a time, its tables
    // were about 8% of the ring consumer's running samples in a profile of
    // Exo Zombies at the highest clocks (115 s long, about 67 s of it play,
    // 22 December 2026). In that run the thread held the frame: 18.6 ms of
    // its 19.8, the chip's 15.2, the game's own figures over 97 s of play.
    // The answers are the same ones. What it gives here is not measured. 0
    // in .env turns it off.
    setenv("MW2_WATCH_WIDE", "1", 0);
    // Left off, measured in turns of 45 frames inside one launch at stock
    // clocks (29 December 2026): MW2_TEXTURE_TRUST_WATCH made no difference
    // (+0.06 +- 0.05 ms a frame at the Terrace, -0.13 +- 0.14 in Exo
    // Zombies), and MW2_VIEW_CULL over it cost the renderer's thread 1.6 ms
    // at the Terrace (Zombies +0.3 +- 0.2).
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
#if defined(MW2_SWITCH2)
    return;
#else
    // MW2_CLOCKS (clock_choice.h): the console's own unless the player chose
    // Nintendo's highest ("max") or the overclock ("oc").
    if (g_clkrst) return;
    const char* setting = std::getenv("MW2_CLOCKS");
    g_choice = clocks::Parse(setting);
    if (!clocks::Known(setting))
        LOGW("clocks: MW2_CLOCKS=%s is not console, gpu384, gpu460, max or oc: the console's own clocks", setting);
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
    char line[200];
    int at = 0;
    bool leave = g_choice == clocks::Choice::Console;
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
        if (g_hocOpen && !ReadHocBefore(g_hocBefore))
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
    const u32 configuration = clocks::HandheldAsked(setting);
    const bool handheld = configuration && AskHandheld(configuration);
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
    }
    g_clockCheck = armGetSystemTick();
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
    // The load boost (runtime/load_boost.h): only where the player left the
    // clocks to the console, and not told otherwise. The first raise is the
    // start-up's, now. The film boost runs beside it unless MW2_FILM_BOOST=0,
    // and in the campaign the sharper cutscene unless MW2_CUTSCENE_SHARP=0
    // and performance mode if MW2_PERFORMANCE=1.
    const char* boost = std::getenv("MW2_LOAD_BOOST");
    if (!loadboost::Known(boost))
        LOGW("clocks: MW2_LOAD_BOOST=%s is not 0 or 1: the load boost stays on", boost);
    const char* film = std::getenv("MW2_FILM_BOOST");
    if (!loadboost::Known(film))
        LOGW("clocks: MW2_FILM_BOOST=%s is not 0 or 1: the film boost stays on", film);
    const char* sharpness = std::getenv("MW2_CUTSCENE_SHARP");
    if (!loadboost::Known(sharpness))
        LOGW("clocks: MW2_CUTSCENE_SHARP=%s is not 0 or 1: the sharper cutscene stays on", sharpness);
    const char* performance = std::getenv("MW2_PERFORMANCE");
    if (!loadboost::Known(performance))
        LOGW("clocks: MW2_PERFORMANCE=%s is not 0 or 1: performance mode is on", performance);
    g_boost = loadboost::Enabled(g_choice, boost) && g_clocks[clocks::kCpu].open;
    const bool chipAndMemory = g_clocks[clocks::kGpu].open && g_clocks[clocks::kMemory].open;
    const bool filmBoost = g_boost && loadboost::FilmOn(film) && chipAndMemory;
#if defined(AW_TITLE_MP)
    // The multiplayer's programs have no word for an in-engine cutscene
    // (load_boost.cpp), and performance mode was measured in the campaign
    // alone.
    const bool sharp = false, play = false;
#else
    const bool sharp = g_boost && loadboost::SharpOn(sharpness) && chipAndMemory;
    const bool play = g_boost && loadboost::PerformanceOn(performance) && chipAndMemory;
#endif
    if (g_boost)
    {
        LOGI("clocks: the load boost is on: the CPU goes to %.1f MHz, Nintendo's highest, while the game starts up,"
             " loads a level, plays a movie or shows an in-engine cutscene, and back to the console's own after"
             " (MW2_LOAD_BOOST=0 turns it off)",
             loadboost::RateHz(loadboost::kModule) / 1e6);
        if (filmBoost)
            LOGI("clocks: the film boost is on: while a level loads or a movie with sound plays in the hand, the GPU"
                 " goes to %.1f and the memory to %.1f MHz as well, and back to the console's own after; docked they"
                 " are not raised (MW2_FILM_BOOST=0 turns it off)",
                 loadboost::RateHz(clocks::kGpu) / 1e6, loadboost::RateHz(clocks::kMemory) / 1e6);
        else
            LOGI("clocks: no film boost (%s)", !loadboost::FilmOn(film) ? "MW2_FILM_BOOST=0"
                                                                         : "the GPU's or the memory's clock cannot be reached");
#if !defined(AW_TITLE_MP)
        if (sharp)
            LOGI("clocks: the sharper cutscene is on: while an in-engine cutscene plays in the hand, the GPU goes to"
                 " %.1f and the memory to %.1f MHz as for a movie and the scene is drawn larger than in play, up to"
                 " its whole size; back to the console's own after; docked nothing changes (MW2_CUTSCENE_SHARP=0"
                 " turns it off)",
                 loadboost::RateHz(clocks::kGpu) / 1e6, loadboost::RateHz(clocks::kMemory) / 1e6);
        else
            LOGI("clocks: no sharper cutscene (%s)", !loadboost::SharpOn(sharpness)
                                                         ? "MW2_CUTSCENE_SHARP=0"
                                                         : "the GPU's or the memory's clock cannot be reached");
        if (play)
            LOGI("clocks: performance mode is on: while the game is in play in the hand, the CPU goes to %.1f,"
                 " the GPU to %.1f and the memory to %.1f MHz; the play boost ends when play stops, after 3 s of"
                 " a pause, at HOME or when docked (MW2_PERFORMANCE=0 turns it off)",
                 loadboost::RateHz(clocks::kCpu) / 1e6, loadboost::RateHz(clocks::kGpu) / 1e6,
                 loadboost::RateHz(clocks::kMemory) / 1e6);
        else if (loadboost::PerformanceOn(performance))
            LOGI("clocks: no performance mode (the GPU's or the memory's clock cannot be reached)");
#endif
        loadboost::Begin(filmBoost, sharp, play);
        StartHomeWatch();
    }
    else
        LOGI("clocks: no load boost%s (%s)", loadboost::PerformanceOn(performance) ? " and no performance mode" : "",
             g_choice != clocks::Choice::Console ? "the clocks were chosen in MW2_CLOCKS"
             : !loadboost::On(boost)               ? "MW2_LOAD_BOOST=0"
                                                   : "the CPU's clock cannot be reached");
#endif
}

// First on every way out (crash_switch.cpp), before anything that may fail:
// hoc-clk's override back to the one in place before the game's (none, or
// the player's), or the system's latest own rate set again. An override the
// player changed in the overlay meanwhile is his, and stays. What the load
// boost and the film boost hold goes back the same way, and they take
// nothing again.
// The sessions stay open; the process is ending.
void horizon::RestoreClocks()
{
    // The handheld boost (gpu460) is given back first on every way out, as its
    // clocks.txt is left for the next start to undo (PutBackLeft, UndoApm).
    GiveHandheldBack();
    // Stored before anything is given back: a raise on its way on the
    // presenter's thread reads it once it is asked and takes itself back
    // (BoostTake), so it cannot land after this give-back and stay.
    g_clocksEnding.store(true);
    loadboost::Stop();
    const bool held = PutClocksBack(kAllClocks);
    ConfirmGiveBacks(true);
    loadboost::Report();
    if (!held) return;
    // Read back for the log. hoc-clk puts its own rates back on its next
    // tick (300 ms): until the CPU -- the graphics chip where the CPU was not
    // held -- leaves the game's rate, a second at most.
    const bool docked = Docked();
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
    LOGI("clocks: given back%s: %s MHz (%s)", g_hocOpen ? " to hoc-clk" : "", line, docked ? "docked" : "handheld");
}

// The load boost's raise and give-back, and the film boost's
// (runtime/load_boost.h), through the clock code the max choice uses.
bool horizon::LoadBoost(bool raise, const char* why, uint32_t number, double seconds)
{
    return raise ? BoostRaise(why, number) : BoostGiveBack(why, number, seconds);
}

uint32_t horizon::FilmBoost(bool raise, const char* why, uint32_t number, double seconds)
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
    // With the HOME menu watched (StartHomeWatch) the applet's messages are
    // WatchHome's, and so is InFocus.
    if (!g_watching.load(std::memory_order_acquire))
    {
        if (!appletMainLoop()) g_running.store(false, std::memory_order_relaxed);
        g_focus.store(appletGetFocusState() == AppletFocusState_InFocus, std::memory_order_relaxed);
    }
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

void horizon::HandOver(const char* xex, const char* error)
{
    if (FILE* file = std::fopen(NextTitleFile(), "w"))
    {
        const std::string text = launch_data::NextFileText(xex, error);
        std::fwrite(text.data(), 1, text.size(), file);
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
    const launch_data::Notice notice = std::strcmp(xex, launch_data::kStayInLauncher) == 0
                                           ? launch_data::StoppedNotice(error)
                                           : launch_data::HandOverNotice(same, multiplayer, error);
    ErrorApplicationConfig config;
    if (R_SUCCEEDED(errorApplicationCreate(&config, notice.dialog.c_str(), notice.details.c_str())))
        errorApplicationShow(&config);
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
