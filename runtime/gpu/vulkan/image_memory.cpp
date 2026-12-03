// See image_memory.h.
#include "image_memory.h"
#include "../../heap_owner.h"

#ifdef MW2_HAVE_VULKAN

#include <algorithm>
#include <iterator>
#include <map>
#include <vector>

namespace
{
    using namespace vk::imagememory;

    struct Block
    {
        VkDeviceMemory memory = VK_NULL_HANDLE;
        uint32_t type = 0;
        VkDeviceSize size = 0;   // kBlockBytes, or kSmallBlockBytes where a whole one could not be had
        VkDeviceSize used = 0;
        // Images bound to a range of it, those whose range Retire gave back
        // too: it goes back to the driver only once none is.
        uint32_t bound = 0;
        // The free ranges by offset, neighbours merged, so a block nothing is
        // left on is one range again.
        std::map<VkDeviceSize, VkDeviceSize> free;
    };

    std::vector<Block> g_blocks;   // a freed block's entry is kept, empty, and reused
    Totals g_totals;

    // The first free range of the block that holds `size` at `alignment`.
    bool Carve(Block& block, VkDeviceSize size, VkDeviceSize alignment, VkDeviceSize& offset)
    {
        for (auto range = block.free.begin(); range != block.free.end(); ++range)
        {
            const VkDeviceSize start = range->first, end = start + range->second;
            const VkDeviceSize at = (start + alignment - 1) / alignment * alignment;
            if (at + size > end) continue;
            block.free.erase(range);
            if (at > start) block.free[start] = at - start;
            if (at + size < end) block.free[at + size] = end - (at + size);
            block.used += size;
            offset = at;
            return true;
        }
        return false;
    }

    // [start, start + size) free again, merged with its neighbours.
    void GiveBack(Block& block, VkDeviceSize start, VkDeviceSize size)
    {
        const VkDeviceSize bytes = size;
        auto next = block.free.lower_bound(start);
        if (next != block.free.begin())
        {
            auto before = std::prev(next);
            if (before->first + before->second == start)
            {
                start = before->first;
                size += before->second;
                block.free.erase(before);
            }
        }
        if (next != block.free.end() && start + size == next->first)
        {
            size += next->second;
            block.free.erase(next);
        }
        block.free[start] = size;
        block.used -= bytes;
        g_totals.usedBytes -= bytes;
    }

    void Drop(VkDevice device, Block& block)
    {
        vkFreeMemory(device, block.memory, nullptr);
        g_totals.blocks--;
        g_totals.blockBytes -= block.size;
        block = Block{};
    }

    // A range of the block at `index`, carved already.
    Range Take(uint32_t index, Range range)
    {
        Block& block = g_blocks[index];
        block.bound++;
        range.memory = block.memory;
        range.block = index;
        g_totals.usedBytes += range.size;
        return range;
    }

