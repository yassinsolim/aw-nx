// horizon::audio: audout, the system's plain PCM output -- 48 kHz, stereo,
// 16-bit. The title mixes 5.1 float; it is folded here with the weights the
// Android sink uses, so the two sound alike.
//
// Each of the title's 5.333 ms frames is a buffer of its own, handed to
// audout as soon as it is mixed, so what audout holds is known to the frame
// and the mixer keeps it at a cushion (apu/audio.cpp): what audout needs when
// the mixer is on time, and more for a while after the mixer has finished
// frames late. Four frames to a buffer, counted with the one being filled as
// if audout had it, left audout nothing to play every time the mixer was a
// little late: in the campaign's opening, 832 gaps in 88 seconds of sound.
#include "horizon.h"
#include "../load_boost.h"
#include "../log.h"
#include "../mixer_timing.h"

#include <switch.h>
#include <cstdlib>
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

    void Reclaim()
    {
        for (;;)
        {
            AudioOutBuffer* released = nullptr;
            u32 count = 0;
            Result rc;
            {
                const horizon::MixerStep asking(horizon::MixerStepId::kReleased);
                rc = audoutGetReleasedAudioOutBuffer(&released, &count);
            }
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
            {
                const horizon::MixerStep line(horizon::MixerStepId::kDryLine);
                LOGW("audout: nothing left to play (%llu time%s)", (unsigned long long)n, n == 1 ? "" : "s");
            }
        }
    }

    // The sink's lock, its wait timed (MW2_MIXER_TRACE).
    std::unique_lock<std::mutex> Hold()
    {
        const horizon::MixerStep locking(horizon::MixerStepId::kSinkLock);
        return std::unique_lock<std::mutex>(g_lock);
    }

    // How late the mixer has been finishing its frames, in its frames: the
    // Android sink's measure (runtime/android/audio.cpp), which the cushion
    // grows by while it goes on. A spell is over when no frame has been late
    // for a quarter of a second, and after a second in any case; the cushion
    // is the third longest spell of this quarter-minute or the one before.
    constexpr uint32_t kMostLateFrames = 20;           // 107 ms
    constexpr int64_t kLatePeriodNs = 15'000'000'000;
    constexpr int64_t kSpellApartNs = 250'000'000;
    constexpr int64_t kFrameNs = 1'000'000'000ll * kFrameSamples / 48000;
    struct Late
    {
        uint32_t worst[3]{};
        void Add(uint32_t frames)
        {
            for (uint32_t& place : worst)
                if (frames > place) std::swap(frames, place);
        }
    };
    Late g_lateNow, g_lateBefore;                      // the mixer's thread
    uint32_t g_spellFrames = 0;
    int64_t g_latePeriodEnds = 0, g_lastLateAt = 0, g_spellBegan = 0;
    std::atomic<uint32_t> g_lateFrames{ 0 };

    int64_t Nanoseconds() { return int64_t(armTicksToNs(armGetSystemTick())); }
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
    return true;
}

void horizon::audio::Write(const float* samples, uint32_t frames)
{
    const horizon::MixerStep writing(horizon::MixerStepId::kAudoutWrite);
    const auto held = Hold();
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
        Result rc;
        {
            const horizon::MixerStep appending(horizon::MixerStepId::kAppend);
            rc = audoutAppendAudioOutBuffer(buffer);
        }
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
    const horizon::MixerStep counting(horizon::MixerStepId::kAudoutHeld);
    const auto held = Hold();
    if (!g_open) return 0;
    Reclaim();
    return g_queued;
}

uint32_t horizon::audio::DeviceFrames() { return kDeviceFrames; }

// MW2_AUDIO_LOAD_CUSHION=<frames> (off unless set): while the load boost holds
// its raise -- the start-up, a level's load, a movie, an in-engine cutscene --
// audout is kept that full at least, whether or not the mixer has been late
// yet, so a stall shorter than that is no gap, and frames mixed late are not
// dropped until it is full. The sound is that much further ahead of the
// device meanwhile: the mixer runs a fiftieth fast to fill it, and a
// two-hundredth slow to let it down again after the raise (apu/audio.cpp).
uint32_t horizon::audio::CushionFrames()
{
    static const uint32_t floor = [] {
        const char* text = std::getenv("MW2_AUDIO_LOAD_CUSHION");
        const uint32_t frames = mixer_timing::ParseCushion(text, kBuffers - 8);
        if (text && *text && !frames)
            LOGW("audout: MW2_AUDIO_LOAD_CUSHION=%s is not a number of frames from 5 to %u: no load cushion", text,
                 kBuffers - 8);
        else if (frames)
            LOGI("audout: %u frames (%u ms) held at least while the load boost holds its raise (MW2_AUDIO_LOAD_CUSHION)",
                 frames, unsigned(frames * kFrameNs / 1'000'000));
        return frames;
    }();
    const uint32_t cushion = kDeviceFrames + g_lateFrames.load(std::memory_order_relaxed);
    return floor && loadboost::Raised() ? std::max(cushion, floor) : cushion;
}

void horizon::audio::MixedLate(int64_t nanoseconds)
{
    const int64_t now = Nanoseconds();
    if (g_spellFrames && (now - g_lastLateAt >= kSpellApartNs || now - g_spellBegan >= 4 * kSpellApartNs))
    {
        g_lateNow.Add(g_spellFrames);
        g_spellFrames = 0;
    }
    if (now >= g_latePeriodEnds)
    {
        g_lateBefore = g_lateNow;
        g_lateNow = Late{};
        g_latePeriodEnds = now + kLatePeriodNs;
    }
    // The cushion has a frame for the mixer's lateness already.
    if (nanoseconds > kFrameNs)
    {
        if (!g_spellFrames) g_spellBegan = now;
        g_spellFrames = std::max(g_spellFrames, std::min(kMostLateFrames, uint32_t((nanoseconds - 1) / kFrameNs)));
        g_lastLateAt = now;
    }
    Late withThis = g_lateNow;
    withThis.Add(g_spellFrames);
    const uint32_t wanted = std::max(withThis.worst[2], g_lateBefore.worst[2]);
    const uint32_t had = g_lateFrames.exchange(wanted, std::memory_order_relaxed);
    if (wanted != had && (wanted == 0 || had == 0))
        LOGI("audio: the mixer %s; audout holds %u ms when it is on time", wanted
             ? "is finishing its frames late (the processor is busy)" : "is on time again",
             unsigned((kDeviceFrames + wanted) * kFrameNs / 1'000'000));
}

uint64_t horizon::audio::Underruns() { return g_underruns.load(std::memory_order_relaxed); }
