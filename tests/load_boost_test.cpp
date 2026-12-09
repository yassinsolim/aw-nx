// The temporary CPU boost's rules (runtime/load_boost.h), and the film
// boost's beside them, checked on a PC against a console made of three
// rates, driven the way runtime/load_boost.cpp and
// runtime/switch/system_switch.cpp drive them.
//
//   * A recorded run -- the campaign's Induction as the PC logged it (the log
//     times are in the comments): the start-up, the logo movie, the start
//     screen, a level's loading screen with its movie, play with a title card
//     over it, an in-engine cutscene (the world drawn, no movie: the title's
//     own word), a cutscene that takes the screen, play, the HOME menu's
//     close -- raises the CPU at the start-up, the load (and on through the
//     title card over the first world frames), the in-engine cutscene and the
//     movie, gives the console's own back at the menu, at the title card's
//     end and at each cutscene's end, and does nothing else: not in play.
//   * The load boost takes the CPU alone, at MW2_CLOCKS=max's rate and no
//     higher; without the film boost the graphics chip and the memory are
//     never set.
//   * The film boost takes the graphics chip and the memory as well, at
//     MW2_CLOCKS=max's rates, while a movie with sound counts and only in the
//     hand: the logo, the loading screen and the title card after it as one,
//     a cutscene's movie; not the in-engine cutscene, not play, never docked
//     (docking gives them back at once). A clock whose override in
//     Horizon-OC is the player's is left; MW2_FILM_BOOST=0 turns it off.
//   * The sharper cutscene (MW2_CUTSCENE_SHARP) takes the same two clocks by
//     the same hold while an in-engine cutscene counts, in the hand: the
//     title card's raise runs on into the cutscene, a movie over it is no
//     second raise; the scene's flag (loadboost::SharpScene) is on while the
//     cutscene counts and the GPU itself is raised, and off in the pass the
//     cutscene stops counting, before the clocks go back ("the cutscene
//     ended", "the game is paused" after 3 s of a pause, "it took too long"
//     at 240 s, "the console was docked" at once, "the game is not in
//     front"). An override of the player's is left a clock at a time, and
//     the memory alone raised grows no scene. MW2_CUTSCENE_SHARP=0 or the
//     load boost off: the CPU alone, or nothing.
//   * A raise lasts two seconds at least, and a movie that ends as the next
//     begins is one raise. The console's own is back within a second of the
//     last of what asked for the raise.
//   * The player's own choice wins: MW2_CLOCKS=max or oc, or MW2_LOAD_BOOST=0,
//     and no clock is touched. A CPU override of the player's in Horizon-OC
//     is left alone.
//   * A start-up with no menu, a load with no play and a movie that does not
//     end are each held 90 s, 180 s and 180 s at most. The HOME menu in front
//     gives the clock back. A level load while the last level's frames are
//     still drawn waits for play to stop and begin again.
//   * An in-engine cutscene is raised for only while the title says one is
//     on, 240 s at most; a word that stays set is not raised for again until
//     it has been taken back, and play without the word is never raised for.
//     A pause over it (the title's pause menu, its save-device box) gives the
//     CPU back after 3 s, and the cutscene is raised for again when the pause
//     ends, under the same 240 s cap.
//   * What a movie is: Bink's header, the idle trailer, play counted as the
//     renderer counts it.
#include "load_boost.h"

