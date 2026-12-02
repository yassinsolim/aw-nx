// The texture cache's image memory (runtime/gpu/vulkan/image_memory.cpp): ranges
// carved out of blocks, against a driver made here that hands out handles and
// refuses what it is told to. On the Switch every block is a piece of the one
// heap, and the ways a block is held -- the fullest one a range fits in, a range
// given back while its image lingers, a block kept while an image is bound to
// it, a smaller block or memory of the range's own when a whole block cannot be
// had -- are what a match's memory came down to (2 Dec). And what a review of
// that found worth holding it to: the two images over one range going in either
// order, a block with room by its count and no hole of the size, a block of
// another memory type, a range its alignment rounds past a small block, a
// given-back block's place taken by the next. It asserts, so ctest passes or
// fails; no device, no GPU.
#include "gpu/vulkan/image_memory.h"

#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace
{
    int g_checks = 0;
    int g_failures = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stdout, "FAIL: %s\n", what.c_str());
    }

    // The driver: each allocation a new handle; sizes it is to refuse, and
    // with what.
    struct Driver
    {
        uint64_t next = 1;
        std::set<uint64_t> live;
        std::vector<VkDeviceSize> asked;
        std::set<VkDeviceSize> refuse;
        VkResult refusal = VK_ERROR_OUT_OF_HOST_MEMORY;
        int frees = 0;
    };
    Driver g_driver;

    VkDevice Device() { return reinterpret_cast<VkDevice>(uintptr_t(0x1000)); }

    VkMemoryRequirements Needs(VkDeviceSize size, VkDeviceSize alignment = 64 << 10)
    {
        VkMemoryRequirements needs{};
        needs.size = size;
        needs.alignment = alignment;
        needs.memoryTypeBits = 1;
        return needs;
    }

    uint64_t Handle(VkDeviceMemory memory) { return uint64_t(uintptr_t(memory)); }
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo* info,
                                                           const VkAllocationCallbacks*, VkDeviceMemory* memory)
{
    g_driver.asked.push_back(info->allocationSize);
    if (g_driver.refuse.count(info->allocationSize)) return g_driver.refusal;
    const uint64_t handle = g_driver.next++;
    g_driver.live.insert(handle);
    *memory = reinterpret_cast<VkDeviceMemory>(uintptr_t(handle));
    return VK_SUCCESS;
}

extern "C" VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice, VkDeviceMemory memory, const VkAllocationCallbacks*)
{
    g_driver.frees++;
    Check(g_driver.live.erase(Handle(memory)) == 1, "a block is freed once, and only one the driver gave");
}

namespace
{
    using namespace vk::imagememory;
    constexpr VkDeviceSize kUnit = 64 << 10;

    void Fresh()
    {
        Shutdown(Device());
        g_driver = Driver{};
    }

    // Ranges go to the fullest block they fit in, so the emptier one drains.
    void FullestFirst()
    {
        Fresh();
        std::vector<Range> first, second;
        // A block's worth, then half of another.
        for (VkDeviceSize i = 0; i < kBlockBytes / kUnit; i++) first.push_back(Allocate(Device(), Needs(kUnit), 0));
        for (VkDeviceSize i = 0; i < kBlockBytes / kUnit / 2; i++)
            second.push_back(Allocate(Device(), Needs(kUnit), 0));
        Check(Held().blocks == 2, "two blocks for a block and a half");
        const VkDeviceMemory a = first[0].memory, b = second[0].memory;
        Check(a != b, "the second half block is a block of its own");
        // A quarter of the first block back: it holds 3/4, the second 1/2, so
        // the first is still the fuller.
        for (size_t i = 0; i < first.size() / 4; i++) Free(Device(), first[i]);
        Range next = Allocate(Device(), Needs(kUnit), 0);
        Check(next.memory == a, "a range goes to the fuller block (3/4 used) before the emptier (1/2)");
        Free(Device(), next);
        // Most of the first block back: now the second is the fuller.
        for (size_t i = first.size() / 4; i < first.size() * 7 / 8; i++) Free(Device(), first[i]);
        next = Allocate(Device(), Needs(kUnit), 0);
        Check(next.memory == b, "and to the second once the first holds less (1/8 against 1/2)");
        Free(Device(), next);
        for (size_t i = first.size() * 7 / 8; i < first.size(); i++) Free(Device(), first[i]);
        // The first block is empty and the second has room: it goes back.
        Check(Held().blocks == 1, "an empty block goes back when another has room");
        Check(g_driver.frees == 1, "one block freed");
        for (Range& range : second) Free(Device(), range);
        Check(Held().usedBytes == 0, "nothing in use once every range is back");
    }

