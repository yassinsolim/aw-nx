// horizon::audio: audout, the system's plain PCM output -- 48 kHz, stereo,
// 16-bit. The title mixes 5.1 float; it is folded here with the weights the
// Android sink uses, so the two sound alike.
//
// Each of the title's 5.333 ms frames is a buffer of its own, handed to
// audout as soon as it is mixed, so what audout holds is known to the frame
// and the mixer keeps it at a cushion (apu/audio.cpp): what audout needs when
// the mixer is on time, and more for a while after the mixer has finished
// frames late, after audout has played silence, and while the game is in a
// boot, a load or a film (audio_cushion.h, audio_governor.h). Four frames to a
// buffer, counted with the one being filled as if audout had it, left audout
// nothing to play every time the mixer was a little late: in the campaign's
// opening, 832 gaps in 88 seconds of sound.
#include "horizon.h"
#include "../audio_governor.h"
#include "../log.h"

#include <switch.h>
#include <malloc.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <utility>

namespace
{
    constexpr uint32_t kGuestChannels = 6;
    constexpr uint32_t kFrameSamples = 256;            // one title frame, 5.333 ms
    constexpr uint32_t kFrameBytes = kFrameSamples * 2 * sizeof(int16_t);
    constexpr uint32_t kBufferStride = 0x1000;         // audout wants each buffer on pages of its own
    // audout takes 32 buffers at most; the mixer drops a frame rather than
    // hand over more than 28 (apu/audio.cpp).
    constexpr uint32_t kBuffers = 32;
    // What audout holds when the mixer is on time: the mixer is woken on
    // time above every other thread, and takes a millisecond or two to mix.
    constexpr uint32_t kDeviceFrames = 4;              // 21.3 ms
    // The most the cushion asks audout to hold beyond that: 4 and 20 are 24
    // frames, 128 ms, under the 28 the mixer drops above.
    constexpr uint32_t kMostCushion = 20;              // 107 ms

    std::mutex g_lock;
    bool g_open = false;
    AudioOutBuffer g_buffers[kBuffers];
    int16_t* g_memory = nullptr;
    AudioOutBuffer* g_free[kBuffers];                  // the buffers audout does not have
    uint32_t g_freeCount = 0;
    uint32_t g_queued = 0;                             // buffers appended and not yet released
    bool g_dry = true;                                 // audout has played everything it was given
    std::atomic<uint64_t> g_underruns{ 0 };
    bool g_warnedAppend = false;

    // The slowest call to the audio service since it was last asked (in
    // nanoseconds): a mixer thread that waits on audout's answer is late for
    // it, whatever the processor was doing.
    std::atomic<uint64_t> g_slowest{ 0 };

    // The rules for what to hold beyond the device's frames: the mixer's
    // thread feeds them, the rest read.
    audio_governor::Governor g_governor(kDeviceFrames, kMostCushion);

    int64_t Nanoseconds() { return int64_t(armTicksToNs(armGetSystemTick())); }

    void NoteCall(int64_t from)
    {
        const uint64_t took = uint64_t(Nanoseconds() - from);
        if (took > g_slowest.load(std::memory_order_relaxed)) g_slowest.store(took, std::memory_order_relaxed);
    }

    void Reclaim()
    {
        for (;;)
        {
            AudioOutBuffer* released = nullptr;
            u32 count = 0;
            const int64_t from = Nanoseconds();
            const Result rc = audoutGetReleasedAudioOutBuffer(&released, &count);
            NoteCall(from);
            if (R_FAILED(rc) || !count || !released) break;
            g_free[g_freeCount++] = released;
            if (g_queued) g_queued--;
        }
        // With a frame's cushion or more, nothing left is a gap being played.
        if (!g_queued && !g_dry)
        {
            g_dry = true;
            const uint64_t n = g_underruns.fetch_add(1, std::memory_order_relaxed) + 1;
            if (n <= 40 || (n & (n - 1)) == 0)
                LOGW("audout: nothing left to play (%llu time%s)", (unsigned long long)n, n == 1 ? "" : "s");
        }
    }
}

