#pragma once
// The Switch's heap in two: large pieces from its end downwards, here, and
// everything else from its start upwards, newlib's malloc as before
// (heap_switch.cpp).
//
// One malloc held both, and the small things that live long -- the pipeline
// cache's objects, the driver's shaders, a texture's records -- came to sit
// between the large ones that come and go: a texture cache's 16 MB block, a
// thread's 8 MB stack, the 150 MB copy the pipeline cache is saved from. Seven
// levels into one launch 400 MB of the heap were free in no piece over 2 MB,
// 99 texture uploads found no memory, and a session without the shaders'
// release ended in its third level (3 Dec 2026). A hole a block left could not
// even take the next block: memalign asks malloc for the size and the
// alignment together, 16 MB and 64 KB, and the hole is 16 MB.
//
// Here a large piece is whole 64 KB granules with nothing of the allocator's
// inside it, the smallest free run that fits takes it, and a run given back
// is one with its free neighbours at once, so a block's hole is the next
// block's place. The zone grows downwards only as far as malloc's own end
// (`floor`), and gives its lowest granules back as soon as they are free, so
// what lies between the two is either's to take.
//
// The rules alone: no memory is touched and no lock is taken (the caller
// holds malloc's). tests/heap_zone_test.cpp runs them on a PC.
//
// A piece never grows where it lies, and one made smaller keeps all its
// granules while it still uses more than half of them (heap_switch.cpp's
// realloc): a piece that grows is moved, as malloc's large ones mostly were.
#include <cstddef>
#include <cstdint>

namespace heap
{
    class Zone
    {
    public:
        static constexpr size_t kGranule = size_t(64) << 10;
        // 4 GB of granules: more than a Switch's heap.
        static constexpr uint32_t kMost = 1u << 16;

        // [base, end) is what the zone may come to hold, from `end` down.
        void Start(uintptr_t base, uintptr_t end)
        {
            m_base = (base + kGranule - 1) & ~uintptr_t(kGranule - 1);
            const uintptr_t granules = end > m_base ? (end - m_base) / kGranule : 0;
            m_count = uint32_t(granules < kMost ? granules : kMost);
            m_low = m_count;
            m_used = 0;
        }
        bool Started() const { return m_count != 0; }

        // The zone's lowest address: malloc's own end may not pass it.
        uintptr_t Boundary() const { return m_base + uintptr_t(m_low) * kGranule; }
        uintptr_t End() const { return m_base + uintptr_t(m_count) * kGranule; }
        bool Owns(const void* piece) const
        {
            const uintptr_t at = uintptr_t(piece);
            return m_count && at >= Boundary() && at < End();
        }

        // `bytes` in whole granules at a multiple of `alignment` (a power of
        // two), or null: no free run takes it and the zone cannot grow to
        // `floor` or below. Nothing changes when it is null.
        void* Allocate(size_t bytes, size_t alignment, uintptr_t floor)
        {
            // Before the rounding, which a size near the top of size_t would
            // wrap to no granules at all: malloc(-1) is refused, as newlib
            // refuses it.
            if (!m_count || bytes > size_t(m_count) * kGranule) return nullptr;
            const uint32_t n = uint32_t((uint64_t(bytes ? bytes : 1) + kGranule - 1) / kGranule);
            if (alignment < kGranule) alignment = kGranule;

            // The smallest free run it fits in, the highest of those.
            uint32_t best = UINT32_MAX, bestLength = UINT32_MAX, bestAt = 0;
            for (uint32_t i = m_low; i < m_count; i += Length(i))
            {
                if (m_run[i] > 0) continue;
                const uint32_t length = Length(i);
                if (length < n || length > bestLength) continue;
                uint32_t at = 0;
                if (!Place(i, i + length, n, alignment, at)) continue;
                best = i;
                bestLength = length;
                bestAt = at;
            }
            if (best != UINT32_MAX)
            {
                // At the run's high end: what is left of it lies towards
                // the boundary, where it may be given back.
                const uint32_t end = best + bestLength;
                m_run[best] = 0;
                if (bestAt > best) m_run[best] = -int32_t(bestAt - best);
                m_run[bestAt] = int32_t(n);
                if (bestAt + n < end) m_run[bestAt + n] = -int32_t(end - bestAt - n);
                m_used += n;
                return reinterpret_cast<void*>(m_base + uintptr_t(bestAt) * kGranule);
            }

            // Downwards. The lowest run is in use (Free gives a free one
            // back at once), so the new piece ends where the zone began.
            uint32_t at = 0;
            if (m_low < n || !Place(0, m_low, n, alignment, at)) return nullptr;
            if (m_base + uintptr_t(at) * kGranule < floor) return nullptr;
            m_run[at] = int32_t(n);
            if (at + n < m_low) m_run[at + n] = -int32_t(m_low - at - n);
            m_low = at;
            m_used += n;
            return reinterpret_cast<void*>(m_base + uintptr_t(at) * kGranule);
        }