    // A range given back while its image lingers: its bytes are another
    // range's at once, and its block stays until the image is destroyed.
    void Retired()
    {
        Fresh();
        Range keep = Allocate(Device(), Needs(kUnit), 0);
        Range old = Allocate(Device(), Needs(2 * kUnit), 0);
        const VkDeviceSize oldOffset = old.offset;
        const uint32_t oldBlock = old.block;
        Retire(old);
        Check(!old && old.block == oldBlock, "a retired range has no memory and still names its block");
        Check(Held().usedBytes == kUnit && Held().retired == 1, "a retired range's bytes are not in use");
        Range taker = Allocate(Device(), Needs(2 * kUnit), 0);
        Check(taker.block == oldBlock && taker.offset == oldOffset,
              "the next range of that size takes the retired one's bytes");
        Free(Device(), taker);
        Free(Device(), keep);
        // Nothing on the block, but the lingering image is bound to it.
        Check(Held().blocks == 1, "a block an image is still bound to stays");
        Check(GiveBackEmpty(Device()) == 0, "and is not given back while it is");
        Free(Device(), old);   // the lingering image destroyed
        Check(Held().retired == 0 && Held().retiredInAll == 1,
              "a retired range is counted until its image goes, and for good among those given back");
        Check(GiveBackEmpty(Device()) == kBlockBytes && Held().blocks == 0,
              "then the empty block goes back, all of it");
        Check(g_driver.live.empty(), "the driver holds nothing");
    }

    // A whole block refused: a small one; that refused: memory of its own.
    void Fallbacks()
    {
        Fresh();
        g_driver.refuse = { kBlockBytes };
        Refusal refusal;
        Range small = Allocate(Device(), Needs(kUnit), 0, &refusal);
        Check(bool(small) && small.block != UINT32_MAX, "a small block when a whole one cannot be had");
        Check(Held().blockBytes == kSmallBlockBytes && Held().smallBlocks == 1, "it is a small block");
        Range more = Allocate(Device(), Needs(kUnit), 0);
        Check(more.memory == small.memory, "the small block holds the next range too");

        g_driver.refuse = { kBlockBytes, kSmallBlockBytes };
        // A range the small block cannot hold now: fill it first.
        std::vector<Range> fill;
        for (VkDeviceSize i = 2; i < kSmallBlockBytes / kUnit; i++) fill.push_back(Allocate(Device(), Needs(kUnit), 0));
        Check(Held().blocks == 1, "the small block filled, no other");
        Range alone = Allocate(Device(), Needs(kUnit), 0, &refusal);
        Check(bool(alone) && alone.block == UINT32_MAX && alone.size == kUnit,
              "memory of its own, of its own size, when no block can be had");
        Check(Held().aloneForWant == 1 && Held().alone == 1, "counted as for want of a block");

        g_driver.refuse = { kBlockBytes, kSmallBlockBytes, kUnit };
        Range none = Allocate(Device(), Needs(kUnit), 0, &refusal);
        Check(!none, "nothing when the driver refuses all three");
        Check(refusal.result == VK_ERROR_OUT_OF_HOST_MEMORY && refusal.alone && refusal.afterBlocks &&
                  refusal.asked == kUnit,
              "the refusal says memory of its own was asked for after the blocks");

        // A refusal that is not for memory is not tried smaller.
        g_driver.refuse = { kBlockBytes };
        g_driver.refusal = VK_ERROR_INITIALIZATION_FAILED;
        const size_t asks = g_driver.asked.size();
        Range failed = Allocate(Device(), Needs(kUnit), 0, &refusal);
        Check(!failed && g_driver.asked.size() == asks + 1 && refusal.result == VK_ERROR_INITIALIZATION_FAILED &&
                  !refusal.alone,
              "another failure is said as it is, with nothing smaller asked for");

        Free(Device(), alone);
        Free(Device(), small);
        Free(Device(), more);
        for (Range& range : fill) Free(Device(), range);
        Check(Held().alone == 0 && Held().usedBytes == 0, "all of it back");
    }

