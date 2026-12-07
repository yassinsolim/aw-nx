#pragma once
// The temporary CPU boost: when the game takes the Switch's highest CPU rate
// for itself, and when it gives the console's own back. The rules are here,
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
// MHz, and the console's own comes back when it is over. Play itself stays at
// the console's own clocks.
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
//     at the title screen sees, and not an intel log (16x16).
//   * an in-engine cutscene: the title's own word that a scripted scene has
//     the view (load_boost.cpp says which word and where it is read), for as
//     long as it says so and kCutsceneMaxMs at most. The drop pod of the
//     campaign's first level is one: the world is drawn, no movie is open,
//     and on the console the mixer was late through it at the console's own
//     clocks (about 125-142 s and 155-202 s of a launch).
// Bink's own header says what a movie is: the 44 bytes the title reads first.
//
// The player's own choice wins: with MW2_CLOCKS=max or oc nothing here runs,
// and MW2_LOAD_BOOST=0 turns it off. Never above MW2_CLOCKS=max's rate, never
// Horizon-OC's overclock, and a CPU override the player holds in Horizon-OC is
// left as it is (system_switch.cpp).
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

    // ---- what an in-engine cutscene is ------------------------------------

    // The title's own word for it, in the campaign: the dvar its level
    // scripts set while a scripted scene has the view and the player has no
    // weapon to show a count for, and clear when play begins (a bool: the HUD's
    // ammunition counter hidden). load_boost.cpp keeps the dvar as the title
    // registers it and reads its value at each pass.
    inline constexpr char kCutsceneDvar[] = "ammoCounterHide";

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

    // The one clock it takes, and the rate: MW2_CLOCKS=max's, whatever
    // MW2_CPU_MHZ says (that is for max and oc only).
    inline constexpr clocks::Module kModule = clocks::kCpu;
    inline uint32_t RateHz() { return clocks::WantedHz(clocks::Choice::Max, kModule, nullptr); }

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
    // finishes -- is held this long at most (the console's own card: 22 s).
    inline constexpr int64_t kOverWorldMaxMs = 40'000;
    // An in-engine cutscene: as long as the title says one is on, and this
    // long at most (the campaign's longest scenes are two to three minutes; a
    // level whose script leaves the word set is play, and is not raised for
    // past this).
    inline constexpr int64_t kCutsceneMaxMs = 240'000;

    enum class Reason : uint8_t { None, Start, Loading, Movie, Cutscene };
    enum class Change : uint8_t { None, Raise, GiveBack };
    enum class Ended : uint8_t { PlayBegan, MenuUp, MovieEnded, TookTooLong, OutOfFocus, CutsceneEnded };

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
            case Ended::TookTooLong: return "it took too long";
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
        bool playing = false;      // WorldRun::Playing
        bool movie = false;        // a movie with a picture and a sound track is open
        bool cutscene = false;     // the title says an in-engine cutscene has the view
        uint32_t levelLoads = 0;   // level loading screens opened so far
        uint32_t menuMovies = 0;   // silent movies opened so far
    };

    struct Decision
    {
        Change change = Change::None;
        Reason reason = Reason::None;   // for a raise: what it is for
        Ended ended = Ended::PlayBegan; // for a give-back: why
        int64_t heldMs = 0;             // for a give-back: how long the raise lasted
    };

    class Machine
    {
    public:
        // The process began at `now`: the start-up is under way.
        explicit Machine(int64_t now) : startAt_(now) {}

        Decision Update(const Signals& s)
        {
            // A movie with a sound track counts whether or not the world is
            // drawn under it: the same decode, the same mixer. Over a world
            // being drawn it is held kOverWorldMaxMs at most.
            if (!s.movie)
            {
                movieAt_ = -1;
                overAt_ = -1;
                movieIgnored_ = false;
            }
            else
            {
                if (movieAt_ < 0) movieAt_ = s.now;
                if (!s.playing) overAt_ = -1;
                else if (overAt_ < 0) overAt_ = s.now;
                if (!movieIgnored_ && (s.now - movieAt_ >= kMovieMaxMs || (overAt_ >= 0 && s.now - overAt_ >= kOverWorldMaxMs)))
                {
                    movieIgnored_ = true;
                    ended_ = Ended::TookTooLong;
                }
            }
            const bool movie = s.movie && !movieIgnored_;
            // It stopped being wanted. What comes after this in the same pass
            // -- the menu's movie opening as the logo's closes, play -- is the
            // better reason.
            if (movieNow_ && !movie && !movieIgnored_) ended_ = Ended::MovieEnded;
            movieNow_ = movie;

            // An in-engine cutscene: the title's word for it over a world
            // that is drawn (the word left set in a menu is no cutscene),
            // kCutsceneMaxMs at most from when it was first said; a word that
            // stays is not counted again until it has been taken back.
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
            const bool cutscene = s.cutscene && s.playing && !cutsceneIgnored_;
            if (cutsceneNow_ && !cutscene && !cutsceneIgnored_) ended_ = Ended::CutsceneEnded;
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
                if (loading_ && sawNoPlay_) { loading_ = false; ended_ = Ended::PlayBegan; }
            }
            if (start_ && s.now - startAt_ >= kStartMaxMs) { start_ = false; ended_ = Ended::TookTooLong; }
            if (loading_ && s.now - loadAt_ >= kLoadMaxMs) { loading_ = false; ended_ = Ended::TookTooLong; }

            const Reason reason = start_ ? Reason::Start : loading_ ? Reason::Loading
                                : movieNow_ ? Reason::Movie : cutsceneNow_ ? Reason::Cutscene : Reason::None;
            // A raise that could not be carried out is not tried again until
            // what asked for it is over.
            if (reason == Reason::None) refused_ = false;
            const bool wanted = reason != Reason::None && s.inFocus && !refused_;

            Decision decision;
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
            if (s.now - quietFrom_ < quiet || s.now - raisedAt_ < kMinHoldMs) return decision;
            held_ = false;
            menuQuiet_ = false;
            decision.change = Change::GiveBack;
            decision.ended = reason != Reason::None && !s.inFocus ? Ended::OutOfFocus : ended_;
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

        bool Held() const { return held_; }

    private:
        int64_t startAt_;
        bool start_ = true;
        bool loading_ = false, sawNoPlay_ = false;
        int64_t loadAt_ = 0;
        uint32_t loads_ = 0, menus_ = 0;
        bool movieNow_ = false, movieIgnored_ = false;
        int64_t movieAt_ = -1, overAt_ = -1;
        bool cutsceneNow_ = false, cutsceneIgnored_ = false;
        int64_t cutsceneAt_ = -1;
        bool held_ = false, refused_ = false, menuQuiet_ = false;
        int64_t raisedAt_ = 0, quietFrom_ = -1;
        Ended ended_ = Ended::PlayBegan;
    };
}