#include <cstdint>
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

    using loadboost::Change;
    using loadboost::Ended;
    using loadboost::Kind;
    using loadboost::Reason;

    // A Mariko console without Horizon-OC: the system's own rates in the hand
    // and docked, and what a set lands on (the table's highest: Nintendo's).
    struct Console
    {
        static constexpr uint32_t kHand[clocks::kModules] = { 1020000000u, 307200000u, 1331200000u };
        static constexpr uint32_t kDocked[clocks::kModules] = { 1020000000u, 768000000u, 1600000000u };
        uint32_t rate[clocks::kModules] = { kHand[0], kHand[1], kHand[2] };
        uint32_t sets[clocks::kModules]{};
        uint32_t most[clocks::kModules] = { 1785000000u, 921600000u, 1600000000u };
        bool docked = false;
        uint32_t raisedDocked = 0;   // sets of the graphics chip or the memory above their docked rates, docked
        uint32_t OwnRate(int module) const { return docked ? kDocked[module] : kHand[module]; }
        void Set(int module, uint32_t hz)
        {
            sets[module]++;
            rate[module] = hz < most[module] ? hz : most[module];
            if (docked && module != clocks::kCpu && rate[module] > kDocked[module]) raisedDocked++;
        }
        // The system's own rates for the mode, set by the system itself.
        void Dock(bool on)
        {
            docked = on;
            rate[clocks::kGpu] = OwnRate(clocks::kGpu);
            rate[clocks::kMemory] = OwnRate(clocks::kMemory);
        }
        bool CpuOwn() const { return rate[clocks::kCpu] == 1020000000u; }
        bool CpuRaised() const { return rate[clocks::kCpu] == 1785000000u; }
        bool FilmOwn() const { return rate[1] == OwnRate(1) && rate[2] == OwnRate(2); }
        bool FilmRaised() const { return rate[1] == 921600000u && rate[2] == 1600000000u; }
        bool Own() const { return CpuOwn() && FilmOwn(); }
        uint32_t Sets() const { return sets[0] + sets[1] + sets[2]; }
    };

    struct Change_
    {
        int64_t ms;
        bool raise;
        std::string why;
    };

    // runtime/load_boost.cpp's Poll and system_switch.cpp's BoostRaise,
    // BoostGiveBack, FilmRaise and FilmGiveBack, on that console: what the
    // runtime knows is set here as the title and the renderer would set it,
    // and Tick is the presenter's pass. `film`: the film boost runs beside the
    // CPU's (MW2_FILM_BOOST); `sharp`: the sharper cutscene does
    // (MW2_CUTSCENE_SHARP); `play`: performance mode does (MW2_PERFORMANCE).
    struct Run
    {
        explicit Run(bool film = false, bool sharp = false, bool play = false) : machine(0, film, sharp, play) {}

        Console console;
        loadboost::Machine machine;
        loadboost::WorldRun world;
        bool enabled = true;
        bool refuse = false;           // the CPU override Horizon-OC holds is the player's
        uint32_t attempts = 0;         // raises asked for, whether made or not
        bool inFocus = true;
        int soundMovies = 0;
        bool cutscene = false;         // the title says an in-engine cutscene has the view
        bool paused = false;           // the title says the game is paused
        uint32_t levelLoads = 0, menuMovies = 0;
        bool held = false;
        uint32_t raises = 0;
        std::vector<Change_> changes;
        // The film boost: the film's clocks whose override in Horizon-OC is the
        // player's (a bit each, load_boost.h's Bit), the raises asked for, the
        // clocks it holds, and its changes.
        uint32_t playersFilm = 0;
        uint32_t filmAttempts = 0, filmRaises = 0, filmTaken = 0;
        std::vector<Change_> filmChanges;
        // loadboost::SharpScene after each pass: the two clocks held for an
        // in-engine cutscene, the graphics chip among them.
        bool sharpScene = false;

        // Horizon-OC's hoc-clk, with `hoc` on (system_switch.cpp's path there):
        // the CPU override asked of it, by the boost or by the player's
        // overlay, and the one its answer shows -- the asked one only from its
        // next tick, every hocTickMs at hocPhaseMs. The CPU runs at the shown
        // one (the console's own with none).
        bool hoc = false;
        uint32_t hocAsked = 0, hocShown = 0, hocBefore = 0;
        int64_t hocTickMs = 300, hocPhaseMs = 0, nextLook = 0;
        loadboost::PlayersClock players;

        void HocTick(int64_t now)
        {
            if ((now - hocPhaseMs) % hocTickMs) return;
            hocShown = hocAsked;
            console.rate[0] = hocShown ? hocShown : 1020000000u;
        }

        void Tick(int64_t now)
        {
            if (!enabled) return;
            // KeepClocks's look every two seconds while a give-back is pending.
            if (hoc && now >= nextLook)
            {
                nextLook = now + 2000;
                if (players.Pending()) players.Seen(hocShown);
            }
            loadboost::Signals s;
            s.now = now;
            s.inFocus = inFocus;
            s.handheld = !console.docked;
            s.playing = world.Playing(now);
            s.worldRecent = world.WorldRecent(now);
            s.movie = soundMovies > 0;
            s.cutscene = cutscene;
            s.paused = paused;
            s.levelLoads = levelLoads;
            s.menuMovies = menuMovies;
            const loadboost::Decision d = machine.Update(s);
            // FilmRaise and FilmGiveBack: each of the film's clocks on its
            // own, one whose override is the player's left as it is.
            if (d.film == Change::Raise)
            {
                filmAttempts++;
                const uint32_t take = loadboost::kFilmModules & ~playersFilm;
                if (!take) machine.FilmRefused();
                else
                {
                    for (const clocks::Module m : { clocks::kGpu, clocks::kMemory })
                        if (take & loadboost::Bit(m)) console.Set(m, loadboost::RateHz(m));
                    filmTaken = take;
                    filmRaises++;
                    filmChanges.push_back({ now, true, loadboost::FilmRaisedFor(d.filmReason) });
                }
            }
            else if (d.film == Change::GiveBack)
            {
                for (const clocks::Module m : { clocks::kGpu, clocks::kMemory })
                    if (filmTaken & loadboost::Bit(m)) console.Set(m, console.OwnRate(m));
                filmTaken = 0;
                filmChanges.push_back({ now, false, loadboost::GivenBackFor(d.filmEnded) });
            }
            sharpScene = machine.SharpScene((filmTaken & loadboost::Bit(clocks::kGpu)) != 0, !console.docked);
            if (d.change == Change::Raise)
            {
                attempts++;
                // BoostRaise: what hoc-clk shows, judged by whose it is.
                if (refuse || (hoc && players.Before(hocShown)))
                {
                    machine.Refused();
                    return;
                }
                if (hoc)
                {
                    hocBefore = players.Player();
                    hocAsked = loadboost::RateHz(loadboost::kModule);
                    players.Raised(hocAsked);
                    nextLook = now + 2000;
                }
                else console.Set(loadboost::kModule, loadboost::RateHz(loadboost::kModule));
                held = true;
                raises++;
                changes.push_back({ now, true, loadboost::RaisedFor(d.reason) });
            }
            else if (d.change == Change::GiveBack)
            {
                // PutClocksBack: hoc-clk's override back to the one before the
                // raise where it is still the boost's (clock_choice.h's UndoHoc).
                if (hoc)
                {
                    if (hocShown == loadboost::RateHz(loadboost::kModule)) hocAsked = hocBefore;
                    players.GaveBack();
                    nextLook = now + 2000;
                }
                else console.Set(loadboost::kModule, 1020000000u);
                held = false;
                changes.push_back({ now, false, loadboost::GivenBackFor(d.ended) });
            }
        }

        // The ways out all come to this (horizon::RestoreClocks).
        void Exit()
        {
            if (held) console.Set(loadboost::kModule, 1020000000u);
            held = false;
            for (const clocks::Module m : { clocks::kGpu, clocks::kMemory })
                if (filmTaken & loadboost::Bit(m)) console.Set(m, console.OwnRate(m));
            filmTaken = 0;
        }

        // The title opens and closes a movie with a picture and a sound track.
        void MovieOpens(Kind kind)
        {
            if (kind == Kind::Sound) soundMovies++;
            else if (kind == Kind::Silent) menuMovies++;
        }
        void MovieCloses(Kind kind)
        {
            if (kind == Kind::Sound && soundMovies) soundMovies--;
        }
        void LevelLoads() { levelLoads++; }
    };

    // Time in 1 ms steps: the renderer's world frames at 60 a second while
    // `world` is on, the presenter's pass every `tickMs` (the Switch's, about
    // a frame; the PC's trace thread, 100 ms).
    struct Clock
    {
        Run& run;
        int64_t tickMs;
        int64_t now = 0;
        bool world = false;
        int64_t nextFrame = 0;

        Clock(Run& r, int64_t tick) : run(r), tickMs(tick) {}

        void To(double seconds)
        {
            const int64_t until = int64_t(seconds * 1000.0 + 0.5);
            while (now <= until)
            {
                if (world && now >= nextFrame)
                {
                    run.world.Frame(now, true);
                    nextFrame = now + 17;
                }
                if (run.hoc) run.HocTick(now);
                if (now % tickMs == 0) run.Tick(now);
                now++;
            }
        }
        void WorldOn(bool on)
        {
            world = on;
            nextFrame = now;
        }
    };

    int64_t Ms(double seconds) { return int64_t(seconds * 1000.0 + 0.5); }

    bool At(const Change_& change, double seconds, double within, bool raise, const char* why)
    {
        return change.raise == raise && change.why == why && change.ms >= Ms(seconds) && change.ms <= Ms(seconds + within);
    }

    std::string Said(const Run& run)
    {
        std::string text;
        for (const Change_& c : run.changes)
            text += (c.raise ? "raise " : "give back ") + c.why + " at " + std::to_string(double(c.ms) / 1000.0) + "; ";
        return text;
    }

    // A Bink header as the title reads it first: 44 bytes.
    std::vector<uint8_t> Bink(const char* marker, uint32_t frames, uint32_t width, uint32_t height, uint32_t tracks)
    {
        std::vector<uint8_t> bytes(44, 0);
        std::memcpy(bytes.data(), marker, 4);
        const auto put = [&](size_t at, uint32_t v) {
            for (int i = 0; i < 4; i++) bytes[at + size_t(i)] = uint8_t(v >> (8 * i));
        };
        put(4, 1000000);
        put(8, frames);
        put(12, 100000);
        put(16, frames);
        put(20, width);
        put(24, height);
        put(28, 30);
        put(32, 1);
        put(36, 0x10);
        put(40, tracks);
        return bytes;
    }

    // ---- the recorded run -------------------------------------------------

    void TheCampaignsInduction(int64_t tickMs)
    {
        const std::string name = "Induction, a pass every " + std::to_string(tickMs) + " ms: ";
        Run run;
        Clock clock(run, tickMs);

        // 0.000 s: the process begins (the PC log's first line).
        clock.To(5.5);
        Check(run.held && run.console.rate[0] == 1785000000u, name + "raised at the start-up");
        // 5.501 s: the logo's movie, 546 frames of Bink 2 with four sound tracks.
        run.MovieOpens(Kind::Sound);
        clock.To(37.896);
        Check(run.held, name + "held through the logo");
        // 37.897 s: the logo's movie ends; 37.900 s: the start screen's loop, a
        // Bink 1 movie with no sound, opens.
        run.MovieCloses(Kind::Sound);
        clock.To(37.899);
        run.MovieOpens(Kind::Silent);
        clock.To(38.3);
        Check(run.held, name + "not given back before the quiet is over");
        // The first menu is held on three seconds (kMenuQuietMs): a level that
        // follows it at once is loaded at the start-up's raise.
        clock.To(40.8);
        Check(run.held, name + "held on at the first menu, for a level that may follow");
        clock.To(41.0);
        Check(!run.held && run.console.CpuOwn(), name + "given back once the menu has been up three seconds: " + Said(run));

        // 47.574 s: the title asks for "seoul_load.bik": the level's loading
        // screen and its movie (3269 frames, sound).
        clock.To(47.5);
        Check(!run.held && run.raises == 1, name + "nothing raised in the menu");
        clock.To(47.573);
        run.LevelLoads();
        run.MovieOpens(Kind::Sound);
        clock.To(47.7);
        Check(run.held, name + "raised for the load");
        clock.To(56.5);
        Check(run.held, name + "held through the load");
        // 56.572 s: the world's first frame (60 a second); 56.586 s: the loading
        // movie closes; 56.649 s: the mission's title card (270 frames, sound)
        // opens over the world.
        clock.To(56.571);
        clock.WorldOn(true);
        clock.To(56.585);
        run.MovieCloses(Kind::Sound);
        clock.To(56.648);
        run.MovieOpens(Kind::Sound);
        // Thirty world frames are play, and the title card, a movie with sound,
        // is still open over them: the raise goes on for it.
        clock.To(58.2);
        Check(run.held && run.raises == 2, name + "held on past play's beginning, for the title card: " + Said(run));
        // 65.7 s: the title card ends. Play, the world drawn, till 120 s.
        clock.To(65.69);
        Check(run.held, name + "held while the title card plays over the world");
        run.MovieCloses(Kind::Sound);
        clock.To(66.5);
        Check(!run.held && run.console.CpuOwn(), name + "given back when the title card ended: " + Said(run));
        // 70.0 s: the title says an in-engine cutscene has the view (the drop
        // pod: the world drawn, no movie open); 110.0 s: it says play.
        clock.To(69.99);
        Check(run.raises == 2 && !run.held, name + "play before the cutscene raises nothing: " + Said(run));
        run.cutscene = true;
        clock.To(70.3);
        Check(run.held && run.raises == 3 && run.console.rate[0] == 1785000000u, name + "raised for the in-engine cutscene: " + Said(run));
        clock.To(109.99);
        Check(run.held && run.raises == 3, name + "held through the in-engine cutscene");
        run.cutscene = false;
        clock.To(110.3);
        Check(run.held, name + "the in-engine cutscene: not given back inside the quiet");
        clock.To(111.0);
        Check(!run.held && run.console.CpuOwn(), name + "given back when the in-engine cutscene ended: " + Said(run));
        clock.To(120.0);
        Check(run.raises == 3 && !run.held, name + "play itself raises nothing: " + Said(run));

        // 120.0 s: a cutscene takes the screen: the world's last frame, a movie
        // with sound.
        clock.WorldOn(false);
        clock.To(120.05);
        run.MovieOpens(Kind::Sound);
        clock.To(121.0);
        Check(run.held, name + "raised for the cutscene");
        clock.To(149.99);
        Check(run.held, name + "held through the cutscene");
        // 150.0 s: it ends, the world is back a moment later.
        run.MovieCloses(Kind::Sound);
        clock.To(150.2);
        clock.WorldOn(true);
        clock.To(150.4);
        Check(run.held, name + "not given back inside the quiet");
        clock.To(151.4);
        Check(!run.held && run.console.CpuOwn(), name + "given back after the cutscene: " + Said(run));
        clock.To(200.0);

        // 200 s: the HOME menu's Close Software.
        run.Exit();
        Check(run.console.Own(), name + "the console's own at exit");

        Check(run.changes.size() == 8, name + "eight changes in all: " + Said(run));
        if (run.changes.size() == 8)
        {
            Check(At(run.changes[0], 0.0, 0.05, true, "the start-up"), name + "first: the start-up: " + Said(run));
            Check(At(run.changes[1], 40.9, 0.2, false, "the menu is up"), name + "second: the menu: " + Said(run));
            Check(At(run.changes[2], 47.574, 0.2, true, "the loading screen"), name + "third: the loading screen: " + Said(run));
            Check(At(run.changes[3], 66.1, 0.4, false, "the movie ended"), name + "fourth: the title card ended: " + Said(run));
            Check(At(run.changes[4], 70.0, 0.2, true, "an in-engine cutscene"), name + "fifth: an in-engine cutscene: " + Said(run));
            Check(At(run.changes[5], 110.5, 0.3, false, "the cutscene ended"), name + "sixth: the cutscene ended: " + Said(run));
            Check(At(run.changes[6], 120.05, 0.2, true, "a movie"), name + "seventh: a movie: " + Said(run));
            Check(At(run.changes[7], 150.5, 0.3, false, "the movie ended"), name + "eighth: the movie ended: " + Said(run));
        }

        // Only the CPU was ever set, at Nintendo's highest and no higher, never
        // Horizon-OC's overclock.
        Check(run.console.sets[1] == 0 && run.console.sets[2] == 0, name + "the graphics chip and the memory never set");
        Check(loadboost::RateHz(loadboost::kModule) == 1785000000u &&
                  loadboost::RateHz(loadboost::kModule) == clocks::kRows[clocks::kCpu].maxHz &&
                  loadboost::RateHz(loadboost::kModule) < clocks::kRows[clocks::kCpu].overclockHz,
              name + "MW2_CLOCKS=max's rate, under the overclock's");
        Check(loadboost::kModule == clocks::kCpu, name + "the CPU is the clock it takes");
        Check(run.console.sets[0] == 8, name + "eight sets of the CPU, one a change");
    }

    void TheGiveBackIsWithinASecond()
    {
        // A cutscene of any length: the console's own is back less than a
        // second after the movie ends, at a pass every 100 ms.
        for (const double length : { 2.5, 12.0, 40.0 })
        {
            Run run;
            // (a Run begins its start-up at 0)
            Clock clock(run, 100);
            clock.WorldOn(true);
            clock.To(70.0);   // started up, in play
            clock.WorldOn(false);
            clock.To(70.6);
            run.MovieOpens(Kind::Sound);
            clock.To(70.6 + length);
            run.MovieCloses(Kind::Sound);
            const int64_t ended = clock.now;
            clock.To(70.6 + length + 3.0);
            const Change_* back = nullptr;
            for (const Change_& c : run.changes)
                if (!c.raise && c.ms >= ended) back = &c;
            const std::string name = "a cutscene of " + std::to_string(length) + " s: ";
            Check(back && back->ms - ended < 1000, name + "given back within a second of its end: " + Said(run));
            Check(back && back->why == "the movie ended", name + "because the movie ended");
        }
    }

    void TheMinimumHold()
    {
        // A movie of a third of a second: raised as it opens, and not given
        // back before two seconds have gone.
        Run run;
        Clock clock(run, 16);
        clock.WorldOn(true);
        clock.To(70.0);
        clock.WorldOn(false);
        clock.To(70.6);
        run.MovieOpens(Kind::Sound);
        clock.To(70.9);
        run.MovieCloses(Kind::Sound);
        clock.To(75.0);
        const Change_* raise = nullptr;
        const Change_* back = nullptr;
        for (const Change_& c : run.changes)
            if (c.ms >= Ms(70.0)) (c.raise ? raise : back) = &c;
        Check(raise && back, "a short movie: one raise and one give-back: " + Said(run));
        if (raise && back)
            Check(back->ms - raise->ms >= loadboost::kMinHoldMs && back->ms - raise->ms < loadboost::kMinHoldMs + 40,
                  "a short movie: held two seconds, no longer: " + std::to_string(back->ms - raise->ms) + " ms");
    }

    void NoFlapping()
    {
        // One movie ends as the next begins, 300 ms apart, a dozen times over:
        // one raise, one give-back, whatever the movies' lengths.
        Run run;
        Clock clock(run, 16);
        clock.WorldOn(true);
        clock.To(70.0);
        clock.WorldOn(false);
        clock.To(70.6);
        double at = 70.6;
        for (int movie = 0; movie < 12; movie++)
        {
            run.MovieOpens(Kind::Sound);
            at += 0.4 + 0.2 * (movie % 3);
            clock.To(at);
            run.MovieCloses(Kind::Sound);
            at += 0.3;
            clock.To(at);
        }
        clock.To(at + 2.0);
        size_t raises = 0, backs = 0;
        for (const Change_& c : run.changes)
            if (c.ms >= Ms(70.0)) (c.raise ? raises : backs)++;
        Check(raises == 1 && backs == 1, "twelve movies, one after another: one raise, one give-back: " + Said(run));

        // A gap of a second between two is two raises, as it should be.
        Run second;
        Clock c2(second, 16);
        c2.WorldOn(true);
        c2.To(70.0);
        c2.WorldOn(false);
        c2.To(70.6);
        second.MovieOpens(Kind::Sound);
        c2.To(75.0);
        second.MovieCloses(Kind::Sound);
        c2.To(77.0);
        second.MovieOpens(Kind::Sound);
        c2.To(80.0);
        second.MovieCloses(Kind::Sound);
        c2.To(83.0);
        size_t n = 0;
        for (const Change_& c : second.changes)
            if (c.ms >= Ms(70.0)) n++;
        Check(n == 4, "two movies two seconds apart: two raises and two give-backs: " + Said(second));
    }

    void ThePlayersOwnChoiceWins()
    {
        Check(loadboost::Enabled(clocks::Parse(nullptr), nullptr), "the console's own, nothing said: on");
        Check(loadboost::Enabled(clocks::Parse("console"), ""), "the console's own, MW2_LOAD_BOOST empty: on");
        Check(loadboost::Enabled(clocks::Parse("0"), "1"), "the console's own, MW2_LOAD_BOOST=1: on");
        Check(!loadboost::Enabled(clocks::Parse(nullptr), "0"), "MW2_LOAD_BOOST=0: off");
        Check(!loadboost::Enabled(clocks::Parse("max"), nullptr), "MW2_CLOCKS=max: off");
        Check(!loadboost::Enabled(clocks::Parse("max"), "1"), "MW2_CLOCKS=max with MW2_LOAD_BOOST=1: off");
        Check(!loadboost::Enabled(clocks::Parse("oc"), nullptr), "MW2_CLOCKS=oc: off");
        Check(!loadboost::Enabled(clocks::Parse("oc"), "1"), "MW2_CLOCKS=oc with MW2_LOAD_BOOST=1: off");
        Check(loadboost::Enabled(clocks::Parse("stock"), nullptr), "0.3.0's stock is the console's own: on");
        Check(loadboost::On(nullptr) && loadboost::On("") && loadboost::On("1") && loadboost::On("yes") && !loadboost::On("0"),
              "MW2_LOAD_BOOST: 0 is off, anything else on");
        Check(loadboost::Known(nullptr) && loadboost::Known("") && loadboost::Known("0") && loadboost::Known("1") &&
                  !loadboost::Known("yes") && !loadboost::Known("off"),
              "MW2_LOAD_BOOST: 0 and 1 are choices, the rest are not");

        // The whole run with the boost off, as the game builds it: no clock is
        // set, however the run goes.
        for (const bool max : { false, true })
        {
            Run run;
            run.enabled = loadboost::Enabled(clocks::Parse(max ? "max" : nullptr), max ? nullptr : "0");
            if (max)
            {
                // The max choice's own set, as clock_choice_test.cpp has it.
                for (int m = 0; m < clocks::kModules; m++)
                    run.console.Set(m, clocks::WantedHz(clocks::Choice::Max, clocks::Module(m), nullptr));
            }
            const uint32_t before = run.console.Sets();
            Clock clock(run, 16);
            run.LevelLoads();
            run.MovieOpens(Kind::Sound);
            clock.To(30.0);
            clock.WorldOn(true);
            clock.To(60.0);
            const std::string name = max ? "MW2_CLOCKS=max, a run: " : "MW2_LOAD_BOOST=0, a run: ";
            Check(run.console.Sets() == before && run.changes.empty(), name + "no clock touched, no line");
            Check(!max || run.console.rate[0] == 1785000000u, name + "the choice's rates stay");
        }
    }

    void TheCpuOverrideThePlayerHolds()
    {
        // Horizon-OC's hoc-clk holds a CPU override the player set: the raise is
        // refused, once, and not tried again until the load is over; no clock set.
        Run run;
        run.refuse = true;
        Clock clock(run, 16);
        clock.To(10.0);
        Check(run.console.Sets() == 0 && !run.held && run.raises == 0, "the player's override: nothing set at the start-up");
        Check(run.attempts == 1, "the player's override: asked once, not every pass: " + std::to_string(run.attempts));
        clock.WorldOn(true);
        clock.To(70.0);
        run.LevelLoads();
        clock.WorldOn(false);
        clock.To(80.0);
        Check(run.console.Sets() == 0, "the player's override: nothing set at the load either, as it is still his");
        Check(run.attempts == 2, "the player's override: asked once at the start-up and once at the load, not every pass: " +
                                     std::to_string(run.attempts));
        // His override is gone before the next movie: that one is raised.
        run.refuse = false;
        clock.WorldOn(true);
        clock.To(100.0);
        clock.WorldOn(false);
        clock.To(100.6);
        run.MovieOpens(Kind::Sound);
        clock.To(102.0);
        Check(run.held && run.console.rate[0] == 1785000000u, "the override gone: the next movie raises it");
    }

    void ALevelRightAfterTheMenu()
    {
        // The console's launch la_c2 (7 Dec): the menu's loop opened at 57.531
        // s and `devmap seoul` opened the level at 58.094. The start-up's raise
        // was given back 70 ms before the level, and the load's was refused.
        // Now the start-up's raise runs on into the load, and is given back
        // when play begins.
        Run run;
        run.hoc = true;
        Clock clock(run, 16);
        clock.To(57.530);
        run.MovieOpens(Kind::Silent);
        clock.To(58.093);
        run.LevelLoads();
        run.MovieOpens(Kind::Sound);
        clock.To(84.0);
        Check(run.held && run.changes.size() == 1 && run.console.rate[0] == 1785000000u,
              "a level 0.56 s after the menu: the start-up's raise held on into the load: " + Said(run));
        run.MovieCloses(Kind::Sound);
        clock.WorldOn(true);
        clock.To(88.0);
        Check(!run.held && run.changes.size() == 2 && run.changes.back().why == "play began",
              "a level 0.56 s after the menu: given back when play began: " + Said(run));
        clock.To(89.0);
        Check(run.hocShown == 0 && run.console.CpuOwn(), "a level 0.56 s after the menu: hoc-clk holds no override after");
    }

    void TheBoostsOwnRateIsNotThePlayers()
    {
        // The give-back is asked of hoc-clk, and a raise 64 ms later reads
        // hoc-clk's answer before its next tick: the boost's own 1785 MHz.
        // That is not the player's, and the load is raised; what is given
        // back after is the player's none, not that leftover.
        {
            Run run;
            run.hoc = true;
            run.hocPhaseMs = 50;            // hoc-clk's ticks at ...350, ...650, ...950 ms
            Clock clock(run, 16);
            clock.To(57.530);
            run.MovieOpens(Kind::Silent);  // the menu; the give-back 3 s on, at 60.544
            clock.To(60.6);
            Check(!run.held && run.changes.size() == 2 && run.hocAsked == 0 && run.hocShown == 1785000000u,
                  "a level 3.07 s after the menu: given back, hoc-clk still shows the boost's rate: " + Said(run));
            run.LevelLoads();               // raised at 60.608, 64 ms after the give-back
            run.MovieOpens(Kind::Sound);
            clock.To(60.62);
            Check(run.held && run.raises == 2 && run.changes.back().why == "the loading screen" &&
                      run.changes.back().ms - run.changes[1].ms < 100,
                  "a level 3.07 s after the menu: the boost's own leftover is not the player's, the load is raised: " +
                      Said(run));
            clock.To(84.0);
            run.MovieCloses(Kind::Sound);
            clock.WorldOn(true);
            clock.To(88.0);
            Check(!run.held && run.hocAsked == 0 && run.hocShown == 0 && run.console.CpuOwn(),
                  "a level 3.07 s after the menu: the player's none put back at play, not the leftover: " + Said(run));
        }
        // The player's own override, set in his overlay: before the game, it is
        // never raised over; set while the boost holds the CPU, it stays his at
        // the give-back and the next raise is refused; set after a give-back
        // has landed, at the boost's very rate, it is his too.
        {
            Run run;
            run.hoc = true;
            run.hocAsked = run.hocShown = 1428000000u;
            Clock clock(run, 16);
            clock.To(30.0);
            Check(!run.held && run.raises == 0 && run.hocShown == 1428000000u,
                  "his override before the game: nothing raised over it: " + Said(run));
        }
        {
            Run run;
            run.hoc = true;
            Clock clock(run, 16);
            clock.To(10.0);
            run.hocAsked = 1428000000u;     // his slider, during the start-up's raise
            run.MovieOpens(Kind::Silent);
            clock.To(20.0);
            Check(!run.held && run.hocShown == 1428000000u, "his override during a raise: left at the give-back: " + Said(run));
            run.LevelLoads();
            clock.To(30.0);
            Check(!run.held && run.raises == 1 && run.hocShown == 1428000000u,
                  "his override during a raise: the next raise is refused: " + Said(run));
        }
        {
            Run run;
            run.hoc = true;
            Clock clock(run, 16);
            clock.To(10.0);
            run.MovieOpens(Kind::Silent);
            clock.To(20.0);
            Check(!run.held && run.hocShown == 0 && !run.players.Pending(), "the give-back landed and was seen: " + Said(run));
            run.hocAsked = 1785000000u;     // his slider, at the boost's very rate
            clock.To(21.0);
            run.LevelLoads();
            clock.To(30.0);
            Check(!run.held && run.raises == 1,
                  "his override at the boost's rate, after a give-back that landed: his: " + Said(run));
        }
    }

    void TheLimits()
    {
        // A start-up that never finds a menu: ninety seconds, then the console's own.
        {
            Run run;
            Clock clock(run, 16);
            clock.To(89.0);
            Check(run.held, "no menu: held at 89 s");
            clock.To(92.0);
            Check(!run.held && !run.changes.empty() && run.changes.back().why == "it took too long" &&
                      run.changes.back().ms >= Ms(90.5) && run.changes.back().ms <= Ms(90.7),
                  "no menu: given back at 90 s, as it took too long: " + Said(run));
            clock.To(400.0);
            Check(run.raises == 1, "no menu: not raised again with nothing new");
        }
        // A load that never reaches play: a hundred and eighty seconds.
        {
            Run run;
            Clock clock(run, 16);
            run.menuMovies++;
            clock.To(40.0);
            run.LevelLoads();
            clock.To(41.0);
            Check(run.held, "a load: held");
            clock.To(219.0);
            Check(run.held, "a load: held at 178 s of it");
            clock.To(223.0);
            Check(!run.held && run.changes.back().why == "it took too long" && run.changes.back().ms >= Ms(220.5) &&
                      run.changes.back().ms <= Ms(220.7),
                  "a load with no play: given back at 180 s: " + Said(run));
            clock.To(500.0);
            Check(run.raises == 1, "a load with no play: not raised again with nothing new");
            // A second load, after: raised.
            run.LevelLoads();
            clock.To(502.0);
            Check(run.held, "a new load after the one given up: raised");
        }
        // A movie that does not end.
        {
            Run run;
            Clock clock(run, 16);
            run.menuMovies++;
            clock.To(40.0);
            run.MovieOpens(Kind::Sound);
            clock.To(41.0);
            Check(run.held, "a movie: held");
            clock.To(225.0);
            Check(!run.held && run.changes.back().why == "it took too long", "a movie that does not end: given back at 180 s: " + Said(run));
            run.MovieCloses(Kind::Sound);
            clock.To(230.0);
            Check(run.raises == 1 && !run.held, "a movie that did not end: no raise again once it has");
            run.MovieOpens(Kind::Sound);
            clock.To(233.0);
            Check(run.held, "the next movie: raised");
        }
    }

    void TheHomeMenuInFront()
    {
        // The HOME menu over a load: the console's own in the next pass (the
        // system suspends the game there: a give-back that waits never runs),
        // and back when the game is in front again and the load is still on.
        Run run;
        Clock clock(run, 16);
        run.menuMovies++;
        clock.To(40.0);
        run.LevelLoads();
        clock.To(45.0);
        Check(run.held, "a load: raised");
        run.inFocus = false;
        clock.To(45.016);
        Check(!run.held && run.changes.back().why == "the game is not in front" && run.console.CpuOwn(),
              "HOME over the load: given back in the next pass: " + Said(run));
        clock.To(60.0);
        Check(!run.held, "HOME over the load: still the console's own");
        run.inFocus = true;
        clock.To(61.0);
        Check(run.held && run.changes.back().raise, "back in front, still loading: raised again: " + Said(run));
        // The HOME menu inside a raise's first two seconds: given back at once
        // all the same.
        Run quick;
        Clock c2(quick, 16);
        quick.menuMovies++;
        c2.To(40.0);
        quick.LevelLoads();
        c2.To(40.3);
        quick.inFocus = false;
        c2.To(40.316);
        Check(!quick.held && quick.changes.back().why == "the game is not in front",
              "HOME inside the minimum hold: given back in the next pass: " + Said(quick));
        c2.To(43.0);
        Check(!quick.held && quick.raises == 1, "HOME inside the minimum hold: not raised behind it: " + Said(quick));
    }

    void ALevelLoadWhileThePlayIsStillDrawn()
    {
        // The next level's load is asked for while the last one's world is
        // still drawn; play has to stop and begin again, or the load would be
        // over as it began.
        Run run;
        Clock clock(run, 16);
        run.menuMovies++;
        clock.WorldOn(true);
        clock.To(60.0);
        Check(!run.held, "in play: the console's own");
        run.LevelLoads();
        clock.To(60.1);
        clock.WorldOn(false);
        clock.To(61.0);
        Check(run.held, "the load asked for as the last frames were drawn: raised");
        clock.To(70.0);
        Check(run.held, "held through the load");
        clock.WorldOn(true);
        clock.To(71.3);
        Check(!run.held, "play again: given back: " + Said(run));
        Check(run.changes.back().why == "play began", "play began");
    }

    void AMovieOverTheWorld()
    {
        // The mission's title card over a level's first seconds, the world
        // drawn under it: raised, and given back within a second of its end.
        Run run;
        Clock clock(run, 16);
        run.menuMovies++;
        clock.WorldOn(true);
        clock.To(60.0);
        Check(!run.held, "in play: the console's own");
        run.MovieOpens(Kind::Sound);
        clock.To(61.0);
        Check(run.held && run.changes.back().why == "a movie", "a sound movie over the world: raised: " + Said(run));
        clock.To(80.0);
        Check(run.held, "held while it plays over the world");
        run.MovieCloses(Kind::Sound);
        clock.To(81.2);
        Check(!run.held && run.changes.back().why == "the movie ended", "its end over the world: given back: " + Said(run));
        // A silent loop over the world raises nothing.
        run.MovieOpens(Kind::Silent);
        clock.To(90.0);
        Check(!run.held && run.raises == 1, "a silent movie over the world raises nothing");
    }

    void AMovieThatStaysOverTheWorld()
    {
        // A title card the title leaves open over a world that is drawn: held
        // 60 s, then the console's own, and not raised again until the next
        // movie.
        {
            Run run;
            Clock clock(run, 16);
            run.menuMovies++;
            clock.WorldOn(true);
            clock.To(60.0);
            run.MovieOpens(Kind::Sound);
            clock.To(61.0);
            Check(run.held, "an open title card: raised");
            clock.To(118.0);
            Check(run.held, "an open title card: held at 58 s of it");
            clock.To(122.0);
            Check(!run.held && run.changes.back().why == "it took too long" && run.changes.back().ms >= Ms(120.4) &&
                      run.changes.back().ms <= Ms(120.7),
                  "an open title card: given back at 60 s over the world: " + Said(run));
            clock.To(200.0);
            Check(run.raises == 1 && !run.held, "an open title card: not raised again");
            run.MovieCloses(Kind::Sound);
            clock.To(201.0);
            run.MovieOpens(Kind::Sound);
            clock.To(202.0);
            Check(run.held, "the next movie: raised");
        }
    }

    void TheStartUpEnds()
    {
        // By the first level load: the start-up's raise goes on as the load's.
        {
            Run run;
            Clock clock(run, 16);
            clock.To(10.0);
            run.LevelLoads();
            clock.To(20.0);
            Check(run.held && run.changes.size() == 1, "start-up into a load: one raise, held: " + Said(run));
            // The HOME menu over it and back: the raise that follows is the load's.
            run.inFocus = false;
            clock.To(21.0);
            Check(!run.held, "start-up into a load, HOME in front: given back");
            run.inFocus = true;
            clock.To(22.0);
            Check(run.held && run.changes.back().raise && run.changes.back().why == "the loading screen",
                  "start-up into a load, HOME gone: raised again, for the loading screen: " + Said(run));
            clock.WorldOn(true);
            clock.To(24.0);
            Check(!run.held && run.changes.back().why == "play began", "start-up into a load into play: given back at play: " + Said(run));
        }
        // By the first play, with no menu seen.
        {
            Run run;
            Clock clock(run, 16);
            clock.To(3.0);
            clock.WorldOn(true);
            clock.To(6.0);
            Check(!run.held && run.changes.back().why == "play began", "start-up into play: given back: " + Said(run));
        }
        // A silent movie later in a run ends nothing and raises nothing.
        {
            Run run;
            Clock clock(run, 16);
            run.menuMovies++;
            clock.To(10.0);
            Check(!run.held, "the menu is up: the console's own");
            run.MovieOpens(Kind::Silent);
            clock.To(20.0);
            Check(!run.held && run.raises == 0, "a silent menu movie raises nothing");
        }
    }

    void WhatAMovieIs()
    {
        // Bink 2 with sound tracks: a logo, a briefing, a cutscene.
        Check(loadboost::ClassifyMovie(Bink("KB2g", 546, 1280, 720, 4).data(), 44) == Kind::Sound, "Bink 2, 720p, four tracks: a movie with sound");
        Check(loadboost::ClassifyMovie(Bink("KB2g", 3269, 1280, 720, 1).data(), 44) == Kind::Sound, "Bink 2, 720p, one track: a movie with sound");
        // Bink 1 with none: the menus' backgrounds.
        Check(loadboost::ClassifyMovie(Bink("BIKi", 205, 1280, 720, 0).data(), 44) == Kind::Silent, "Bink 1, 720p, no tracks: a silent loop");
        Check(loadboost::ClassifyMovie(Bink("KB2g", 40, 512, 720, 0).data(), 44) == Kind::Silent, "Bink 2, no tracks: silent");
        // An intel log: nine tracks and a 16x16 picture.
        Check(loadboost::ClassifyMovie(Bink("BIKi", 992, 16, 16, 9).data(), 44) == Kind::Other, "a 16x16 picture with sound is no cutscene");
        Check(loadboost::ClassifyMovie(Bink("KB2g", 270, 319, 720, 1).data(), 44) == Kind::Other, "under 320 wide: not a movie");
        Check(loadboost::ClassifyMovie(Bink("KB2g", 270, 1280, 179, 1).data(), 44) == Kind::Other, "under 180 high: not a movie");
        Check(loadboost::ClassifyMovie(Bink("XXXX", 270, 1280, 720, 1).data(), 44) == Kind::Other, "not Bink's marker: not a movie");
        Check(loadboost::ClassifyMovie(Bink("KB2g", 270, 1280, 720, 65).data(), 44) == Kind::Other, "65 tracks: not Bink's");
        Check(loadboost::ClassifyMovie(Bink("KB2g", 270, 100000, 720, 1).data(), 44) == Kind::Other, "a width of 100000: not Bink's");
        const std::vector<uint8_t> whole = Bink("KB2g", 546, 1280, 720, 4);
        Check(loadboost::ClassifyMovie(whole.data(), 43) == Kind::Other, "43 bytes are not a header");
        Check(loadboost::ClassifyMovie(nullptr, 44) == Kind::Other, "no bytes");
        Check(loadboost::ClassifyMovie(whole.data(), 4096) == Kind::Sound, "a longer read begins with the header");

        // The title screen's idle trailer, with sound and no world, is not one.
        Check(loadboost::Counted(Kind::Sound, "attract") == Kind::Other, "attract: not counted");
        Check(loadboost::Counted(Kind::Sound, "ATTRACT") == Kind::Other, "ATTRACT: not counted");
        Check(loadboost::Counted(Kind::Sound, "Attract") == Kind::Other, "Attract: not counted");
        Check(loadboost::Counted(Kind::Sound, "attract2") == Kind::Sound, "attract2: counted");
        Check(loadboost::Counted(Kind::Sound, "attrac") == Kind::Sound, "attrac: counted");
        Check(loadboost::Counted(Kind::Sound, "seoul_load") == Kind::Sound, "seoul_load: counted");
        Check(loadboost::Counted(Kind::Sound, "SHG_Logo") == Kind::Sound, "SHG_Logo: counted");
        Check(loadboost::Counted(Kind::Sound, "chyron_text_seoul") == Kind::Sound, "chyron_text_seoul: counted, over the world too");
        Check(loadboost::Counted(Kind::Silent, "attract") == Kind::Silent, "a silent attract stays silent");
        Check(loadboost::Counted(Kind::Sound, "") == Kind::Sound, "no name: as it was");
    }

    void PlayAsTheRendererCountsIt()
    {
        loadboost::WorldRun run;
        for (int frame = 0; frame < 29; frame++) run.Frame(1000 + frame * 17, true);
        Check(!run.Playing(1000 + 29 * 17), "29 world frames are not play");
        run.Frame(1000 + 29 * 17, true);
        Check(run.Playing(1000 + 30 * 17), "thirty are");
        Check(run.Playing(1000 + 29 * 17 + 499), "play 499 ms after the last frame");
        Check(!run.Playing(1000 + 29 * 17 + 500), "half a second without a world frame is not");
        // Frames that draw no world between the world's do not end it.
        for (int frame = 30; frame < 60; frame++)
        {
            run.Frame(1000 + frame * 17, frame % 2 == 0);
            run.Frame(1000 + frame * 17 + 8, false);
        }
        Check(run.Playing(1000 + 59 * 17 + 9), "the interface's frames between the world's");
        // A gap of 600 ms starts the strict run again, but the world is recent.
        Check(run.WorldRecent(1000 + 58 * 17 + 600), "a 600 ms gap can still be a hitch in play");
        run.Frame(1000 + 58 * 17 + 600, true);
        Check(!run.Playing(1000 + 58 * 17 + 601), "after a gap of 600 ms: one frame is not play");
        const int64_t afterGap = 1000 + 58 * 17 + 600;
        for (int frame = 1; frame < 30; frame++) run.Frame(afterGap + frame * 17, true);
        Check(run.Playing(afterGap + 29 * 17), "and thirty more are");
    }

    void AnInEngineCutscene()
    {
        // Play with no word from the title, ten minutes of it: nothing.
        {
            Run run;
            Clock clock(run, 16);
            clock.WorldOn(true);
            clock.To(600.0);
            Check(run.raises == 1 && !run.held, "ten minutes of play, no cutscene said: only the start-up's raise: " + Said(run));
        }
        // Each length: raised as the title says it, given back within a second
        // of the title saying play, and for that reason.
        for (const double length : { 2.5, 47.0, 200.0 })
        {
            Run run;
            Clock clock(run, 100);
            clock.WorldOn(true);
            clock.To(70.0);
            run.cutscene = true;
            clock.To(70.2);
            const std::string name = "an in-engine cutscene of " + std::to_string(length) + " s: ";
            Check(run.held && run.changes.back().why == "an in-engine cutscene", name + "raised within 0.2 s, and said so: " + Said(run));
            clock.To(70.0 + length);
            Check(run.held, name + "held to its end");
            run.cutscene = false;
            const int64_t ended = clock.now;
            clock.To(70.0 + length + 3.0);
            Check(!run.held && !run.changes.back().raise && run.changes.back().ms - ended < 1000 &&
                      run.changes.back().why == "the cutscene ended",
                  name + "given back within a second of its end, because it ended: " + Said(run));
            clock.To(70.0 + length + 120.0);
            Check(run.raises == 2 && !run.held, name + "the play after it raises nothing: " + Said(run));
        }
        // A word the title never takes back (a level whose script leaves it
        // set): 240 s, then the console's own for as long as it stays; raised
        // again only for a cutscene said after it was taken back.
        {
            Run run;
            Clock clock(run, 16);
            clock.WorldOn(true);
            clock.To(70.0);
            run.cutscene = true;
            clock.To(309.9);
            Check(run.held, "a cutscene that does not end: still held at 239.9 s");
            clock.To(311.0);
            Check(!run.held && run.changes.back().why == "it took too long" &&
                      run.changes.back().ms - Ms(70.0) >= loadboost::kCutsceneMaxMs &&
                      run.changes.back().ms - Ms(70.0) < loadboost::kCutsceneMaxMs + 1000,
                  "a cutscene that does not end: given back at 240 s: " + Said(run));
            clock.To(900.0);
            Check(run.raises == 2 && !run.held, "the word still set, ten minutes on: no raise again: " + Said(run));
            run.cutscene = false;
            clock.To(905.0);
            Check(run.raises == 2 && !run.held, "the word taken back: nothing");
            run.cutscene = true;
            clock.To(906.0);
            Check(run.raises == 3 && run.held, "the next cutscene: raised: " + Said(run));
        }
        // The word taken back for 300 ms between two shots: one raise. A gap
        // of two seconds: two.
        {
            Run run;
            Clock clock(run, 16);
            clock.WorldOn(true);
            clock.To(70.0);
            run.cutscene = true;
            clock.To(80.0);
            run.cutscene = false;
            clock.To(80.3);
            run.cutscene = true;
            clock.To(90.0);
            run.cutscene = false;
            clock.To(92.0);
            Check(run.raises == 2 && run.changes.size() == 4, "a 300 ms gap in a cutscene: one raise, one give-back: " + Said(run));
            run.cutscene = true;
            clock.To(95.0);
            run.cutscene = false;
            clock.To(98.0);
            Check(run.raises == 3 && run.changes.size() == 6, "a cutscene two seconds after another: its own raise: " + Said(run));
        }
        // A cutscene of a third of a second is held two seconds, no longer.
        {
            Run run;
            Clock clock(run, 16);
            clock.WorldOn(true);
            clock.To(70.0);
            run.cutscene = true;
            clock.To(70.3);
            run.cutscene = false;
            clock.To(75.0);
            const int64_t held = run.changes.size() == 4 ? run.changes[3].ms - run.changes[2].ms : -1;
            Check(held >= loadboost::kMinHoldMs && held < loadboost::kMinHoldMs + 40,
                  "a short cutscene: held two seconds, no longer: " + std::to_string(held) + " ms");
        }
        // A level that begins in a cutscene: the load's raise goes on through
        // it, one raise, and ends with the cutscene. A movie inside a cutscene
        // is the same raise too.
        {
            Run run;
            Clock clock(run, 16);
            run.menuMovies++;
            clock.To(40.0);
            run.LevelLoads();
            clock.To(50.0);
            run.cutscene = true;       // the script's first lines, the world not yet drawn
            clock.To(52.0);
            clock.WorldOn(true);
            clock.To(60.0);
            Check(run.held && run.raises == 1 && run.changes.size() == 1,
                  "a level that begins in a cutscene: the load's raise goes on: " + Said(run));
            run.MovieOpens(Kind::Sound);
            clock.To(70.0);
            run.MovieCloses(Kind::Sound);
            clock.To(100.0);
            Check(run.held && run.raises == 1 && run.changes.size() == 1, "a movie inside the cutscene: the same raise: " + Said(run));
            run.cutscene = false;
            clock.To(101.0);
            Check(!run.held && run.raises == 1 && run.changes.size() == 2 && run.changes.back().why == "the cutscene ended",
                  "a level that begins in a cutscene: given back when the cutscene ended: " + Said(run));
        }
        // The word left set where no world is drawn (the player quit to the
        // menus in a cutscene): no cutscene, nothing raised; and once it has
        // stood 240 s it is not raised for when a world is drawn under it.
        {
            Run run;
            Clock clock(run, 16);
            run.menuMovies++;
            clock.To(10.0);
            run.cutscene = true;
            clock.To(100.0);
            Check(run.raises == 0 && run.changes.empty(), "the word set in the menus, no world drawn: nothing raised: " + Said(run));
            clock.WorldOn(true);
            clock.To(105.0);
            Check(run.raises == 1 && run.held, "the word set and the world drawn again: raised: " + Said(run));
            clock.WorldOn(false);
            clock.To(107.0);
            Check(!run.held && run.changes.back().why == "the cutscene ended", "the world no longer drawn: given back: " + Said(run));
            clock.To(260.0);
            clock.WorldOn(true);
            clock.To(300.0);
            Check(run.raises == 1 && !run.held, "a word that has stood 240 s: not raised for under a new world: " + Said(run));
        }
        // The HOME menu over a cutscene: the console's own, and raised again
        // when the game is back in front and the cutscene still on.
        {
            Run run;
            Clock clock(run, 16);
            clock.WorldOn(true);
            clock.To(70.0);
            run.cutscene = true;
            clock.To(75.0);
            run.inFocus = false;
            clock.To(76.0);
            Check(!run.held && run.changes.back().why == "the game is not in front", "HOME over a cutscene: given back: " + Said(run));
            run.inFocus = true;
            clock.To(77.0);
            Check(run.held && run.changes.back().why == "an in-engine cutscene", "back in front, the cutscene still on: raised: " + Said(run));
        }
        // The boost off, or the player's own clocks: a cutscene touches nothing.
        {
            Run run;
            run.enabled = loadboost::Enabled(clocks::Parse(nullptr), "0");
            Clock clock(run, 16);
            clock.WorldOn(true);
            run.cutscene = true;
            clock.To(60.0);
            Check(run.console.Sets() == 0 && run.changes.empty(), "MW2_LOAD_BOOST=0, a cutscene: no clock touched, no line");
        }
        // The player's CPU override in Horizon-OC: asked once for a cutscene,
        // not every pass, and again for the next.
        {
            Run run;
            Clock clock(run, 16);
            clock.WorldOn(true);
            clock.To(70.0);
            run.refuse = true;
            const uint32_t before = run.attempts;
            run.cutscene = true;
            clock.To(100.0);
            Check(run.attempts == before + 1 && !run.held, "the player's override, a cutscene: asked once: " + std::to_string(run.attempts - before));
            run.cutscene = false;
            clock.To(105.0);
            run.cutscene = true;
            clock.To(110.0);
            Check(run.attempts == before + 2 && !run.held, "the player's override, the next cutscene: asked once more");
        }
        Check(loadboost::kCutsceneMaxMs == 240'000, "an in-engine cutscene's cap is 240 s");
        Check(std::string(loadboost::RaisedFor(Reason::Cutscene)) == "an in-engine cutscene" &&
                  std::string(loadboost::GivenBackFor(Ended::CutsceneEnded)) == "the cutscene ended",
              "the log's words for a cutscene");
        // The title's word is found by its name, whatever the case, and by
        // nothing that only begins or ends like it.
        Check(loadboost::SameName("ammoCounterHide", loadboost::kCutsceneDvar) &&
                  loadboost::SameName("ammocounterhide", loadboost::kCutsceneDvar) &&
                  loadboost::SameName("AMMOCOUNTERHIDE", loadboost::kCutsceneDvar),
              "the cutscene's dvar is found by its name in any case");
        Check(!loadboost::SameName("ammoCounterHideX", loadboost::kCutsceneDvar) &&
                  !loadboost::SameName("ammoCounter", loadboost::kCutsceneDvar) &&
                  !loadboost::SameName("actionSlotsHide", loadboost::kCutsceneDvar) &&
                  !loadboost::SameName("", loadboost::kCutsceneDvar) && !loadboost::SameName(nullptr, loadboost::kCutsceneDvar),
              "and no other name is it");
    }

    void APauseOverACutscene()
    {
        // The pause menu held 30 s over the drop pod: given back 3 s into the
        // pause (half a second's quiet after the grace), because of it; raised
        // again as the pause ends, the cutscene still on; given back when the
        // cutscene ends.
        for (const int64_t tick : { int64_t(16), int64_t(100) })
        {
            const std::string name = "a pause of 30 s over a cutscene, a pass every " + std::to_string(tick) + " ms: ";
            Run run;
            Clock clock(run, tick);
            clock.WorldOn(true);
            clock.To(70.0);
            run.cutscene = true;
            clock.To(80.0);
            Check(run.held && run.raises == 2, name + "raised for the cutscene: " + Said(run));
            run.paused = true;
            const int64_t pausedAt = clock.now;
            clock.To(82.9);
            Check(run.held && run.changes.size() == 3, name + "held through the grace: " + Said(run));
            clock.To(84.5);
            Check(!run.held && run.changes.size() == 4 && run.changes.back().why == "the game is paused" &&
                      run.changes.back().ms - pausedAt >= loadboost::kPauseGraceMs &&
                      run.changes.back().ms - pausedAt < loadboost::kPauseGraceMs + loadboost::kQuietMs + 3 * tick + 1,
                  name + "given back 3.5 s into the pause, because of it: " + Said(run));
            Check(run.console.CpuOwn(), name + "the console's own CPU in the pause");
            clock.To(110.0);
            Check(!run.held && run.changes.size() == 4, name + "nothing more while the pause lasts: " + Said(run));
            run.paused = false;
            const int64_t resumedAt = clock.now;
            clock.To(110.3);
            Check(run.held && run.raises == 3 && run.changes.back().why == "an in-engine cutscene" &&
                      run.changes.back().ms - resumedAt <= tick,
                  name + "raised again as the pause ends: " + Said(run));
            Check(!run.console.CpuOwn(), name + "the CPU raised after the pause");
            clock.To(130.0);
            run.cutscene = false;
            clock.To(133.0);
            Check(!run.held && run.changes.size() == 6 && run.changes.back().why == "the cutscene ended",
                  name + "given back when the cutscene ends: " + Said(run));
        }
        // A pause shorter than the grace, and one that ends in the half
        // second's quiet after it: no give-back, no second raise.
        for (const double length : { 1.0, 2.9, 3.3 })
        {
            const std::string name = "a pause of " + std::to_string(length) + " s over a cutscene: ";
            Run run;
            Clock clock(run, 16);
            clock.WorldOn(true);
            clock.To(70.0);
            run.cutscene = true;
            clock.To(80.0);
            run.paused = true;
            clock.To(80.0 + length);
            run.paused = false;
            clock.To(90.0);
            Check(run.held && run.raises == 2 && run.changes.size() == 3, name + "one raise, held on: " + Said(run));
        }
        // The save-device box that stays up after the pod until the game is
        // closed: the console's own after 3.5 s, not the 111 s to the cap.
        {
            Run run;
            Clock clock(run, 16);
            clock.WorldOn(true);
            clock.To(70.0);
            run.cutscene = true;
            clock.To(128.0);
            run.paused = true;
            clock.To(300.0);
            Check(!run.held && run.changes.size() == 4 && run.changes.back().why == "the game is paused" &&
                      run.changes.back().ms < Ms(131.6),
                  "a box that stays: given back 3.5 s into it, once: " + Said(run));
            run.inFocus = false;
            clock.To(305.0);
            Check(run.changes.size() == 4, "and HOME over it: nothing more: " + Said(run));
        }
        // The cap is the same: counted from when the cutscene was first said,
        // pauses and all. A pause that ends after it raises nothing; one that
        // ends before it raises again until it.
        {
            Run run;
            Clock clock(run, 16);
            clock.WorldOn(true);
            clock.To(70.0);
            run.cutscene = true;
            clock.To(100.0);
            run.paused = true;
            clock.To(400.0);
            run.paused = false;
            clock.To(410.0);
            Check(!run.held && run.raises == 2 && run.changes.size() == 4,
                  "a pause that ends after the cutscene's cap: not raised again: " + Said(run));
        }
        {
            Run run;
            Clock clock(run, 16);
            clock.WorldOn(true);
            clock.To(70.0);
            run.cutscene = true;
            clock.To(100.0);
            run.paused = true;
            clock.To(200.0);
            run.paused = false;
            clock.To(309.9);
            Check(run.held && run.raises == 3, "a pause that ends before the cap: raised again: " + Said(run));
            clock.To(311.0);
            Check(!run.held && run.changes.back().why == "it took too long" && run.changes.back().ms < Ms(70.0) + loadboost::kCutsceneMaxMs + 1000,
                  "and given back at the cap, 240 s from when it was first said: " + Said(run));
        }
        // A pause in play and over a loading screen: nothing changes. A movie
        // over a world that stands under a pause stands still with it, and is
        // not raised for until the pause is over (AMovieThatStaysOverTheWorld).
        {
            Run run;
            Clock clock(run, 16);
            clock.WorldOn(true);
            clock.To(70.0);
            run.paused = true;
            clock.To(130.0);
            Check(run.raises == 1 && !run.held && run.changes.size() == 2, "a pause in play: nothing: " + Said(run));
            run.MovieOpens(Kind::Sound);
            clock.To(160.0);
            Check(run.raises == 1 && !run.held, "a movie over a world under a pause: nothing raised: " + Said(run));
            run.paused = false;
            clock.To(160.1);
            Check(run.held && run.changes.back().why == "a movie", "the pause over, the movie on: raised: " + Said(run));
            run.MovieCloses(Kind::Sound);
        }
        {
            Run run;
            Clock clock(run, 16);
            run.menuMovies++;
            clock.To(40.0);
            run.LevelLoads();
            run.paused = true;
            clock.To(60.0);
            Check(run.held && run.changes.size() == 1, "a pause said over a loading screen: the load's raise held: " + Said(run));
        }
        // A pause the title says before the cutscene begins (the scene's
        // first lines under the menu): not raised for until the pause ends.
        {
            Run run;
            Clock clock(run, 16);
            clock.WorldOn(true);
            clock.To(70.0);
            run.paused = true;
            clock.To(80.0);
            run.cutscene = true;
            clock.To(90.0);
            Check(!run.held && run.raises == 1, "a cutscene said under a pause: not raised for: " + Said(run));
            run.paused = false;
            clock.To(90.2);
            Check(run.held && run.raises == 2 && run.changes.back().why == "an in-engine cutscene",
                  "the pause over: raised: " + Said(run));
        }
        // The boost off: a pause and a cutscene touch nothing.
        {
            Run run;
            run.enabled = loadboost::Enabled(clocks::Parse(nullptr), "0");
            Clock clock(run, 16);
            clock.WorldOn(true);
            run.cutscene = true;
            clock.To(30.0);
            run.paused = true;
            clock.To(40.0);
            run.paused = false;
            clock.To(50.0);
            Check(run.console.Sets() == 0 && run.changes.empty(), "MW2_LOAD_BOOST=0, a pause over a cutscene: no clock touched");
        }
        Check(loadboost::kPauseGraceMs == 3000, "a pause's grace is 3 s");
        Check(std::string(loadboost::GivenBackFor(Ended::Paused)) == "the game is paused", "the log's words for a pause");
        Check(loadboost::SameName("cl_paused", loadboost::kPausedDvar) && loadboost::SameName("CL_PAUSED", loadboost::kPausedDvar) &&
                  !loadboost::SameName("cl_paused_", loadboost::kPausedDvar) && !loadboost::SameName("cl_force_paused", loadboost::kPausedDvar) &&
                  !loadboost::SameName("sv_paused", loadboost::kPausedDvar),
              "the pause's dvar is found by its name, and no other name is it");
    }

    // ---- the film boost ----------------------------------------------------

    std::string FilmSaid(const Run& run)
    {
        std::string text;
        for (const Change_& c : run.filmChanges)
            text += (c.raise ? "film raise " : "film give back ") + c.why + " at " + std::to_string(double(c.ms) / 1000.0) + "; ";
        return text;
    }

    void TheFilmBoostInInduction(int64_t tickMs)
    {
        // The recorded run of TheCampaignsInduction with the film boost on:
        // the CPU's eight changes as they were, and the graphics chip and the
        // memory raised for the logo, for the loading screen (its film and
        // the load alike) and the title card after it (one raise: 63 ms
        // apart), and for the cutscene's movie; not for the in-engine
        // cutscene, not in play, not at the menu.
        const std::string name = "the film boost in Induction, a pass every " + std::to_string(tickMs) + " ms: ";
        Run run(true);
        Clock clock(run, tickMs);
        clock.To(5.4);
        Check(run.held && run.console.FilmOwn() && run.filmChanges.empty(), name + "the start-up raises the CPU alone");
        run.MovieOpens(Kind::Sound);                  // 5.501 s: the logo
        clock.To(6.0);
        Check(run.console.FilmRaised() && run.console.rate[0] == 1785000000u, name + "the logo: all three raised");
        clock.To(37.896);
        Check(run.console.FilmRaised(), name + "held through the logo");
        run.MovieCloses(Kind::Sound);
        clock.To(37.899);
        run.MovieOpens(Kind::Silent);                 // the start screen's loop
        clock.To(38.6);
        Check(run.console.FilmOwn() && run.held, name + "the logo over: the graphics chip and the memory back, the CPU held"
                                                       " for the menu's three seconds: " + FilmSaid(run));
        clock.To(47.573);
        run.LevelLoads();
        run.MovieOpens(Kind::Sound);                  // seoul_load.bik
        clock.To(48.0);
        Check(run.console.FilmRaised() && run.held, name + "the loading screen: all three raised");
        clock.To(56.571);
        clock.WorldOn(true);
        clock.To(56.585);
        run.MovieCloses(Kind::Sound);
        clock.To(56.648);
        run.MovieOpens(Kind::Sound);                  // the title card, over the world
        clock.To(60.0);
        Check(run.console.FilmRaised() && run.filmRaises == 2, name + "the title card follows the load's movie in the same"
                                                                      " raise: " + FilmSaid(run));
        clock.To(65.69);
        run.MovieCloses(Kind::Sound);
        clock.To(66.5);
        Check(run.console.FilmOwn() && !run.held, name + "the title card over: all three back: " + FilmSaid(run));
        run.cutscene = true;                          // 70 s: the drop pod, no movie
        clock.To(109.99);
        Check(run.held && run.console.FilmOwn() && run.filmRaises == 2,
              name + "the in-engine cutscene raises the CPU alone: " + FilmSaid(run));
        run.cutscene = false;
        clock.To(120.0);
        clock.WorldOn(false);
        clock.To(120.05);
        run.MovieOpens(Kind::Sound);                  // a cutscene's movie
        clock.To(121.0);
        Check(run.console.FilmRaised() && run.filmRaises == 3, name + "a cutscene's movie: all three raised");
        clock.To(149.99);
        run.MovieCloses(Kind::Sound);
        clock.To(150.2);
        clock.WorldOn(true);
        clock.To(151.4);
        Check(run.console.Own(), name + "after the cutscene: the console's own");
        clock.To(200.0);
        run.Exit();
        Check(run.console.Own(), name + "the console's own at exit");

        Check(run.changes.size() == 8, name + "the CPU's eight changes as without the film boost: " + Said(run));
        Check(run.filmChanges.size() == 6, name + "three film raises and three give-backs: " + FilmSaid(run));
        if (run.filmChanges.size() == 6)
        {
            const auto& f = run.filmChanges;
            Check(At(f[0], 5.4, 0.12, true, "a film"), name + "first: the logo: " + FilmSaid(run));
            Check(At(f[1], 38.39, 0.12, false, "the movie ended"), name + "second: the logo ended: " + FilmSaid(run));
            Check(At(f[2], 47.573, 0.1, true, "the loading screen"), name + "third: the loading screen: " + FilmSaid(run));
            Check(At(f[3], 66.18, 0.12, false, "the movie ended"), name + "fourth: the title card ended: " + FilmSaid(run));
            Check(At(f[4], 120.05, 0.1, true, "a film"), name + "fifth: the cutscene's movie: " + FilmSaid(run));
            Check(At(f[5], 150.48, 0.12, false, "the movie ended"), name + "sixth: it ended: " + FilmSaid(run));
        }
        Check(run.console.sets[1] == 6 && run.console.sets[2] == 6, name + "the graphics chip and the memory set at each change");
    }

    void TheFilmBoostForALoad(int64_t tickMs)
    {
        // A load with no movie with sound over it (a checkpoint's restart, a
        // silent loading film, a multiplayer map): the graphics chip and the
        // memory with the CPU from the loading screen until play has begun,
        // and back with it, as for a loading film.
        const std::string name = "a load with no film, a pass every " + std::to_string(tickMs) + " ms: ";
        {
            Run run(true);
            Clock clock(run, tickMs);
            clock.To(1.0);
            run.MovieOpens(Kind::Silent);             // the menu: the start-up ends
            clock.To(10.0);
            Check(!run.held && run.console.Own() && run.filmChanges.empty(),
                  name + "the menu: nothing raised: " + Said(run) + FilmSaid(run));
            run.LevelLoads();                         // 10.0 s: the loading screen, no film with sound
            clock.To(10.0 + double(tickMs) / 1000.0 + 0.001);
            Check(run.held && run.console.FilmRaised() && run.console.rate[0] == 1785000000u,
                  name + "the loading screen: all three raised in the next pass: " + FilmSaid(run));
            clock.To(30.0);
            Check(run.console.FilmRaised() && run.held && run.filmRaises == 1, name + "held through the load");
            clock.WorldOn(true);                      // 30 s: the level's first frames
            clock.To(30.45);
            Check(run.console.FilmRaised() && run.held, name + "held until play has begun, thirty frames on");
            clock.To(31.5);
            Check(run.console.Own() && !run.held, name + "play began: all three back: " + Said(run) + FilmSaid(run));
            Check(run.filmChanges.size() == 2, name + "one film raise and one give-back: " + FilmSaid(run));
            if (run.filmChanges.size() == 2)
            {
                Check(At(run.filmChanges[0], 10.0, 0.11, true, "the loading screen"),
                      name + "raised for the loading screen: " + FilmSaid(run));
                Check(At(run.filmChanges[1], 31.0, 0.2, false, "play began"),
                      name + "given back half a second after play began: " + FilmSaid(run));
            }
            clock.To(60.0);
            Check(run.filmRaises == 1 && run.raises == 2 && run.console.Own(), name + "play raises nothing");
        }
        // A load that never reaches play: given back with the CPU at its cap,
        // and not raised again with nothing new; the next load that reaches
        // play is given back for that.
        {
            Run run(true);
            Clock clock(run, tickMs);
            clock.To(1.0);
            run.MovieOpens(Kind::Silent);
            clock.To(5.0);
            run.LevelLoads();
            clock.To(5.0 + double(loadboost::kLoadMaxMs) / 1000.0 - 1.0);
            Check(run.console.FilmRaised() && run.held, name + "a load with no play: held a second before its cap");
            clock.To(5.0 + double(loadboost::kLoadMaxMs) / 1000.0 + 1.0);
            Check(run.console.Own() && !run.held && !run.filmChanges.empty() &&
                      run.filmChanges.back().why == "it took too long",
                  name + "a load with no play: all three back at its cap: " + FilmSaid(run));
            clock.To(5.0 + double(loadboost::kLoadMaxMs) / 1000.0 + 20.0);
            Check(run.filmRaises == 1 && run.raises == 2, name + "a load with no play: not raised again");
            run.LevelLoads();
            clock.To(5.0 + double(loadboost::kLoadMaxMs) / 1000.0 + 30.0);
            clock.WorldOn(true);
            clock.To(5.0 + double(loadboost::kLoadMaxMs) / 1000.0 + 32.0);
            Check(run.console.Own() && run.filmRaises == 2 && run.filmChanges.back().why == "play began",
                  name + "the next load: given back because play began: " + FilmSaid(run));
        }
        // Docked: the CPU alone, as ever.
        {
            Run run(true);
            run.console.Dock(true);
            Clock clock(run, tickMs);
            clock.To(1.0);
            run.MovieOpens(Kind::Silent);
            clock.To(5.0);
            run.LevelLoads();
            clock.To(20.0);
            Check(run.held && run.filmAttempts == 0 && run.console.sets[1] == 0 && run.console.sets[2] == 0 &&
                      run.console.raisedDocked == 0,
                  name + "docked: the CPU alone for the load: " + FilmSaid(run));
        }
        // The HOME menu in front during the load: all three back in that
        // pass, raised again when the game is in front and still loading.
        {
            Run run(true);
            Clock clock(run, tickMs);
            clock.To(1.0);
            run.MovieOpens(Kind::Silent);
            clock.To(5.0);
            run.LevelLoads();
            clock.To(5.5);
            Check(run.console.FilmRaised() && run.held, name + "HOME: raised before it");
            run.inFocus = false;
            clock.To(5.5 + double(tickMs) / 1000.0 + 0.001);
            Check(run.console.Own() && !run.held && !run.filmChanges.empty() &&
                      run.filmChanges.back().why == "the game is not in front" &&
                      !run.changes.empty() && run.changes.back().why == "the game is not in front",
                  name + "HOME during the load: all three back in the next pass, inside the minimum hold: " +
                      Said(run) + FilmSaid(run));
            run.inFocus = true;
            clock.To(8.0);
            Check(run.console.FilmRaised() && run.held && run.filmRaises == 2,
                  name + "in front again, still loading: raised again: " + FilmSaid(run));
        }
        // The film boost off: the CPU alone.
        {
            Run run(false);
            Clock clock(run, tickMs);
            clock.To(1.0);
            run.MovieOpens(Kind::Silent);
            clock.To(5.0);
            run.LevelLoads();
            clock.To(20.0);
            Check(run.held && run.filmAttempts == 0 && run.console.FilmOwn(),
                  name + "MW2_FILM_BOOST=0: the CPU alone for the load");
        }
    }

    void TheFilmBoostDocked()
    {
        // Docked from the start: the CPU's raises as ever, the graphics chip
        // and the memory never touched.
        {
            Run run(true);
            run.console.Dock(true);
            Clock clock(run, 16);
            run.menuMovies++;
            clock.To(40.0);
            run.LevelLoads();
            run.MovieOpens(Kind::Sound);
            clock.To(60.0);
            run.MovieCloses(Kind::Sound);
            clock.WorldOn(true);
            clock.To(61.0);
            run.MovieOpens(Kind::Sound);
            clock.To(80.0);
            run.MovieCloses(Kind::Sound);
            clock.To(82.0);
            Check(run.raises == 1 && run.held == false && run.filmAttempts == 0 && run.console.sets[1] == 0 &&
                      run.console.sets[2] == 0 && run.console.raisedDocked == 0,
                  "docked: the CPU raised through the load and the title card, the graphics chip and the memory never: " +
                      Said(run) + FilmSaid(run));
        }
        // Docked in the middle of a movie, inside its first two seconds: given
        // back in that pass, and raised again when it is in the hand again
        // and the movie still plays.
        for (const int64_t tick : { int64_t(16), int64_t(100) })
        {
            const std::string name = "docked mid-film, a pass every " + std::to_string(tick) + " ms: ";
            Run run(true);
            Clock clock(run, tick);
            run.menuMovies++;
            clock.To(40.0);
            run.MovieOpens(Kind::Sound);
            clock.To(40.3);
            Check(run.console.FilmRaised(), name + "raised in the hand");
            run.console.Dock(true);
            const int64_t docked = clock.now;
            clock.To(40.3 + double(tick) / 1000.0 + 0.001);
            Check(run.filmChanges.size() == 2 && !run.filmChanges[1].raise && run.filmChanges[1].ms - docked <= tick &&
                      run.filmChanges[1].why == "the console was docked" && run.console.FilmOwn() &&
                      run.console.raisedDocked == 0,
                  name + "given back in the next pass, inside the minimum hold: " + FilmSaid(run));
            clock.To(45.0);
            Check(run.filmRaises == 1 && run.held, name + "not raised docked; the CPU held for the movie");
            run.console.Dock(false);
            clock.To(45.0 + double(tick) / 1000.0 + 0.001);
            Check(run.filmRaises == 2 && run.console.FilmRaised(), name + "in the hand again, the movie on: raised: " + FilmSaid(run));
            clock.To(50.0);
            run.MovieCloses(Kind::Sound);
            clock.To(51.0);
            Check(run.console.Own() && run.filmChanges.back().why == "the movie ended", name + "the movie over: " + FilmSaid(run));
        }
    }

    void TheFilmBoostsSwitch()
    {
        Check(loadboost::FilmOn(nullptr) == loadboost::kFilmByDefault && loadboost::FilmOn("") == loadboost::kFilmByDefault,
              "MW2_FILM_BOOST unset or empty: the default");
        Check(!loadboost::FilmOn("0") && loadboost::FilmOn("1") && loadboost::FilmOn("yes"), "MW2_FILM_BOOST: 0 off, else on");
        Check(loadboost::kFilmByDefault, "the film boost is on by default");
        // Off: a run through a load and two movies sets the CPU alone.
        {
            Run run(false);
            Clock clock(run, 16);
            run.LevelLoads();
            run.MovieOpens(Kind::Sound);
            clock.To(30.0);
            run.MovieCloses(Kind::Sound);
            clock.WorldOn(true);
            clock.To(40.0);
            run.MovieOpens(Kind::Sound);
            clock.To(50.0);
            Check(run.console.sets[1] == 0 && run.console.sets[2] == 0 && run.filmAttempts == 0 && run.raises >= 1,
                  "MW2_FILM_BOOST=0: the CPU alone");
        }
        // MW2_LOAD_BOOST=0 or the player's own clocks: no boost, so no film boost.
        {
            Run run(true);
            run.enabled = false;
            Clock clock(run, 16);
            run.MovieOpens(Kind::Sound);
            clock.To(30.0);
            Check(run.console.Sets() == 0 && run.filmChanges.empty(), "the load boost off: no film boost either");
        }
        // The rates: MW2_CLOCKS=max's, under the overclock's; the CPU is not one of them.
        Check(loadboost::RateHz(clocks::kGpu) == 921600000u && loadboost::RateHz(clocks::kGpu) == clocks::kRows[clocks::kGpu].maxHz &&
                  loadboost::RateHz(clocks::kGpu) < clocks::kRows[clocks::kGpu].overclockHz,
              "the film's GPU rate: Nintendo's highest, 921.6 MHz");
        Check(loadboost::RateHz(clocks::kMemory) == 1600000000u &&
                  loadboost::RateHz(clocks::kMemory) == clocks::kRows[clocks::kMemory].maxHz,
              "the film's memory rate: 1600 MHz");
        Check(loadboost::kFilmModules == (loadboost::Bit(clocks::kGpu) | loadboost::Bit(clocks::kMemory)) &&
                  !(loadboost::kFilmModules & loadboost::Bit(loadboost::kModule)),
              "the film boost takes the graphics chip and the memory, not the CPU");
        Check(std::string(loadboost::GivenBackFor(Ended::Docked)) == "the console was docked", "the log's words for docking");
    }

    void TheFilmClocksThePlayerHolds()
    {
        // Both overrides the player's: the film's raise is refused, asked once
        // a movie and not every pass; the CPU still raised.
        {
            Run run(true);
            run.playersFilm = loadboost::kFilmModules;
            Clock clock(run, 16);
            run.menuMovies++;
            clock.To(40.0);
            run.MovieOpens(Kind::Sound);
            clock.To(60.0);
            Check(run.filmAttempts == 1 && run.console.sets[1] == 0 && run.console.sets[2] == 0 && run.held,
                  "his GPU and memory overrides: asked once, nothing set, the CPU raised: " + std::to_string(run.filmAttempts));
            run.MovieCloses(Kind::Sound);
            clock.To(62.0);
            run.MovieOpens(Kind::Sound);
            clock.To(70.0);
            Check(run.filmAttempts == 2 && run.console.sets[1] == 0, "his overrides, the next movie: asked once more");
        }
        // His GPU override alone: the memory is raised, the GPU left.
        {
            Run run(true);
            run.playersFilm = loadboost::Bit(clocks::kGpu);
            Clock clock(run, 16);
            run.menuMovies++;
            clock.To(40.0);
            run.MovieOpens(Kind::Sound);
            clock.To(45.0);
            Check(run.console.sets[1] == 0 && run.console.rate[2] == 1600000000u,
                  "his GPU override: the memory raised alone");
            run.MovieCloses(Kind::Sound);
            clock.To(46.0);
            Check(run.console.sets[1] == 0 && run.console.rate[2] == 1331200000u, "and given back alone");
        }
        // The boost's own leftover is not the player's, a clock at a time: the
        // GPU's 921.6 MHz shown before hoc-clk's next tick, after a give-back.
        {
            loadboost::PlayersClock gpu;
            Check(gpu.Before(0) == 0, "the GPU: none before the boost");
            gpu.Raised(921600000u);
            gpu.GaveBack();
            Check(gpu.Leftover(921600000u) && gpu.Before(921600000u) == 0, "the GPU: its own rate shown after a give-back is not his");
            gpu.Seen(0);
            Check(!gpu.Pending() && gpu.Before(921600000u) == 921600000u, "the GPU: once seen given back, that rate is his");
        }
    }

    void TheFilmBoostsHolds()
    {
        // A movie of a third of a second: held two seconds, no longer.
        {
            Run run(true);
            Clock clock(run, 16);
            run.menuMovies++;
            clock.WorldOn(true);
            clock.To(70.0);
            clock.WorldOn(false);
            clock.To(70.6);
            run.MovieOpens(Kind::Sound);
            clock.To(70.9);
            run.MovieCloses(Kind::Sound);
            clock.To(75.0);
            const int64_t held = run.filmChanges.size() == 2 ? run.filmChanges[1].ms - run.filmChanges[0].ms : -1;
            Check(held >= loadboost::kMinHoldMs && held < loadboost::kMinHoldMs + 40,
                  "a short film: held two seconds, no longer: " + std::to_string(held) + " ms");
        }
        // Twelve movies 300 ms apart: one raise, one give-back.
        {
            Run run(true);
            Clock clock(run, 16);
            run.menuMovies++;
            clock.To(70.6);
            double at = 70.6;
            for (int movie = 0; movie < 12; movie++)
            {
                run.MovieOpens(Kind::Sound);
                at += 0.4 + 0.2 * (movie % 3);
                clock.To(at);
                run.MovieCloses(Kind::Sound);
                at += 0.3;
                clock.To(at);
            }
            clock.To(at + 2.0);
            Check(run.filmChanges.size() == 2, "twelve films, one after another: one film raise, one give-back: " + FilmSaid(run));
        }
        // The HOME menu over a movie: the film's two clocks and the CPU given
        // back in the next pass (the system suspends the game there), and
        // raised again in front.
        {
            Run run(true);
            Clock clock(run, 16);
            run.menuMovies++;
            clock.To(40.0);
            run.MovieOpens(Kind::Sound);
            clock.To(45.0);
            run.inFocus = false;
            clock.To(45.016);
            Check(run.console.Own() && !run.held && run.filmChanges.back().why == "the game is not in front" &&
                      run.changes.back().why == "the game is not in front",
                  "HOME over a film: all three given back in the next pass: " + FilmSaid(run) + " / " + Said(run));
            run.inFocus = true;
            clock.To(46.5);
            Check(run.console.FilmRaised() && run.filmChanges.back().raise, "back in front, the film on: raised: " + FilmSaid(run));
        }
        // A movie left open over a world: given back at 60 s with the CPU, and
        // not raised again until the next movie.
        {
            Run run(true);
            Clock clock(run, 16);
            run.menuMovies++;
            clock.WorldOn(true);
            clock.To(60.0);
            run.MovieOpens(Kind::Sound);
            clock.To(119.0);
            Check(run.console.FilmRaised(), "a film over the world: raised at 59 s");
            clock.To(121.0);
            Check(run.console.FilmOwn() && run.filmChanges.back().why == "it took too long" && !run.held,
                  "a film over the world: given back at 60 s with the CPU: " + FilmSaid(run));
            clock.To(200.0);
            Check(run.filmRaises == 1, "a film left open: not raised again");
            run.MovieCloses(Kind::Sound);
            clock.To(201.0);
            run.MovieOpens(Kind::Sound);
            clock.To(202.0);
            Check(run.filmRaises == 2 && run.console.FilmRaised(), "the next film: raised");
        }
    }

    void AFilmOverTheWorldUnderABox()
    {
        // A box that holds the level over a film over the world (Atlas's
        // opening on the console): the film stands still under it, so it is
        // given back once the box has stood 3 s and raised again when it goes,
        // and the time under the box is not the film's: 30 s before the box,
        // 40 s under it and 25 s after it are no "took too long".
        for (const int64_t tick : { int64_t(16), int64_t(100) })
        {
            const std::string name = "a film over the world under a box, a pass every " + std::to_string(tick) + " ms: ";
            Run run(true);
            Clock clock(run, tick);
            run.menuMovies++;
            clock.WorldOn(true);
            clock.To(60.0);
            run.MovieOpens(Kind::Sound);
            clock.To(90.0);
            Check(run.held && run.console.FilmRaised(), name + "raised before the box");
            run.paused = true;                        // 90 s: the box
            clock.To(92.9);
            Check(run.held && run.console.FilmRaised(), name + "held for the box's first three seconds");
            clock.To(94.0);
            Check(!run.held && run.console.Own() && run.changes.back().why == "the game is paused" &&
                      run.filmChanges.back().why == "the game is paused",
                  name + "given back 3.5 s into the box: " + Said(run) + FilmSaid(run));
            clock.To(130.0);
            Check(run.raises == 1 && run.filmRaises == 1, name + "nothing raised under the box");
            run.paused = false;                       // 130 s: the box goes, the film goes on
            clock.To(130.0 + double(tick) / 1000.0 + 0.001);
            Check(run.held && run.console.FilmRaised() && run.raises == 2 && run.filmRaises == 2,
                  name + "raised again in the pass the box went: " + Said(run) + FilmSaid(run));
            clock.To(155.0);
            Check(run.held && run.console.FilmRaised(), name + "held 65 s after the film opened, 25 s after the box");
            run.MovieCloses(Kind::Sound);
            clock.To(156.0);
            Check(run.console.Own() && run.changes.back().why == "the movie ended" &&
                      run.filmChanges.back().why == "the movie ended",
                  name + "given back as the film ends: " + Said(run) + FilmSaid(run));
        }
    }

    // ---- the sharper cutscene ----------------------------------------------

    // A level begun and played, the world drawn: the start-up's and the load's
    // raises are over at 60 s.
    void ToPlay(Run& run, Clock& clock)
    {
        run.menuMovies++;
        clock.To(40.0);
        run.LevelLoads();
        clock.To(50.0);
        clock.WorldOn(true);
        clock.To(60.0);
    }

    void TheSharperCutscene(int64_t tickMs)
    {
        // An in-engine cutscene in the hand, the film boost off: the graphics
        // chip and the memory raised as for a movie and the scene's flag on
        // while it counts; the flag off in the pass the word is taken back,
        // the two clocks back within a second, "the cutscene ended"; the
        // CPU's own raise for it as ever.
        const std::string name = "the sharper cutscene, a pass every " + std::to_string(tickMs) + " ms: ";
        Run run(false, true);
        Clock clock(run, tickMs);
        ToPlay(run, clock);
        Check(run.console.FilmOwn() && run.filmChanges.empty() && !run.sharpScene, name + "play: nothing raised");
        run.cutscene = true;
        clock.To(60.2);
        Check(run.console.FilmRaised() && run.sharpScene && run.held,
              name + "the cutscene: all three raised within 0.2 s, the scene's flag on: " + FilmSaid(run));
        clock.To(120.0);
        Check(run.console.FilmRaised() && run.sharpScene && run.filmChanges.size() == 1, name + "held through it");
        run.cutscene = false;
        const int64_t ended = clock.now;
        clock.To(120.0 + double(tickMs) / 1000.0 + 0.002);
        Check(!run.sharpScene && run.console.FilmRaised(),
              name + "the word taken back: the flag off in the next pass, the clocks not yet given back");
        clock.To(121.5);
        Check(run.console.Own() && run.filmChanges.size() == 2, name + "then all three back: " + FilmSaid(run));
        if (run.filmChanges.size() == 2)
        {
            Check(At(run.filmChanges[0], 60.0, 0.2, true, "a sharper cutscene"), name + "raised for a sharper cutscene: " + FilmSaid(run));
            Check(!run.filmChanges[1].raise && run.filmChanges[1].why == "the cutscene ended" &&
                      run.filmChanges[1].ms - ended <= loadboost::kQuietMs + 2 * tickMs,
                  name + "given back within the quiet half second, the cutscene ended: " + FilmSaid(run));
        }
        bool cpu = false;
        for (const Change_& c : run.changes) cpu |= c.raise && c.why == "an in-engine cutscene" && c.ms >= Ms(60.0);
        Check(cpu, name + "the CPU raised for the cutscene as ever: " + Said(run));
        clock.To(200.0);
        Check(run.filmRaises == 1 && run.console.Own() && !run.sharpScene, name + "play after it: nothing");
    }

    void TheSharperCutscenesSwitch()
    {
        Check(loadboost::SharpOn(nullptr) == loadboost::kSharpByDefault && loadboost::SharpOn("") == loadboost::kSharpByDefault,
              "MW2_CUTSCENE_SHARP unset or empty: the default");
        Check(!loadboost::SharpOn("0") && loadboost::SharpOn("1") && loadboost::SharpOn("yes"), "MW2_CUTSCENE_SHARP: 0 off, else on");
        Check(loadboost::kSharpByDefault, "the sharper cutscene is on by default");
        Check(std::string(loadboost::FilmRaisedFor(Reason::Cutscene)) == "a sharper cutscene" &&
                  std::string(loadboost::FilmRaisedFor(Reason::Movie)) == "a film",
              "the log's words for the two raises");
        // Off: the cutscene raises the CPU alone (the film boost's own Induction checks it with the film boost on).
        {
            Run run(true, false);
            Clock clock(run, 16);
            ToPlay(run, clock);
            // The load's own raise, given back as play began (TheFilmBoostForALoad).
            const uint32_t attempts = run.filmAttempts;
            run.cutscene = true;
            clock.To(90.0);
            Check(run.held && run.console.FilmOwn() && run.filmAttempts == attempts && !run.sharpScene,
                  "MW2_CUTSCENE_SHARP=0: the CPU alone for the cutscene");
        }
        // The load boost off (MW2_LOAD_BOOST=0, the player's clocks): nothing.
        {
            Run run(true, true);
            run.enabled = false;
            Clock clock(run, 16);
            ToPlay(run, clock);
            run.cutscene = true;
            clock.To(90.0);
            Check(run.console.Sets() == 0 && run.filmChanges.empty() && !run.sharpScene, "the load boost off: no sharper cutscene");
        }
        // The word in a menu, no world drawn: no cutscene, nothing raised.
        {
            Run run(false, true);
            Clock clock(run, 16);
            run.menuMovies++;
            clock.To(40.0);
            run.cutscene = true;
            clock.To(60.0);
            Check(run.filmAttempts == 0 && !run.sharpScene, "the word with no world drawn: nothing");
        }
    }

    void APauseOverASharperCutscene()
    {
        // The save-device box over it: three seconds held, then the flag off
        // and the two clocks back, "the game is paused"; raised again when the
        // pause ends with the word still said; the 240 s cap from the first
        // word; a word that stays is not raised for again.
        Run run(false, true);
        Clock clock(run, 16);
        ToPlay(run, clock);
        run.cutscene = true;
        clock.To(70.0);
        Check(run.sharpScene && run.console.FilmRaised(), "a pause over it: raised before it");
        run.paused = true;
        clock.To(72.9);
        Check(run.sharpScene && run.console.FilmRaised(), "a pause under three seconds: held");
        clock.To(73.05);
        Check(!run.sharpScene, "three seconds of pause: the flag off");
        clock.To(73.7);
        Check(run.console.FilmOwn() && run.filmChanges.size() == 2 && run.filmChanges[1].why == "the game is paused",
              "then the two clocks back, the game is paused: " + FilmSaid(run));
        clock.To(100.0);
        Check(run.filmRaises == 1 && run.console.FilmOwn() && !run.sharpScene, "not raised while the pause lasts");
        run.paused = false;
        clock.To(100.1);
        Check(run.filmRaises == 2 && run.sharpScene && run.console.FilmRaised() && run.filmChanges.back().why == "a sharper cutscene",
              "the pause over, the word still said: raised again: " + FilmSaid(run));
        clock.To(299.9);
        Check(run.sharpScene, "held to the cap");
        clock.To(300.05);
        Check(!run.sharpScene, "240 s from the first word: the flag off");
        clock.To(300.7);
        Check(run.console.FilmOwn() && !run.filmChanges.empty() && run.filmChanges.back().why == "it took too long",
              "and the clocks back, it took too long: " + FilmSaid(run));
        clock.To(400.0);
        Check(run.filmRaises == 2, "a word that stays: not raised again");
        run.cutscene = false;
        clock.To(401.0);
        run.cutscene = true;
        clock.To(401.2);
        Check(run.filmRaises == 3 && run.sharpScene, "taken back and said again: raised");
    }

    void ASharperCutsceneDockedAndAway()
    {
        // Docked in the middle of it: given back in that pass, inside the
        // minimum hold; never raised docked, while the scene keeps a
        // cutscene's pace (no clock asked for it); raised again in the hand.
        {
            Run run(false, true);
            Clock clock(run, 16);
            ToPlay(run, clock);
            run.cutscene = true;
            clock.To(60.5);
            Check(run.sharpScene && run.console.FilmRaised(), "docked mid-cutscene: raised in the hand");
            run.console.Dock(true);
            clock.To(60.52);
            Check(run.sharpScene && run.filmChanges.size() == 2 && run.filmChanges[1].why == "the console was docked" &&
                      run.console.FilmOwn() && run.console.raisedDocked == 0,
                  "docked: given back in the next pass, the scene keeps a cutscene's pace: " + FilmSaid(run));
            clock.To(70.0);
            Check(run.filmRaises == 1 && run.held && run.sharpScene,
                  "not raised docked; the CPU held for the cutscene, the scene at its pace");
            run.console.Dock(false);
            clock.To(70.02);
            Check(run.filmRaises == 2 && run.sharpScene, "in the hand again: raised: " + FilmSaid(run));
        }
        // Docked from the start: the two clocks never touched.
        {
            Run run(false, true);
            run.console.Dock(true);
            Clock clock(run, 16);
            ToPlay(run, clock);
            run.cutscene = true;
            clock.To(90.0);
            Check(run.filmAttempts == 0 && run.console.sets[1] == 0 && run.console.sets[2] == 0 && run.sharpScene,
                  "docked from the start: nothing for the cutscene but the CPU, and the scene its pace");
            run.cutscene = false;
            clock.To(91.0);
            Check(!run.sharpScene && run.console.FilmOwn(), "docked: the cutscene over, play's pace again");
        }
        // The HOME menu in front: the world stops; given back, the game is not in front.
        {
            Run run(false, true);
            Clock clock(run, 16);
            ToPlay(run, clock);
            run.cutscene = true;
            clock.To(65.0);
            run.inFocus = false;
            clock.WorldOn(false);
            clock.To(65.016);
            Check(run.console.Own() && !run.sharpScene && !run.held && !run.filmChanges.empty() &&
                      run.filmChanges.back().why == "the game is not in front",
                  "HOME over a sharper cutscene: given back in the next pass, the CPU with it: " + FilmSaid(run));
        }
    }

    void TheSharperCutsceneAndThePlayersClocks()
    {
        // His GPU and memory overrides: asked once a cutscene, nothing set, no flag.
        {
            Run run(false, true);
            run.playersFilm = loadboost::kFilmModules;
            Clock clock(run, 16);
            ToPlay(run, clock);
            run.cutscene = true;
            clock.To(90.0);
            Check(run.filmAttempts == 1 && run.console.sets[1] == 0 && run.console.sets[2] == 0 && !run.sharpScene && run.held,
                  "his overrides: asked once, nothing set, the CPU raised");
            run.cutscene = false;
            clock.To(91.0);
            run.cutscene = true;
            clock.To(95.0);
            Check(run.filmAttempts == 2 && !run.sharpScene, "the next cutscene: asked once more");
        }
        // His GPU override alone: the memory raised, and the scene does not
        // grow on the memory alone.
        {
            Run run(false, true);
            run.playersFilm = loadboost::Bit(clocks::kGpu);
            Clock clock(run, 16);
            ToPlay(run, clock);
            run.cutscene = true;
            clock.To(65.0);
            Check(run.console.sets[1] == 0 && run.console.rate[2] == 1600000000u && !run.sharpScene,
                  "his GPU override: the memory raised alone, no flag");
            run.cutscene = false;
            clock.To(66.0);
            Check(run.console.FilmOwn(), "and given back alone");
        }
    }

    void AFilmAndASharperCutscene()
    {
        // The title card over the world, and the cutscene's word as it
        // closes: one raise from the card on, the flag on with the cutscene,
        // given back as the cutscene ends.
        {
            Run run(true, true);
            Clock clock(run, 16);
            run.menuMovies++;
            clock.To(47.573);
            run.LevelLoads();
            run.MovieOpens(Kind::Sound);                  // seoul_load.bik
            clock.To(56.571);
            clock.WorldOn(true);
            clock.To(56.585);
            run.MovieCloses(Kind::Sound);
            clock.To(56.648);
            run.MovieOpens(Kind::Sound);                  // the title card, over the world
            clock.To(65.69);
            Check(run.console.FilmRaised() && !run.sharpScene, "the title card: raised for the film, no flag");
            run.MovieCloses(Kind::Sound);
            clock.To(65.75);
            run.cutscene = true;                          // the pod, as the card closes
            clock.To(66.0);
            Check(run.console.FilmRaised() && run.sharpScene && run.filmRaises == 1,
                  "the card closes into the cutscene: the same raise, the flag on: " + FilmSaid(run));
            clock.To(110.0);
            run.cutscene = false;
            clock.To(111.0);
            Check(run.console.Own() && run.filmChanges.size() == 2 && run.filmChanges[1].why == "the cutscene ended",
                  "given back as the cutscene ends: " + FilmSaid(run));
        }
        // A movie over a sharper cutscene: no second raise; it closes and the
        // cutscene keeps the hold.
        {
            Run run(true, true);
            Clock clock(run, 16);
            ToPlay(run, clock);
            // The load's own raise and give-back come first (TheFilmBoostForALoad).
            const uint32_t raises = run.filmRaises;
            const size_t changes = run.filmChanges.size();
            run.cutscene = true;
            clock.To(62.0);
            run.MovieOpens(Kind::Sound);
            clock.To(70.0);
            Check(run.filmRaises == raises + 1 && run.sharpScene, "a movie over the cutscene: one raise, the flag on");
            run.MovieCloses(Kind::Sound);
            clock.To(75.0);
            Check(run.filmRaises == raises + 1 && run.filmChanges.size() == changes + 1 && run.sharpScene,
                  "the movie closes: the cutscene keeps the hold: " + FilmSaid(run));
            run.cutscene = false;
            clock.To(76.0);
            Check(run.console.Own() && run.filmChanges.size() == changes + 2 &&
                      run.filmChanges[changes + 1].why == "the cutscene ended",
                  "the cutscene ends: given back: " + FilmSaid(run));
        }
    }

    void ThePerformanceModesSwitch()
    {
        Check(!loadboost::PerformanceOn(nullptr) && !loadboost::PerformanceOn("") && !loadboost::PerformanceOn("0"),
              "MW2_PERFORMANCE unset, empty or 0: off");
        Check(loadboost::PerformanceOn("1") && loadboost::PerformanceOn("yes"), "MW2_PERFORMANCE: 1 or anything else, on");
        Check(std::string(loadboost::FilmRaisedFor(Reason::Play)) == "performance mode" &&
                  std::string(loadboost::GivenBackFor(Ended::PlayStopped)) == "play stopped",
              "the log's words for performance mode's raise and its give-back");
        // Off (the default): play raises nothing, with the film boost and the
        // sharper cutscene on.
        {
            Run run(true, true, false);
            Clock clock(run, 16);
            ToPlay(run, clock);
            // The load's own raise was given back as play began (TheFilmBoostForALoad).
            const uint32_t attempts = run.filmAttempts;
            clock.To(300.0);
            Check(run.filmAttempts == attempts && run.console.Own(), "performance mode off: nothing in play");
        }
        // The load boost off (MW2_LOAD_BOOST=0, or the player's MW2_CLOCKS): nothing.
        {
            Run run(false, false, true);
            run.enabled = false;
            Clock clock(run, 16);
            ToPlay(run, clock);
            clock.To(300.0);
            Check(run.console.Sets() == 0 && run.filmChanges.empty(), "the load boost off: no performance mode");
        }
    }

    void PerformanceModeInPlay(int64_t tickMs)
    {
        // Only the ordinary CPU load boost at first; all three clocks held
        // from world qualification through ten minutes of play. The next
        // load takes over the CPU at the same rate, without a clock change.
        const std::string name = "performance mode, a pass every " + std::to_string(tickMs) + " ms: ";
        const double tick = double(tickMs) / 1000.0;
        Run run(false, false, true);
        Clock clock(run, tickMs);
        run.menuMovies++;
        clock.To(40.0);
        Check(run.filmChanges.empty() && run.console.FilmOwn(), name + "the menu: nothing");
        run.LevelLoads();
        clock.To(50.0);
        Check(run.filmChanges.empty() && run.console.FilmOwn() && run.held, name + "the loading screen: the CPU alone");
        clock.WorldOn(true);
        clock.To(51.0);
        Check(run.console.FilmRaised() && run.filmChanges.size() == 1 &&
                  At(run.filmChanges[0], 50.49, tick + 0.01, true, "performance mode"),
              name + "raised for performance mode as play begins: " + FilmSaid(run));
        clock.To(52.5);
        Check(run.console.FilmRaised() && run.console.CpuRaised() && run.held && !run.machine.LoadHeld(),
              name + "the CPU stays raised in play without keeping the audio load cushion: " + Said(run));
        clock.To(650.0);
        Check(run.console.FilmRaised() && run.filmChanges.size() == 1 && run.console.CpuRaised(),
              name + "all three clocks are held through ten minutes of play");
        clock.WorldOn(false);
        run.LevelLoads();
        clock.To(651.5);
        Check(run.console.FilmOwn() && run.filmChanges.size() == 2 && run.filmChanges[1].why == "play stopped" &&
                  run.filmChanges[1].ms - Ms(650.0) <= loadboost::kPlayGapMs + loadboost::kQuietMs + 2 * tickMs,
              name + "the next loading screen: given back within a second, play stopped: " + FilmSaid(run));
        clock.To(700.0);
        Check(run.filmRaises == 1 && run.console.FilmOwn() && run.machine.LoadHeld() && run.console.CpuRaised(),
              name + "only the load's CPU boost in the loading screen");
        clock.WorldOn(true);
        clock.To(701.0);
        Check(run.filmRaises == 2 && run.console.FilmRaised(), name + "the next play: raised again: " + FilmSaid(run));
        run.Exit();
        Check(run.console.Own(), name + "the way out: the console's own");
    }

    void PerformanceModeThroughAWorldGap()
    {
        Run run(false, false, true);
        Clock clock(run, 16);
        ToPlay(run, clock);
        for (int second = 60; second < 64; second += 2)
        {
            clock.WorldOn(false);
            clock.To(second + 1.2);
            Check(run.console.FilmRaised() && run.filmChanges.size() == 1 && run.console.CpuRaised(),
                  "a hitch longer than the strict play gap does not lower the clocks");
            clock.WorldOn(true);
            clock.To(second + 2.0);
        }
        Check(run.console.FilmRaised() && run.filmChanges.size() == 1,
              "the clocks stay raised between successive world hitches");
        clock.WorldOn(false);
        clock.To(68.0);
        Check(run.console.Own() && run.filmChanges.size() == 2 && run.filmChanges.back().why == "play stopped" &&
                  run.changes.back().why == "play stopped",
              "extended world inactivity without a load still gives back the clocks");
        clock.WorldOn(true);
        clock.To(68.2);
        Check(run.console.Own(), "after extended inactivity a few frames do not start performance mode");
        clock.To(69.0);
        Check(run.console.FilmRaised() && run.console.CpuRaised() && run.filmChanges.size() == 3 &&
                  run.changes.back().why == "performance mode",
              "a new world run starts performance mode again");
    }

    void APauseInPerformanceMode()
    {
        // The pause menu (or a box that holds the level) over play: three
        // seconds held, then given back, "the game is paused"; not raised while
        // it lasts; raised again as it ends; a pause under three seconds is no
        // give-back.
        Run run(false, false, true);
        Clock clock(run, 16);
        ToPlay(run, clock);
        run.paused = true;
        clock.To(62.9);
        Check(run.console.FilmRaised() && run.filmChanges.size() == 1, "a pause in play: held under three seconds");
        clock.To(63.7);
        Check(run.console.Own() && run.filmChanges.size() == 2 && run.filmChanges[1].why == "the game is paused" &&
                  run.changes.back().why == "the game is paused" &&
                  run.filmChanges[1].ms <= Ms(63.0) + loadboost::kQuietMs + 3 * 16,
              "three seconds of pause: given back, the game is paused: " + FilmSaid(run));
        clock.To(120.0);
        Check(run.filmRaises == 1 && run.console.Own(), "not raised while the pause lasts");
        run.paused = false;
        clock.To(120.05);
        Check(run.filmRaises == 2 && run.console.FilmRaised() && run.console.CpuRaised() &&
                  run.filmChanges.back().why == "performance mode" && run.changes.back().why == "performance mode",
              "the pause over: raised again at once: " + FilmSaid(run));
        clock.To(130.0);
        run.paused = true;
        clock.To(132.0);
        run.paused = false;
        clock.To(140.0);
        Check(run.filmRaises == 2 && run.filmChanges.size() == 3 && run.console.FilmRaised(),
              "a pause of two seconds: no give-back: " + FilmSaid(run));
    }

    void PerformanceModeDockedAndAway()
    {
        // Docked in play: given back in that pass, inside the minimum hold;
        // never raised docked; raised again in the hand.
        {
            Run run(false, false, true);
            Clock clock(run, 16);
            ToPlay(run, clock);
            run.console.Dock(true);
            clock.To(60.02);
            Check(run.filmChanges.size() == 2 && run.filmChanges[1].why == "the console was docked" &&
                      run.console.Own() && run.console.raisedDocked == 0 && run.changes.back().why == "the console was docked",
                  "docked in play: given back in the next pass: " + FilmSaid(run));
            clock.To(200.0);
            Check(run.filmRaises == 1 && run.console.raisedDocked == 0 && run.console.Own(), "docked play: not raised");
            run.console.Dock(false);
            clock.To(200.02);
            Check(run.filmRaises == 2 && run.console.FilmRaised() && run.console.CpuRaised(),
                  "in the hand again: raised: " + FilmSaid(run));
        }
        // Docked from the start: the two clocks never touched.
        {
            Run run(false, false, true);
            run.console.Dock(true);
            Clock clock(run, 16);
            ToPlay(run, clock);
            clock.To(300.0);
            Check(run.filmAttempts == 0 && run.console.sets[1] == 0 && run.console.sets[2] == 0 && run.console.CpuOwn(),
                  "docked from the start: performance mode sets nothing");
        }
        // The HOME menu in front: the world stops; given back, the game is not
        // in front; back in the game, raised again.
        {
            Run run(false, false, true);
            Clock clock(run, 16);
            ToPlay(run, clock);
            run.inFocus = false;
            clock.WorldOn(false);
            clock.To(60.02);
            Check(run.console.Own() && !run.filmChanges.empty() && run.filmChanges.back().why == "the game is not in front" &&
                      run.changes.back().why == "the game is not in front",
                  "HOME in front of play: given back in the next pass (the system suspends the game at once): " +
                      FilmSaid(run));
            clock.To(90.0);
            Check(run.filmRaises == 1, "not raised behind the HOME menu");
            run.inFocus = true;
            clock.WorldOn(true);
            clock.To(91.0);
            Check(run.filmRaises == 2 && run.console.FilmRaised() && run.console.CpuRaised(),
                  "back in the game: raised again: " + FilmSaid(run));
        }
    }

    void PerformanceModeAndThePlayersClocks()
    {
        {
            Run run(false, false, true);
            run.hoc = true;
            run.hocAsked = run.hocShown = 1428000000u;
            Clock clock(run, 16);
            ToPlay(run, clock);
            clock.To(80.0);
            Check(run.console.FilmRaised() && run.console.rate[clocks::kCpu] == 1428000000u && run.raises == 0,
                  "the player's hoc-clk CPU override stays while performance mode holds the other clocks");
        }
        // His GPU and memory overrides in Horizon-OC: asked once a stretch of
        // play, nothing set; asked again in the next play.
        {
            Run run(false, false, true);
            run.playersFilm = loadboost::kFilmModules;
            Clock clock(run, 16);
            ToPlay(run, clock);
            clock.To(300.0);
            Check(run.filmAttempts == 1 && run.console.sets[1] == 0 && run.console.sets[2] == 0,
                  "his overrides: asked once in play, nothing set");
            clock.WorldOn(false);
            run.LevelLoads();
            clock.To(320.0);
            clock.WorldOn(true);
            clock.To(330.0);
            Check(run.filmAttempts == 2 && run.console.sets[1] == 0 && run.console.sets[2] == 0,
                  "the next play: asked once more, nothing set");
        }
        // His GPU override alone: the memory raised alone, and given back alone.
        {
            Run run(false, false, true);
            run.playersFilm = loadboost::Bit(clocks::kGpu);
            Clock clock(run, 16);
            ToPlay(run, clock);
            Check(run.console.sets[1] == 0 && run.console.rate[2] == 1600000000u, "his GPU override: the memory raised alone");
            run.paused = true;
            clock.To(64.0);
            Check(run.console.FilmOwn() && run.console.sets[1] == 0, "and given back alone");
        }
        // hoc-clk's lag: the pause's give-back is asked of it and play comes
        // back before its next tick, so it still shows the raise's own rate.
        // That is not the player's, who holds none: the raise is made.
        {
            loadboost::PlayersClock gpu;
            Check(gpu.Before(0) == 0, "hoc-clk: no override of the player's before the first raise");
            gpu.Raised(loadboost::RateHz(clocks::kGpu));
            gpu.GaveBack();
            Check(gpu.Leftover(loadboost::RateHz(clocks::kGpu)) && gpu.Before(loadboost::RateHz(clocks::kGpu)) == 0,
                  "hoc-clk's lag after the pause's give-back: the raise's own rate is not the player's");
            gpu.Seen(0);
            Check(!gpu.Pending() && gpu.Before(loadboost::RateHz(clocks::kGpu)) == loadboost::RateHz(clocks::kGpu),
                  "once the give-back has landed, the same rate set in his overlay is his");
        }
    }

    void PerformanceModeWithTheFilmAndTheCutscene()
    {
        // The loading screen's movie, the title card over the first play, the
        // drop pod's in-engine cutscene and play after it: one hold of the two
        // clocks from the loading movie on; the scene's flag with the
        // cutscene alone; the pause after it gives them back.
        Run run(true, true, true);
        Clock clock(run, 16);
        run.menuMovies++;
        clock.To(47.573);
        run.LevelLoads();
        run.MovieOpens(Kind::Sound);                  // seoul_load.bik
        clock.To(56.571);
        Check(run.console.FilmRaised() && run.filmChanges.size() == 1 && run.filmChanges[0].why == "the loading screen",
              "the loading movie: raised for the loading screen: " + FilmSaid(run));
        clock.WorldOn(true);
        clock.To(56.585);
        run.MovieCloses(Kind::Sound);
        clock.To(56.648);
        run.MovieOpens(Kind::Sound);                  // the title card, over the world
        clock.To(65.69);
        run.MovieCloses(Kind::Sound);
        clock.To(65.75);
        run.cutscene = true;                          // the pod
        clock.To(100.0);
        Check(run.filmRaises == 1 && run.sharpScene && run.console.FilmRaised(),
              "the card and the cutscene: the same raise, the flag on: " + FilmSaid(run));
        run.cutscene = false;
        clock.To(110.0);
        Check(run.filmRaises == 1 && run.filmChanges.size() == 1 && !run.sharpScene &&
                  run.console.FilmRaised() && run.console.CpuRaised() && !run.machine.LoadHeld(),
              "play after the cutscene: still the one raise, the flag off: " + FilmSaid(run));
        run.paused = true;
        clock.To(114.0);
        Check(run.console.Own() && run.filmChanges.size() == 2 && run.filmChanges[1].why == "the game is paused",
              "the checkpoint's box: given back, the game is paused: " + FilmSaid(run));
    }
}

