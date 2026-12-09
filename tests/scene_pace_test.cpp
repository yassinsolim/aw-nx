// What a frame of play gives the graphics chip on the Switch, and how far the
// scene may grow in it (runtime/scene_pace.h), with no device: windows of play
// as the console measured them (December 2026) are fed to the rule.
//
//   * A window whose frames the chip held up nothing of is its own period: the
//     street's garage view, a frame every 30 ms with the chip at 22 and the
//     renderer's thread at 23, gives the chip 30 ms, not the thread's 23.
//   * One the chip held up (the renderer waited for it, or it was at work
//     nineteen twentieths of the period) is its period less that wait, and
//     never less than the thread's own time: the chip-bound street is given
//     less than it takes, so the scene comes down.
//   * The pace is the median of five windows: one stalled window (a texture's
//     upload, a level's stream) does not move it; it is at least the display's
//     period and at most a twentieth of a second.
//   * The chip's time at another share grows by the share measured to be its
//     pixels alone; at that share the garage view would be drawn at 70 to 76%
//     of the scene's width in its 30 ms, where the careful half kept it at
//     58%, and the chip-bound views stay where they are.
#include "scene_pace.h"

#include <cmath>
#include <cstdio>
#include <string>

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

    bool Near(double a, double b, double within = 1e-6) { return std::fabs(a - b) <= within; }

    constexpr double kMs = 1e6;
    constexpr double kDisplay = 1e9 / 60.0;

    scene_pace::Window Window(double periodMs, double chipMs, double ownMs, double waitMs)
    {
        scene_pace::Window window;
        window.periodNs = periodMs * kMs;
        window.chipNs = chipMs * kMs;
        window.ownNs = ownMs * kMs;
        window.chipWaitNs = waitMs * kMs;
        return window;
    }

    // The scene's shares as the renderer has them (renderer_state.h).
    constexpr double kShares[] = { 1.0, 0.92, 0.84, 0.76, 0.70, 0.64, 0.58 };
    constexpr int kFloor = 6;

    // How far up the steps a view whose chip takes `chipMs` at the floor goes
    // with `givenMs` a frame, as renderer_scene.cpp steps it: up while the
    // step above, estimated with `pixels` from the time measured at the step
    // it is at, would take under `room` of what is given. The time measured
    // at a step is the view's own: `own` of it at the floor grows with the
    // pixels.
    int Reached(double chipMs, double givenMs, double pixels, double own, double room = scene_pace::kRoom)
    {
        int level = kFloor;
        while (level > 0)
        {
            const double measured = scene_pace::At(chipMs, kShares[kFloor], kShares[level], own);
            const double above = scene_pace::At(measured, kShares[level], kShares[level - 1], pixels);
            if (above >= room * givenMs) break;
            level--;
        }
        return level;
    }

    void TheFreePeriod()
    {
        // The garage view (NxLoadBoost's q_lin, this branch's b_s1): nothing held.
        const scene_pace::Window garage = Window(30.3, 22.1, 23.0, 0.0);
        Check(!scene_pace::ChipHeld(garage), "the garage view: the chip held nothing up");
        Check(Near(scene_pace::Free(garage), 30.3 * kMs), "the garage view: its own period");
        // The street's pit view at the console's own clocks: the chip at work
        // all of the period.
        const scene_pace::Window pit = Window(39.0, 38.8, 36.4, 0.4);
        Check(scene_pace::ChipHeld(pit), "the pit view: the chip at work 99% of the period");
        Check(Near(scene_pace::Free(pit), 38.6 * kMs), "the pit view: the period less the wait");
        Check(scene_pace::Free(pit) < pit.chipNs, "the pit view: given less than the chip takes");
        // Under the checkpoint's dialog (NxPlayDeep3's d3_i1): the renderer
        // waits 17.9 ms a frame for the chip.
        const scene_pace::Window held = Window(39.3, 39.3, 21.3, 17.9);
        Check(scene_pace::ChipHeld(held), "the dialog's frame: held");
        Check(Near(scene_pace::Free(held), 21.4 * kMs, 1e3), "the dialog's frame: the period less the wait");
        // The wait is more than the period less the thread's own: the thread's own.
        const scene_pace::Window odd = Window(20.0, 19.0, 15.0, 10.0);
        Check(Near(scene_pace::Free(odd), 15.0 * kMs), "never under the renderer's own time");
        // A wait of a thirtieth of the period is no wait; more is.
        Check(!scene_pace::ChipHeld(Window(30.0, 20.0, 20.0, 0.99)), "a wait under a thirtieth: not held");
        Check(scene_pace::ChipHeld(Window(30.0, 20.0, 20.0, 1.01)), "a wait over a thirtieth: held");
    }

    void TheMedian()
    {
        scene_pace::Pace pace;
        Check(pace.Median() == 0 && Near(pace.Given(kDisplay), kDisplay), "before a window: the display's period");
        for (int i = 0; i < 4; i++) pace.Feed(Window(30.0, 22.0, 23.0, 0.0));
        // A window of a stall: five seconds for ten frames.
        pace.Feed(Window(500.0, 22.0, 23.0, 0.0));
        Check(Near(pace.Median(), 30.0 * kMs), "one stalled window does not move the pace");
        Check(Near(pace.Given(kDisplay), 30.0 * kMs), "the garage view is given its 30 ms");
        // Five windows of a slower pace: it follows, up to a twentieth of a second.
        for (int i = 0; i < 5; i++) pace.Feed(Window(80.0, 22.0, 23.0, 0.0));
        Check(Near(pace.Given(kDisplay), scene_pace::kSlowestNs), "at most a twentieth of a second");
        // Faster than the display: the display's period.
        for (int i = 0; i < 5; i++) pace.Feed(Window(10.0, 5.0, 8.0, 0.0));
        Check(Near(pace.Given(kDisplay), kDisplay), "at least the display's period");
        // An even number kept: the lower of the middle two.
        pace.Clear();
        Check(pace.Median() == 0, "cleared: nothing kept");
        pace.Feed(Window(30.0, 22.0, 23.0, 0.0));
        pace.Feed(Window(40.0, 22.0, 23.0, 0.0));
        Check(Near(pace.Median(), 30.0 * kMs), "two kept: the lower");
        pace.Feed(Window(35.0, 22.0, 23.0, 0.0));
        Check(Near(pace.Median(), 35.0 * kMs), "three kept: the middle one");
    }

    void TheChipAtAnotherShare()
    {
        Check(Near(scene_pace::At(20.0, 0.58, 0.64, 0.0), 20.0), "no pixels: the same time");
        Check(Near(scene_pace::At(20.0, 0.58, 1.0, 1.0), 20.0 / (0.58 * 0.58)), "all of it pixels: by the pixels");
        Check(Near(scene_pace::At(20.0, 0.64, 0.58, 0.5), 20.0 * (0.5 + 0.5 * 0.58 * 0.58 / (0.64 * 0.64))),
              "half of it: the stepper's careful estimate");
        Check(scene_pace::At(20.0, 0.58, 0.64, scene_pace::kPixels) < scene_pace::At(20.0, 0.58, 0.64, 0.5),
              "the measured share costs a step less than the careful half");
    }

    // The shares measured on the console in the hand, at its own clocks, with
    // the scene drawn at 58% and 100% of its width in turn (MW2_SCENE_SHARE=
    // 58,240): the street's garage view 22.6 and 30.1 ms of the chip a frame
    // (b_s2), Atlas's play 20.8 and 36.0 (b_a2, after the funeral).
    void TheMeasuredShares()
    {
        Check(std::fabs(scene_pace::At(22.6, 0.58, 1.0, 0.17) - 30.1) < 0.2, "the garage view: 0.17 of it pixels");
        Check(std::fabs(scene_pace::At(20.8, 0.58, 1.0, 0.37) - 36.0) < 0.2, "Atlas's play: 0.37 of it pixels");
        // A step's estimate with the share between them is within 3% of
        // either view's own: the garage view's over, Atlas's under, both well
        // inside the room the step above is taken with.
        const double garage = scene_pace::At(22.6, 0.58, 0.64, scene_pace::kPixels);
        const double garageOwn = scene_pace::At(22.6, 0.58, 0.64, 0.17);
        Check(garage >= garageOwn && garage < garageOwn * 1.03, "the garage view's step: at most 3% over");
        const double atlas = scene_pace::At(20.8, 0.58, 0.64, scene_pace::kPixels);
        const double atlasOwn = scene_pace::At(20.8, 0.58, 0.64, 0.37);
        Check(atlas <= atlasOwn && atlas > atlasOwn * 0.97, "Atlas's step: at most 3% under");
        // renderer_scene.cpp steps down where a frame takes nine tenths of what it is given.
        Check(scene_pace::kRoom * 1.03 < 0.90, "a step up 3% over its estimate is not stepped down again");
    }

    void WhereTheScenesGo()
    {
        // The garage view in the hand: 22.6 ms of the chip at 58% and a frame
        // every 29.4 ms, the chip holding nothing up (b_s2), 0.17 of its time
        // its pixels. The play budget it had before (the renderer's own
        // 22.3 ms), the careful half and the old room: the floor.
        Check(Reached(22.6, 22.3, 0.5, 0.17, 0.82) == kFloor, "the garage view on the thread's budget: 58%");
        const int garage = Reached(22.6, 29.4, scene_pace::kPixels, 0.17);
        Check(garage <= 4 && garage >= 3, "the garage view on its own period: 70 to 76%, at " +
                                              std::to_string(int(kShares[garage] * 100)) + "%");
        // The chip-bound views: the pit view (given 38.6 of 38.8 ms) and
        // Atlas's play (a frame every 20.8 ms, 3.8 of it waiting for the
        // chip, b_a2; 0.37 of its time its pixels): the floor.
        Check(Reached(38.8, 38.6, scene_pace::kPixels, 0.17) == kFloor, "the pit view: 58%");
        Check(Reached(20.8, 20.8 - 3.8, scene_pace::kPixels, 0.37) == kFloor, "Atlas's play in the hand: 58%");
        // Docked (NxDockMP's dm_d1): the chip 18.9 ms at 58%, a frame every 25.
        const int docked = Reached(18.9, 25.2, scene_pace::kPixels, 0.17);
        Check(docked < kFloor, "the docked street: above the floor, at " + std::to_string(int(kShares[docked] * 100)) + "%");
    }
}

int main()
{
    TheFreePeriod();
    TheMedian();
    TheChipAtAnotherShare();
    TheMeasuredShares();
    WhereTheScenesGo();
    std::printf("scene pace: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
