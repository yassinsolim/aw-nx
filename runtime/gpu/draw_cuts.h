#pragma once
#include <atomic>
#include <cstdint>

// MW2_CHIP_CUTS=<which>: two things the graphics chip need not be asked for,
// each leaving every frame as it was (docs/rendering.md, "What the chip is
// asked for besides the draws"):
//   depth  the title's clear of a depth target is made only once a draw that
//          can write depth or stencil has been drawn into it since the last
//          clear; before, once a pass had been opened on it
//   table  the frame goes to the image that is presented through the
//          display's colour table in one pass, where the two are 8-bit images
//          of one size; before, a copy and then a pass over what was copied
// `all` takes both, `depth` or `table` the one, unset or 0 neither.
// MW2_CHIP_CUTS_TURN=<frames> has what is chosen (both, where nothing is) and
// none take turns every so many world frames, each second's report line
// saying which.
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