    // What does not fit a quarter of a block has memory of its own, as before.
    void Large()
    {
        Fresh();
        Range large = Allocate(Device(), Needs(kBlockBytes / 4 + kUnit), 0);
        Check(bool(large) && large.block == UINT32_MAX && Held().blocks == 0, "a large range has memory of its own");
        Check(Held().aloneForWant == 0, "not for want of a block");
        Retire(large);
        Check(bool(large), "Retire leaves memory of its own as it is: the driver holds it while bound anyway");
        Free(Device(), large);
        Check(g_driver.live.empty(), "and frees it with the image");
    }

    // Two images over one range, whichever goes first: the lingering one's
    // hold on the block and the taker's bytes are counted apart, and neither
    // going takes the block from under the other.
    void Aliased()
    {
        Fresh();
        Range old = Allocate(Device(), Needs(2 * kUnit), 0);
        const uint32_t block = old.block;
        Retire(old);
        Retire(old);
        Check(Held().retired == 1 && Held().retiredInAll == 1 && Held().usedBytes == 0,
              "a range is retired once, however often it is asked");
        Range taker = Allocate(Device(), Needs(2 * kUnit), 0);
        Check(taker.block == block && taker.offset == 0 && Held().usedBytes == 2 * kUnit,
              "the taker has the retired range's bytes, counted once");
        // The lingering image is destroyed first.
        Free(Device(), old);
        Check(Held().retired == 0 && Held().usedBytes == 2 * kUnit && Held().blocks == 1,
              "the lingering image gone, the taker's bytes are still in use");
        Check(GiveBackEmpty(Device()) == 0, "and its block is not given back under it");
        Free(Device(), old);
        Check(Held().usedBytes == 2 * kUnit && g_driver.frees == 0, "a range freed twice is freed once");
        Free(Device(), taker);
        Check(Held().usedBytes == 0 && GiveBackEmpty(Device()) == kBlockBytes,
              "the block goes back once the taker has gone too");
        Range none;
        Retire(none);
        Free(Device(), none);
        Check(g_driver.live.empty() && g_driver.frees == 1, "a range that never was is neither retired nor freed");
    }

    // Room by a block's count is not a hole of the size: the fullest block,
    // two units free and apart, does not take a range of two; the next block
    // does, and no new one is asked for.
    void Fragmented()
    {
        Fresh();
        std::vector<Range> first, second;
        for (VkDeviceSize i = 0; i < kBlockBytes / kUnit; i++) first.push_back(Allocate(Device(), Needs(kUnit), 0));
        for (VkDeviceSize i = 0; i < kBlockBytes / kUnit / 2; i++)
            second.push_back(Allocate(Device(), Needs(kUnit), 0));
        const VkDeviceMemory a = first[0].memory, b = second[0].memory;
        Free(Device(), first[0]);
        Free(Device(), first[2]);
        const size_t asks = g_driver.asked.size();
        Range two = Allocate(Device(), Needs(2 * kUnit), 0);
        Check(two.memory == b && g_driver.asked.size() == asks,
              "a range the fullest block has no hole for goes to the next block, not to a new one");
        Range one = Allocate(Device(), Needs(kUnit), 0);
        Check(one.memory == a && one.offset == 0, "and a range of one unit still takes the fullest block's first hole");
        Free(Device(), two);
        Free(Device(), one);
        for (Range& range : first) Free(Device(), range);
        for (Range& range : second) Free(Device(), range);
        Check(Held().usedBytes == 0 && Held().blocks == 1, "all of it back, and the emptied block with it");
    }

