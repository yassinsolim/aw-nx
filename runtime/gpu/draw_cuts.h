#pragma once
#include <atomic>

// MW2_DRAW_CUTS=0: the ring consumer as it was before December 2026, for
// measuring on a device what that month's cuts of a draw's cost are worth
// (the Android runtime's 696405aa, docs/rendering.md "What a draw costs, and
// what was cut"). With 0 the tables in front of the maps a draw asks have
// the places they had (64 shaders a stage, 128 pipelines, 64 texture
// answers, 1,024 fetch constants, 256 shader loads, out of the larger
// tables' memory), a texture slot whose epoch has moved is looked up again,
// every fetch is looked for among the resolves' copies, the texture cache's
// walks ask every image, a shader load asks the set of shaders seen, a kept
// vertex window is searched for and no index is asked of memory ahead.
// Unset or 1 takes the cuts. Every frame is the same either way: what is
// kept under one is good under the other, so the two may take turns.
// MW2_DRAW_CUTS_TURN=<frames> has them do so every so many world frames,
// each second's report line saying which: a comparison within one run.
namespace gpu::cuts
{
    extern std::atomic<bool> g_on;
    // Whether the cuts are taken now. Asked on the ring consumer's thread.
    inline bool On() { return g_on.load(std::memory_order_relaxed); }
    // Once the settings are read (gpu::Initialise).
    void Start();
    // A frame is finished, on the ring consumer's thread: the turn a step.
    void Frame(bool world);
}
