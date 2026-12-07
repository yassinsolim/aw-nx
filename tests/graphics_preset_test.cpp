// The graphics levels (runtime/graphics_preset.h, graphics_preset.cpp), with no title and no console.
//
// The tables against the executables (tests/data/aw_preset_dvars.tsv, made by tools/aw_dvar_atlas.py from the
// three executables' own registrations):
//   * every dvar a level writes exists in every executable the table says it is in, with the type the table says,
//     is not in the ones the table says it is not in, and carries the cheat flag exactly where the table says;
//   * the names the Black Ops II port uses that Advanced Warfare does not have are not in the table;
//   * no level asks for a value outside a dvar's domain, nor for a better one than its default (no level raises a
//     setting above High), and a level never asks for a better one than the title's own value at the time (Wanted);
//   * every level is monotone: a lower level asks for no more than the one above it;
//   * the lowest level asks for every dvar of the table, so one launch at it reads every dvar back.
// The rules: a Sight row is not the preset's in a networked multiplayer program, a Picture row always is; the words
// that name a level, and the turn's seconds; and what each row says a level costs a player is there exactly where
// the level cuts the row.
//
// The engine, driven by a fake title that has the dvars in guest memory with their flags, a console that carries a
// command out after a few frames, and the policies a real one might have (takes everything; refuses a dvar with
// the cheat flag, as a console build might; refuses everything):
//   * a dvar that takes says `asked X, reads X`, once; one that took only with the cheat flag lifted says so and has
//     its flag back; one refused says REFUSED with its flags and has them back; none is skipped without a line;
//   * the title's own value comes back at High, and a value a script set is the title's own from then on;
//   * a level never makes a dvar better than the title's own, nor a far plane beyond the map's;
//   * a dvar the title sets again at once is held by writing it at every present;
//   * in a networked program the Sight dvars are not touched and the Picture ones are;
//   * the sun's shadows and the model detail go through their switches, an explicit MW2_SHADOWS or MW2_LOD_BIAS
//     being the more specific word; a turn walks the levels, each for its seconds, naming each in the report;
//   * at the start and through a level's load the title presents frames while its console does not run: nothing is
//     refused and no cheat flag is lifted before the line is the title's, and a line carried out later than the
//     waits allow for is a dvar that took late, held from there.
//
//   graphics-preset-test --markdown   prints the tables as the docs have them
#include "graphics_preset.h"
#include "guest.h"
#include "console.h"
#include "live_options.h"
#include "report.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

using namespace graphics_preset;

// ---- the guest, and what the engine reaches of the rest of the runtime ----------------------------------------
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
    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::printf("FAIL: %s\n", what.c_str());
    }

    void Put(const char* name, const char* value)
    {
#ifdef _WIN32
        _putenv_s(name, value);
#else
        setenv(name, value, 1);
#endif
    }
    void Clear(const char* name)
    {
#ifdef _WIN32
        _putenv_s(name, "");
#else
        unsetenv(name);
#endif
    }

    // ---- the fake title ------------------------------------------------------------------------------------
    enum class Policy { Accept, Cheats, Refuse };

    struct Dvar
    {
        std::string name;
        uint32_t at = 0;
        Kind kind = Kind::Bool;
    };

    struct Title
    {
        std::vector<Dvar> dvars;
        struct Command { std::string name, value; int due; };
        std::vector<Command> queue;
        std::vector<std::string> sent;
        Policy policy = Policy::Accept;
        int frame = 0, delay = 2;
        // The console's pump runs with the title's own frame: until `pumpFrom` the title only presents (its
        // start, a level's load), and what is sent waits to be handed over.
        int pumpFrom = 0;
        std::vector<Command> waiting;
        // dvar name -> the value the title puts it back to, every `forcedEvery` frames (a script or the code forcing it)
        std::map<std::string, float> forced;
        int forcedEvery = 1;

        Dvar* Find(const std::string& name)
        {
            for (Dvar& d : dvars) if (d.name == name) return &d;
            return nullptr;
        }
        static uint32_t Load(uint32_t at) { return *GuestPtr<be32>(at); }
        static void Store(uint32_t at, uint32_t v) { *GuestPtr<be32>(at) = v; }
        uint32_t Flags(const Dvar& d) const { return Load(d.at + 4); }
        void SetFlags(const Dvar& d, uint32_t v) { Store(d.at + 4, v); }

        void Set(const Dvar& d, float number)
        {
            if (d.kind == Kind::Bool) *GuestPtr<uint8_t>(d.at + 12) = number != 0 ? 1 : 0;
            else if (d.kind == Kind::Int) Store(d.at + 12, uint32_t(int32_t(std::lround(number))));
            else { uint32_t bits; std::memcpy(&bits, &number, 4); Store(d.at + 12, bits); }
        }
        float Get(const Dvar& d) const
        {
            if (d.kind == Kind::Bool) return *GuestPtr<uint8_t>(d.at + 12) != 0 ? 1.0f : 0.0f;
            const uint32_t bits = Load(d.at + 12);
            if (d.kind == Kind::Int) return float(int32_t(bits));
            float f; std::memcpy(&f, &bits, 4); return f;
        }

        // Makes a dvar in guest memory the way the title's create routine does: flags at +4, type at +8, value at +12.
        void Make(const std::string& name, Kind kind, uint32_t flags, float value)
        {
            Dvar d;
            d.name = name;
            d.kind = kind;
            d.at = 0x84000000u + uint32_t(dvars.size()) * 0x40u;
            Store(d.at, 0);
            Store(d.at + 4, flags);
            *GuestPtr<uint8_t>(d.at + 8) = kind == Kind::Bool ? 0 : kind == Kind::Int ? 5 : 1;
            dvars.push_back(d);
            Set(d, value);
        }

        void Send(const char* text)
        {
            sent.push_back(text);
            std::istringstream words(text);
            Command c;
            words >> c.name >> c.value;
            if (frame < pumpFrom) { waiting.push_back(c); return; }
            c.due = frame + delay;
            queue.push_back(c);
        }

        // The title's frame: the commands that are due are carried out by its policy, and what it forces is forced.
        void Frame()
        {
            frame++;
            if (frame >= pumpFrom)
            {
                for (Command& c : waiting) { c.due = frame + delay; queue.push_back(c); }
                waiting.clear();
            }
            for (size_t i = 0; i < queue.size();)
            {
                if (queue[i].due > frame) { i++; continue; }
                const Command c = queue[i];
                queue.erase(queue.begin() + long(i));
                Dvar* d = Find(c.name);
                if (!d) continue;
                if (policy == Policy::Refuse) continue;
                if (policy == Policy::Cheats && (Flags(*d) & 0x4)) continue;
                Set(*d, std::strtof(c.value.c_str(), nullptr));
            }
            if (frame % forcedEvery == 0)
                for (const auto& [name, value] : forced)
                    if (Dvar* d = Find(name)) Set(*d, value);
        }
    };

    Title* g_title = nullptr;
    std::vector<int> g_sun;
    std::vector<double> g_bias;
    std::vector<std::string> g_variants;
}

