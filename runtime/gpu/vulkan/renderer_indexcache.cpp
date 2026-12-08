// MW2_INDEX_CACHE=1: a draw's 16-bit indices kept from frame to frame, where
// every draw used to convert its own into the frame's index stream (WriteIndices)
// -- 1.3 million indices a frame in a city street, read from guest memory and
// written again as 32-bit ones, the ring consumer's largest single copy.
//
// What is kept is the guest's indices as they are, byte-swapped and still 16
// bits, in a buffer of their own: one region of it a frame slot, so a copy is
// only ever rewritten once the slot's earlier frames, which read it, are done.
// Such a draw has no entry number in its indices, so it names its own entry of
// the draw table as its base vertex, as a draw without indices does, and is a
// hardware draw of its own: it joins no run (DrawOp). Whether that costs the
// graphics chip more than the copy saved the processor is the device's to say,
// which is what MW2_INDEX_CACHE_LEAST=<indices> is for: draws with fewer are
// converted as before and keep their runs.
//
// A copy is good while the guest has not written its indices (gpu::watch, as
// the kept vertex windows and the view cull's index windows are). It is made at
// a buffer's second meeting in the slot, unwritten since the first, so geometry
// the title writes once and draws once never takes room; a copy written since is
// made again in its place, or in a new one when a draw of this frame read the
// old. A buffer found written twice in a row -- the title's dynamic geometry --
// is let be for a while, longer each time, and converted as before. A region
// that fills is emptied at its slot's next frame, and what it held is kept again
// as it is drawn.
#include "renderer_state.h"
#include "../memory_watch.h"
#include "../../env.h"
#include "../../guest.h"
#include "../../log.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <vector>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#ifdef MW2_HAVE_VULKAN

namespace vk::renderer::detail
{
    namespace
    {
        struct Entry
        {
            uint32_t at = 0;           // in the slot's region
            uint16_t lowest = 0, highest = 0;
            uint64_t stamp = 0;        // the watch's, of the copy or of the first meeting
            uint64_t frame = 0;        // when a draw last named it
            uint64_t restUntil = 0;    // let be until this frame: written too often
            uint32_t strikes = 0;      // times in a row it was found written
            bool kept = false;         // a copy, or only met
        };

        // An index buffer's entries by its key (its physical address and its
        // count, never 0), in open addressing: a key sits where its hash puts
        // it or in the first free place after. A map's node a draw was a miss
        // in memory more than this needs on the Switch's cores.
        struct Entries
        {
            std::vector<uint64_t> keys;   // 0: free
            std::vector<Entry> values;
            uint32_t count = 0, shift = 64;

            size_t Home(uint64_t key) const { return size_t((key * 0x9E3779B97F4A7C15ull) >> shift); }

            Entry& At(uint64_t key)
            {
                if ((count + 1) * 2 > keys.size()) Grow();
                const size_t mask = keys.size() - 1;
                for (size_t at = Home(key);; at = (at + 1) & mask)
                {
                    if (keys[at] == key) return values[at];
                    if (keys[at]) continue;
                    keys[at] = key;
                    values[at] = Entry{};
                    count++;
                    return values[at];
                }
            }

            // The entries `keep` says stay, in a table as large as now.
            template <class Keep> void KeepOnly(Keep keep)
            {
                std::vector<uint64_t> oldKeys(keys.size(), 0);
                std::vector<Entry> oldValues(values.size());
                oldKeys.swap(keys);
                oldValues.swap(values);
                count = 0;
                const size_t mask = keys.size() - 1;
                for (size_t i = 0; i < oldKeys.size(); i++)
                {
                    if (!oldKeys[i] || !keep(oldValues[i])) continue;
                    size_t at = Home(oldKeys[i]);
                    while (keys[at]) at = (at + 1) & mask;
                    keys[at] = oldKeys[i];
                    values[at] = oldValues[i];
                    count++;
                }
            }

            template <class Each> void ForEach(Each each)
            {
                for (size_t i = 0; i < keys.size(); i++)
                    if (keys[i]) each(values[i]);
            }

        private:
            void Grow()
            {
                const size_t size = keys.empty() ? 4096 : keys.size() * 2;
                shift = 64 - uint32_t(std::countr_zero(size));
                std::vector<uint64_t> oldKeys(size, 0);
                std::vector<Entry> oldValues(size);
                oldKeys.swap(keys);
                oldValues.swap(values);
                count = 0;
                for (size_t i = 0; i < oldKeys.size(); i++)
                    if (oldKeys[i]) At(oldKeys[i]) = oldValues[i];
            }
        };

        struct Region
        {
            uint32_t used = 0;
            bool full = false;
            uint64_t pruned = 0;       // the frame its entries were last gone through
            Entries entries;
        };

