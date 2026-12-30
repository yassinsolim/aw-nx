#pragma once
#include <atomic>
#include <cstdint>

// MW2_CHIP_CUTS=<which>: five things the graphics chip need not be asked for,
// each but `straight` (one 8-bit step at most, vulkan/colour_curve.h) and
// `parts` leaving every frame as it was (docs/switches.md, MW2_CHIP_CUTS):
//   depth  the title's clear of a depth target is made only once a draw that
//          can write depth or stencil has been drawn into it since the last
//          clear; before, once a pass had been opened on it
//   table  the frame goes to the image that is presented through the
//          display's colour table in one pass, where the two are 8-bit images
//          of one size; before, a copy and then a pass over what was copied
//   straight  what `table` does, and the frame then goes to the window in that
//          same pass (vulkan/window_table.h), where the window is its size and
//          nothing of ours is drawn over it or reads it back; before, the pass
//          and then the window's copy of what it made
//   exchange  a resolve of the whole of a single-sampled surface, drawn at its
//          own size, hands its image over and takes the copy's old one
//          (ExchangeImages, vulkan/renderer_state.h); before, a copy of it
//   parts  the copies of a scene drawn smaller are kept at that size, and not
//          stretched to the title's: what samples them filters the scene's own
//          pixels, once, instead of stretched ones (with MW2_POST_SCENE,
//          vulkan/renderer_postscene.cpp)
// `all` takes the five, a name the one, unset or 0 none.
// MW2_CHIP_CUTS_TURN=<frames> has what is chosen (all, where nothing is) and
// none take turns every so many world frames, each second's report line
// saying which.
namespace gpu::chip_cuts
{
    enum : uint32_t { kDepth = 1, kTable = 2, kStraight = 4, kExchange = 8, kParts = 16 };
    extern std::atomic<uint32_t> g_now;
    // Asked on the ring consumer's thread.
    inline bool Depth() { return (g_now.load(std::memory_order_relaxed) & kDepth) != 0; }
    inline bool Table() { return (g_now.load(std::memory_order_relaxed) & kTable) != 0; }
    inline bool Exchange() { return (g_now.load(std::memory_order_relaxed) & kExchange) != 0; }
    inline bool Parts() { return (g_now.load(std::memory_order_relaxed) & kParts) != 0; }
    // The window's thread asks this one too.
    inline bool Straight() { return (g_now.load(std::memory_order_relaxed) & kStraight) != 0; }
    void Start();
    void Frame(bool world);
}