namespace loadboost
{
    // ---- whose CPU override Horizon-OC's hoc-clk shows ----------------------
    //
    // system_switch.cpp asks hoc-clk for the overrides it holds before every
    // raise: a CPU override there is the player's (his overlay's slider), and
    // the boost leaves it. But hoc-clk takes an override at its next tick (300
    // ms by default) and answers the one it had until then, so read right
    // after the boost gave the CPU back, it still shows the boost's own rate.
    // On the console the boost gave back, the level's load began, and 70 ms
    // after the give-back it read its own 1785 MHz as the player's and left
    // the whole load at the console's own clocks (37.4 s instead of 26.9).
    //
    // So the player's setting is the one hoc-clk showed before the boost
    // raised anything, or one he has set since: a value other than the boost's
    // own, or any value once hoc-clk has been seen without the boost's rate
    // after its give-back. The boost's own rate shown while its give-back has
    // not landed is the boost's, and the player's is still what it was.
    class PlayersCpu
    {
    public:
        // hoc-clk's CPU override, read before a raise: the override that is the
        // player's (0: none, and the boost may raise).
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
        // hoc-clk's CPU override read at another moment (every two seconds
        // while a give-back is pending): once it no longer shows the boost's
        // rate, the give-back has landed.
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
    // console's own, MW2_LOAD_BOOST is not 0): the start-up is under way.
    // Poll is the rules' tick -- the presenter's, once a pass of its loop on
    // the Switch. Stop: no more raises, the process is ending. Report: the
    // run's total, in the log.
    void Begin();
    void Poll();
    void Stop();
    void Report();
    // Whether a raise is held now, from any thread: what the sound's load
    // cushion follows (MW2_AUDIO_LOAD_CUSHION, switch/audio_switch.cpp).
    bool Raised();
    // Where there is no clock to set: with MW2_LOAD_BOOST_LOG=1, the rules on
    // a thread of their own, logging what they decide.
    void BeginTrace();
}
