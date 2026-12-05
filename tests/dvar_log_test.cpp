// MW2_DVAR_LOG (runtime/dvar_log.h), with no title: a guest of this file's with dvars laid out as Advanced Warfare's
// are (name +0, flags +4, type +8, the current value +12, the default +44).
//   * the names: commas, spaces around a name, empty names and a name given twice; no name, no slot;
//   * a line a dvar, in the order named: a bool, an int (a negative one too), a float, with its default; a type that
//     is not one number says its type and first word; a name no registration has had says `not found`, and is found
//     once it is registered; the name's case does not matter;
//   * nothing before a level runs; nothing before 15 s after `sv_running` reads 1; once then, and not again until
//     the next level; a level that ends inside the settle says nothing;
//   * a console line: nothing for 29 presents, the values as they stand at the 30th (the title has carried the line
//     out by then), lines within those presents share one answer, and the next line is answered again;
//   * a value that is not the one a dvar's last line said: that dvar alone, within 30 presents, once; a name
//     registered since its `not found` too; never a dvar that has had no line, and not while a console line waits
//     for its answer (the answer has it);
//   * the lines read the dvar and never write it.
#include "dvar_log.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace guest
{
    uint8_t* Base()
    {
#ifdef _WIN32
        static uint8_t* const memory = [] {
            auto* space = static_cast<uint8_t*>(VirtualAlloc(nullptr, 1ull << 32, MEM_RESERVE, PAGE_READWRITE));
            VirtualAlloc(space + 0x84000000u, 1u << 20, MEM_COMMIT, PAGE_READWRITE);
            return space;
        }();
#else
        static uint8_t* const memory = static_cast<uint8_t*>(
            mmap(nullptr, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
#endif
        return memory;
    }
}

namespace
{
    int g_failures = 0, g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::printf("FAIL: %s\n", what.c_str());
    }

    using Lines = std::vector<std::string>;

    std::string Joined(const Lines& lines)
    {
        std::string all;
        for (const std::string& line : lines) all += line + " | ";
        return all;
    }

    void Same(const Lines& got, const Lines& want, const std::string& what)
    {
        Check(got == want, what + ": got " + Joined(got) + "wanted " + Joined(want));
    }

    // ---- the guest's dvars ---------------------------------------------------------------------------------
    uint32_t g_next = 0x84000000u;

    void Store(uint32_t at, uint32_t word) { *GuestPtr<be32>(at) = word; }
    uint32_t Bits(float real) { uint32_t bits; std::memcpy(&bits, &real, sizeof bits); return bits; }

    uint32_t Make(uint8_t type, uint32_t value, uint32_t fallback)
    {
        const uint32_t at = g_next;
        g_next += 0x80;
        std::memset(GuestPtr<uint8_t>(at), 0xEE, 0x80);    // what is not the value is not zero
        *GuestPtr<uint8_t>(at + 8) = type;
        if (type == dvar_log::kTypeBool)
        {
            *GuestPtr<uint8_t>(at + 12) = uint8_t(value);
            *GuestPtr<uint8_t>(at + 44) = uint8_t(fallback);
        }
        else
        {
            Store(at + 12, value);
            Store(at + 44, fallback);
        }
        return at;
    }

    struct Run
    {
        dvar_log::Log log;
        Lines lines;
        uint64_t clock = 1000, count = 0;
        explicit Run(const char* names) : log(names) {}
        // `presents` of the title, a millisecond apart; what was said in them.
        Lines Presents(int presents, uint64_t apart = 1)
        {
            lines.clear();
            for (int i = 0; i < presents; i++)
            {
                clock += apart;
                count++;
                log.Present(clock, [&](const char* line) { lines.push_back(line); });
            }
            return lines;
        }
    };
}

int main()
{
    using namespace dvar_log;

    // ---- the names -------------------------------------------------------------------------------------------
    Check(Log("r_dlightLimit,fx_draw_omniLight").Names() == 2, "two names are two");
    Check(Log(" r_dlightLimit , fx_draw_omniLight ,, R_DLIGHTLIMIT,").Names() == 2, "spaces, empty names and a name given twice are dropped");
    Check(Log("").Names() == 0 && Log(nullptr).Names() == 0 && Log(" , ").Names() == 0, "no name is no slot");
    Check(SameName("sv_running", "SV_Running") && !SameName("sv_running", "sv_runnin") && !SameName("sv_runnin", "sv_running"),
          "a name is the same whatever its case, and only whole");

    const uint32_t running = Make(kTypeBool, 0, 0);
    const uint32_t limit = Make(kTypeInt, 4, 4);
    const uint32_t omni = Make(kTypeBool, 1, 1);
    const uint32_t bias = Make(kTypeFloat, Bits(-1.5f), Bits(0.0f));
    const uint32_t below = Make(kTypeInt, uint32_t(-3), 7);
    const uint32_t text = Make(7, 0x8201A2B4u, 0x8201A2C0u);
    const auto level = [&](bool on) { *GuestPtr<uint8_t>(running + 12) = on ? 1 : 0; };

    // ---- once a level runs -----------------------------------------------------------------------------------
    {
        Run run("r_dlightLimit, fx_draw_omniLight,r_lodBias,below,a_string,missing");
        run.log.Note("sv_running", running);
        run.log.Note("r_dlightLimit", limit);
        run.log.Note("FX_draw_omnilight", omni);      // the case of the title's own name does not matter
        run.log.Note("r_lodBias", bias);
        run.log.Note("below", below);
        run.log.Note("a_string", text);
        run.log.Note("another", limit);
        run.log.Note(nullptr, limit);
        run.log.Note("missing", 0);                   // a registration that returned nothing

        Check(run.Presents(40000).empty(), "nothing is said before a level runs");
        level(true);
        Check(run.Presents(int(kSettleMs)).empty(), "nothing is said in the level's first 15 s");
        const Lines all = {
            "dvar: r_dlightLimit = 4 (default 4)",
            "dvar: fx_draw_omniLight = 1 (default 1)",
            "dvar: r_lodBias = -1.5 (default 0)",
            "dvar: below = -3 (default 7)",
            "dvar: a_string = type 7, 0x8201A2B4 (default type 7, 0x8201A2C0)",
            "dvar: missing not found",
        };
        Same(run.Presents(1), all, "15 s after the level runs: a line a name, in the order named");
        Check(run.Presents(40000).empty(), "and once: nothing more while the level runs");

        // The next level, with other values; a name registered since.
        level(false);
        Check(run.Presents(100).empty(), "nothing when the level ends");
        Store(limit + 12, 2);
        *GuestPtr<uint8_t>(omni + 12) = 0;
        run.log.Note("missing", below);
        Same(run.Presents(int(kLookFrames)),
             { "dvar: r_dlightLimit = 2 (default 4)", "dvar: fx_draw_omniLight = 0 (default 1)", "dvar: missing = -3 (default 7)" },
             "a value that is not the one last said, and a name registered since: those alone, within 30 presents");
        Check(run.Presents(1000).empty(), "and once");
        Store(bias + 12, Bits(2.25f));
        Same(run.Presents(int(kLookFrames)), { "dvar: r_lodBias = 2.25 (default 0)" }, "a float that changed is said alone");
        Store(bias + 12, Bits(-1.5f));
        run.Presents(int(kLookFrames));
        level(true);
        Check(run.Presents(int(kSettleMs)).empty(), "the next level: nothing in its first 15 s");
        const Lines next = run.Presents(1);
        Check(next.size() == 6 && next[0] == "dvar: r_dlightLimit = 2 (default 4)" && next[1] == "dvar: fx_draw_omniLight = 0 (default 1)"
              && next[5] == "dvar: missing = -3 (default 7)",
              "the next level: the values as they stand, the default as it was, the name registered since found: got " + Joined(next));

        // A level that ends inside its settle.
        level(false);
        run.Presents(10);
        level(true);
        run.Presents(int(kSettleMs) - 100);
        level(false);
        Check(run.Presents(40000).empty(), "a level that ends inside the settle says nothing");
        level(true);
        Check(run.Presents(int(kSettleMs)).empty() && run.Presents(1).size() == 6, "and the one after it counts its own 15 s");

        // The clock is the caller's: few presents, far apart.
        level(false);
        run.Presents(1);
        level(true);
        Check(run.Presents(1).empty() && run.Presents(2, kSettleMs / 2).size() == 6, "the settle is counted on the clock, not in presents");

        Check(*GuestPtr<be32>(limit + 12) == 2 && *GuestPtr<be32>(limit + 44) == 4 && *GuestPtr<uint8_t>(limit + 8) == kTypeInt
              && *GuestPtr<be32>(limit + 4) == 0xEEEEEEEEu && *GuestPtr<uint8_t>(omni + 12) == 0,
              "the dvars are read and never written");
        level(false);
    }

    // ---- after a console line --------------------------------------------------------------------------------
    {
        Store(limit + 12, 4);
        *GuestPtr<uint8_t>(omni + 12) = 1;
        Run run("r_dlightLimit,fx_draw_omniLight");
        run.log.Note("r_dlightLimit", limit);
        run.log.Note("fx_draw_omniLight", omni);
        Check(run.Presents(500).empty(), "no console line, no level: nothing");

        run.log.ConsoleRan();                          // the pump queued "r_dlightLimit 0;fx_draw_omniLight 0"
        Check(run.Presents(5).empty(), "a console line is not answered at once");
        Store(limit + 12, 0);                          // the title carries it out a few presents later
        *GuestPtr<uint8_t>(omni + 12) = 0;
        Check(run.Presents(int(kConsoleFrames) - 6).empty(), "nor for 29 presents");
        Same(run.Presents(1), { "dvar: r_dlightLimit = 0 (default 4)", "dvar: fx_draw_omniLight = 0 (default 1)" },
             "the 30th present after a console line: the values the title has by then");
        Check(run.Presents(500).empty(), "and once");

        run.log.ConsoleRan();
        run.Presents(10);
        run.log.ConsoleRan();                          // a second line inside the first one's presents
        run.Presents(10);
        run.log.ConsoleRan();
        Check(run.Presents(9).empty() && run.Presents(1).size() == 2, "lines within the 30 presents share the one answer, 30 after the first");
        Check(run.Presents(500).empty(), "which is the only one");
        run.log.ConsoleRan();
        Check(run.Presents(int(kConsoleFrames) - 1).empty() && run.Presents(1).size() == 2, "the next line is answered again");

        // Without `sv_running` registered there is no level to wait for, and a console line is still answered.
        run.log.ConsoleRan();
        Check(run.Presents(int(kConsoleFrames)).size() == 2, "a console line is answered with no level running");

        // Both at one present: one answer.
        run.log.Note("sv_running", running);
        level(true);
        run.Presents(int(kSettleMs) - int(kConsoleFrames));
        run.log.ConsoleRan();
        Check(run.Presents(int(kConsoleFrames) - 1).empty() && run.Presents(1).size() == 2,
              "the level's answer and a console line's due at one present are one answer");
        level(false);

        // A change while a console line waits for its answer is the answer's (a look falls inside the wait).
        while (run.count % kLookFrames != 10) run.Presents(1);
        run.log.ConsoleRan();
        run.Presents(1);
        Store(limit + 12, 3);
        Check(run.Presents(int(kConsoleFrames) - 2).empty(), "a change while a console line waits is not said apart");
        Same(run.Presents(1), { "dvar: r_dlightLimit = 3 (default 4)", "dvar: fx_draw_omniLight = 0 (default 1)" }, "the answer has it");
        Check(run.Presents(1000).empty(), "and it is not said again");

        // A dvar that has had no line says nothing when it changes.
        Run quiet("r_dlightLimit");
        quiet.log.Note("r_dlightLimit", limit);
        quiet.Presents(100);
        Store(limit + 12, 1);
        Check(quiet.Presents(1000).empty(), "a dvar that has had no line says nothing when it changes");
    }

    std::printf("dvar-log: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