    Range Alone(VkDevice device, VkDeviceSize size, uint32_t type, Refusal* refusal, bool forWant)
    {
        Range range;
        range.size = size;
        VkMemoryAllocateInfo allocate{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        allocate.allocationSize = size;
        allocate.memoryTypeIndex = type;
        const VkResult result = vkAllocateMemory(device, &allocate, nullptr, &range.memory);
        if (result != VK_SUCCESS)
        {
            if (refusal) *refusal = { result, size, true, forWant };
            return Range{};
        }
        g_totals.alone++;
        g_totals.aloneBytes += size;
        if (forWant) g_totals.aloneForWant++;
        return range;
    }
}

Range vk::imagememory::Allocate(VkDevice device, const VkMemoryRequirements& needs, uint32_t type,
                                Refusal* refusal)
{
    const heap::Owned owned(heap::kTextureMemory);
    if (needs.size > kBlockBytes / 4) return Alone(device, needs.size, type, refusal, false);
    const VkDeviceSize alignment = needs.alignment ? needs.alignment : 1;
    // A range takes whole units of its alignment: the gap after one fits
    // nothing aligned as it is, and the block's count would call it free. NVK
    // on the Switch gives a level's textures about twice their bytes.
    Range range;
    range.size = (needs.size + alignment - 1) / alignment * alignment;

    // The fullest block with room for it by its count first.
    static std::vector<uint32_t> order;
    order.clear();
    for (uint32_t index = 0; index < uint32_t(g_blocks.size()); index++)
    {
        const Block& block = g_blocks[index];
        if (block.memory && block.type == type && block.size - block.used >= range.size) order.push_back(index);
    }
    std::sort(order.begin(), order.end(),
              [](uint32_t a, uint32_t b) { return g_blocks[a].used > g_blocks[b].used; });
    for (const uint32_t index : order)
        if (Carve(g_blocks[index], range.size, alignment, range.offset)) return Take(index, range);

    // A new block; where the driver cannot have a whole one, a quarter of
    // one (which still holds anything that is not given memory of its own),
    // and then memory of the range's own. A block the range would not fit
    // on is not asked for: an alignment past a quarter of a block rounds a
    // range past a small one.
    for (const VkDeviceSize bytes : { kBlockBytes, kSmallBlockBytes })
    {
        if (range.size > bytes) continue;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkMemoryAllocateInfo allocate{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        allocate.allocationSize = bytes;
        allocate.memoryTypeIndex = type;
        const VkResult result = vkAllocateMemory(device, &allocate, nullptr, &memory);
        if (result != VK_SUCCESS)
        {
            if (refusal) *refusal = { result, bytes, false, false };
            if (result != VK_ERROR_OUT_OF_HOST_MEMORY && result != VK_ERROR_OUT_OF_DEVICE_MEMORY) return Range{};
            continue;
        }
        uint32_t index = 0;
        while (index < g_blocks.size() && g_blocks[index].memory) index++;
        if (index == g_blocks.size()) g_blocks.emplace_back();
        Block& block = g_blocks[index];
        block.memory = memory;
        block.type = type;
        block.size = bytes;
        block.used = 0;
        block.bound = 0;
        block.free.clear();
        block.free[0] = bytes;
        g_totals.blocks++;
        g_totals.blockBytes += bytes;
        if (bytes != kBlockBytes) g_totals.smallBlocks++;
        Carve(block, range.size, alignment, range.offset);
        return Take(index, range);
    }
    return Alone(device, range.size, type, refusal, true);
}

void vk::imagememory::Retire(Range& range)
{
    if (!range.memory || range.block == UINT32_MAX) return;
    GiveBack(g_blocks[range.block], range.offset, range.size);
    range.memory = VK_NULL_HANDLE;
    range.offset = range.size = 0;
    g_totals.retired++;
    g_totals.retiredInAll++;
}

void vk::imagememory::Free(VkDevice device, Range& range)
{
    if (range.block == UINT32_MAX)
    {
        if (!range.memory) return;
        vkFreeMemory(device, range.memory, nullptr);
        g_totals.alone--;
        g_totals.aloneBytes -= range.size;
        range = Range{};
        return;
    }
    Block& block = g_blocks[range.block];
    if (range.memory) GiveBack(block, range.offset, range.size);
    else g_totals.retired--;
    block.bound--;
    range = Range{};

    // An empty block goes back to the device when another of its type has
    // room for what comes next, so a level's worth of blocks is not kept for
    // the menu.
    if (block.used || block.bound) return;
    for (const Block& other : g_blocks)
        if (&other != &block && other.memory && other.type == block.type &&
            other.size - other.used >= kBlockBytes / 4)
        {
            Drop(device, block);
            return;
        }
}

uint64_t vk::imagememory::GiveBackEmpty(VkDevice device)
{
    uint64_t bytes = 0;
    for (Block& block : g_blocks)
        if (block.memory && !block.used && !block.bound)
        {
            bytes += block.size;
            Drop(device, block);
        }
    return bytes;
}

void vk::imagememory::Shutdown(VkDevice device)
{
    for (Block& block : g_blocks)
        if (block.memory) vkFreeMemory(device, block.memory, nullptr);
    g_blocks.clear();
    g_totals = Totals{};
}

vk::imagememory::Totals vk::imagememory::Held() { return g_totals; }

#endif  // MW2_HAVE_VULKAN