namespace console
{
    void RunNow(const char* text) { if (g_title) g_title->Send(text); }
    size_t Waiting() { return g_title ? g_title->waiting.size() : 0; }
}
namespace live
{
    void SetSunShadows(int asked) { g_sun.push_back(asked); }
    bool SetDetailBias(double bias) { g_bias.push_back(bias); return true; }
}
namespace report { void Variant(const char* name) { g_variants.push_back(name ? name : ""); } }

namespace
{
    // ---- the atlas -------------------------------------------------------------------------------------------
    struct Cell
    {
        bool present = false, read = false;
        std::string kind;
        bool flagsKnown = false;
        uint32_t flags = 0;
        bool defaultKnown = false;
        double def = 0;
        bool minKnown = false, maxKnown = false;
        double min = 0, max = 0;
    };

    Cell ParseCell(const std::string& text)
    {
        Cell cell;
        if (text == "absent") return cell;
        cell.present = true;
        if (text == "unread") return cell;
        cell.read = true;
        std::vector<std::string> parts;
        std::stringstream stream(text);
        for (std::string part; std::getline(stream, part, ':');) parts.push_back(part);
        parts.resize(5, "?");
        cell.kind = parts[0];
        if (parts[1] != "?") { cell.flagsKnown = true; cell.flags = uint32_t(std::strtoul(parts[1].c_str(), nullptr, 16)); }
        if (parts[2] != "?") { cell.defaultKnown = true; cell.def = std::strtod(parts[2].c_str(), nullptr); }
        if (parts[3] != "?") { cell.minKnown = true; cell.min = std::strtod(parts[3].c_str(), nullptr); }
        if (parts[4] != "?") { cell.maxKnown = true; cell.max = std::strtod(parts[4].c_str(), nullptr); }
        return cell;
    }

    // dvar -> the campaign's, the disc multiplayer's and title update 17's
    std::map<std::string, Cell[3]> g_atlas;

    bool LoadAtlas()
    {
#ifdef PRESET_DATA
        std::ifstream file(PRESET_DATA);
#else
        std::ifstream file("tests/data/aw_preset_dvars.tsv");
#endif
        if (!file) return false;
        for (std::string line; std::getline(file, line);)
        {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
            if (line.empty() || line[0] == '#') continue;
            std::vector<std::string> fields;
            std::stringstream stream(line);
            for (std::string f; std::getline(stream, f, '\t');) fields.push_back(f);
            if (fields.size() != 4) continue;
            for (int i = 0; i < 3; i++) g_atlas[fields[0]][i] = ParseCell(fields[size_t(i) + 1]);
        }
        return !g_atlas.empty();
    }

    const char* const kExecutable[3] = { "the campaign", "the disc's multiplayer", "title update 17's multiplayer" };
    constexpr uint8_t kExecutableBit[3] = { kCampaign, kDisc, kUpdate };

    std::string Label(const Setting& s) { return std::string(s.dvar); }

    // How good a picture a value is, for comparing levels: the title's own is the best there is.
    float Rank(const Setting& s, float value)
    {
        if (value == kOwn) return 1e30f;
        return s.quality == Quality::LessIsBetter ? -value : value;
    }

    // ---- the tables --------------------------------------------------------------------------------------
    void TestRows()
    {
        for (int i = 0; i < kCuts; i++)
        {
            const Row& row = kRows[i];
            Check(int(row.cut) == i, std::string("row ") + std::to_string(i) + " is in the order of Cut");
            Check(row.name && *row.name && row.how && *row.how, std::string("row ") + std::to_string(i) + " is named and says how");
            Check(*row.lost[int(Level::High)] == 0, std::string(row.name) + ": High loses nothing");
        }
        std::set<std::string> names;
        for (const Row& row : kRows) names.insert(row.name);
        Check(names.size() == size_t(kCuts), "the rows' names are distinct");

        // What a row says a level costs is there exactly where the level cuts the row.
        for (int l = 0; l < kLevels; l++)
        {
            const Level level = Level(l);
            for (int c = 0; c < kCuts; c++)
            {
                const Cut cut = Cut(c);
                bool cuts = false;
                if (cut == Cut::SunShadows) cuts = SunAt(level) != Sun::On;
                else if (cut == Cut::FarObjects) cuts = FarObjectsAt(level);
                else if (cut == Cut::ModelDetail) cuts = DetailAt(level) != 1.0;
                else
                    for (const Setting& s : kSettings)
                        if (s.cut == cut && Asked(s, level) != kOwn) cuts = true;
                const bool says = *kRows[c].lost[l] != 0;
                Check(says == cuts, std::string(kRows[c].name) + " at " + Info(level).label + ": the text for what a player loses is " +
                                        (says ? "there" : "missing") + " and the level " + (cuts ? "cuts" : "does not cut") + " the row");
            }
            Check(*Info(level).loses != 0, std::string(Info(level).label) + " has a summary");
        }
    }

    void TestWords()
    {
        Level level = Level::High;
        bool named = false;
        for (int l = 0; l < kLevels; l++)
        {
            Check(Info(Level(l)).level == Level(l), "the level infos are in the order of Level");
            Check(Parse(Info(Level(l)).key, level, named) && named && level == Level(l), std::string("the key ") + Info(Level(l)).key + " names its level");
        }
        for (const char* word : { "VeryLow", "very_low", "Very-Low", "very low", "VERYLOW" })
            Check(Parse(word, level, named) && named && level == Level::VeryLow, std::string(word) + " is very low");
        for (const char* word : { "", "default", "Default", "0" })
            Check(Parse(word, level, named) && !named, std::string("'") + word + "' is no preset, and not wrong");
        Check(Parse(nullptr, level, named) && !named, "no word is no preset");
        for (const char* word : { "ultra", "mediu", "mediumm", "verylo", "1" })
            Check(!Parse(word, level, named) && !named, std::string(word) + " is wrong");
        bool wrong = false;
        Check(ParseTurn("60", wrong) == 60 && !wrong, "a turn of 60 s");
        Check(ParseTurn(nullptr, wrong) == 0 && !wrong, "no turn");
        Check(ParseTurn("", wrong) == 0 && !wrong, "an empty turn is none");
        for (const char* word : { "4", "x", "60s", "3601", "-5" })
            Check(ParseTurn(word, wrong) == 0 && wrong, std::string("a turn of ") + word + " is wrong");
        Check(ParseTurn("5", wrong) == 5 && !wrong, "the least turn is 5 s");
    }

