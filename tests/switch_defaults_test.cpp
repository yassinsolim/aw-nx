// The switches the Switch's programs turn on by themselves, and the player's
// way to turn them off.
//
// horizon::ApplyDefaults (runtime/switch/system_switch.cpp) is built for the
// console alone, so nothing on this machine can call it. This reads its text
// instead: the lines the campaign's program compiles and the lines the
// multiplayer programs and Exo Zombies compile (AW_TITLE_MP), each
// `setenv("MW2_...", "...", 0|1)` among them in order. It then does what the
// start does (runtime/main.cpp): .env through settings::Load, the defaults
// after it, and the answer read as the runtime reads it (env::Flag).
//
//   * Multiplayer and Exo Zombies: MW2_INDEX_CACHE, MW2_TEXTURE_DESTROYER and
//     MW2_WATCH_WIDE are on with nothing set, and so are the three levers
//     they had before.
//   * The cull and the watch trusted for a texture's written pages stay off
//     there.
//   * The campaign's own defaults are the ones it had.
//   * `MW2_BALANCE=0` in the campaign, `MW2_INDEX_CACHE=0` in the others,
//     `MW2_TEXTURE_DESTROYER=0` or `MW2_WATCH_WIDE=0` in .env
//     turns that one off and leaves the others on; so does
//     0 given on the command line. A default that overwrote the player's 0
//     would fail here.
#include "env.h"
#include "settings.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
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

    struct Default
    {
        std::string name, value;
        bool overwrite = false;
    };

    void Set(const std::string& name, const std::string& value, bool overwrite)
    {
        if (!overwrite && std::getenv(name.c_str())) return;
#ifdef _WIN32
        _putenv_s(name.c_str(), value.c_str());
#else
        setenv(name.c_str(), value.c_str(), 1);
#endif
    }

    void Clear(const std::string& name)
    {
#ifdef _WIN32
        _putenv_s(name.c_str(), "");
#else
        unsetenv(name.c_str());
#endif
    }

    std::string TrimLeft(const std::string& line)
    {
        const size_t first = line.find_first_not_of(" \t");
        return first == std::string::npos ? std::string() : line.substr(first);
    }

    // The defaults one program compiles, in the order they are set. Empty when
    // the function or a condition in it is not written as this reads it, which
    // every check below then reports.
    std::vector<Default> Read(const std::vector<std::string>& lines, bool multiplayer)
    {
        static const std::regex condition(R"(^#\s*(if\s+(!?)\s*defined\s*\(\s*(\w+)\s*\)|ifdef\s+(\w+)|ifndef\s+(\w+))\s*$)");
        static const std::regex set(R"-(\bsetenv\(\s*"(MW2_[A-Z0-9_]+)"\s*,\s*"([^"]*)"\s*,\s*([01])\s*\))-");
        const auto defined = [&](const std::string& name) { return multiplayer && name == "AW_TITLE_MP"; };

        std::vector<Default> defaults;
        std::vector<bool> compiled;
        bool inside = false;
        for (const std::string& whole : lines)
        {
            if (!inside)
            {
                inside = whole.rfind("void horizon::ApplyDefaults()", 0) == 0;
                continue;
            }
            if (whole.rfind("}", 0) == 0) return compiled.empty() ? defaults : std::vector<Default>();

            // A default in a comment is not one the program sets.
            std::string line = TrimLeft(whole.substr(0, whole.find("//")));
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            std::smatch match;
            if (line.rfind("#", 0) == 0)
            {
                if (std::regex_match(line, match, condition))
                {
                    const bool negated = match[2] == "!" || match[5].matched;
                    const std::string name = match[3].matched ? match[3] : match[4].matched ? match[4] : match[5];
                    compiled.push_back(defined(name) != negated);
                }
                else if (line == "#else" && !compiled.empty()) compiled.back() = !compiled.back();
                else if (line == "#endif" && !compiled.empty()) compiled.pop_back();
                else return {};
                continue;
            }
            bool skipped = false;
            for (const bool part : compiled) skipped |= !part;
            if (skipped) continue;
            for (std::sregex_iterator found(line.begin(), line.end(), set), end; found != end; ++found)
                defaults.push_back({ (*found)[1], (*found)[2], (*found)[3] == "1" });
        }
        return {};
    }

    const std::vector<const char*> kCampaignLevers = { "MW2_BALANCE", "MW2_TEXTURE_DESTROYER", "MW2_WATCH_WIDE" };
    const std::vector<const char*> kMultiplayerLevers = { "MW2_INDEX_CACHE", "MW2_TEXTURE_DESTROYER",
                                                          "MW2_WATCH_WIDE" };

    // .env with every lever at one value.
    std::string AllAt(const std::vector<const char*>& levers, const char* value, const char* lineEnd)
    {
        std::string file;
        for (const char* lever : levers) file += std::string(lever) + "=" + value + lineEnd;
        return file;
    }

    // What the start does: the command line's switches are in the environment
    // already, .env's are added, the program's defaults come last.
    void Start(const std::vector<Default>& defaults, const std::vector<std::string>& names,
               const std::string& commandLine, const std::string& file)
    {
        for (const std::string& name : names) Clear(name);
        if (!commandLine.empty()) Set(commandLine, "0", true);
        const std::filesystem::path path = std::filesystem::temp_directory_path() / "mw2-switch-defaults-test.env";
        {
            std::ofstream out(path, std::ios::trunc);
            out << "MW2_SHOW_FPS=1\n" << file;
        }
        settings::Load(path);
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
        for (const Default& one : defaults) Set(one.name, one.value, one.overwrite);
    }

    std::string Value(const char* name)
    {
        const char* value = env::Text(name);
        return value ? value : "";
    }
}

