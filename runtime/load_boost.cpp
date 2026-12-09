// The temporary CPU boost's side of the runtime (load_boost.h), and the film
// boost's beside it: what the title's files, the renderer and, in the
// campaign, the title's own cutscene and pause dvars say, gathered into the
// signals the rules read, and the poll that carries a decision out.
//
// On the Switch the poll is the presenter's, once a pass of its loop
// (horizon::Pump, through KeepClocks: its clock code is that thread's); the
// decision is carried out in system_switch.cpp. Elsewhere there is no clock to
// set: MW2_LOAD_BOOST_LOG=1 runs the same rules on a thread of their own and
// logs what they decide, so a PC run shows the boost's moments.
#include "load_boost.h"
#include "env.h"
#include "log.h"
#include "platform.h"
#if defined(MW2_SWITCH)
#include "switch/horizon.h"
#endif
#if defined(AW_TITLE)
// The campaign's words for an in-engine cutscene and for a pause are two of
// the title's dvars: the first kept as the title registers it, the second's
// value as the title writes it (the hooks at the foot of this file).
#include <ppc_recomp_shared.h>
#include "title.h"
#include "guest.h"
#endif

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>

namespace
{
    // What has happened, written by whichever thread saw it.
    std::atomic<uint32_t> g_levelLoads{ 0 }, g_menuMovies{ 0 }, g_soundMovies{ 0 };
    std::mutex g_worldLock;
    loadboost::WorldRun g_world;

    loadboost::Machine* g_machine = nullptr;
    std::atomic<bool> g_stopped{ false };
    std::atomic<bool> g_raised{ false };   // the CPU is held for loading or cinematics (Raised)
    uint32_t g_raises = 0;
    int64_t g_raisedAt = 0, g_heldMs = 0;
    // The film boost's own count, beside the CPU's, and of its raises those
    // for a loading screen, those for a sharper cutscene and those for
    // performance mode.
    uint32_t g_filmRaises = 0, g_loadingRaises = 0, g_sharpRaises = 0, g_playRaises = 0;
    int64_t g_filmRaisedAt = 0, g_filmHeldMs = 0;
    // The film boost's hold took the graphics chip (not only the memory: the
    // GPU's override may be the player's), and the sharper cutscene's scene
    // may grow (SharpScene).
    bool g_filmGpu = false;
    std::atomic<bool> g_sharp{ false };

    // The dvar that says an in-engine cutscene has the view (load_boost.h's
    // kCutsceneDvar), once the title has registered it (Registered); 0 until
    // then, and in the multiplayer, which has no scripted scenes.
    std::atomic<uint32_t> g_cutsceneDvar{ 0 };

    bool CutsceneSaid()
    {
#if defined(T_Dvar_Register) && !defined(AW_TITLE_MP)
        const uint32_t dvar = g_cutsceneDvar.load(std::memory_order_acquire);
        if (!dvar) return false;
        static bool found = false;   // the poll's thread only
        if (!found)
        {
            found = true;
            LOGI("clocks: the load boost reads the title's %s: 1 over a world that is drawn is an in-engine cutscene",
                 loadboost::kCutsceneDvar);
        }
        return *GuestPtr<uint8_t>(dvar + T_DVAR_TYPE) == T_DVAR_BOOL && *GuestPtr<uint8_t>(dvar + T_DVAR_VALUE) != 0;
#else
        return false;
#endif
    }

    // The dvar that says the game is paused (load_boost.h's kPausedDvar),
    // kept the same way.
    std::atomic<uint32_t> g_pausedDvar{ 0 };

    bool PauseSaid()
    {
#if defined(T_Dvar_Register) && defined(T_DVAR_INT) && !defined(AW_TITLE_MP)
        const uint32_t dvar = g_pausedDvar.load(std::memory_order_acquire);
        if (!dvar) return false;
        static bool found = false;   // the poll's thread only
        if (!found)
        {
            found = true;
            LOGI("clocks: the load boost reads the title's %s: a pause of %.0f s over an in-engine cutscene or a movie "
                 "over the level gives the clocks back until the pause is over",
                 loadboost::kPausedDvar, double(loadboost::kPauseGraceMs) / 1000.0);
        }
        return *GuestPtr<uint8_t>(dvar + T_DVAR_TYPE) == T_DVAR_INT && *GuestPtr<be32>(dvar + T_DVAR_VALUE) != 0;
#else
        return false;
#endif
    }