    void TestSettings()
    {
        std::set<std::string> seen;
        for (const Setting& s : kSettings)
        {
            Check(seen.insert(s.dvar).second, Label(s) + " is in the table once");
            Check(s.where != 0 && (s.where & ~kEverywhere) == 0, Label(s) + " is in some executable");
            Check((s.cheat & ~s.where) == 0, Label(s) + " has the cheat flag only where it is");
            Check(Asked(s, Level::High) == kOwn, Label(s) + ": High asks for nothing, it is the title's own");
            Check(s.at[0] != kOwn, Label(s) + ": the lowest level asks for it, so one launch at it reads it back");
            // monotone: a lower level never asks for a better value than the one above it
            for (int l = 0; l + 1 < kLevels; l++)
                Check(Rank(s, Asked(s, Level(l))) <= Rank(s, Asked(s, Level(l + 1))),
                      Label(s) + ": " + Info(Level(l)).label + " asks for no better a value than " + Info(Level(l + 1)).label);
            bool cuts = false;
            for (float v : s.at) cuts |= v != kOwn;
            Check(cuts, Label(s) + " is cut by some level");
        }
        // every row that is a dvar row has a dvar; the three that are not have none
        for (int c = 0; c < kCuts; c++)
        {
            const Cut cut = Cut(c);
            int n = 0;
            for (const Setting& s : kSettings) n += s.cut == cut;
            const bool notDvars = cut == Cut::FarObjects || cut == Cut::SunShadows || cut == Cut::ModelDetail;
            Check(notDvars ? n == 0 : n > 0, std::string(kRows[c].name) + (notDvars ? " has no dvar" : " has dvars"));
        }
        // the sun and the model detail and the far objects only get better with the level
        for (int l = 0; l + 1 < kLevels; l++)
        {
            Check(int(SunAt(Level(l))) <= int(SunAt(Level(l + 1))), "the sun's shadows only get better with the level");
            Check(DetailAt(Level(l)) >= DetailAt(Level(l + 1)), "the model detail only gets better with the level");
            Check(!FarObjectsAt(Level(l + 1)) || FarObjectsAt(Level(l)), "far objects are left out at every level a lower one leaves them out at");
        }
        Check(DetailAt(Level::High) == 1.0, "High is the console's model detail");
        Check(SunAt(Level::High) == Sun::On && !FarObjectsAt(Level::High), "High has the sun's shadows and every far object");
    }

    // No level makes a dvar better than the title's own, wherever the title's own is, and a far plane is never beyond
    // the map's.
    void TestWanted()
    {
        const float owns[] = { 0, 1, 2, 3, 4, 8, 20, 40, 1000, 3000, 20000 };
        const float maps[] = { 0, 800, 1200, 1500, 3000, 50000 };
        for (const Setting& s : kSettings)
            for (int l = 0; l < kLevels; l++)
                for (float own : owns)
                    for (float mapFar : maps)
                    {
                        const float want = Wanted(s, Level(l), own, mapFar);
                        bool ok = true;
                        if (s.quality == Quality::MoreIsBetter) ok = want <= own;
                        else if (s.quality == Quality::LessIsBetter) ok = want >= own;
                        else ok = FarPlaneReach(want, mapFar) <= FarPlaneReach(own, mapFar);
                        if (!ok)
                        {
                            Check(false, Label(s) + " at " + Info(Level(l)).label + " from " + std::to_string(own) + " with the map's far plane " +
                                             std::to_string(mapFar) + " is made better: " + std::to_string(want));
                            return;
                        }
                        // and High gives the title's own back
                        if (l == int(Level::High) && want != own)
                        {
                            Check(false, Label(s) + ": High does not give the title's own back");
                            return;
                        }
                    }
        Check(true, "no level makes a setting better than the title's own");
        // the far plane in particular
        const Setting& far = kSettings[0];
        Check(Wanted(far, Level::VeryLow, 0, 0) == 1200, "no far plane at all: a level's");
        Check(Wanted(far, Level::VeryLow, 0, 1000) == 0, "a map whose far plane is nearer keeps it (0 is the map's)");
        Check(Wanted(far, Level::VeryLow, 0, 3000) == 1200, "a map whose far plane is farther gets the level's");
        Check(Wanted(far, Level::VeryLow, 800, 0) == 800, "a nearer far plane the title set is kept");
        Check(Wanted(far, Level::Medium, 0, 2500) == 0, "a map exactly as far as the level is left to the map");
        Check(Wanted(far, Level::High, 800, 3000) == 800, "High leaves it");
    }

    // ---- the rules ----------------------------------------------------------------------------------------------
    void TestPlan()
    {
        // no word: nothing owned
        Plan plan = Resolve(nullptr, nullptr, "server", false, true);
        Check(!plan.active && !plan.wrongLevel && !plan.wrongTurn, "no MW2_PRESET is no preset");
        for (int c = 0; c < kCuts; c++) Check(!plan.Owns(Cut(c)), "no preset owns no row");
        plan = Resolve("default", nullptr, nullptr, false, false);
        Check(!plan.active, "default is no preset");
        plan = Resolve("ultra", nullptr, nullptr, false, false);
        Check(!plan.active && plan.wrongLevel, "a word that names nothing is no preset, and is said to be wrong");

        // offline (no network, or the campaign): every row is the preset's
        for (const char* network : { static_cast<const char*>(nullptr), "none", "" })
        {
            plan = Resolve("lowest", nullptr, network, false, true);
            Check(plan.active && plan.level == Level::Lowest && !plan.networked && !plan.sightHeld, "a multiplayer program with no network owns every row");
            for (int c = 0; c < kCuts; c++) Check(plan.Owns(Cut(c)), std::string(kRows[c].name) + " is owned offline");
        }
        plan = Resolve("verylow", nullptr, "server", false, false);
        Check(plan.active && !plan.networked && !plan.sightHeld, "the campaign has no network and holds nothing back");
        for (int c = 0; c < kCuts; c++) Check(plan.Owns(Cut(c)), "the campaign owns every row");

        // networked: the Sight rows are not the preset's, the Picture rows are
        for (const char* network : { "server", "lan", "LAN", "Server" })
        {
            plan = Resolve("low", nullptr, network, false, true);
            Check(plan.active && plan.networked && plan.sightHeld, std::string("MW2_NETWORK=") + network + " holds the Sight rows back");
            for (int c = 0; c < kCuts; c++)
                Check(plan.Owns(Cut(c)) == (kRows[c].group == Group::Picture),
                      std::string(kRows[c].name) + " is " + (kRows[c].group == Group::Sight ? "held back" : "owned") + " online");
            // the rows the study named
            Check(!plan.Owns(Cut::DrawDistance) && !plan.Owns(Cut::SunShadows) && !plan.Owns(Cut::SpotShadows),
                  "draw distance and shadows are held back online");
            Check(!plan.Owns(Cut::Lights) && !plan.Owns(Cut::ScreenEffects) && !plan.Owns(Cut::FarObjects), "lights, effects and far objects too");
            Check(plan.Owns(Cut::ModelDetail) && plan.Owns(Cut::TextureDetail) && plan.Owns(Cut::Decals) && plan.Owns(Cut::Bodies) &&
                      plan.Owns(Cut::Clouds),
                  "model and texture detail, marks, bodies and clouds are not held back");
        }
        plan = Resolve("low", nullptr, "server", true, true);
        Check(plan.networked && !plan.sightHeld, "MW2_PRESET_ONLINE lifts it");
        for (int c = 0; c < kCuts; c++) Check(plan.Owns(Cut(c)), "and every row is owned");
        // every Sight row is in the study's list, and nothing a player cannot use against another is
        for (const Row& row : kRows)
        {
            const bool sight = row.cut == Cut::DrawDistance || row.cut == Cut::FarObjects || row.cut == Cut::SunShadows ||
                               row.cut == Cut::SpotShadows || row.cut == Cut::Lights || row.cut == Cut::ScreenEffects;
            Check((row.group == Group::Sight) == sight, std::string(row.name) + " is in the group the rule gives it");
        }
        // a turn alone is a preset, starting at High
        plan = Resolve(nullptr, "60", nullptr, false, true);
        Check(plan.active && plan.level == Level::High && plan.turn == 60, "a turn alone starts at High");
        plan = Resolve("low", "30", nullptr, false, true);
        Check(plan.active && plan.level == Level::Low && plan.turn == 30, "a turn from a level");
        plan = Resolve(nullptr, "2", nullptr, false, true);
        Check(!plan.active && plan.wrongTurn, "a turn too short is wrong, and no preset");
    }

