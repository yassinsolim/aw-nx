// When a draw may keep a texture slot's answer (runtime/gpu/vulkan/texture_answer.h):
// the rule alone, with no device. The rest of the proof is in the cache's own
// code, which this test reads along with:
//
//   * Upload of a fetch it already names does, besides answering, three things:
//     marks the image bound in the frame (lastBound) and animates it once a
//     frame, marks it bound in the segment (boundSegment), and calls
//     RefreshIfChanged -- which in the frame's second and later asks only
//     queues a texture seen rewritten for the segment's re-read.
//   * A new frame, an image let go and MemoryWritten move the epoch, so an
//     answer does not survive them. The end of a segment does not: BoundAgain
//     does the segment's share, and that is all an answer owes it.
//   * A copy's answer and "no texture" are not kept across a segment's end.
#include "gpu/vulkan/texture_answer.h"

#include <cstdio>
#include <string>

namespace
{
    namespace answer = vk::textures::answer;
    using answer::Verdict;

    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::printf("FAIL: %s\n", what.c_str());
    }

    const uint32_t kFetch[6] = { 2, 0x1234, 0x40000, 4, 5, 6 };

    answer::Answer Made(const answer::Moment& at, uint64_t id = 7, uint32_t copyScale = 0)
    {
        answer::Answer a{};
        std::copy(kFetch, kFetch + 6, a.fetch);
        a.id = id;
        a.epoch = at.epoch;
        a.resolveEpoch = at.resolveEpoch;
        a.segment = at.segment;
        a.copyScale = copyScale;
        a.valid = true;
        return a;
    }
}

