#include "audio_probe.h"
#include "log.h"
#include "platform.h"

#include <atomic>
#include <chrono>
#include <climits>
#include <cstdio>
#include <thread>

namespace
{
    using Clock = std::chrono::steady_clock;

    constexpr auto kSleep = std::chrono::milliseconds(2);

    struct Counters
    {
        std::atomic<uint64_t> wakes{ 0 }, over2{ 0 }, over5{ 0 }, over20{ 0 };
        std::atomic<int64_t> worstNs{ 0 };
    };
    Counters g_counters[audio_probe::kClasses];
    std::atomic<bool> g_started{ false };

    void Probe(void* arg)
    {
        const auto klass = audio_probe::Class(reinterpret_cast<uintptr_t>(arg));
        switch (klass)
        {
        case audio_probe::kAudio:  platform::GuestThreadPriority(16, 0); break;
        case audio_probe::kTitle:  platform::GuestThreadPriority(); break;
        case audio_probe::kLowest: platform::GuestThreadPriority(INT_MIN, 0); break;
        case audio_probe::kClasses: return;
        }
        Counters& mine = g_counters[klass];
        for (;;)
        {
            const auto asked = Clock::now() + kSleep;
            std::this_thread::sleep_until(asked);
            const int64_t late = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - asked).count();
            mine.wakes.fetch_add(1, std::memory_order_relaxed);
            if (late > 2'000'000) mine.over2.fetch_add(1, std::memory_order_relaxed);
            if (late > 5'000'000) mine.over5.fetch_add(1, std::memory_order_relaxed);
            if (late > 20'000'000) mine.over20.fetch_add(1, std::memory_order_relaxed);
            int64_t worst = mine.worstNs.load(std::memory_order_relaxed);
            while (late > worst && !mine.worstNs.compare_exchange_weak(worst, late, std::memory_order_relaxed)) {}
        }
    }

    const char* NameOf(uint32_t klass)
    {
        switch (klass)
        {
        case audio_probe::kAudio:  return "audio class";
        case audio_probe::kTitle:  return "title's";
        case audio_probe::kLowest: return "lowest";
        }
        return "?";
    }
}

void audio_probe::Start()
{
    if (g_started.exchange(true)) return;
    for (uint32_t k = 0; k < kClasses; k++)
        if (!platform::StartThread(&Probe, reinterpret_cast<void*>(uintptr_t(k)), 64u * 1024u, "audio probe"))
            LOGW("audio: a probe thread (%s) could not be started", NameOf(k));
    LOGI("audio: probes on: threads of three priorities that sleep 2 ms and say how late they ran again");
}

std::string audio_probe::Take(int64_t worthNs, bool always)
{
    std::string line;
    bool worthy = always;
    char part[160];
    for (uint32_t k = 0; k < kClasses; k++)
    {
        Counters& c = g_counters[k];
        const uint64_t wakes = c.wakes.exchange(0, std::memory_order_relaxed);
        const uint64_t over2 = c.over2.exchange(0, std::memory_order_relaxed);
        const uint64_t over5 = c.over5.exchange(0, std::memory_order_relaxed);
        const uint64_t over20 = c.over20.exchange(0, std::memory_order_relaxed);
        const int64_t worst = c.worstNs.exchange(0, std::memory_order_relaxed);
        if (worst >= worthNs) worthy = true;
        std::snprintf(part, sizeof part, "%s%s thread woke %llu times, worst %.1f ms late (over 2 ms %llu, 5 ms %llu, 20 ms %llu)",
                      k ? "; " : "", NameOf(k), (unsigned long long)wakes, double(worst) / 1e6,
                      (unsigned long long)over2, (unsigned long long)over5, (unsigned long long)over20);
        line += part;
    }
    return worthy ? "audio: probes: " + line : std::string();
}
