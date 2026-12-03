// When the texture cache makes a texture again that found no room, and when it
// takes the Switch's heap to be short (runtime/gpu/vulkan/texture_room.h): the
// rules alone, with no device. A console is not here to run out of memory on
// demand, and what these rules are for is the frame it does:
//
//   * A refused upload waits 30 frames, then twice as long after each refusal,
//     960 at most; made, or failed for another reason, it waits no more.
//   * A frame makes two uploads that are refused. After them an upload whose
//     wait is up waits for the next frame, so three hundred waits that end
//     together are two reads a frame, not three hundred in one.
//   * A texture never refused is never held back by them: it is made in the
//     frame that binds it, in every frame the waiting ones take their turns in.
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
        Check(waits.Ask(5000, 1130) == Answer::New && waits.Waiting() == 200,
              "a texture never refused is made in such a frame all the same");

        // The frames after it work through the rest, two a frame. The ones
        // refused again first are due again first, 60 frames on, and are
        // bound before the ones still on their first wait, so they take their
        // second turn before those have had a first: the last of the two
        // hundred is made again 160 frames in, not 100.
        std::vector<bool> tried(200, false);
        tried[0] = tried[1] = true;
        uint32_t left = 200 - room::kRefusalsAFrame, most = 0, newOnes = 0, newMade = 0;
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
            // What the title binds for the first time in that frame, after
            // them in the frame's draws: made, though the frame has had its
            // refusals -- and one that is had leaves nothing behind.
            const uint32_t fresh = 100000 + uint32_t(frame);
            newOnes++;
            newMade += waits.Ask(fresh, frame) == Answer::New;
        }
        Check(left == 0 && most == room::kRefusalsAFrame,
              "every one of them is made again, and never more than two are refused in a frame");
        Check(frame - 1130 == 160, "the last of them 160 frames after their waits were up together");
        Check(newOnes == 159 && newMade == newOnes && waits.Waiting() == 200,
              "and in every one of those frames a texture never refused was made");

        // Uploads that are had do not count: a frame makes as many as it has.
        Waits roomy;
        for (uint32_t key = 0; key < 50; key++) roomy.Refused(key, key);
        uint32_t had = 0;
        for (uint32_t key = 0; key < 50; key++)
            if (roomy.Ask(key, 2000) == Answer::Again) { roomy.Settled(key); had++; }
        Check(had == 50 && roomy.Waiting() == 0, "a frame with room makes every upload whose wait is up");

        // One refusal is not the frame's last, and the count is a frame's.
        Waits one;
        one.Refused(5, 0);
        one.Refused(6, 0);
        one.Refused(1, 40);
        Check(!one.Spent(40) && one.Ask(5, 40) == Answer::Again,
              "one refusal leaves the frame an upload to make again");
        one.Refused(5, 40);
        Check(one.Spent(40) && one.Ask(6, 40) == Answer::Wait, "the second ends it for one whose wait is up");
        Check(one.Ask(7, 40) == Answer::New, "and not for one never refused");
        one.Refused(7, 40);
        Check(one.Ask(8, 40) == Answer::New, "however many of those the frame has refused");
        Check(!one.Spent(41) && one.Ask(6, 41) == Answer::Again, "refusals are counted a frame at a time");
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
        Check(room::AsksTotal(0, true, false, 0, 1600), "the first look asks: nothing has been seen");
        Check(!room::AsksTotal(0, true, false, 700 * kMB, 1600), "700 MB seen a look ago: not asked again yet");
        Check(!room::AsksTotal(0, true, false, 700 * kMB, room::kTotalMillis - 1) &&
                  room::AsksTotal(0, true, false, 700 * kMB, room::kTotalMillis),
              "asked again 13 seconds on");
        // 2 Dec, Retreat with the fix: the heap stood at 205 MB for five
        // minutes, a look every 1.6 s, and each sum took 12 ms of a frame.
        Check(!room::AsksTotal(0, true, false, 205 * kMB, 1600) &&
                  !room::AsksTotal(0, true, false, 205 * kMB, 12800) &&
                  room::AsksTotal(0, true, false, 205 * kMB, 13000),
              "a heap standing at 205 MB is summed every 13 s, not at every look");
        Check(room::TotalGoodFor(150 * kMB) > 4000 && room::TotalGoodFor(150 * kMB) < 5000,
              "22 MB above the floor is good for as long as 4.5 MB a second takes to fall them");
        Check(room::AsksTotal(0, true, false, 130 * kMB, 1600) && room::AsksTotal(0, true, false, room::kHeapLow, 0),
              "asked at every look close above the floor, and always at it");
        Check(room::AsksTotal(1, true, false, 700 * kMB, 64) && room::AsksTotal(2, true, false, 700 * kMB, 64),
              "asked at every look while the heap is short");
        Check(room::AsksTotal(0, false, false, 700 * kMB, 64), "asked when a block has no piece");
        Check(room::AsksTotal(0, true, true, 700 * kMB, 8), "asked by the look an upload's refusal brought on");
        // What the looks between take the heap to be is never short: a sum
        // is not good for longer than the heap needs to reach the floor.
        for (const uint64_t mb : { 129ull, 150ull, 205ull, 256ull, 700ull })
            Check(mb * kMB - room::TotalGoodFor(mb * kMB) * room::kFallMost / 1000 >= room::kHeapLow,
                  "a sum of " + std::to_string(mb) + " MB is still above the floor when it is asked again");
        Check(room::Pressure(room::kHeapLow, true, true) == 0, "a look that does not ask finds no pressure");
    }

    // How long a frame may spend destroying let-go images (room::DestroyMicroseconds).
    void Destroying()
    {
        constexpr uint64_t kAFrame60 = 16667, kAFrame16 = 62500;
        // What the console measured for one image: 1.3 to 1.9 ms.
        constexpr uint64_t kAnImage = 1900;
        Check(room::DestroyMicroseconds(0, kAFrame60) == 500 && room::DestroyMicroseconds(5, 1000) == 500,
              "with nothing waiting, and in the shortest frame, it is the half millisecond it was");
        Check(room::DestroyMicroseconds(100, kAFrame60) == 1300 && room::DestroyMicroseconds(190, kAFrame60) == 2020,
              "8 us more for each image waiting");
        Check(room::DestroyMicroseconds(11414, kAFrame60) == kAFrame60 / 8 &&
                  room::DestroyMicroseconds(11414, kAFrame16) == kAFrame16 / 8,
              "an eighth of the frame before at the most");
        Check(room::DestroyMicroseconds(11414, 5000000) == 8000 && room::DestroyMicroseconds(1u << 30, 1u << 30) == 8000,
              "and never past 8 ms, whatever the frame before took");
        // The most a match let go was 2,737 a minute (21 frames a second).
        for (const uint64_t frame : { kAFrame60, uint64_t(33333), uint64_t(47619), kAFrame16 })
            Check(room::DestroyMicroseconds(4096, frame) / kAnImage * (60000000 / frame) > 2737,
                  "a long queue goes down faster than a match fills it at " + std::to_string(1000000 / frame) +
                      " frames a second");
        Check(room::DestroyMicroseconds(64, kAFrame16) / kAnImage * (60000000 / kAFrame16) < 2737,
              "a short one is left to the frames that follow");
    }
}

int main()
{
    Waiting();
    AFrame();
    Capacity();
    Heap();
    Destroying();
    std::printf("texture room: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
