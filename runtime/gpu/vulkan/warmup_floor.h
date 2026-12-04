#pragma once
// When the warm-up of a previous run's recorded pipelines asks how much of the
// Switch's heap is free, and when it stops for want of it
// (MW2_WARMUP_FLOOR_MB): the rules alone, with no heap, no clock and no driver
// in them (tests/warmup_floor_test.cpp); renderer_pipelines.cpp applies them.
//
// Every pipeline the warm-up builds stays in the one heap the guest, the
// driver and the runtime share, so below a floor of free memory it builds no
// more (renderer_pipelines.cpp, RoomToWarm). How much is free is every free
// piece of the heap walked under malloc's lock (newlib's mallinfo,
// texture_room.h), and no other thread allocates meanwhile: 3 to 6.5 ms a
// walk while a game starts, 12 on average in a match. v0.3.1's first draft
// asked before every record of the list, under the queue's lock, whether or
// not the record's pipeline was there already. The test lists have 1,300 to
// 3,500 records; a player's had 31,402, for 2,861 pipelines, and the walks
// were 157 to 182 s of every start in which the title's own load waited for
// malloc: the multiplayer menu after 240 s where v0.3.0 had it after 70
// (4 Dec 2026, the same console, list and caches).
//
// So the heap is asked only for a pipeline that is about to be built -- the
// caller looks for the pipeline first -- and one answer is good for
// kPipelines of them, and for kMillis. The floor holds as before: a figure
// under it stops the warm-up, and on a figure over it at most kPipelines are
// built. So the warm-up takes the heap at most that many pipelines under the
// floor, and the three its other threads were building while the heap was
// read, which a figure cannot have: 67 pipelines. A pipeline is 24 KB of the
// heap (31,000 of them took 710 MB on 1 Dec; 17 to 18 KB by the census of
// 3 Dec, in pieces of 64 KB at most): 1.6 MB under a floor of 1024 MB, where
// the least a seven-map session left free in play was 206 MB with a 64 MB
// piece to be had throughout.
//
// The time is the texture cache's (texture_room.h, kTotalMillis): it is not
// what bounds the memory -- the count is -- but what keeps a figure taken at
// the menu from answering in a match. A list the driver has to compile is
// built a few pipelines a second in play, and a walk then is a late frame:
// one every 64 pipelines or 13 s, not one a pipeline.
#include <cstdint>
#include <mutex>

namespace vk::renderer::warmup_floor
{
    constexpr uint32_t kPipelines = 64;
    constexpr uint64_t kMillis = 13000;

    class Floor
    {
    public:
        // `bytes`: the free memory the warm-up leaves. 0 is no floor, and the
        // heap is then never asked.
        explicit Floor(uint64_t bytes) : m_floor(bytes) {}

        // Whether the warm-up may build one more pipeline, at `nowMillis` on a
        // clock that does not go back. `heapFree` -- the walk -- is called
        // only when there is no figure, the last has had its pipelines or its
        // time; a thread that asks meanwhile waits for the answer, with none
        // of the renderer's locks held, and having read its clock before
        // that walk finds the figure new, not older than time. A figure
        // under the floor answers no for as long as it is good.
        template <class HeapFree>
        bool Room(uint64_t nowMillis, HeapFree&& heapFree)
        {
            if (!m_floor) return true;
            std::lock_guard lock(m_lock);
            const bool spent = m_seen >= m_floor && !m_left;
            if (!m_asked || spent || nowMillis >= m_at + kMillis)
            {
                m_seen = heapFree();
                m_at = nowMillis;
                m_left = kPipelines;
                m_asked++;
            }
            if (m_seen < m_floor) return false;
            m_left--;
            return true;
        }

        // How many times the heap has been asked.
        uint64_t Asked() const
        {
            std::lock_guard lock(m_lock);
            return m_asked;
        }

    private:
        const uint64_t m_floor;
        mutable std::mutex m_lock;
        uint64_t m_seen = 0, m_at = 0, m_asked = 0;
        uint32_t m_left = 0;
    };
}
