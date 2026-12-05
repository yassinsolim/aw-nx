// The PC's stand-in for audout (audio_sim.h): a device clock, a queue and a
// count of the times it ran dry, as switch/audio_switch.cpp keeps them.
#include "audio_sim.h"
#include "../audio_governor.h"
#include "../log.h"

#include <atomic>
#include <chrono>
#include <mutex>

#ifdef MW2_AUDIO_SIM
namespace
{
    constexpr uint32_t kDeviceFrames = 4;              // as audout's
    constexpr uint32_t kMostCushion = 20;
    constexpr int64_t kFrameNs = 1'000'000'000ll * 256 / 48000;

    std::mutex g_lock;
    bool g_open = false;
    int64_t g_busyUntil = 0;                           // when the device has played everything it was given
    bool g_dry = true;
    std::atomic<uint64_t> g_underruns{ 0 };
    audio_governor::Governor g_governor(kDeviceFrames, kMostCushion);

    int64_t Nanoseconds()
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // What the device has played by now: whole buffers still to play.
    uint32_t Held(int64_t now)
    {
        if (g_busyUntil <= now) return 0;
        return uint32_t((g_busyUntil - now + kFrameNs - 1) / kFrameNs);
    }

    // As audout's Reclaim: nothing left, and not already said, is a spell
    // of silence.
    void Notice(int64_t now)
    {
        if (Held(now) || g_dry) return;
        g_dry = true;
        const uint64_t n = g_underruns.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n <= 40 || (n & (n - 1)) == 0)
            LOGW("audout: nothing left to play (%llu time%s)", (unsigned long long)n, n == 1 ? "" : "s");
    }
}

bool audio_sim::Open()
{
    std::lock_guard g(g_lock);
    g_open = true;
    g_governor.Reset(Nanoseconds(), 0);
    LOGI("audio: a simulated audout (a PC measuring build): a buffer a frame, %u frames held when the mixer is on time",
         kDeviceFrames);
    return true;
}

void audio_sim::Write(const float*, uint32_t frames)
{
    std::lock_guard g(g_lock);
    if (!g_open) return;
    const int64_t now = Nanoseconds();
    Notice(now);
    for (uint32_t done = 0; done < frames; done += 256)
    {
        g_busyUntil = (g_busyUntil > now ? g_busyUntil : now) + kFrameNs;
        g_dry = false;
    }
}

uint32_t audio_sim::QueuedFrames()
{
    std::lock_guard g(g_lock);
    if (!g_open) return 0;
    const int64_t now = Nanoseconds();
    Notice(now);
    return Held(now);
}

uint32_t audio_sim::DeviceFrames() { return g_governor.DeviceFrames(); }
uint32_t audio_sim::CushionFrames() { return g_governor.CushionFrames(); }

void audio_sim::MixedLate(int64_t nanoseconds)
{
    g_governor.MixedLate(nanoseconds, Nanoseconds(), g_underruns.load(std::memory_order_relaxed));
}

void audio_sim::Hold(uint32_t floorFrames, bool boostCounts)
{
    g_governor.Hold(floorFrames, boostCounts, Nanoseconds());
}

void audio_sim::Parts(uint32_t& spelled, uint32_t& heard, uint32_t& floor)
{
    spelled = g_governor.Spelled();
    heard = g_governor.Heard();
    floor = g_governor.Floor();
}

uint64_t audio_sim::TakeSlowestCall() { return 0; }
uint64_t audio_sim::Underruns() { return g_underruns.load(std::memory_order_relaxed); }
#endif