    void TestSlack()
    {
        Check(FarSlack(65) >= 1.5 && FarSlack(65) < 1.7, "the console's view needs 1.5 to 1.7 times the distance");
        Check(FarSlack(90) > FarSlack(65) && FarSlack(120) > FarSlack(90), "a wider view needs more");
        Check(FarSlack(10) == FarSlack(30), "a view is held to what is sensible");
        Check(FarSlack(65) > 1.0 / std::cos(std::atan(std::sqrt(std::tan(32.5 * 3.14159265358979 / 180) * std::tan(32.5 * 3.14159265358979 / 180) *
                                                       (1 + 81.0 / 256)))),
              "more than the corner's distance over its depth");
    }

    // ---- the executables --------------------------------------------------------------------------------------
    void TestAtlas()
    {
        Check(LoadAtlas(), "tests/data/aw_preset_dvars.tsv is there");
        for (const Setting& s : kSettings)
        {
            auto found = g_atlas.find(s.dvar);
            if (found == g_atlas.end()) { Check(false, Label(s) + " is in the atlas"); continue; }
            for (int e = 0; e < 3; e++)
            {
                const Cell& cell = found->second[e];
                const bool where = (s.where & kExecutableBit[e]) != 0;
                const std::string at = Label(s) + " in " + kExecutable[e];
                Check(cell.present == where, at + (where ? " is in the image" : " is not in the image, as the table says"));
                if (!where) continue;
                Check(cell.read, at + " has a registration decoded");
                const char* kind = s.kind == Kind::Bool ? "bool" : s.kind == Kind::Int ? "int" : "float";
                Check(cell.kind == kind, at + " is a " + kind + " (the atlas says " + cell.kind + ")");
                if (cell.flagsKnown)
                {
                    const bool cheat = (cell.flags & 0x4) != 0;
                    const bool says = (s.cheat & kExecutableBit[e]) != 0;
                    Check(cheat == says, at + (cheat ? " carries" : " does not carry") + " the cheat flag (0x" + [&] { char t[16]; std::snprintf(t, sizeof t, "%X", cell.flags); return std::string(t); }() +
                                             "), and the table says " + (says ? "it does" : "it does not"));
                }
                // inside the domain, and not better than the default
                for (int l = 0; l < kLevels - 1; l++)
                {
                    const float v = Asked(s, Level(l));
                    if (v == kOwn) continue;
                    if (cell.minKnown) Check(v >= cell.min - 1e-6, at + " at " + Info(Level(l)).label + " is not under its minimum");
                    if (cell.maxKnown) Check(v <= cell.max + 1e-6, at + " at " + Info(Level(l)).label + " is not over its maximum");
                    if (cell.defaultKnown && s.quality == Quality::MoreIsBetter)
                        Check(v <= cell.def + 1e-6, at + " at " + Info(Level(l)).label + " is not above its default of " + std::to_string(cell.def));
                    if (cell.defaultKnown && s.quality == Quality::LessIsBetter)
                        Check(v >= cell.def - 1e-6, at + " at " + Info(Level(l)).label + " is not below its default of " + std::to_string(cell.def));
                    if (s.quality == Quality::FarPlane) Check(v > 0, at + " asks for a distance, not for the map's own");
                }
            }
        }
        // the two it reads
        for (const char* name : { kShadowMaster, kRunning })
        {
            auto found = g_atlas.find(name);
            Check(found != g_atlas.end(), std::string(name) + " is in the atlas");
            if (found != g_atlas.end())
                for (int e = 0; e < 3; e++) Check(found->second[e].present && found->second[e].read, std::string(name) + " is registered in " + kExecutable[e]);
        }
        // the names the Black Ops II port has and Advanced Warfare does not: not in the table
        for (const char* name : { "r_flame_allowed", "r_waterSheetingFX_allowed", "fx_marks_draw", "fx_marks_range", "sm_maxLights",
                                  "dynEnt_spawnedLimit", "r_lodScaleRigid", "r_lodScaleSkinned" })
        {
            auto found = g_atlas.find(name);
            Check(found != g_atlas.end() && !found->second[0].present && !found->second[1].present && !found->second[2].present,
                  std::string(name) + " is in none of the three executables");
            for (const Setting& s : kSettings) Check(std::strcmp(s.dvar, name) != 0, std::string(name) + " is not in the table");
        }
        // the facts the study states: these four carry the cheat flag in title update 17's multiplayer, the others the table names do not
        for (const char* name : { "r_zfar", "sm_spotEnable", "r_dof_enable", "fx_drawClouds" })
            Check(g_atlas[name][2].flagsKnown && (g_atlas[name][2].flags & 0x4), std::string(name) + " carries the cheat flag in title update 17's multiplayer");
        for (const char* name : { "r_dlightLimit", "sm_maxLightsWithShadows", "fx_marks", "ragdoll_max_simulating", "cg_brass", "r_glow_allowed" })
            Check(g_atlas[name][2].flagsKnown && !(g_atlas[name][2].flags & 0x4), std::string(name) + " does not carry the cheat flag in title update 17's multiplayer");
    }

    // ---- the engine ---------------------------------------------------------------------------------------------
    // A title with the dvars of one executable (0 campaign, 1 disc, 2 update) at their defaults.
    struct World
    {
        Title title;
        int executable;
        explicit World(int e, Policy policy = Policy::Accept, bool lowerOwns = false) : executable(e)
        {
            title.policy = policy;
            for (const Setting& s : kSettings)
            {
                const Cell& cell = g_atlas[s.dvar][e];
                if (!cell.present) continue;
                float def = cell.defaultKnown ? float(cell.def) : 0.0f;
                uint32_t flags = cell.flagsKnown ? cell.flags : 0;
                title.Make(s.dvar, s.kind, flags, def);
            }
            title.Make(kShadowMaster, Kind::Bool, 0, 1);
            title.Make(kRunning, Kind::Bool, 0x2000, 0);
            (void)lowerOwns;
        }
        uint32_t Flags(const char* name) { return title.Flags(*title.Find(name)); }
        float Get(const char* name) { return title.Get(*title.Find(name)); }
        void SetValue(const char* name, float v) { title.Set(*title.Find(name), v); }
        void Register(Engine& engine)
        {
            for (const Dvar& d : title.dvars) engine.Note(d.name.c_str(), d.at);
        }
        // Frames of the title and the engine, 16 ms apart.
        uint64_t ms = 1000;
        void Run(Engine& engine, int frames)
        {
            for (int i = 0; i < frames; i++)
            {
                title.Frame();
                engine.Tick(ms);
                ms += 16;
            }
        }
    };

    Plan Offline(Level level) { return Resolve(Info(level).key, nullptr, nullptr, false, true); }

