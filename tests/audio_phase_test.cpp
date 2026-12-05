// What the player is in the middle of, as the runtime tells it (runtime/audio_phase.h):
// the boot's logo films before any menu, a menu's background, a level's load with
// and without the briefing film over it and its end by the world drawn again, play,
// and a story movie outside play. The sound's counters are kept by these and the
// sink's floor follows them, so a phase that is wrong is a floor held in play or
// not held in a load.
//
// It asserts, so ctest passes or fails; the tracker has no clock of its own, so the
// check says when.
#include "audio_phase.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace
{
    int g_failures = 0;

    void Check(bool ok, const std::string& what)
    {
        if (ok) return;
        g_failures++;
        std::printf("FAILED: %s\n", what.c_str());
    }

    using namespace audio_phase;
    constexpr int64_t kMs = 1'000'000;
    constexpr int64_t kSecond = 1'000'000'000;

    // `frames` world frames, one every 16 ms, from `at`; the time after the last.
    int64_t World(Tracker& t, int64_t at, int frames, bool world = true)
    {
        for (int i = 0; i < frames; i++, at += 16 * kMs) t.WorldFrame(world, at);
        return at;
    }

    void NothingYetIsTheBoot()
    {
        Tracker t;
        Check(t.Now(0) == Phase::Boot, "before anything the game is booting");
        t.FilmOpened("shg_logo.bik");
        Check(t.Now(1 * kSecond) == Phase::Boot, "a logo film before any menu is still the boot");
        t.FilmClosed("shg_logo.bik");
        Check(t.Now(20 * kSecond) == Phase::Boot, "and the boot goes on while nothing else has happened");
    }

    void AMenuBackgroundIsTheMenu()
    {
        Tracker t;
        t.FilmOpened("shg_logo.bik");
        t.FilmClosed("shg_logo.bik");
        t.FilmOpened("sp_menus_bg_start_screen.bik");
        Check(t.Now(21 * kSecond) == Phase::Menu, "a menu's background film is the menu, not a cutscene");
        t.FilmClosed("sp_menus_bg_start_screen.bik");
        t.FilmOpened("sp_menus_bg_main_menu.bik");
        Check(t.Now(30 * kSecond) == Phase::Menu, "the next one too");
        t.FilmClosed("sp_menus_bg_main_menu.bik");
        Check(t.Now(40 * kSecond) == Phase::Menu, "and between them the menu stays");
        Check(t.LastFilm() == "sp_menus_bg_main_menu.bik", "the last film opened is remembered by name");
    }

    void ALoadWithTheBriefingOverItIsACutscene()
    {
        Tracker t;
        t.FilmOpened("sp_menus_bg_main_menu.bik");
        t.LevelLoading(40 * kSecond);
        Check(t.Now(40 * kSecond + 10 * kMs) == Phase::Loading, "a level loading is loading ...");
        t.FilmOpened("dlc1:\\seoul_load.bik");
        Check(t.Now(41 * kSecond) == Phase::Cutscene, "... and with its briefing film open, a cutscene");
        t.FilmClosed("sp_menus_bg_main_menu.bik");
        Check(t.Now(42 * kSecond) == Phase::Cutscene, "the menu's film being let go of changes nothing");
    }

    void ALoadEndsWithTheWorldDrawnAgain()
    {
        Tracker t;
        t.LevelLoading(10 * kSecond);
        // The level being left may still be on the screen: not yet.
        int64_t at = World(t, 10 * kSecond + 10 * kMs, 6);
        Check(t.Now(at) == Phase::Loading, "six world frames in the load's first half second do not end it");
        at = World(t, 10 * kSecond + 600 * kMs, 1);
        Check(t.Now(at) == Phase::Play, "a seventh after half a second does");
    }

    void TheWorldHasToBeDrawnSixInARow()
    {
        Tracker t;
        t.LevelLoading(10 * kSecond);
        int64_t at = World(t, 11 * kSecond, 5);
        at = World(t, at, 1, false);
        at = World(t, at, 5);
        Check(t.Now(at) == Phase::Loading, "world frames broken up by one that is not are not a streak");
        at = World(t, at, 1);
        Check(t.Now(at) == Phase::Play, "six in a row are");
    }

    void APlayThatStopsDrawingIsNotPlay()
    {
        Tracker t;
        t.FilmOpened("sp_menus_bg_main_menu.bik");
        t.LevelLoading(10 * kSecond);
        int64_t at = World(t, 12 * kSecond, 30);
        Check(t.Now(at) == Phase::Play, "the world drawn is play");
        Check(t.Now(at + 900 * kMs) == Phase::Play, "for a second after the last frame of it");
        Check(t.Now(at + 1100 * kMs) == Phase::Menu, "a pause (no world drawn, no film) is the menu again");
        t.FilmOpened("sp_story_movie_01.bik");
        Check(t.Now(at + 1100 * kMs) == Phase::Cutscene, "a story movie outside play is a cutscene");
        t.FilmClosed("sp_story_movie_01.bik");
        Check(t.Now(at + 1200 * kMs) == Phase::Menu, "and it is the menu when it has ended");
    }

    void LetGoOfMoreThanOpenedDoesNotCountBelowNothing()
    {
        Tracker t;
        t.FilmClosed("a.bik");
        t.FilmClosed("sp_menus_bg_a.bik");
        t.FilmOpened("b.bik");
        Check(t.FilmsOpen() == 1, "a film let go of that was never counted opens nothing negative");
    }
}

int main()
{
    NothingYetIsTheBoot();
    AMenuBackgroundIsTheMenu();
    ALoadWithTheBriefingOverItIsACutscene();
    ALoadEndsWithTheWorldDrawnAgain();
    TheWorldHasToBeDrawnSixInARow();
    APlayThatStopsDrawingIsNotPlay();
    LetGoOfMoreThanOpenedDoesNotCountBelowNothing();
    if (g_failures) { std::printf("%d failure(s)\n", g_failures); return 1; }
    std::printf("audio phase: ok\n");
    return 0;
}
