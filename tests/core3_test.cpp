// The Switch's fourth core (runtime/switch/core3_switch.h), checked on a PC:
// the rules MW2_CPU_CORES_RULES is read as, the cores each placement leaves a
// thread, the failsafe's decision on a load that is made up, the turn's order
// and the meter's arithmetic. The threads, the kernel and the console are not
// here: what is checked is what they are asked.
//
//   * Unset, MW2_CPU_CORES is Today's placement and Place gives every thread
//     the cores it asked for, as it asked (the ideal core included): the masks
//     platform_switch.cpp has always asked for are the masks a console run
//     without the setting has.
//   * 3 takes the fourth core out of every mask and 4 does as well, except for
//     the threads a rule names; a mask is never left empty, an ideal core
//     outside the mask is never given, and a process that has no fourth core
//     is not changed by any of the three.
//   * The rules are "name[:mask[:priority]]" separated by commas, the name a
//     case-blind start of the thread's; a bad entry is said and left out.
//   * The failsafe ends the rules when the threads pinned to core 3 hold more
//     than its percent for its seconds in a row, and not at the limit.
//   * The turn counts the world's frames, in the order today's, by rule, three.
#include "switch/core3_switch.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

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

    using core3::Cores;
    using core3::Placement;
    using core3::Rule;
    using core3::Rules;

    std::string Hex(uint32_t mask) { char text[16]; std::snprintf(text, sizeof text, "0x%X", mask); return text; }

    std::string Show(const Cores& c) { return "ideal " + std::to_string(c.ideal) + " mask " + Hex(c.mask); }

    void Same(const Cores& got, int32_t ideal, uint32_t mask, const std::string& what)
    {
        Check(got.ideal == ideal && got.mask == mask,
              what + ": expected ideal " + std::to_string(ideal) + " mask " + Hex(mask) + ", got " + Show(got));
    }

    constexpr uint32_t kFour = 0b1111;      // a process with the system's core
    constexpr uint32_t kThree = 0b0111;     // the usual launch

    // ---- the setting -------------------------------------------------------
    void Setting()
    {
        bool known = false;
        Check(core3::ParsePlacement(nullptr, &known) == Placement::Today && known, "unset is today's");
        Check(core3::ParsePlacement("", &known) == Placement::Today && known, "empty is today's");
        Check(core3::ParsePlacement("3", &known) == Placement::Three && known, "3 is three cores");
        Check(core3::ParsePlacement("4", &known) == Placement::Rules && known, "4 is the rules");
        Check(core3::ParsePlacement("5", &known) == Placement::Today && !known, "5 is today's and not a choice");
        Check(core3::ParsePlacement("0", &known) == Placement::Today && !known, "0 (MW2_CORE3's old word) is not a choice");
        Check(core3::ParsePlacement("rules", &known) == Placement::Today && !known, "words are not a choice");
        Check(core3::ParsePlacement("34", &known) == Placement::Today && !known, "34 is not a choice");
        Check(core3::ParsePlacement("3", nullptr) == Placement::Three, "no known pointer given");

        // The names: three different ones each, nothing the report's lines would cut at.
        const Placement all[] = { Placement::Today, Placement::Rules, Placement::Three };
        for (const Placement a : all)
        {
            Check(std::strchr(core3::Label(a), ';') == nullptr, std::string("label has no semicolon: ") + core3::Label(a));
            Check(!std::isdigit(static_cast<unsigned char>(core3::Label(a)[0])), "a label does not begin with a number");
            Check(core3::Words(a)[0] != 0 && core3::Name(a)[0] != 0, "words and name are not empty");
            for (const Placement b : all)
                if (a != b)
                {
                    Check(std::strcmp(core3::Label(a), core3::Label(b)) != 0, "labels differ");
                    Check(std::strcmp(core3::Words(a), core3::Words(b)) != 0, "words differ");
                    Check(std::strcmp(core3::Name(a), core3::Name(b)) != 0, "names differ");
                }
        }
    }

    // ---- the rules ---------------------------------------------------------
    void ParsingRules()
    {
        Rules rules;
        std::string problems;

        // The default: Server may use core 3 as well as its own cores, the sound
        // mixer is alone on it at the sound's priority.
        Check(core3::ParseRules(core3::kDefaultRules, rules, problems) && problems.empty(), "the default rules parse");
        Check(rules.count == 2, "the default is two rules");
        if (rules.count == 2)
        {
            Check(!std::strcmp(rules.rule[0].name, "Server") && rules.rule[0].mask == 0 && rules.rule[0].priority == 0,
                  "Server: its own cores and core 3, its own priority");
            Check(!std::strcmp(rules.rule[1].name, "Sound mix") && rules.rule[1].mask == 0x8 &&
                      rules.rule[1].priority == 0x2A,
                  "Sound mix: core 3 alone at 0x2A");
            Check(!core3::Pins(rules.rule[0]) && core3::Pins(rules.rule[1]), "only the sound's pins");
        }

        // bo2-360-nx's own, as it is written in their settings.
        Check(core3::ParseRules("Server:0xF:59, Sound Mix:0x8:43, XMA Decoder:0x8:43", rules, problems) && rules.count == 3,
              "bo2-360-nx's rules parse");
        if (rules.count == 3)
        {
            Check(rules.rule[0].mask == 0xF && rules.rule[0].priority == 59, "Server:0xF:59");
            Check(rules.rule[2].mask == 0x8 && rules.rule[2].priority == 43 && !std::strcmp(rules.rule[2].name, "XMA Decoder"),
                  "a name with a space, and decimal priority");
        }

        // Forms of an entry.
        Check(core3::ParseRules("A", rules, problems) && rules.count == 1 && rules.rule[0].mask == 0 &&
                  rules.rule[0].priority == 0, "a name alone");
        Check(core3::ParseRules("A:+", rules, problems) && rules.count == 1 && rules.rule[0].mask == 0, "+ is its own cores and core 3");
        Check(core3::ParseRules("A::0x2A", rules, problems) && rules.count == 1 && rules.rule[0].mask == 0 &&
                  rules.rule[0].priority == 0x2A, "an empty mask and a priority");
        Check(core3::ParseRules("A:8", rules, problems) && rules.rule[0].mask == 8, "a decimal mask");
        Check(core3::ParseRules("  A  :  0x8  :  42  ", rules, problems) && rules.count == 1 && rules.rule[0].mask == 8 &&
                  rules.rule[0].priority == 42 && !std::strcmp(rules.rule[0].name, "A"), "spaces around fields");
        Check(core3::ParseRules("A:0x8:0", rules, problems) && rules.rule[0].priority == 0, "priority 0 keeps its own");
        Check(core3::ParseRules("A:0x8:63", rules, problems) && rules.rule[0].priority == 63, "priority 63 is the highest number");
        Check(!core3::ParseRules("A:0x8:64", rules, problems) && rules.count == 0, "priority 64 is over the highest number");
        Check(core3::ParseRules("A:0xFF", rules, problems) && rules.rule[0].mask == 0xFF, "mask 0xFF is the most");
        Check(core3::ParseRules("A,B,,C,", rules, problems) && rules.count == 3, "empty entries are nothing");
        Check(core3::ParseRules(nullptr, rules, problems) && rules.count == 0, "no text is no rules");
        Check(core3::ParseRules("", rules, problems) && rules.count == 0, "empty text is no rules");
        Check(core3::ParseRules("A;B", rules, problems) && rules.count == 1 && !std::strcmp(rules.rule[0].name, "A;B"),
              "a semicolon is part of a name: rules are told apart by commas");

        // Bad entries are said and left out; the good ones around them stay.
        Check(!core3::ParseRules("Server:0x8:99", rules, problems) && rules.count == 0 && problems.find("99") != std::string::npos,
              "priority 99 is refused and said");
        Check(!core3::ParseRules("Server:0x8:-1", rules, problems) && rules.count == 0, "a negative priority is refused");
        Check(!core3::ParseRules("Server:abc", rules, problems) && rules.count == 0 && problems.find("abc") != std::string::npos,
              "a mask that is not a number is refused and said");
        Check(!core3::ParseRules("Server:0", rules, problems) && rules.count == 0, "a mask of nothing is refused");
        Check(!core3::ParseRules("Server:0x100", rules, problems) && rules.count == 0, "a mask over 0xFF is refused");
        Check(!core3::ParseRules(":0x8", rules, problems) && rules.count == 0, "no name is refused");
        Check(!core3::ParseRules("Server:0x8:1:2", rules, problems) && rules.count == 0, "four fields are refused");
        Check(!core3::ParseRules("Server:0x8x", rules, problems) && rules.count == 0, "half a number is refused");
        Check(!core3::ParseRules("Server:0x8:4x", rules, problems) && rules.count == 0, "half a priority is refused");
        Check(!core3::ParseRules(std::string(40, 'x').c_str(), rules, problems) && rules.count == 0 &&
                  problems.find("longer than") != std::string::npos, "a name of 40 letters is refused");
        Check(core3::ParseRules(std::string(31, 'x').c_str(), rules, problems) && rules.count == 1 &&
                  std::strlen(rules.rule[0].name) == 31, "a name of 31 letters is the longest");
        Check(!core3::ParseRules("Bad:x, Good:0x8, Worse:0x8:70, Fine", rules, problems) && rules.count == 2 &&
                  !std::strcmp(rules.rule[0].name, "Good") && !std::strcmp(rules.rule[1].name, "Fine"),
              "good entries survive bad ones");
        // Two problems are both said.
        Check(!core3::ParseRules("Bad:x, Worse:0x8:70", rules, problems) && problems.find("Bad") != std::string::npos &&
                  problems.find("Worse") != std::string::npos, "every problem is said");

        // At most kMaxRules.
        std::string many;
        for (size_t i = 0; i < core3::kMaxRules + 3; i++) many += (i ? ",R" : "R") + std::to_string(i);
        Check(!core3::ParseRules(many.c_str(), rules, problems) && rules.count == core3::kMaxRules &&
                  problems.find("more than") != std::string::npos, "the rules past the sixteenth are said and left out");
        std::string sixteen;
        for (size_t i = 0; i < core3::kMaxRules; i++) sixteen += (i ? ",R" : "R") + std::to_string(i);
        Check(core3::ParseRules(sixteen.c_str(), rules, problems) && rules.count == core3::kMaxRules, "sixteen rules fit");
        // Parsing again starts from nothing.
        core3::ParseRules("A,B", rules, problems);
        core3::ParseRules("C", rules, problems);
        Check(rules.count == 1 && !std::strcmp(rules.rule[0].name, "C"), "a second parse replaces the first");
    }

    void Matching()
    {
        Rules rules;
        std::string problems;
        core3::ParseRules("Server, Sound mix:0x8:0x2A, Worker:0x3", rules, problems);
        const auto name = [&](const char* thread) -> std::string {
            const Rule* rule = core3::Match(rules, thread);
            return rule ? rule->name : "-";
        };
        Check(name("Server") == "Server", "Server is named by its own rule");
        Check(name("Sound mix thread") == "Sound mix", "the title's name for the sound's thread starts with the rule's");
        Check(name("sound MIX thread") == "Sound mix", "capitals do not matter");
        Check(name("Servers") == "Server", "a name that starts with the rule's is named");
        Check(name("Worker0") == "Worker" && name("Worker2") == "Worker", "the workers share a rule");
        Check(name("A Server") == "-", "only the start of a name counts");
        Check(name("Sound") == "-", "a name shorter than the rule's is not named by it");
        Check(name("Sound mi") == "-", "nor one that stops short of it");
        Check(name("") == "-" && name("Backend") == "-" && name("gpu ring consumer") == "-", "the rest are not named");
        Check(core3::Match(rules, nullptr) == nullptr, "no name, no rule");
        // The first rule that names a thread is its.
        core3::ParseRules("Sound:0x8, Sound mix:0x3", rules, problems);
        Check(name("Sound mix thread") == "Sound", "the first rule that names it wins");
        Rules none;
        Check(core3::Match(none, "Server") == nullptr, "no rules name nothing");
    }

    // ---- where a thread goes -----------------------------------------------
    void Places()
    {
        const Rule server{ "Server", 0, 0 };
        const Rule sound{ "Sound mix", 0x8, 0x2A };
        const Rule fourAll{ "Server", 0xF, 59 };

        // What platform_switch.cpp asks for, role by role, on a process with the system's core.
        const Cores prime{ 2, 0b0100 };            // the ring consumer: core 2 alone
        const Cores performance{ 0, 0b1011 };      // the title's frame threads, the main thread, the sound's: off core 2
        const Cores spare{ -1, 0b1111 };           // workers, spare threads, and libnx's own threads: all of them

        // Today: the ask, as it was made.
        Same(core3::Place(Placement::Today, kFour, prime), 2, 0b0100, "today: the ring consumer");
        Same(core3::Place(Placement::Today, kFour, performance), 0, 0b1011, "today: a frame thread keeps core 3");
        Same(core3::Place(Placement::Today, kFour, spare), -1, 0b1111, "today: a spare thread keeps core 3");
        Same(core3::Place(Placement::Today, kFour, { -1, 0b0001 }), -1, 0b0001, "today: a lone core with no ideal stays as asked");
        Same(core3::Place(Placement::Today, kFour, { 3, 0b1000 }), 3, 0b1000, "today: a thread that asked for core 3 alone");
        Same(core3::Place(Placement::Today, kFour, performance, &sound), 0, 0b1011, "today: a rule changes nothing");
        // Today does not make a mask of cores the process has not got.
        Same(core3::Place(Placement::Today, kThree, spare), -1, 0b0111, "today on three cores: the mask is the process's");
        Same(core3::Place(Placement::Today, kThree, { 0, 0b1011 }), 0, 0b0011, "today on three cores: core 3 is not there to ask");
        Same(core3::Place(Placement::Today, kFour, { -1, 0 }), -1, 0b1111, "an empty ask is the process's cores");

        // Three: the fourth core is out of every mask.
        Same(core3::Place(Placement::Three, kFour, prime), 2, 0b0100, "three: the ring consumer is where it was");
        Same(core3::Place(Placement::Three, kFour, performance), 0, 0b0011, "three: a frame thread keeps cores 0 and 1");
        Same(core3::Place(Placement::Three, kFour, spare), -1, 0b0111, "three: a spare thread keeps cores 0 to 2");
        Same(core3::Place(Placement::Three, kFour, { 3, 0b1000 }), -1, 0b0111, "three: a thread that asked for core 3 alone gets the three");
        Same(core3::Place(Placement::Three, kFour, { 1, 0b1010 }), 1, 0b0010, "three: the ideal core stays when the mask has it");
        Same(core3::Place(Placement::Three, kFour, { 3, 0b1011 }), -1, 0b0011, "three: an ideal core 3 is no ideal core without it");
        Same(core3::Place(Placement::Three, kFour, performance, &sound), 0, 0b0011, "three: a rule changes nothing");
        Same(core3::Place(Placement::Three, kFour, { -1, 0 }), -1, 0b0111, "three: an empty ask is the three");

        // Rules: three, and the named threads' own.
        Same(core3::Place(Placement::Rules, kFour, prime), 2, 0b0100, "rules: the ring consumer, named by none");
        Same(core3::Place(Placement::Rules, kFour, performance), 0, 0b0011, "rules: a thread named by none loses core 3");
        Same(core3::Place(Placement::Rules, kFour, spare), -1, 0b0111, "rules: so does a spare one");
        Same(core3::Place(Placement::Rules, kFour, performance, &server), 0, 0b1011,
             "rules: Server keeps the cores it has, and core 3");
        Same(core3::Place(Placement::Rules, kFour, spare, &server), -1, 0b1111, "rules: a Server libnx made has all four");
        Same(core3::Place(Placement::Rules, kFour, { 0, 0b0011 }, &server), 0, 0b1011, "rules: Server that had two cores has them and core 3");
        Same(core3::Place(Placement::Rules, kFour, performance, &sound), 3, 0b1000, "rules: the sound is on core 3 alone, and its ideal");
        Same(core3::Place(Placement::Rules, kFour, spare, &sound), 3, 0b1000, "rules: whatever it asked for");
        Same(core3::Place(Placement::Rules, kFour, performance, &fourAll), 0, 0b1111, "rules: bo2-360-nx's 0xF is all four cores, ideal 0 kept");
        Same(core3::Place(Placement::Rules, kFour, spare, &fourAll), -1, 0b1111, "rules: 0xF with no ideal");

        // A process without the fourth core is not changed by any placement.
        for (const Placement p : { Placement::Today, Placement::Rules, Placement::Three })
        {
            const std::string at = std::string(" (") + core3::Name(p) + ", three cores)";
            Same(core3::Place(p, kThree, prime), 2, 0b0100, "the ring consumer" + at);
            Same(core3::Place(p, kThree, { 0, 0b0011 }), 0, 0b0011, "a frame thread" + at);
            Same(core3::Place(p, kThree, { -1, 0b0111 }), -1, 0b0111, "a spare thread" + at);
            Same(core3::Place(p, kThree, { 0, 0b0011 }, &sound), 0, 0b0011, "a rule changes nothing" + at);
            Same(core3::Place(p, kThree, { 3, 0b1000 }), -1, 0b0111, "a thread that asked for core 3 gets what there is" + at);
        }

        // Never an empty mask, whatever is asked.
        for (const Placement p : { Placement::Today, Placement::Rules, Placement::Three })
            for (uint32_t process : { 0b0111u, 0b1111u, 0b1000u })
                for (uint32_t ask : { 0u, 1u, 4u, 8u, 0xBu, 0xFu, 0xF0u })
                    for (const Rule* rule : { static_cast<const Rule*>(nullptr), &server, &sound })
                    {
                        const Cores c = core3::Place(p, process, { -1, ask }, rule);
                        Check(c.mask != 0 && (c.mask & ~process) == 0,
                              std::string("a mask the process has: ") + core3::Name(p) + " process " + Hex(process) + " ask " + Hex(ask) +
                                  " -> " + Hex(c.mask));
                        Check(c.ideal == -1 || (c.ideal < 32 && ((c.mask >> c.ideal) & 1)), "the ideal core is in the mask: " + Show(c));
                    }
        // A rule that names cores the process has not got is the placement without it.
        const Rule elsewhere{ "X", 0b10000, 0 };
        Same(core3::Place(Placement::Rules, kFour, spare, &elsewhere), -1, 0b0111, "a rule's cores that are not there are not given");

        // Nothing else of the placement changes with the Switch 2's cores in the process.
        Same(core3::Place(Placement::Today, 0xFF, { -1, 0xFF }), -1, 0xFF, "the Switch 2: today's is all of them");
        Same(core3::Place(Placement::Three, 0xFF, { -1, 0xFF }), -1, 0b0111, "the Switch 2: three keeps the application's three");
        Same(core3::Place(Placement::Three, 0xFF, { 0, 0xFB }), 0, 0b0011, "the Switch 2: the frame threads keep two");

        // What a pool sized by the cores sees.
        Check(core3::Allowed(Placement::Today, kFour, 0b1111) == 0b1111, "pools on four: today's is four");
        Check(core3::Allowed(Placement::Three, kFour, 0b1111) == 0b0111, "pools on four: three is three");
        Check(core3::Allowed(Placement::Rules, kFour, 0b1011) == 0b0011, "pools on four: rules take it from the frame threads");
        Check(core3::Allowed(Placement::Rules, kThree, 0b0111) == 0b0111, "pools on three: nothing changes");
    }

    // ---- the failsafe ------------------------------------------------------
    // A load that is made up: our pinned threads' share of core 3 each second.
    int Trips(core3::Failsafe& f, const std::vector<uint32_t>& series, bool placed = true)
    {
        int first = -1;
        for (size_t i = 0; i < series.size(); i++)
            if (f.Step(series[i], placed) && first < 0) first = int(i);
        return first;
    }

    void Failsafes()
    {
        const auto fresh = [] { return core3::Failsafe{}; };
        {
            auto f = fresh();
            Check(f.percent == 85 && f.seconds == 2 && f.Armed(), "the default is 85 % for 2 s");
        }
        // Over for two seconds in a row.
        { auto f = fresh(); Check(Trips(f, { 90, 90 }) == 1, "two seconds at 90 %: it acts at the second"); }
        { auto f = fresh(); Check(Trips(f, { 90 }) == -1, "one second at 90 %: it waits"); }
        { auto f = fresh(); Check(Trips(f, { 90, 50, 90 }) == -1, "a second under the limit between: it does not act"); }
        { auto f = fresh(); Check(Trips(f, { 90, 50, 90, 90 }) == 3, "...and counts again from the next"); }
        { auto f = fresh(); Check(Trips(f, { 10, 20, 30, 40, 50, 60, 70, 80, 85, 85 }) == -1, "a load that never goes over it: no"); }
        { auto f = fresh(); Check(Trips(f, { 85, 85, 85, 85 }) == -1, "85 % is the limit, not over it"); }
        { auto f = fresh(); Check(Trips(f, { 86, 86 }) == 1, "86 % is over it"); }
        { auto f = fresh(); Check(Trips(f, { 100, 100 }) == 1, "a whole core held"); }
        { auto f = fresh(); Check(Trips(f, { 0, 0, 0, 100, 100 }) == 4, "an idle start does not matter"); }
        // The rules not in force: nothing to end, and nothing counted.
        { auto f = fresh(); Check(Trips(f, { 99, 99, 99, 99 }, false) == -1, "pinned threads that are not placed there are not asked of"); }
        {
            auto f = fresh();
            Check(!f.Step(95, true) && !f.Step(95, false) && !f.Step(95, true), "a second with the rules off puts the count back to nothing");
            Check(f.over == 1, "...and one second over is one");
        }
        // After it acts the count starts again.
        {
            auto f = fresh();
            Check(!f.Step(90, true) && f.Step(90, true) && f.over == 0, "acting puts the count to nothing");
            Check(!f.Step(90, true) && f.Step(90, true), "...and the next two seconds over act again");
        }
        // Its own limits.
        { core3::Failsafe f; f.percent = 20; f.seconds = 2; Check(Trips(f, { 40, 40 }) == 1, "a spinner at 40 % trips a limit of 20 %"); }
        { core3::Failsafe f; f.percent = 20; f.seconds = 2; Check(Trips(f, { 20, 20, 20 }) == -1, "...and 20 % is not over 20"); }
        { core3::Failsafe f; f.seconds = 3; Check(Trips(f, { 90, 90 }) == -1 && f.over == 2, "three seconds: two are not enough"); }
        { core3::Failsafe f; f.seconds = 3; Check(Trips(f, { 90, 90, 90 }) == 2, "three seconds: the third acts"); }
        { core3::Failsafe f; f.seconds = 1; Check(Trips(f, { 90 }) == 0, "one second: at once"); }
        { core3::Failsafe f; f.percent = 0; Check(!f.Armed() && Trips(f, { 100, 100, 100 }) == -1, "percent 0 is off"); }
        { core3::Failsafe f; f.percent = 100; Check(Trips(f, { 100, 100, 100 }) == -1, "percent 100 is never over"); }

        // The setting: "<percent>[,<seconds>]", 0 off.
        {
            core3::Failsafe f;
            Check(core3::ParseFailsafe("70,3", f) && f.percent == 70 && f.seconds == 3, "70,3");
            Check(core3::ParseFailsafe("50", f) && f.percent == 50 && f.seconds == 3, "a percent alone keeps the seconds");
            Check(core3::ParseFailsafe("0", f) && f.percent == 0 && !f.Armed(), "0 is off");
            Check(core3::ParseFailsafe(" 20 , 2 ", f) && f.percent == 20 && f.seconds == 2, "spaces");
            Check(core3::ParseFailsafe(nullptr, f) && f.percent == 20, "unset leaves it");
            Check(core3::ParseFailsafe("", f) && f.percent == 20, "empty leaves it");
            f.over = 1;
            Check(!core3::ParseFailsafe("abc", f) && f.percent == 20 && f.seconds == 2 && f.over == 1, "a word is refused and nothing changes");
            Check(!core3::ParseFailsafe("101", f) && f.percent == 20, "over 100 is refused");
            Check(!core3::ParseFailsafe("-5", f) && f.percent == 20, "a negative is refused");
            Check(!core3::ParseFailsafe("50,0", f) && f.percent == 20 && f.seconds == 2, "no seconds is refused");
            Check(!core3::ParseFailsafe("50,x", f) && f.percent == 20, "a bad seconds is refused");
            Check(!core3::ParseFailsafe("50,4000", f) && f.percent == 20, "an hour and more is refused");
            Check(core3::ParseFailsafe("85,2", f) && f.percent == 85 && f.seconds == 2 && f.over == 0, "85,2 and the count starts again");
        }
    }

    // ---- the turn ----------------------------------------------------------
    void Turns()
    {
        core3::Turn t;
        Check(!t.Frame(true) && !t.Frame(true), "no turn asked: nothing turns");

        t.every = 3;
        Check(!t.Frame(true) && !t.Frame(true) && t.Frame(true), "three world frames end the arm");
        Check(!t.Frame(true) && !t.Frame(true) && t.Frame(true), "...and again");
        // Frames of menus and loading screens are not counted.
        Check(!t.Frame(false) && !t.Frame(false) && !t.Frame(false) && !t.Frame(false), "menu frames do not count");
        Check(!t.Frame(true) && !t.Frame(false) && !t.Frame(true) && t.Frame(true), "three world frames among others");
        t.every = 1;
        Check(t.Frame(true) && t.Frame(true) && !t.Frame(false), "one frame an arm");

        // The order, and what a run of them makes of the placement.
        Check(core3::Next(Placement::Today) == Placement::Rules, "after today's, the rules");
        Check(core3::Next(Placement::Rules) == Placement::Three, "after the rules, three");
        Check(core3::Next(Placement::Three) == Placement::Today, "after three, today's");
        core3::Turn run;
        run.every = 4;
        Placement now = Placement::Rules;   // MW2_CPU_CORES=4 starts it there
        std::vector<Placement> arms{ now };
        for (int frame = 0; frame < 4 * 5; frame++)
            if (run.Frame(true))
            {
                now = core3::Next(now);
                arms.push_back(now);
            }
        const std::vector<Placement> want{ Placement::Rules, Placement::Three, Placement::Today, Placement::Rules,
                                           Placement::Three, Placement::Today };
        Check(arms == want, "twenty frames of four each: rules, three, today's, rules, three, today's");
    }

    // ---- the meter ---------------------------------------------------------
    constexpr uint64_t kSecond = 19'200'000;   // the system tick's rate

    core3::Second Reading(uint32_t idlePercent, uint32_t pinnedPercent, uint32_t oursPercent, uint64_t elapsed = kSecond)
    {
        core3::Second s;
        s.elapsed = elapsed;
        s.idle = elapsed * idlePercent / 100;
        s.pinned = elapsed * pinnedPercent / 100;
        s.ours = elapsed * oursPercent / 100;
        return s;
    }

    void Meter()
    {
        const core3::Second a = Reading(30, 20, 312);
        Check(core3::BusyPercent(a) == 70, "30 % idle is 70 % busy");
        Check(core3::HeldPercent(a) == 20, "the pinned threads held 20 %");
        Check(core3::Busy(a) == kSecond * 70 / 100, "busy ticks");
        // Never more than the core did, never a clock read the wrong way round.
        Check(core3::HeldPercent(Reading(90, 50, 0)) == 10, "pinned time over what the core worked is what it worked");
        Check(core3::BusyPercent(Reading(0, 0, 0)) == 100, "no idle is all busy");
        core3::Second over = Reading(0, 0, 0);
        over.idle = 2 * kSecond;
        Check(core3::BusyPercent(over) == 0 && core3::Busy(over) == 0, "more idle than time is no work");
        core3::Second none;
        Check(core3::BusyPercent(none) == 0 && core3::HeldPercent(none) == 0, "no time is no figures");
        Check(core3::Percent(5, 0) == 0, "no whole, no percent");
        Check(core3::Percent(1, 3) == 33 && core3::Percent(2, 3) == 66, "percents are cut");

        // Seconds added up.
        core3::Window w;
        w.Add(a);
        w.Add(Reading(4, 20, 330));
        Check(w.seconds == 2, "two seconds");
        Check(w.BusyPercent() == 83 && w.worst == 96, "busy 83 % (70 and 96), the busiest second 96 %");
        Check(w.PinnedPercent() == 20 && w.RestPercent() == 63, "pinned 20, the rest 63");
        Check(w.OursPercent() == 321, "ours 321 % of a core (312 and 330)");
        const std::string text = core3::Summary(w);
        Check(text.find("core 3 busy 83 %") != std::string::npos, "the line says it: " + text);
        Check(text.find("idle 17 %") != std::string::npos && text.find("busiest second 96 %") != std::string::npos, "idle and worst: " + text);
        Check(text.find("pinned there 20 %") != std::string::npos && text.find("the rest, 63 %") != std::string::npos, "pinned and rest: " + text);
        Check(text.find("321 %") != std::string::npos, "ours: " + text);
        w.Clear();
        Check(w.seconds == 0 && w.elapsed == 0 && w.worst == 0 && w.BusyPercent() == 0 && core3::Summary(w).find("busy 0 %") != std::string::npos,
              "cleared");
        // A reading cut short counts for what it was.
        w.Add(Reading(50, 0, 100, kSecond / 4));
        w.Add(Reading(50, 0, 100, kSecond));
        Check(w.elapsed == kSecond + kSecond / 4 && w.BusyPercent() == 50 && w.OursPercent() == 100, "a quarter second and a second, weighted by time");
        // Pinned time over what the core worked is what it worked, in the window too.
        w.Clear();
        w.Add(Reading(90, 50, 50));
        Check(w.BusyPercent() == 10 && w.PinnedPercent() == 10 && w.RestPercent() == 0, "a window caps pinned time at the core's work");

        // The failsafe on a window's readings, as the meter does it: whole seconds only.
        core3::Failsafe f;
        const uint32_t held[] = { 10, 30, 90, 95, 97, 20 };
        int acted = -1;
        for (size_t i = 0; i < 6; i++)
            if (f.Step(core3::HeldPercent(Reading(5, held[i], 0)), true) && acted < 0) acted = int(i);
        Check(acted == 3, "from readings: 90 then 95 acts at the fourth");
        // The spinner's demonstration: 40 % of core 3, limit 20 %.
        core3::Failsafe demo;
        demo.percent = 20;
        demo.seconds = 2;
        int shown = -1;
        for (size_t i = 0; i < 5; i++)
            if (demo.Step(core3::HeldPercent(Reading(35, 40, 40)), true) && shown < 0) shown = int(i);
        Check(shown == 1, "a spinner of 40 % ends the rules after two seconds against a limit of 20 %");
    }

    // ---- the other settings ------------------------------------------------
    void Others()
    {
        uint32_t n = 10;
        Check(core3::ParseSeconds("5", n) && n == 5, "5 s");
        Check(core3::ParseSeconds("0", n) && n == 0, "0: never");
        Check(core3::ParseSeconds(nullptr, n) && n == 0 && core3::ParseSeconds("", n) && n == 0, "unset leaves it");
        Check(!core3::ParseSeconds("x", n) && n == 0, "a word is refused");
        Check(!core3::ParseSeconds("-1", n) && n == 0, "a negative is refused");
        Check(!core3::ParseSeconds("4000", n) && n == 0, "over an hour is refused");
        Check(core3::ParseSeconds("3600", n) && n == 3600, "an hour is the most");
        Check(core3::ParseSeconds(" 7 ", n) && n == 7, "spaces");

        uint32_t spin = 0;
        Check(core3::ParseSpin("40", spin) && spin == 40, "a spinner at 40 %");
        Check(core3::ParseSpin("90", spin) && spin == 90, "90 % is the most");
        Check(core3::ParseSpin("0", spin) && spin == 0, "0: none");
        Check(!core3::ParseSpin("91", spin) && spin == 0, "over 90 is refused");
        Check(!core3::ParseSpin("100", spin) && spin == 0, "a whole core is refused: the kernel's threads need time there");
        Check(!core3::ParseSpin("a lot", spin) && spin == 0, "words are refused");
        Check(core3::ParseSpin(nullptr, spin) && spin == 0, "unset leaves it");
        Check(std::strlen(core3::kSpinnerName) < core3::kNameLength, "the spinner's name fits a rule's");
        Rules rules;
        std::string problems;
        core3::ParseRules((std::string(core3::kSpinnerName) + ":0x8:0x3B").c_str(), rules, problems);
        Check(rules.count == 1 && core3::Match(rules, core3::kSpinnerName) != nullptr, "a rule can name the spinner");
    }
}

int main()
{
    Setting();
    ParsingRules();
    Matching();
    Places();
    Failsafes();
    Turns();
    Meter();
    Others();
    std::fprintf(stderr, "core3: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