bool horizon::audio::Open()
{
    std::lock_guard g(g_lock);
    if (g_open) return true;
    Result rc = audoutInitialize();
    if (R_FAILED(rc)) { LOGW("audout: initialise failed (%08X)", rc); return false; }
    rc = audoutStartAudioOut();
    if (R_FAILED(rc)) { LOGW("audout: start failed (%08X)", rc); audoutExit(); return false; }
    LOGI("audout: %u Hz, %u channels, format %d; a buffer a frame, %u frames held when the mixer is on time",
         audoutGetSampleRate(), audoutGetChannelCount(), int(audoutGetPcmFormat()), kDeviceFrames);

    g_memory = static_cast<int16_t*>(memalign(0x1000, size_t(kBufferStride) * kBuffers));
    if (!g_memory) { audoutStopAudioOut(); audoutExit(); return false; }
    std::memset(g_memory, 0, size_t(kBufferStride) * kBuffers);
    for (uint32_t i = 0; i < kBuffers; i++)
    {
        AudioOutBuffer& b = g_buffers[i];
        b = {};
        b.buffer = reinterpret_cast<uint8_t*>(g_memory) + size_t(i) * kBufferStride;
        b.buffer_size = kBufferStride;
        b.data_size = kFrameBytes;
        b.data_offset = 0;
        g_free[i] = &b;
    }
    g_freeCount = kBuffers;
    g_open = true;
    g_governor.Reset(Nanoseconds(), 0);
    return true;
}

void horizon::audio::Write(const float* samples, uint32_t frames)
{
    std::lock_guard g(g_lock);
    if (!g_open) return;
    Reclaim();
    constexpr float kCentre = 0.7071f, kSurround = 0.7071f, kLfe = 0.5f;
    for (uint32_t done = 0; done < frames; done += kFrameSamples)
    {
        // Every buffer is with audout: it has stopped taking them; this is dropped.
        if (!g_freeCount) return;
        AudioOutBuffer* buffer = g_free[--g_freeCount];
        const uint32_t count = std::min(kFrameSamples, frames - done);
        auto* out = static_cast<int16_t*>(buffer->buffer);
        for (uint32_t i = 0; i < count; i++)
        {
            const float* in = samples + size_t(done + i) * kGuestChannels;
            const float left = in[0] + kCentre * in[2] + kLfe * in[3] + kSurround * in[4];
            const float right = in[1] + kCentre * in[2] + kLfe * in[3] + kSurround * in[5];
            out[i * 2] = int16_t(std::clamp(left, -1.0f, 1.0f) * 32767.0f);
            out[i * 2 + 1] = int16_t(std::clamp(right, -1.0f, 1.0f) * 32767.0f);
        }
        buffer->data_size = count * 2 * sizeof(int16_t);
        armDCacheFlush(buffer->buffer, buffer->data_size);
        const int64_t from = Nanoseconds();
        const Result rc = audoutAppendAudioOutBuffer(buffer);
        NoteCall(from);
        if (R_SUCCEEDED(rc)) { g_queued++; g_dry = false; continue; }
        g_free[g_freeCount++] = buffer;
        if (!g_warnedAppend)
        {
            g_warnedAppend = true;
            LOGW("audout: a buffer was refused (%08X) with %u held", rc, g_queued);
        }
    }
}

uint32_t horizon::audio::QueuedFrames()
{
    std::lock_guard g(g_lock);
    if (!g_open) return 0;
    Reclaim();
    return g_queued;
}

uint32_t horizon::audio::DeviceFrames() { return g_governor.DeviceFrames(); }

uint32_t horizon::audio::CushionFrames() { return g_governor.CushionFrames(); }

void horizon::audio::MixedLate(int64_t nanoseconds)
{
    g_governor.MixedLate(nanoseconds, Nanoseconds(), g_underruns.load(std::memory_order_relaxed));
}

void horizon::audio::Hold(uint32_t floorFrames, bool boostCounts)
{
    g_governor.Hold(floorFrames, boostCounts, Nanoseconds());
}

void horizon::audio::Parts(uint32_t& spelled, uint32_t& heard, uint32_t& floor)
{
    spelled = g_governor.Spelled();
    heard = g_governor.Heard();
    floor = g_governor.Floor();
}

uint64_t horizon::audio::TakeSlowestCall() { return g_slowest.exchange(0, std::memory_order_relaxed); }

uint64_t horizon::audio::Underruns() { return g_underruns.load(std::memory_order_relaxed); }
