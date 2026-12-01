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

    // sdmc:/aw-nx/clocks.txt: written while the game holds changed clocks,
    // removed once it has given them back. Found at the next start, it says
    // the last run ended before it could (the system ended the process).
    struct Left
    {
        bool hoc = false;      // an override asked of hoc-clk
        bool docked = false;   // the mode the system rates are for
        uint32_t system[kModules]{};
        uint32_t set[kModules]{};
    };

    inline std::string Write(const Left& left)
    {
        if (left.hoc) return "hoc\n";
        char line[160];
        std::snprintf(line, sizeof line, "clkrst %s %u %u %u %u %u %u\n", left.docked ? "docked" : "handheld",
                      unsigned(left.system[kCpu]), unsigned(left.system[kGpu]), unsigned(left.system[kMemory]),
                      unsigned(left.set[kCpu]), unsigned(left.set[kGpu]), unsigned(left.set[kMemory]));
        return line;
    }

    inline bool Read(const char* text, Left& left)
    {
        left = Left{};
        if (std::strncmp(text, "hoc", 3) == 0 && (text[3] == '\n' || text[3] == '\0'))
        {
            left.hoc = true;
            return true;
        }
        char mode[16]{};
        unsigned v[6]{};
        if (std::sscanf(text, "clkrst %15s %u %u %u %u %u %u", mode, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 7)
            return false;
        if (!Is(mode, "docked") && !Is(mode, "handheld")) return false;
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
}
