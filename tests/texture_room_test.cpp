// When the texture cache makes a texture again that found no room, and when it
// takes the Switch's heap to be short (runtime/gpu/vulkan/texture_room.h): the
// rules alone, with no device. A console is not here to run out of memory on
// demand, and what these rules are for is the frame it does:
//
//   * A refused upload waits 30 frames, then twice as long after each refusal,
//     960 at most; made, or failed for another reason, it waits no more.
//   * A frame makes two uploads that are refused. After them every upload that
//     would read a texture waits for the next frame -- one never refused as
//     much as one whose wait is up -- so three hundred waits that end together
//     are two reads a frame, not three hundred in one.
//   * Past 4096 waiting, those not bound since their wait was up are forgotten
//     first, and the rest only if that made no room.
//   * The heap is short under 128 MB free or with no piece for a block, very
//     short under 64 MB or with no piece for a small block.
//   * How much is free in all -- every free piece walked under malloc's lock --
//     is asked at every look only while the heap is short or near it, a block
//     has no piece or an upload was refused; otherwise every 512 frames.
#include "gpu/vulkan/texture_room.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
    namespace room = vk::textures::room;
    using Waits = room::Waits<uint32_t>;
    using room::Answer;

    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }

    constexpr uint64_t kMB = 1ull << 20;

    void Waiting()
    {
        Waits waits;
        Check(waits.Ask(7, 100) == Answer::New, "a texture never refused is made");
        waits.Refused(7, 100);
        Check(waits.Waiting() == 1, "a refused one waits");
        Check(waits.Ask(7, 101) == Answer::Wait && waits.Ask(7, 129) == Answer::Wait,
              "the stand-in until its wait is up");
        Check(waits.Ask(7, 130) == Answer::Again, "made again 30 frames after its first refusal");
        Check(waits.Ask(8, 101) == Answer::New, "another texture does not wait with it");

        // Refused each time it is made again: 60, 120, 240, 480, 960, 960.
        uint64_t frame = 130;
        const uint32_t expected[] = { 60, 120, 240, 480, 960, 960, 960 };
        bool doubled = true;
        for (const uint32_t wait : expected)
        {
            waits.Refused(7, frame);
            doubled = doubled && waits.Ask(7, frame + wait - 1) == Answer::Wait &&
                      waits.Ask(7, frame + wait) == Answer::Again;
            frame += wait;
        }
        Check(doubled, "the wait doubles with each refusal and stops at 960 frames");

        waits.Settled(7);
        Check(waits.Waiting() == 0 && waits.Ask(7, frame) == Answer::New, "made, it waits no more");
        waits.Refused(7, frame);
        Check(waits.Ask(7, frame + 30) == Answer::Again, "and a later refusal starts from 30 frames again");
        waits.Settled(9);
        Check(waits.Waiting() == 1, "settling one that never waited changes nothing");
        waits.Clear();
        Check(waits.Waiting() == 0 && !waits.Spent(frame), "cleared, nothing waits and the frame has its refusals back");
    }

    // The waits of textures refused together end together.
    void AFrame()
    {
        Waits waits;
        // Two hundred textures refused over a hundred frames, two a frame.
        for (uint32_t key = 0; key < 200; key++) waits.Refused(key, 1000 + key / 2);
        Check(waits.Waiting() == 200, "two hundred waiting");
        // Frame 1130: every wait is up (the last was refused in 1099).
        uint32_t again = 0;
        for (uint32_t key = 0; key < 200; key++) again += waits.Ask(key, 1130) == Answer::Again;
        Check(again == 200, "all two hundred are due in one frame");

        // The frame makes them one by one, and each is refused again.
        uint32_t made = 0, waited = 0;
        for (uint32_t key = 0; key < 200; key++)
        {
            if (waits.Ask(key, 1130) == Answer::Wait) { waited++; continue; }
            made++;
            waits.Refused(key, 1130);
        }
        Check(made == room::kRefusalsAFrame && waited == 200 - room::kRefusalsAFrame,
              "a frame reads two textures that are refused, and the rest wait for the next");
        Check(waits.Spent(1130) && !waits.Spent(1131), "the frame has had its refusals; the next has not");
        Check(waits.Ask(5000, 1130) == Answer::Wait, "a texture never refused waits out such a frame too");
        Check(waits.Ask(5000, 1131) == Answer::New && waits.Waiting() == 200,
              "and is made in the next, having left nothing behind");

        // The frames after it work through the rest, two a frame. The ones
        // refused again first are due again first, 60 frames on, and are
        // bound before the ones still on their first wait, so they take their
        // second turn before those have had a first: the last of the two
        // hundred is made again 160 frames in, not 100.
        std::vector<bool> tried(200, false);
        tried[0] = tried[1] = true;
        uint32_t left = 200 - room::kRefusalsAFrame, most = 0;
        uint64_t frame = 1131;
        for (; left && frame < 1131 + 1000; frame++)
        {
            uint32_t now = 0;
            for (uint32_t key = 0; key < 200; key++)
            {
                if (waits.Ask(key, frame) != Answer::Again) continue;
                waits.Refused(key, frame);
                now++;
                if (!tried[key])
                {
                    tried[key] = true;
                    left--;
                }
            }
            most = std::max(most, now);
        }
        Check(left == 0 && most == room::kRefusalsAFrame,
              "every one of them is made again, and never more than two are refused in a frame");
        Check(frame - 1130 == 160, "the last of them 160 frames after their waits were up together");

        // Uploads that are had do not count: a frame makes as many as it has.
        Waits roomy;
        for (uint32_t key = 0; key < 50; key++) roomy.Refused(key, key);
        uint32_t had = 0;
        for (uint32_t key = 0; key < 50; key++)
            if (roomy.Ask(key, 2000) == Answer::Again) { roomy.Settled(key); had++; }
        Check(had == 50 && roomy.Waiting() == 0, "a frame with room makes every upload whose wait is up");

        // One refusal is not the frame's last.
        Waits one;
        one.Refused(1, 10);
        Check(!one.Spent(10) && one.Ask(2, 10) == Answer::New, "one refusal leaves the frame an upload to try");
        one.Refused(2, 10);
        Check(one.Spent(10) && one.Ask(3, 10) == Answer::Wait, "the second ends it");
        one.Refused(3, 11);
        Check(!one.Spent(11), "refusals are counted a frame at a time");
    }

    void Capacity()
    {
        // Refused long ago and never bound again: forgotten when the list is
        // full, so the ones in view keep their waits.
        Waits waits;
        for (uint32_t key = 0; key < room::kWaitsMost - 1; key++) waits.Refused(key, key / 2);
        const uint64_t late = 10000;
        waits.Refused(900000, late);
        Check(waits.Waiting() == room::kWaitsMost, "the list is full");
        waits.Refused(900001, late + 1);
        Check(waits.Waiting() == 2, "one more refusal forgets those whose wait was up 960 frames ago and more");
        Check(waits.Ask(900000, late + 29) == Answer::Wait && waits.Ask(900000, late + 30) == Answer::Again,
              "and the one still in view keeps its wait");
        Check(waits.Ask(0, late + 2) == Answer::New, "a forgotten one is made as if never refused");

        // All of them in view: nothing to forget, so all of them are.
        Waits busy;
        for (uint32_t key = 0; key < room::kWaitsMost; key++) busy.Refused(key, 50000 + key / 8);
        Check(busy.Waiting() == room::kWaitsMost, "full again, every wait recent");
        busy.Refused(900000, 50000 + room::kWaitsMost / 8);
        Check(busy.Waiting() == 1, "with none to forget the waits start over");

        // One already waiting is refused again without the list being looked over.
        Waits again;
        for (uint32_t key = 0; key < room::kWaitsMost; key++) again.Refused(key, 100);
        again.Refused(5, 130);
        Check(again.Waiting() == room::kWaitsMost && again.Ask(5, 189) == Answer::Wait &&
                  again.Ask(5, 190) == Answer::Again,
              "a waiting one refused again doubles its wait, the full list left as it is");
    }

    void Heap()
    {
        Check(room::Pressure(700 * kMB, true, true) == 0, "700 MB free and a block's piece: not short");
        Check(room::Pressure(128 * kMB, true, true) == 0 && room::Pressure(128 * kMB - 1, true, true) == 1,
              "short under 128 MB free");
        Check(room::Pressure(64 * kMB, true, true) == 1 && room::Pressure(64 * kMB - 1, true, true) == 2,
              "very short under 64 MB free");
        Check(room::Pressure(300 * kMB, false, true) == 1, "short with no piece for a block, whatever is free");
        Check(room::Pressure(300 * kMB, false, false) == 2, "very short with no piece for a small block either");
        // 2 Dec, Retreat, as main lost its textures: 73 MB free, the largest piece 1 MB.
        Check(room::Pressure(73 * kMB, false, false) == 2, "the heap of 2 Dec's match is very short");

        // The sum is asked for when it can matter, and seldom when it cannot.
        Check(room::AsksTotal(0, true, false, 0, 64), "the first look asks: nothing has been seen");
        Check(!room::AsksTotal(0, true, false, 700 * kMB, 64), "700 MB seen a look ago: not asked again yet");
        Check(!room::AsksTotal(0, true, false, 700 * kMB, room::kTotalFrames - 1) &&
                  room::AsksTotal(0, true, false, 700 * kMB, room::kTotalFrames),
              "asked again 512 frames on");
        Check(room::AsksTotal(0, true, false, room::kHeapNear - 1, 64) &&
                  !room::AsksTotal(0, true, false, room::kHeapNear, 64),
              "asked at every look once the last sum was within 256 MB");
        Check(room::AsksTotal(1, true, false, 700 * kMB, 64) && room::AsksTotal(2, true, false, 700 * kMB, 64),
              "asked at every look while the heap is short");
        Check(room::AsksTotal(0, false, false, 700 * kMB, 64), "asked when a block has no piece");
        Check(room::AsksTotal(0, true, true, 700 * kMB, 8), "asked by the look an upload's refusal brought on");
        // What the looks between take the heap to be is never short: a sum
        // not asked for was at least kHeapNear, with a block's piece there.
        Check(room::Pressure(room::kHeapNear, true, true) == 0, "a look that does not ask finds no pressure");
        Check(room::kHeapNear >= 2 * room::kHeapLow, "and the floor is as far again below what it last saw");
    }
}

int main()
{
    Waiting();
    AFrame();
    Capacity();
    Heap();
    std::printf("texture room: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