        struct IndexCache
        {
            VkBuffer buffer = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
            uint8_t* mapped = nullptr;
            uint32_t regionBytes = 0;
            uint32_t least = 0;
            bool on = false, started = false;
            // Where the watch is a byte a page (the Switch), a buffer the
            // title keeps writing is watched as any other; where it is a page
            // protection it paces itself (renderer_viewcull.cpp).
            bool everyPage = false;
            Region regions[kFrameSlots];
            uint64_t hits = 0, copies = 0, again = 0, met = 0, refused = 0, emptied = 0, bytes = 0;
            uint64_t rested = 0, resting = 0;
        } c;

        uint64_t Watch(uint32_t physical, uint32_t bytes)
        {
            return c.everyPage ? gpu::watch::Track(physical, bytes, CompletedSerial, g.frames)
                               : gpu::watch::TrackSteady(physical, bytes, CompletedSerial, g.frames);
        }

        // The title's 16-bit indices in host byte order, and the lowest and
        // highest vertex they name, as EncodeIndices16 finds them: the restart
        // index counts as zero toward the highest and can only be the lowest
        // when nothing else is there. Nothing is read back from `out`, which
        // is write-combined memory.
        void SwapIndices16(const uint8_t* source, uint16_t* out, uint32_t count, uint16_t& lowest,
                           uint16_t& highest)
        {
            typedef uint16_t Unaligned __attribute__((aligned(1), may_alias));
            const Unaligned* in = reinterpret_cast<const Unaligned*>(source);
            constexpr uint16_t restart = 0xFFFF;
            uint16_t low = restart, high = 0;
            uint32_t i = 0;
#if defined(__aarch64__)
            if (count >= 8)
            {
                const uint16x8_t restarts = vdupq_n_u16(restart);
                uint16x8_t lows = restarts, highs = vdupq_n_u16(0);
                for (; i + 8 <= count; i += 8)
                {
                    const uint16x8_t value = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(source + size_t(i) * 2)));
                    lows = vminq_u16(lows, value);
                    highs = vmaxq_u16(highs, vbicq_u16(value, vceqq_u16(value, restarts)));
                    vst1q_u16(out + i, value);
                }
                low = vminvq_u16(lows);
                high = vmaxvq_u16(highs);
            }
#endif
            for (; i < count; i++)
            {
                const uint16_t value = __builtin_bswap16(in[i]);
                out[i] = value;
                low = value < low ? value : low;
                const uint16_t counted = value == restart ? uint16_t(0) : value;
                high = counted > high ? counted : high;
            }
            lowest = low;
            highest = high;
        }
    }

    void StartIndexCache()
    {
        const bool asked = env::Flag("MW2_INDEX_CACHE");
        if (!asked && !PlayTurnWants(kPlayIndex) && !BalanceWanted()) return;
        if (!gpu::watch::Enabled())
        {
            LOGI("renderer: MW2_INDEX_CACHE: off, without the write watch nothing says a copy is still good");
            return;
        }
        c.least = uint32_t(env::Number("MW2_INDEX_CACHE_LEAST", 0));
        c.regionBytes = uint32_t(env::Number("MW2_INDEX_CACHE_MB", 8)) << 20;
#ifdef MW2_SWITCH
        c.everyPage = true;
#endif
        VkBufferCreateInfo info{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        info.size = VkDeviceSize(c.regionBytes) * kFrameSlots;
        info.usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
        if (!c.regionBytes || vkCreateBuffer(g.device, &info, nullptr, &c.buffer) != VK_SUCCESS)
        {
            LOGW("renderer: MW2_INDEX_CACHE: no buffer for the kept indices");
            c.buffer = VK_NULL_HANDLE;
            return;
        }
        VkMemoryRequirements needs{};
        vkGetBufferMemoryRequirements(g.device, c.buffer, &needs);
        VkMemoryAllocateInfo allocate{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        allocate.allocationSize = needs.size;
        allocate.memoryTypeIndex = FindMemory(needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (allocate.memoryTypeIndex == UINT32_MAX ||
            vkAllocateMemory(g.device, &allocate, nullptr, &c.memory) != VK_SUCCESS ||
            vkBindBufferMemory(g.device, c.buffer, c.memory, 0) != VK_SUCCESS ||
            vkMapMemory(g.device, c.memory, 0, info.size, 0, reinterpret_cast<void**>(&c.mapped)) != VK_SUCCESS)
        {
            LOGW("renderer: MW2_INDEX_CACHE: no memory for the kept indices");
            StopIndexCache();
            return;
        }
        c.on = asked;
        c.started = true;
        LOGI("renderer: MW2_INDEX_CACHE: %u MB a frame slot for kept indices, draws of %u indices and more%s",
             c.regionBytes >> 20, c.least, asked ? "" : " (while MW2_BALANCE or a turn of MW2_PLAY_ARMS has it on)");
    }

    void StopIndexCache()
    {
        if (c.mapped) vkUnmapMemory(g.device, c.memory);
        if (c.buffer) vkDestroyBuffer(g.device, c.buffer, nullptr);
        if (c.memory) vkFreeMemory(g.device, c.memory, nullptr);
        c.mapped = nullptr;
        c.buffer = VK_NULL_HANDLE;
        c.memory = VK_NULL_HANDLE;
        c.on = false;
    }

    void IndexCacheSet(bool on) { c.on = on && c.buffer; }

    void BeginIndexCache()
    {
        Region& region = c.regions[g.slot];
        if (!c.buffer) return;
        if (region.full)
        {
            // What was kept is met: each is copied again at its next draw,
            // into the emptied region, if the guest has not written it.
            region.entries.ForEach([](Entry& entry) { entry.kept = false; });
            region.used = 0;
            region.full = false;
            c.emptied++;
        }
        // Buffers no draw has named for a while: the title's dynamic
        // geometry, met once each, would otherwise pile up here. One let be
        // stays while it is, with what it has earned.
        constexpr uint64_t kForgetFrames = 300;
        if (g.frames < region.pruned + kForgetFrames) return;
        region.pruned = g.frames;
        region.entries.KeepOnly([](const Entry& entry) {
            return entry.kept || entry.restUntil > g.frames || entry.frame + kForgetFrames >= g.frames;
        });
    }

    bool IndicesKept(uint32_t address, uint32_t count, CachedIndices& out)
    {
        if (!c.on || count < c.least) return false;
        // The watch answers for the physical arena alone.
        if (address < guest::kPhysicalBase || address >= guest::kPhysicalEnd) return false;
        const uint32_t physical = address - guest::kPhysicalBase;
        const uint32_t bytes = count * 2;
        const uint32_t size = (bytes + 15) & ~15u;
        Region& region = c.regions[g.slot];
        if (size > c.regionBytes) return false;
        Entry& entry = region.entries.At(uint64_t(physical) << 32 | count);
        if (entry.restUntil)
        {
            if (g.frames < entry.restUntil)
            {
                c.resting++;
                return false;
            }
            // Met afresh.
            entry.restUntil = 0;
            entry.frame = 0;
        }
        const bool unwritten = entry.stamp && gpu::watch::Unwritten(physical, bytes, entry.stamp);
        const uint32_t regionAt = g.slot * c.regionBytes;
        if (unwritten && entry.kept)
        {
            entry.frame = g.frames;
            entry.strikes = 0;
            c.hits++;
            out = { c.buffer, (regionAt + entry.at) / 2, entry.lowest, entry.highest };
            return true;
        }
        // Met in this frame already, by another pass over the same geometry:
        // not yet.
        if (unwritten && entry.frame == g.frames) return false;
        // Written since it was watched, or never watched (pages that pace
        // themselves): twice in a row, and it is let be.
        if (!unwritten && entry.frame && ++entry.strikes >= 2)
        {
            entry.restUntil = g.frames + (16ull << std::min(entry.strikes - 2, 5u));
            entry.stamp = 0;
            entry.kept = false;   // its place stays taken until the region is emptied
            c.rested++;
            return false;
        }
        uint64_t stamp = entry.stamp;
        if (!unwritten)
        {
            // Watched from here on, before it is read.
            stamp = Watch(physical, bytes);
            if (!entry.kept || !stamp)
            {
                // The first meeting, or a met one written since: the draw
                // converts its own.
                entry.stamp = stamp;
                entry.frame = g.frames;
                entry.kept = false;
                c.met++;
                return false;
            }
        }
        // A place of its own: the copy's, unless a draw of this frame reads
        // that one -- the title rewrites some index buffers between draws.
        uint32_t at = entry.at;
        if (!entry.kept || entry.frame == g.frames)
        {
            if (region.used + size > c.regionBytes)
            {
                region.full = true;
                c.refused++;
                entry.kept = false;
                return false;
            }
            at = region.used;
            region.used += size;
        }
        else
            c.again++;
        uint16_t low, high;
        SwapIndices16(guest::Base() + guest::Fold(address), reinterpret_cast<uint16_t*>(c.mapped + regionAt + at),
                      count, low, high);
        if (low > high) low = high;
        entry.at = at;
        entry.lowest = low;
        entry.highest = high;
        entry.stamp = stamp;
        entry.frame = g.frames;
        entry.kept = true;
        c.copies++;
        c.bytes += bytes;
        out = { c.buffer, (regionAt + at) / 2, low, high };
        return true;
    }

    void ReportIndexCache()
    {
        // Said after the renderer has gone, and with it the buffer.
        if (!c.started) return;
        LOGI("renderer: MW2_INDEX_CACHE: %llu draws drew from kept indices, %llu copies made (%llu MB; %llu of"
             " them again in place, the guest had written them), %llu first meetings, %llu refused for room;"
             " regions emptied %llu times; %llu times a buffer written again and again was let be, %llu draws"
             " of such buffers",
             (unsigned long long)c.hits, (unsigned long long)c.copies, (unsigned long long)(c.bytes >> 20),
             (unsigned long long)c.again, (unsigned long long)c.met, (unsigned long long)c.refused,
             (unsigned long long)c.emptied, (unsigned long long)c.rested, (unsigned long long)c.resting);
    }
}

#endif  // MW2_HAVE_VULKAN
