// MW2_STREAM_EVERY=<frames>: how often the title decides what to stream.
//
// Each frame it posts a job that gives every streamed texture and mesh in
// view a priority by its distance, and at the frame's end wakes its streaming
// thread, which sorts them all and looks for room for what is missing. On
// Terrace the two are 6 to 7 ms of processor time a frame (update 17), on
// three cores that have none to spare.
//
// The title leaves a pass out by itself where the one before is not finished,
// so a frame without one is a case its own code has: nothing is posted, the
// frame's end finds nothing to wait for and wakes nobody, and the distances
// noted meanwhile count in the next pass. This makes that happen on all but
// every so many frames. The wake itself is left alone: a level's load waits
// for its textures with no frames drawn and only that call keeps the
// streaming thread going, so a load that began on a frame left out would
// never end.
#include "log.h"
#include "mmio_hook.h"
#include <ppc_recomp_shared.h>
#include "title.h"
#include "stream_rate.h"

#ifdef T_StreamPostPass

// Posts the frame's pass, unless the one before is still at work.
GUEST_HOOK(T_StreamPostPass)
{
    static stream_rate::Frames frames;
    static const bool said = []
    {
        if (stream_rate::Asked() > 1)
            LOGI("streaming: what to stream is worked out every %u frames (MW2_STREAM_EVERY)", stream_rate::Asked());
        return true;
    }();
    (void)said;
    const uint32_t turn = stream_rate::g_turn.load(std::memory_order_relaxed);
    if (frames.Due(turn ? turn : stream_rate::Asked())) GUEST_ORIG(T_StreamPostPass)(ctx, base);
}

#endif
