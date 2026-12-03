#pragma once
// When the texture cache makes a texture again that found no room, and when it
// takes the heap to be short: the rules alone, with no device and no driver in
// them (tests/texture_room_test.cpp); texture_cache.cpp applies them.
//
// A texture whose memory cannot be had samples the black stand-in. Kept as the
// answer for good, that was a texture black for the rest of the run: 629 of
// them in an evening's session on the Switch (2 Dec). So such an upload waits
// and is made again: kWaitLeast frames later, and twice as long after each
// refusal, up to kWaitMost.
//
// Making one again is not free. Its texture is read out of guest memory first
// -- its bytes exchanged, its tiles undone: a millisecond, and up to ten for a
// large one at the Switch's own clocks -- and only then is the driver asked
// for its memory, and refuses. Textures refused together wait as long as each
// other, so their waits are up together: a few hundred of them made again in
// one frame with the heap as short as it was is a frame of a third of a
// second, and another each time the waits double. So a frame makes only
// kRefusalsAFrame uploads that are refused: after them, an upload whose wait
// is up waits for the next frame.
//
// A texture never refused is not held back by them. Nothing says it will be
// refused -- a small one fits a hole in a block when no new block can be had
// -- and a frame has only as many of those as the title binds for the first
// time, which it reads in any case. Held back with the rest, everything new
// stayed black for as long as the waiting ones took their turns two a frame:
// a hundred frames for two hundred of them, and again at each doubling.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <unordered_map>

namespace vk::textures::room
{
    constexpr uint32_t kWaitLeast = 30, kWaitMost = 960;   // frames
    // Past this many waiting, those gone from view are forgotten, and then all.
    constexpr size_t kWaitsMost = 4096;
    constexpr uint32_t kRefusalsAFrame = 2;

    enum class Answer
    {
        New,     // never refused: made now
        Again,   // refused before and its wait is up: made again now
        Wait,    // refused before: the stand-in until its wait is up, and
                 // then until a frame that has not had its refusals
    };

    // The uploads that found no room, by fetch constant (`Key`), each with the
    // frame it is made again in.
    template <class Key, class Hash = std::hash<Key>>
    class Waits
    {
    public:
        // What an upload of `key` in `frame` does.
        Answer Ask(const Key& key, uint64_t frame) const
        {
            const auto waiting = m_waits.find(key);
            if (waiting == m_waits.end()) return Answer::New;
            if (frame < waiting->second.at || Spent(frame)) return Answer::Wait;
            return Answer::Again;
        }

        // The upload of `key` made in `frame` found no room.
        void Refused(const Key& key, uint64_t frame)
        {
            if (m_frame != frame)
            {
                m_frame = frame;
                m_refusals = 0;
            }
            m_refusals++;
            if (m_waits.size() >= kWaitsMost && m_waits.find(key) == m_waits.end())
            {
                // One whose wait was up kWaitMost frames ago has not been
                // bound since, or it would have been made again by now.
                std::erase_if(m_waits, [frame](const auto& entry) { return entry.second.at + kWaitMost < frame; });
                if (m_waits.size() >= kWaitsMost) m_waits.clear();
            }
            Wait& wait = m_waits[key];
            wait.frames = wait.frames ? std::min(wait.frames * 2, kWaitMost) : kWaitLeast;
            wait.at = frame + wait.frames;
        }

        // The upload of `key` was made, or failed for something a wait does
        // not mend: it waits no more.
        void Settled(const Key& key) { m_waits.erase(key); }

        // Whether `frame` has had its refusals.
        bool Spent(uint64_t frame) const { return m_frame == frame && m_refusals >= kRefusalsAFrame; }

        size_t Waiting() const { return m_waits.size(); }

        void Clear()
        {
            m_waits.clear();
            m_frame = ~uint64_t(0);
            m_refusals = 0;
        }

    private:
        struct Wait
        {
            uint64_t at = 0;
            uint32_t frames = 0;
        };
        std::unordered_map<Key, Wait, Hash> m_waits;
        uint64_t m_frame = ~uint64_t(0);   // the frame of the last refusal
        uint32_t m_refusals = 0;           // and how many it has had
    };

