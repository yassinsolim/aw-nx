// The one entry the homebrew menu has for Advanced Warfare. The campaign and
// the two multiplayer builds are programs of their own in sdmc:/aw-nx/bin/,
// and a running one cannot chain into another (runtime/switch/handover.h),
// so this one starts them: the player's choices go into .env, which the
// runtime reads at its start, and hbloader is told which program to load once
// this one returns. A title that asked for the other left next.txt; the
// launcher carries on with it, at once when the program has only just ended
// (on a HOME tile the system restarts the application, and this is what
// starts), after a countdown when it ended some time ago. The Android app's
// start screen and settings, on the libnx console.
#include "content.h"
#include "disc.h"
#include "report.h"
#include "../../runtime/switch/home.h"
#include "../../runtime/switch/applet_end.h"
#include "../../runtime/switch/handover.h"
#include "third_party/qrcodegen/qrcodegen.h"

#include <dirent.h>
#include <strings.h>
#include <switch.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <string_view>

// libnx keeps the arguments the loader gave: argv[0] is the NRO's path.
extern "C" int __system_argc;
extern "C" char** __system_argv;

#ifndef AW_NX_VERSION
#define AW_NX_VERSION "0"
#endif

namespace
{
    const char* EnvFile() { return home::At(".env"); }
    const char* NextFile() { return home::At("next.txt"); }
    const char* LaunchDataFile() { return home::At("launchdata.bin"); }
    const char* GameFolder() { return home::At("game"); }
    const char* DlcFolder() { return home::At("dlc"); }
    constexpr const char* kDefaultRelay = "mw3.yassin.app:3074";
    const char* Folder() { return home::At(""); }
    const char* LogFile() { return home::At("aw.log"); }
    const char* PreviousLogFile() { return home::At("aw-previous.log"); }
    const char* UploadFolder() { return home::At("upload"); }
    constexpr const char* kIssuesUrl = "https://github.com/yassinsolim/aw-nx/issues";
    constexpr const char* kDiscordUrl = "https://yassin.app/discord";
    // The launcher's own lines in .env; the runtime reads only MW2_ ones, and
    // these become them at a start.
    constexpr const char* kMultiplayerKey = "AWNX_MULTIPLAYER";
    constexpr const char* kFovKey = "AWNX_FOV";
    constexpr const char* kLogKey = "AWNX_LOG";
    constexpr const char* kHandoverKey = "AWNX_HANDOVER";
    // Started from the album, homebrew has about 0.4 GB; the game needs a
    // game's memory, 3.2 GB.
    constexpr u64 kLeastMemory = 1536ull << 20;
    constexpr int kWidth = 80;
    constexpr u64 kContinueSeconds = 3;

    using handover::Program;

    // In the folder's bin; failing that, in the other folder's (home.h).
    const char* PathOf(Program program) { return home::ProgramPath(handover::NroName(program)); }

    bool IsFile(const char* path)
    {
        struct stat st{};
        return stat(path, &st) == 0 && S_ISREG(st.st_mode);
    }

    // The first 8 bytes of a SHA-256, as sphaira's `hash_data[0]` has them
    // (handover.h).
    uint64_t FirstWord(std::string_view text)
    {
        u64 digest[4] = {};
        sha256CalculateHash(digest, text.data(), text.size());
        return digest[0];
    }

    // Where this launcher was started from, which decides whether a program
    // may ask the system to restart the application for the launcher to carry
    // on (handover.h): the nx-home-tile's id, or a forwarder sphaira made for
    // this launcher's own path, or neither (the Homebrew Menu opened by
    // holding R is another title's process, which a restart would start in
    // place of the game). `note` says what was read, for the log.
    handover::Route DetectRoute(std::string& note)
    {
#if defined(__SWITCH2__)
        note = "the Switch 2 build starts its programs through its own loader";
        return handover::Route::Menu;
#else
        u64 program = 0;
        if (R_FAILED(svcGetInfo(&program, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0)))
        {
            note = "the program id could not be read";
            return handover::Route::Menu;
        }
        const char* argv0 = __system_argc > 0 && __system_argv && __system_argv[0] ? __system_argv[0] : "";
        const char* info = envGetLoaderInfo();
        const std::string loader = info ? std::string(info, strnlen(info, size_t(envGetLoaderInfoSize()))) : std::string();
        const handover::Route route = handover::Detect(program, loader, argv0, &FirstWord);
        char text[400];
        std::snprintf(text, sizeof text, "program %016llX, loader %.40s, argv[0] %.200s",
                      static_cast<unsigned long long>(program), loader.c_str(), argv0);
        note = text;
        return route;
#endif
    }

    bool CopyFile(const std::string& from, const std::string& to)
    {
        FILE* in = std::fopen(from.c_str(), "rb");
        if (!in) return false;
        FILE* out = std::fopen(to.c_str(), "wb");
        bool ok = out != nullptr;
        static char buffer[1 << 16];
        while (ok)
        {
            const size_t got = std::fread(buffer, 1, sizeof buffer, in);
            if (got == 0) break;
            ok = std::fwrite(buffer, 1, got, out) == got;
        }
        ok = !std::ferror(in) && ok;
        std::fclose(in);
        if (out) ok = std::fclose(out) == 0 && ok;
        if (!ok) std::remove(to.c_str());
        return ok;
    }

    // The disc images the player put in sdmc:/aw-nx.
    std::vector<std::string> DiscImages()
    {
        std::vector<std::string> images;
        if (DIR* dir = opendir(Folder()))
        {
            while (dirent* entry = readdir(dir))
            {
                const size_t length = std::strlen(entry->d_name);
                if (length > 4 && strcasecmp(entry->d_name + length - 4, ".iso") == 0)
                    images.push_back(std::string(Folder()) + "/" + entry->d_name);
            }
            closedir(dir);
        }
        std::sort(images.begin(), images.end());
        return images;
    }

    // Exo Zombies is the updated multiplayer started in its zombies mode: the
    // launch data the campaign's menu would leave, 0x3F8 bytes, the first
    // word 11 and the mode, 5, at 0x3D8 (Dlc.kt's zombiesLaunchData).
    std::vector<uint8_t> ZombiesLaunchData()
    {
        std::vector<uint8_t> data(0x3F8, 0);
        data[3] = 0x0B;
        data[0x3D8 + 3] = 0x05;
        return data;
    }

