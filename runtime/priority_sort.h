#pragma once
// The order the title sorts its streamed images in, by a table of priorities:
// `ids` of them, each two bytes, lowest priority first and, of equals, the
// lowest id. Ids and priorities (signed, by id) are big-endian as the title's.
//
// The title has std::sort do it, with a call through a pointer for every two
// it compares. An order in which no two are equal has one result whatever
// sorts it, so this counts digits instead, eleven bits of a key at a time.
//
// No header of the generated code: a host test takes this one
// (tests/priority_sort_test.cpp).
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace priority_sort
{
    // False, and nothing changed: the priorities lie so far apart that the
    // title's comparison, a subtraction of 32 bits, is no order of them.
    inline bool Sort(uint8_t* ids, size_t count, const uint8_t* priorities)
    {
        const auto id = [&](size_t i) { uint16_t v; std::memcpy(&v, ids + 2 * i, 2); return uint32_t(__builtin_bswap16(v)); };
        const auto priority = [&](uint32_t of) {
            uint32_t v;
            std::memcpy(&v, priorities + size_t(4) * of, 4);
            return int64_t(int32_t(__builtin_bswap32(v)));
        };
        if (count < 2) return true;

        // An item is its priority above the lowest, then its id.
        thread_local std::vector<uint64_t> items, other;
        if (items.size() < count) items.resize(count), other.resize(count);
        int64_t least = INT64_MAX, most = INT64_MIN;
        bool idsAscend = true, sorted = true;
        for (size_t i = 0; i < count; i++)
        {
            const uint32_t which = id(i);
            const int64_t p = priority(which);
            least = std::min(least, p);
            most = std::max(most, p);
            items[i] = uint64_t(p + (int64_t(1) << 31)) << 16 | which;
            if (i && items[i] < items[i - 1]) sorted = false;
            if (i && which < uint32_t(items[i - 1] & 0xFFFF)) idsAscend = false;
        }
        if (most - least > INT32_MAX) return false;
        if (sorted) return true;

        constexpr int kDigit = 11;
        constexpr size_t kDigits = size_t(1) << kDigit;
        const uint64_t lowest = uint64_t(least + (int64_t(1) << 31)) << 16;
        const int end = 16 + std::bit_width(uint64_t(most - least));
        uint64_t* from = items.data();
        uint64_t* to = other.data();
        for (size_t i = 0; i < count; i++) from[i] -= lowest;
        if (count < 256) std::sort(from, from + count);
        else
            for (int shift = idsAscend ? 16 : 0; shift < end; shift += kDigit)
            {
                std::array<uint32_t, kDigits> place{};
                for (size_t i = 0; i < count; i++) place[from[i] >> shift & (kDigits - 1)]++;
                uint32_t before = 0;
                for (uint32_t& p : place) before += std::exchange(p, before);
                for (size_t i = 0; i < count; i++) to[place[from[i] >> shift & (kDigits - 1)]++] = from[i];
                std::swap(from, to);
            }
        for (size_t i = 0; i < count; i++)
        {
            const uint16_t v = __builtin_bswap16(uint16_t(from[i]));
            std::memcpy(ids + 2 * i, &v, 2);
        }
        return true;
    }
}