    void TestEngineAccepts()
    {
        Clear("MW2_SHADOWS"); Clear("MW2_LOD_BIAS");
        for (int e = 0; e < 3; e++)
        {
            World world(e);
            g_title = &world.title;
            g_sun.clear(); g_bias.clear();
            const Plan plan = Offline(Level::Lowest);
            Engine engine(plan, FarMode::Skip, 65);
            world.Register(engine);
            // what each dvar's own value is, before
            std::map<std::string, float> own;
            for (const Dvar& d : world.title.dvars) own[d.name] = world.title.Get(d);
            world.Run(engine, 600);
            for (const Setting& s : kSettings)
            {
                if (!g_atlas[s.dvar][e].present) continue;
                const float want = Wanted(s, Level::Lowest, own[s.dvar], 0);
                Check(std::fabs(world.Get(s.dvar) - want) < 1e-4, std::string(s.dvar) + " is at the lowest level's value in " + kExecutable[e] +
                                                                    " (" + std::to_string(world.Get(s.dvar)) + " for " + std::to_string(want) + ")");
                Check(world.Flags(s.dvar) == world.title.Flags(*world.title.Find(s.dvar)), "flags are read");
            }
            const Engine::Counts counts = engine.Count();
            int here = 0;
            for (const Setting& s : kSettings) here += g_atlas[s.dvar][e].present;
            Check(counts.asked == here && counts.took == here && counts.refused == 0 && counts.held == 0,
                  std::string("every dvar took in ") + kExecutable[e] + ": " + std::to_string(counts.took) + " of " + std::to_string(here));
            Check(counts.absent == int(kSettingCount) - here, std::string("the ones not in ") + kExecutable[e] + " are counted absent");
            // the cheat flags are all as they were: nothing needed them lifted
            for (const Setting& s : kSettings)
                if (g_atlas[s.dvar][e].present && g_atlas[s.dvar][e].flagsKnown)
                    Check(world.Flags(s.dvar) == g_atlas[s.dvar][e].flags, std::string(s.dvar) + "'s flags are as the title made them");
            // the sun's shadows off and the model detail 4, through their switches, once
            Check(!g_sun.empty() && g_sun.back() == 0, "the sun's shadows are asked off at the lowest level");
            Check(!g_bias.empty() && g_bias.back() == 4.0, "the model detail is 4 at the lowest level");
            // asked once each: no dvar is sent more than once to a title that takes it
            std::map<std::string, int> times;
            for (const std::string& command : world.title.sent) times[command]++;
            for (const auto& [command, n] : times) Check(n == 1, "the command '" + command + "' is sent once to a title that takes it (" + std::to_string(n) + ")");
        }
        g_title = nullptr;
    }

    void TestEngineCheatFlag()
    {
        World world(2, Policy::Cheats);
        g_title = &world.title;
        Engine engine(Offline(Level::VeryLow), FarMode::Skip, 65);
        world.Register(engine);
        std::map<std::string, uint32_t> flags;
        for (const Dvar& d : world.title.dvars) flags[d.name] = world.title.Flags(d);
        world.Run(engine, 900);
        int needed = 0;
        for (const Setting& s : kSettings)
        {
            if (!g_atlas[s.dvar][2].present) continue;
            const bool cheat = (flags[s.dvar] & 0x4) != 0;
            const float own = g_atlas[s.dvar][2].defaultKnown ? float(g_atlas[s.dvar][2].def) : 0.0f;
            const float want = Wanted(s, Level::VeryLow, own, 0);
            Check(std::fabs(world.Get(s.dvar) - want) < 1e-4, std::string(s.dvar) + " took in the end, with the cheat flag lifted where it had one");
            Check(world.Flags(s.dvar) == flags[s.dvar], std::string(s.dvar) + "'s flags are back as they were (0x" + std::to_string(world.Flags(s.dvar)) + ")");
            if (cheat && want != own) needed++;
        }
        Check(needed >= 5, "the cheat-flagged dvars needed the flag lifted: " + std::to_string(needed));
        const Engine::Counts counts = engine.Count();
        Check(counts.refused == 0, "none refused when the lifted flag lets them in");
        // the dvars without the cheat flag were asked once; the flagged ones twice
        std::map<std::string, int> times;
        for (const std::string& command : world.title.sent) times[command.substr(0, command.find(' '))]++;
        for (const Setting& s : kSettings)
        {
            if (!g_atlas[s.dvar][2].present) continue;
            const bool cheat = (flags[s.dvar] & 0x4) != 0;
            const float own = g_atlas[s.dvar][2].defaultKnown ? float(g_atlas[s.dvar][2].def) : 0.0f;
            if (Wanted(s, Level::VeryLow, own, 0) == own) continue;
            Check(times[s.dvar] == (cheat ? 2 : 1), std::string(s.dvar) + " was sent " + std::to_string(times[s.dvar]) + " times, " + (cheat ? "twice" : "once"));
        }
        g_title = nullptr;
    }

    void TestEngineRefused()
    {
        World world(2, Policy::Refuse);
        g_title = &world.title;
        Engine engine(Offline(Level::Low), FarMode::Skip, 65);
        world.Register(engine);
        std::map<std::string, uint32_t> flags;
        for (const Dvar& d : world.title.dvars) flags[d.name] = world.title.Flags(d);
        world.Run(engine, 900);
        const Engine::Counts counts = engine.Count();
        int wanted = 0;
        for (const Setting& s : kSettings)
        {
            if (!g_atlas[s.dvar][2].present) continue;
            const float own = g_atlas[s.dvar][2].defaultKnown ? float(g_atlas[s.dvar][2].def) : 0.0f;
            if (Wanted(s, Level::Low, own, 0) != own) wanted++;
            Check(world.Flags(s.dvar) == flags[s.dvar], std::string(s.dvar) + "'s flags are back after a refusal");
        }
        Check(counts.refused == wanted && counts.took < counts.asked, "every dvar that had to change is refused: " + std::to_string(counts.refused) + " of " + std::to_string(wanted));
        Check(world.Get("r_zfar") == 0, "a refused dvar is not changed");
        g_title = nullptr;
    }

