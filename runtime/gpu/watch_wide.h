#pragma once
// Which sixteens of a range's pages gpu::watch::Unwritten asks at once
// (MW2_WATCH_WIDE, memory_watch.cpp): the walk alone, with no tables
// (tests/watch_wide_test.cpp).
//
// A range of sixteen pages or more is asked in sixteens from its first page.
// The pages left over at its end, fewer than sixteen, are asked with the
// sixteen that end at the range's last page: some of those were asked a
// moment before, and asking a page twice changes nothing. A sixteen that is
// not all unwritten ends the walk, and the pages from the walk's place on are
// asked one at a time by the caller, which is what marks a written page.
// A range of fewer than sixteen pages is left to the caller whole: the
// sixteen would reach past its end. One of four pages or more may be asked at
// once all the same (MW2_WATCH_SHORT), with the sixteen from its first page
// and only the range's own lanes of the answer (Short, Lanes).
#include <cstdint>

namespace gpu::watch::wide
{
    constexpr uint32_t kPages = 16;

    // The first page of [first, last] still to be asked one at a time;
    // last + 1 when none is. `unwritten(q)` says whether the sixteen pages
    // from q are all unwritten, and is asked only of sixteens inside the
    // range.
    template <typename Unwritten>
    uint32_t Walk(uint32_t first, uint32_t last, Unwritten&& unwritten)
    {
        uint32_t q = first;
        for (; q + (kPages - 1) <= last; q += kPages)
            if (!unwritten(q)) return q;
        if (q > last || q == first) return q;
        return unwritten(last - (kPages - 1)) ? last + 1 : q;
    }

    // The fewest pages worth asking so: fewer cost as much one at a time.
    constexpr uint32_t kShort = 4;

    // Whether the pages from `first` to `last`, of a table of `table` pages,
    // can be asked so: the sixteen read from `first` has to end inside it.
    constexpr bool Short(uint32_t first, uint32_t last, uint32_t table)
    {
        const uint32_t count = last - first + 1;
        return count >= kShort && count < kPages && first + kPages <= table;
    }

    // Sixteen bytes, the first `count` of them all ones and the rest zero.
    inline const uint8_t* Lanes(uint32_t count)
    {
        static constexpr uint8_t kLanes[2 * kPages] = {
            255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
        };
        return kLanes + (kPages - count);
    }
}
