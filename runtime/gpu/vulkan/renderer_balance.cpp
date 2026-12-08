// MW2_BALANCE=1: the renderer's levers that give the processor's time for the
// graphics chip's follow whichever of the two holds the frames back.
//
// Two of them trade one for the other: the view cull (MW2_VIEW_CULL) costs the
// ring consumer its asking -- 2.6 ms of each frame at Induction's street, for
// 0.2 ms of the chip it saved there at the chip's fastest clock -- and the
// kept indices (MW2_INDEX_CACHE) save the consumer their conversion, a
// millisecond there, for a hardware draw of the chip's for each draw that
// reads them. In the hand, at the console's own clocks, the chip held those
// frames back (40.8 ms of it against 33 of the renderer's thread); at
// Nintendo's highest clocks, or the chip raised in the hand, the thread does
// (34.7 against 16.7). So in windows of play where
// the renderer's own time is the longer by a fifth, the cull asks only draws
// of MW2_VIEW_CULL_BIG triangles or more and indices are kept; where the
// chip's is, the cull asks every draw it can and the indices are converted
// as before -- the levers' defaults. Two such windows in a row change the
// side, and the side starts as the chip's.
//
// MW2_PLAY_TURN's `balance` arm runs it for its turns: the windows are
// measured in every turn, and a balance turn takes the side they last said.
#include "renderer_state.h"
#include "gpu_time.h"
#include "../../env.h"
#include "../../log.h"
#include "../../report.h"

#include <algorithm>

#ifdef MW2_HAVE_VULKAN

namespace vk::renderer::detail
{
    namespace
    {
        // Two seconds of play at thirty frames a second.
        constexpr uint32_t kWindowFrames = 60;
        // The one time over the other that says which holds the frames back.
        constexpr double kLean = 1.2;
        constexpr uint32_t kStreak = 2;

        struct Balance
        {
            bool read = false, measuring = false;
            bool asked = false;      // MW2_BALANCE, without play turns
            bool turn = false;       // a `balance` arm's turn
            bool processor = false;  // the side: the processor's time is saved
            bool inWindow = false;
            uint32_t frames = 0, streak = 0;
            uint64_t busyAt = 0, spentAt[report::kTimeCount]{};
            uint64_t changes = 0, windows = 0, processorWindows = 0;
        } b;

        void Read()
        {
            if (b.read) return;
            b.read = true;
            b.asked = env::Flag("MW2_BALANCE") && !PlayTurnWants(~0u);
            b.measuring = b.asked || PlayTurnWants(kPlayBalance);
        }

        bool Active() { return b.asked || b.turn; }

        void Apply()
        {
            ViewCullBig(b.processor);
            IndexCacheSet(b.processor);
        }

        void Begin()
        {
            b.inWindow = true;
            b.frames = 0;
            b.busyAt = vk::gpu_time::Busy();
            for (size_t time = 0; time < report::kTimeCount; time++)
                b.spentAt[time] = report::SpentSoFar(report::Time(time));
        }
    }

    bool BalanceWanted()
    {
        Read();
        return b.measuring;
    }

    void BalanceTurn(bool on)
    {
        Read();
        b.turn = on && b.measuring;
        if (b.turn) Apply();
    }

    void BalanceFrame(bool world)
    {
        Read();
        if (!b.measuring) return;
        // Play is one world frame after another: a menu or a film between
        // two of them starts the window again.
        if (!world)
        {
            b.inWindow = false;
            return;
        }
        if (!b.inWindow)
        {
            Begin();
            if (b.asked && !b.windows) Apply();
            return;
        }
        if (++b.frames < kWindowFrames) return;
        uint64_t spent[report::kTimeCount];
        for (size_t time = 0; time < report::kTimeCount; time++) spent[time] = report::SpentSoFar(report::Time(time));
        const auto took = [&](report::Time time) { return double(spent[time] - b.spentAt[time]); };
        const double frames = double(b.frames);
        const double chipMs = double(vk::gpu_time::Busy() - b.busyAt) / 1e6 / frames;
        // Its work alone, as adaptive.cpp counts it: waiting for the chip,
        // the display or the recorder is not.
        const double ownMs = std::max(0.0, took(report::kExecuting) - took(report::kGpuWait) -
                                               took(report::kDisplayWait) - took(report::kRecorderWait)) /
                             1e6 / frames;
        Begin();
        if (chipMs <= 0 || ownMs <= 0) return;
        b.windows++;
        const bool processorHolds = ownMs > kLean * chipMs, chipHolds = chipMs > kLean * ownMs;
        if (b.processor) b.processorWindows++;
        const bool other = b.processor ? chipHolds : processorHolds;
        b.streak = other ? b.streak + 1 : 0;
        if (b.streak < kStreak) return;
        b.streak = 0;
        b.processor = !b.processor;
        b.changes++;
        LOGI("renderer: MW2_BALANCE: the %s holds the frames back (a frame: the renderer's thread %.1f ms, the"
             " graphics chip %.1f ms): %s", b.processor ? "processor" : "graphics chip", ownMs, chipMs,
             b.processor ? "the cull asks big draws alone and indices are kept"
                         : "the cull asks every draw and indices are converted");
        if (Active()) Apply();
    }

    void ReportBalance()
    {
        if (!b.measuring || !b.windows) return;
        LOGI("renderer: MW2_BALANCE: %llu windows of play, %llu of them on the processor's side; the side changed"
             " %llu times", (unsigned long long)b.windows, (unsigned long long)b.processorWindows,
             (unsigned long long)b.changes);
    }
}

#endif  // MW2_HAVE_VULKAN
