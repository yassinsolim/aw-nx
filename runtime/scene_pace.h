#pragma once
// What a frame of play gives the graphics chip on the Switch, and how far the
// scene may grow in it (MW2_SCENE_DYNAMIC, gpu/vulkan/renderer_scene.cpp). The
// rule alone, with no clock and no device in it (tests/scene_pace_test.cpp).
//
// The stepper gave a frame of play the display's period, or the renderer's
// own thread's time where that was longer. Where the title's own threads set
// the pace that was too little: in Induction's street, at the garage's mouth,
// a frame came every 30 ms while the chip took 22 of them and the renderer's
// thread 23, and the scene stayed at 58% of its width (NxLoadBoost's q_lin,
// December 2026); docked the street came every 25 ms with the chip at 18.9
// (NxDockMP). The frames' own period is what the chip has, wherever the chip
// did not hold them up: a window whose frames it held says so, by the
// renderer's thread waiting for it or by the chip being at work nearly all of
// the period, and the period less that wait is the pace then.
//
// The step above is judged by what a frame's time on the chip does with the
// scene's pixels. Most of the chip's time a frame is the draws' vertices,
// which the scene's size does not move: under Induction's first checkpoint
// 26.35 of the scene pass's 30.10 ms stayed with no pixel shaded (NxConsole,
// 5 December 2026), so the half the stepper assumed overstated a step's cost
// two to four times over.
#include <algorithm>
#include <array>
#include <cstdint>

namespace scene_pace
{
    // A window of world frames, each figure a frame's in nanoseconds.
    struct Window
    {
        // From one frame to the next, on the wall's clock.
        double periodNs = 0;
        // The graphics chip at work, by its own clock.
        double chipNs = 0;
        // The renderer's thread at work, its waits for the chip, the display
        // and the recorder left out.
        double ownNs = 0;
        // The renderer's thread waiting for the chip.
        double chipWaitNs = 0;
    };

    // The chip held a window's frames up: the renderer's thread waited for it
    // more than a thirtieth of the period, or it was at work nineteen
    // twentieths of it and more.
    constexpr double kWaited = 1.0 / 30.0, kBusy = 0.95;
    inline bool ChipHeld(const Window& window)
    {
        return window.chipWaitNs > kWaited * window.periodNs || window.chipNs >= kBusy * window.periodNs;
    }

    // The period the window's frames would have come at had the chip taken no
    // time: their own where the chip held nothing up, else the period less
    // the thread's wait for the chip, and never under the thread's own time.
    inline double Free(const Window& window)
    {
        if (!ChipHeld(window)) return window.periodNs;
        return std::max(window.ownNs, window.periodNs - window.chipWaitNs);
    }

    // The chip's time a frame at another share of the scene's width than the
    // one it was measured at, where `pixels` of it grows with the scene's
    // pixels and the rest stays.
    inline double At(double chipNs, double share, double to, double pixels)
    {
        const double ratio = (to * to) / (share * share);
        return chipNs * (1.0 - pixels + pixels * ratio);
    }

    // The share of the chip's time a frame taken to grow with the scene's
    // pixels, when the step above is judged. Measured in the hand at 58% of
    // the width against the whole scene: 0.17 in the street's garage view,
    // 0.37 in Atlas's play. Between them a step's estimate is at most 3% off
    // either way (scene_pace_test.cpp), well inside kRoom.
    constexpr double kPixels = 0.30;

    // The step above is taken when it would fit in this share of what a
    // frame is given; a step down comes where a frame takes nine tenths of
    // what it is given (renderer_scene.cpp), so a step up has that much room.
    constexpr double kRoom = 0.85;

    // A frame of play is given at most this long: a twentieth of a second.
    // A slower pace is a load's or a stall's, not play's.
    constexpr double kSlowestNs = 1e9 / 20.0;

    // The frames' pace over the last windows of play.
    class Pace
    {
    public:
        // Windows kept: the median of five, so one window of a texture's
        // upload or a level's stall does not move it.
        static constexpr uint32_t kKept = 5;

        // A menu or a loading screen came between: what was kept is not play's.
        void Clear()
        {
            m_count = 0;
            m_next = 0;
        }
        void Feed(const Window& window)
        {
            m_free[m_next] = Free(window);
            m_next = (m_next + 1) % kKept;
            m_count = std::min(m_count + 1, kKept);
        }
        // The median of the windows kept (the lower of the middle two of an
        // even number); 0 before the first.
        double Median() const
        {
            if (!m_count) return 0;
            std::array<double, kKept> sorted{};
            std::copy(m_free.begin(), m_free.begin() + m_count, sorted.begin());
            std::sort(sorted.begin(), sorted.begin() + m_count);
            return sorted[(m_count - 1) / 2];
        }
        // What a frame of play gives the chip: the frames' free period, at
        // least the display's (or the limit's) and at most kSlowestNs.
        double Given(double displayNs) const
        {
            return std::max(displayNs, std::min(Median(), kSlowestNs));
        }

    private:
        std::array<double, kKept> m_free{};
        uint32_t m_count = 0, m_next = 0;
    };
}
