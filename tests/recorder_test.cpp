// The recorder's queue (gpu/vulkan/recorder.cpp), its thread run for real and
// no device in it: every call is made once and in order whatever the recorder
// was doing when it was queued, a recorder that went to sleep is woken by the
// calls that are due, and a thread that waits for a call is woken by it. A
// wake that is lost leaves a wait for ever, which the watchdog below makes a
// failure.
//
//   * small calls, waited for after every few of them: the recorder is asleep
//     or going to sleep at nearly every one, which is where a wake could be
//     lost between its last look and its sleep;
//   * a pause before a call, so the recorder has long been asleep;
//   * calls slow enough that the waiting thread goes to sleep, waited for by
//     three threads at once for different places in the queue: the wait ends
//     with its own call made, and the nearest one's does not lose the others';
//   * calls of many sizes, several times the ring's length, none waited for:
//     the wrap and the wait for room;
//   * a recorder stopped while it sleeps, and started again.
#include "crash.h"
#include "platform.h"
#include "recorder.h"
#include "report.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>

// What recorder.cpp asks of the rest of the runtime.
void platform::SetThreadAffinity(ThreadAffinityRole, uint32_t) {}
void crash::RegisterThread(const char*) {}
bool report::TimesKept() { return false; }
report::Timed::Timed(Time what) : time(what) {}
report::Timed::~Timed() {}

namespace
{
    std::atomic<uint64_t> g_next{ 0 };   // written by the recorder: the number the next call has
    uint64_t g_outOfOrder = 0;
    uint64_t g_queued = 0;

    void Made(uint64_t number)
    {
        g_outOfOrder += number != g_next.load(std::memory_order_relaxed);
        g_next.store(number + 1, std::memory_order_relaxed);
    }

    template <uint32_t Words> void Queue(bool now = false)
    {
        std::array<uint64_t, Words> with{};
        with.back() = with.front() = g_queued++;
        vk::record::Command([with](VkCommandBuffer) { Made(with.front() == with.back() ? with.front() : ~0ull); }, now);
    }

    void QueueSlow(uint32_t microseconds)
    {
        vk::record::Command([number = g_queued++, microseconds](VkCommandBuffer) {
            std::this_thread::sleep_for(std::chrono::microseconds(microseconds));
            Made(number);
        });
    }

    int Failed(const char* what)
    {
        std::printf("FAILED: %s: %llu queued, %llu made, %llu out of order\n", what, (unsigned long long)g_queued,
                    (unsigned long long)g_next.load(), (unsigned long long)g_outOfOrder);
        std::fflush(stdout);
        std::_Exit(1);   // the watchdog is still asleep
    }
}

int main()
{
    std::thread([] {
        for (uint64_t seen = ~0ull, still = 0; still < 30;)
        {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            const uint64_t at = g_next.load(std::memory_order_relaxed);
            still = at == seen ? still + 1 : 0;
            seen = at;
        }
        Failed("nothing was made for half a minute, a wake was lost");
    }).detach();

    for (int run = 0; run < 3; run++)
    {
        vk::record::Start();
        if (!vk::record::Threaded()) Failed("the recorder has no thread");

        for (uint32_t i = 0; i < 40000; i++)
        {
            for (uint32_t call = 0; call <= i % 3; call++) Queue<1>();
            // Some tens of steps' difference in when the wait comes, to meet
            // the recorder at each point of its way to sleep.
            for (uint32_t spin = 0; spin < i % 97; spin++) std::atomic_signal_fence(std::memory_order_seq_cst);
            vk::record::Drain();
            if (g_next != g_queued) Failed("waited for, not made");
        }
        for (uint32_t i = 0; i < 100; i++)
        {
            std::this_thread::sleep_for(std::chrono::microseconds(500));
            Queue<2>(true);
            vk::record::Drain();
            if (g_next != g_queued) Failed("after a pause, not made");
        }
        for (uint32_t i = 0; i < 200; i++)
        {
            struct Place { uint64_t position, number; } places[3];
            for (Place& place : places)
            {
                QueueSlow(40 + i % 7 * 30);
                for (uint32_t call = 0; call < 5; call++) Queue<1>();
                place = { vk::record::Position(), g_queued };
            }
            std::atomic<uint32_t> early{ 0 };
            const auto wait = [&early](Place place) {
                vk::record::WaitFor(place.position);
                if (g_next < place.number) early++;
            };
            // The furthest first and the nearest last, so that the place asked
            // for moves back under a thread already asleep.
            std::thread furthest(wait, places[2]), middle(wait, places[1]);
            wait(places[0]);
            furthest.join();
            middle.join();
            if (early) Failed("a wait ended before its call was made");
        }
        for (uint32_t i = 0; i < 300000; i++)
        {
            Queue<1>();
            Queue<9>();
            Queue<40>();
        }
        vk::record::Drain();
        if (g_next != g_queued) Failed("past the ring's end, not made");

        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        vk::record::Stop();
        if (vk::record::Threaded()) Failed("stopped, and still threaded");
    }
    if (g_outOfOrder) Failed("order");
    std::printf("recorder: ok, %llu calls\n", (unsigned long long)g_next.load());
    std::fflush(stdout);
    std::_Exit(0);   // the watchdog is still asleep
}
