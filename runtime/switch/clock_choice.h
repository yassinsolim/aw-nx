#pragma once
// Which clocks the Switch runs the game at, and how the game gives them back:
// the rules runtime/switch/system_switch.cpp applies with clkrst, Horizon-OC's
// hoc-clk and the system's apm, kept apart from libnx so
// tests/clock_choice_test.cpp checks them on a PC.
//
// MW2_CLOCKS, the launcher's Clocks setting:
//   unset, "", "0" or "console" -- the console's own, the default. The game
//       sets no clock and opens no clock tool's service: the CPU stays at
//       1020 MHz, the GPU and memory at the console's own rates in the hand or
//       docked, and sys-clk, Horizon-OC or any other tool keeps what it sets.
//       Anything else not below is the same.
//   "gpu460" -- the handheld boost. The game sets no clock here either: it
//       asks the system (apm) for the system's own configuration that runs
//       the GPU at 460.8 MHz in the hand instead of 307.2, the CPU and the
//       memory as they are (kHandheldBoost). Docked nothing changes.
//   "max" -- Nintendo's highest rates: CPU 1785, GPU 921.6, memory 1600 MHz.
//   "oc"  -- the overclock: CPU 1963.5, GPU 1075.2, memory 1600 MHz, asked of
//       Horizon-OC's hoc-clk; without its loader they land on "max"'s. The
//       GPU's 1075.2 MHz only while a charger that gives enough powers the
//       console; on the battery it is 998.4 (GpuOnPower).
// Versions 0.1.0 to 0.3.0 overclocked with the setting unset.
//
// MW2_CPU_MHZ, MW2_GPU_MHZ, MW2_EMC_MHZ: one clock at a rate of one's own
// instead of the choice's, with "max" or "oc" only.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace clocks
{
    enum class Choice
    {
        Console,
        Max,
        Overclock,
    };

    enum Module
    {
        kCpu,
        kGpu,
        kMemory,
        kModules,
    };

    struct Row
    {
        const char* name;
        const char* setting;   // its own rate in MHz
        uint32_t maxHz, overclockHz;
    };

    // The memory stays at 1600 MHz in both: Horizon-OC's memory overclock
    // made the graphics chip fault mid-match (system_switch.cpp).
    inline constexpr Row kRows[kModules] = {
        { "CPU", "MW2_CPU_MHZ", 1785000000u, 1963500000u },
        { "GPU", "MW2_GPU_MHZ", 921600000u, 1075200000u },
        { "memory", "MW2_EMC_MHZ", 1600000000u, 1600000000u },
    };

    inline bool Is(const char* setting, const char* value) { return std::strcmp(setting, value) == 0; }

    inline Choice Parse(const char* setting)
    {
        if (!setting) return Choice::Console;
        if (Is(setting, "max")) return Choice::Max;
        if (Is(setting, "oc")) return Choice::Overclock;
        return Choice::Console;
    }

    // "gpu460" is no Choice: nothing is set through clkrst or asked of
    // hoc-clk with it, so for them it is the console's own.
    inline bool AsksHandheldBoost(const char* setting) { return setting && Is(setting, "gpu460"); }

    // A value Parse reads as something written on purpose; the rest is
    // logged as not a choice (0.3.0's "stock", say).
    inline bool Known(const char* setting)
    {
        return !setting || !*setting || Is(setting, "0") || Is(setting, "console") || Is(setting, "gpu460") ||
               Is(setting, "max") || Is(setting, "oc");
    }

    inline const char* Name(Choice choice)
    {
        switch (choice)
        {
            case Choice::Max: return "Nintendo's highest";
            case Choice::Overclock: return "the overclock";
            default: return "the console's own";
        }
    }

    // The rate to ask for, in Hz; 0, none (the console's own).
    inline uint32_t WantedHz(Choice choice, Module module, const char* ownMhz)
    {
        if (choice == Choice::Console) return 0;
        const long mhz = ownMhz ? std::strtol(ownMhz, nullptr, 10) : 0;
        if (mhz > 0 && mhz < 4000) return uint32_t(mhz) * 1000000u;
        return choice == Choice::Overclock ? kRows[module].overclockHz : kRows[module].maxHz;
    }

    // The GPU's rate by what powers the console. Above 998.4 MHz it is asked
    // only while a charger that gives enough is in (the system's own word:
    // psm's "enough power"; a hub's or a laptop's port is "low power" and is
    // the battery here, and so is a charge the system would not tell). The
    // rule is the owner's (5 December 2026): 998.4 is the battery's limit in
    // the table of rates bo2-360-nx links (AlvaroEPena/bo2-360-nx), by his
    // word; that table was not read here. Whatever chose the rate: the
    // overclock's 1075.2 or a MW2_GPU_MHZ of one's own. Nintendo's highest
    // (921.6) is under it and is the same on both.
    // Without Horizon-OC's loader the console has no rate above 921.6, and
    // 998.4 and 1075.2 both land there: the rule then changes nothing.
    inline constexpr uint32_t kBatteryGpuHz = 998400000u;
    inline uint32_t GpuOnPower(uint32_t wantedHz, bool onCharger)
    {
        return !onCharger && wantedHz > kBatteryGpuHz ? kBatteryGpuHz : wantedHz;
    }

    // The charger while the game holds the clocks, looked at every two
    // seconds. Pulled, the GPU's rate is chosen again at that look: the
    // battery is not asked for the charger's rate a moment longer than it
    // takes to see. Plugged, only once it has been in for kChargerSteady
    // seconds in a row: a plug that is being seated, or a cable that drops
    // out, changes no clock. `applied`: what the rate in place was chosen for.
    constexpr uint32_t kChargerSteady = 10;
    struct ChargerWatch
    {
        bool applied = false;
        bool waiting = false;   // a charger is in, and not yet for long enough
        uint64_t since = 0;     // the second it was first seen in
    };

    // True: the GPU's rate is to be chosen again, for `watch.applied`.
    inline bool ChargerLook(ChargerWatch& watch, bool chargerNow, uint64_t seconds)
    {
        if (chargerNow == watch.applied)
        {
            watch.waiting = false;
            return false;
        }
        if (!chargerNow)
        {
            watch.applied = watch.waiting = false;
            return true;
        }
        if (!watch.waiting)
        {
            watch.waiting = true;
            watch.since = seconds;
            return false;
        }
        if (seconds - watch.since < kChargerSteady) return false;
        watch.applied = true;
        watch.waiting = false;
        return true;
    }

    // The battery's guard. Nintendo's highest and the overclock take more
    // than a weak charger gives: on the port's earlier line a console went
    // off seconds after an overclock was asked for on a hub's 2.5 W port,
    // ninety minutes of runs in (30 November 2026). So with the battery
    // under kGuardPercent and no charger that gives enough, the game asks
    // for no clock, and gives back those it holds when a run comes to that.
    // `known` false, where the charge could not be read, guards nothing.
    // The handheld boost ("gpu460") is not under it: its Choice is Console,
    // and it is the system's own configuration for play on the battery.
    constexpr uint32_t kGuardPercent = 30;
    inline bool Guarded(Choice choice, bool known, uint32_t batteryPercent, bool chargerEnough)
    {
        return choice != Choice::Console && known && batteryPercent < kGuardPercent && !chargerEnough;
    }

    // MW2_CLOCKS_TEST_BATTERY=<percent>[,<seconds>], a test's battery, for a
    // console at a full charge to show what the guard does: from so many
    // seconds into the run (none given: from its start) the guard is asked
    // with that charge and with a charger that does not give enough. It can
    // only take a choice away: a charge above the battery's own is not
    // believed, so no test keeps clocks the battery itself would give up.
    struct TestBattery
    {
        bool set = false;
        uint32_t percent = 0;
        uint32_t fromSeconds = 0;
    };

    inline TestBattery ParseTestBattery(const char* text)
    {
        TestBattery test;
        if (!text || !*text) return test;
        char* end = nullptr;
        const long percent = std::strtol(text, &end, 10);
        if (end == text || percent < 0 || percent > 100 || (*end && *end != ',')) return test;
        test.set = true;
        test.percent = uint32_t(percent);
        if (*end == ',')
            if (const long seconds = std::strtol(end + 1, nullptr, 10); seconds > 0) test.fromSeconds = uint32_t(seconds);
        return test;
    }

    // What the guard is asked with: the readings, or the test's battery in
    // their place once its second has come.
    inline void WithTestBattery(const TestBattery& test, uint32_t seconds, bool& known, uint32_t& batteryPercent,
                                bool& chargerEnough)
    {
        if (!test.set || seconds < test.fromSeconds) return;
        if (!known || test.percent < batteryPercent) batteryPercent = test.percent;
        known = true;
        chargerEnough = false;
    }

    // A clock the game set through clkrst. The system puts its own rate back
    // after sleep and when the console is docked or taken out, and its rates
    // differ between the two modes (the memory 1331.2 MHz in the hand and
    // 1600 docked, say): the rate given back at exit is the system's latest
    // for the mode the console is in then, not the one found at the start.
    struct Held
    {
        uint32_t system[2]{};   // the system's own, in the hand and docked; 0, never seen
        uint32_t wanted = 0;    // the game's, as it landed
    };

    // A rate read back while the game holds the clock. True: the system has
    // put its own back, and the game's is to be set again.
    inline bool Observe(Held& held, bool docked, uint32_t hz)
    {
        const uint32_t apart = hz > held.wanted ? hz - held.wanted : held.wanted - hz;
        if (!hz || apart <= 1000000u) return false;
        held.system[docked] = hz;
        return hz < held.wanted;
    }

    // The rate to set at exit; 0, none. A mode whose own rate was never seen
    // differing from the game's -- the memory docked, at 1600 -- has the
    // game's rate as its own, and nothing is set.
    inline uint32_t GiveBack(const Held& held, bool docked)
    {
        const uint32_t system = held.system[docked];
        return system && system != held.wanted ? system : 0;
    }

    // MW2_CLOCKS_TURN, a measuring tool: the chosen rate and the console's
    // own take turns in one run. A turn of the console's own sets the
    // system's rate for the mode the console is in where that is known; 0,
    // where it is not, leaves the clock as it is: the system put its own
    // there when the mode changed, and the game has set nothing over it
    // since.
    inline uint32_t TurnOwn(const Held& held, bool docked)
    {
        return held.system[docked];
    }

    // A rate read while the console's own is in place -- during such a turn,
    // and once more before the chosen rate is set again: the system's for
    // this mode, where none is known yet. So a mode the console was docked
    // into or taken out to during a turn of its own has a rate to give back
    // at exit. True when it was news.
    inline bool Learn(Held& held, bool docked, uint32_t hz)
    {
        if (!hz || held.system[docked]) return false;
        held.system[docked] = hz;
        return true;
    }

    // Horizon-OC's hoc-clk keeps one manual override per clock, the one its
    // overlay's sliders set (and the game asks with): the player's, an
    // earlier run's, or none (0). It answers GetCurrentContext (command 2)
    // into a buffer of at least its structure's size, where the override
    // lies at a place that depends on its GetApiVersion (command 0), u32 Hz,
    // CPU, GPU and memory first: API 1 (0.41, ef65b4d) after the title (u64),
    // its profile (u32) and two rows of five clocks; API 2 (2.x) after its
    // "stable" block's first 40 bytes. 0: a layout not known.
    inline constexpr size_t kHocContextBytes = 0x1000;
    inline uint32_t HocOverrideAt(uint32_t api)
    {
        return api == 1 ? 52 : api == 2 ? 40 : 0;
    }

    // The overrides in place, from the context's bytes; false when the layout
    // is not known or the bytes are not clocks (a fork that moved them).
    inline bool HocOverrides(uint32_t api, const uint8_t* bytes, size_t size, uint32_t out[kModules])
    {
        const uint32_t at = HocOverrideAt(api);
        if (!at || size < at + 4 * kModules) return false;
        for (int m = 0; m < kModules; m++)
        {
            uint32_t hz;
            std::memcpy(&hz, bytes + at + 4 * m, sizeof hz);
            if (hz && (hz < 50000000u || hz > 4000000000u)) return false;
            out[m] = hz;
        }
        return true;
    }

    // sdmc:/aw-nx/clocks.txt: written while the game holds changed clocks,
    // removed once it has given them back. Found at the next start, it says
    // the last run ended before it could (the system ended the process).
    struct Left
    {
        bool hoc = false;      // overrides asked of hoc-clk; else rates set through clkrst
        bool docked = false;   // clkrst: the mode the system rates are for
        uint32_t system[kModules]{};   // what to give back: hoc-clk's override before the game's (0, none), or the system's rate
        uint32_t set[kModules]{};      // the game's
        // The handheld boost, asked of apm: neither of the above. Two
        // configurations by number, the session's for the hand before the
        // game's and the one asked; of no mode, as it is the hand's in both.
        bool apm = false;
        uint32_t before = 0, asked = 0;
    };

    inline std::string Write(const Left& left)
    {
        char line[160];
        if (left.apm)
            std::snprintf(line, sizeof line, "apm handheld %u %u\n", unsigned(left.before), unsigned(left.asked));
        else
            std::snprintf(line, sizeof line, "%s %s %u %u %u %u %u %u\n", left.hoc ? "hoc" : "clkrst",
                          left.docked ? "docked" : "handheld", unsigned(left.system[kCpu]),
                          unsigned(left.system[kGpu]), unsigned(left.system[kMemory]), unsigned(left.set[kCpu]),
                          unsigned(left.set[kGpu]), unsigned(left.set[kMemory]));
        return line;
    }

    inline bool Read(const char* text, Left& left)
    {
        left = Left{};
        char kind[16]{}, mode[16]{};
        unsigned v[6]{};
        const int fields =
            std::sscanf(text, "%15s %15s %u %u %u %u %u %u", kind, mode, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]);
        if (Is(kind, "apm"))
        {
            if (fields != 4 || !Is(mode, "handheld") || !v[0] || !v[1]) return false;
            left.apm = true;
            left.before = v[0];
            left.asked = v[1];
            return true;
        }
        if (fields != 8) return false;
        if (!Is(kind, "hoc") && !Is(kind, "clkrst")) return false;
        if (!Is(mode, "docked") && !Is(mode, "handheld")) return false;
        left.hoc = Is(kind, "hoc");
        left.docked = Is(mode, "docked");
        for (int m = 0; m < kModules; m++)
        {
            left.system[m] = v[m];
            left.set[m] = v[kModules + m];
        }
        return true;
    }

    // The file names one mode, the one its system rates are for, and Undo
    // puts a run back only in that mode. So the file is written again when a
    // mode's own rate is news to the game, and when the console is in
    // another mode than the file names: docked and taken out again, neither
    // mode's rate is news, and a file that went on naming the dock left a run
    // the system then ended with the game's clocks at its next start in the
    // hand. hoc-clk's override is of no mode, and neither is what was asked
    // of apm.
    inline bool Stale(const Left& written, bool dockedNow, bool rateIsNews)
    {
        return !written.hoc && !written.apm && (rateIsNews || written.docked != dockedNow);
    }

    // What an earlier run left set through clkrst is put back -- to the
    // system's own rate -- only where nothing has moved it since: the clock is
    // still at that run's rate, in the mode its system rate is for. 0: leave it.
    inline uint32_t Undo(const Left& left, Module module, bool dockedNow, uint32_t hzNow)
    {
        if (left.hoc || left.apm || left.docked != dockedNow) return 0;
        const uint32_t set = left.set[module], system = left.system[module];
        if (!set || !system || set == system) return 0;
        const uint32_t apart = hzNow > set ? hzNow - set : set - hzNow;
        return apart <= 1000000u ? system : 0;
    }

    // The override an earlier run left asked of hoc-clk is put back to the
    // one in place before it -- 0 clearing it -- only where it is still that
    // run's: one the player set since stays. False: leave it.
    inline bool UndoHoc(const Left& left, Module module, uint32_t overrideNow, uint32_t& value)
    {
        if (!left.hoc || !left.set[module] || overrideNow != left.set[module]) return false;
        value = left.system[module];
        return true;
    }

    // The system's performance configurations by number
    // (nn::apm::PerformanceConfiguration, as switchbrew's PTM services page
    // lists them; sys-clk and hoc-clk put "stock" back by the same table).
    // A game gets 0x00020003 in the hand unasked. From 0x92220007 on they
    // are the ones Nintendo added for games that need more: the GPU at 460.8
    // MHz in the hand (Zelda: Breath of the Wild, Super Mario Odyssey and
    // Mortal Kombat 11 by 2019), then the loading boosts.
    struct Configuration
    {
        uint32_t id, cpuHz, gpuHz, memoryHz;
    };
    inline constexpr Configuration kConfigurations[] = {
        { 0x00010000u, 1020000000u, 384000000u, 1600000000u },
        { 0x00010001u, 1020000000u, 768000000u, 1600000000u },   // docked
        { 0x00010002u, 1224000000u, 691200000u, 1600000000u },
        { 0x00020000u, 1020000000u, 230400000u, 1600000000u },
        { 0x00020001u, 1020000000u, 307200000u, 1600000000u },
        { 0x00020002u, 1224000000u, 230400000u, 1600000000u },
        { 0x00020003u, 1020000000u, 307200000u, 1331200000u },   // in the hand
        { 0x00020004u, 1020000000u, 384000000u, 1331200000u },
        { 0x00020005u, 1020000000u, 307200000u, 1065600000u },
        { 0x00020006u, 1020000000u, 384000000u, 1065600000u },
        { 0x92220007u, 1020000000u, 460800000u, 1600000000u },
        { 0x92220008u, 1020000000u, 460800000u, 1331200000u },
        { 0x92220009u, 1785000000u, 76800000u, 1600000000u },
        { 0x9222000Au, 1785000000u, 76800000u, 1331200000u },
        { 0x9222000Bu, 1020000000u, 76800000u, 1600000000u },
        { 0x9222000Cu, 1020000000u, 76800000u, 1331200000u },
    };

    inline const Configuration* Find(uint32_t id)
    {
        for (const Configuration& c : kConfigurations)
            if (c.id == id) return &c;
        return nullptr;
    }

    // The handheld boost: the GPU at 460.8 MHz, the CPU and the memory at
    // the hand's own 1020 and 1331.2. Its twin 0x92220007 takes the memory
    // to 1600 MHz as well, for battery and warmth and nothing this game
    // waits for, and is never asked: where a system has no 0x92220008 the
    // hand keeps its own. Which of the two it is, and that the clocks arrive
    // some tenths of a second after apm takes the request, are bo2-360-nx's
    // findings (its sdk/src/ui/switch_apm.cpp, AlvaroEPena, GPL-3.0).
    inline constexpr uint32_t kHandheldBoost = 0x92220008u;

    // What an earlier run left asked of apm, undone at the next start: the
    // configuration that run asked for is asked once more, then the one in
    // place before it, in that order. A new process's session begins with
    // the system's default as its own while the chip may still run at the
    // ended run's rate: the port's earlier line asked for the same
    // configuration and never gave it back, and 78 of its 146 console starts
    // found the GPU at 460.8 MHz under a session whose configuration read
    // 0x00020003. Whether a request for what a session already holds changes
    // anything is not known, so the first makes the second one a change.
    // False, nothing to undo: no such file, or the chip shows that the
    // system has put its own in place since (a restart, say): in the hand,
    // with no clock tool running, the GPU is at the rate of the
    // configuration before, and the run's is not asked for again. Docked the
    // chip runs at the dock's rate, and under a clock tool (hoc-clk,
    // sys-clk) at whatever the tool holds, the hand's own rate among them:
    // neither shows what the hand's configuration is, and both are asked.
    inline bool UndoApm(const Left& left, bool dockedNow, bool toolNow, uint32_t gpuHzNow, uint32_t ask[2])
    {
        if (!left.apm || !left.asked || !left.before || left.asked == left.before) return false;
        const Configuration* before = Find(left.before);
        if (before && !dockedNow && !toolNow)
        {
            const uint32_t apart = gpuHzNow > before->gpuHz ? gpuHzNow - before->gpuHz : before->gpuHz - gpuHzNow;
            if (apart <= 1000000u) return false;
        }
        ask[0] = left.asked;
        ask[1] = left.before;
        return true;
    }
}
