#pragma once
#include <cstdint>
#include <vulkan/vulkan.h>

// Memory for the texture cache's images, carved out of large blocks.
//
// A level streams tens of thousands of textures through the cache, most of
// them a few kilobytes. An allocation of its own for each is what a driver is
// worst at: freeing one took over half a millisecond here with forty thousand
// live, and some drivers allow only 4096 at all. A block is one allocation of
// kBlockBytes of one memory type, and a texture gets a range of it, so
// releasing a texture is bookkeeping and never a call into the driver. What
// does not fit a quarter of a block gets an allocation of its own.
//
// A range goes to the fullest block it fits in, so the emptiest drain and go
// back: a block is given back only once nothing is left on it, and blocks
// taken first-come held twice what their images used (a ten-minute match on
// the Switch: 320 MB of blocks for 206 MB of images, 2 Dec).
//
// One thread at a time: the ring consumer, which is the only one that makes
// and releases textures.
namespace vk::imagememory
{
#if defined(MW2_ANDROID) || defined(__ANDROID__) || defined(MW2_SWITCH)
    // Smaller where memory is short: a block is given back only once nothing
    // is left on it.
    constexpr VkDeviceSize kBlockBytes = 16ull << 20;
#else
    constexpr VkDeviceSize kBlockBytes = 64ull << 20;
#endif
    // What is asked for when a whole block cannot be had: on the Switch the
    // driver's memory is one piece of the heap (NVK's memalign), and a heap
    // with plenty free in all can still have no 16 MB in one piece. Then
    // memory of the range's own.
    constexpr VkDeviceSize kSmallBlockBytes = kBlockBytes / 4;

    struct Range
    {
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize offset = 0, size = 0;
        uint32_t block = UINT32_MAX;   // which block; UINT32_MAX for memory of its own
        explicit operator bool() const { return memory != VK_NULL_HANDLE; }
    };

    // What the driver was asked for when a range could not be had, and what
    // it answered: a new block, or memory of the range's own -- after a whole
    // block and a small one were refused, when `afterBlocks`.
    struct Refusal
    {
        VkResult result = VK_SUCCESS;
        VkDeviceSize asked = 0;
        bool alone = false, afterBlocks = false;
    };

    // A range that meets `needs` in memory of type `type`; empty when the
    // device has none left, and then `refusal`, if given, says why. The image
    // the range is bound to holds its block (Free).
    Range Allocate(VkDevice device, const VkMemoryRequirements& needs, uint32_t type,
                   Refusal* refusal = nullptr);
    // The range's bytes, back for other ranges while the image bound to them
    // still exists: the GPU is done with that image, and its address stays
    // mapped until it is destroyed (texture_cache.cpp, DestroyDoomed). Two
    // images over the same memory is aliasing, which Vulkan allows; a read
    // through the old one sees the new one's texels, never an unmapped
    // address. Its block stays held until Free. Memory of the range's own is
    // left as it is: the driver keeps it while the image is bound anyway.
    void Retire(Range& range);
    // The image bound to the range is destroyed: its bytes back, if Retire
    // has not given them, and its hold on the block let go.
    void Free(VkDevice device, Range& range);
    // Every block nothing is on or bound to, back to the driver now: a heap
    // running short wants it whole more than the next range wants it ready.
    // The bytes given back.
    uint64_t GiveBackEmpty(VkDevice device);
    // Every block, with the device idle and every image on them destroyed.
    void Shutdown(VkDevice device);

    struct Totals
    {
        uint64_t blocks = 0, blockBytes = 0, usedBytes = 0, alone = 0, aloneBytes = 0;
        // Ranges given back by Retire whose image still exists, and how many
        // Retire has given back all told; and, all told, the blocks of
        // kSmallBlockBytes and the memory of a range's own asked for because
        // a whole block could not be had.
        uint64_t retired = 0, retiredInAll = 0, smallBlocks = 0, aloneForWant = 0;
    };
    Totals Held();
}
