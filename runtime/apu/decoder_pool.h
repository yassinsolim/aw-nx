// Open decoders no voice is using, by the kind of stream each was opened for.
// Opening one builds its transforms' tables; the title gives a hardware context
// to a new sound many times a second, often of another rate or channel count
// than the last. The tables depend on the kind alone, so a decoder a context is
// done with serves the next sound of its kind, whichever context plays it.
#pragma once

#include <array>
#include <cstddef>
#include <mutex>
#include <vector>

namespace apu
{
    template <class Decoder, size_t Kinds>
    class DecoderPool
    {
    public:
        // One of the kind, or null: open one.
        Decoder* Take(size_t kind)
        {
            std::lock_guard<std::mutex> guard(lock_);
            std::vector<Decoder*>& idle = idle_[kind];
            if (idle.empty()) return nullptr;
            Decoder* decoder = idle.back();     // the last used, for the caches
            idle.pop_back();
            return decoder;
        }

        // `decoder` holds nothing of its last stream (flushed).
        void Give(size_t kind, Decoder* decoder)
        {
            std::lock_guard<std::mutex> guard(lock_);
            idle_[kind].push_back(decoder);
        }

    private:
        std::mutex lock_;
        std::array<std::vector<Decoder*>, Kinds> idle_;
    };
}
