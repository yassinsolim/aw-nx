#pragma once
// The temporary CPU boost, and the film boost beside it: when the game takes
// the Switch's highest CPU rate for itself (and, while a level loads or a
// movie with sound plays, the highest graphics and memory rates), and when
// it gives the console's own back. The rules are here,
// kept apart from the runtime and libnx so tests/load_boost_test.cpp checks
// them on a PC; runtime/load_boost.cpp feeds them what the runtime knows, and
// runtime/switch/system_switch.cpp carries a decision out with the clock code
// MW2_CLOCKS=max uses (clock_choice.h).
//
// Why. At the console's own clocks, 1020 MHz of CPU, the mixer finishes its
// frames late while a level loads -- the title decompresses and links a level
// on its worker threads, compiles shaders, and plays its loading movie, which
// Bink 2 decodes on two threads of the CPU -- and the sound breaks up. On the
// console, in the campaign's first loading screen, it was late from 61 s to
// 142 s of a launch (Induction's load and the opening) in 0.3.0 and 0.3.1
// alike at the console's own clocks. 0.3.0, which overclocked unless told
// otherwise, ran that load at 1963.5 MHz. A movie that takes the screen (a
// cutscene) is the same work. So while either goes on the CPU alone -- the
// mixer is CPU work, and a movie's picture is a blit that the graphics chip
// does in a fraction of a millisecond -- is raised to Nintendo's highest, 1785
// MHz, and the console's own comes back when it is over. Play stays at the
// console's own clocks unless the player switches on Performance mode.
//
// What counts, from what the runtime already knows (the first three are no
// hook into the title, so they are the same in the campaign, the disc's
// multiplayer and title update 17's; the fourth reads one of the title's own
// settings and is the campaign's):
//   * the start-up: from the process's start until the title's first menu (a
//     silent menu movie opening, the front end's background), its first level
//     load or its first play, whichever comes first;
//   * a level's load: from the title opening the level's loading screen
//     (<level>_load.ff or .bik, kernel/files.cpp) until play begins -- thirty
//     world frames one after another, as the renderer's Playing() counts them;
//   * a movie with a picture and a sound track open, whether or not a world is
//     drawn under it: a logo, a briefing, a cutscene, the mission's title card
//     over a level's first seconds (the last, 22 s on the console, ended
//     within a second of the mixer being on time again in most of 40 launches).
//     Not the front end's idle trailer (attract.bik), which only a player left
//     at the title screen sees, and not an intel log (16x16). A movie over a
//     world stands still under a pause, as a cutscene does (below), and does
//     not count once the pause has lasted kPauseGraceMs: on the console a box
//     that held Atlas's first seconds kept its minute-long opening film open,
//     the 40 s it was then held over a world ran out under the box, and the
//     film's last 19 s had nothing raised (the mixer went late there).
//   * an in-engine cutscene: the title's own word that a scripted scene has
//     the view (load_boost.cpp says which word and where it is read), for as
//     long as it says so and kCutsceneMaxMs at most. The drop pod of the
//     campaign's first level is one: the world is drawn, no movie is open,
//     and on the console the mixer was late through it at the console's own
//     clocks (about 125-142 s and 155-202 s of a launch). A pause over it --
//     the title's pause menu, or a box of its own that holds the level, such
//     as the save device's -- is no cutscene once it has lasted
//     kPauseGraceMs: the scene stands still under it and the world drawn is
//     one view over and over. On the console the CPU was held through the
//     checkpoint's save-device box after the pod for 111 s. When the pause
//     ends and the title still says a cutscene is on, it counts again, under
//     the same cap from when it was first said.
// Bink's own header says what a movie is: the 44 bytes the title reads first.
//
// The film boost (MW2_FILM_BOOST): while a level loads or a movie with sound
// counts, the graphics chip and the memory are raised as well, to
// MW2_CLOCKS=max's rates, in the hand alone. The title steps a movie one
// frame each time the cinematic's update (sub_8258CB98) may decode into one
// of its two frame buffers, which is after the frame that last drew it has
// been swapped: one movie frame every two of the game's frames. Bink's sound
// comes with its frames, so a movie played under 30 frames a second runs out
// of sound. At the console's own clocks in the hand (GPU 307.2 MHz)
// Induction's loading screen draws 51-53 frames a second and its title card
// 18-37: the movies ran at 26 and 9-18, and their sound broke off 6-11 times
// a second; with the GPU at 921.6 and the memory at 1600 MHz both drew about
// 60, and the breaks were 0.04-0.12 a second (console, 7 Dec). Docked the
// console's own rates (GPU 768, memory 1600 MHz) are not raised over: nothing
// measured says that is safe, and docking gives the two back at once.
// A load counts from its loading screen to play, as for the CPU, whether or
// not a movie with sound plays over it: Induction's loading film covers its
// whole load, but a load with a silent film or none (a checkpoint's restart,
// a multiplayer map) had the CPU alone, and the load's decompression and its
// textures' uploads wait on the memory as well.
//
// The sharper cutscene (MW2_CUTSCENE_SHARP): while an in-engine cutscene
// counts (above, pause and cap and all), in the hand, the graphics chip and
// the memory are raised to the same rates as for a movie, and the renderer
// spends them on the scene's pixels (gpu/vulkan/renderer_scene.cpp): in play
// the frame's period is 16.7 ms, and the console's own 307.2 MHz holds the
// campaign's scenes at the smallest share, 58% of 1024x600, where the
// close-up of the drop pod's crew shows the 360's plain art in stair-steps.
// One hold of the two clocks serves both: a movie over a cutscene is one
// raise, and what ends it says which ended last.
//
// Performance mode (MW2_PERFORMANCE, off unless chosen) keeps the CPU at
// the load boost's rate and the GPU and memory at the film boost's rates
// during handheld play. Play starts after thirty consecutive world frames.
// Keep the clocks through short gaps in world frames, such as a checkpoint
// write, instead of dropping them just as play resumes. A real load, a
// sustained pause, HOME or docking ends the play boost. The separate load
// and film reasons still apply when play ends. The player chose it: more
// frames for a warmer console and a shorter battery.
//
// The HOME menu in front gives back what is held at once, the CPU's and the
// two clocks alike, whatever the quiet and the two seconds below say: on the
// console the system suspends the game the moment the HOME menu is up, and a
// give-back that waits never runs there (the GPU stayed at 921.6 and the
// memory at 1600 MHz under the HOME menu). The runtime hears of the HOME menu
// before the system suspends the game, gives back in that pass and reads the
// clocks back, and only then lets the system suspend it
// (switch/home_watch.h).
//
// The player's own choice wins: with MW2_CLOCKS=max or oc nothing here runs,
// and MW2_LOAD_BOOST=0 turns all four off, MW2_FILM_BOOST=0 the film boost
// alone, MW2_CUTSCENE_SHARP=0 the sharper cutscene alone.
// Never above MW2_CLOCKS=max's rates, never Horizon-OC's overclock, and an
// override the player holds in Horizon-OC is left as it is, a clock at a time
// (system_switch.cpp).
#include "switch/clock_choice.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace loadboost
{
    // MW2_LOAD_BOOST: unset, empty, 1 or anything else, on; 0, off. A value
    // that is none of the three is logged as not a choice.
    inline bool On(const char* setting) { return !setting || std::strcmp(setting, "0") != 0; }
    inline bool Known(const char* setting)
    {
        return !setting || !*setting || std::strcmp(setting, "0") == 0 || std::strcmp(setting, "1") == 0;
    }

    // The boost runs only where the player chose the console's own clocks.
    inline bool Enabled(clocks::Choice choice, const char* setting)
    {
        return choice == clocks::Choice::Console && On(setting);
    }

    // MW2_FILM_BOOST, read only where the load boost runs: unset or empty,
    // kFilmByDefault; 0, off; 1 or anything else, on (Known says which are
    // choices).
    inline constexpr bool kFilmByDefault = true;
    inline bool FilmOn(const char* setting)
    {
        return !setting || !*setting ? kFilmByDefault : std::strcmp(setting, "0") != 0;
    }

    // MW2_CUTSCENE_SHARP, read only where the load boost runs, as
    // MW2_FILM_BOOST is: unset or empty, kSharpByDefault; 0, off; 1 or
    // anything else, on.
    inline constexpr bool kSharpByDefault = true;
    inline bool SharpOn(const char* setting)
    {
        return !setting || !*setting ? kSharpByDefault : std::strcmp(setting, "0") != 0;
    }

    // MW2_PERFORMANCE, read only where the load boost runs: unset, empty or
    // 0, off (the default); 1 or anything else, on.
    inline bool PerformanceOn(const char* setting) { return setting && *setting && std::strcmp(setting, "0") != 0; }

    // ---- what an in-engine cutscene is ------------------------------------

    // The title's own word for it, in the campaign: the dvar its level
    // scripts set while a scripted scene has the view and the player has no
    // weapon to show a count for, and clear when play begins (a bool: the HUD's
    // ammunition counter hidden). load_boost.cpp keeps the dvar as the title
    // registers it and reads its value at each pass.
    inline constexpr char kCutsceneDvar[] = "ammoCounterHide";

    // The title's word that the game is paused, in the campaign: the dvar it
    // writes through its set-an-integer-by-name routine as its pause menu, or
    // a box of its own that holds the level, opens (not 0) and closes (0).
    // load_boost.cpp keeps the last value written and hands it to the rules.
    inline constexpr char kPausedDvar[] = "cl_paused";

    // A dvar's name is found whatever its case, as the title finds it.
    inline bool SameName(const char* a, const char* b)
    {
        if (!a || !b) return false;
        for (;; a++, b++)
        {
            const char x = *a >= 'A' && *a <= 'Z' ? char(*a + 32) : *a;
            const char y = *b >= 'A' && *b <= 'Z' ? char(*b + 32) : *b;
            if (x != y) return false;
            if (!x) return true;
        }
    }

    // The clocks it takes, and their rates: MW2_CLOCKS=max's, whatever
    // MW2_CPU_MHZ, MW2_GPU_MHZ or MW2_EMC_MHZ say (those are for max and oc
    // only). The load boost takes the CPU; the film boost takes the graphics
    // chip and the memory beside it.
    inline constexpr clocks::Module kModule = clocks::kCpu;
    inline constexpr uint32_t Bit(clocks::Module module) { return 1u << module; }
    inline constexpr uint32_t kFilmModules = Bit(clocks::kGpu) | Bit(clocks::kMemory);
    inline uint32_t RateHz(clocks::Module module) { return clocks::WantedHz(clocks::Choice::Max, module, nullptr); }

    // ---- what a movie is -------------------------------------------------

    enum class Kind : uint8_t
    {
        Other,    // not a movie, or one with no picture to speak of (an intel log is 16x16)
        Silent,   // a picture and no sound track: a menu's background loop
        Sound,    // a picture and a sound track: a logo, a briefing, a cutscene
    };

    // The 44 bytes a Bink file begins with, for both Bink 1 ("BIK" and a
    // revision letter) and Bink 2 ("KB2" and one): the marker, the size, the
    // frame count, the largest frame, the frame count again, the width at 20
    // and the height at 24, the rate and its divisor, the video flags, and at
    // 40 the number of sound tracks. All little-endian.
    inline constexpr size_t kBinkHeaderBytes = 44;

    inline uint32_t Le32(const uint8_t* p)
    {
        return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    }

    inline Kind ClassifyMovie(const uint8_t* header, size_t size)
    {
        if (!header || size < kBinkHeaderBytes) return Kind::Other;
        if (std::memcmp(header, "BIK", 3) != 0 && std::memcmp(header, "KB2", 3) != 0) return Kind::Other;
        const uint32_t width = Le32(header + 20), height = Le32(header + 24), tracks = Le32(header + 40);
        // A header that is not a picture's (a fork's, a damaged file's) is not a movie.
        if (width > 8192 || height > 8192 || tracks > 64) return Kind::Other;
        if (width < 320 || height < 180) return Kind::Other;
        return tracks ? Kind::Sound : Kind::Silent;
    }

    // The title screen's idle trailer plays with sound over no world, and only
    // for a player who is not playing: not a cutscene. `stem` is the file's
    // name without its folder and extension.
    inline Kind Counted(Kind kind, const char* stem)
    {
        if (kind != Kind::Sound || !stem) return kind;
        constexpr char kIdle[] = "attract";
        for (size_t i = 0; i < sizeof kIdle; i++)
        {
            const char c = stem[i];
            if ((c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c) != kIdle[i]) return kind;
            if (!c) break;
        }
        return Kind::Other;
    }

    // ---- play ------------------------------------------------------------

    // Whether the world is being drawn frame after frame, as the renderer's
    // Playing() has it (renderer_libraries.cpp): thirty world frames in a row,
    // the last under half a second ago; half a second without one is a
    // loading screen, a menu or a movie, and the run starts again.
    inline constexpr uint32_t kPlayFrames = 30;
    inline constexpr int64_t kPlayGapMs = 500;
    inline constexpr int64_t kPerformanceWorldIdleMs = 3000;

    struct WorldRun
    {
        uint32_t run = 0;
        int64_t last = 0;   // ms

        void Frame(int64_t now, bool world)
        {
            if (!world) return;
            if (now - last >= kPlayGapMs) run = 0;
            run++;
            last = now;
        }
        bool Playing(int64_t now) const { return run >= kPlayFrames && now - last < kPlayGapMs; }
        bool WorldRecent(int64_t now) const { return run && now - last < kPerformanceWorldIdleMs; }
    };

    // ---- the decisions ---------------------------------------------------

    // A raise lasts at least this long, whatever ended it: a one-second movie
    // is not a raise and a give-back and a raise again.
    inline constexpr int64_t kMinHoldMs = 2000;
    // Nothing wanted for this long before the console's own comes back: a
    // movie that ends as the next begins, or a world frame's gap, is no end.
    // With a tick of 100 ms at most, the give-back is within a second of the
    // last of it.
    inline constexpr int64_t kQuietMs = 500;
    // The start-up's end at the title's first menu waits this long instead: a
    // menu passed through on the way to a level (the console's own `devmap`,
    // a Continue pressed at once) is no end, and the start-up's raise runs on
    // into the level's load rather than being given back moments before it.
    // On the console the level opened 0.6 to 2.4 s after the menu in four
    // launches, and in one the give-back came 70 ms before it.
    inline constexpr int64_t kMenuQuietMs = 3000;
    // A start-up that finds no menu, a load that finds no play, a movie that
    // does not end: held this long at most, then the console's own, until what
    // began it is over and something else begins.
    inline constexpr int64_t kStartMaxMs = 90'000;
    inline constexpr int64_t kLoadMaxMs = 180'000;
    inline constexpr int64_t kMovieMaxMs = 180'000;
    // A movie that stays open over a world being drawn -- a title card the
    // title leaves open after its last frame, or one a stalled game never
    // finishes -- is held this long at most, counted while no pause stands
    // (Induction's title card: 22 s; Atlas's opening film runs a minute from
    // its start, part of it under the level's first box on the console).
    inline constexpr int64_t kOverWorldMaxMs = 60'000;
    // An in-engine cutscene: as long as the title says one is on, and this
    // long at most (the campaign's longest scenes are two to three minutes; a
    // level whose script leaves the word set is play, and is not raised for
    // past this).
    inline constexpr int64_t kCutsceneMaxMs = 240'000;
    // A pause over an in-engine cutscene, over a movie over a world, or over
    // play: this long, then it no longer counts until the pause is over (a
    // menu opened and closed again at once is no give-back and raise again).
    inline constexpr int64_t kPauseGraceMs = 3000;

    enum class Reason : uint8_t { None, Start, Loading, Movie, Cutscene, Play };
    enum class Change : uint8_t { None, Raise, GiveBack };
    enum class Ended : uint8_t { PlayBegan, MenuUp, MovieEnded, TookTooLong, OutOfFocus, CutsceneEnded, Docked, Paused,
                                 PlayStopped };

    // The words of the log: "clocks: raised for the loading screen", "clocks:
    // given back, play began".
    inline const char* RaisedFor(Reason reason)
    {
        switch (reason)
        {
            case Reason::Start: return "the start-up";
            case Reason::Loading: return "the loading screen";
            case Reason::Movie: return "a movie";
            case Reason::Cutscene: return "an in-engine cutscene";
            case Reason::Play: return "performance mode";
            default: return "nothing";
        }
    }
    inline const char* GivenBackFor(Ended ended)
    {
        switch (ended)
        {
            case Ended::PlayBegan: return "play began";
            case Ended::MenuUp: return "the menu is up";
            case Ended::MovieEnded: return "the movie ended";
            case Ended::CutsceneEnded: return "the cutscene ended";
            case Ended::Paused: return "the game is paused";
            case Ended::TookTooLong: return "it took too long";
            case Ended::Docked: return "the console was docked";
            case Ended::PlayStopped: return "play stopped";
            default: return "the game is not in front";
        }
    }

    // What the runtime knows at one moment. `levelLoads` and `menuMovies` are
    // counts of what has happened so far, so a tick that comes late sees
    // every one of them.
    struct Signals
    {
        int64_t now = 0;           // ms, one clock
        bool inFocus = true;       // the game is in front (not behind the HOME menu)
        bool handheld = true;      // the console is in the hand (not docked)
        bool playing = false;      // WorldRun::Playing
        bool worldRecent = false;  // a world frame within kPerformanceWorldIdleMs
        bool movie = false;        // a movie with a picture and a sound track is open
        bool cutscene = false;     // the title says an in-engine cutscene has the view
        bool paused = false;       // the title says the game is paused (its pause menu, a box that holds the level)
        uint32_t levelLoads = 0;   // level loading screens opened so far
        uint32_t menuMovies = 0;   // silent movies opened so far
    };

    struct Decision
    {
        Change change = Change::None;
        Reason reason = Reason::None;   // for a raise: what it is for
        Ended ended = Ended::PlayBegan; // for a give-back: why
        int64_t heldMs = 0;             // for a give-back: how long the raise lasted
        // The film boost's own change, beside the CPU's: the graphics chip
        // and the memory, while a level loads or a movie with sound plays
        // or, for the sharper cutscene, an in-engine cutscene counts, or, in
        // performance mode, the game is in play, in the hand. `filmReason`:
        // for a raise, Loading, Movie, Cutscene or Play, the first of them
        // that counts (a loading film: Loading; a movie over a cutscene:
        // Movie; either in play: that one).
        Change film = Change::None;
        Reason filmReason = Reason::Movie;
        Ended filmEnded = Ended::MovieEnded;
        int64_t filmHeldMs = 0;
    };

    // The log's words for the film boost's raise: "clocks: raised for a film",
    // "clocks: raised for the loading screen", "clocks: raised for a sharper
    // cutscene", "clocks: raised for performance mode".
    inline const char* FilmRaisedFor(Reason reason)
    {
        return reason == Reason::Cutscene ? "a sharper cutscene"
             : reason == Reason::Play     ? "performance mode"
             : reason == Reason::Loading  ? "the loading screen"
                                          : "a film";
    }

    class Machine
    {
    public:
        // The process began at `now`: the start-up is under way. `film`: the
        // film boost runs beside the CPU's; `sharp`: the sharper cutscene
        // takes the same two clocks for an in-engine cutscene; `play`:
        // performance mode takes them for play.
        explicit Machine(int64_t now, bool film = false, bool sharp = false, bool play = false)
            : startAt_(now), film_(film), sharp_(sharp), play_(play) {}

        Decision Update(const Signals& s)
        {
            // A pause that has stood kPauseGraceMs: the title's pause menu, or
            // a box of its own that holds the level. The world stays drawn
            // under it, one view over and over, and a movie over the world
            // stands still with it.
            if (!s.paused) pausedAt_ = -1;
            else if (pausedAt_ < 0) pausedAt_ = s.now;
            const bool pausedLong = pausedAt_ >= 0 && s.now - pausedAt_ >= kPauseGraceMs;
            const int64_t step = lastNow_ >= 0 ? s.now - lastNow_ : 0;
            lastNow_ = s.now;

            // A movie with a sound track counts whether or not the world is
            // drawn under it: the same decode, the same mixer. Over a world
            // being drawn it is held kOverWorldMaxMs at most, counted while
            // no pause has stood, and it does not count while one has: given
            // back as for a cutscene, and raised again when the pause is over.
            if (!s.movie)
            {
                movieAt_ = -1;
                overMs_ = 0;
                movieIgnored_ = false;
            }
            else
            {
                if (movieAt_ < 0) movieAt_ = s.now;
                if (!s.playing) overMs_ = 0;
                else if (!pausedLong) overMs_ += step;
                if (!movieIgnored_ && (s.now - movieAt_ >= kMovieMaxMs || overMs_ >= kOverWorldMaxMs))
                {
                    movieIgnored_ = true;
                    ended_ = Ended::TookTooLong;
                }
            }
            const bool moviePaused = s.movie && s.playing && pausedLong;
            const bool movie = s.movie && !movieIgnored_ && !moviePaused;
            // It stopped being wanted. What comes after this in the same pass
            // -- the menu's movie opening as the logo's closes, play -- is the
            // better reason.
            if (movieNow_ && !movie && !movieIgnored_) ended_ = moviePaused ? Ended::Paused : Ended::MovieEnded;
            // The same, for the film boost's give-back.
            if (movieNow_ && !movie)
                movieEnded_ = movieIgnored_ ? Ended::TookTooLong : moviePaused ? Ended::Paused : Ended::MovieEnded;
            movieNow_ = movie;

            // An in-engine cutscene: the title's word for it over a world
            // that is drawn (the word left set in a menu is no cutscene),
            // kCutsceneMaxMs at most from when it was first said; a word that
            // stays is not counted again until it has been taken back. A
            // pause that has lasted kPauseGraceMs takes it away until the
            // pause is over.
            if (!s.cutscene)
            {
                cutsceneAt_ = -1;
                cutsceneIgnored_ = false;
            }
            else
            {
                if (cutsceneAt_ < 0) cutsceneAt_ = s.now;
                if (!cutsceneIgnored_ && s.now - cutsceneAt_ >= kCutsceneMaxMs)
                {
                    cutsceneIgnored_ = true;
                    if (cutsceneNow_) ended_ = Ended::TookTooLong;
                }
            }
            const bool said = s.cutscene && s.playing && !cutsceneIgnored_;
            const bool cutscene = said && !pausedLong;
            if (cutsceneNow_ && !cutscene && !cutsceneIgnored_) ended_ = said ? Ended::Paused : Ended::CutsceneEnded;
            // The same, for the sharper cutscene's give-back.
            if (cutsceneNow_ && !cutscene)
                cutsceneEnded_ = cutsceneIgnored_ ? Ended::TookTooLong : said ? Ended::Paused : Ended::CutsceneEnded;
            cutsceneNow_ = cutscene;

            if (s.levelLoads != loads_)
            {
                loads_ = s.levelLoads;
                loading_ = true;
                loadAt_ = s.now;
                // The world of the level before may still be drawn in the
                // first moments: play has to stop and begin again.
                sawNoPlay_ = !s.playing;
                start_ = false;
            }
            if (s.menuMovies != menus_)
            {
                menus_ = s.menuMovies;
                if (start_)
                {
                    start_ = false;
                    ended_ = Ended::MenuUp;
                    // The start-up's raise ends at the menu: kMenuQuietMs.
                    menuQuiet_ = held_;
                }
            }
            if (loading_ && !s.playing) sawNoPlay_ = true;
            if (s.playing)
            {
                if (start_) { start_ = false; ended_ = Ended::PlayBegan; }
                if (loading_ && sawNoPlay_) { loading_ = false; ended_ = loadEnded_ = Ended::PlayBegan; }
            }
            if (start_ && s.now - startAt_ >= kStartMaxMs) { start_ = false; ended_ = Ended::TookTooLong; }
            if (loading_ && s.now - loadAt_ >= kLoadMaxMs) { loading_ = false; ended_ = loadEnded_ = Ended::TookTooLong; }

            // Start with the same strict world run as the other boosts.
            // Once playing, a short gap does not make us lower the clocks
            // and then wait for another thirty frames at the lower rate.
            // An announced load, a sustained pause or HOME still ends play.
            playWorld_ = play_ && s.inFocus && !loading_ && (s.playing || (playWorld_ && s.worldRecent));
            const bool play = playWorld_ && !pausedLong;
            if (playNow_ && !play) playEnded_ = playWorld_ ? Ended::Paused : Ended::PlayStopped;
            playNow_ = play;

            // The film boost: the graphics chip and the memory as well while a
            // level loads (the CPU's own load, cap and all) or a movie with
            // sound counts (the CPU's own movie, caps and all), for the sharper
            // cutscene while an in-engine cutscene counts (its pause and cap and
            // all), and in performance mode while the game is in play, in the
            // hand and in front alone: one hold for all four. Its own hold, as
            // the CPU's: two seconds at least, half a second of nothing before
            // the give-back; docked or the HOME menu in front, at once. A raise
            // that was refused (an override in Horizon-OC that is the player's)
            // waits until none asks for it.
            Decision decision;
            const bool forLoad = film_ && loading_, forMovie = film_ && movieNow_, forCutscene = sharp_ && cutsceneNow_;
            const bool forAny = forLoad || forMovie || forCutscene || playNow_;
            if (!forAny) filmRefused_ = false;
            else filmFor_ = forLoad ? Reason::Loading : forMovie ? Reason::Movie : forCutscene ? Reason::Cutscene : Reason::Play;
            const bool film = forAny && s.inFocus && s.handheld && !filmRefused_;
            if (!filmHeld_)
            {
                if (film)
                {
                    filmHeld_ = true;
                    filmAt_ = s.now;
                    filmQuietFrom_ = -1;
                    decision.film = Change::Raise;
                    decision.filmReason = filmFor_;
                }
            }
            else if (film) filmQuietFrom_ = -1;
            else
            {
                if (filmQuietFrom_ < 0) filmQuietFrom_ = s.now;
                if (!s.handheld || !s.inFocus || (s.now - filmQuietFrom_ >= kQuietMs && s.now - filmAt_ >= kMinHoldMs))
                {
                    filmHeld_ = false;
                    decision.film = Change::GiveBack;
                    // A cutscene's world, and play's, is not drawn behind the
                    // HOME menu, so it stops counting there: the last thing
                    // held for says.
                    const bool away = !s.inFocus && (forAny || filmFor_ == Reason::Cutscene || filmFor_ == Reason::Play);
                    decision.filmEnded = !s.handheld                   ? Ended::Docked
                                       : away                          ? Ended::OutOfFocus
                                       : filmFor_ == Reason::Cutscene  ? cutsceneEnded_
                                       : filmFor_ == Reason::Play      ? playEnded_
                                       : filmFor_ == Reason::Loading   ? loadEnded_
                                                                       : movieEnded_;
                    decision.filmHeldMs = s.now - filmAt_;
                }
            }

            const Reason reason = start_ ? Reason::Start : loading_ ? Reason::Loading
                                : movieNow_ ? Reason::Movie : cutsceneNow_ ? Reason::Cutscene
                                : playNow_ && s.handheld ? Reason::Play : Reason::None;
            // A raise that could not be carried out is not tried again until
            // what asked for it is over.
            if (reason == Reason::None) refused_ = false;
            const bool wanted = reason != Reason::None && s.inFocus && !refused_;
            if (wanted) cpuFor_ = reason;

            if (!held_)
            {
                if (!wanted) return decision;
                held_ = true;
                raisedAt_ = s.now;
                quietFrom_ = -1;
                decision.change = Change::Raise;
                decision.reason = reason;
                return decision;
            }
            if (wanted)
            {
                quietFrom_ = -1;
                menuQuiet_ = false;
                return decision;
            }
            if (quietFrom_ < 0) quietFrom_ = s.now;
            const int64_t quiet = menuQuiet_ && s.inFocus ? kMenuQuietMs : kQuietMs;
            // HOME restores at once, as does docking when only play needs the CPU.
            const bool playDocked = cpuFor_ == Reason::Play && !s.handheld;
            if (s.inFocus && !playDocked && (s.now - quietFrom_ < quiet || s.now - raisedAt_ < kMinHoldMs))
                return decision;
            held_ = false;
            menuQuiet_ = false;
            decision.change = Change::GiveBack;
            decision.ended = !s.inFocus && (reason != Reason::None || cpuFor_ == Reason::Play) ? Ended::OutOfFocus
                           : playDocked ? Ended::Docked : cpuFor_ == Reason::Play ? playEnded_ : ended_;
            decision.heldMs = s.now - raisedAt_;
            return decision;
        }

        // The raise it decided was not carried out (the CPU's override in
        // Horizon-OC is the player's, say): nothing is held.
        void Refused()
        {
            held_ = false;
            refused_ = true;
        }

        // The film boost's raise was not carried out (each of the two clocks
        // is held at an override of the player's, say): nothing is held, and
        // it is not asked for again until this movie, or this cutscene, is over.
        void FilmRefused()
        {
            filmHeld_ = false;
            filmRefused_ = true;
        }

        bool Held() const { return held_; }
        bool LoadHeld() const { return held_ && cpuFor_ != Reason::Play; }
        bool FilmHeld() const { return filmHeld_; }
        // The two clocks are held and an in-engine cutscene counts: what the
        // sharper cutscene's scene follows in the hand (renderer_scene.cpp).
        // It ends as the cutscene stops counting, before the clocks go back.
        bool SharpNow() const { return filmHeld_ && sharp_ && cutsceneNow_; }
        // Whether the scene is given a cutscene's pace now (SharpScene): in
        // the hand while the raise holds the graphics chip (`filmGpu`) for it;
        // docked whenever an in-engine cutscene counts, with no clock raised.
        // Docked the chip runs at the dock's own 768 MHz, and the 30 Hz pace
        // is the room: NxDockMP's docked runs drew Induction's drop pod and
        // Atlas's funeral at the play's 70 to 76% (December 2026).
        bool SharpScene(bool filmGpu, bool handheld) const
        {
            return sharp_ && cutsceneNow_ && (handheld ? filmHeld_ && filmGpu : true);
        }

    private:
        int64_t startAt_;
        bool start_ = true;
        bool loading_ = false, sawNoPlay_ = false;
        int64_t loadAt_ = 0;
        uint32_t loads_ = 0, menus_ = 0;
        bool movieNow_ = false, movieIgnored_ = false;
        int64_t movieAt_ = -1, overMs_ = 0, lastNow_ = -1;
        Ended movieEnded_ = Ended::MovieEnded;   // why the movie last stopped counting, for the film boost's give-back
        bool cutsceneNow_ = false, cutsceneIgnored_ = false;
        int64_t cutsceneAt_ = -1, pausedAt_ = -1;
        Ended cutsceneEnded_ = Ended::CutsceneEnded;
        bool held_ = false, refused_ = false, menuQuiet_ = false;
        Reason cpuFor_ = Reason::None;
        int64_t raisedAt_ = 0, quietFrom_ = -1;
        Ended ended_ = Ended::PlayBegan;
        Ended loadEnded_ = Ended::PlayBegan;   // why the last load stopped counting, for the film boost's give-back
        bool film_ = false, filmHeld_ = false, filmRefused_ = false;
        int64_t filmAt_ = 0, filmQuietFrom_ = -1;
        bool sharp_ = false;
        bool play_ = false, playWorld_ = false, playNow_ = false;
        Ended playEnded_ = Ended::PlayStopped;
        Reason filmFor_ = Reason::Movie;   // what the two clocks were last held for
    };
}