    // .env: one NAME=value a line. Lines the launcher does not manage stay as
    // they are, in their order; an empty value is no line at all, which is
    // how the runtime reads one (env::Text).
    struct Env
    {
        std::vector<std::string> lines;

        void Load()
        {
            lines.clear();
            FILE* file = std::fopen(EnvFile(), "r");
            if (!file) return;
            char buffer[1024];
            while (std::fgets(buffer, sizeof buffer, file))
            {
                std::string line = buffer;
                while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
                lines.push_back(line);
            }
            std::fclose(file);
        }

        int Find(const char* key) const
        {
            const size_t length = std::strlen(key);
            for (size_t i = 0; i < lines.size(); i++)
                if (lines[i].size() > length && lines[i].compare(0, length, key) == 0 && lines[i][length] == '=')
                    return int(i);
            return -1;
        }

        bool Has(const char* key) const { return Find(key) >= 0; }

        std::string Get(const char* key, const std::string& fallback) const
        {
            const int at = Find(key);
            return at < 0 ? fallback : lines[size_t(at)].substr(std::strlen(key) + 1);
        }

        void Set(const char* key, const std::string& value)
        {
            const int at = Find(key);
            if (value.empty())
            {
                if (at >= 0) lines.erase(lines.begin() + at);
                return;
            }
            const std::string line = std::string(key) + "=" + value;
            if (at >= 0) lines[size_t(at)] = line;
            else lines.push_back(line);
        }

        bool Save() const
        {
            mkdir(Folder(), 0777);
            FILE* file = std::fopen(EnvFile(), "w");
            if (!file) return false;
            for (const std::string& line : lines) std::fprintf(file, "%s\n", line.c_str());
            return std::fclose(file) == 0;
        }
    };

    struct Choice
    {
        std::string value, label;
    };

    struct Setting
    {
        const char* key;
        const char* label;
        const char* help;
        std::vector<Choice> choices;    // none: text, from the keyboard
        std::string fallback;           // its value while .env has no line
        int longest = 0;
        bool secret = false;
    };

    // Printable ASCII, as a gamertag is; at most `longest` characters.
    std::string Plain(const std::string& text, size_t longest)
    {
        std::string out;
        for (const char c : text)
            if (c >= 0x20 && c < 0x7F && out.size() < longest) out += c;
        while (!out.empty() && out.back() == ' ') out.pop_back();
        while (!out.empty() && out.front() == ' ') out.erase(out.begin());
        return out;
    }

    // The name the Android app would take from the device: the console's
    // user who started the game, else the console's own nickname.
    std::string Nickname()
    {
        std::string name;
        if (R_SUCCEEDED(accountInitialize(AccountServiceType_Application)))
        {
            AccountUid user{};
            if (R_FAILED(accountGetPreselectedUser(&user)) || !accountUidIsValid(&user))
                accountGetLastOpenedUser(&user);
            AccountProfile profile;
            if (accountUidIsValid(&user) && R_SUCCEEDED(accountGetProfile(&profile, user)))
            {
                AccountProfileBase base{};
                if (R_SUCCEEDED(accountProfileGet(&profile, nullptr, &base))) name = Plain(base.nickname, 15);
                accountProfileClose(&profile);
            }
            accountExit();
        }
        if (name.empty() && R_SUCCEEDED(setsysInitialize()))
        {
            SetSysDeviceNickName nickname{};
            if (R_SUCCEEDED(setsysGetDeviceNickname(&nickname))) name = Plain(nickname.nickname, 15);
            setsysExit();
        }
        return name.empty() ? "Player" : name;
    }

    bool Keyboard(const char* title, const std::string& initial, int longest, std::string& out)
    {
        SwkbdConfig keyboard;
        if (R_FAILED(swkbdCreate(&keyboard, 0))) return false;
        swkbdConfigMakePresetDefault(&keyboard);
        swkbdConfigSetHeaderText(&keyboard, title);
        swkbdConfigSetGuideText(&keyboard, title);
        swkbdConfigSetInitialText(&keyboard, initial.c_str());
        swkbdConfigSetStringLenMax(&keyboard, u32(longest));
        char text[256] = {};
        const Result rc = swkbdShow(&keyboard, text, sizeof text);
        swkbdClose(&keyboard);
        if (R_FAILED(rc)) return false;
        out = text;
        return true;
    }

    // ---- the screen: libnx's console, 80 columns by 45 rows ------------------
    constexpr const char* kTitle = "\x1b[1;37m";
    constexpr const char* kAccent = "\x1b[1;36m";
    constexpr const char* kNormal = "\x1b[0;37m";
    constexpr const char* kDim = "\x1b[2;37m";
    constexpr const char* kGood = "\x1b[1;32m";
    constexpr const char* kBad = "\x1b[1;31m";
    constexpr const char* kWarn = "\x1b[1;33m";
    constexpr const char* kSelected = "\x1b[0;30;47m";

    void Print(int row, int column, const char* style, const std::string& text)
    {
        std::printf("\x1b[%d;%dH%s%s\x1b[0m", row, column, style, text.c_str());
    }

    // `text` wrapped at `width` from `column`; the rows it took.
    int Wrapped(int row, int column, int width, const char* style, const std::string& written)
    {
        // The texts name sdmc:/aw-nx; the folder in use is put in its place.
        const std::string text = home::Text(written);
        int used = 0;
        size_t at = 0;
        while (at < text.size())
        {
            size_t end = std::min(text.size(), at + size_t(width));
            if (end < text.size())
            {
                const size_t space = text.rfind(' ', end);
                if (space != std::string::npos && space > at) end = space;
            }
            Print(row + used++, column, style, text.substr(at, end - at));
            at = end;
            while (at < text.size() && text[at] == ' ') at++;
        }
        return used;
    }

    class Launcher
    {
    public:
        explicit Launcher(PadState& pad) : pad(pad) {}

        void Load()
        {
            env.Load();
            found = content::Scan(GameFolder(), DlcFolder());
            console = report::Read();
            nickname = Nickname();
            MakeSettings();
            route = DetectRoute(routeNote);
            svcGetProcessId(&processId, CUR_PROCESS_HANDLE);
            handoverSetting = handover::ParseSetting(env.Get(kHandoverKey, "auto"));
            if (FILE* file = std::fopen(NextFile(), "r"))
            {
                char text[160] = {};
                const size_t got = std::fread(text, 1, sizeof text - 1, file);
                std::fclose(file);
                if (handover::Read(std::string_view(text, got), note))
                {
                    pending = note.xex == handover::kMultiplayerXex ? MultiplayerProgram() : Program::Campaign;
                    continuing = true;
                    const u64 now = armGetSystemTick(), frequency = armGetSystemTickFreq();
                    entry = handover::Enter(note, now, frequency);
                    noteAge = handover::AgeMilliseconds(note, now, frequency);
                    deadline = now + armNsToTicks(kContinueSeconds * 1000000000ull);
                }
                else std::remove(NextFile());
            }
            dirty = true;
        }

