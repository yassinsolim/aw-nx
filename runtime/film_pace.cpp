// MW2_FILM_PACE=1 (a test, off unless set; the campaign of Advanced Warfare):
// while a movie with sound plays, the title's renderer begins a frame only
// once at most one is in flight before it, where its own rule lets two be.
//
// Why. The title shows a movie from two frame buffers. The cinematic's draw
// writes the number of the frame begun beside the buffer it shows, and the
// cinematic's update (sub_8258CB98, on the "Cinematic" thread every 4 ms)
// decodes the next movie frame into the other buffer only once the frames
// swapped have reached the number written beside it (title.h, T_R_BeginFrame).
// With two frames in flight that comes a second game frame after the buffer
// was last drawn, so the movie steps once every two of the game's frames: 26
// a second at the loading screen's 52, 18 at the title card's 37 (console, 7
// Dec), and Bink's sound, which comes with its frames, runs out. One frame in
// flight frees the buffer a frame sooner, so a movie may step at every game
// frame and follow its own 30 a second. The cost is the overlap of the frame
// being drawn with the one after it: a frame waits for the swap before last
// instead of the one before that.
//
// It is the title's own wait with one frame less: nothing is decoded,
// skipped or drawn differently, and the wait gives up after kMaxWaitMs to the
// title's own rule, so a swap that never comes stalls nothing that would not
// stall without it.
#include "load_boost.h"
#include "env.h"
#include "log.h"

#if defined(AW_TITLE)
#include <ppc_recomp_shared.h>
#include "title.h"
#include "guest.h"
#endif

#include <chrono>
#include <cstdint>
#include <thread>

#if defined(T_R_BeginFrame)
namespace
{
    constexpr int32_t kInFlight = 1;   // frames begun and not swapped before a new one; the title's own: 2
    constexpr int kMaxWaitMs = 100;

    bool Pace()
    {
        static const bool on = [] {
            const bool flag = env::Flag("MW2_FILM_PACE");
            if (flag)
                LOGI("film pace: MW2_FILM_PACE=1: while a movie with sound plays, a frame begins only once at most %d"
                     " is in flight before it (the title's own rule lets 2)", int(kInFlight));
            return flag;
        }();
        return on;
    }

    int32_t InFlight()
    {
        return int32_t(uint32_t(*GuestPtr<be32>(T_DATA_FramesBegun)) - uint32_t(*GuestPtr<be32>(T_DATA_FramesSwapped)));
    }
}

GUEST_HOOK(T_R_BeginFrame)
{
    if (Pace() && loadboost::SoundMovieOpen())
    {
        static bool said = false;   // the renderer's thread only
        if (!said)
        {
            said = true;
            LOGI("film pace: a movie with sound is open: one frame in flight while it plays");
        }
        for (int waited = 0; waited < kMaxWaitMs && InFlight() > kInFlight; waited++)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    GUEST_ORIG(T_R_BeginFrame)(ctx, base);
}
#endif
