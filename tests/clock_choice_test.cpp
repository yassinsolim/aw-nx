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
#include "switch/clock_choice.h"

#include <atomic>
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
            if (!clocks::Find(configuration) || (refuses && configuration != kDefault)) return false;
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
    // clocks.txt (an empty Left: no file). The rules do not depend on which of
    // the two boosts is asked; both are run where they could differ.
    struct Boosted
    {
        Hand& hand;
        Hand::Session session;
        clocks::Left file;
        bool held = false;

        explicit Boosted(Hand& h, uint32_t asked = clocks::kHandheld460) : hand(h)
        {
            if (session.own == asked) return;
            file.apm = true;
            file.before = session.own;
            file.asked = asked;
            held = hand.Ask(session, asked);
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
        for (const char* boost : { "gpu384", "gpu460" })
        {
            Check(clocks::HandheldAsked(boost) && clocks::Known(boost), std::string(boost) + " is known, and asks for a boost");
            Check(clocks::Parse(boost) == Choice::Console, std::string(boost) + ": nothing for clkrst or hoc-clk to set");
            for (int m = 0; m < clocks::kModules; m++)
                Check(clocks::WantedHz(clocks::Parse(boost), clocks::Module(m), "1500") == 0,
                      std::string(boost) + ": no " + clocks::kRows[m].name + " rate asked for, even with one of one's own");
        }
        for (const char* setting : { (const char*)nullptr, "", "0", "console", "max", "oc", "GPU460", "gpu460 ", "460", "384",
                                     "gpu38" })
            Check(!clocks::HandheldAsked(setting),
                  (setting ? std::string("\"") + setting + "\"" : std::string("unset")) + " does not ask for a boost");

        // The configuration: the GPU alone moves.
        const clocks::Configuration* less = clocks::Find(clocks::HandheldAsked("gpu384"));
        Check(less && less->cpuHz == 1020000000u && less->gpuHz == 384000000u && less->memoryHz == 1331200000u,
              "gpu384: the GPU at 384 MHz, the CPU at 1020 and the memory at 1331.2");
        for (const bool strict : { false, true })
        {
            Hand hand;
            hand.strict = strict;
            Boosted played(hand, clocks::kHandheld384);
            Check(hand.Gpu() == 384000000u, "gpu384: the GPU at 384 MHz in play");
            played.Exit();
            Check(hand.Own() && !played.file.apm, "gpu384: the hand's own again at exit, and no file");
            Boosted ended(hand, clocks::kHandheld384);
            NextStartAfterBoost(hand, ended.file);
            Check(hand.Own(), "gpu384: ended without giving it back, undone at the next start");
        }
        const clocks::Configuration* boost = clocks::Find(clocks::HandheldAsked("gpu460"));
        const clocks::Configuration* own = clocks::Find(Hand::kDefault);
        Check(boost && own, "the boost's configuration and the hand's own are in the table");
        if (!boost || !own) return;
        Check(boost->gpuHz == 460800000u && own->gpuHz == 307200000u, "the boost: the GPU at 460.8 MHz for 307.2");
        Check(boost->cpuHz == own->cpuHz && boost->cpuHz == 1020000000u, "the boost: the CPU stays at 1020");
        Check(boost->memoryHz == own->memoryHz && boost->memoryHz == 1331200000u, "the boost: the memory stays at 1331.2");
        const clocks::Configuration* twin = clocks::Find(0x92220007u);
        Check(twin && twin->gpuHz == boost->gpuHz && twin->memoryHz == 1600000000u && twin->id != clocks::kHandheld460,
              "its twin, which takes the memory to 1600, is not the one asked");
        Check(!clocks::Find(0) && !clocks::Find(0x92220006u), "a number that is no configuration is not found");

        // clocks.txt.
        clocks::Left held;
        held.apm = true;
        held.before = Hand::kDefault;
        held.asked = clocks::kHandheld460;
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
        Check(clocks::UndoApm(held, false, false, 460800000u, ask) && ask[0] == clocks::kHandheld460 &&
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

    // hoc-clk as a give-back meets it: an override asked for is in what it
    // shows and applies from its next tick on, the ticks 300 ms apart.
    struct HocTicks
    {
        uint32_t asked, shown;
        int64_t now = 0;
        explicit HocTicks(uint32_t held) : asked(held), shown(held) {}
        void Ask(uint32_t hz) { asked = hz; }
        void Pass(int64_t ms)
        {
            if ((now + ms) / 300 != now / 300) shown = asked;
            now += ms;
        }
    };

    // system_switch.cpp's BoostTake, PutClocksBack and ConfirmGiveBacks for
    // one clock.
    struct BoostGame
    {
        HocTicks& tool;
        uint32_t set, before;
        clocks::HocGiveBack given;
        BoostGame(HocTicks& t, uint32_t s) : tool(t), set(s), before(t.shown) {}
        void Raise()
        {
            tool.Ask(set);
            given.Raised();
        }
        void Back()
        {
            if (!clocks::GiveBackHoc(set, before, tool.shown)) return;
            tool.Ask(before);
            given.Asked(set, before, tool.now);
        }
        void Look()
        {
            if (given.DueIn(tool.now) != 0) return;
            uint32_t value = 0;
            if (given.Look(tool.shown, tool.now, value) == clocks::HocGiveBack::Seen::AskAgain) tool.Ask(value);
        }
    };

    void TheGiveBackWithinATick()
    {
        const uint32_t set = 1785000000u;
        const auto mhz = [](uint32_t hz) { return std::to_string(hz / 1000000) + " MHz"; };

        // The settled rule, right at the next start, asked for nothing where
        // hoc-clk had yet to show the raise: it landed, and stayed.
        {
            HocTicks tool(0);
            tool.Pass(40);
            tool.Ask(set);
            tool.Pass(146);
            clocks::Left left;
            left.hoc = true;
            left.set[clocks::kCpu] = set;
            uint32_t value = 0;
            if (clocks::UndoHoc(left, clocks::kCpu, tool.shown, value)) tool.Ask(value);
            tool.Pass(1000);
            Check(tool.shown == set, "HOME 146 ms after a raise, by the settled rule: the raise lands after it, " +
                                         mhz(tool.shown));
        }

        // The same moment with the give-back's own rule.
        {
            HocTicks tool(0);
            BoostGame game(tool, set);
            tool.Pass(40);
            game.Raise();
            tool.Pass(146);
            Check(tool.shown == 0, "146 ms after a raise hoc-clk still shows no override");
            game.Back();
            Check(tool.asked == 0 && game.given.Open(), "asked to take it back all the same, and kept open");
            // Ended by the system now: clocks.txt names it, and the next start asks again.
            clocks::Left left, found;
            left.hoc = true;
            game.given.Name(left, clocks::kCpu);
            uint32_t value = 9;
            Check(clocks::Read(clocks::Write(left).c_str(), found) && found.set[clocks::kCpu] == set &&
                      clocks::UndoHoc(found, clocks::kCpu, set, value) && value == 0,
                  "open, it is in clocks.txt: a raise that lands after all is undone by the next start");
            tool.Pass(100);
            game.Look();
            Check(game.given.Open() && game.given.DueIn(tool.now) == clocks::kHocSettledMs - 100,
                  "no look before a tick has passed");
            tool.Pass(clocks::kHocSettledMs - 100);
            game.Look();
            tool.Pass(1000);
            Check(tool.shown == 0 && !game.given.Open(), "HOME 146 ms after a raise: no override left, " +
                                                             mhz(tool.shown) + ", and closed by the look");
            clocks::Left none;
            game.given.Name(none, clocks::kCpu);
            Check(none.set[clocks::kCpu] == 0, "closed, it is in clocks.txt no more");
        }

        // The plain case: the raise long shown.
        {
            HocTicks tool(0);
            BoostGame game(tool, set);
            game.Raise();
            tool.Pass(2000);
            game.Back();
            tool.Pass(clocks::kHocSettledMs);
            game.Look();
            Check(tool.shown == 0 && !game.given.Open(), "a raise long shown: given back and closed");
        }

        // The player's own override from before the game is what comes back,
        // within a tick of the raise and after it.
        for (const int64_t after : { int64_t(146), int64_t(2000) })
        {
            HocTicks tool(1224000000u);
            BoostGame game(tool, set);
            tool.Pass(40);
            game.Raise();
            tool.Pass(after);
            game.Back();
            tool.Pass(clocks::kHocSettledMs);
            game.Look();
            tool.Pass(1000);
            Check(tool.shown == 1224000000u && !game.given.Open(),
                  "the player's 1224 MHz from before the game is back " + std::to_string(after) +
                      " ms after a raise, " + mhz(tool.shown));
        }

        // A slider the player moved while the game held the clock stays his.
        {
            HocTicks tool(0);
            BoostGame game(tool, set);
            game.Raise();
            tool.Pass(1000);
            tool.Ask(1581000000u);
            tool.Pass(300);
            game.Back();
            tool.Pass(1000);
            Check(tool.shown == 1581000000u && !game.given.Open(), "a slider moved during the raise stays, " +
                                                                        mhz(tool.shown));
        }

        // Raised again within the tick of a give-back: the game's, and no look takes it away.
        {
            HocTicks tool(0);
            BoostGame game(tool, set);
            game.Raise();
            tool.Pass(1000);
            game.Back();
            tool.Pass(100);
            game.Raise();
            tool.Pass(clocks::kHocSettledMs);
            game.Look();
            tool.Pass(1000);
            Check(tool.shown == set && !game.given.Open(), "raised again 100 ms after a give-back: held, " +
                                                               mhz(tool.shown));
        }

        // A give-back hoc-clk did not take is asked again by the look, and
        // after kHocAsksMost requests left to the next start.
        {
            HocTicks tool(0);
            BoostGame game(tool, set);
            game.Raise();
            tool.Pass(1000);
            game.Back();
            tool.asked = set;
            tool.Pass(clocks::kHocSettledMs);
            game.Look();
            Check(tool.asked == 0 && game.given.Open() && game.given.Asks() == 2,
                  "still the game's a tick after the give-back: asked again");
            tool.Pass(clocks::kHocSettledMs);
            game.Look();
            Check(tool.shown == 0 && !game.given.Open(), "the second request taken: closed");

            HocTicks deaf(0);
            BoostGame other(deaf, set);
            other.Raise();
            deaf.Pass(1000);
            other.Back();
            for (int look = 0; look < clocks::kHocAsksMost + 2; ++look)
            {
                deaf.asked = set;
                deaf.Pass(clocks::kHocSettledMs);
                other.Look();
            }
            clocks::Left left;
            other.given.Name(left, clocks::kCpu);
            Check(other.given.Asks() == clocks::kHocAsksMost && other.given.DueIn(deaf.now) < 0 && other.given.Open() &&
                      left.set[clocks::kCpu] == set,
                  "never taken: asked " + std::to_string(clocks::kHocAsksMost) +
                      " times, then left in clocks.txt for the next start");
        }

        // Nothing of the game's to give back, nothing asked.
        Check(!clocks::GiveBackHoc(0, 0, 0) && clocks::GiveBackHoc(set, 0, set) && clocks::GiveBackHoc(set, 0, 0) &&
                  !clocks::GiveBackHoc(set, 0, 1581000000u),
              "the give-back's rule: the game's or the earlier one shown, asked; another, not");
    }

    // system_switch.cpp's BoostTake on the presenter's thread against
    // RestoreClocks on another (a fault or an exit there, which waits for no
    // lock): one clock, the steps of each as that code takes them.
    struct EndingGame
    {
        static constexpr uint32_t kSet = 1785000000u, kBefore = 0;
        HocTicks tool{ kBefore };
        std::atomic<uint32_t> held{ 0 };
        std::atomic<bool> ending{ false };
        clocks::HocGiveBack given;
        bool raising = false;

        // PutClocksBack: what is held is taken, asked back and looked at later.
        void Back()
        {
            if (!(held.fetch_and(~1u) & 1) || !clocks::GiveBackHoc(kSet, kBefore, tool.shown)) return;
            tool.Ask(kBefore);
            given.Asked(kSet, kBefore, tool.now);
        }
        // The raise: no end begun; the clock marked held and clocks.txt
        // written; hoc-clk asked; the look at the end after it (`looks`: with
        // it, as the code is; without, as it was).
        void Raise(int step, bool looks)
        {
            if (step == 0) raising = !ending.load();
            if (!raising) return;
            if (step == 1) held.fetch_or(1);
            if (step == 2)
            {
                tool.Ask(kSet);
                given.Raised();
            }
            if (step == 3 && looks && clocks::RaisedIntoTheEnd(ending, held, 1)) Back();
        }
        // The way out: the end begun; the give-back.
        void End(int step)
        {
            if (step == 0) ending.store(true);
            if (step == 1) Back();
        }
        // ConfirmGiveBacks at an end: every look that is due, then the file.
        void LooksToTheEnd()
        {
            for (int64_t due; (due = given.DueIn(tool.now)) >= 0;)
            {
                tool.Pass(due);
                uint32_t value = 0;
                if (given.Look(tool.shown, tool.now, value) == clocks::HocGiveBack::Seen::AskAgain) tool.Ask(value);
            }
            tool.Pass(1000);
        }
        // clocks.txt still names the clock (Holding, KeepLeft).
        bool Named() const { return (held.load() & 1) || given.Open(); }
    };

    void TheRaiseIntoTheEnd()
    {
        constexpr int kRaise = 4, kEnd = 2;
        // Every order of the raise's four steps and the way out's two: bit n
        // of `order` set, the way out takes the nth turn.
        int orders = 0, stayed = 0, stayedUnnamed = 0, stayedBefore = 0, unnamedBefore = 0;
        for (int looks = 0; looks < 2; ++looks)
            for (int order = 0; order < 1 << (kRaise + kEnd); ++order)
            {
                int turns = 0;
                for (int n = 0; n < kRaise + kEnd; ++n) turns += order >> n & 1;
                if (turns != kEnd) continue;
                EndingGame game;
                game.tool.Pass(40);
                for (int n = 0, raise = 0, end = 0; n < kRaise + kEnd; ++n)
                    if (order >> n & 1)
                        game.End(end++);
                    else
                        game.Raise(raise++, looks != 0);
                game.LooksToTheEnd();
                const bool raised = game.tool.shown != EndingGame::kBefore;
                if (looks)
                {
                    ++orders;
                    stayed += raised;
                    stayedUnnamed += raised && !game.Named();
                }
                else
                {
                    stayedBefore += raised;
                    unnamedBefore += raised && !game.Named();
                }
            }
        Check(orders == 15 && stayed == 0 && stayedUnnamed == 0,
              "a raise on its way as the game ends on another thread: given back in every order of the two");
        // What the look after the raise is for: without it the raise stays in
        // some orders, and in some of those with no clocks.txt for the next
        // start (the way out's request went first, and its look was called
        // off by the raise).
        Check(stayedBefore > 0 && unnamedBefore > 0 && unnamedBefore < stayedBefore,
              "the same without the look after the raise: the raise stays, in some orders with no clocks.txt");

        // No end begun: nothing is taken back, the raise stands.
        std::atomic<bool> ending{ false };
        std::atomic<uint32_t> held{ 1 };
        Check(clocks::RaisedIntoTheEnd(ending, held, 1) == 0 && held.load() == 1,
              "a raise with no end begun: kept");
        // An end begun and the way out already took the clock: held again
        // for the give-back; nothing raised, nothing to do.
        ending.store(true);
        held.store(0);
        Check(clocks::RaisedIntoTheEnd(ending, held, 5) == 5 && held.load() == 5 &&
                  clocks::RaisedIntoTheEnd(ending, held, 0) == 0,
              "a raise into the end: its clocks held again and given back by the raising thread");

        // clocks.txt's line into a buffer is the line the string has.
        clocks::Left left{};
        left.hoc = true;
        left.system[clocks::kCpu] = 1020000000u;
        left.set[clocks::kCpu] = 1785000000u;
        char line[clocks::kLeftBytes];
        const size_t length = clocks::Write(left, line, sizeof line);
        char small[8];
        Check(clocks::Write(left) == line && length == std::strlen(line) && line[length - 1] == '\n' &&
                  clocks::Write(left, small, sizeof small) == 7 && small[7] == 0 && clocks::Write(left, small, 0) == 0,
              "clocks.txt's line into a buffer: the same line, ended, cut where the buffer ends");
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
    TheGiveBackWithinATick();
    TheRaiseIntoTheEnd();
    TheHandheldBoost();
    std::printf("clock choice: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