    // The Switch's heap is the guest's, the driver's and the runtime's at
    // once, and the driver's memory is malloc's: a block of the cache's image
    // memory is one piece of it. Under kHeapLow free, or with no piece for a
    // whole block, the heap is short (1); under kHeapShort, or with no piece
    // for a small block either, very short (2).
    constexpr uint64_t kHeapLow = 128ull << 20, kHeapShort = 64ull << 20;

    constexpr uint32_t Pressure(uint64_t heapFree, bool blockPiece, bool smallPiece)
    {
        return heapFree < kHeapShort || !smallPiece ? 2 : heapFree < kHeapLow || !blockPiece ? 1 : 0;
    }

    // Whether a look at the heap asks how much of it is free in all. Whether
    // malloc has a piece is one allocation tried and given back, under 100 us
    // a look on the Switch; how much is free is every free piece of the heap
    // walked under malloc's lock (newlib's mallinfo), which no other thread
    // allocates through meanwhile: 6 ms at the menu, 12 ms on average and up
    // to 19 ms in a match (2 Dec). Asked at every look once the last sum was
    // within 256 MB, that held a frame up for 12 ms every 64 for the five
    // minutes the heap stood at 205 MB. So the sum is asked for at every
    // look only while it matters: the heap was short at the last look, there
    // is no piece for a block, or an upload has been refused. Otherwise a
    // sum is good for as long as the heap needs to fall from it to kHeapLow
    // at the rate a level's load takes it (kFallMost a second), and for
    // kTotalMillis at most; the looks between take the heap to be as it was.
    //
    // That is not the fastest the heap moves. The campaign's first level
    // takes 150 MB for a few seconds, 93 s in, and gives it back (283 MB
    // free, 130 at one heartbeat, 283 again; main did the same at 512). A
    // fall like that between two sums is not this rule's to see: what is
    // asked at every look -- whether a block's piece can be had -- and an
    // upload's refusal are what bring the pass on when it is needed.
    constexpr uint64_t kFallMost = 4608ull << 10;   // bytes a second: 4.5 MB
    constexpr uint64_t kTotalMillis = 13000;

    // How many milliseconds a sum is good for.
    constexpr uint64_t TotalGoodFor(uint64_t lastTotal)
    {
        return lastTotal <= kHeapLow
                   ? 0
                   : std::min<uint64_t>((lastTotal - kHeapLow) * 1000 / kFallMost, kTotalMillis);
    }

    constexpr bool AsksTotal(uint32_t pressure, bool blockPiece, bool refused, uint64_t lastTotal,
                             uint64_t millisSince)
    {
        return pressure || !blockPiece || refused || millisSince >= TotalGoodFor(lastTotal);
    }

    // How long a frame may spend destroying the images let go of, in
    // microseconds. An image's destruction is two of the driver's calls into
    // the system, 1.3 to 1.9 ms on the Switch, and half a millisecond a frame
    // was one image a frame: at 16 frames a second with 1,850 let go a minute
    // 11,414 came to wait (2 Dec, a match on Sideshow), and with that many
    // alive in the driver a frame's texture work took twice as long for the
    // rest of the session. So the time follows the queue, 8 us for each
    // image waiting, up to an eighth of the frame before and never past 8 ms:
    // a frame of 16.7 ms gives 2 ms, one of 62 ms 7.8, and a queue of 190
    // already asks for the 2 ms.
    constexpr uint64_t kDestroyLeast = 500, kDestroyMost = 8000, kDestroyAnImage = 8;   // microseconds
    constexpr uint64_t DestroyMicroseconds(uint64_t waiting, uint64_t frameMicroseconds)
    {
        const uint64_t share = std::min<uint64_t>(std::max<uint64_t>(frameMicroseconds / 8, kDestroyLeast),
                                                  kDestroyMost);
        return std::min<uint64_t>(kDestroyLeast + waiting * kDestroyAnImage, share);
    }
}
