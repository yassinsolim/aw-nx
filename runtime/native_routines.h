#pragma once
// MW2_NATIVE_ROUTINES=0: the title's own code everywhere, for a comparison.
// Unset, the few of its functions that this runtime has in the host's own
// code (box_tree_cull.cpp, native_memcpy.cpp) are run as that.
#include <atomic>
#include "env.h"

namespace native_routines
{
    // While an arm of MW2_PLAY_TURN names `guest`, the title's own code runs.
    // Written by the ring consumer, read by the title's threads.
    inline std::atomic<bool> g_guestsTurn{ false };

    inline bool On()
    {
        static const bool on = env::Number("MW2_NATIVE_ROUTINES", 1) != 0;
        return on && !g_guestsTurn.load(std::memory_order_relaxed);
    }
}
