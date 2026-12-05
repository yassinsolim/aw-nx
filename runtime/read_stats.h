// How long the title's reads took, by what it was reading: a film (a Bink
// file, which a movie's sound is carried in), a streamed sound, or anything
// else (the fastfiles, the image packs). The sound's counters
// (apu/audio_stats.h) say once a second what the last second's held, so a
// stall of the card shows beside a gap in a film's sound, and a read that did
// not wait on the card shows as one that did not.
//
// Written by whichever thread reads (kernel/files.cpp), read and reset by the
// mixer's thread; plain atomics, no lock.
#pragma once

#include <atomic>
#include <cstdint>

namespace read_stats
{
    enum Class : uint8_t { kOther, kFilm, kSound, kClasses };

    struct Window
    {
        uint64_t reads = 0, bytes = 0, nanoseconds = 0, longestNs = 0;
    };

    namespace detail
    {
        struct Counters
        {
            std::atomic<uint64_t> reads{ 0 }, bytes{ 0 }, nanoseconds{ 0 }, longestNs{ 0 };
        };
        inline Counters& Of(Class c)
        {
            static Counters counters[kClasses];
            return counters[c];
        }
    }

    // A read of `bytes` that took `nanoseconds`.
    inline void Note(Class c, uint64_t bytes, uint64_t nanoseconds)
    {
        detail::Counters& counters = detail::Of(c);
        counters.reads.fetch_add(1, std::memory_order_relaxed);
        counters.bytes.fetch_add(bytes, std::memory_order_relaxed);
        counters.nanoseconds.fetch_add(nanoseconds, std::memory_order_relaxed);
        uint64_t longest = counters.longestNs.load(std::memory_order_relaxed);
        while (nanoseconds > longest &&
               !counters.longestNs.compare_exchange_weak(longest, nanoseconds, std::memory_order_relaxed)) {}
    }

    // What the class's reads have been since the last Take, and starts again.
    inline Window Take(Class c)
    {
        detail::Counters& counters = detail::Of(c);
        Window w;
        w.reads = counters.reads.exchange(0, std::memory_order_relaxed);
        w.bytes = counters.bytes.exchange(0, std::memory_order_relaxed);
        w.nanoseconds = counters.nanoseconds.exchange(0, std::memory_order_relaxed);
        w.longestNs = counters.longestNs.exchange(0, std::memory_order_relaxed);
        return w;
    }
}