namespace loadboost
{
    // ---- whose override Horizon-OC's hoc-clk shows, a clock at a time -------
    //
    // system_switch.cpp asks hoc-clk for the overrides it holds before every
    // raise: an override there is the player's (his overlay's slider), and
    // the boost leaves that clock. But hoc-clk takes an override at its next
    // tick (300 ms by default) and answers the one it had until then, so read
    // right after the boost gave a clock back, it still shows the boost's own
    // rate. On the console the boost gave the CPU back, the level's load
    // began, and 70 ms after the give-back it read its own 1785 MHz as the
    // player's and left the whole load at the console's own clocks (37.4 s
    // instead of 26.9). The film boost's graphics chip and memory are asked of
    // hoc-clk the same way, and are read the same way.
    //
    // So the player's setting is the one hoc-clk showed before the boost
    // raised anything, or one he has set since: a value other than the boost's
    // own, or any value once hoc-clk has been seen without the boost's rate
    // after its give-back. The boost's own rate shown while its give-back has
    // not landed is the boost's, and the player's is still what it was. One
    // of these for each clock the boost takes.
    class PlayersClock
    {
    public:
        // hoc-clk's override of this clock, read before a raise: the override
        // that is the player's (0: none, and the boost may raise).
        uint32_t Before(uint32_t shown)
        {
            if (!read_)
            {
                read_ = true;
                player_ = shown;
            }
            else if (!Leftover(shown)) player_ = shown;
            return player_;
        }
        // What Before would take for the boost's own leftover, for the log.
        bool Leftover(uint32_t shown) const { return pending_ && own_ && shown == own_; }
        // The boost asked hoc-clk for its rate, or for the player's back.
        void Raised(uint32_t own)
        {
            own_ = own;
            pending_ = false;
        }
        void GaveBack() { pending_ = own_ != 0; }
        // hoc-clk's override of this clock read at another moment (every two
        // seconds while a give-back is pending): once it no longer shows the
        // boost's rate, the give-back has landed.
        void Seen(uint32_t shown)
        {
            if (pending_ && shown != own_) pending_ = false;
        }
        bool Pending() const { return pending_; }
        uint32_t Player() const { return player_; }

