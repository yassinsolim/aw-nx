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
    // malloc has a piece is one allocation tried and given back; how much is
    // free is every free piece of the heap walked under malloc's lock
    // (newlib's mallinfo), which no other thread allocates through meanwhile,
    // and a heap a match has used has tens of thousands of them. So the sum is
    // asked for at every look only while it matters: the heap was short at
    // the last look, there is no piece for a block, an upload has been
    // refused, or the last sum was within kHeapNear. Otherwise it is asked
    // for every kTotalFrames frames, and the looks between take the heap to
    // be as it was: kHeapNear is past kHeapLow by more than a level's load
    // takes in that time (4.5 MB a second at its fastest on the Switch).
    constexpr uint64_t kHeapNear = 2 * kHeapLow;
    constexpr uint64_t kTotalFrames = 512;

    constexpr bool AsksTotal(uint32_t pressure, bool blockPiece, bool refused, uint64_t lastTotal,
                             uint64_t framesSince)
    {
        return pressure || !blockPiece || refused || lastTotal < kHeapNear || framesSince >= kTotalFrames;
    }
}
