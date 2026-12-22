#pragma once
// When a draw may keep the answer an earlier draw got for a texture slot
// instead of asking the texture cache again (TexturesFor, renderer_draw.cpp):
// the rule alone, with no device (tests/texture_answer_test.cpp).
//
// An answer is the id vk::textures::Upload gave for six fetch dwords. Asked
// again it gives the same id, and has nothing more to do, until one of these
// moves:
//   * the epoch: a new frame (lastBound for eviction, Animate and the frame's
//     one look at whether the memory changed are all owed again), an image let
//     go (Unname) or memory the guest or a copy wrote (MemoryWritten);
//   * the resolve epoch: a resolve may have changed what a copy answers.
// What an asking owes the segment, and nothing else of what it does, is
//   * boundSegment, which BoundInThisSegment reads to see whether a copy about
//     to overwrite memory is a texture this segment's draws still sample; and
//   * a place on the segment's list of textures to read again, for one the
//     title has been seen to rewrite (RefreshIfChanged's queueForSegment).
// Both are what vk::textures::BoundAgain does, and it does only those, so an
// answer is kept across a segment's end as long as the first bind of it in each
// later segment calls it. That is why the end of a segment does not move the
// epoch (EndSegment) and why the segment is a field of its own.
//
// Not kept across a segment's end:
//   * a copy's answer (copyScale): Adopt's entry for a resolve's view is made
//     where the lookup is, and nothing here has shown it owes the segment
//     nothing;
//   * no answer (id 0): a texture that found no room asks again in the frame
//     (texture_room.h), and an unreadable one is not worth the doubt.
#include <cstdint>
#include <cstring>

namespace vk::textures::answer
{
    struct Moment
    {
        uint64_t epoch, resolveEpoch, segment;
    };

    struct Answer
    {
        uint32_t fetch[6];
        uint64_t id, epoch, resolveEpoch, segment;
        uint32_t copyScale;   // the scale of the resolve's copy bound, 0 for none
        bool valid;
    };

    enum class Verdict
    {
        Lookup,          // ask the cache
        Keep,            // this answer, as in this segment's earlier draws
        KeepAndRebind,   // this answer, and BoundAgain(id) for the segment
    };

    inline Verdict Judge(const Answer& held, const uint32_t (&fetch)[6], const Moment& now,
                         bool acrossSegments)
    {
        if (!held.valid || held.epoch != now.epoch || held.resolveEpoch != now.resolveEpoch ||
            std::memcmp(held.fetch, fetch, sizeof held.fetch) != 0)
            return Verdict::Lookup;
        if (held.segment == now.segment) return Verdict::Keep;
        if (acrossSegments && !held.copyScale && held.id) return Verdict::KeepAndRebind;
        return Verdict::Lookup;
    }

    // MW2_DRAW_SKIP: the whole of a draw's texture words, kept for the draw
    // after it. Judge, slot by slot, would keep every answer of such a draw
    // (same fetch dwords, same epochs, same segment), so what TexturesFor
    // wrote for the first is what it would write for the second: the same
    // two shaders, the same dwords in every slot either reads, the same
    // moment, and the same few numbers the words are shaped by. A texture
    // uploaded or let go, memory the watch reports written, a resolve (each
    // of them moves the epoch or the resolve epoch), a segment's end and a
    // new frame all change the moment; a sampler is in the fetch dwords.
    constexpr uint32_t kDrawFetchSlots = 32;
    constexpr uint32_t kDrawWords = 320;     // at least bindings::kRecordMostWords

    struct DrawAnswer
    {
        bool valid;
        const void* vertex;
        const void* pixel;
        uint32_t slots;           // the fetch slots either shader reads
        uint32_t variant[4];      // what else shapes the words
        Moment moment;
        uint32_t first, count;    // the words kept: values[first, first + count)
        uint32_t scaled[2];
        uint32_t fetch[kDrawFetchSlots][6];
        uint32_t words[kDrawWords];
    };

    // `regs` is the fetch window of the register file, six dwords a slot.
    inline bool SameDraw(const DrawAnswer& held, const void* vertex, const void* pixel, uint32_t slots,
                         const uint32_t (&variant)[4], const Moment& now, uint32_t first, uint32_t count,
                         const uint32_t* regs)
    {
        if (!held.valid || held.vertex != vertex || held.pixel != pixel || held.slots != slots ||
            held.first != first || held.count != count ||
            std::memcmp(held.variant, variant, sizeof held.variant) != 0 ||
            held.moment.epoch != now.epoch || held.moment.resolveEpoch != now.resolveEpoch ||
            held.moment.segment != now.segment)
            return false;
        for (uint32_t bits = slots; bits; bits &= bits - 1)
        {
            const uint32_t slot = uint32_t(__builtin_ctz(bits));
            if (std::memcmp(held.fetch[slot], regs + slot * 6, sizeof held.fetch[slot]) != 0) return false;
        }
        return true;
    }

    inline void RememberDraw(DrawAnswer& held, const void* vertex, const void* pixel, uint32_t slots,
                             const uint32_t (&variant)[4], const Moment& now, uint32_t first, uint32_t count,
                             const uint32_t* regs, const uint32_t* values, const uint32_t (&scaled)[2])
    {
        held.vertex = vertex;
        held.pixel = pixel;
        held.slots = slots;
        std::memcpy(held.variant, variant, sizeof held.variant);
        held.moment = now;
        held.first = first;
        held.count = count;
        held.scaled[0] = scaled[0];
        held.scaled[1] = scaled[1];
        for (uint32_t bits = slots; bits; bits &= bits - 1)
        {
            const uint32_t slot = uint32_t(__builtin_ctz(bits));
            std::memcpy(held.fetch[slot], regs + slot * 6, sizeof held.fetch[slot]);
        }
        std::memcpy(held.words, values + first, count * 4);
        held.valid = true;
    }

    // Whether a vertex fetch block made for the windows held covers a draw
    // whose window in the same buffer is [first, last) dwords.
    inline bool Covers(uint32_t heldFirst, uint32_t heldDwords, uint32_t first, uint32_t last)
    {
        return first >= heldFirst && uint64_t(last) <= uint64_t(heldFirst) + heldDwords;
    }
}
