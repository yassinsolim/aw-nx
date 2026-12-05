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
//   * clocks.txt names the mode the console is in: docked and taken out again
//     (or the other way round) and then ended by the system, a run has the
//     console's own clocks put back at the next start.
//   * With Horizon-OC's hoc-clk, the override in place before the game's --
//     the player's own, or none -- is the one in place after it, a run the
//     system ended included; one the player changed during play stays his.
//     The override is read where each fork's structure keeps it.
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
    TheFilesRule();
    for (const bool docked : { false, true })
    {
        TheFilesMode("max", "1785.0/921.6/1600.0", docked);
        TheFilesMode("oc", "1963.5/1075.2/1600.0", docked, true);
    }
    TheContext();
    TheOverride();
    std::printf("clock choice: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