        // One frame of input; true once the launcher is to return, with or
        // without a program for hbloader to load.
        bool Step(u64 down)
        {
            if (continuing) StepContinue(down);
            else if (screen == Screen::Settings) StepSettings(down);
            else if (screen == Screen::Tools) StepTools(down);
            else if (screen == Screen::Report) StepReport(down);
            else StepHome(down);
            if (dirty)
            {
                dirty = false;
                std::printf("\x1b[2J");
                if (continuing) DrawContinue();
                else if (screen == Screen::Settings) DrawSettings();
                else if (screen == Screen::Tools) DrawTools();
                else if (screen == Screen::Report) DrawReport();
                else DrawHome();
            }
            return leaving;
        }

        // Where the launcher was started from, and whether a program is set
        // for hbloader to load next (as opposed to quitting).
        handover::Route StartedFrom() const { return route; }
        bool HandedOver() const { return handedOver; }

    private:
        enum class Screen { Home, Settings, Tools, Report };
        enum class Action { Campaign, Multiplayer, Zombies, Bots, Settings, Tools, Quit, Install, Upload, Report, Back };
        struct Entry
        {
            Action action;
            std::string label, value, detail;
        };

        PadState& pad;
        Env env;
        content::Found found;
        report::Console console;
        std::string nickname;
        std::vector<Setting> settings;
        std::vector<std::string> images;
        size_t home = 0, setting = 0, tool = 0;
        Screen screen = Screen::Home;
        bool discordCode = false;
        bool continuing = false;
        Program pending = Program::Campaign;
        u64 deadline = 0, shownSeconds = ~0ull;
        u64 processId = 0;                          // the process this launcher, and the program it starts, run in
        handover::Route route = handover::Route::Menu;
        std::string routeNote;                      // what the route was read from
        handover::Setting handoverSetting = handover::Setting::Auto;
        handover::Note note;                        // next.txt, when a program left one
        handover::Entry entry = handover::Entry::Manual;
        int64_t noteAge = -1;                       // how long ago it was left, in ms, when it says
        bool handedOver = false;
        std::string status;
        const char* statusStyle = kWarn;
        bool dirty = true;
        bool leaving = false;

        void MakeSettings()
        {
            std::vector<Choice> bots{ { "0", "None" } };
            for (int n = 1; n <= 11; n++) bots.push_back({ std::to_string(n), std::to_string(n) });
            settings = {
                { "MW2_NAME", "Player name",
                  "The name other players see, and your profile's. Up to 15 letters; the console's user name until "
                  "you change it.",
                  {}, nickname, 15 },
                { "MW2_NETWORK", "Play with",
                  "Online and LAN both show other players' games in the game's System Link menu: host one there, or "
                  "join one from its list. Online plays with everyone on the relay server, the Android and PC ports' "
                  "players too.",
                  { { "server", "Online: everyone on the relay server" },
                    { "lan", "LAN: this network only" },
                    { "none", "Off: no network" } },
                  "server" },
                { "MW2_SERVER", "Relay server",
                  "The server Online plays through: host or host:port (port 3074 when none is given). No password "
                  "is needed for mw3.yassin.app.",
                  {}, kDefaultRelay, 63 },
                { "MW2_SERVER_PASSWORD", "Relay password", "Only for a relay server that asks for one.",
                  {}, "", 63, true },
                { "MW2_LIVE", "Xbox LIVE sign-in",
                  "Signed in, multiplayer's Xbox LIVE menu finds playlists and other players' games on the relay. "
                  "Automatic signs in when playing Online.",
                  { { "", "Automatic" }, { "1", "Always" }, { "0", "Never" } }, "" },
                { "MW2_LAN_ACCEPT", "Accept invitations",
                  "A host's invitation to his lobby joins it without asking first.",
                  { { "", "Ask" }, { "1", "Join at once" } }, "" },
                { "MW2_UNLOCK_ALL", "Unlock everything",
                  "Multiplayer's weapons, attachments, exo abilities and the rest unlocked from the start.",
                  { { "1", "On" }, { "0", "Off" } }, "1" },
                { "MW2_BOTS", "Bots",
                  "Computer players for the matches this console hosts: System Link, Create Game, or a private "
                  "match. They do nothing in a match somebody else hosts.",
                  bots, "0" },
                { "MW2_BOT_SKILL", "Bot difficulty", "How well the bots play.",
                  { { "0", "Recruit" }, { "1", "Regular" }, { "2", "Hardened" }, { "3", "Veteran" } }, "1" },
                { "MW2_BOT_TEAMS", "Bot teams", "Where the bots play in a team game.",
                  { { "", "On both teams" }, { "against", "All bots against the players" } }, "" },
                { kMultiplayerKey, "Multiplayer version",
                  "Title update 17 plays the map packs and Exo Zombies, and needs the update and all six "
                  "Compatibility Packs in sdmc:/aw-nx/dlc. Players on the other version cannot join your games.",
                  { { "auto", "Automatic" }, { "update", "Title update 17" }, { "disc", "The disc's" } }, "auto" },
                { kFovKey, "Field of view",
                  "Multiplayer and Exo Zombies: a wider view shows more at the sides, and costs a few frames a "
                  "second. The campaign keeps the console's.",
                  { { "", "65 (the console's)" }, { "75", "75" }, { "80", "80" }, { "90", "90" }, { "100", "100" },
                    { "110", "110" }, { "120", "120" } },
                  "" },
#if defined(__SWITCH2__)
                // The game's Switch layout (runtime/console.cpp's ButtonLayout):
                // its bindings with A and B, and X and Y, swapped; not the menus.
                { "MW2_BUTTONS", "Button layout",
                  "Switch: in play, the layout chosen in the game's options with A and B, and X and Y, swapped: "
                  "B jumps where the Xbox's A is. The menus keep A to confirm and B to go back. Default: the "
                  "game's layout as it is.",
                  { { "", "Switch" }, { "letters", "Default" } }, "" },
#else
                { "MW2_BUTTONS", "Buttons",
                  "Switch letters: the button a prompt names is the one with that letter, A to confirm and B to go "
                  "back. Xbox positions: the button where the Xbox's is, B to confirm.",
                  { { "", "Switch letters" }, { "positions", "Xbox positions" } }, "" },
#endif
                { "MW2_FPS_LIMIT", "Frame rate limit",
                  "30 is steadier where a level is too much for the console at 60.",
                  { { "60", "60 frames a second" }, { "30", "30 frames a second" } }, "60" },
                { "MW2_SHOW_FPS", "Frame rate counter",
                  "The frames shown in the last second, the longest of them and a graph of the last hundred, at "
                  "the top left of the screen: what a performance report needs.",
                  { { "", "Off" }, { "1", "On" } }, "" },
#if !defined(__SWITCH2__)
                // The Switch 2 has a fixed resolution, no dynamic one, and keeps
                // the system's clocks (runtime/switch/system_switch.cpp): neither
                // setting is its.
                { "MW2_ADAPTIVE", "Graphics",
                  "Adaptive draws the scene a little smaller and leaves shadows out while the console is behind, "
                  "and distant models simpler, nearer 60 frames a second. Full quality keeps every pixel, shadow "
                  "and mesh, at 40 to 45 in a match.",
                  { { "", "Adaptive" }, { "0", "Full quality" } }, "" },
                { "MW2_CLOCKS", "Clocks",
                  "Console's own (the default): the game changes no clock. The CPU stays at 1020 MHz, the graphics "
                  "chip and memory at the console's own rates in the hand or docked, and sys-clk or Horizon-OC keep "
                  "what they set. Nintendo's highest: CPU 1785, graphics 921.6, memory 1600 MHz, more frames for "
                  "more heat and battery. Overclock: 1963.5 and 1075.2 MHz with Horizon-OC (V2, Lite, OLED; keep its "
                  "RAM overclock off, which crashed the game), Nintendo's highest without it. The console's own "
                  "come back when the game closes.",
                  { { "", "Console's own" }, { "max", "Nintendo's highest" }, { "oc", "Overclock (Horizon-OC)" } },
                  "" },
#else
                // The Switch 2's fixed resolution and its edge smoothing
                // (runtime/switch/system_switch.cpp, gpu/vulkan/sharpen.cpp).
                { "MW2_SCALE", "Resolution",
                  "720p draws the game at the console's own size. 1080p draws it at 2560x1440 and shows it at "
                  "1920x1080: sharper, and the graphics chip has more to do.",
                  { { "", "720p" }, { "2", "1080p" } }, "" },
                { "MW2_FXAA", "Anti-aliasing",
                  "FXAA smooths the jagged edges the game draws, for a fraction of a millisecond a frame, and "
                  "softens the picture a little.",
                  { { "", "Off" }, { "1", "FXAA" } }, "" },
#endif
                { kLogKey, "Log",
                  "What the game does, in sdmc:/aw-nx/aw.log, with the run before kept as aw-previous.log: what a "
                  "bug report needs (Help and tools, Report a problem).",
                  { { "", "On" }, { "0", "Off" } }, "" },
            };
        }

