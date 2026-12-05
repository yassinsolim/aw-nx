// The Switch's clock choices (runtime/switch/clock_choice.h), checked on a PC
// against a console made of three numbers per mode.
//
//   * Unset, empty, "0", "console" and anything unknown (0.3.0's "stock") are
//     the console's own: no rate is asked for, whatever MW2_CPU_MHZ says.
//   * "max" is Nintendo's highest, 1785 / 921.6 / 1600 MHz; "oc" is
//     1963.5 / 1075.2 / 1600; MW2_*_MHZ replaces one clock's rate in either.
//   * "gpu460", the handheld boost, is the console's own for clkrst and
//     hoc-clk: no rate is asked for. The system is asked (apm) for its own
//     configuration 0x92220008, the GPU at 460.8 MHz in the hand with the
//     memory where it is; docked nothing changes; the configuration before
//     it is back at exit, and at the next start after a run the system
//     ended, in the hand or docked, whether or not apm takes a request for
//     what a session already holds.
//   * A clock the game holds is set again when the system puts its own back,
//     and at exit gets the system's own rate for the mode the console is in
//     then -- docked or in the hand -- even when that mode changed mid-game.
//   * clocks.txt reads back what it was written as, and a run that ended
//     without giving the clocks back has them put back only where they still
//     sit at its rates, in the same mode.
//   * clocks.txt names the mode the console is in: docked and taken out again
//     (or the other way round) and then ended by the system, a run has the
//     console's own clocks put back at the next start.
//   * With Horizon-OC's hoc-clk, the override in place before the game's --
//     the player's own, or none -- is the one in place after it, a run the
//     system ended included; one the player changed during play stays his.
//     The override is read where each fork's structure keeps it.
//   * With MW2_CLOCKS_TURN (the chosen rates and the console's own in turn,
//     to measure a choice) the console's own turn runs the rates of the mode
//     the console is in, and the exit leaves that mode's own, wherever in a
//     turn the console was docked or taken out and whichever turn the exit
//     falls in.
//   * The GPU above 998.4 MHz only on a charger that gives enough: the
//     overclock's 1075.2 is 998.4 on the battery, and so is a higher rate of
//     one's own; Nintendo's highest and every other clock are the same on
//     both. A charger pulled is seen at the next look and one plugged only
//     once it has been in ten seconds, so a plug being seated changes
//     nothing. Without Horizon-OC's table both rates land on 921.6. What a
//     run holds on the battery is given back, and undone at the next start,
//     as any rate is; the battery's guard stays above the rule.
#include "switch/clock_choice.h"

