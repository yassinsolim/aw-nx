// When the warm-up of a previous run's recorded pipelines asks how much of the
// Switch's heap is free (runtime/gpu/vulkan/warmup_floor.h): the rules alone,
// with a clock made of milliseconds and a heap that is a number. The asking is
// every free piece of the real heap walked under malloc's lock, and what these
// rules are for is that it happens seldom and the floor holds all the same:
//
//   * No floor (MW2_WARMUP_FLOOR_MB=0): the heap is never asked.
//   * One answer is good for 64 pipelines; the 65th asks again.
//   * And for 13 s: an older one is asked again with pipelines left on it.
//   * An answer under the floor is no, and no again without a walk while it
//     is good; once it is old the heap is asked again and may have room.
//   * Whatever a pipeline takes, the warm-up takes the heap at most 64
//     pipelines under the floor.
//   * Four threads asking at once walk the heap once for 64 pipelines between
//     them, not once each -- nor once more for a thread that read its clock
//     before the walk it then waited for.
#include "gpu/vulkan/warmup_floor.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

namespace
{
    using vk::renderer::warmup_floor::Floor;
    using vk::renderer::warmup_floor::kMillis;
    using vk::renderer::warmup_floor::kPipelines;

    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stdout, "FAIL: %s\n", what.c_str());
    }

    constexpr uint64_t kMB = 1ull << 20;
    constexpr uint64_t kFloor = 1024 * kMB;

    // A heap that is a number, and how often it was asked for.
    struct Heap
    {
        uint64_t free = 0;
        uint64_t walks = 0;
        auto Ask()
        {
            return [this] {
                walks++;
                return free;
            };
        }
    };

    void NoFloor()
    {
        Floor none(0);
        Heap heap{ 1 * kMB };
        bool room = true;
        for (uint32_t i = 0; i < 100000; i++) room = room && none.Room(i, heap.Ask());
        Check(room && heap.walks == 0 && none.Asked() == 0,
              "with no floor every pipeline has room and the heap is never asked, however little is free");
    }

    void GoodForItsPipelines()
    {
        Floor floor(kFloor);
        Heap heap{ 1100 * kMB };
        Check(floor.Asked() == 0 && heap.walks == 0, "nothing is asked before the first pipeline");
        bool room = true;
        for (uint32_t i = 0; i < kPipelines; i++) room = room && floor.Room(1000, heap.Ask());
        Check(room && heap.walks == 1, "the first pipeline asks the heap, and the answer is good for 64 of them");
        Check(floor.Room(1000, heap.Ask()) && heap.walks == 2, "the 65th asks again");
        for (uint32_t i = 1; i < 10 * kPipelines; i++) room = room && floor.Room(1000 + i, heap.Ask());
        Check(room && heap.walks == 11 && floor.Asked() == 11, "704 pipelines are eleven walks of the heap");

        Floor exact(kFloor);
        Heap atIt{ kFloor };
        Check(exact.Room(0, atIt.Ask()), "a heap with exactly the floor free has room, as it had");
        atIt.free = kFloor - 1;
        Floor under(kFloor);
        Check(!under.Room(0, atIt.Ask()), "and one byte less has none");
    }

    void GoodForItsTime()
    {
        Floor floor(kFloor);
        Heap heap{ 1100 * kMB };
        Check(floor.Room(5000, heap.Ask()) && floor.Room(5000 + kMillis - 1, heap.Ask()) && heap.walks == 1,
              "an answer is good for 13 s");
        Check(floor.Room(5000 + kMillis, heap.Ask()) && heap.walks == 2,
              "and at 13 s it is asked again, though it had pipelines left");
        // The second answer's 64 begin with it: 63 more, then a walk.
        bool room = true;
        for (uint32_t i = 1; i < kPipelines; i++) room = room && floor.Room(5000 + kMillis + 1, heap.Ask());
        Check(room && heap.walks == 2 && floor.Room(5000 + kMillis + 1, heap.Ask()) && heap.walks == 3,
              "the answer asked for its age is good for 64 pipelines of its own");

        // Two of the warm-up's threads: one reads its clock, the other walks
        // the heap, and the first comes after it with the earlier time.
        Floor late(kFloor);
        Heap again{ 1100 * kMB };
        Check(late.Room(9000, again.Ask()) && late.Room(8990, again.Ask()) && late.Room(0, again.Ask()) &&
                  again.walks == 1,
              "a thread that read its clock before the last walk finds that walk's answer new, and does not walk");
    }

    void UnderTheFloor()
    {
        Floor floor(kFloor);
        Heap heap{ 1000 * kMB };
        Check(!floor.Room(0, heap.Ask()) && heap.walks == 1, "under the floor there is no room");
        bool none = true;
        for (uint32_t i = 1; i < 1000; i++) none = none && !floor.Room(i, heap.Ask());
        Check(none && heap.walks == 1, "and no again, without a walk, for as long as the answer is good");
        heap.free = 1100 * kMB;
        Check(!floor.Room(kMillis - 1, heap.Ask()) && heap.walks == 1,
              "memory given back meanwhile is not seen until the answer is old");
        Check(floor.Room(kMillis, heap.Ask()) && heap.walks == 2, "then the heap is asked again and has room");

        // Room, then none: the answer that says so is the one after the last
        // pipeline the answer before allowed.
        Floor falling(kFloor);
        Heap low{ kFloor + 1 };
        bool room = true;
        for (uint32_t i = 0; i < kPipelines; i++) room = room && falling.Room(0, low.Ask());
        low.free = kFloor - 1;
        Check(room && !falling.Room(0, low.Ask()) && low.walks == 2,
              "a heap that fell under the floor is found so at the next walk");
    }

    // The warm-up's own pipelines take the heap down: how far under the floor
    // does it get before it stops, whatever a pipeline takes?
    void TheFloorHolds()
    {
        for (const uint64_t each : { uint64_t(1), uint64_t(24) << 10, uint64_t(64) << 10, uint64_t(1) << 20 })
        {
            Floor floor(kFloor);
            Heap heap{ kFloor + 300 * each + each / 2 };
            uint64_t built = 0;
            while (built < 100000 && floor.Room(0, heap.Ask()))
            {
                heap.free -= each;
                built++;
            }
            const uint64_t under = heap.free < kFloor ? kFloor - heap.free : 0;
            Check(built >= 300 && built < 100000 && under <= kPipelines * each,
                  "pipelines of " + std::to_string(each) + " bytes: the warm-up stops " + std::to_string(under) +
                      " bytes under the floor after " + std::to_string(built) + " of them, at most 64 pipelines' worth");
            Check(heap.walks <= built / kPipelines + 2,
                  "and has walked the heap " + std::to_string(heap.walks) + " times for them");
        }
    }

    // The warm-up's four threads at once, each reading the clock before it
    // asks: each waits for the one walk, and none walks for having read its
    // clock before the walk it waited for.
    void FourThreads()
    {
        Floor floor(kFloor);
        std::atomic<uint64_t> walks{ 0 }, room{ 0 };
        const auto ask = [&walks] {
            walks++;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            return 1100 * kMB;
        };
        const auto now = [] {
            return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now().time_since_epoch()).count());
        };
        std::vector<std::thread> threads;
        for (int thread = 0; thread < 4; thread++)
            threads.emplace_back([&] {
                for (uint32_t i = 0; i < 4 * kPipelines; i++) room += floor.Room(now(), ask);
            });
        for (std::thread& thread : threads) thread.join();
        Check(room == 16 * kPipelines && walks == 16 && floor.Asked() == 16,
              "four threads asking for 1024 pipelines between them walk the heap 16 times (" +
                  std::to_string(walks.load()) + ")");
    }
}

int main()
{
    NoFloor();
    GoodForItsPipelines();
    GoodForItsTime();
    UnderTheFloor();
    TheFloorHolds();
    FourThreads();
    std::printf("warm-up floor: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