        Setting* Find(const char* key)
        {
            for (Setting& s : settings)
                if (std::strcmp(s.key, key) == 0) return &s;
            return nullptr;
        }

        std::string Value(const Setting& s) const { return env.Get(s.key, s.fallback); }

        std::string Shown(const Setting& s) const
        {
            const std::string value = Value(s);
            if (s.choices.empty()) return s.secret ? (value.empty() ? "(none)" : "********") : value;
            for (const Choice& c : s.choices)
                if (c.value == value) return c.label;
            return value;
        }

        void Change(Setting& s, int step)
        {
            if (s.choices.empty())
            {
                std::string text;
                if (!Keyboard(s.label, Value(s), s.longest, text)) return;
                text = Plain(text, size_t(s.longest));
                if (std::strcmp(s.key, "MW2_NAME") == 0 && text.empty()) return;
                if (std::strcmp(s.key, "MW2_SERVER") == 0 && text.empty()) text = kDefaultRelay;
                env.Set(s.key, text);
            }
            else
            {
                const std::string value = Value(s);
                int at = 0;
                for (size_t i = 0; i < s.choices.size(); i++)
                    if (s.choices[i].value == value) at = int(i);
                const int count = int(s.choices.size());
                at = ((at + step) % count + count) % count;
                const std::string& chosen = s.choices[size_t(at)].value;
                // The fallback is what no line means; for a choice with a
                // value of its own the line is written all the same.
                if (chosen.empty()) env.Set(s.key, "");
                else env.Set(s.key, chosen);
            }
            if (!env.Save()) Say(kBad, "sdmc:/aw-nx/.env could not be written.");
            dirty = true;
        }

        Program MultiplayerProgram() const
        {
            const bool ready = found.UpdateReady();
            return handover::ChooseMultiplayer(handover::ParseVersion(env.Get(kMultiplayerKey, "auto")), ready,
                                               ready && IsFile(PathOf(Program::Updated)));
        }

        void Say(const char* style, const std::string& text)
        {
            status = text;
            statusStyle = style;
            dirty = true;
        }

