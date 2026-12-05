#pragma once
// The Switch's fourth core, which the system keeps for itself: where the
// game's threads may go, kept apart from libnx so that tests/core3_test.cpp
// checks the rules on a PC. runtime/switch/core3_switch.cpp is the Horizon
// side. docs/fourth-core.md says why the core needs care and how a player has
// it.
//
// An application has cores 0 to 2. Core 3 runs the system's services, and a
// process whose NPDM allows it may use it too: a patched hbl.nsp
// (switch/dev/hbl_core3.py), or a forwarder made in Sphaira with CPU Cores 4
// (ThreadInfo word 0x030073F7: cores 0 to 3, priorities 28 to 63). Sphaira
// asks for confirmation there ("Core 3 is shared with system services. Only
// enable this for homebrew that manages thread affinity correctly"), and this
// is the managing.
//
// MW2_CPU_CORES, the launcher's CPU cores row. Three placements:
//   unset (Today)  every thread may use core 3, where the process has it: the
//                  placement every console run of this port has had so far.
//                  Nothing here does anything then: no thread, no wrapper, the
//                  masks as platform_switch.cpp asks for them.
//   3     (Three)  every thread is kept to cores 0 to 2, which is what the
//                  process has without the system's core.
//   4     (Rules)  as 3, and the threads a rule names may use core 3: where
//                  and at what priority is the rule's (MW2_CPU_CORES_RULES).
//                  The meter reads the core's load every second and a
//                  failsafe gives the core back when the threads pinned to it
//                  hold more than 85 % of it for 2 s.
// MW2_CPU_CORES_TURN=<world frames> has the three take turns, so one run says
// what each is worth; the log's `core3:` line says what the core did meanwhile.
// MW2_CORE3 is not read any more: MW2_CPU_CORES=3 is MW2_CORE3=0.
//
// The design, the measuring and the failsafe are bo2-360-nx's
// (AlvaroEPena/bo2-360-nx, GPL-3.0, sdk/src/ui/switch_core3.cpp at dd18996):
// re-implemented here, for Advanced Warfare's threads. THIRD_PARTY.md.
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace core3
{
    constexpr uint32_t kCore3 = 1u << 3;
    // The cores an application has.
    constexpr uint32_t kApplication = 0b111;

    enum class Placement : uint8_t
    {
        Today,
        Rules,
        Three,
    };

    // MW2_CPU_CORES: unset or empty is Today, "3" Three, "4" Rules. Anything
    // else is Today, and `known` says it was not one of the three.
    inline Placement ParsePlacement(const char* text, bool* known = nullptr)
    {
        bool understood = true;
        Placement placement = Placement::Today;
        if (text && *text)
        {
            if (!std::strcmp(text, "3")) placement = Placement::Three;
            else if (!std::strcmp(text, "4")) placement = Placement::Rules;
            else understood = false;
        }
        if (known) *known = understood;
        return placement;
    }

    // What the log says, and the name a turn's arm goes by in the report's
    // second-by-second lines (no ';': frame_table.py reads one up to it).
    inline const char* Words(Placement placement)
    {
        switch (placement)
        {
        case Placement::Rules: return "the fourth core for the threads the rules name";
        case Placement::Three: return "cores 0 to 2 for every thread";
        default:               return "every thread may use the fourth core";
        }
    }
    inline const char* Label(Placement placement)
    {
        switch (placement)
        {
        case Placement::Rules: return "cores: the fourth by rule";
        case Placement::Three: return "cores: three";
        default:               return "cores: the fourth for every thread";
        }
    }

    // The short name of a placement: the turn's order in a sentence.
    inline const char* Name(Placement placement)
    {
        switch (placement)
        {
        case Placement::Rules: return "the fourth by rule";
        case Placement::Three: return "three";
        default:               return "every thread on four";
        }
    }

    // The turn's order, one arm after the other: today's placement, the rules,
    // three cores.
    inline Placement Next(Placement placement)
    {
        switch (placement)
        {
        case Placement::Today: return Placement::Rules;
        case Placement::Rules: return Placement::Three;
        default:               return Placement::Today;
        }
    }

    // ---- the rules ---------------------------------------------------------
    //
    // MW2_CPU_CORES_RULES="name[:mask[:priority]], ...": a thread whose name
    // starts with `name` (the title's own name for it, "Server", or one the
    // runtime registered it under; capitals do not matter) may use core 3 under
    // MW2_CPU_CORES=4.
    //   mask      the cores it gets: a number (0x8, core 3 alone); empty or "+",
    //             the cores it would have and core 3 as well. A thread alone on
    //             core 3 can be kept off it by nothing but the system's own
    //             priorities, so the one rule that pins is the sound's.
    //   priority  0 to 63, 0 or none: its own. Rules apply it while the rules
    //             are in force and give it back after.
    // The first rule that names a thread is its. Advanced Warfare's threads,
    // by their names in the console's logs (the cores line): Server, Worker0 to
    // 2, Backend, Database, Stream, Cinematic and Sound mix thread are the
    // title's; gpu ring consumer, recorder, vulkan presenter, shader compiler,
    // pipeline optimiser, texture reader and audio worker are the runtime's.
    // Of those, bo2-360-nx's rule (Server on all four cores, the sound threads
    // alone on core 3 at the sound's priority) has these two for its
    // counterparts: the XMA decoder runs on the thread that kicks it, so it is
    // the sound thread's own time.
    constexpr size_t kMaxRules = 16;
    constexpr size_t kNameLength = 32;
    inline constexpr const char* kDefaultRules = "Server, Sound mix:0x8:0x2A";

    struct Rule
    {
        char name[kNameLength];
        uint32_t mask;   // 0: its own cores and core 3
        int priority;    // 0: its own
    };

    struct Rules
    {
        Rule rule[kMaxRules];
        size_t count = 0;
    };

    namespace detail
    {
        inline std::string Trim(const std::string& text)
        {
            size_t from = 0, to = text.size();
            while (from < to && std::isspace(static_cast<unsigned char>(text[from]))) from++;
            while (to > from && std::isspace(static_cast<unsigned char>(text[to - 1]))) to--;
            return text.substr(from, to - from);
        }

        // All of `text` as a number from `least` to `most`, else false.
        inline bool Number(const std::string& text, long least, long most, long& out)
        {
            if (text.empty()) return false;
            char* end = nullptr;
            const long value = std::strtol(text.c_str(), &end, 0);
            if (*end || value < least || value > most) return false;
            out = value;
            return true;
        }

        inline void Problem(std::string& problems, const std::string& text)
        {
            if (!problems.empty()) problems += "; ";
            problems += text;
        }
    }

    // The rules in `text`, up to kMaxRules; an entry that is not one is left
    // out and said in `problems`. False when there is any problem.
    inline bool ParseRules(const char* text, Rules& out, std::string& problems)
    {
        out.count = 0;
        problems.clear();
        if (!text) return true;
        const std::string all = text;
        size_t at = 0;
        while (at <= all.size())
        {
            const size_t end = std::min(all.find(',', at), all.size());
            const std::string entry = detail::Trim(all.substr(at, end - at));
            at = end + 1;
            if (entry.empty()) continue;
            if (out.count == kMaxRules)
            {
                detail::Problem(problems, "more than " + std::to_string(kMaxRules) + " rules: \"" + entry +
                                              "\" and the rest are left out");
                break;
            }
            std::string field[3];
            size_t fields = 0, from = 0;
            for (;;)
            {
                const size_t colon = entry.find(':', from);
                if (fields < 3) field[fields] = detail::Trim(entry.substr(from, colon == std::string::npos ? colon : colon - from));
                fields++;
                if (colon == std::string::npos) break;
                from = colon + 1;
            }
            Rule rule{};
            rule.mask = 0;
            rule.priority = 0;
            if (field[0].empty())
            {
                detail::Problem(problems, "\"" + entry + "\" names no thread");
                continue;
            }
            if (field[0].size() >= kNameLength)
            {
                detail::Problem(problems, "\"" + field[0] + "\" is longer than " + std::to_string(kNameLength - 1) +
                                              " letters");
                continue;
            }
            if (fields > 3)
            {
                detail::Problem(problems, "\"" + entry + "\" has more than a name, a mask and a priority");
                continue;
            }
            long number = 0;
            if (!field[1].empty() && field[1] != "+")
            {
                if (!detail::Number(field[1], 1, 0xFF, number))
                {
                    detail::Problem(problems, "\"" + entry + "\": the mask " + field[1] + " is not a number from 1 to 0xFF");
                    continue;
                }
                rule.mask = uint32_t(number);
            }
            if (!field[2].empty())
            {
                if (!detail::Number(field[2], 0, 63, number))
                {
                    detail::Problem(problems, "\"" + entry + "\": the priority " + field[2] + " is not a number from 0 to 63");
                    continue;
                }
                rule.priority = int(number);
            }
            std::snprintf(rule.name, sizeof rule.name, "%s", field[0].c_str());
            out.rule[out.count++] = rule;
        }
        return problems.empty();
    }

    // The first rule that names a thread of that name: its name is the start of
    // the thread's, whatever the capitals.
    inline const Rule* Match(const Rules& rules, const char* thread)
    {
        if (!thread) return nullptr;
        for (size_t i = 0; i < rules.count; i++)
        {
            const char* name = rules.rule[i].name;
            size_t n = 0;
            while (name[n] && thread[n] &&
                   std::tolower(static_cast<unsigned char>(name[n])) == std::tolower(static_cast<unsigned char>(thread[n])))
                n++;
            if (!name[n]) return &rules.rule[i];
        }
        return nullptr;
    }

    // Whether the rule gives a thread core 3 alone: the one kind of placement
    // a priority above the others' can keep them from, so what the log says
    // before it happens.
    inline bool Pins(const Rule& rule) { return rule.mask == kCore3; }

    // ---- where a thread goes -----------------------------------------------

    // What svcSetThreadCoreMask takes: the ideal core (-1: none) and the cores.
    struct Cores
    {
        int32_t ideal;
        uint32_t mask;
    };

    namespace detail
    {
        // The ideal core a changed mask may have: a lone core is its own, else
        // the one asked for if the mask has it, else none (the kernel refuses
        // an ideal core outside the mask).
        inline int32_t Ideal(uint32_t mask, int32_t asked)
        {
            if (mask && (mask & (mask - 1)) == 0) return int32_t(__builtin_ctz(mask));
            return asked >= 0 && asked < 32 && ((mask >> asked) & 1) ? asked : -1;
        }

        // The ask as it was made: its ideal core stays unless the mask lost it.
        inline int32_t Kept(uint32_t mask, int32_t asked)
        {
            return asked >= 0 && (asked >= 32 || !((mask >> asked) & 1)) ? -1 : asked;
        }
    }

    // The cores a thread gets, from the cores it asked for (every thread's ask
    // is the platform layer's, or libnx's whole-process mask) and the cores the
    // process has. `rule` is the rule that names the thread, if any. Today
    // gives what was asked for, as it was asked. Three takes every core but
    // the application's three away, and never leaves a thread with none. Rules
    // is Three and, for a thread a rule names, the rule's mask, or its own
    // with core 3 added. A process that has no core beyond the application's
    // is not changed by any of them.
    inline Cores Place(Placement placement, uint32_t process, Cores asked, const Rule* rule = nullptr)
    {
        uint32_t wanted = asked.mask & process;
        if (!wanted) wanted = process;
        const bool more = (process & ~kApplication) != 0;
        if (placement == Placement::Today || !more) return { detail::Kept(wanted, asked.ideal), wanted };
        uint32_t kept = wanted & kApplication;
        if (!kept) kept = process & kApplication;
        if (!kept) kept = process;
        if (placement == Placement::Rules && rule)
        {
            const uint32_t ruled = rule->mask ? (rule->mask & process) : (kept | (process & kCore3));
            if (ruled) return { detail::Ideal(ruled, asked.ideal), ruled };
        }
        return { detail::Ideal(kept, asked.ideal), kept };
    }

    // What a thread that no rule names may have of `mask` in a placement: for
    // the sizes of the pools that start a thread for each core.
    inline uint32_t Allowed(Placement placement, uint32_t process, uint32_t mask)
    {
        return Place(placement, process, { -1, mask }).mask;
    }

    // ---- the failsafe ------------------------------------------------------
    //
    // The system's services are on core 3, and a thread of ours that holds it
    // above their priorities keeps them from running: on a console that was
    // the whole console frozen (bo2-360-nx, a Switch Lite, a hard reset). Each
    // second the meter says what share of core 3 the threads pinned to it
    // took, and past `percent` for `seconds` in a row the rules end.
    struct Failsafe
    {
        uint32_t percent = 85;
        uint32_t seconds = 2;
        uint32_t over = 0;   // seconds in a row so far

        bool Armed() const { return percent && seconds; }

        // One second's reading: the share of core 3 our pinned threads held,
        // in percent, and whether they are placed there now. True: end the
        // rules now. Only above the limit counts, not at it.
        bool Step(uint32_t held, bool placed)
        {
            if (!Armed() || !placed || held <= percent)
            {
                over = 0;
                return false;
            }
            if (++over < seconds) return false;
            over = 0;
            return true;
        }
    };

    // MW2_CPU_CORES_FAILSAFE=<percent>[,<seconds>]: 85 and 2 unless said; 0
    // turns it off. False, and `out` as it was, for anything else.
    inline bool ParseFailsafe(const char* text, Failsafe& out)
    {
        if (!text || !*text) return true;
        const std::string all = text;
        const size_t comma = all.find(',');
        long percent = 0, seconds = out.seconds;
        if (!detail::Number(detail::Trim(all.substr(0, comma)), 0, 100, percent)) return false;
        if (comma != std::string::npos && !detail::Number(detail::Trim(all.substr(comma + 1)), 1, 3600, seconds))
            return false;
        out.percent = uint32_t(percent);
        out.seconds = uint32_t(seconds);
        out.over = 0;
        return true;
    }

    // ---- the turn ----------------------------------------------------------
    //
    // MW2_CPU_CORES_TURN=<world frames>: each placement for so many frames,
    // in Next's order, from the one chosen. Frames of a menu or a loading
    // screen are not counted.
    struct Turn
    {
        uint32_t every = 0;
        uint32_t frames = 0;

        // A frame is finished. True when the arm's frames are done.
        bool Frame(bool world)
        {
            if (!every || !world) return false;
            if (++frames < every) return false;
            frames = 0;
            return true;
        }
    };

    // ---- the meter ---------------------------------------------------------
    //
    // A thread on core 3 reads that core's idle time (the kernel tells it only
    // to a thread running there) and the processor time of our threads. The
    // kernel keeps no thread's time by core: a thread that may also run
    // elsewhere cannot be split, so only the threads pinned to core 3 are
    // counted as ours there, and the rest of what the core did is the system's
    // and any of ours that was allowed on it.

    // One reading, in system ticks.
    struct Second
    {
        uint64_t elapsed = 0;   // since the one before
        uint64_t idle = 0;      // core 3's idle time in it
        uint64_t pinned = 0;    // processor time of our threads pinned to core 3
        uint64_t ours = 0;      // processor time of every thread of ours, on every core
    };

    // part / whole in percent, cut; 0 where there is no whole.
    inline uint32_t Percent(uint64_t part, uint64_t whole)
    {
        return whole ? uint32_t(std::min<uint64_t>(part * 100 / whole, 0xFFFFFFFFull)) : 0u;
    }

    // What of core 3 was worked in the second, and what of that our pinned
    // threads did (never more than the core worked).
    inline uint64_t Busy(const Second& s) { return s.elapsed - std::min(s.idle, s.elapsed); }
    inline uint32_t BusyPercent(const Second& s) { return Percent(Busy(s), s.elapsed); }
    inline uint32_t HeldPercent(const Second& s) { return Percent(std::min(s.pinned, Busy(s)), s.elapsed); }

    // Seconds added up, for the line that says them every so often.
    struct Window
    {
        uint64_t elapsed = 0, busy = 0, pinned = 0, ours = 0;
        uint32_t seconds = 0;
        uint32_t worst = 0;   // the busiest second, in percent of core 3

        void Add(const Second& s)
        {
            elapsed += s.elapsed;
            busy += Busy(s);
            pinned += std::min(s.pinned, Busy(s));
            ours += s.ours;
            seconds++;
            worst = std::max(worst, core3::BusyPercent(s));
        }
        void Clear() { *this = Window{}; }
        uint32_t BusyPercent() const { return Percent(busy, elapsed); }
        uint32_t PinnedPercent() const { return Percent(pinned, elapsed); }
        // Core 3's work that is not our pinned threads': the system's, and any
        // of ours that was allowed there and ran there.
        uint32_t RestPercent() const { return Percent(busy - pinned, elapsed); }
        // Every thread of ours, in percent of one core.
        uint32_t OursPercent() const { return Percent(ours, elapsed); }
    };

    // The line's figures, as the log says them.
    inline std::string Summary(const Window& w)
    {
        char text[320];
        std::snprintf(text, sizeof text,
                      "core 3 busy %u %% (idle %u %%), the busiest second %u %%; our threads pinned there %u %%; the rest, "
                      "%u %%, is the system's and any thread of ours that may run on it (all of ours take %u %% of a core "
                      "over every core they may use)",
                      w.BusyPercent(), 100 - std::min(w.BusyPercent(), 100u), w.worst, w.PinnedPercent(), w.RestPercent(),
                      w.OursPercent());
        return text;
    }

    // MW2_CPU_CORES_LOG=<seconds>: how often the line is written; 0 never.
    // False for anything else, and `out` as it was.
    inline bool ParseSeconds(const char* text, uint32_t& out)
    {
        if (!text || !*text) return true;
        long seconds = 0;
        if (!detail::Number(detail::Trim(text), 0, 3600, seconds)) return false;
        out = uint32_t(seconds);
        return true;
    }

    // MW2_CPU_CORES_SPIN=<percent>: a test thread that works that share of
    // every 100 ms at the lowest priority a process has, pinned to core 3 by a
    // rule of its own, so that the failsafe is seen to act (with a lower limit:
    // MW2_CPU_CORES_FAILSAFE=20,2). 1 to 90, which leaves the kernel's own
    // threads on that core ten milliseconds in a hundred; 0 none.
    inline bool ParseSpin(const char* text, uint32_t& out)
    {
        if (!text || !*text) return true;
        long percent = 0;
        if (!detail::Number(detail::Trim(text), 0, 90, percent)) return false;
        out = uint32_t(percent);
        return true;
    }
    inline constexpr const char* kSpinnerName = "core3 test spinner";

    // ---- the Horizon side (runtime/switch/core3_switch.cpp) ----------------
    //
    // Thread handles are libnx's Handle, a uint32_t; 0xFFFF8000 is the calling
    // thread's (CUR_THREAD_HANDLE). Results are libnx's, 0 for success. Every
    // function is cheap and does nothing where the process has no fourth core
    // or MW2_CPU_CORES, _TURN and _LOG are not set.

    // The process's cores (svcGetInfo's core mask): the application's three
    // and, where its NPDM allows, the system's.
    uint32_t ProcessCores();
    // What the placement leaves of `mask` for a thread no rule names.
    uint32_t Allowed(uint32_t mask);
    // A thread asks for cores: it gets what the placement gives (Place) and
    // the ask is kept for when the placement changes.
    uint32_t SetMask(uint32_t thread, int32_t ideal, uint32_t mask);
    // A thread is given a priority: a thread a rule names that has one of its
    // own for the rules gets that while they are in force.
    uint32_t SetPriority(uint32_t thread, int32_t priority);
    // Every thread libnx makes passes through here (platform_switch.cpp's
    // threadCreate): the entry that is given to libnx, and what it is given as
    // its argument, in place of the thread's own, which the new thread calls
    // after it has taken its place; or the thread's own, unchanged, where
    // nothing is to be done. Created is the thread's handle once it exists.
    // Dropped: the thread was not made.
    void WrapEntry(void (*entry)(void*), void* argument, void (**wrapped)(void*), void** wrappedArgument);
    void DropEntry(void* wrappedArgument);
    void Created(uint32_t handle);
    // The calling thread has a name (the title's own, crash_switch.cpp's
    // ThreadNamed, or the runtime's, RegisterThread): a rule may name it.
    void ThreadNamed(const char* name);
    // A frame is finished, on the ring consumer's thread: the turn a step.
    void Frame(bool world);
}