int main()
{
    std::vector<std::string> lines;
    {
        std::ifstream source(SWITCH_SYSTEM_SOURCE);
        for (std::string line; std::getline(source, line);) lines.push_back(line);
    }
    Check(!lines.empty(), std::string("the source is read: ") + SWITCH_SYSTEM_SOURCE);

    const std::vector<Default> campaign = Read(lines, false), multiplayer = Read(lines, true);
    Check(!campaign.empty(), "the campaign's defaults are found in horizon::ApplyDefaults");
    Check(!multiplayer.empty(), "the multiplayer's defaults are found in horizon::ApplyDefaults");

    std::vector<std::string> names = { "MW2_SHOW_FPS" };
    for (const auto* program : { &campaign, &multiplayer })
        for (const Default& one : *program) names.push_back(one.name);

    struct Program
    {
        const char* title;
        const std::vector<Default>* defaults;
        bool multiplayer;
    };
    for (const Program& program : { Program{ "campaign", &campaign, false }, Program{ "multiplayer", &multiplayer, true } })
    {
        const std::string title = program.title;

        // Nothing set by the player.
        Start(*program.defaults, names, "", "");
        Check(env::Flag("MW2_SHOW_FPS"), title + ": .env is read");
        const std::vector<const char*>& levers = program.multiplayer ? kMultiplayerLevers : kCampaignLevers;
        Check(env::Flag("MW2_BALANCE") == !program.multiplayer,
              title + ": MW2_BALANCE is " + (program.multiplayer ? "off" : "on") + " by default");
        Check(env::Flag("MW2_INDEX_CACHE") == program.multiplayer,
              title + ": MW2_INDEX_CACHE is " + (program.multiplayer ? "on" : "off") + " by default");
        Check(env::Flag("MW2_TEXTURE_DESTROYER"), title + ": MW2_TEXTURE_DESTROYER is on by default");
        Check(env::Flag("MW2_LEAN_VS"), title + ": MW2_LEAN_VS is on by default");
        Check(env::Flag("MW2_POST_SCENE"), title + ": MW2_POST_SCENE is on by default");
        Check(Value("MW2_CHIP_CUTS") == "all", title + ": MW2_CHIP_CUTS is all by default");
        // The write watch asks sixteen pages at a time in both.
        Check(env::Flag("MW2_WATCH_WIDE"), title + ": MW2_WATCH_WIDE is on by default");
        // The campaign has the cull, the watch trusted for a texture's written
        // pages and the sharpening; multiplayer and Exo Zombies were not given
        // them.
        for (const char* name : { "MW2_VIEW_CULL", "MW2_TEXTURE_TRUST_WATCH" })
            Check(env::Flag(name) == !program.multiplayer,
                  title + ": " + name + (program.multiplayer ? " is off by default" : " is on by default"));
        Check(Value("MW2_SCENE_SHARPEN") == (program.multiplayer ? "" : "40"),
              title + ": MW2_SCENE_SHARPEN is " + (program.multiplayer ? "not set" : "40") + " by default");

        // The player's 0, in .env and on the command line: that lever is off,
        // the others still on.
        for (const char* off : levers)
            for (const bool inFile : { true, false })
            {
                const std::string where = inFile ? " in .env" : " on the command line";
                Start(*program.defaults, names, inFile ? "" : off, inFile ? std::string(off) + "=0\n" : "");
                for (const char* lever : levers)
                    Check(env::Flag(lever) == (std::string(lever) != off),
                          title + ": " + off + "=0" + where + " leaves " + lever
                              + (std::string(lever) != off ? " on" : " off"));
            }

        // All at 0 in .env, as Windows writes the file (CR LF).
        Start(*program.defaults, names, "", AllAt(levers, "0", "\r\n"));
        for (const char* lever : levers)
            Check(!env::Flag(lever), title + ": all at 0 in .env leaves " + lever + " off");

        // 1 in .env is the default said aloud.
        Start(*program.defaults, names, "", AllAt(levers, "1", "\n"));
        for (const char* lever : levers)
            Check(env::Flag(lever), title + ": 1 in .env leaves " + lever + " on");
    }

    for (const std::string& name : names) Clear(name);
    if (g_failures)
    {
        std::fprintf(stderr, "switch defaults: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("switch defaults: %d checks passed\n", g_checks);
    return 0;
}