        // Every MW2_ setting a line in .env, the Android app's defaults where
        // the player chose nothing, then hbloader is told what to load.
        bool Start(Program program, const std::vector<uint8_t>* launchData)
        {
            const char* path = PathOf(program);
            const bool campaign = program == Program::Campaign;
            if (campaign ? !found.campaign : !found.multiplayer)
            {
                Say(kBad, std::string(GameFolder()) + (campaign ? "/default.xex" : "/default_mp.xex") +
                              " is missing: copy the disc's files to " + GameFolder() + ".");
                return false;
            }
            if (!IsFile(path))
            {
                Say(kBad, std::string(path) + " is missing: build the programs (switch/setup.sh on a PC, or "
                                              "aw-nx-builder online) and copy them to sdmc:/aw-nx/bin.");
                return false;
            }
            if (!handover::FitsLoader(path))
            {
                Say(kBad, std::string(path) + " is too long a path for the loader to take.");
                return false;
            }
            if (!envHasNextLoad())
            {
                Say(kBad, "This loader cannot start another program; start it from the Homebrew Menu.");
                return false;
            }
            if (!console.application || console.memory < kLeastMemory)
            {
                Say(kBad, "Too little memory: the Homebrew Menu was opened from the album. Quit, then hold R while "
                          "starting any game and choose Advanced Warfare in the Homebrew Menu it opens.");
                return false;
            }
            for (const Setting& s : settings)
                if (std::strncmp(s.key, "MW2_", 4) == 0 && !s.fallback.empty() && !env.Has(s.key))
                    env.Set(s.key, s.fallback);
            env.Set("MW2_FOV", campaign ? "" : env.Get(kFovKey, ""));
            if (env.Get(kLogKey, "") != "0")
            {
                // A title the other started carries on in its log.
                if (!continuing)
                {
                    std::remove(PreviousLogFile());
                    std::rename(LogFile(), PreviousLogFile());
                }
                env.Set("MW2_LOG_FILE", LogFile());
                env.Set("MW2_LOG_APPEND", continuing ? "1" : "");
                env.Set("MW2_REPORT", "1");
            }
            else
            {
                env.Set("MW2_LOG_FILE", "");
                env.Set("MW2_LOG_APPEND", "");
                env.Set("MW2_REPORT", "");
            }
            // What the program may do when the title asks for the other
            // executable, and the route and the note it carried on from (the
            // runtime logs them, and report.txt has them with the rest).
            const handover::Lines lines = handover::StartLines(route, handoverSetting, processId,
                                                               continuing && entry != handover::Entry::Manual ? &note : nullptr,
                                                               noteAge);
            env.Set("MW2_HANDOVER", lines.handover);
            env.Set("MW2_ROUTE", lines.route);
            env.Set("MW2_ROUTE_NOTE", routeNote);
            env.Set("MW2_LAUNCHER_PID", lines.pid);
            env.Set("MW2_HANDOVER_COUNT", lines.count);
            env.Set("MW2_HANDOVER_MS", lines.ms);
            env.Save();
            if (launchData)
            {
                if (FILE* file = std::fopen(LaunchDataFile(), "wb"))
                {
                    std::fwrite(launchData->data(), 1, launchData->size(), file);
                    std::fclose(file);
                }
            }
            else if (!continuing) std::remove(LaunchDataFile());
            std::remove(NextFile());
            const std::string argv = handover::NextLoadArgv(path);
            if (R_FAILED(envSetNextLoad(path, argv.c_str())))
            {
                Say(kBad, "hbloader would not take the next program.");
                return false;
            }
            handedOver = leaving = true;
            return true;
        }

        std::vector<Entry> Entries() const
        {
            std::vector<Entry> entries;
            entries.push_back({ Action::Campaign, "CAMPAIGN", found.campaign ? "" : "MISSING",
                                "The story. Your progress and settings are kept in sdmc:/aw-nx." });
            const Program mp = MultiplayerProgram();
            entries.push_back({ Action::Multiplayer, "MULTIPLAYER",
                                !found.multiplayer ? "MISSING"
                                : mp == Program::Updated ? "TITLE UPDATE 17" : "DISC",
                                mp == Program::Updated
                                    ? "Multiplayer with title update 17: the map packs, on the relay, on the local "
                                      "network, or with bots. Exo Survival is in its menu."
                                    : "Multiplayer as on the disc: on the relay, on the local network, or with bots. "
                                      "Exo Survival is in its menu. Map packs need title update 17 and all six "
                                      "Compatibility Packs." });
            if (mp == Program::Updated)
                entries.push_back({ Action::Zombies, "EXO ZOMBIES", "",
                                    "Exo Zombies, from your own map packs: the multiplayer with the title update, "
                                    "started in its zombies mode. Xbox LIVE or System Link, as in multiplayer." });
            const int bots = std::atoi(env.Get("MW2_BOTS", "0").c_str());
            std::string skill = "Regular";
            for (const Setting& s : settings)
                if (std::strcmp(s.key, "MW2_BOT_SKILL") == 0) skill = Shown(s);
            entries.push_back({ Action::Bots, "BOTS",
                                bots ? std::to_string(bots) + " - " + skill : "OFF",
                                "Left and right: how many computer players join the matches this console hosts "
                                "(System Link, Create Game, a private match). Difficulty and teams are in Settings." });
            entries.push_back({ Action::Settings, "SETTINGS", "",
                                "Your name, the network and relay server, unlocks, bots, the field of view, the "
                                "frame rate, graphics, clocks and the log." });
            entries.push_back({ Action::Tools, "HELP AND TOOLS", "",
                                "Report a problem; copy the game's files out of disc images (.iso) on the SD card; "
                                "the files the online builder needs." });
            entries.push_back({ Action::Quit, "QUIT", "", "Back to the Homebrew Menu." });
            return entries;
        }

        std::vector<Entry> Tools() const
        {
            std::vector<Entry> entries;
            entries.push_back({ Action::Report, "REPORT A PROBLEM", "",
                                "Writes sdmc:/aw-nx/report.txt: the console's versions, what is on the SD card, "
                                "your settings and the end of the game's log. Attach it to a GitHub issue or post "
                                "it in Discord; the next screen has codes for both." });
            entries.push_back({ Action::Install, "INSTALL FROM DISC IMAGES",
                                images.empty() ? "NONE IN SDMC:/AW-NX" : std::to_string(images.size()) + " FOUND",
                                "Copies the Game Disc's files to sdmc:/aw-nx/game and the Install Disc's to "
                                "sdmc:/aw-nx/dlc, out of the .iso images of your discs put in sdmc:/aw-nx (an "
                                "exFAT card holds files that large). Delete the images afterwards for the space." });
            const bool ready = found.campaign && found.multiplayer;
            entries.push_back({ Action::Upload, "FILES FOR THE ONLINE BUILDER", ready ? "" : "NEEDS THE GAME FILES",
                                "Copies the disc's two executables and the title update's patch to "
                                "sdmc:/aw-nx/upload, named as the online builder takes them: upload them to your "
                                "private copy of aw-nx-builder (the README's Build without a PC)." });
            entries.push_back({ Action::Back, "BACK", "", "" });
            return entries;
        }

