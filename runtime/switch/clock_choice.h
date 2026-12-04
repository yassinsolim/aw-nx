#pragma once
// Which clocks the Switch runs the game at, and how the game gives them back:
// the rules runtime/switch/system_switch.cpp applies with clkrst and
// Horizon-OC's hoc-clk, kept apart from libnx so tests/clock_choice_test.cpp
// checks them on a PC.
//
// MW2_CLOCKS, the launcher's Clocks setting:
//   unset, "", "0" or "console" -- the console's own, the default. The game
//       sets no clock and opens no clock tool's service: the CPU stays at
//       1020 MHz, the GPU and memory at the console's own rates in the hand or
//       docked, and sys-clk, Horizon-OC or any other tool keeps what it sets.
//       Anything else not below is the same.
//   "max" -- Nintendo's highest rates: CPU 1785, GPU 921.6, memory 1600 MHz.
//   "oc"  -- the overclock: CPU 1963.5, GPU 1075.2, memory 1600 MHz, asked of
//       Horizon-OC's hoc-clk; without its loader they land on "max"'s.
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

    // A value Parse reads as something written on purpose; the rest is
    // logged as not a choice (0.3.0's "stock", say).
    inline bool Known(const char* setting)
    {
        return !setting || !*setting || Is(setting, "0") || Is(setting, "console") || Is(setting, "max") ||
               Is(setting, "oc");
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

    // The battery's guard. Nintendo's highest and the overclock take more
    // than a weak charger gives: on the port's earlier line a console went
    // off seconds after an overclock was asked for on a hub's 2.5 W port,
    // ninety minutes of runs in (30 November 2026). So with the battery
    // under kGuardPercent and no charger that gives enough, the game asks
    // for no clock, and gives back those it holds when a run comes to that.
    // `known` false, where the charge could not be read, guards nothing.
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
    };

    inline std::string Write(const Left& left)
    {
        char line[160];
        std::snprintf(line, sizeof line, "%s %s %u %u %u %u %u %u\n", left.hoc ? "hoc" : "clkrst",
                      left.docked ? "docked" : "handheld", unsigned(left.system[kCpu]), unsigned(left.system[kGpu]),
                      unsigned(left.system[kMemory]), unsigned(left.set[kCpu]), unsigned(left.set[kGpu]),
                      unsigned(left.set[kMemory]));
        return line;
    }

    inline bool Read(const char* text, Left& left)
    {
        left = Left{};
        char kind[16]{}, mode[16]{};
        unsigned v[6]{};
        if (std::sscanf(text, "%15s %15s %u %u %u %u %u %u", kind, mode, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) !=
            8)
            return false;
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

    // What an earlier run left set through clkrst is put back -- to the
    // system's own rate -- only where nothing has moved it since: the clock is
    // still at that run's rate, in the mode its system rate is for. 0: leave it.
    inline uint32_t Undo(const Left& left, Module module, bool dockedNow, uint32_t hzNow)
    {
        if (left.hoc || left.docked != dockedNow) return 0;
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
}
