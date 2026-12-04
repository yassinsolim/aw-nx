#pragma once
#include <atomic>
#include <cstdint>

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

// MW2_CHIP_CUTS=<which>: two things the graphics chip need not be asked for,
// each leaving every frame as it was (docs/rendering.md, "What the chip is
// asked for besides the draws"):
//   depth  the title's clear of a depth target is made only once a draw that
//          can write depth or stencil has been drawn into it since the last
//          clear; before, once a pass had been opened on it
//   table  the frame goes to the image that is presented through the
//          display's colour table in one pass, where the two are 8-bit images
//          of one size; before, a copy and then a pass over what was copied
// `all` takes both, `depth` or `table` the one, unset or 0 neither. The
// Switch's runtime sets `all` where .env names nothing
// (horizon::ApplyDefaults): a console drew them on 4 December 2026, the same
// picture with 0.8 to 2.6 ms less of the chip a frame. MW2_CHIP_CUTS_TURN=
// <frames> has what is chosen (both, where nothing is) and none take turns
// every so many world frames, each second's report line saying which.
namespace gpu::chip_cuts
{
    enum : uint32_t { kDepth = 1, kTable = 2 };
    extern std::atomic<uint32_t> g_now;
    // Asked on the ring consumer's thread.
    inline bool Depth() { return (g_now.load(std::memory_order_relaxed) & kDepth) != 0; }
    inline bool Table() { return (g_now.load(std::memory_order_relaxed) & kTable) != 0; }
    void Start();
    void Frame(bool world);
}