        void StepHome(u64 down)
        {
            const std::vector<Entry> entries = Entries();
            if (home >= entries.size()) home = entries.size() - 1;
            if (down & HidNpadButton_AnyUp) { home = (home + entries.size() - 1) % entries.size(); dirty = true; }
            if (down & HidNpadButton_AnyDown) { home = (home + 1) % entries.size(); dirty = true; }
            const Action action = entries[home].action;
            if (action == Action::Bots && (down & (HidNpadButton_AnyLeft | HidNpadButton_AnyRight)))
                if (Setting* bots = Find("MW2_BOTS")) Change(*bots, (down & HidNpadButton_AnyLeft) ? -1 : 1);
            if (down & HidNpadButton_Plus) leaving = true;
            if (!(down & HidNpadButton_A)) return;
            static const std::vector<uint8_t> zombies = ZombiesLaunchData();
            switch (action)
            {
            case Action::Campaign: Start(Program::Campaign, nullptr); break;
            case Action::Multiplayer: Start(MultiplayerProgram(), nullptr); break;
            case Action::Zombies: Start(Program::Updated, &zombies); break;
            case Action::Bots:
                if (Setting* bots = Find("MW2_BOTS")) Change(*bots, 1);
                break;
            case Action::Settings: screen = Screen::Settings; setting = 0; status.clear(); dirty = true; break;
            case Action::Tools:
                screen = Screen::Tools;
                tool = 0;
                images = DiscImages();
                status.clear();
                dirty = true;
                break;
            case Action::Quit: leaving = true; break;
            default: break;
            }
        }

        void StepTools(u64 down)
        {
            const std::vector<Entry> entries = Tools();
            if (tool >= entries.size()) tool = entries.size() - 1;
            if (down & HidNpadButton_AnyUp) { tool = (tool + entries.size() - 1) % entries.size(); dirty = true; }
            if (down & HidNpadButton_AnyDown) { tool = (tool + 1) % entries.size(); dirty = true; }
            if (down & (HidNpadButton_B | HidNpadButton_Plus)) { screen = Screen::Home; status.clear(); dirty = true; }
            if (!(down & HidNpadButton_A)) return;
            switch (entries[tool].action)
            {
            case Action::Report:
            {
                const std::string error = report::Write(console, found, env.lines);
                if (!error.empty()) Say(kBad, error);
                else
                {
                    screen = Screen::Report;
                    discordCode = false;
                    status.clear();
                    dirty = true;
                }
                break;
            }
            case Action::Install: Install(); break;
            case Action::Upload: PrepareUpload(); break;
            case Action::Back: screen = Screen::Home; status.clear(); dirty = true; break;
            default: break;
            }
        }

        void StepReport(u64 down)
        {
            if (down & HidNpadButton_Y) { discordCode = !discordCode; dirty = true; }
            if (down & (HidNpadButton_B | HidNpadButton_A | HidNpadButton_Plus)) { screen = Screen::Tools; dirty = true; }
        }

        // Every image in sdmc:/aw-nx copied out: a Game Disc's whole, an
        // Install Disc's content folder. The screen shows how far it is, and
        // B stops it; a copy started again keeps what is there.
        void Install()
        {
            images = DiscImages();
            if (images.empty())
            {
                Say(kWarn, "No .iso in sdmc:/aw-nx: put your Game Disc's and Install Disc's images there first.");
                return;
            }
            std::string done;
            for (const std::string& path : images)
            {
                const std::string name = path.substr(std::strlen(Folder()) + 1);
                ShowProgress("Reading " + name, 0, 0, "");
                const disc::Image image = disc::Read(path);
                if (!image.error.empty())
                {
                    Say(kBad, name + " " + image.error + ".");
                    return;
                }
                const bool game = image.IsGameDisc();
                if (!game && !image.IsInstallDisc())
                {
                    done += (done.empty() ? "" : " ") + name + " is not Advanced Warfare's Game or Install Disc.";
                    continue;
                }
                const std::string what = game ? "the Game Disc's files to sdmc:/aw-nx/game"
                                              : "the Install Disc's content folder to sdmc:/aw-nx/dlc";
                u64 drawn = 0;
                bool stop = false;
                const std::string error = disc::Extract(
                    path, image, game ? GameFolder() : DlcFolder(), game ? "" : "content/",
                    [&](uint64_t at, uint64_t total, const std::string& file) {
                        const u64 now = armGetSystemTick();
                        if (now - drawn < armNsToTicks(250000000ull) && at < total) return true;
                        drawn = now;
                        padUpdate(&pad);
                        if ((padGetButtonsDown(&pad) & HidNpadButton_B) || !appletMainLoop()) stop = true;
                        ShowProgress("Copying " + what, at, total, file);
                        return !stop;
                    });
                if (!error.empty())
                {
                    found = content::Scan(GameFolder(), DlcFolder());
                    Say(error == "stopped" ? kWarn : kBad,
                        error == "stopped" ? "Stopped. Install again to carry on where it stopped." : error);
                    return;
                }
                done += (done.empty() ? "" : " ") + name + (game ? ": the game's files are in." : ": its content is in.");
            }
            found = content::Scan(GameFolder(), DlcFolder());
            Say(kGood, done + " The .iso files can be deleted now.");
        }

        void ShowProgress(const std::string& what, uint64_t at, uint64_t total, const std::string& file)
        {
            std::printf("\x1b[2J");
            DrawHeader("INSTALL");
            Wrapped(14, 5, kWidth - 10, kTitle, what);
            constexpr int kBar = kWidth - 10;
            const int filled = total ? int(uint64_t(kBar) * at / total) : 0;
            Print(17, 5, kSelected, std::string(size_t(filled), ' '));
            Print(17, 5 + filled, kDim, std::string(size_t(kBar - filled), '.'));
            if (total)
            {
                char line[96];
                std::snprintf(line, sizeof line, "%.2f of %.2f GB", double(at) / 1e9, double(total) / 1e9);
                Print(19, 5, kNormal, line);
            }
            Print(21, 5, kDim, file.substr(0, size_t(kWidth - 10)));
            DrawFooter("B Stop");
            consoleUpdate(nullptr);
        }