int main()
{
    TheCampaignsInduction(16);
    TheCampaignsInduction(100);
    TheGiveBackIsWithinASecond();
    TheMinimumHold();
    NoFlapping();
    ThePlayersOwnChoiceWins();
    TheCpuOverrideThePlayerHolds();
    TheLimits();
    TheHomeMenuInFront();
    ALevelLoadWhileThePlayIsStillDrawn();
    AMovieOverTheWorld();
    AMovieThatStaysOverTheWorld();
    TheStartUpEnds();
    WhatAMovieIs();
    PlayAsTheRendererCountsIt();
    AnInEngineCutscene();
    APauseOverACutscene();
    ALevelRightAfterTheMenu();
    TheBoostsOwnRateIsNotThePlayers();
    TheFilmBoostInInduction(16);
    TheFilmBoostInInduction(100);
    TheFilmBoostForALoad(16);
    TheFilmBoostForALoad(100);
    TheFilmBoostDocked();
    TheFilmBoostsSwitch();
    TheFilmClocksThePlayerHolds();
    TheFilmBoostsHolds();
    AFilmOverTheWorldUnderABox();
    TheSharperCutscene(16);
    TheSharperCutscene(100);
    TheSharperCutscenesSwitch();
    APauseOverASharperCutscene();
    ASharperCutsceneDockedAndAway();
    TheSharperCutsceneAndThePlayersClocks();
    AFilmAndASharperCutscene();
    ThePerformanceModesSwitch();
    PerformanceModeInPlay(16);
    PerformanceModeInPlay(100);
    PerformanceModeThroughAWorldGap();
    APauseInPerformanceMode();
    PerformanceModeDockedAndAway();
    PerformanceModeAndThePlayersClocks();
    PerformanceModeWithTheFilmAndTheCutscene();
    std::printf("load boost: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