    int64_t NowMs()
    {
        static const auto origin = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - origin).count();
    }

    bool InFront()
    {
#if defined(MW2_SWITCH)
        return horizon::InFocus();
#else
        return true;
#endif
    }

    bool Handheld()
    {
#if defined(MW2_SWITCH)
        return !horizon::Docked();
#else
        return true;
#endif
    }

    bool Raise(loadboost::Reason reason)
    {
#if defined(MW2_SWITCH)
        return horizon::LoadBoost(true, loadboost::RaisedFor(reason), g_raises + 1, 0.0);
#else
        LOGI("clocks: raised for %s (raise %u; this build sets no clock)", loadboost::RaisedFor(reason), g_raises + 1);
        return true;
#endif
    }

    void GiveBack(loadboost::Ended ended, int64_t heldMs)
    {
#if defined(MW2_SWITCH)
        horizon::LoadBoost(false, loadboost::GivenBackFor(ended), g_raises, double(heldMs) / 1000.0);
#else
        LOGI("clocks: given back, %s (raise %u, held %.1f s; this build sets no clock)", loadboost::GivenBackFor(ended),
             g_raises, double(heldMs) / 1000.0);
#endif
    }

    // The clocks the film boost took (load_boost.h's Bit); 0, none.
    uint32_t FilmRaise(loadboost::Reason reason)
    {
#if defined(MW2_SWITCH)
        return horizon::FilmBoost(true, loadboost::FilmRaisedFor(reason), g_filmRaises + 1, 0.0);
#else
        LOGI("clocks: raised for %s (film raise %u; this build sets no clock)", loadboost::FilmRaisedFor(reason),
             g_filmRaises + 1);
        return loadboost::kFilmModules;
#endif
    }

    void FilmGiveBack(loadboost::Ended ended, int64_t heldMs)
    {
#if defined(MW2_SWITCH)
        horizon::FilmBoost(false, loadboost::GivenBackFor(ended), g_filmRaises, double(heldMs) / 1000.0);
#else
        LOGI("clocks: given back, %s (film raise %u, held %.1f s; this build sets no clock)",
             loadboost::GivenBackFor(ended), g_filmRaises, double(heldMs) / 1000.0);
#endif
    }
}

void loadboost::LevelLoading() { g_levelLoads.fetch_add(1, std::memory_order_relaxed); }

void loadboost::MovieOpened(Kind kind)
{
    if (kind == Kind::Sound) g_soundMovies.fetch_add(1, std::memory_order_relaxed);
    else if (kind == Kind::Silent) g_menuMovies.fetch_add(1, std::memory_order_relaxed);
}

void loadboost::MovieClosed(Kind kind)
{
    if (kind != Kind::Sound) return;
    uint32_t open = g_soundMovies.load(std::memory_order_relaxed);
    while (open && !g_soundMovies.compare_exchange_weak(open, open - 1, std::memory_order_relaxed)) {}
}

void loadboost::WorldFrame(bool world)
{
    if (!world) return;
    const int64_t now = NowMs();
    std::lock_guard lock(g_worldLock);
    g_world.Frame(now, true);
}

void loadboost::Begin(bool film, bool sharp, bool play)
{
    if (g_machine) return;
    g_machine = new Machine(NowMs(), film, sharp, play);
    Poll();
}

void loadboost::Stop() { g_stopped.store(true, std::memory_order_relaxed); }