        // The online builder's inputs, named as its workflow takes them.
        void PrepareUpload()
        {
            if (!found.campaign || !found.multiplayer)
            {
                Say(kBad, "The game's files are not in sdmc:/aw-nx/game yet (Install from disc images).");
                return;
            }
            mkdir(UploadFolder(), 0777);
            const std::string upload = UploadFolder();
            if (!CopyFile(std::string(GameFolder()) + "/default.xex", upload + "/aw-default.xex") ||
                !CopyFile(std::string(GameFolder()) + "/default_mp.xex", upload + "/aw-default_mp.xex"))
            {
                Say(kBad, "The executables could not be copied to sdmc:/aw-nx/upload.");
                return;
            }
            std::string files = "aw-default.xex and aw-default_mp.xex";
            std::remove((upload + "/aw-default_mp.xexp").c_str());
            if (!found.titleUpdatePath.empty())
            {
                const std::string error =
                    content::ExtractFile(found.titleUpdatePath, "default_mp.xexp", upload + "/aw-default_mp.xexp");
                if (!error.empty())
                {
                    Say(kBad, error + ".");
                    return;
                }
                files = "aw-default.xex, aw-default_mp.xex and aw-default_mp.xexp";
            }
            Say(kGood, "In sdmc:/aw-nx/upload: " + files + ". Upload them to your private aw-nx-builder; it builds " +
                           (found.titleUpdatePath.empty() ? "the campaign and multiplayer (no title update found)."
                                                          : "the campaign and both multiplayers."));
        }

        void StepSettings(u64 down)
        {
            if (down & HidNpadButton_AnyUp) { setting = (setting + settings.size() - 1) % settings.size(); dirty = true; }
            if (down & HidNpadButton_AnyDown) { setting = (setting + 1) % settings.size(); dirty = true; }
            Setting& s = settings[setting];
            if (down & HidNpadButton_A) Change(s, 1);
            else if (!s.choices.empty() && (down & HidNpadButton_AnyRight)) Change(s, 1);
            else if (!s.choices.empty() && (down & HidNpadButton_AnyLeft)) Change(s, -1);
            if (down & (HidNpadButton_B | HidNpadButton_Plus)) { screen = Screen::Home; dirty = true; }
        }

        void StepContinue(u64 down)
        {
            const u64 now = armGetSystemTick();
            const bool counting = entry == handover::Entry::Manual;
            const u64 left = !counting || now >= deadline ? 0 : armTicksToNs(deadline - now) / 1000000000ull + 1;
            if (counting && left != shownSeconds) { shownSeconds = left; dirty = true; }
            if (down & HidNpadButton_B)
            {
                continuing = false;
                std::remove(NextFile());
                std::remove(LaunchDataFile());
                Say(kNormal, "Stayed in the launcher.");
                return;
            }
            // A note a program has only just left is carried on at once: no
            // countdown to wait out and no key to press. The countdown is for
            // a note some time old; the loop guard's note (handover.h) waits
            // for the A.
            if ((down & HidNpadButton_A) || entry == handover::Entry::Direct || (counting && left == 0))
                if (!Start(pending, nullptr)) continuing = false;
        }

        void DrawHeader(const char* where)
        {
            Print(2, 3, kTitle, "CALL OF DUTY: ADVANCED WARFARE");
            Print(2, kWidth - 2 - int(std::strlen(where)), kAccent, where);
            Print(3, 3, kDim, "Nintendo Switch port  -  aw-nx " AW_NX_VERSION);
            Print(4, 3, kDim, std::string(kWidth - 5, '-'));
        }

        void DrawFooter(const char* controls)
        {
            if (!status.empty()) Wrapped(40, 3, kWidth - 6, statusStyle, status);
            Print(43, 3, kDim, std::string(kWidth - 5, '-'));
            Print(44, 3, kAccent, controls);
        }

        void DrawHome()
        {
            DrawHeader("START");
            const std::vector<Entry> entries = Entries();
            int row = 6;
            for (size_t i = 0; i < entries.size(); i++, row += 2)
            {
                const Entry& e = entries[i];
                std::string line = (i == home ? "  > " : "    ") + e.label;
                if (!e.value.empty())
                {
                    line.resize(40, ' ');
                    line += e.value;
                }
                line.resize(kWidth - 6, ' ');
                Print(row, 3, i == home ? kSelected : (e.value == "MISSING" ? kBad : kNormal), line);
            }
            Wrapped(row + 1, 5, kWidth - 10, kNormal, entries[home].detail);

            int at = 27;
            Print(at, 3, kAccent, "WHAT IS HERE");
            at += 2;
            auto item = [&](const char* name, const char* style, const std::string& text) {
                Print(at, 5, kDim, name);
                at += Wrapped(at, 22, kWidth - 25, style, text);
            };
            item("Game files", found.campaign && found.multiplayer ? kGood : kBad,
                 std::string("campaign ") + (found.campaign ? "yes" : "MISSING") + ", multiplayer " +
                     (found.multiplayer ? "yes" : "MISSING") + "  (sdmc:/aw-nx/game)");
            std::string packs;
            for (const content::MapPack& p : found.mapPacks)
                packs += (packs.empty() ? "" : ", ") + (p.name.empty() ? "Map Pack " + std::to_string(p.number) : p.name);
            item("Map packs", found.mapPacks.empty() ? kDim : kGood, packs.empty() ? "none in sdmc:/aw-nx/dlc" : packs);
            std::string compat;
            for (int n = 1; n <= 6; n++)
                if (!found.compatibility[n]) compat += (compat.empty() ? "missing: " : ", ") + std::to_string(n);
            item("Compatibility", found.MissingCompatibilityPacks() == 0 ? kGood : kWarn,
                 compat.empty() ? "all six" : compat);
            item("Title update", found.titleUpdate.empty() ? kWarn : kGood,
                 found.titleUpdate.empty() ? "none" : found.titleUpdate);
            if (!console.application || console.memory < kLeastMemory)
                item("Memory", kBad, "too little: quit, then hold R while starting any game");
            const std::string network = env.Get("MW2_NETWORK", "server");
            const std::string name = env.Get("MW2_NAME", nickname);
            item("Network", kNormal,
                 network == "server" ? "Online on " + env.Get("MW2_SERVER", kDefaultRelay) + " as " + name
                 : network == "lan"  ? "LAN, as " + name
                                     : "off");
            DrawFooter("A Start    Up/Down Choose    Left/Right Bots    + Quit");
        }

        void DrawSettings()
        {
            DrawHeader("SETTINGS");
            int row = 6;
            for (size_t i = 0; i < settings.size(); i++, row++)
            {
                const Setting& s = settings[i];
                std::string line = (i == setting ? "  > " : "    ") + std::string(s.label);
                line.resize(30, ' ');
                line += Shown(s);
                line.resize(kWidth - 6, ' ');
                Print(row, 3, i == setting ? kSelected : kNormal, line);
            }
            const int used = Wrapped(row + 1, 5, kWidth - 10, kNormal, settings[setting].help);
            Wrapped(row + 2 + used, 5, kWidth - 10, kDim, "Saved in sdmc:/aw-nx/.env; the game reads them when it starts.");
            DrawFooter(settings[setting].choices.empty() ? "A Type    Up/Down Choose    B Back"
                                                         : "A/Right Next    Left Previous    Up/Down Choose    B Back");
        }