    // The start of a run and a level's load: frames are presented and the title's console does not run, for longer
    // than both waits. Nothing is refused and no cheat flag is lifted before the line is the title's; and a line
    // the title carries out later than the waits allow for is a dvar that took late, held from there.
    void TestEngineWaits()
    {
        Clear("MW2_SHADOWS"); Clear("MW2_LOD_BIAS"); Clear("MW2_POST");
        for (int e = 0; e < 3; e++)
            for (Policy policy : { Policy::Accept, Policy::Cheats })
            {
                World world(e, policy);
                g_title = &world.title;
                world.title.pumpFrom = 400;
                Engine engine(Offline(Level::Lowest), FarMode::Skip, 65);
                world.Register(engine);
                std::map<std::string, uint32_t> flags;
                std::map<std::string, float> own;
                for (const Dvar& d : world.title.dvars) { flags[d.name] = world.title.Flags(d); own[d.name] = world.title.Get(d); }
                const std::string in = std::string(" in ") + kExecutable[e] + (policy == Policy::Cheats ? " (a title that refuses cheat dvars)" : "");
                world.Run(engine, 399);
                Engine::Counts counts = engine.Count();
                Check(counts.refused == 0 && counts.took < counts.asked, "nothing is refused before the console has run" + in);
                std::map<std::string, int> times;
                for (const std::string& command : world.title.sent) times[command]++;
                for (const auto& [command, n] : times) Check(n == 1, "'" + command + "' is sent once while it waits" + in + " (" + std::to_string(n) + ")");
                for (const Dvar& d : world.title.dvars)
                    Check(world.title.Flags(d) == flags[d.name] && world.title.Get(d) == own[d.name], d.name + " is untouched while the line waits" + in);
                world.Run(engine, 900);
                counts = engine.Count();
                Check(counts.asked > 0 && counts.took == counts.asked && counts.refused == 0,
                      "every dvar took once the console ran" + in + ": " + std::to_string(counts.took) + " of " + std::to_string(counts.asked));
                for (const Dvar& d : world.title.dvars) Check(world.title.Flags(d) == flags[d.name], d.name + "'s flags are back" + in);
            }
        {
            // Handed over, and carried out later than both waits.
            World world(0);
            g_title = &world.title;
            world.title.delay = 400;
            Engine engine(Offline(Level::Lowest), FarMode::Skip, 65);
            world.Register(engine);
            std::map<std::string, uint32_t> flags;
            std::map<std::string, float> own;
            for (const Dvar& d : world.title.dvars) { flags[d.name] = world.title.Flags(d); own[d.name] = world.title.Get(d); }
            // A dvar of the level's that it changes, with no far plane to wait for.
            const Setting* changed = nullptr;
            float want = 0;
            for (const Setting& s : kSettings)
            {
                if (!g_atlas[s.dvar][0].present || s.quality == Quality::FarPlane) continue;
                want = Wanted(s, Level::Lowest, own[s.dvar], 0);
                if (want != own[s.dvar]) { changed = &s; break; }
            }
            Check(changed != nullptr, "the lowest level changes a dvar of the campaign's");
            if (changed)
            {
                world.Run(engine, 360);
                Engine::Counts counts = engine.Count();
                Check(counts.refused > 0 && world.Get(changed->dvar) == own[changed->dvar],
                      "a line not carried out within the waits is a refusal: " + std::to_string(counts.refused) + " refused");
                for (const Dvar& d : world.title.dvars) Check(world.title.Flags(d) == flags[d.name], d.name + "'s flags are back after the refusal");
                world.Run(engine, 600);
                counts = engine.Count();
                Check(std::fabs(world.Get(changed->dvar) - want) < 1e-4 && counts.refused == 0 && counts.took == counts.asked,
                      "carried out after all, every dvar took late: " + std::to_string(counts.took) + " of " + std::to_string(counts.asked) +
                          ", " + std::to_string(counts.refused) + " refused");
                world.title.delay = 2;
                world.SetValue(changed->dvar, own[changed->dvar]);
                world.Run(engine, 300);
                Check(std::fabs(world.Get(changed->dvar) - want) < 1e-4,
                      std::string("and ") + changed->dvar + ", which took late, is asked again when the title sets it back");
            }
        }
        g_title = nullptr;
    }

    // A turn: Lowest until a level has loaded for 15 s, then each level for its seconds -- High, Medium, Low, Very
    // low, Lowest, High -- the report naming each; the title's own values are back at the last High.
    void TestEngineTurn()
    {
        World world(2);
        g_title = &world.title;
        Engine engine(Resolve("lowest", "5", nullptr, false, true), FarMode::Skip, 65);
        world.Register(engine);
        world.SetValue("sv_running", 1);
        std::map<std::string, float> own;
        for (const Dvar& d : world.title.dvars) own[d.name] = world.title.Get(d);
        g_sun.clear(); g_bias.clear(); g_variants.clear();
        world.Run(engine, 300);
        Check(world.Get("r_zfar") == 900 && world.Get("r_dlightLimit") == 0, "the level in force before the turn begins is the one MW2_PRESET names");
        Check(g_variants.empty(), "and no stage is named until the turn begins");

        struct Stage { const char* label; Level level; };
        const Stage stages[] = { { "preset: high", Level::High },         { "preset: medium", Level::Medium },
                                 { "preset: low", Level::Low },           { "preset: very low", Level::VeryLow },
                                 { "preset: lowest", Level::Lowest },     { "preset: high", Level::High } };
        // The turn began at the first present, 1000 ms on the test's clock, 15 s after a level was loaded.
        const uint64_t begins = 1000 + 15000;
        for (int i = 0; i < 6; i++)
        {
            while (world.ms < begins + uint64_t(i) * 5000 + 4000) world.Run(engine, 1);
            const Stage& stage = stages[i];
            Check(!g_variants.empty() && g_variants.back() == stage.label,
                  std::string("the report names the stage ") + stage.label + " (" + (g_variants.empty() ? "none" : g_variants.back()) + ")");
            for (const Setting& s : kSettings)
            {
                if (!g_atlas[s.dvar][2].present) continue;
                const float want = Wanted(s, stage.level, own[s.dvar], 0);
                Check(std::fabs(world.Get(s.dvar) - want) < 1e-4,
                      std::string(s.dvar) + " is " + std::to_string(want) + " at stage " + std::to_string(i) + ", " + stage.label +
                          " (reads " + std::to_string(world.Get(s.dvar)) + ")");
            }
        }
        // The last High is the title's own, exactly, for every dvar of the table.
        for (const Setting& s : kSettings)
            if (g_atlas[s.dvar][2].present)
                Check(world.Get(s.dvar) == own[s.dvar], std::string(s.dvar) + " is the title's own again at the turn's last High");
        // Each stage's model detail and sun, through their switches: the last six calls are the six stages.
        const double bias[] = { 1, 1.5, 2, 4, 4, 1 };
        Check(g_bias.size() >= 6, "the model detail was set at every stage");
        for (size_t i = 0; i < 6 && i < g_bias.size(); i++)
            Check(g_bias[g_bias.size() - 6 + i] == bias[i], "the model detail at stage " + std::to_string(i) + " is " + std::to_string(bias[i]));
        const int sun[] = { 1, 1, -1, 0, 0, 1 };
        Check(g_sun.size() >= 6, "the sun was set at every stage");
        for (size_t i = 0; i < 6 && i < g_sun.size(); i++)
            Check(g_sun[g_sun.size() - 6 + i] == sun[i], "the sun at stage " + std::to_string(i) + " is " + std::to_string(sun[i]));
        // The turn goes round again after the sixth stage.
        while (world.ms < begins + 6 * 5000ull + 4000ull) world.Run(engine, 1);
        Check(g_variants.back() == "preset: high" && world.Get("r_zfar") == own["r_zfar"], "after the sixth stage the turn begins again at High");
        while (world.ms < begins + 7 * 5000ull + 4000ull) world.Run(engine, 1);
        Check(g_variants.back() == "preset: medium" && world.Get("r_dlightLimit") == 2, "and the next stage is Medium");
        g_title = nullptr;
    }