void loadboost::Poll()
{
    if (!g_machine || g_stopped.load(std::memory_order_relaxed)) return;
    Signals signals;
    signals.now = NowMs();
    signals.inFocus = InFront();
    signals.handheld = Handheld();
    {
        std::lock_guard lock(g_worldLock);
        signals.playing = g_world.Playing(signals.now);
        signals.worldRecent = g_world.WorldRecent(signals.now);
    }
    signals.movie = g_soundMovies.load(std::memory_order_relaxed) > 0;
    signals.cutscene = CutsceneSaid();
    signals.paused = PauseSaid();
    signals.levelLoads = g_levelLoads.load(std::memory_order_relaxed);
    signals.menuMovies = g_menuMovies.load(std::memory_order_relaxed);

    const Decision decision = g_machine->Update(signals);
    if (decision.change == Change::Raise)
    {
        if (Raise(decision.reason))
        {
            g_raises++;
            g_raisedAt = signals.now;
        }
        else g_machine->Refused();
    }
    else if (decision.change == Change::GiveBack)
    {
        g_heldMs += decision.heldMs;
        GiveBack(decision.ended, decision.heldMs);
    }
    const bool loadHeld = g_machine->LoadHeld();
    if (loadHeld != g_raised.load(std::memory_order_relaxed))
        g_raised.store(loadHeld, std::memory_order_relaxed);
    if (decision.film == Change::Raise)
    {
        if (const uint32_t taken = FilmRaise(decision.filmReason))
        {
            g_filmRaises++;
            if (decision.filmReason == Reason::Loading) g_loadingRaises++;
            if (decision.filmReason == Reason::Cutscene) g_sharpRaises++;
            if (decision.filmReason == Reason::Play) g_playRaises++;
            g_filmRaisedAt = signals.now;
            g_filmGpu = (taken & Bit(clocks::kGpu)) != 0;
        }
        else g_machine->FilmRefused();
    }
    else if (decision.film == Change::GiveBack)
    {
        g_filmHeldMs += decision.filmHeldMs;
        g_filmGpu = false;
        FilmGiveBack(decision.filmEnded, decision.filmHeldMs);
    }
    // The scene grows in the hand only with the graphics chip itself raised,
    // docked for any in-engine cutscene (Machine::SharpScene).
    g_sharp.store(g_machine->SharpScene(g_filmGpu, signals.handheld), std::memory_order_relaxed);
}

bool loadboost::Raised() { return g_raised.load(std::memory_order_relaxed); }

bool loadboost::SoundMovieOpen() { return g_soundMovies.load(std::memory_order_relaxed) > 0; }

bool loadboost::SharpScene() { return g_sharp.load(std::memory_order_relaxed); }

void loadboost::Report()
{
    if (!g_machine) return;
    // A raise still held is counted to now: the run is ending.
    if (g_raises)
    {
        const int64_t held = g_heldMs + (g_machine->Held() ? NowMs() - g_raisedAt : 0);
        LOGI("clocks: the load boost raised the CPU %u time%s, %.1f s in all", g_raises, g_raises == 1 ? "" : "s",
             double(held) / 1000.0);
    }
    if (g_filmRaises)
    {
        const int64_t held = g_filmHeldMs + (g_machine->FilmHeld() ? NowMs() - g_filmRaisedAt : 0);
        LOGI("clocks: the film boost raised the graphics chip and the memory %u time%s, %.1f s in all (%u of them for a"
             " loading screen, %u for a sharper cutscene, %u for performance mode)", g_filmRaises,
             g_filmRaises == 1 ? "" : "s", double(held) / 1000.0, g_loadingRaises, g_sharpRaises, g_playRaises);
    }
}

void loadboost::BeginTrace()
{
#if !defined(MW2_SWITCH)
    // MW2_LOAD_BOOST_LOG=1: a build with no clock to set runs the rules and
    // logs them.
    if (!env::Flag("MW2_LOAD_BOOST_LOG") || !On(std::getenv("MW2_LOAD_BOOST"))) return;
    const bool film = FilmOn(std::getenv("MW2_FILM_BOOST")), sharp = SharpOn(std::getenv("MW2_CUTSCENE_SHARP")),
               play = PerformanceOn(std::getenv("MW2_PERFORMANCE"));
    LOGI("clocks: MW2_LOAD_BOOST_LOG=1: the load boost's decisions are logged%s%s%s; this build sets no clock",
         film ? ", the film boost's with them" : "", sharp ? ", the sharper cutscene's too" : "",
         play ? ", performance mode's too" : "");
    Begin(film, sharp, play);
    platform::StartThread([](void*) {
        for (;;)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            Poll();
        }
    }, nullptr, 64 * 1024, "load boost");
#endif
}

#if defined(T_Dvar_Register) && !defined(AW_TITLE_MP)
// The title registered a dvar (dvar_register.cpp hooks the routine every
// registration goes through): the ones that are the cutscene's and the
// pause's words are kept as they go by.
void loadboost::Registered(uint32_t name, uint32_t dvar)
{
    if (!name || !dvar) return;
    const char* text = GuestPtr<const char>(name);
    if (loadboost::SameName(text, loadboost::kCutsceneDvar))
        g_cutsceneDvar.store(dvar, std::memory_order_release);
    else if (loadboost::SameName(text, loadboost::kPausedDvar))
        g_pausedDvar.store(dvar, std::memory_order_release);
}
#endif
