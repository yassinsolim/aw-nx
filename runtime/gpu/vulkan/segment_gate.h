#pragma once
// A segment boundary the recorder waits at until the consumer has decided it:
// the frame goes on in the same command buffer (a join) or in the next one (a
// split). See CloseSegment, renderer_frame.cpp.
//
// The recorder says so in the word before it sleeps, so a boundary settled
// before the recorder gets there, or while it is still on its way, costs the
// consumer no system call.
#include <atomic>
#include <cstdint>

#include "../../word_wait.h"

namespace vk::renderer
{
    class SegmentGate
    {
    public:
        // Undecided again. Only once the recorder has passed it.
        void Open() { state_.store(kPending, std::memory_order_release); }

        // Decides it, unless another thread has: the first decision stands.
        // Whether it is a split.
        bool Settle(bool split)
        {
            uint32_t was = state_.load(std::memory_order_acquire);
            while (was == kPending || was == kAwaited)
                if (state_.compare_exchange_weak(was, split ? kSplit : kJoin, std::memory_order_acq_rel,
                                                 std::memory_order_acquire))
                {
                    if (was == kAwaited) word::WakeOne(state_);
                    return split;
                }
            return was == kSplit;
        }

        // The recorder's: waits for the decision. Whether it is a split.
        bool Await()
        {
            uint32_t was = state_.load(std::memory_order_acquire);
            for (;;)
            {
                if (was == kJoin || was == kSplit) return was == kSplit;
                if (was == kPending && !state_.compare_exchange_weak(was, kAwaited, std::memory_order_acq_rel,
                                                                     std::memory_order_acquire))
                    continue;
                word::Wait(state_, kAwaited);
                was = state_.load(std::memory_order_acquire);
            }
        }

    private:
        enum : uint32_t { kPending, kAwaited, kJoin, kSplit };
        std::atomic<uint32_t> state_{ kPending };
    };
}