    void TestEngineNeverBetter()
    {
        // The title's own light limit is already 1 (a script cut it): Medium, which asks for 2, leaves it; Low asks for 1; Lowest 0.
        World world(2);
        g_title = &world.title;
        world.SetValue("r_dlightLimit", 1);
        world.SetValue("sm_maxLightsWithShadows", 1);
        Engine engine(Offline(Level::Medium), FarMode::Skip, 65);
        world.Register(engine);
        world.Run(engine, 300);
        Check(world.Get("r_dlightLimit") == 1, "a title's own 1 is kept at Medium, which asks for 2");
        Check(world.Get("sm_maxLightsWithShadows") == 1, "and the same for the lights that cast shadows");
        // a map whose far plane is nearer than the level's: the dvar is left at 0
        World closer(2);
        g_title = &closer.title;
        Engine second(Offline(Level::VeryLow), FarMode::Skip, 65);
        closer.Register(second);
        // the map's own far plane at a guest address, as the title keeps it
        const uint32_t mapFar = 0x84080000u;
        const float thousand = 1000.0f;
        uint32_t bits; std::memcpy(&bits, &thousand, 4);
        *GuestPtr<be32>(mapFar) = bits;
        second.SetMapFar(mapFar);
        closer.Run(second, 300);
        Check(closer.Get("r_zfar") == 0, "a map with a far plane nearer than the level's keeps it: r_zfar stays 0");
        Check(second.FarLimit() == 0, "and no far object is left out");
        // a map with a farther one gets the level's, and the engine takes it back when the map changes
        const float distant = 5000.0f;
        std::memcpy(&bits, &distant, 4);
        *GuestPtr<be32>(mapFar) = bits;
        closer.Run(second, 300);
        Check(closer.Get("r_zfar") == 1200, "a map with a farther far plane gets 1200");
        Check(second.FarLimit() >= 1200 * 1.5f, "and the limit for far objects follows it");
        const float tight = 900.0f;
        std::memcpy(&bits, &tight, 4);
        *GuestPtr<be32>(mapFar) = bits;
        closer.Run(second, 300);
        Check(closer.Get("r_zfar") == 0, "and goes back to the map's own when the next map's is nearer");
        Check(second.FarLimit() == 0, "with no far limit");

        // Before a level is loaded the title holds no far plane to hold the level's distance against: the draw
        // distance waits, is not even asked for, and the rows that need no map are in force.
        World menu(2);
        g_title = &menu.title;
        Engine third(Offline(Level::VeryLow), FarMode::Skip, 65);
        menu.Register(third);
        const uint32_t emptyAt = 0x84090000u;
        *GuestPtr<be32>(emptyAt) = 0u;
        third.SetMapFar(emptyAt);
        menu.Run(third, 400);
        Check(menu.Get("r_zfar") == 0, "with no far plane held (no level loaded) the draw distance waits");
        bool askedFar = false;
        for (const std::string& command : menu.title.sent) askedFar = askedFar || command.rfind("r_zfar ", 0) == 0;
        Check(!askedFar, "and is not even asked for");
        Check(menu.Get("r_dlightLimit") == 0, "while the rows that need no map are in force");
        Check(third.FarLimit() == 0, "and no far object is left out");
        const float loaded = 3000.0f;
        uint32_t loadedBits;
        std::memcpy(&loadedBits, &loaded, 4);
        *GuestPtr<be32>(emptyAt) = loadedBits;
        menu.Run(third, 300);
        Check(menu.Get("r_zfar") == 1200, "a level that loads brings the level's distance");
        g_title = nullptr;
    }

    void TestEngineScript()
    {
        World world(2);
        g_title = &world.title;
        Engine engine(Offline(Level::VeryLow), FarMode::Skip, 65);
        world.Register(engine);
        world.Run(engine, 300);
        Check(world.Get("r_dof_enable") == 0 && world.Get("r_dlightLimit") == 0, "very low is in force");
        // A script sets r_dlightLimit to 3: the level asks for 0 again, and the title's own value is 3 from then on.
        world.SetValue("r_dlightLimit", 3);
        world.Run(engine, 200);
        Check(world.Get("r_dlightLimit") == 0, "a value a script set is put back to the level's");

        // And at High, in a turn, it is the script's 3 that comes back, not the 4 the title started with.
        World again(2);
        g_title = &again.title;
        Engine walker(Resolve("verylow", "5", nullptr, false, true), FarMode::Skip, 65);
        again.Register(walker);
        again.SetValue("sv_running", 1);
        again.Run(walker, 100);
        Check(again.Get("r_dlightLimit") == 0, "very low is in force before the turn");
        again.SetValue("r_dlightLimit", 3);
        while (again.ms < 1000 + 15000 + 4000) again.Run(walker, 1);
        Check(again.Get("r_dlightLimit") == 3, "at High the title's own value is the script's 3, not the 4 it began with");
        g_title = nullptr;
    }

    // A title that sets a dvar again every 64 frames, which a pass every 30 presents sees undone: the third time it
    // is held, written into guest memory after the title's frame at every present, and stays at the level's value.
    void TestEngineHold()
    {
        World world(2);
        g_title = &world.title;
        Engine engine(Offline(Level::VeryLow), FarMode::Skip, 65);
        world.Register(engine);
        world.title.forced["r_dof_enable"] = 1;
        world.title.forcedEvery = 64;
        world.Run(engine, 900);
        const Engine::Counts counts = engine.Count();
        Check(counts.held == 1, "a dvar the title sets again is held: " + std::to_string(counts.held));
        bool always = true;
        for (int i = 0; i < 400; i++)
        {
            world.Run(engine, 1);
            always = always && world.Get("r_dof_enable") == 0;
        }
        Check(always, "the held dvar reads the level's value after every present, whenever the title sets it again");
        // the title stops forcing it: the level stays
        world.title.forced.clear();
        world.Run(engine, 120);
        Check(world.Get("r_dof_enable") == 0, "it stays at the level's value");

        // A title that sets it at every frame, before the preset can read it, is not held: it is refused, in a line
        // that says what it reads.
        World forced(2);
        g_title = &forced.title;
        Engine second(Offline(Level::VeryLow), FarMode::Skip, 65);
        forced.Register(second);
        forced.title.forced["r_dof_enable"] = 1;
        forced.Run(second, 900);
        Check(second.Count().refused >= 1 && forced.Get("r_dof_enable") == 1, "a dvar set at every frame is reported refused, not hidden");
        Check(forced.Flags("r_dof_enable") == g_atlas["r_dof_enable"][2].flags, "and its flags are as the title made them");
        g_title = nullptr;
    }

    void TestEngineOnline()
    {
        World world(2);
        g_title = &world.title;
        g_sun.clear(); g_bias.clear();
        const Plan plan = Resolve("lowest", nullptr, "server", false, true);
        Engine engine(plan, FarMode::Skip, 65);
        world.Register(engine);
        std::map<std::string, float> own;
        for (const Dvar& d : world.title.dvars) own[d.name] = world.title.Get(d);
        world.Run(engine, 600);
        for (const Setting& s : kSettings)
        {
            if (!g_atlas[s.dvar][2].present) continue;
            const bool sight = kRows[int(s.cut)].group == Group::Sight;
            if (sight) Check(world.Get(s.dvar) == own[s.dvar], std::string(s.dvar) + " (a Sight row) is not touched online");
            else Check(std::fabs(world.Get(s.dvar) - Wanted(s, Level::Lowest, own[s.dvar], 0)) < 1e-4, std::string(s.dvar) + " (a Picture row) is cut online");
        }
        for (const std::string& command : world.title.sent)
            for (const Setting& s : kSettings)
                if (command.rfind(std::string(s.dvar) + " ", 0) == 0)
                    Check(kRows[int(s.cut)].group == Group::Picture, "online, only a Picture dvar is sent: " + command);
        Check(g_sun.empty(), "the sun's shadows are not asked for online");
        Check(!g_bias.empty() && g_bias.back() == 4.0, "the model detail is, as it is a Picture row");
        Check(!engine.Owns(Cut::ScreenEffects) && engine.Owns(Cut::ModelDetail), "the engine says which rows it owns");
        Check(engine.FarLimit() == 0, "no far limit online");
        g_title = nullptr;
    }

