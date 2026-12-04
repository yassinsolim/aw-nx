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
//   * With Horizon-OC's hoc-clk, the override in place before the game's --
//     the player's own, or none -- is the one in place after it, a run the
//     system ended included; one the player changed during play stays his.
//     The override is read where each fork's structure keeps it.
//   * With MW2_CLOCKS_TURN (the chosen rates and the console's own in turn,
//     to measure a choice) the console's own turn runs the rates of the mode
//     the console is in, and the exit leaves that mode's own, wherever in a
//     turn the console was docked or taken out and whichever turn the exit
//     falls in.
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
    TheContext();
    TheOverride();
    std::printf("clock choice: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