        // The bytes given back; zero when `piece` is not the start of one of
        // the zone's pieces.
        size_t Free(void* piece)
        {
            uint32_t at = 0;
            if (!Find(piece, at)) return 0;
            uint32_t length = uint32_t(m_run[at]);
            const size_t bytes = size_t(length) * kGranule;
            m_used -= length;
            // One run with the free ones beside it.
            const uint32_t next = at + length;
            if (next < m_count && m_run[next] < 0)
            {
                length += uint32_t(-m_run[next]);
                m_run[next] = 0;
            }
            uint32_t before = UINT32_MAX;
            for (uint32_t i = m_low; i < at; i += Length(i)) before = i;
            if (before != UINT32_MAX && m_run[before] < 0)
            {
                length += uint32_t(-m_run[before]);
                m_run[at] = 0;
                at = before;
            }
            m_run[at] = -int32_t(length);
            if (at == m_low)
            {
                m_run[at] = 0;
                m_low += length;
            }
            return bytes;
        }

        // A piece's size in bytes, zero when `piece` is not the start of one.
        size_t SizeOf(const void* piece) const
        {
            uint32_t at = 0;
            return Find(piece, at) ? size_t(m_run[at]) * kGranule : 0;
        }

        size_t UsedBytes() const { return size_t(m_used) * kGranule; }
        // Free inside the zone: above its lowest piece.
        size_t FreeBytes() const { return size_t(m_count - m_low - m_used) * kGranule; }
        size_t LargestFree() const
        {
            uint32_t most = 0;
            for (uint32_t i = m_low; i < m_count; i += Length(i))
                if (m_run[i] < 0 && Length(i) > most) most = Length(i);
            return size_t(most) * kGranule;
        }
        // Every run from the boundary up: its address, its bytes, whether it
        // is in use. For the census and the tests.
        template <typename Each>
        void Runs(Each each) const
        {
            for (uint32_t i = m_low; i < m_count; i += Length(i))
                each(m_base + uintptr_t(i) * kGranule, size_t(Length(i)) * kGranule, m_run[i] > 0);
        }

    private:
        uint32_t Length(uint32_t at) const { return uint32_t(m_run[at] < 0 ? -m_run[at] : m_run[at]); }

        // Where `n` granules go in [from, to): as high as the alignment lets.
        bool Place(uint32_t from, uint32_t to, uint32_t n, size_t alignment, uint32_t& at) const
        {
            if (to - from < n) return false;
            const uintptr_t highest = m_base + uintptr_t(to - n) * kGranule;
            const uintptr_t aligned = highest & ~uintptr_t(alignment - 1);
            if (aligned < m_base + uintptr_t(from) * kGranule) return false;
            at = uint32_t((aligned - m_base) / kGranule);
            return true;
        }

        bool Find(const void* piece, uint32_t& at) const
        {
            const uintptr_t address = uintptr_t(piece);
            if (!Owns(piece) || (address - m_base) % kGranule) return false;
            at = uint32_t((address - m_base) / kGranule);
            return m_run[at] > 0;
        }

        uintptr_t m_base = 0;
        uint32_t m_count = 0;   // granules of the arena above m_base
        uint32_t m_low = 0;     // the zone's first granule; m_count when it holds nothing
        uint32_t m_used = 0;
        // At a run's first granule its length, negative when it is free;
        // zero elsewhere.
        int32_t m_run[kMost] = {};
    };
}