    // A block is of one memory type: a range of another type has a block of
    // its own, and an empty block is kept unless one of its own type has room.
    void Types()
    {
        Fresh();
        Range zero = Allocate(Device(), Needs(kUnit), 0);
        Range one = Allocate(Device(), Needs(kUnit), 1);
        Check(zero.memory != one.memory && Held().blocks == 2, "a range of another memory type is not put on the block");
        Range again = Allocate(Device(), Needs(kUnit), 1);
        Check(again.memory == one.memory, "the next of that type goes with the first");
        Free(Device(), zero);
        Check(Held().blocks == 2 && g_driver.frees == 0,
              "an empty block stays when only a block of another type has room");
        Free(Device(), one);
        Free(Device(), again);
        Check(GiveBackEmpty(Device()) == 2 * kBlockBytes && g_driver.live.empty(), "both go back when asked");
    }

    // A range takes whole units of its alignment. One an alignment rounds
    // past a small block is not put on one: the block would be asked for,
    // and could not hold it.
    void Fits()
    {
        Fresh();
        Range tiny = Allocate(Device(), Needs(1), 0);
        Range over = Allocate(Device(), Needs(kUnit + 1), 0);
        Check(tiny.size == kUnit && over.size == 2 * kUnit && over.offset == kUnit && Held().usedBytes == 3 * kUnit,
              "a range is rounded up to its alignment, and counted so");
        Free(Device(), tiny);
        Free(Device(), over);

        const VkDeviceSize wide = 2 * kSmallBlockBytes;
        Range first = Allocate(Device(), Needs(kUnit, wide), 0);
        Range second = Allocate(Device(), Needs(kUnit, wide), 0);
        Check(first.size == wide && second.memory == first.memory && second.offset == wide,
              "ranges of a wide alignment lie at multiples of it");
        Free(Device(), first);
        Free(Device(), second);
        Check(GiveBackEmpty(Device()) == kBlockBytes, "the block back");

        g_driver.refuse = { kBlockBytes };
        g_driver.asked.clear();
        Refusal refusal;
        Range alone = Allocate(Device(), Needs(kUnit, wide), 0, &refusal);
        Check(bool(alone) && alone.block == UINT32_MAX && alone.size == wide,
              "memory of its own when a whole block is refused and a small one could not hold the range");
        Check(g_driver.asked == std::vector<VkDeviceSize>({ kBlockBytes, wide }) && Held().blocks == 0,
              "the small block is not asked for");
        Free(Device(), alone);
        Check(g_driver.live.empty(), "nothing left with the driver");
    }

    // A block given back leaves its place to the next block; and a small
    // block goes back as what it is.
    void Reused()
    {
        Fresh();
        Range before = Allocate(Device(), Needs(kUnit), 0);
        const uint32_t place = before.block;
        const VkDeviceMemory was = before.memory;
        Free(Device(), before);
        Check(GiveBackEmpty(Device()) == kBlockBytes && Held().blocks == 0 && Held().blockBytes == 0,
              "an empty block goes back when asked");
        Range after = Allocate(Device(), Needs(kUnit), 0);
        Check(after.block == place && after.memory != was && Held().blocks == 1 && Held().blockBytes == kBlockBytes,
              "the next block takes its place, with memory of its own");
        Free(Device(), after);
        Check(GiveBackEmpty(Device()) == kBlockBytes, "and goes back the same way");

        g_driver.refuse = { kBlockBytes };
        Range small = Allocate(Device(), Needs(kUnit), 0);
        Check(Held().blockBytes == kSmallBlockBytes, "a small block where a whole one is refused");
        Free(Device(), small);
        Check(GiveBackEmpty(Device()) == kSmallBlockBytes && Held().blockBytes == 0 && g_driver.live.empty(),
              "a small block is given back as a small block");
    }
}

int main()
{
    FullestFirst();
    Retired();
    Fallbacks();
    Large();
    Aliased();
    Fragmented();
    Types();
    Fits();
    Reused();
    Fresh();
    std::printf("image memory: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