    void TestEngineSpecificWords()
    {
        // MW2_SHADOWS and MW2_LOD_BIAS in the environment are more specific than a level
        {
            Put("MW2_SHADOWS", "1");
            World world(2);
            g_title = &world.title;
            g_sun.clear(); g_bias.clear();
            Engine engine(Offline(Level::Lowest), FarMode::Skip, 65);
            world.Register(engine);
            world.Run(engine, 100);
            Check(g_sun.empty(), "an MW2_SHADOWS decides the sun, not the level");
            Clear("MW2_SHADOWS");
        }
        {
            Put("MW2_LOD_BIAS", "2");
            World world(2);
            g_title = &world.title;
            g_sun.clear(); g_bias.clear();
            Engine engine(Offline(Level::Lowest), FarMode::Skip, 65);
            world.Register(engine);
            world.Run(engine, 100);
            Check(g_bias.empty(), "an MW2_LOD_BIAS decides the model detail at the start, not the level");
            Clear("MW2_LOD_BIAS");
        }
        {
            // MW2_POST given: the post effects hook carries it out, the preset does not write the same dvars.
            Put("MW2_POST", "full");
            World world(2);
            g_title = &world.title;
            Engine engine(Offline(Level::Lowest), FarMode::Skip, 65);
            world.Register(engine);
            std::map<std::string, float> own;
            for (const Dvar& d : world.title.dvars) own[d.name] = world.title.Get(d);
            world.Run(engine, 300);
            for (const Setting& s : kSettings)
                if (g_atlas[s.dvar][2].present && s.cut == Cut::ScreenEffects)
                    Check(world.Get(s.dvar) == own[s.dvar], std::string(s.dvar) + " is left to MW2_POST, not written by the level");
            Check(world.Get("r_zfar") == 900 && world.Get("r_dlightLimit") == 0, "and the other rows are the level's");
            Clear("MW2_POST");
        }
        g_title = nullptr;
    }

    void TestEngineAbsent()
    {
        // an executable that has none of them: nothing is sent, all are counted absent, the engine says so once
        Title bare;
        g_title = &bare;
        Engine engine(Offline(Level::Lowest), FarMode::Skip, 65);
        uint64_t ms = 1000;
        for (int i = 0; i < 600; i++) { bare.Frame(); engine.Tick(ms); ms += 16; }
        Check(bare.sent.empty(), "a title with none of the dvars is sent nothing");
        const Engine::Counts counts = engine.Count();
        Check(counts.absent == int(kSettingCount) && counts.asked == 0, "every dvar is counted absent");
        g_title = nullptr;
    }

    void TestFarObjects()
    {
        World world(2);
        g_title = &world.title;
        Engine engine(Offline(Level::VeryLow), FarMode::Skip, 65);
        world.Register(engine);
        world.Run(engine, 300);
        const float limit = engine.FarLimit();
        Check(limit >= 1200 * 1.5f && limit < 1200 * 2.0f, "the limit is the draw distance times the view's slack: " + std::to_string(limit));
        Check(!engine.FarObject(1200) && !engine.FarObject(double(limit) - 1), "a model inside the limit is sent");
        Check(engine.FarObject(double(limit) + 1), "a model beyond it is not");
        // counting only
        World counting(2);
        g_title = &counting.title;
        Engine counter(Offline(Level::VeryLow), FarMode::Count, 65);
        counting.Register(counter);
        counting.Run(counter, 300);
        Check(counter.FarLimit() > 0 && !counter.FarObject(1e9), "counted, not left out");
        // off
        World none(2);
        g_title = &none.title;
        Engine off(Offline(Level::VeryLow), FarMode::Off, 65);
        none.Register(off);
        none.Run(off, 300);
        Check(off.FarLimit() == 0 && !off.FarObject(1e9), "off: nothing counted, nothing left out");
        // a wider view needs a larger limit
        World wide(2);
        g_title = &wide.title;
        Engine wider(Offline(Level::VeryLow), FarMode::Skip, 110);
        wide.Register(wider);
        wide.Run(wider, 300);
        Check(wider.FarLimit() > limit, "a wider view has a larger limit");
        // High has no draw distance, so no limit
        World high(2);
        g_title = &high.title;
        Plan turn = Resolve("high", nullptr, nullptr, false, true);
        Engine hi(turn, FarMode::Skip, 65);
        high.Register(hi);
        high.Run(hi, 300);
        Check(hi.FarLimit() == 0, "High leaves every far object");
        g_title = nullptr;
    }

    void PrintMarkdown()
    {
        std::printf("| Row | What it is | ");
        for (int l = kLevels - 1; l >= 0; l--) std::printf("%s | ", Info(Level(l)).label);
        std::printf("Seen by a player |\n|---|---|");
        for (int l = 0; l < kLevels; l++) std::printf("---|");
        std::printf("---|\n");
        for (const Row& row : kRows)
        {
            std::printf("| %s | %s | ", row.name, row.how);
            for (int l = kLevels - 1; l >= 0; l--) std::printf("%s | ", *row.lost[l] ? row.lost[l] : "as the 360");
            std::printf("%s |\n", row.group == Group::Sight ? "yes: held back online" : "no");
        }
        std::printf("\n| Dvar | In | Cheat flag in | Lowest | Very low | Low | Medium | High |\n|---|---|---|---|---|---|---|---|\n");
        auto where = [](uint8_t bits) {
            std::string out;
            if (bits & kCampaign) out += "campaign";
            if (bits & kDisc) out += std::string(out.empty() ? "" : ", ") + "disc MP";
            if (bits & kUpdate) out += std::string(out.empty() ? "" : ", ") + "TU17 MP";
            return out.empty() ? std::string("none") : out;
        };
        for (const Setting& s : kSettings)
        {
            std::printf("| `%s` | %s | %s |", s.dvar, where(s.where).c_str(), where(s.cheat).c_str());
            for (int l = 0; l < kLevels - 1; l++)
            {
                if (s.at[l] == kOwn) std::printf(" own |");
                else std::printf(" %g |", double(s.at[l]));
            }
            std::printf(" own |\n");
        }
    }
}

int main(int argc, char** argv)
{
    // Every line, so what the engine says can be read whole beside what it did.
    Put("MW2_LOG_ALL", "1");
    if (argc > 1 && std::strcmp(argv[1], "--markdown") == 0)
    {
        PrintMarkdown();
        return 0;
    }
    TestRows();
    TestWords();
    TestSettings();
    TestWanted();
    TestPlan();
    TestSlack();
    TestAtlas();
    if (!g_atlas.empty())
    {
        TestEngineAccepts();
        TestEngineCheatFlag();
        TestEngineRefused();
        TestEngineWaits();
        TestEngineTurn();
        TestEngineNeverBetter();
        TestEngineScript();
        TestEngineHold();
        TestEngineOnline();
        TestEngineSpecificWords();
        TestEngineAbsent();
        TestFarObjects();
    }
    std::printf("graphics-preset: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
