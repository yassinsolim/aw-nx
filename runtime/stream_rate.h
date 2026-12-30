#pragma once
// MW2_STREAM_EVERY=<frames> (stream_rate.cpp): the title works out which of
// its textures to stream, and at what size, on every so many frames in place
// of every one. 1, or unset: every one, as on the console.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include "env.h"

namespace stream_rate
{
    // A sharper texture is asked for up to this many frames later, less one:
    // more than a few would be seen on a turn of the view.
    inline constexpr uint32_t kMost = 8;
    // What an arm of MW2_PLAY_TURN that names `stream` has where the setting
    // asks for nothing.
    inline constexpr uint32_t kArm = 2;

    inline uint32_t Asked()
    {
        static const uint32_t frames =
            uint32_t(std::clamp<uint64_t>(env::Number("MW2_STREAM_EVERY", 1), 1, kMost));
        return frames;
    }

    // Written by the ring consumer when an arm of a turn begins, read by the
    // title's threads; 0 = as asked.
    inline std::atomic<uint32_t> g_turn{ 0 };

    // An arm of MW2_PLAY_TURN: with `stream` in its name, or without.
    inline void Turn(bool named)
    {
        g_turn.store(named ? std::max(Asked(), kArm) : 1, std::memory_order_relaxed);
    }

    // The frames, counted by the one thread that begins a pass.
    struct Frames
    {
        uint32_t leftOut = 0;   // since the last pass

        // Whether this frame has its pass.
        bool Due(uint32_t every)
        {
            if (leftOut + 1 < every) { leftOut++; return false; }
            leftOut = 0;
            return true;
        }
    };
}
