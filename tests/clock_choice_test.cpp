// The Switch's clock choices (runtime/switch/clock_choice.h), checked on a PC
// against a console made of three numbers per mode.
//
//   * Unset, empty, "0", "console" and anything unknown (0.3.0's "stock") are
//     the console's own: no rate is asked for, whatever MW2_CPU_MHZ says.
//   * "max" is Nintendo's highest, 1785 / 921.6 / 1600 MHz; "oc" is
//     1963.5 / 1075.2 / 1600; MW2_*_MHZ replaces one clock's rate in either.
//   * A clock the game holds is set again when the system puts its own back,
//     and at exit gets the system's own rate for the mode the console is in
//     then -- docked or in the hand -- even when that mode changed mid-game.
//   * clocks.txt reads back what it was written as, and a run that ended
//     without giving the clocks back has them put back only where they still
//     sit at its rates, in the same mode.
#include "switch/clock_choice.h"

#include <cstdio>
#include <string>

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }

    using clocks::Choice;

    // A Mariko console without Horizon-OC: the system's own rates by mode
    // (the CPU 1020 in both, the GPU 307.2 / 768, the memory 1331.2 / 1600),
    // and the table's highest -- what clkrst lands a higher request on.
    struct Console
    {
        bool docked = false;
        uint32_t rate[clocks::kModules]{};
        uint32_t sets = 0;   // clkrstSetClockRate calls

        static constexpr uint32_t kOwn[2][clocks::kModules] = {
            { 1020000000u, 307200000u, 1331200000u },
            { 1020000000u, 768000000u, 1600000000u },
        };
        // The table's highest: Nintendo's, or with Horizon-OC's loader its CPU
        // and GPU defaults (its memory overclock off).
        uint32_t top[clocks::kModules] = { 1785000000u, 921600000u, 1600000000u };

        explicit Console(bool overclockTable = false)
        {
            if (overclockTable)
            {
                top[clocks::kCpu] = 1963500000u;
                top[clocks::kGpu] = 1075200000u;
            }
            SystemApplies();
        }
        void SystemApplies()   // what apm does at a mode change or after sleep
        {
            for (int m = 0; m < clocks::kModules; m++) rate[m] = kOwn[docked][m];
        }
        void Set(int m, uint32_t hz)
        {
            sets++;
            rate[m] = hz < top[m] ? hz : top[m];
        }
        bool Own() const
        {
            for (int m = 0; m < clocks::kModules; m++)
                if (rate[m] != kOwn[docked][m]) return false;
            return true;
        }
    };

    // system_switch.cpp's SetClocks, KeepClocks and RestoreClocks without
    // hoc-clk, on the console above.
    struct Game
    {
        Console& console;
        Choice choice;
        clocks::Held held[clocks::kModules]{};
        bool set = false;

        Game(Console& c, const char* setting, const char* ownCpu = nullptr) : console(c), choice(clocks::Parse(setting))
        {
            if (choice == Choice::Console) return;
            for (int m = 0; m < clocks::kModules; m++)
            {
                const auto module = clocks::Module(m);
                held[m].wanted = clocks::WantedHz(choice, module, m == clocks::kCpu ? ownCpu : nullptr);
                held[m].system[console.docked] = console.rate[m];
                console.Set(m, held[m].wanted);
                held[m].wanted = console.rate[m];
            }
            set = true;
        }
        void Keep()
        {
            if (!set) return;
            for (int m = 0; m < clocks::kModules; m++)
                if (clocks::Observe(held[m], console.docked, console.rate[m])) console.Set(m, held[m].wanted);
        }
        void Exit()
        {
            if (!set) return;
            set = false;
            for (int m = 0; m < clocks::kModules; m++)
                if (const uint32_t hz = clocks::GiveBack(held[m], console.docked)) console.Set(m, hz);
        }
        clocks::Left Left() const
        {
            clocks::Left left;
            left.docked = console.docked;
            for (int m = 0; m < clocks::kModules; m++)
            {
                left.system[m] = held[m].system[console.docked];
                left.set[m] = held[m].wanted;
            }
            return left;
        }
    };

    std::string Rates(const Console& c)
    {
        char text[96];
        std::snprintf(text, sizeof text, "%.1f/%.1f/%.1f", c.rate[0] / 1e6, c.rate[1] / 1e6, c.rate[2] / 1e6);
        return text;
    }

    void TheChoices()
    {
        for (const char* setting : { (const char*)nullptr, "", "0", "console", "stock", "1", "OC", "max " })
        {
            const std::string name = setting ? std::string("\"") + setting + "\"" : "unset";
            Check(clocks::Parse(setting) == Choice::Console, name + " is the console's own");
            for (int m = 0; m < clocks::kModules; m++)
                Check(clocks::WantedHz(clocks::Parse(setting), clocks::Module(m), "1500") == 0,
                      name + ": no rate asked for, even with one of one's own");
        }
        Check(clocks::Known(nullptr) && clocks::Known("") && clocks::Known("0") && clocks::Known("console") &&
                  clocks::Known("max") && clocks::Known("oc"),
              "the choices are known");
        Check(!clocks::Known("stock") && !clocks::Known("1"), "0.3.0's stock and the rest are not");
        Check(clocks::Parse("max") == Choice::Max && clocks::Parse("oc") == Choice::Overclock, "max and oc");

        const uint32_t max[] = { 1785000000u, 921600000u, 1600000000u };
        const uint32_t oc[] = { 1963500000u, 1075200000u, 1600000000u };
        for (int m = 0; m < clocks::kModules; m++)
        {
            const auto module = clocks::Module(m);
            const std::string name = clocks::kRows[m].name;
            Check(clocks::WantedHz(Choice::Max, module, nullptr) == max[m], name + ": max is Nintendo's highest");
            Check(clocks::WantedHz(Choice::Overclock, module, nullptr) == oc[m], name + ": oc is the overclock");
            Check(clocks::WantedHz(Choice::Max, module, "1224") == 1224000000u, name + ": a rate of one's own");
            Check(clocks::WantedHz(Choice::Overclock, module, "x") == oc[m], name + ": not a rate, the choice's");
            Check(clocks::WantedHz(Choice::Max, module, "-5") == max[m], name + ": not a rate (negative)");
        }
    }

    void TheDefaultSetsNothing()
    {
        for (const bool docked : { false, true })
        {
            Console console;
            console.docked = docked;
            console.SystemApplies();
            Game game(console, nullptr, "1785");
            game.Keep();
            console.docked = !docked;   // the dock, mid-game
            console.SystemApplies();
            game.Keep();
            game.Exit();
            Check(console.sets == 0, std::string("default, starting ") + (docked ? "docked" : "in the hand") +
                                         ": no clock set at all");
            Check(console.Own(), "default: the console's own at exit");
        }
    }

    void AChoice(const char* setting, const char* expected, bool docked, bool overclockTable = false)
    {
        Console console(overclockTable);
        console.docked = docked;
        console.SystemApplies();
        const std::string name = std::string(setting) + (docked ? ", docked" : ", in the hand");
        Game game(console, setting);
        Check(Rates(console) == expected, name + ": " + Rates(console) + " while playing, " + expected + " wanted");

        console.SystemApplies();   // after sleep
        game.Keep();
        Check(Rates(console) == expected, name + ": set again after the system put its own back");
        game.Exit();
        Check(console.Own(), name + ": the console's own at exit, " + Rates(console));

        // The mode changed mid-game, both ways round: the exit gives back the
        // new mode's own rates, not the ones found at the start.
        Console moved(overclockTable);
        moved.docked = docked;
        moved.SystemApplies();
        Game second(moved, setting);
        moved.docked = !docked;
        moved.SystemApplies();
        second.Keep();
        Check(Rates(moved) == expected, name + ", then " + (docked ? "taken out" : "docked") + ": set again");
        second.Exit();
        Check(moved.Own(), name + ", then the mode changed: the new mode's own at exit, " + Rates(moved));

        // Out of the dock and back before the exit.
        Console back(overclockTable);
        back.docked = docked;
        back.SystemApplies();
        Game third(back, setting);
        back.docked = !docked;
        back.SystemApplies();
        third.Keep();
        back.docked = docked;
        back.SystemApplies();
        third.Keep();
        third.Exit();
        Check(back.Own(), name + ", out and back: the console's own at exit, " + Rates(back));
    }

    void TheLeftFile()
    {
        clocks::Left hoc;
        hoc.hoc = true;
        clocks::Left read;
        Check(clocks::Read(clocks::Write(hoc).c_str(), read) && read.hoc, "hoc reads back");

        Console console;
        Game game(console, "max");
        const clocks::Left left = game.Left();
        const std::string text = clocks::Write(left);
        Check(text == "clkrst handheld 1020000000 307200000 1331200000 1785000000 921600000 1600000000\n",
              "clkrst written as " + text);
        Check(clocks::Read(text.c_str(), read) && !read.hoc && !read.docked, "clkrst reads back");
        for (int m = 0; m < clocks::kModules; m++)
            Check(read.system[m] == left.system[m] && read.set[m] == left.set[m], "every rate reads back");
        for (const char* bad : { "", "hocx", "clkrst docked 1 2 3", "clkrst upside 1 2 3 4 5 6", "garbage" })
            Check(!clocks::Read(bad, read), std::string("\"") + bad + "\" is not read");

        // The process ended holding them; the next run finds the file.
        for (int m = 0; m < clocks::kModules; m++)
        {
            const auto module = clocks::Module(m);
            const uint32_t undo = clocks::Undo(left, module, false, console.rate[m]);
            if (undo) console.Set(m, undo);
        }
        Check(console.Own(), "a run that ended holding them: the console's own at the next start, " + Rates(console));

        Console other;
        Game held(other, "oc");
        const clocks::Left heldLeft = held.Left();
        Check(clocks::Undo(heldLeft, clocks::kCpu, true, other.rate[clocks::kCpu]) == 0,
              "docked since: nothing is put back");
        Check(clocks::Undo(heldLeft, clocks::kCpu, false, 1224000000u) == 0,
              "moved by something else since (sys-clk, say): left alone");
        Check(clocks::Undo(heldLeft, clocks::kMemory, false, other.rate[clocks::kMemory]) == 1331200000u,
              "the memory back to the hand's 1331.2");
        Check(clocks::Undo(hoc, clocks::kCpu, false, 1785000000u) == 0, "hoc-clk's: cleared, not set");
    }
}

int main()
{
    TheChoices();
    TheDefaultSetsNothing();
    for (const bool docked : { false, true })
    {
        AChoice("max", "1785.0/921.6/1600.0", docked);
        AChoice("max", "1785.0/921.6/1600.0", docked, true);
        // Without Horizon-OC's loader the overclock lands on the table's top.
        AChoice("oc", "1785.0/921.6/1600.0", docked);
        AChoice("oc", "1963.5/1075.2/1600.0", docked, true);
    }
    TheLeftFile();
    std::printf("clock choice: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
