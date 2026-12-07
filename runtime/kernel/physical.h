#pragma once
#include <cstdint>
#include <utility>
#include <vector>

// Guest virtual and physical addresses. The title computes physical addresses
// inline as (va & 0x1FFFFFFF), which is what MmGetPhysicalAddress returns, so
// the two have to agree. FromPhysical is the inverse, which the GPU side uses to
// get from an address the command stream names back to one it can read.
namespace kernel
{
    uint32_t PhysicalHighWater();
    uint32_t ToPhysical(uint32_t virtualAddress);
    uint32_t FromPhysical(uint32_t physicalAddress);

    // For a recorded command stream (gpu/stream.h). FromPhysical answers from
    // what is live in the physical arena (heap 0) and the general heap (heap
    // 1), so a recording keeps both and a replay is given them back.
    struct HeapBlocks
    {
        uint32_t top = 0;                                  // the high water mark
        std::vector<std::pair<uint32_t, uint32_t>> live;   // address, size
    };
    // Moves whenever the heap's live blocks do.
    uint64_t LiveGeneration(uint32_t heap);
    void LiveBlocks(uint32_t heap, HeapBlocks& out);
    // The heap holds exactly these blocks from here on, and hands out nothing
    // below their high water mark: the replay's own allocations come after.
    void InstallLiveBlocks(uint32_t heap, const HeapBlocks& blocks);
    // The live block of the general heap that holds `address`; false for none.
    bool HeapBlockAt(uint32_t address, uint32_t& from, uint32_t& size);
    // Called with every general heap address FromPhysical answers with, from
    // whichever thread asked: what a recording has to keep of that heap, most
    // of which the graphics chip is never shown. Null stops it.
    void OnHeapResolved(void (*resolved)(uint32_t address));
}