#include <cstddef>
#include <cstdio>
#include <cstring>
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
        bool own = false;   // MW2_CLOCKS_TURN: the console's own are in place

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
            {
                if (own) clocks::Learn(held[m], console.docked, console.rate[m]);
                else if (clocks::Observe(held[m], console.docked, console.rate[m])) console.Set(m, held[m].wanted);
            }
        }
        // system_switch.cpp's TakeTurn.
        void Turn()
        {
            if (!set) return;
            own = !own;
            for (int m = 0; m < clocks::kModules; m++)
            {
                if (own)
                {
                    if (const uint32_t hz = clocks::TurnOwn(held[m], console.docked)) console.Set(m, hz);
                    continue;
                }
                clocks::Learn(held[m], console.docked, console.rate[m]);
                console.Set(m, held[m].wanted);
            }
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

        // The battery's guard: under 30 % with no charger that gives enough,
        // neither choice is asked for; the console's own never is anyway.
        Check(clocks::Guarded(Choice::Max, true, 29, false) && clocks::Guarded(Choice::Overclock, true, 4, false),
              "under 30 % on a weak charger or none, the clocks are left");
        Check(!clocks::Guarded(Choice::Max, true, 30, false) && !clocks::Guarded(Choice::Overclock, true, 100, false),
              "from 30 % up the choice stands");
        Check(!clocks::Guarded(Choice::Max, true, 4, true), "a charger that gives enough lifts the guard");
        Check(!clocks::Guarded(Choice::Max, false, 0, false), "a charge that could not be read guards nothing");
        Check(!clocks::Guarded(Choice::Console, true, 4, false), "the console's own has nothing to guard");

        // MW2_CLOCKS_TEST_BATTERY, a test's battery: it only ever takes a
        // choice away.
        {
            const clocks::TestBattery none = clocks::ParseTestBattery(nullptr), low = clocks::ParseTestBattery("25"),
                                      later = clocks::ParseTestBattery("25,150"), high = clocks::ParseTestBattery("90");
            Check(!none.set && !clocks::ParseTestBattery("").set && !clocks::ParseTestBattery("abc").set &&
                      !clocks::ParseTestBattery("150").set && !clocks::ParseTestBattery("-1").set &&
                      !clocks::ParseTestBattery("25x").set,
                  "a test's battery is a charge from 0 to 100, or it is none");
            Check(low.set && low.percent == 25 && low.fromSeconds == 0 && later.set && later.percent == 25 &&
                      later.fromSeconds == 150 && clocks::ParseTestBattery("0").set,
                  "a test's battery: its charge, and the second it begins at");
            const auto guarded = [](const clocks::TestBattery& test, uint32_t seconds, bool known, uint32_t percent,
                                    bool enough) {
                clocks::WithTestBattery(test, seconds, known, percent, enough);
                return clocks::Guarded(Choice::Max, known, percent, enough);
            };
            Check(!guarded(none, 0, true, 100, false) && !guarded(none, 0, true, 4, true),
                  "no test's battery: the readings alone");
            Check(guarded(low, 0, true, 100, false) && guarded(low, 0, true, 100, true),
                  "a test's battery under the guard takes the choice away, whatever the charger is");
            Check(guarded(low, 0, false, 0, false), "and where the charge could not be read");
            Check(!guarded(later, 149, true, 100, false) && guarded(later, 150, true, 100, false),
                  "a test's battery that begins later guards from that second on");
            Check(!guarded(high, 0, true, 100, false), "a test's battery over the guard's 30 % guards nothing");
            Check(guarded(high, 0, true, 20, false) && guarded(high, 0, true, 20, true),
                  "a test's battery above the battery's own charge is not believed: the guard holds");
        }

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

    // MW2_CLOCKS_TURN: the chosen rates and the console's own in turn, with
    // the console docked or taken out at each point a turn has.
    void TheTurns(const char* setting, const char* expected, bool docked, bool overclockTable = false)
    {
        const std::string name = std::string("in turn, ") + setting + (docked ? ", docked" : ", in the hand");
        const auto begin = [&](Console& console) {
            console.docked = docked;
            console.SystemApplies();
        };
        const auto change = [](Console& console) {
            console.docked = !console.docked;
            console.SystemApplies();
        };

        // No mode change: each in its turn, the check leaving both alone, and
        // the console's own after an exit in either.
        {
            Console console(overclockTable);
            begin(console);
            Game game(console, setting);
            game.Turn();
            Check(console.Own(), name + ": the console's own in its turn, " + Rates(console));
            game.Keep();
            Check(console.Own(), name + ": which the check leaves");
            game.Turn();
            Check(Rates(console) == expected, name + ": the chosen again, " + Rates(console));
            game.Exit();
            Check(console.Own(), name + ": the console's own at an exit in the chosen's turn");

            Console other(overclockTable);
            begin(other);
            Game second(other, setting);
            second.Turn();
            second.Exit();
            Check(other.Own(), name + ": and at an exit in its own turn");
        }
        // The mode changes in a turn of the console's own and the chosen is
        // set again before any check has looked: the exit still has the new
        // mode's own to give back.
        {
            Console console(overclockTable);
            begin(console);
            Game game(console, setting);
            game.Turn();
            change(console);
            game.Turn();
            Check(Rates(console) == expected, name + ": the chosen after a mode change in the other turn");
            game.Exit();
            Check(console.Own(), name + ": the mode changed in the console's own turn, no check since: the new"
                                        " mode's own at exit, " + Rates(console));
        }
        // The same with a check between, and with the exit in that turn.
        {
            Console console(overclockTable);
            begin(console);
            Game game(console, setting);
            game.Turn();
            change(console);
            game.Keep();
            Check(console.Own(), name + ": the new mode's own stays through the check of its own turn");
            game.Turn();
            game.Keep();
            Check(Rates(console) == expected, name + ": the chosen kept in the new mode");
            game.Exit();
            Check(console.Own(), name + ": the mode changed in the console's own turn: the new mode's own at exit");

            Console other(overclockTable);
            begin(other);
            Game second(other, setting);
            second.Turn();
            change(other);
            second.Exit();
            Check(other.Own(), name + ": an exit in the turn the mode changed in");
        }
        // The mode changes in the chosen's turn and the console's own turn
        // comes before any check: it runs the new mode's rates, not the
        // start's, and so does every turn after.
        {
            Console console(overclockTable);
            begin(console);
            Game game(console, setting);
            change(console);
            game.Turn();
            Check(console.Own(), name + ": the mode changed in the chosen's turn: the new mode's own in the next, "
                                        + Rates(console));
            game.Keep();
            game.Turn();
            Check(Rates(console) == expected, name + ": then the chosen");
            game.Turn();
            Check(console.Own(), name + ": then the new mode's own again");
            game.Exit();
            Check(console.Own(), name + ": and at exit");
        }
        // A long run of turns, the mode changing and the check looking at
        // every kind of point.
        {
            Console console(overclockTable);
            begin(console);
            Game game(console, setting);
            bool held = true;
            for (int step = 0; step < 24; step++)
            {
                if (step % 5 == 1 || step % 7 == 3) change(console);
                if (step % 3 == 0) game.Keep();
                game.Turn();
                held &= game.own ? console.Own() : Rates(console) == expected;
            }
            Check(held, name + ": twenty-four turns with the mode changing: each turn at its own rates");
            game.Exit();
            Check(console.Own(), name + ": and the console's own after them, " + Rates(console));
        }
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
        for (const char* bad : { "", "hocx", "hoc", "hocx handheld 1 2 3 4 5 6", "clkrst docked 1 2 3",
                                 "clkrst upside 1 2 3 4 5 6", "garbage" })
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
        Check(clocks::Undo(hoc, clocks::kCpu, false, 1785000000u) == 0, "hoc-clk's: given back through it, not clkrst");
    }

    // ---- clocks.txt and the console's mode -------------------------------

    // The game with its clocks.txt, as system_switch.cpp keeps it: written at
    // the start (SetClocks), and by the check (KeepClocks) where
    // clock_choice.h's Stale says so -- after the system's rates are seen and
    // before the game's are set again. endedAtTheFile: the system ended the
    // run between the two.
    struct Filed
    {
        Console& console;
        Game game;
        clocks::Left file;
        int writes = 1;

        Filed(Console& c, const char* setting) : console(c), game(c, setting), file(game.Left()) {}
        void Keep(bool endedAtTheFile = false)
        {
            if (!game.set) return;
            bool again[clocks::kModules], news = false;
            for (int m = 0; m < clocks::kModules; m++)
            {
                const uint32_t was = game.held[m].system[console.docked];
                again[m] = clocks::Observe(game.held[m], console.docked, console.rate[m]);
                news |= game.held[m].system[console.docked] != was;
            }
            if (clocks::Stale(file, console.docked, news))
            {
                file = game.Left();
                writes++;
            }
            if (endedAtTheFile) return;
            for (int m = 0; m < clocks::kModules; m++)
                if (again[m]) console.Set(m, game.held[m].wanted);
        }
    };

    // system_switch.cpp's PutBackLeft, at the start after a run the system
    // ended: the file as it reads back, on the console as it stands.
    void NextStart(Console& console, const clocks::Left& file)
    {
        clocks::Left left;
        if (!clocks::Read(clocks::Write(file).c_str(), left)) return;
        for (int m = 0; m < clocks::kModules; m++)
            if (const uint32_t hz = clocks::Undo(left, clocks::Module(m), console.docked, console.rate[m]))
                console.Set(m, hz);
    }

    void TheFilesMode(const char* setting, const char* expected, bool docked, bool overclockTable = false)
    {
        const std::string name = std::string("clocks.txt, ") + setting + (docked ? ", started docked" : ", started in the hand");
        const std::string there = docked ? "taken out" : "docked";
        const auto begin = [&](Console& console) {
            console.docked = docked;
            console.SystemApplies();
        };
        const auto change = [](Console& console) {
            console.docked = !console.docked;
            console.SystemApplies();
        };

        // There and back, then ended by the system: neither mode's own rate
        // is news on the way back, and the file named the mode left behind.
        {
            Console console(overclockTable);
            begin(console);
            Filed run(console, setting);
            change(console);
            run.Keep();
            change(console);
            run.Keep();
            Check(Rates(console) == expected, name + ", " + there + " and back: the game's rates again, " + Rates(console));
            Check(run.file.docked == docked, name + ", " + there + " and back: the file names the mode the console is in");
            NextStart(console, run.file);
            Check(console.Own(), name + ", " + there + " and back, then ended by the system: the console's own at the"
                                        " next start, " + Rates(console));
        }
        // One change of mode, which a new rate had written before as well.
        {
            Console console(overclockTable);
            begin(console);
            Filed run(console, setting);
            change(console);
            run.Keep();
            NextStart(console, run.file);
            Check(console.Own(), name + ", " + there + ", then ended: the console's own at the next start");
        }
        // Three changes: ended in the other mode.
        {
            Console console(overclockTable);
            begin(console);
            Filed run(console, setting);
            for (int i = 0; i < 3; i++)
            {
                change(console);
                run.Keep();
            }
            Check(run.file.docked != docked, name + ", three changes of mode: the file names the last");
            NextStart(console, run.file);
            Check(console.Own(), name + ", three changes of mode, then ended: the console's own at the next start");
        }
        // Ended after a change of mode and before the check that follows it:
        // the system's own rates are in place and the file names the mode
        // before. Nothing is to be put back, and nothing is set.
        {
            Console console(overclockTable);
            begin(console);
            Filed run(console, setting);
            change(console);
            run.Keep();
            change(console);
            const uint32_t sets = console.sets;
            NextStart(console, run.file);
            Check(console.Own() && console.sets == sets,
                  name + ": ended before the check that follows a change of mode: the system's own, nothing set");
        }
        // Ended between the file and the rates, back in the mode the run
        // started in: the file names that mode, the system's own rates are
        // in place, and nothing is set.
        {
            Console console(overclockTable);
            begin(console);
            Filed run(console, setting);
            change(console);
            run.Keep();
            change(console);
            run.Keep(true);
            const uint32_t sets = console.sets;
            Check(run.file.docked == docked,
                  name + ": ended between the file and the rates: the file names the console's mode");
            NextStart(console, run.file);
            Check(console.Own() && console.sets == sets,
                  name + ": ended between the file and the rates: the system's own, nothing set");
        }
        // Ended holding the clocks, and the mode changed before the next
        // start: the system put its own there, and the file's mode is not
        // the console's.
        {
            Console console(overclockTable);
            begin(console);
            Filed run(console, setting);
            change(console);
            run.Keep();
            change(console);
            run.Keep();
            change(console);
            const uint32_t sets = console.sets;
            NextStart(console, run.file);
            Check(console.Own() && console.sets == sets,
                  name + ": the mode changed after the run ended: the system's own, nothing set");
        }
        // After sleep in the same mode the rates are set again and the file
        // stands as it was written.
        {
            Console console(overclockTable);
            begin(console);
            Filed run(console, setting);
            console.SystemApplies();
            run.Keep();
            Check(run.writes == 1 && Rates(console) == expected, name + ": after sleep the file is not written again");
            NextStart(console, run.file);
            Check(console.Own(), name + ": after sleep, then ended: the console's own at the next start");
        }
    }

    void TheFilesRule()
    {
        clocks::Left hand, dock, hoc;
        dock.docked = true;
        hoc.hoc = true;
        Check(!clocks::Stale(hand, false, false) && !clocks::Stale(dock, true, false),
              "a file that names the console's mode, no rate news: it stands");
        Check(clocks::Stale(hand, true, false) && clocks::Stale(dock, false, false),
              "a file that names the other mode is written again");
        Check(clocks::Stale(hand, false, true) && clocks::Stale(dock, true, true),
              "a mode's own rate that is news is written, as before");
        Check(!clocks::Stale(hoc, true, false) && !clocks::Stale(hoc, false, true),
              "hoc-clk's file is of no mode and is not written again");
    }

    // ---- Horizon-OC's hoc-clk --------------------------------------------

    // Where the override lies in GetCurrentContext's answer, against the
    // forks' own structures (0.41's SysClkContext, 2.x's HocClkContext).
    struct Context041
    {
        uint64_t applicationId;
        uint32_t profile;
        uint32_t freqs[5], realFreqs[5], overrideFreqs[5];
    };
    struct Stable2x
    {
        uint32_t freqs[5], realFreqs[5], overrideFreqs[5];
    };

    void TheContext()
    {
        Check(clocks::HocOverrideAt(1) == offsetof(Context041, overrideFreqs), "API 1: 0.41's place");
        Check(clocks::HocOverrideAt(2) == offsetof(Stable2x, overrideFreqs), "API 2: the stable block's place");
        Check(clocks::HocOverrideAt(0) == 0 && clocks::HocOverrideAt(3) == 0, "other APIs: not known");

        static uint8_t bytes[clocks::kHocContextBytes];
        Context041 c{};
        c.applicationId = 0x0100000000001000ull;
        c.freqs[0] = 1785000000u;
        c.overrideFreqs[0] = 1785000000u;
        c.overrideFreqs[1] = 921000000u;
        std::memset(bytes, 0, sizeof bytes);
        std::memcpy(bytes, &c, sizeof c);
        uint32_t out[clocks::kModules] = { 9, 9, 9 };
        Check(clocks::HocOverrides(1, bytes, sizeof bytes, out) && out[0] == 1785000000u && out[1] == 921000000u &&
                  out[2] == 0,
              "API 1: the CPU and GPU overrides read, no memory override");
        Check(!clocks::HocOverrides(3, bytes, sizeof bytes, out), "API 3: not read");
        Check(!clocks::HocOverrides(1, bytes, 60, out), "too short an answer: not read");
        c.overrideFreqs[2] = 7;
        std::memcpy(bytes, &c, sizeof c);
        Check(!clocks::HocOverrides(1, bytes, sizeof bytes, out), "7 Hz is not a clock: not read");

        Stable2x s{};
        s.overrideFreqs[1] = 1075200000u;
        std::memset(bytes, 0, sizeof bytes);
        std::memcpy(bytes, &s, sizeof s);
        Check(clocks::HocOverrides(2, bytes, sizeof bytes, out) && out[0] == 0 && out[1] == 1075200000u,
              "API 2: read from the stable block");
    }

    // system_switch.cpp's SetClocks and RestoreClocks with hoc-clk, which
    // keeps one override per clock.
    struct HocGame
    {
        uint32_t (&tool)[clocks::kModules];
        uint32_t before[clocks::kModules]{};
        clocks::Left left;

        HocGame(uint32_t (&t)[clocks::kModules], const char* setting) : tool(t)
        {
            left.hoc = true;
            for (int m = 0; m < clocks::kModules; m++)
            {
                before[m] = tool[m];
                left.system[m] = before[m];
                left.set[m] = clocks::WantedHz(clocks::Parse(setting), clocks::Module(m), nullptr);
                tool[m] = left.set[m];
            }
        }
        void Exit()
        {
            for (int m = 0; m < clocks::kModules; m++)
            {
                uint32_t value = 0;
                if (clocks::UndoHoc(left, clocks::Module(m), tool[m], value)) tool[m] = value;
            }
        }
    };

    std::string Overrides(const uint32_t (&o)[clocks::kModules])
    {
        char text[64];
        std::snprintf(text, sizeof text, "%u/%u/%u", o[0], o[1], o[2]);
        return text;
    }

    void TheOverride()
    {
        for (const char* setting : { "max", "oc" })
        {
            const std::string name = setting;
            uint32_t none[clocks::kModules] = {};
            HocGame a(none, setting);
            Check(none[0] && none[1] && none[2], name + ": the game's override while it plays");
            a.Exit();
            Check(!none[0] && !none[1] && !none[2], name + ": none before, none after, " + Overrides(none));

            // The player's own (the 1785 / 921 a CPU-and-GPU override leaves).
            uint32_t player[clocks::kModules] = { 1785000000u, 921000000u, 0 };
            HocGame b(player, setting);
            b.Exit();
            Check(player[0] == 1785000000u && player[1] == 921000000u && player[2] == 0,
                  name + ": the player's override back exactly, " + Overrides(player));

            // He moves a slider while the game plays: his, and it stays.
            uint32_t moved[clocks::kModules] = { 1224000000u, 0, 0 };
            HocGame c(moved, setting);
            moved[1] = 768000000u;
            c.Exit();
            Check(moved[0] == 1224000000u && moved[1] == 768000000u && moved[2] == 0,
                  name + ": a slider moved during play stays, the rest back, " + Overrides(moved));

            // The system ends the game holding it: clocks.txt, read back at the
            // next start, gives the player's back.
            uint32_t killed[clocks::kModules] = { 1581000000u, 0, 0 };
            HocGame d(killed, setting);
            clocks::Left found;
            Check(clocks::Read(clocks::Write(d.left).c_str(), found) && found.hoc, name + ": clocks.txt reads back");
            for (int m = 0; m < clocks::kModules; m++)
            {
                uint32_t value = 0;
                if (clocks::UndoHoc(found, clocks::Module(m), killed[m], value)) killed[m] = value;
            }
            Check(killed[0] == 1581000000u && !killed[1] && !killed[2],
                  name + ": after a run the system ended, the player's back at the next start, " + Overrides(killed));
        }
    }

    // ---- the handheld boost, asked of apm ---------------------------------

    // The system's apm as far as the rule needs it. One configuration for the
    // hand, which outlives the process that asked for it; the GPU and the
    // memory run at its rates while the console is in the hand, at the dock's
    // own docked, and the GPU at a clock tool's rate where one holds it (a
    // tool that runs may hold none). A process's session begins with the
    // default as its own. `strict`: a request for what the session already
    // holds changes nothing. Which of the two the console's apm is, is not
    // known: the rule holds in both.
    struct Hand
    {
        static constexpr uint32_t kDefault = 0x00020003u;
        bool docked = false;
        bool strict = false;
        bool refuses = false;          // a system without the boost's configuration
        uint32_t inPlace = kDefault;   // the system's, for the hand
        uint32_t tool = 0;             // a clock tool's own rate for the GPU; 0, none
        bool idleTool = false;         // a clock tool runs and holds no rate
        int requests = 0;
        bool Tool() const { return tool != 0 || idleTool; }

        struct Session
        {
            uint32_t own = kDefault;
        };
        bool Ask(Session& session, uint32_t configuration)
        {
            requests++;
            if (!clocks::Find(configuration) || (refuses && configuration == clocks::kHandheldBoost)) return false;
            if (strict && session.own == configuration) return true;
            session.own = configuration;
            inPlace = configuration;
            return true;
        }
        uint32_t Gpu() const { return docked ? 768000000u : tool ? tool : clocks::Find(inPlace)->gpuHz; }
        uint32_t Memory() const { return docked ? 1600000000u : clocks::Find(inPlace)->memoryHz; }
        uint32_t Cpu() const { return clocks::Find(inPlace)->cpuHz; }
        bool Own() const { return inPlace == kDefault; }
    };

    // system_switch.cpp's AskHandheld and GiveHandheldBack on it, with
    // clocks.txt (an empty Left: no file).
    struct Boosted
    {
        Hand& hand;
        Hand::Session session;
        clocks::Left file;
        bool held = false;

        explicit Boosted(Hand& h) : hand(h)
        {
            if (session.own == clocks::kHandheldBoost) return;
            file.apm = true;
            file.before = session.own;
            file.asked = clocks::kHandheldBoost;
            held = hand.Ask(session, clocks::kHandheldBoost);
            if (!held) file = clocks::Left{};
        }
        void Exit()
        {
            if (!held) return;
            held = false;
            if (hand.Ask(session, file.before)) file = clocks::Left{};
        }
    };

    // PutBackLeft's part at the next start, whatever that start's choice: a
    // new process's session, and the file as it reads back.
    void NextStartAfterBoost(Hand& hand, const clocks::Left& file)
    {
        Hand::Session session;
        clocks::Left left;
        uint32_t ask[2]{};
        if (!file.apm || !clocks::Read(clocks::Write(file).c_str(), left) ||
            !clocks::UndoApm(left, hand.docked, hand.Tool(), hand.Gpu(), ask))
            return;
        hand.Ask(session, ask[0]);
        hand.Ask(session, ask[1]);
    }

    void TheHandheldBoost()
    {
        // The setting: for clkrst and hoc-clk, the console's own.
        Check(clocks::AsksHandheldBoost("gpu460") && clocks::Known("gpu460"), "gpu460 is known, and asks for the boost");
        for (const char* setting : { (const char*)nullptr, "", "0", "console", "max", "oc", "GPU460", "gpu460 ", "460" })
            Check(!clocks::AsksHandheldBoost(setting),
                  (setting ? std::string("\"") + setting + "\"" : std::string("unset")) + " does not ask for the boost");
        Check(clocks::Parse("gpu460") == Choice::Console, "gpu460: nothing for clkrst or hoc-clk to set");
        for (int m = 0; m < clocks::kModules; m++)
            Check(clocks::WantedHz(clocks::Parse("gpu460"), clocks::Module(m), "1500") == 0,
                  std::string("gpu460: no ") + clocks::kRows[m].name + " rate asked for, even with one of one's own");
        Check(!clocks::Guarded(clocks::Parse("gpu460"), true, 4, false),
              "gpu460: the battery's guard, which is the overclocks', does not take the boost away");

        // The configuration: the GPU alone moves.
        const clocks::Configuration* boost = clocks::Find(clocks::kHandheldBoost);
        const clocks::Configuration* own = clocks::Find(Hand::kDefault);
        Check(boost && own, "the boost's configuration and the hand's own are in the table");
        if (!boost || !own) return;
        Check(boost->gpuHz == 460800000u && own->gpuHz == 307200000u, "the boost: the GPU at 460.8 MHz for 307.2");
        Check(boost->cpuHz == own->cpuHz && boost->cpuHz == 1020000000u, "the boost: the CPU stays at 1020");
        Check(boost->memoryHz == own->memoryHz && boost->memoryHz == 1331200000u, "the boost: the memory stays at 1331.2");
        const clocks::Configuration* twin = clocks::Find(0x92220007u);
        Check(twin && twin->gpuHz == boost->gpuHz && twin->memoryHz == 1600000000u && twin->id != clocks::kHandheldBoost,
              "its twin, which takes the memory to 1600, is not the one asked");
        Check(!clocks::Find(0) && !clocks::Find(0x92220006u), "a number that is no configuration is not found");

        // clocks.txt.
        clocks::Left held;
        held.apm = true;
        held.before = Hand::kDefault;
        held.asked = clocks::kHandheldBoost;
        const std::string text = clocks::Write(held);
        Check(text == "apm handheld 131075 2451701768\n", "apm written as " + text);
        clocks::Left read;
        Check(clocks::Read(text.c_str(), read) && read.apm && !read.hoc && read.before == held.before &&
                  read.asked == held.asked,
              "apm reads back");
        for (const char* bad : { "apm", "apm handheld", "apm handheld 131075", "apm docked 131075 2451701768",
                                 "apm handheld 0 2451701768", "apm handheld 131075 0",
                                 "apm handheld 131075 2451701768 1 2 3 4", "apmx handheld 131075 2451701768" })
            Check(!clocks::Read(bad, read), std::string("\"") + bad + "\" is not read");
        for (const bool docked : { false, true })
            for (const bool news : { false, true })
                Check(!clocks::Stale(held, docked, news), "what was asked of apm is of no mode: its file stands");
        uint32_t value = 0, ask[2]{};
        for (int m = 0; m < clocks::kModules; m++)
            Check(clocks::Undo(held, clocks::Module(m), false, 460800000u) == 0 &&
                      clocks::Undo(held, clocks::Module(m), true, 460800000u) == 0 &&
                      !clocks::UndoHoc(held, clocks::Module(m), 460800000u, value),
                  "apm's file: nothing for clkrst or hoc-clk to put back");
        Check(clocks::UndoApm(held, false, false, 460800000u, ask) && ask[0] == clocks::kHandheldBoost &&
                  ask[1] == Hand::kDefault,
              "apm's file undone: the run's configuration asked once more, then the one before it");
        Check(clocks::UndoApm(held, true, false, 768000000u, ask) && clocks::UndoApm(held, true, false, 307200000u, ask),
              "apm's file, docked: undone whatever the chip reads");
        Check(clocks::UndoApm(held, false, false, 614400000u, ask) && clocks::UndoApm(held, false, false, 0, ask),
              "apm's file, a rate that is neither's on the chip, or none read: undone");
        Check(clocks::UndoApm(held, false, true, 307200000u, ask) && clocks::UndoApm(held, false, true, 460800000u, ask),
              "apm's file, a clock tool running: undone whatever the chip reads");
        Check(!clocks::UndoApm(held, false, false, 307200000u, ask) && !clocks::UndoApm(held, false, false, 307900000u, ask),
              "apm's file, in the hand with no clock tool and the chip at its own rate already: nothing to undo");
        clocks::Left clkrst, same = held;
        same.before = same.asked;
        Check(!clocks::UndoApm(clkrst, false, false, 460800000u, ask) && !clocks::UndoApm(same, false, false, 460800000u, ask),
              "nothing to undo in a clkrst file, or where the run found its own configuration");

        for (const bool strict : { false, true })
        {
            const std::string name = std::string("boost (apm ") + (strict ? "strict" : "plain") + ")";
            const auto console = [&](bool docked) {
                Hand hand;
                hand.strict = strict;
                hand.docked = docked;
                return hand;
            };

            // Started in the hand: docked, taken out, closed.
            {
                Hand hand = console(false);
                Boosted run(hand);
                Check(run.held && hand.Gpu() == 460800000u && hand.Memory() == 1331200000u && hand.Cpu() == 1020000000u,
                      name + ", in the hand: the GPU at 460.8, the CPU and the memory where they were");
                hand.docked = true;
                Check(hand.Gpu() == 768000000u && hand.Memory() == 1600000000u, name + ", docked: the dock's own");
                hand.docked = false;
                Check(hand.Gpu() == 460800000u && hand.requests == 1,
                      name + ", taken out again: 460.8 with nothing asked a second time");
                run.Exit();
                Check(hand.Own() && hand.Gpu() == 307200000u && !run.file.apm, name + ", closed: 307.2 again, no file");
                run.Exit();
                Check(hand.requests == 2, name + ": given back once");
            }
            // Started docked: nothing changes there; closed docked.
            {
                Hand hand = console(true);
                Boosted run(hand);
                Check(run.held && hand.Gpu() == 768000000u && hand.Memory() == 1600000000u,
                      name + ", started docked: the dock's own");
                hand.docked = false;
                Check(hand.Gpu() == 460800000u, name + ", started docked, taken out: 460.8");
                hand.docked = true;
                run.Exit();
                hand.docked = false;
                Check(hand.Own() && hand.Gpu() == 307200000u, name + ", closed docked, taken out after: 307.2");
            }
            // Ended by the system in each state, the next start in each mode.
            for (int state = 0; state < 4; state++)
                for (const bool nextDocked : { false, true })
                {
                    static const char* const kStates[] = { "in the hand", "docked", "docked and taken out again",
                                                           "started docked, taken out" };
                    Hand hand = console(state == 3);
                    Boosted run(hand);
                    if (state == 1 || state == 2) hand.docked = true;
                    if (state == 2 || state == 3) hand.docked = false;
                    Check(!hand.Own(), name + ", ended " + kStates[state] + ": the boost is still in place");
                    hand.docked = nextDocked;
                    NextStartAfterBoost(hand, run.file);
                    hand.docked = false;
                    Check(hand.Own() && hand.Gpu() == 307200000u && hand.Memory() == 1331200000u,
                          name + ", ended " + kStates[state] + ", next start " + (nextDocked ? "docked" : "in the hand") +
                              ": the hand's own again");
                }
            // The console restarted since: the system's own is in place, and
            // nothing is asked in the hand.
            {
                Hand hand = console(false);
                Boosted ended(hand);
                hand.inPlace = Hand::kDefault;
                const int requests = hand.requests;
                NextStartAfterBoost(hand, ended.file);
                Check(hand.requests == requests && hand.Own(),
                      name + ", ended, the console restarted since: nothing asked at the next start in the hand");
            }
            // The same under a clock tool that holds no rate: the chip's rate
            // is not taken for the system's word, and both are asked.
            {
                Hand hand = console(false);
                hand.idleTool = true;
                Boosted ended(hand);
                hand.inPlace = Hand::kDefault;
                const int requests = hand.requests;
                NextStartAfterBoost(hand, ended.file);
                Check(hand.requests == requests + 2 && hand.Own(),
                      name + ", ended, restarted since, a clock tool running: asked all the same, the hand's own after");
            }
            // Ended under a clock tool's rate: undone under it, also where
            // that rate is the hand's own.
            for (const uint32_t rate : { 614400000u, 307200000u })
            {
                Hand hand = console(false);
                hand.tool = rate;
                Boosted ended(hand);
                NextStartAfterBoost(hand, ended.file);
                hand.tool = 0;
                Check(hand.Own() && hand.Gpu() == 307200000u,
                      name + ", ended under a clock tool's " + std::to_string(rate / 100000u / 10.0).substr(0, 5) +
                          " MHz: the hand's own under it at the next start");
            }
            // The boost again at the start after a run the system ended.
            {
                Hand hand = console(false);
                Boosted ended(hand);
                NextStartAfterBoost(hand, ended.file);
                Boosted run(hand);
                Check(run.held && run.file.before == Hand::kDefault && hand.Gpu() == 460800000u,
                      name + ", chosen again after a run the system ended: 460.8, the hand's own to give back");
                run.Exit();
                Check(hand.Own(), name + ", and closed: the hand's own");
            }
            // A clock tool's own rate for the GPU goes over it, and the
            // request shows when that is cleared.
            {
                Hand hand = console(false);
                hand.tool = 614400000u;
                Boosted run(hand);
                Check(run.held && hand.Gpu() == 614400000u, name + ", a clock tool holds the GPU: the tool's rate");
                hand.tool = 0;
                Check(hand.Gpu() == 460800000u, name + ", the tool's rate cleared: 460.8");
                hand.tool = 614400000u;
                run.Exit();
                hand.tool = 0;
                Check(hand.Own() && hand.Gpu() == 307200000u, name + ", closed under a tool's rate, cleared after: 307.2");
            }
            // A system without the configuration: nothing held, no file.
            {
                Hand hand = console(false);
                hand.refuses = true;
                Boosted run(hand);
                Check(!run.held && !run.file.apm && hand.Own() && hand.Gpu() == 307200000u,
                      name + ", a system that does not take it: the hand's own, nothing to give back");
                run.Exit();
                Check(hand.requests == 1, name + ", a system that does not take it: nothing asked at exit");
            }
        }

        // Why two requests: a new session's one request for the hand's own
        // is, to an apm that changes nothing for what a session holds, no
        // request at all.
        Hand hand;
        hand.strict = true;
        Boosted ended(hand);
        Hand::Session next;
        hand.Ask(next, ended.file.before);
        Check(!hand.Own(), "strict apm: one request for the hand's own from a new session leaves the boost in place");
        NextStartAfterBoost(hand, ended.file);
        Check(hand.Own(), "strict apm: the run's configuration asked once more, then the one before it, puts it back");
    }

    // ---- the GPU's rate by the charger ----------------------------------------
    void TheCharger()
    {
        using clocks::GpuOnPower;
        const uint32_t oc = clocks::kRows[clocks::kGpu].overclockHz, max = clocks::kRows[clocks::kGpu].maxHz;
        Check(clocks::kBatteryGpuHz == 998400000u && oc == 1075200000u, "the battery's limit is 998.4 MHz, the overclock's GPU 1075.2");
        Check(GpuOnPower(oc, true) == oc, "on a charger the overclock's GPU is 1075.2");
        Check(GpuOnPower(oc, false) == 998400000u, "on the battery it is 998.4");
        Check(GpuOnPower(max, true) == max && GpuOnPower(max, false) == max, "Nintendo's highest, 921.6, is the same on both");
        Check(GpuOnPower(998400000u, false) == 998400000u && GpuOnPower(998400001u, false) == 998400000u, "998.4 itself stays; a hertz more does not");
        Check(GpuOnPower(0, false) == 0 && GpuOnPower(0, true) == 0, "no rate asked stays no rate");
        Check(GpuOnPower(clocks::WantedHz(Choice::Overclock, clocks::kGpu, "1100"), false) == 998400000u &&
                  GpuOnPower(clocks::WantedHz(Choice::Max, clocks::kGpu, "1100"), false) == 998400000u,
              "a MW2_GPU_MHZ of one's own above it is 998.4 on the battery too, with either choice");
        Check(GpuOnPower(clocks::WantedHz(Choice::Overclock, clocks::kGpu, "950"), false) == 950000000u, "and one under it is itself");
        Check(GpuOnPower(clocks::WantedHz(Choice::Console, clocks::kGpu, "1100"), false) == 0, "the console's own asks for nothing, on the battery or not");
        // only the GPU: the rule is given no other clock
        Check(clocks::WantedHz(Choice::Overclock, clocks::kCpu, nullptr) == 1963500000u &&
                  clocks::WantedHz(Choice::Overclock, clocks::kMemory, nullptr) == 1600000000u,
              "the overclock's CPU and memory are what they were");

        // A test's battery is no charger: the GPU's rate is the battery's from its second on.
        {
            const clocks::TestBattery test = clocks::ParseTestBattery("50,60");
            bool known = true, enough = true;
            uint32_t percent = 90;
            clocks::WithTestBattery(test, 59, known, percent, enough);
            Check(enough && GpuOnPower(oc, enough) == oc, "before the test's second the charger is the console's");
            clocks::WithTestBattery(test, 60, known, percent, enough);
            Check(!enough && GpuOnPower(oc, enough) == 998400000u && !clocks::Guarded(Choice::Overclock, known, percent, enough),
                  "from it on there is none: 998.4, and at 50 % the guard does not take the overclock away");
        }
        // The guard is above the rule: under 30 % without a charger no clock is asked at all.
        Check(clocks::Guarded(Choice::Overclock, true, 29, false) && !clocks::Guarded(Choice::Overclock, true, 29, true),
              "under 30 % on the battery the overclock is not asked for, whatever its GPU rate would be");

        // ---- the looks: one every two seconds
        struct Run
        {
            clocks::ChargerWatch watch;
            uint64_t second = 0;
            int changes = 0;
            // `looks` looks with the charger in or out; true if any chose the rate again.
            bool Looks(bool charger, int looks)
            {
                bool any = false;
                for (int i = 0; i < looks; i++)
                {
                    second += 2;
                    if (clocks::ChargerLook(watch, charger, second)) { any = true; changes++; }
                }
                return any;
            }
        };
        {
            Run run;
            run.watch.applied = true;                       // started on a charger
            Check(!run.Looks(true, 100), "a charger that stays changes nothing");
            Check(run.Looks(false, 1) && !run.watch.applied, "pulled: the rate is chosen again at the first look, for the battery");
            Check(!run.Looks(false, 100), "and once");
            Check(!run.Looks(true, 4), "plugged: nothing for the first eight seconds");
            Check(run.Looks(true, 2) && run.watch.applied, "in for ten seconds: chosen again, for the charger");
            Check(run.changes == 2 && !run.Looks(true, 100), "two changes in all, and no more while it stays");
        }
        {
            Run run;                                        // started on the battery
            Check(!run.watch.applied && !run.Looks(false, 50), "the battery that stays changes nothing");
            for (int i = 0; i < 20; i++)
            {
                run.Looks(true, 4);                         // in for eight seconds
                run.Looks(false, 1);                        // and out again
            }
            Check(run.changes == 0 && !run.watch.applied, "a plug that is in for eight seconds and out again, twenty times, changes nothing");
            run.Looks(true, 2);
            run.Looks(false, 1);
            run.Looks(true, 4);
            Check(run.changes == 0, "the ten seconds count from when it was last put in");
            Check(run.Looks(true, 2) && run.changes == 1 && run.watch.applied, "and then it is the charger's rate");
            run.Looks(false, 1);
            run.Looks(true, 1);
            Check(run.changes == 2 && !run.watch.applied, "pulled for one look: the battery's, and the plug back in starts its ten seconds again");
        }
        {
            // The first look after a long gap (sleep): a charger first seen then still waits its ten seconds.
            clocks::ChargerWatch watch;
            Check(!clocks::ChargerLook(watch, true, 5000) && !clocks::ChargerLook(watch, true, 5008) && clocks::ChargerLook(watch, true, 5010),
                  "the ten seconds are counted from the look that first saw it");
        }

        // ---- on the console: with Horizon-OC's table, and without it
        for (const bool docked : { false, true })
        {
            Console console(true);
            console.docked = docked;
            console.SystemApplies();
            clocks::Held held;
            held.system[docked] = console.rate[clocks::kGpu];
            const uint32_t own = console.rate[clocks::kGpu];
            const auto ask = [&](bool charger) {
                console.Set(clocks::kGpu, GpuOnPower(clocks::WantedHz(Choice::Overclock, clocks::kGpu, nullptr), charger));
                held.wanted = console.rate[clocks::kGpu];
            };
            ask(false);
            Check(console.rate[clocks::kGpu] == 998400000u, "Horizon-OC's table, on the battery: the GPU runs at 998.4");
            // a run the system ends there is undone at the next start
            clocks::Left left;
            left.docked = docked;
            left.system[clocks::kGpu] = own;
            left.set[clocks::kGpu] = held.wanted;
            clocks::Left read;
            Check(clocks::Read(clocks::Write(left).c_str(), read) && clocks::Undo(read, clocks::kGpu, docked, console.rate[clocks::kGpu]) == own,
                  "what clocks.txt says of it puts the system's rate back at the next start");
            ask(true);
            Check(console.rate[clocks::kGpu] == 1075200000u, "the charger in: 1075.2");
            // the file as it was before the change no longer names the rate in place: it is written again
            Check(clocks::Undo(read, clocks::kGpu, docked, console.rate[clocks::kGpu]) == 0, "the file of the rate before does not undo the rate after: it is written again at each change");
            ask(false);
            Check(clocks::GiveBack(held, docked) == own, "at exit, on the battery, the system's own rate is given back");

            // hoc-clk's override likewise: undone only where it is still the run's
            clocks::Left hoc;
            hoc.hoc = true;
            hoc.set[clocks::kGpu] = 998400000u;
            uint32_t value = 9;
            Check(clocks::UndoHoc(hoc, clocks::kGpu, 998400000u, value) && value == 0, "hoc-clk's override at the battery's rate is cleared at the next start");
            Check(!clocks::UndoHoc(hoc, clocks::kGpu, 1075200000u, value), "and one the file does not name is left");
        }
        {
            Console console;                                // no Horizon-OC: the table ends at 921.6
            for (const bool charger : { true, false })
            {
                console.SystemApplies();
                console.Set(clocks::kGpu, GpuOnPower(clocks::WantedHz(Choice::Overclock, clocks::kGpu, nullptr), charger));
                Check(console.rate[clocks::kGpu] == 921600000u,
                      std::string("without Horizon-OC's table the overclock's GPU lands on 921.6 ") + (charger ? "on a charger" : "on the battery") +
                          ": the rule changes nothing there");
            }
        }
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
    for (const bool docked : { false, true })
    {
        TheTurns("max", "1785.0/921.6/1600.0", docked);
        TheTurns("oc", "1963.5/1075.2/1600.0", docked, true);
    }
    TheLeftFile();
    TheFilesRule();
    TheCharger();
    for (const bool docked : { false, true })
    {
        TheFilesMode("max", "1785.0/921.6/1600.0", docked);
        TheFilesMode("oc", "1963.5/1075.2/1600.0", docked, true);
    }
    TheContext();
    TheOverride();
    TheHandheldBoost();
    std::printf("clock choice: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