        void DrawTools()
        {
            DrawHeader("HELP AND TOOLS");
            const std::vector<Entry> entries = Tools();
            int row = 6;
            for (size_t i = 0; i < entries.size(); i++, row += 2)
            {
                const Entry& e = entries[i];
                std::string line = (i == tool ? "  > " : "    ") + e.label;
                if (!e.value.empty())
                {
                    line.resize(40, ' ');
                    line += e.value;
                }
                line.resize(kWidth - 6, ' ');
                Print(row, 3, i == tool ? kSelected : kNormal, line);
            }
            Wrapped(row + 1, 5, kWidth - 10, kNormal, entries[tool].detail);
            int at = 24;
            Print(at, 3, kAccent, "THIS CONSOLE");
            at += 2;
            auto item = [&](const char* name, const char* style, const std::string& text) {
                Print(at, 5, kDim, name);
                at += Wrapped(at, 22, kWidth - 25, style, text);
            };
            item("Console", kNormal, (console.model.empty() ? std::string("?") : console.model) + ", firmware " +
                                         (console.firmware.empty() ? std::string("?") : console.firmware));
#if !defined(__SWITCH2__)
            // A Switch 2 runs homebrew under kaiHEN, with no Atmosphère.
            item("Atmosphere", console.atmosphere.empty() ? kWarn : kNormal,
                 console.atmosphere.empty() ? "not found" : console.atmosphere);
#endif
            char memory[96];
            std::snprintf(memory, sizeof memory, "%.1f GB, %s", double(console.memory) / (1024.0 * 1024.0 * 1024.0),
                          console.application && console.memory >= kLeastMemory
                              ? "started as a game: enough"
                              : "too little: hold R while starting any game");
            item("Memory", console.application && console.memory >= kLeastMemory ? kGood : kBad, memory);
            item("Version", kNormal, "aw-nx " AW_NX_VERSION);
            DrawFooter("A Choose    Up/Down Move    B Back");
        }

        // A QR code of `text` in the console's characters, a module a cell,
        // with a quiet zone of two around it; the rows it took.
        int DrawCode(int row, int column, const char* text)
        {
            static uint8_t code[qrcodegen_BUFFER_LEN_FOR_VERSION(3)], scratch[qrcodegen_BUFFER_LEN_FOR_VERSION(3)];
            if (!qrcodegen_encodeText(text, scratch, code, qrcodegen_Ecc_LOW, 1, 3, qrcodegen_Mask_AUTO, true)) return 0;
            const int size = qrcodegen_getSize(code);
            constexpr int kQuiet = 2;
            for (int y = -kQuiet; y < size + kQuiet; y++)
            {
                std::string line;
                bool dark = false, first = true;
                for (int x = -kQuiet; x < size + kQuiet; x++)
                {
                    const bool module = qrcodegen_getModule(code, x, y);
                    if (first || module != dark) line += module ? "\x1b[40m" : "\x1b[47m";
                    first = false;
                    dark = module;
                    line += ' ';
                }
                Print(row + y + kQuiet, column, "", line);
            }
            return size + 2 * kQuiet;
        }

        void DrawReport()
        {
            DrawHeader("REPORT A PROBLEM");
            const char* url = discordCode ? kDiscordUrl : kIssuesUrl;
            const int size = DrawCode(6, 3, url);
            const int column = 3 + size + 3, width = kWidth - column - 3;
            int row = 6;
            row += Wrapped(row, column, width, kGood, "Written: sdmc:/aw-nx/report.txt") + 1;
            row += Wrapped(row, column, width, kNormal,
                           "It has the console's versions, what is on the SD card, your settings (not the relay "
                           "password) and the end of the game's log.") + 1;
            row += Wrapped(row, column, width, kNormal,
                           discordCode ? "Scan the code for the Discord server, and post report.txt in its aw-nx "
                                         "channel with what happened."
                                       : "Scan the code for aw-nx's GitHub issues, open a new one, say what "
                                         "happened, and attach report.txt.") + 1;
            row += Wrapped(row, column, width, kDim,
                           "Copy it off the SD card in a card reader, or over FTP. A crash leaves exit.txt, and its "
                           "end is in the report.") + 1;
            Wrapped(row, column, width, kAccent, url);
            DrawFooter(discordCode ? "Y GitHub issues    B Back" : "Y Discord    B Back");
        }

        void DrawContinue()
        {
            DrawHeader("");
            const bool campaign = pending == Program::Campaign;
            const char* what = campaign ? "the campaign" : "multiplayer";
            Print(14, 5, kTitle, campaign ? "CARRYING ON IN THE CAMPAIGN" : "CARRYING ON IN MULTIPLAYER");
            if (entry == handover::Entry::Hold)
            {
                Wrapped(16, 5, kWidth - 10, kNormal,
                        std::string("The game has closed to start ") + what + " again and again, each time soon after "
                            "it started, so it waits for you this time.");
                DrawFooter("A Start    B Stay in the launcher");
            }
            else
            {
                Wrapped(16, 5, kWidth - 10, kNormal,
                        std::string("The game closed to start ") + what + ". It starts in " +
                            std::to_string(shownSeconds) + ".");
                DrawFooter("A Start now    B Stay in the launcher");
            }
        }
    };
}

int main(int, char**)
{
    consoleInit(nullptr);
    // Any controller: a pad's player number is wherever the system put it.
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeAny(&pad);

    Launcher launcher(pad);
    launcher.Load();
    while (appletMainLoop())
    {
        padUpdate(&pad);
        if (launcher.Step(padGetButtonsDown(&pad))) break;
        consoleUpdate(nullptr);
    }
    consoleExit(nullptr);
    // From a HOME tile whose loader would load the launcher again when it
    // returns (nx-hbloader's forwarder, which the nx-home-tile is), quitting
    // ends the application, as the game's programs end theirs. sphaira's
    // loader does that by itself, and the Homebrew Menu is what a return is for.
#if !defined(__SWITCH2__)
    if (launcher.StartedFrom() == handover::Route::Tile && !launcher.HandedOver()) applet::EndApplication();
#endif
    return 0;
}
