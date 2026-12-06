// The hand-over between the campaign and the multiplayer on the Switch
// (runtime/switch/handover.h), checked on a PC without a console. What it
// shows:
//
//   * which program the launcher starts for the multiplayer, from the
//     setting, the title update's state and the files, and the argv it gives
//     the loader (within the loaders' buffers);
//   * next.txt: what a program writes reads back as it was, the old
//     one-line file is still read, and anything that is not ours is refused;
//   * when the launcher carries on at once -- only a note this fresh, and
//     never from another boot's tick -- and when it waits for the player: a
//     program that asks again and again, soon after it started, cannot
//     restart the application for ever;
//   * where a process came from: the nx-home-tile's id, a forwarder sphaira
//     made for this launcher's path (sphaira's own id formula reproduced on
//     the two ids its source gives as examples), and the Homebrew Menu route,
//     which a restart would start another game on, never restarts;
//   * the lines the launcher's Start writes into .env and the words each side
//     tells the player;
//   * the whole sequence, campaign to multiplayer and back, and a loop,
//     step by step as the two sides take it.
//
// The system calls -- appletRestartProgram, the loader, the clocks -- are a
// console's to show (CONSOLE-AB.md of the branch).
#include "install/crypto.h"
#include "switch/handover.h"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>

#ifndef AW_SWITCH_DIR
#define AW_SWITCH_DIR "../switch"
#endif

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

    // The console's counter runs at 19.2 MHz.
    constexpr uint64_t kHz = 19200000;
    constexpr uint64_t Ticks(double seconds) { return uint64_t(seconds * double(kHz)); }

    // The first 8 bytes of the SHA-256, little-endian, as sphaira's hash_data[0].
    uint64_t FirstWord(std::string_view text)
    {
        install::crypto::Sha256 hash;
        hash.Update(text.data(), text.size());
        const auto digest = hash.Final();
        uint64_t word = 0;
        for (int i = 7; i >= 0; i--) word = (word << 8) | digest[size_t(i)];
        return word;
    }

    std::string Hex(uint64_t value)
    {
        char text[17];
        std::snprintf(text, sizeof text, "%016llX", static_cast<unsigned long long>(value));
        return text;
    }

    // ---- which program --------------------------------------------------------
    void TheMultiplayerProgram()
    {
        using handover::Program;
        using handover::Version;
        // Auto is the updated program only when the update is ready and the
        // program is there; the player's choice is never second-guessed.
        for (const bool ready : { false, true })
            for (const bool there : { false, true })
            {
                const Program automatic = handover::ChooseMultiplayer(Version::Auto, ready, there);
                Check(automatic == (ready && there ? Program::Updated : Program::Multiplayer),
                      std::string("auto, update ready ") + (ready ? "yes" : "no") + ", program there " + (there ? "yes" : "no"));
                Check(handover::ChooseMultiplayer(Version::Disc, ready, there) == Program::Multiplayer, "disc is always the disc's");
                Check(handover::ChooseMultiplayer(Version::Update, ready, there) == Program::Updated, "update is always title update 17's");
            }
        Check(handover::ParseVersion("disc") == Version::Disc && handover::ParseVersion("update") == Version::Update &&
              handover::ParseVersion("auto") == Version::Auto && handover::ParseVersion("") == Version::Auto &&
              handover::ParseVersion("DISC") == Version::Auto && handover::ParseVersion("nonsense") == Version::Auto,
              "the setting's words (anything else is automatic, as the launcher always read it)");
        Check(std::string(handover::NroName(Program::Campaign)) == "aw.nro" &&
              std::string(handover::NroName(Program::Multiplayer)) == "awmp.nro" &&
              std::string(handover::NroName(Program::Updated)) == "awmp17.nro", "the three programs' file names");
    }

    void TheLoaderArguments()
    {
        const std::string path = "sdmc:/aw-nx/bin/awmp17.nro";
        Check(handover::NextLoadArgv(path) == "\"sdmc:/aw-nx/bin/awmp17.nro\"", "argv is the path in quotes, as libnx splits it");
        Check(handover::FitsLoader(path), "a usual path fits the loader");
        Check(!handover::FitsLoader(""), "no path does not");
        Check(handover::FitsLoader(std::string(handover::kLoaderPathBytes - 1, 'a')), "511 bytes is the most nx-hbloader's buffer takes");
        Check(!handover::FitsLoader(std::string(handover::kLoaderPathBytes, 'a')), "512 bytes does not (strcpy writes the NUL past it)");
    }

    // ---- next.txt -----------------------------------------------------------------
    void TheNote()
    {
        handover::Note note;
        note.xex = "default_mp.xex";
        note.go = true;
        note.tick = 123456789012345ull;
        note.count = 2;
        const std::string text = handover::Write(note);
        Check(text == "default_mp.xex\ngo 123456789012345 2\n", "the note's two lines: " + text);
        handover::Note back;
        Check(handover::Read(text, back) && back.xex == "default_mp.xex" && back.go && back.tick == note.tick && back.count == 2,
              "the note reads back as it was written");

        note.go = false;
        Check(handover::Write(note) == "default_mp.xex\n", "without `go` the file is what 0.3.1 wrote");
        Check(handover::Read("default.xex\n", back) && back.xex == "default.xex" && !back.go, "the old one-line file is read, and carries on after the countdown");
        Check(handover::Read("default.xex", back) && back.xex == "default.xex" && !back.go, "no newline at all");
        Check(handover::Read("default_mp.xex\r\ngo 5 1\r\n", back) && back.go && back.tick == 5 && back.count == 1, "CRLF line ends");
        Check(handover::Read("  default_mp.xex \t\n\n", back) && back.xex == "default_mp.xex", "spaces around the name");

        for (const char* bad : { "", "\n", "default.xexx\n", "DEFAULT.XEX\n", "default_zm.xex\n", "default.xex default_mp.xex\n",
                                 "xex\n", "go 1 1\n", "\xff\xfe" })
            Check(!handover::Read(bad, back), std::string("refused: \"") + bad + "\"");

        // A second line that is not ours is no `go`, and does not make the first unreadable.
        for (const char* odd : { "default.xex\ngo\n", "default.xex\ngo 1\n", "default.xex\ngo 1 2 3\n", "default.xex\ngo x 1\n",
                                 "default.xex\ngo 1 x\n", "default.xex\ngo -1 1\n", "default.xex\ngo 1 -1\n",
                                 "default.xex\ngo 99999999999999999999999 1\n", "default.xex\ngo 1 1000001\n",
                                 "default.xex\nGO 1 1\n", "default.xex\nstay 1 1\n", "default.xex\ngo 0x10 1\n", "default.xex\n\ngo 1 1\n",
                                 "default.xex\ngo - 1\n", "default.xex\ngo 1 -\n", "default.xex\ngo +1 1\n", "default.xex\ngo 1 +1\n",
                                 "default.xex\ngo 1.5 1\n", "default.xex\ngo 1 1.5\n", "default.xex\ngo , 1\n", "default.xex\ngo / 1\n" })
        {
            const bool ok = handover::Read(odd, back);
            Check(ok && back.xex == "default.xex" && !back.go, std::string("second line ignored: \"") + odd + "\"");
        }
        Check(handover::Read("default.xex\ngo 18446744073709551615 1000000\n", back) && back.go &&
                  back.tick == UINT64_MAX && back.count == 1000000, "the largest tick and count");
        Check(handover::Read("default.xex\ngo 1   2\t\n", back) && back.go && back.count == 2, "any run of spaces between the words");
        Check(handover::Read("default.xex\ngo 1 2\nignored\n", back) && back.go && back.count == 2, "a third line is ignored");

        // Any bytes at all: read, or refused, never wrong about the first line.
        uint32_t seed = 12345;
        for (int round = 0; round < 2000; round++)
        {
            std::string junk;
            const int length = int(seed % 40);
            for (int i = 0; i < length; i++)
            {
                seed = seed * 1664525u + 1013904223u;
                junk += char(seed >> 24);
            }
            seed = seed * 1664525u + 1013904223u;
            if (handover::Read(junk, back))
                Check(back.xex == "default.xex" || back.xex == "default_mp.xex", "junk read as a note names one of the two");
        }
    }

    // ---- when the launcher goes on without waiting ----------------------------------------
    handover::Note GoNote(uint64_t tick, uint32_t count, const char* xex = "default_mp.xex")
    {
        handover::Note note;
        note.xex = xex;
        note.go = true;
        note.tick = tick;
        note.count = count;
        return note;
    }

    void TheEntry()
    {
        using handover::Entry;
        const uint64_t then = Ticks(1000.0);
        Check(handover::Enter(GoNote(then, 1), then + Ticks(4.2), kHz) == Entry::Direct, "4 s on: at once");
        Check(handover::Enter(GoNote(then, 1), then, kHz) == Entry::Direct, "the same tick: at once");
        Check(handover::Enter(GoNote(then, 1), then + Ticks(60.0), kHz) == Entry::Direct, "60 s on is still fresh");
        Check(handover::Enter(GoNote(then, 1), then + Ticks(60.1), kHz) == Entry::Manual, "past 60 s: the countdown screen");
        Check(handover::Enter(GoNote(then, 1), then + Ticks(3600.0), kHz) == Entry::Manual, "an hour on: the countdown screen");
        Check(handover::Enter(GoNote(then, 1), then - 1, kHz) == Entry::Manual, "a tick from the future is another boot's");
        Check(handover::Enter(GoNote(Ticks(5.0e9), 1), Ticks(10.0), kHz) == Entry::Manual, "a counter that began again after a restart of the console");
        Check(handover::Enter(GoNote(then, 1), then + 1, 0) == Entry::Manual, "a counter with no frequency is not trusted");
        handover::Note old;
        old.xex = "default.xex";
        Check(handover::Enter(old, then, kHz) == Entry::Manual, "a note without `go`: as 0.3.1 did");
        Check(handover::AgeMilliseconds(old, then, kHz) == -1, "and it has no age");

        // The loop guard: three quick hand-overs in a row go on, the fourth waits.
        for (uint32_t count = 1; count <= handover::kMostQuick; count++)
            Check(handover::Enter(GoNote(then, count), then + Ticks(5.0), kHz) == Entry::Direct,
                  "hand-over " + std::to_string(count) + " in a row goes on at once");
        Check(handover::Enter(GoNote(then, handover::kMostQuick + 1), then + Ticks(5.0), kHz) == Entry::Hold, "the next waits for the player");
        Check(handover::Enter(GoNote(then, 1000000), then + Ticks(5.0), kHz) == Entry::Hold, "and so does any number more");
        Check(handover::Enter(GoNote(then, handover::kMostQuick + 1), then + Ticks(600.0), kHz) == Entry::Manual,
              "a loop's note is a fresh one: ten minutes on it is any old note, the countdown screen's");

        Check(handover::AgeMilliseconds(GoNote(then, 1), then + Ticks(4.2), kHz) == 4200, "the age in milliseconds");
        Check(handover::AgeMilliseconds(GoNote(then, 1), then - 1, kHz) == -1, "no age from the future");
        Check(handover::AgeMilliseconds(GoNote(then, 1), then, 0) == -1, "no age without a frequency");

        // The count: a program that ran a while starts the sequence again.
        Check(handover::NextCount(0, 120.0) == 1, "a start the player made, 2 minutes in: the first");
        Check(handover::NextCount(0, 29.9) == 1, "asking 29.9 s after the start, from a start the player made: the first");
        Check(handover::NextCount(1, 5.0) == 2 && handover::NextCount(2, 5.0) == 3 && handover::NextCount(3, 0.5) == 4,
              "quick asks add up");
        Check(handover::NextCount(3, 30.0) == 1 && handover::NextCount(9, 3600.0) == 1, "30 s or more in is a person's: the count starts again");
    }

    // ---- where this process came from -----------------------------------------------------------
    void TheRoute()
    {
        using handover::Route;
        // sphaira's own id, from its source's two examples (owo.cpp's comments name them).
        Check(Hex(handover::SphairaId(FirstWord("sdmc:/switch/banjo-nx/banjo-nx.nrosdmc:/switch/banjo-nx/banjo-nx.nro"))) ==
                  "05D6EA1333487000", "sphaira's id for banjo-nx: " + Hex(handover::SphairaId(FirstWord("sdmc:/switch/banjo-nx/banjo-nx.nrosdmc:/switch/banjo-nx/banjo-nx.nro"))));
        Check(Hex(handover::SphairaId(FirstWord("sdmc:/switch/blur-nx/blur-nx.nrosdmc:/switch/blur-nx/blur-nx.nro"))) ==
                  "05A5D8E1BAA3E000", "sphaira's id for blur-nx");
        // The id the owner's HOME tile ran under on his console (a look of the running title at 23:22 to 23:48 on 5 Dec: D:\recomp\NxBack\steps.log),
        // made by sphaira's Install Forwarder on this launcher: the same formula, from "sdmc:/switch/aw-nx/aw-nx.nro" written twice.
        Check(Hex(handover::SphairaId(FirstWord("sdmc:/switch/aw-nx/aw-nx.nrosdmc:/switch/aw-nx/aw-nx.nro"))) == "05F205343DE2B000",
              "sphaira's id for aw-nx is the one the owner's tile runs under");
        const std::vector<std::string> hashed = handover::SphairaHashed("sdmc:/switch/aw-nx/aw-nx.nro");
        Check(hashed.size() == 2 && hashed[0] == "sdmc:/switch/aw-nx/aw-nx.nrosdmc:/switch/aw-nx/aw-nx.nro" &&
                  hashed[1] == "/switch/aw-nx/aw-nx.nro/switch/aw-nx/aw-nx.nro", "the path written twice, with and without sdmc:");
        const std::vector<std::string> bare = handover::SphairaHashed("/switch/aw-nx/aw-nx.nro");
        Check(bare.size() == 2 && bare[0] == hashed[0] && bare[1] == hashed[1], "the same strings whichever way the path came");

        const uint64_t forLauncher = handover::SphairaId(FirstWord(hashed[0]));
        const uint64_t forLauncherBare = handover::SphairaId(FirstWord(hashed[1]));
        Check(handover::InForwarderRange(forLauncher) && handover::InForwarderRange(forLauncherBare), "a forwarder's id is in the 05 range");
        Check((forLauncher & 0xFFF) == 0 && (forLauncherBare & 0xFFF) == 0, "and a multiple of 0x1000, as an application's");

        const std::string sphaira = "sphaira 0.9.0";
        const std::string hbloader = std::string("nx-hbloader 3.8.0") + '\0' + "Do you mean to tell me";
        const std::string_view hbl(hbloader.data(), 17);
        Check(handover::Detect(handover::kTileId, hbl, "sdmc:/switch/aw-nx/aw-nx.nro", &FirstWord) == Route::Tile, "the nx-home-tile's id is the tile, whatever the loader says");
        Check(handover::Detect(forLauncher, sphaira, "sdmc:/switch/aw-nx/aw-nx.nro", &FirstWord) == Route::Sphaira, "a sphaira forwarder of this launcher (path with sdmc:)");
        Check(handover::Detect(forLauncherBare, sphaira, "sdmc:/switch/aw-nx/aw-nx.nro", &FirstWord) == Route::Sphaira, "the same, the id from the path without it");
        Check(handover::Detect(forLauncher, sphaira, "/switch/aw-nx/aw-nx.nro", &FirstWord) == Route::Sphaira, "argv[0] without sdmc: gives the same");
        Check(handover::Detect(0x05B3547B142FD000ull, sphaira, "sdmc:/switch/aw-nx/aw-nx.nro", &FirstWord) == Route::SphairaLoose,
              "sphaira's loader in another forwarder's id (aw-rebase's tile): loose, still restartable, logged as not verified");
        Check(handover::Detect(forLauncher, sphaira, "sdmc:/switch/aw-nx/aw-nx.nro extra", &FirstWord) == Route::SphairaLoose, "another argv[0]: loose");
        Check(handover::Detect(forLauncher, sphaira, "", &FirstWord) == Route::SphairaLoose, "no argv[0]: loose");
        Check(handover::Detect(0x0100000000010000ull, sphaira, "sdmc:/switch/aw-nx/aw-nx.nro", &FirstWord) == Route::Menu,
              "sphaira's loader in a retail id (its redirect of an installed game): never restarted into");
        Check(handover::Detect(forLauncher, hbl, "sdmc:/switch/aw-nx/aw-nx.nro", &FirstWord) == Route::Sphaira,
              "the id is the hash of this launcher's path: sphaira's own, whatever its loader's notice says");
        Check(handover::Detect(forLauncher, "", "sdmc:/switch/aw-nx/aw-nx.nro", &FirstWord) == Route::Sphaira, "the same with no notice read");
        Check(handover::Detect(0x05B3547B142FD000ull, hbl, "sdmc:/switch/aw-nx/aw-nx.nro", &FirstWord) == Route::Menu,
              "a 05 id of another make under nx-hbloader's notice: not restarted unless the player says so");
        Check(handover::Detect(0x05B3547B142FD000ull, "", "", &FirstWord) == Route::Menu, "a 05 id and no notice read: not restarted");
        Check(handover::Detect(0x0100000000010000ull, hbl, "sdmc:/hbmenu.nro", &FirstWord) == Route::Menu, "the Homebrew Menu route: another title's id");
        Check(handover::Detect(0x010000000000100Dull, "", "", &FirstWord) == Route::Menu, "the album: nothing to restart");
        Check(handover::Detect(0, "", "", &FirstWord) == Route::Menu, "no id read");

        for (const Route route : { Route::Menu, Route::Tile, Route::Sphaira, Route::SphairaLoose })
            Check(handover::ParseRoute(handover::RouteName(route)) == route, std::string("the route's name reads back: ") + handover::RouteName(route));
        Check(handover::ParseRoute("") == Route::Menu && handover::ParseRoute("hbmenu") == Route::Menu, "an unknown name is the Homebrew Menu's");

        using handover::Setting;
        Check(handover::ParseSetting("restart") == Setting::Restart && handover::ParseSetting("off") == Setting::Off &&
              handover::ParseSetting("auto") == Setting::Auto && handover::ParseSetting("") == Setting::Auto &&
              handover::ParseSetting("on") == Setting::Auto, "AWNX_HANDOVER's words");
        for (const Route route : { Route::Menu, Route::Tile, Route::Sphaira, Route::SphairaLoose })
        {
            const bool tile = route != Route::Menu;
            Check(handover::RestartWanted(Setting::Auto, route) == tile, std::string("auto restarts on ") + handover::RouteName(route) + " only if it is a tile");
            Check(handover::RestartWanted(Setting::Restart, route), std::string("restart forces it on ") + handover::RouteName(route));
            Check(!handover::RestartWanted(Setting::Off, route), std::string("off never restarts on ") + handover::RouteName(route));
        }

        // The tile's id is switch/TILE_ID's, when that branch is in the tree.
        std::ifstream file(std::string(AW_SWITCH_DIR) + "/TILE_ID");
        std::string id;
        if (file && std::getline(file, id))
        {
            while (!id.empty() && (id.back() == '\r' || id.back() == ' ')) id.pop_back();
            Check(id == Hex(handover::kTileId), "switch/TILE_ID (" + id + ") is the id this header knows (" + Hex(handover::kTileId) + ")");
        }
        else
            Check(true, "switch/TILE_ID is not in this tree");
        Check(handover::kTileId == 0x0541574E58000000ull, "the tile id is 05 and 'AWNX'");
    }

    // ---- what Start writes, and what each side says -----------------------------------------------
    void TheLines()
    {
        using handover::Route;
        using handover::Setting;
        // A start the player made.
        constexpr uint64_t kPid = 0x93;
        handover::Lines lines = handover::StartLines(Route::Sphaira, Setting::Auto, kPid, nullptr, -1);
        Check(lines.handover == "restart" && lines.route == "sphaira" && lines.pid == "147" && lines.count.empty() && lines.ms.empty(),
              "a player's start on a tile: the program may restart, the process written down, no count, no age");
        lines = handover::StartLines(Route::Menu, Setting::Auto, kPid, nullptr, -1);
        Check(lines.handover.empty() && lines.route == "menu", "on the Homebrew Menu: no restart (an empty value is no line)");
        lines = handover::StartLines(Route::Menu, Setting::Restart, kPid, nullptr, -1);
        Check(lines.handover == "restart" && lines.route == "menu", "forced: restart, the route still what was read");
        lines = handover::StartLines(Route::Tile, Setting::Off, kPid, nullptr, -1);
        Check(lines.handover.empty() && lines.route == "tile", "off: no restart on a tile");
        Check(handover::StartLines(Route::Tile, Setting::Auto, 0, nullptr, -1).pid.empty(), "no process id read: no line");

        const handover::Note note = GoNote(0, 2);
        lines = handover::StartLines(Route::Tile, Setting::Auto, kPid, &note, 4200);
        Check(lines.handover == "restart" && lines.count == "2" && lines.ms == "4200", "carried on from the second hand-over, 4.2 s after it asked");
        lines = handover::StartLines(Route::Tile, Setting::Auto, kPid, &note, -1);
        Check(lines.count == "2" && lines.ms.empty(), "no age, no line");
        handover::Note plain;
        plain.xex = "default.xex";
        lines = handover::StartLines(Route::Tile, Setting::Auto, kPid, &plain, -1);
        Check(lines.count.empty() && lines.ms.empty(), "a note without `go` carries nothing");

        // The program's own look at the launcher's word before it asks the system to restart.
        const uint64_t forwarder = 0x05F205343DE2B000ull, retail = 0x0100000000010000ull;
        Check(handover::MayRestart("restart", "sphaira", 147, 147, forwarder), "a sphaira tile, the launcher's process, a forwarder's id");
        Check(handover::MayRestart("restart", "sphaira-loose", 147, 147, forwarder), "a loosely known sphaira tile");
        Check(handover::MayRestart("restart", "tile", 147, 147, handover::kTileId), "the nx-home-tile, its own id");
        Check(!handover::MayRestart("restart", "tile", 147, 147, forwarder), "the tile's route in some other id: not trusted");
        Check(!handover::MayRestart("restart", "sphaira", 147, 147, retail), "a stale word from a tile's run, read under the Homebrew Menu: a retail id never restarts");
        Check(!handover::MayRestart("restart", "tile", 147, 147, retail), "nor does the tile's");
        Check(!handover::MayRestart("restart", "sphaira", 147, 148, forwarder), "another process wrote it: not trusted");
        Check(!handover::MayRestart("restart", "sphaira", 0, 0, forwarder), "no process written: not trusted");
        Check(!handover::MayRestart("", "sphaira", 147, 147, forwarder) && !handover::MayRestart("off", "sphaira", 147, 147, forwarder),
              "no `restart`, no restart");
        Check(handover::MayRestart("restart", "menu", 147, 147, retail), "the player's own AWNX_HANDOVER=restart on the Homebrew Menu: theirs to say");
        Check(!handover::MayRestart("restart", "menu", 147, 99, retail), "but only for the launcher's own process");

        const handover::Words tile = handover::Dialog("default_mp.xex", false, Route::Sphaira, false);
        const handover::Words menu = handover::Dialog("default_mp.xex", false, Route::Menu, false);
        Check(tile.title == "Advanced Warfare closes to start its multiplayer." && menu.title == tile.title, "the title of the dialog");
        Check(menu.details.find("Homebrew Menu again (hold R") != std::string::npos && menu.details.find("HOME") == std::string::npos,
              "the Homebrew Menu's dialog says hold R");
        Check(tile.details.find("from its tile on the HOME menu again") != std::string::npos && tile.details.find("hold R") == std::string::npos,
              "a tile's says the tile, not R");
        Check(tile.details.find("carries on in multiplayer.") != std::string::npos, "and where it carries on");
        Check(handover::Dialog("default.xex", false, Route::Tile, false).details.find("in the campaign.") != std::string::npos, "the campaign's");
        const handover::Words same = handover::Dialog("default_mp.xex", true, Route::Menu, false);
        Check(same.title == "Advanced Warfare has to start again." && same.details.find("where it left off.") != std::string::npos, "the title asking for itself");
        Check(tile.details.find("would not restart") == std::string::npos, "no complaint when nothing was refused");
        Check(handover::Dialog("default_mp.xex", false, Route::Tile, true).details.find("The console would not restart it by itself.") != std::string::npos,
              "a refused restart says so");
        const handover::Words missing = handover::MissingDialog("default_mp.xex", "awmp.nro (or awmp17.nro)");
        Check(missing.title == "Advanced Warfare cannot start its multiplayer." && missing.details.find("awmp.nro (or awmp17.nro) is missing") != std::string::npos,
              "a missing program is named");
        Check(handover::MissingDialog("default.xex", "aw.nro").title == "Advanced Warfare cannot start its campaign.", "and the campaign's");
    }

    // ---- the two sides, in turn ---------------------------------------------------------------------
    // What the program's side does with the environment the launcher gave it,
    // and the launcher's with the note: the same functions the two files call,
    // in the order they call them.
    // What the program's side writes, with the count it was started with and
    // how long it ran.

    std::string Asks(uint32_t startedWithCount, double ranSeconds, uint64_t tick, const char* xex)
    {
        handover::Note note;
        note.xex = xex;
        note.go = true;
        note.tick = tick;
        note.count = handover::NextCount(startedWithCount, ranSeconds);
        return handover::Write(note);
    }

    void TheSequences()
    {
        using handover::Entry;
        using handover::Route;
        using handover::Setting;
        uint64_t clock = Ticks(500.0);

        // The owner's case: the campaign, a few minutes in, then Multiplayer, then Campaign again.
        std::string file = Asks(0, 240.0, clock, "default_mp.xex");
        clock += Ticks(6.0);      // the restart, the loader, the launcher: 6 s
        handover::Note note;
        Check(handover::Read(file, note) && note.xex == "default_mp.xex" && note.count == 1, "the campaign asks for multiplayer: " + file);
        Entry entry = handover::Enter(note, clock, kHz);
        Check(entry == Entry::Direct, "the launcher goes straight on");
        handover::Lines lines = handover::StartLines(Route::Sphaira, Setting::Auto, 147, &note, handover::AgeMilliseconds(note, clock, kHz));
        Check(lines.count == "1" && lines.ms == "6000" && lines.handover == "restart", "and tells the multiplayer it is the first, 6000 ms on");
        const uint32_t fromEnv1 = uint32_t(std::stoul(lines.count));

        clock += Ticks(95.0);     // a minute and a half in multiplayer, with its start-up
        file = Asks(fromEnv1, 95.0, clock, "default.xex");
        clock += Ticks(5.0);
        Check(handover::Read(file, note) && note.xex == "default.xex" && note.count == 1, "back to the campaign: the count started again: " + file);
        Check(handover::Enter(note, clock, kHz) == Entry::Direct, "straight on again");

        // An error that asks again and again soon after the start.
        uint32_t env = 0;
        int direct = 0;
        bool held = false;
        for (int round = 0; round < 10 && !held; round++)
        {
            file = Asks(env, 8.0, clock, "default_mp.xex");
            clock += Ticks(5.0);
            handover::Read(file, note);
            const Entry e = handover::Enter(note, clock, kHz);
            if (e == Entry::Hold) held = true;
            else
            {
                direct++;
                env = uint32_t(std::stoul(handover::StartLines(Route::Tile, Setting::Auto, 147, &note, 5000).count));
            }
        }
        Check(held && direct == int(handover::kMostQuick), "a loop is let go on " + std::to_string(direct) + " times and then waits (" + std::to_string(handover::kMostQuick) + ")");
        // The player presses A: the count goes on from the note's, so the next quick ask waits again...
        env = uint32_t(std::stoul(handover::StartLines(Route::Tile, Setting::Auto, 147, &note, 5000).count));
        file = Asks(env, 9.0, clock, "default_mp.xex");
        handover::Read(file, note);
        Check(handover::Enter(note, clock + Ticks(5.0), kHz) == Entry::Hold, "the fifth quick ask waits as well");
        // ...until it has run as long as a person would play.
        file = Asks(env, 75.0, clock, "default_mp.xex");
        handover::Read(file, note);
        Check(note.count == 1 && handover::Enter(note, clock + Ticks(5.0), kHz) == Entry::Direct, "a program that ran 75 s is no loop");

        // The Homebrew Menu's route: the same note, found by a player who took 20 s to hold R and choose.
        file = Asks(0, 180.0, clock, "default_mp.xex");
        handover::Read(file, note);
        Check(handover::Enter(note, clock + Ticks(20.0), kHz) == Entry::Direct, "reopened from the Homebrew Menu 20 s on: no countdown to wait out either");
        Check(handover::Enter(note, clock + Ticks(75.0), kHz) == Entry::Manual, "reopened after 75 s: the countdown, which B cancels");
        lines = handover::StartLines(Route::Menu, Setting::Auto, 147, &note, 20000);
        Check(lines.handover.empty(), "and its program does not ask the system to restart");
    }
}

int main()
{
    TheMultiplayerProgram();
    TheLoaderArguments();
    TheNote();
    TheEntry();
    TheRoute();
    TheLines();
    TheSequences();
    std::printf("handover: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