int main()
{
    const answer::Moment now{ 10, 3, 5 };
    const answer::Answer held = Made(now);

    // The same segment: kept, with or without the switch.
    Check(answer::Judge(held, kFetch, now, false) == Verdict::Keep, "same segment, switch off: kept");
    Check(answer::Judge(held, kFetch, now, true) == Verdict::Keep, "same segment, switch on: kept");

    // The next segment of the frame.
    const answer::Moment next{ 10, 3, 6 };
    Check(answer::Judge(held, kFetch, next, false) == Verdict::Lookup, "next segment, switch off: looked up");
    Check(answer::Judge(held, kFetch, next, true) == Verdict::KeepAndRebind,
          "next segment, switch on: kept and bound again");
    Check(answer::Judge(held, kFetch, { 10, 3, 500 }, true) == Verdict::KeepAndRebind,
          "many segments later in the frame: kept and bound again");

    // What does end an answer, in either mode: a new frame or memory written or an image let go
    // (the epoch), a resolve, other dwords, nothing held.
    for (bool on : { false, true })
    {
        const char* mode = on ? "switch on" : "switch off";
        Check(answer::Judge(held, kFetch, { 11, 3, 5 }, on) == Verdict::Lookup,
              std::string("epoch moved, same segment, ") + mode);
        Check(answer::Judge(held, kFetch, { 11, 3, 6 }, on) == Verdict::Lookup,
              std::string("epoch moved, next segment, ") + mode);
        Check(answer::Judge(held, kFetch, { 10, 4, 5 }, on) == Verdict::Lookup,
              std::string("resolve epoch moved, same segment, ") + mode);
        Check(answer::Judge(held, kFetch, { 10, 4, 6 }, on) == Verdict::Lookup,
              std::string("resolve epoch moved, next segment, ") + mode);
        uint32_t other[6];
        std::copy(kFetch, kFetch + 6, other);
        other[5] ^= 1;
        Check(answer::Judge(held, other, now, on) == Verdict::Lookup, std::string("other dwords, ") + mode);
        other[5] ^= 1;
        other[0] ^= 0x80000000u;
        Check(answer::Judge(held, other, next, on) == Verdict::Lookup, std::string("other first dword, ") + mode);
        answer::Answer none{};
        Check(answer::Judge(none, kFetch, now, on) == Verdict::Lookup, std::string("nothing held, ") + mode);
        answer::Answer invalid = held;
        invalid.valid = false;
        Check(answer::Judge(invalid, kFetch, now, on) == Verdict::Lookup, std::string("invalid, ") + mode);
    }

    // A copy's answer and "no texture" last the segment, not its end.
    const answer::Answer copy = Made(now, 9, 2);
    Check(answer::Judge(copy, kFetch, now, true) == Verdict::Keep, "a copy's answer is kept within the segment");
    Check(answer::Judge(copy, kFetch, next, true) == Verdict::Lookup, "a copy's answer is looked up in the next segment");
    const answer::Answer nothing = Made(now, 0, 0);
    Check(answer::Judge(nothing, kFetch, now, true) == Verdict::Keep, "no texture is kept within the segment");
    Check(answer::Judge(nothing, kFetch, next, true) == Verdict::Lookup, "no texture is looked up in the next segment");

    // Rebinding moves the segment on, so the next draw of it keeps without another call.
    answer::Answer moving = held;
    Check(answer::Judge(moving, kFetch, next, true) == Verdict::KeepAndRebind, "first draw of the segment rebinds");
    moving.segment = next.segment;
    Check(answer::Judge(moving, kFetch, next, true) == Verdict::Keep, "the second draw of the segment only keeps");

    // MW2_DRAW_SKIP: a whole draw's texture words kept for the draw after it.
    {
        static answer::DrawAnswer memo;
        int vertexShader = 0, pixelShader = 0, otherShader = 0;
        uint32_t regs[32 * 6] = {};
        for (uint32_t i = 0; i < 6; i++) regs[2 * 6 + i] = kFetch[i];
        for (uint32_t i = 0; i < 6; i++) regs[5 * 6 + i] = kFetch[i] + 1;
        const uint32_t slots = (1u << 2) | (1u << 5);
        const uint32_t variant[4] = { 1, 0, 2, 1 };
        uint32_t words[40] = {};
        for (uint32_t i = 0; i < 40; i++) words[i] = 100 + i;
        const uint32_t scaled[2] = { 4, 0 };
        const answer::Moment moment{ 10, 3, 5 };
        Check(!answer::SameDraw(memo, &vertexShader, &pixelShader, slots, variant, moment, 20, 20, regs),
              "nothing remembered: not the same draw");
        answer::RememberDraw(memo, &vertexShader, &pixelShader, slots, variant, moment, 20, 20, regs, words - 0,
                             scaled);
        Check(memo.words[0] == words[20] && memo.words[19] == words[39], "the words are kept from `first`");
        Check(answer::SameDraw(memo, &vertexShader, &pixelShader, slots, variant, moment, 20, 20, regs),
              "the same shaders, dwords, moment: the same draw");
        Check(!answer::SameDraw(memo, &otherShader, &pixelShader, slots, variant, moment, 20, 20, regs), "other vertex shader");
        Check(!answer::SameDraw(memo, &vertexShader, &otherShader, slots, variant, moment, 20, 20, regs), "other pixel shader");
        Check(!answer::SameDraw(memo, &vertexShader, &pixelShader, slots | 1u, variant, moment, 20, 20, regs), "other slots");
        Check(!answer::SameDraw(memo, &vertexShader, &pixelShader, slots, variant, moment, 20, 24, regs), "other word count");
        const uint32_t other[4] = { 1, 0, 2, 2 };
        Check(!answer::SameDraw(memo, &vertexShader, &pixelShader, slots, other, moment, 20, 20, regs), "other shadow scale");
        Check(!answer::SameDraw(memo, &vertexShader, &pixelShader, slots, variant, { 11, 3, 5 }, 20, 20, regs),
              "the epoch moved: an upload, an eviction or memory written");
        Check(!answer::SameDraw(memo, &vertexShader, &pixelShader, slots, variant, { 10, 4, 5 }, 20, 20, regs),
              "a resolve");
        Check(!answer::SameDraw(memo, &vertexShader, &pixelShader, slots, variant, { 10, 3, 6 }, 20, 20, regs),
              "the segment moved: a pass or a frame");
        regs[5 * 6 + 3] ^= 1;   // a sampler change is in the dwords
        Check(!answer::SameDraw(memo, &vertexShader, &pixelShader, slots, variant, moment, 20, 20, regs),
              "a dword of a slot it reads differs");
        regs[5 * 6 + 3] ^= 1;
        regs[7 * 6] = 99;       // a slot neither shader reads
        Check(answer::SameDraw(memo, &vertexShader, &pixelShader, slots, variant, moment, 20, 20, regs),
              "a slot neither shader reads does not matter");
        memo.valid = false;
        Check(!answer::SameDraw(memo, &vertexShader, &pixelShader, slots, variant, moment, 20, 20, regs), "invalidated");

        // The vertex windows a fetch block was made for.
        Check(answer::Covers(100, 50, 100, 150), "a window inside, to the end");
        Check(answer::Covers(100, 50, 120, 130), "a window inside");
        Check(!answer::Covers(100, 50, 99, 130), "starts before");
        Check(!answer::Covers(100, 50, 120, 151), "ends after");
    }

    std::printf("texture-answer: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