    private:
        bool read_ = false, pending_ = false;
        uint32_t player_ = 0, own_ = 0;
    };
}

// ---- the runtime's side (load_boost.cpp) -----------------------------------
namespace loadboost
{
    // The title opened a level's loading screen (kernel/files.cpp).
    void LevelLoading();
    // A movie the title opened has its picture and sound (ClassifyMovie, Counted):
    // Sound ones are counted while they are open, Silent ones as they open.
    void MovieOpened(Kind kind);
    void MovieClosed(Kind kind);
    // The renderer finished a frame, and whether it drew the world.
    void WorldFrame(bool world);

    // The process has begun and the boost may run (the player's choice is the
    // console's own, MW2_LOAD_BOOST is not 0): the start-up is under way;
    // `film` says whether the film boost runs beside it (MW2_FILM_BOOST),
    // `sharp` whether the sharper cutscene does (MW2_CUTSCENE_SHARP) and
    // `play` whether performance mode does (MW2_PERFORMANCE).
    // Poll is the rules' tick -- the presenter's, once a pass of its loop on
    // the Switch. Stop: no more raises, the process is ending. Report: the
    // run's total, in the log.
    void Begin(bool film, bool sharp, bool play);
    void Poll();
    void Stop();
    void Report();
    // Whether a CPU raise is held for loading or cinematics rather than
    // ordinary play: what the sound's load cushion follows, from any thread.
    bool Raised();
    // Whether a movie with a picture and a sound track is open now, from any
    // thread, whether or not a boost runs (MW2_FILM_PACE, film_pace.cpp).
    bool SoundMovieOpen();
    // Whether the scene is given an in-engine cutscene's pace now
    // (Machine::SharpScene: in the hand the sharper cutscene holding the
    // graphics chip raised for it, docked the cutscene alone), from any
    // thread: the renderer draws the scene larger while it is
    // (gpu/vulkan/renderer_scene.cpp).
    bool SharpScene();
    // Where there is no clock to set: with MW2_LOAD_BOOST_LOG=1, the rules on
    // a thread of their own, logging what they decide.
    void BeginTrace();
    // The campaign registered a dvar (dvar_register.cpp): `name` and the dvar
    // are guest addresses. The cutscene's and the pause's words are kept.
    void Registered(uint32_t name, uint32_t dvar);
}
