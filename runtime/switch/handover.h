#pragma once
// How the campaign and the multiplayer hand over to each other on the Switch,
// in the parts that need no console: the note a program leaves for the
// launcher (next.txt), when the launcher carries on from it at once, which
// start routes the system's restart of the application comes back to the
// launcher on, which program is the multiplayer, and what each side tells the
// player. The system calls are in runtime/switch/system_switch.cpp (the
// program's side) and switch/launcher/main.cpp (the launcher's); both include
// this file, and tests/handover_test.cpp checks all of it on a PC.
//
// The two programs cannot chain into each other from a running process: the
// loader takes another NRO only from a process whose other threads are gone,
// and a running program holds 44 of the 96 threads an application may have
// (DESIGN.md of the nx-seamless branch, section 4). A program that is asked
// for the other executable ends its process; where the application is a tile
// on the HOME menu that runs the launcher, it first asks the system to start
// the application again, and the launcher -- which has no other thread, and
// is the one place that prepares the environment, the log, the launch data
// and the next load -- carries on from next.txt.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace handover
{
    // ---- the title's two executables, and the programs that run them -------
    inline constexpr const char* kCampaignXex = "default.xex";
    inline constexpr const char* kMultiplayerXex = "default_mp.xex";

    enum class Program { Campaign, Multiplayer, Updated };

    inline const char* NroName(Program program)
    {
        return program == Program::Campaign ? "aw.nro" : program == Program::Multiplayer ? "awmp.nro" : "awmp17.nro";
    }

    // AWNX_MULTIPLAYER in .env: which multiplayer the launcher starts.
    enum class Version { Auto, Disc, Update };

    inline Version ParseVersion(std::string_view text)
    {
        return text == "disc" ? Version::Disc : text == "update" ? Version::Update : Version::Auto;
    }

    // The disc's, or title update 17's. Automatic is the updated one only
    // when the update and all six Compatibility Packs are found and its
    // program is there.
    inline Program ChooseMultiplayer(Version version, bool updateReady, bool updatedProgramThere)
    {
        if (version == Version::Disc) return Program::Multiplayer;
        if (version == Version::Update) return Program::Updated;
        return updateReady && updatedProgramThere ? Program::Updated : Program::Multiplayer;
    }

    // What the launcher's Start gives hbloader: the program's path, and the
    // argument list libnx splits into argv[0]. The loaders keep the path in
    // 512 bytes (nx-hbloader, NTON's) or 769 (sphaira's), the arguments in
    // 2048, and libnx's envSetNextLoad copies both without a check.
    inline constexpr size_t kLoaderPathBytes = 512;
    inline constexpr size_t kLoaderArgvBytes = 2048;

    inline std::string NextLoadArgv(std::string_view path) { return "\"" + std::string(path) + "\""; }

    inline bool FitsLoader(std::string_view path)
    {
        return !path.empty() && path.size() < kLoaderPathBytes && NextLoadArgv(path).size() < kLoaderArgvBytes;
    }

    // ---- the note: next.txt -------------------------------------------------
    // The first line is the executable the title asked for. The second, which
    // a program of this build adds, says the player should not have to wait
    // for the launcher to carry on:
    //
    //     default_mp.xex
    //     go <tick> <count>
    //
    // <tick> is armGetSystemTick() when the program wrote it -- the system
    // counter, which every process of one boot shares -- and <count> how many
    // hand-overs in a row this is. A launcher that does not know the second
    // line reads the first and starts as it always did.
    struct Note
    {
        std::string xex;
        bool go = false;
        uint64_t tick = 0;
        uint32_t count = 0;
    };

    inline std::string Write(const Note& note)
    {
        std::string text = note.xex + "\n";
        if (note.go) text += "go " + std::to_string(note.tick) + " " + std::to_string(note.count) + "\n";
        return text;
    }

    namespace detail
    {
        inline std::string_view Trim(std::string_view text)
        {
            while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r')) text.remove_prefix(1);
            while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) text.remove_suffix(1);
            return text;
        }

        // Decimal digits only, and in range.
        inline bool Unsigned(std::string_view text, uint64_t& out)
        {
            if (text.empty() || text.size() > 20) return false;
            uint64_t value = 0;
            for (const char c : text)
            {
                if (c < '0' || c > '9') return false;
                const uint64_t digit = uint64_t(c - '0');
                if (value > (UINT64_MAX - digit) / 10) return false;
                value = value * 10 + digit;
            }
            out = value;
            return true;
        }
    }

    // False when the first line is not one of the title's executables: the
    // file is not ours (or is damaged) and the launcher removes it. A second
    // line that is not "go <tick> <count>" is ignored.
    inline bool Read(std::string_view text, Note& note)
    {
        note = Note{};
        const size_t firstEnd = text.find('\n');
        const std::string_view first = detail::Trim(text.substr(0, firstEnd));
        if (first != kCampaignXex && first != kMultiplayerXex) return false;
        note.xex = std::string(first);
        if (firstEnd == std::string_view::npos) return true;
        std::string_view rest = text.substr(firstEnd + 1);
        rest = detail::Trim(rest.substr(0, rest.find('\n')));
        std::string_view words[4];
        size_t count = 0;
        while (!rest.empty() && count < 4)
        {
            const size_t space = rest.find_first_of(" \t");
            words[count++] = rest.substr(0, space);
            rest = space == std::string_view::npos ? std::string_view() : detail::Trim(rest.substr(space));
        }
        uint64_t tick = 0, number = 0;
        if (count == 3 && words[0] == "go" && detail::Unsigned(words[1], tick) && detail::Unsigned(words[2], number) &&
            number <= 1000000)
        {
            note.go = true;
            note.tick = tick;
            note.count = uint32_t(number);
        }
        return true;
    }

    // ---- when the launcher carries on without being asked -------------------
    // A note this fresh was left by a program that has just ended: the player
    // has not walked away, so nothing is waited for. An older one is a game
    // that closed some time ago, which the launcher offers to carry on in.
    inline constexpr double kFreshSeconds = 60.0;
    // A program that asks for another executable within this long of its own
    // start did not get as far as a menu, so it may be asking again and
    // again (an error that restarts it); three such hand-overs in a row are
    // let through on their own and the fourth waits for the player.
    inline constexpr double kQuickSeconds = 30.0;
    inline constexpr uint32_t kMostQuick = 3;

    // `previous` is the count the program was started with (0 for a start
    // the player made), `ranSeconds` how long it ran.
    inline uint32_t NextCount(uint32_t previous, double ranSeconds)
    {
        return ranSeconds < kQuickSeconds ? previous + 1 : 1;
    }

    enum class Entry
    {
        Manual,     // the "carrying on" screen, which starts after its countdown or a press
        Direct,     // starts at once
        Hold        // the screen, with no countdown: it waits for the player
    };

    // `now` and `frequency` are armGetSystemTick() and armGetSystemTickFreq().
    // A tick from the future is another boot's.
    inline bool Fresh(const Note& note, uint64_t now, uint64_t frequency)
    {
        return note.go && frequency != 0 && now >= note.tick &&
               double(now - note.tick) / double(frequency) <= kFreshSeconds;
    }

    inline Entry Enter(const Note& note, uint64_t now, uint64_t frequency)
    {
        if (!Fresh(note, now, frequency)) return Entry::Manual;
        return note.count > kMostQuick ? Entry::Hold : Entry::Direct;
    }

    // How long ago the program wrote the note; -1 when that is not known.
    inline int64_t AgeMilliseconds(const Note& note, uint64_t now, uint64_t frequency)
    {
        if (!note.go || frequency == 0 || now < note.tick) return -1;
        return int64_t(double(now - note.tick) * 1000.0 / double(frequency));
    }

    // ---- where this process came from ---------------------------------------
    // Whether the system's restart of the application comes back to the
    // launcher, which only the launcher can tell, once, at its start: it
    // writes the answer into .env for the program.
    enum class Route
    {
        Menu,           // the Homebrew Menu, or anything not recognised: the application is another title's, taken
                        // over, or a forwarder not known to run the launcher. A restart there is not safe.
        Tile,           // the HOME tile of branch nx-home-tile (switch/TILE_ID)
        Sphaira,        // a forwarder sphaira made for this very launcher
        SphairaLoose    // sphaira's loader in a forwarder's id range, but not the id for this launcher's path
    };

    inline const char* RouteName(Route route)
    {
        return route == Route::Tile ? "tile" : route == Route::Sphaira ? "sphaira"
             : route == Route::SphairaLoose ? "sphaira-loose" : "menu";
    }

    inline Route ParseRoute(std::string_view text)
    {
        return text == "tile" ? Route::Tile : text == "sphaira" ? Route::Sphaira
             : text == "sphaira-loose" ? Route::SphairaLoose : Route::Menu;
    }

    // The nx-home-tile's title id: `05` and "AWNX" (switch/TILE_ID there;
    // tests/handover_test.cpp compares the two when both are in the tree).
    inline constexpr uint64_t kTileId = 0x0541574E58000000ull;

    // Forwarders are made in the 05 range; every retail title's id starts 01.
    inline bool InForwarderRange(uint64_t programId) { return (programId >> 56) == 0x05; }

    inline bool IsSphairaLoader(std::string_view notice) { return notice.substr(0, 7) == "sphaira"; }

    // sphaira's Install Forwarder (owo.cpp): the id is `05` and bits 12 to 51
    // of the SHA-256 of the NRO's path and its arguments (which are the path
    // again), as the first 8 bytes of the digest read on an ARM processor.
    // It is hashed with the path as sphaira's file browser wrote it, with
    // "sdmc:" or without.
    inline std::vector<std::string> SphairaHashed(std::string_view path)
    {
        std::string bare(path);
        if (bare.rfind("sdmc:", 0) == 0) bare.erase(0, 5);
        const std::string with = "sdmc:" + bare;
        return { with + with, bare + bare };
    }

    inline uint64_t SphairaId(uint64_t firstWord) { return 0x0500000000000000ull | (firstWord & 0x00FFFFFFFFFFF000ull); }

    // The first 8 bytes of a SHA-256, little-endian: what sphaira's
    // `hash_data[0]` is. The caller owns the hash (libnx's on the console).
    using FirstWord = uint64_t (*)(std::string_view);

    // The loader's notice is read only for the looser answer. An id that is
    // the hash of this very launcher's path is sphaira's own work (40 bits
    // that no other path has), whatever version's notice its loader prints.
    inline Route Detect(uint64_t programId, std::string_view loaderNotice, std::string_view argv0, FirstWord hash)
    {
        if (programId == kTileId) return Route::Tile;
        if (!InForwarderRange(programId)) return Route::Menu;
        for (const std::string& hashed : SphairaHashed(argv0))
            if (SphairaId(hash(hashed)) == programId) return Route::Sphaira;
        return IsSphairaLoader(loaderNotice) ? Route::SphairaLoose : Route::Menu;
    }

    // AWNX_HANDOVER in .env, for a console the launcher cannot read the route
    // of: `restart` asks for the restart on any route (a forwarder made some
    // other way, which the player knows runs the launcher), `off` never.
    enum class Setting { Auto, Restart, Off };

    inline Setting ParseSetting(std::string_view text)
    {
        return text == "restart" ? Setting::Restart : text == "off" ? Setting::Off : Setting::Auto;
    }

    inline bool RestartWanted(Setting setting, Route route)
    {
        return setting == Setting::Restart || (setting == Setting::Auto && route != Route::Menu);
    }

    // ---- what the launcher's Start writes into .env ---------------------------
    // An empty value is no line at all (the launcher's Env::Set); the runtime
    // reads these as MW2_HANDOVER, MW2_ROUTE, MW2_LAUNCHER_PID,
    // MW2_HANDOVER_COUNT and MW2_HANDOVER_MS.
    struct Lines
    {
        std::string handover;   // "restart": the program may ask the system to restart the application
        std::string route;      // where the launcher was started from
        std::string pid;        // the process the launcher ran in, which the program it starts runs in too
        std::string count;      // hand-overs in a row, when this start is the answer to one
        std::string ms;         // how long ago the program asked, when this start is the answer to one
    };

    // `note` is set when this start carries on from a program's note.
    inline Lines StartLines(Route route, Setting setting, uint64_t processId, const Note* note, int64_t ageMilliseconds)
    {
        Lines lines;
        if (RestartWanted(setting, route)) lines.handover = "restart";
        lines.route = RouteName(route);
        if (processId) lines.pid = std::to_string(processId);
        if (note)
        {
            if (note->go && note->count) lines.count = std::to_string(note->count);
            if (ageMilliseconds >= 0) lines.ms = std::to_string(ageMilliseconds);
        }
        return lines;
    }

    // The program's own look at what the launcher wrote, before it asks the
    // system to restart the application. `.env` outlives the process that
    // wrote it, and a program started some other way -- by a development
    // harness, from the Homebrew Menu -- would read the last launcher's word
    // for it: on a Homebrew Menu route a restart starts the game that was
    // taken over. So the line counts only if the launcher ran in this very
    // process (the loader chains the program into the launcher's process, and
    // a process id is not reused within a boot), and the id of the
    // application still says what the route said. A route of the Homebrew
    // Menu with the line is the player's own AWNX_HANDOVER=restart.
    inline bool MayRestart(std::string_view handoverLine, std::string_view routeLine, uint64_t launcherPid,
                           uint64_t ownPid, uint64_t programId)
    {
        if (handoverLine != "restart") return false;
        if (launcherPid == 0 || launcherPid != ownPid) return false;
        const Route route = ParseRoute(routeLine);
        if (route == Route::Tile) return programId == kTileId;
        if (route == Route::Sphaira || route == Route::SphairaLoose) return InForwarderRange(programId);
        return true;
    }

    // ---- what each side tells the player -------------------------------------
    struct Words
    {
        std::string title, details;
    };

    // The dialog of a program that ends with nothing to restart it: the
    // player starts the game again. `same` is the title asking for its own
    // executable (an error it shows when it starts again).
    inline Words Dialog(std::string_view xex, bool same, Route route, bool refused)
    {
        const bool multiplayer = xex == kMultiplayerXex;
        Words words;
        words.title = same ? "Advanced Warfare has to start again."
                    : multiplayer ? "Advanced Warfare closes to start its multiplayer."
                                  : "Advanced Warfare closes to start its campaign.";
        const char* carries = same ? "where it left off" : multiplayer ? "in multiplayer" : "in the campaign";
        const char* how = route == Route::Menu
            ? "Open Advanced Warfare from the Homebrew Menu again (hold R while starting a game)"
            : "Start Advanced Warfare from its tile on the HOME menu again";
        words.details = words.title + "\n\n" + how + " and it carries on " + carries + ".";
        if (refused) words.details += "\n\nThe console would not restart it by itself.";
        return words;
    }

    // `what`: the file that is not there.
    inline Words MissingDialog(std::string_view xex, std::string_view what)
    {
        Words words;
        words.title = xex == kMultiplayerXex ? "Advanced Warfare cannot start its multiplayer."
                                             : "Advanced Warfare cannot start its campaign.";
        words.details = words.title + "\n\n" + std::string(what) +
                        " is missing. Copy the disc's files to sdmc:/aw-nx/game and the programs (switch/setup.sh, or "
                        "your online builder) to sdmc:/aw-nx/bin, then start the game again.";
        return words;
    }
}
