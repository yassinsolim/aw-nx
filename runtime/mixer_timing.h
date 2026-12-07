#pragma once
// The audio mixer's own timing a second at a time, and the switches that place
// its thread. apu/audio.cpp feeds the timing on the mixer's thread when
// MW2_MIXER_LOG is set; switch/platform_switch.cpp reads MW2_MIXER_PRIORITY and
// MW2_MIXER_CORE with ParsePriority and ParseCore. Numbers and text only, kept
// apart from libnx and the title, so tests/mixer_timing_test.cpp checks them on
// a PC.
//
// A frame is late when the title's callback for it ends more than one frame
// (5.333 ms) after the frame fell due: what the run's last `frames mixed more
// than a frame late` counts. Where the time went says what to look at:
//   woke  the mixer began the frame late: its thread had no core when the frame
//         fell due (on Horizon, a thread of its priority or above held the core
//         it was on: Horizon moves a ready thread only to a core with nothing
//         to run, and lets a thread keep its core from others of its priority
//         until it waits);
//   ran   the callback was on a core for most of its time: the title's own
//         sound work on the mixer's thread;
//   held  the callback was off the core for most of its time: waiting for the
//         title's sound threads (XAudio2's, which decode the XMA), or ready and
//         not run.
// And what the player hears break inside the mix the title handed over: a gap
// is a run of 1 to 40 frames of digital silence after three frames of sound and
// before more, which is what a voice that ran out of what it plays sounds like
// (a film's sound thread not run, a stream not read in time) while audout never
// runs dry. Natural pauses count too, so a gap count is compared between arms
// of one scene and never read alone.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace mixer_timing
{
    constexpr int64_t kFrameNs = 1'000'000'000ll * 256 / 48000;   // 5.333 ms
    constexpr int64_t kSecondNs = 1'000'000'000;
    constexpr float kSilence = 1e-4f;      // a frame whose loudest sample is below this has no sound in it
    constexpr uint32_t kLongestGap = 40;   // frames of silence (213 ms) that are a gap and not a pause
    constexpr uint32_t kSoundBefore = 3;   // frames of sound a gap must follow

    enum class Cause : uint8_t { OnTime, Woke, Ran, Held, Callback };

    // `dueNs`, `beganNs`, `endedNs` on one clock; `cpuNs` the thread's time on a
    // core inside the callback, below 0 where the host does not count it
    // (Callback: a long callback, cause unknown).
    inline Cause Classify(int64_t dueNs, int64_t beganNs, int64_t endedNs, int64_t cpuNs)
    {
        if (endedNs - dueNs <= kFrameNs) return Cause::OnTime;
        const int64_t woke = std::max<int64_t>(0, beganNs - dueNs), ran = endedNs - beganNs;
        if (woke >= ran) return Cause::Woke;
        if (cpuNs < 0) return Cause::Callback;
        return cpuNs * 2 >= ran ? Cause::Ran : Cause::Held;
    }

    // Runs of silence in the mix as the title hands its frames over.
    class Gaps
    {
    public:
        // The loudest sample of a frame; true when it ended a gap.
        bool Frame(float peak)
        {
            if (peak < kSilence)
            {
                if (!silent_) soundBefore_ = sound_;
                sound_ = 0;
                if (silent_ < kLongestGap + 1) silent_++;
                return false;
            }
            const bool gap = silent_ >= 1 && silent_ <= kLongestGap && soundBefore_ >= kSoundBefore;
            silent_ = 0;
            if (sound_ < kSoundBefore) sound_++;
            return gap;
        }

    private:
        uint32_t sound_ = 0, soundBefore_ = 0, silent_ = 0;
    };

    struct Totals
    {
        uint64_t frames = 0, late = 0, woke = 0, ran = 0, held = 0, callback = 0, gaps = 0;
        int64_t cpuNs = 0;                       // the callbacks' time on a core
        // Inside the late frames' callbacks: asleep in waits for the title's
        // objects, and asleep for the dispatcher lock (-1 frames not counted).
        int64_t lateWaitNs = 0, lateLockNs = 0;
        // The latest frame: how late, and where its time went.
        int64_t latestNs = 0, latestWokeNs = 0, latestRanNs = 0, latestCpuNs = -1, latestWaitNs = -1,
                latestLockNs = -1;

        void Frame(int64_t dueNs, int64_t beganNs, int64_t endedNs, int64_t cpuNs, int64_t waitNs = -1,
                   int64_t lockNs = -1)
        {
            frames++;
            if (cpuNs > 0) this->cpuNs += cpuNs;
            const Cause cause = Classify(dueNs, beganNs, endedNs, cpuNs);
            if (cause == Cause::OnTime) return;
            late++;
            switch (cause)
            {
                case Cause::Woke: woke++; break;
                case Cause::Ran: ran++; break;
                case Cause::Held: held++; break;
                default: callback++; break;
            }
            if (waitNs > 0) lateWaitNs += waitNs;
            if (lockNs > 0) lateLockNs += lockNs;
            if (endedNs - dueNs > latestNs)
            {
                latestNs = endedNs - dueNs;
                latestWokeNs = std::max<int64_t>(0, beganNs - dueNs);
                latestRanNs = endedNs - beganNs;
                latestCpuNs = cpuNs;
                latestWaitNs = waitNs;
                latestLockNs = lockNs;
            }
        }
    };

    inline double Ms(int64_t ns) { return ns < 0 ? -1.0 : double(ns) * 1e-6; }

    // One second of the mixer: its frames' times, the gaps in its mix, and
    // what the sink did meanwhile (`dry`, `dropped`, `pumps`: the counts
    // since the second began; `held`: frames audout had when one was given),
    // and every thread's sleeps for the dispatcher lock in the second.
    struct Second
    {
        Totals t;
        uint32_t dry = 0, dropped = 0, pumps = 0;
        uint32_t heldLeast = UINT32_MAX, heldMost = 0, cushionMost = 0;
        uint64_t lockSleeps = 0;
        int64_t lockSleptNs = 0;

        void Sink(uint32_t held, uint32_t cushion)
        {
            heldLeast = std::min(heldLeast, held);
            heldMost = std::max(heldMost, held);
            cushionMost = std::max(cushionMost, cushion);
        }

        // Worth a line: anything the player could hear, or one late frame.
        bool Notable() const { return t.late || t.gaps || dry || dropped; }

        std::string Text() const
        {
            char line[512];
            std::snprintf(line, sizeof line,
                          "mixer: %llu frames, %llu late (woke %llu, ran %llu, held %llu%s); the latest %.1f ms"
                          " (woke %.1f, callback %.1f: cpu %.1f, waits %.1f, lock %.1f); late callbacks' waits %.1f ms,"
                          " lock %.1f ms; callbacks %.2f ms of cpu a frame; gaps %llu, dry +%u, dropped +%u, early +%u;"
                          " audout had %u to %u frames, cushion %u; the dispatcher lock slept %llu times, %.1f ms",
                          (unsigned long long)t.frames, (unsigned long long)t.late, (unsigned long long)t.woke,
                          (unsigned long long)t.ran, (unsigned long long)t.held,
                          t.callback ? (", callback " + std::to_string(t.callback)).c_str() : "", Ms(t.latestNs),
                          Ms(t.latestWokeNs), Ms(t.latestRanNs), Ms(t.latestCpuNs), Ms(t.latestWaitNs),
                          Ms(t.latestLockNs), Ms(t.lateWaitNs), Ms(t.lateLockNs),
                          t.frames ? double(t.cpuNs) * 1e-6 / double(t.frames) : 0.0, (unsigned long long)t.gaps,
                          dry, dropped, pumps, heldLeast == UINT32_MAX ? 0u : heldLeast, heldMost, cushionMost,
                          (unsigned long long)lockSleeps, Ms(lockSleptNs));
            return line;
        }
    };

    // The run's whole, for the last lines of the log.
    inline std::string TotalText(const Totals& t, double seconds)
    {
        char line[448];
        std::snprintf(line, sizeof line,
                      "mixer: %llu frames in %.0f s, %llu late: woke %llu, ran %llu, held %llu%s; the latest %.1f ms"
                      " (woke %.1f, callback %.1f: cpu %.1f, waits %.1f, lock %.1f); late callbacks' waits %.1f ms,"
                      " lock %.1f ms; the callbacks took %.1f%% of a core; %llu gaps in the mix",
                      (unsigned long long)t.frames, seconds, (unsigned long long)t.late, (unsigned long long)t.woke,
                      (unsigned long long)t.ran, (unsigned long long)t.held,
                      t.callback ? (", callback " + std::to_string(t.callback)).c_str() : "", Ms(t.latestNs),
                      Ms(t.latestWokeNs), Ms(t.latestRanNs), Ms(t.latestCpuNs), Ms(t.latestWaitNs), Ms(t.latestLockNs),
                      Ms(t.lateWaitNs), Ms(t.lateLockNs), seconds > 0 ? double(t.cpuNs) / 1e7 / seconds : 0.0,
                      (unsigned long long)t.gaps);
        return line;
    }

    // MW2_MIXER_PRIORITY=<n>, decimal or 0x hexadecimal: a priority an
    // application's thread may take under hbloader's NPDM, 0x1C to 0x3B (0 is
    // the highest Horizon has, 0x3F the lowest). Unset or empty: `fallback`,
    // `asked` false. Anything else: `fallback`, `asked` true, `valid` false.
    struct Asked
    {
        int value = 0;
        bool asked = false, valid = false;
    };

    inline Asked ParsePriority(const char* text, int fallback)
    {
        Asked out{ fallback, false, false };
        if (!text || !*text) return out;
        out.asked = true;
        char* end = nullptr;
        const long n = std::strtol(text, &end, 0);
        if (end == text || *end || n < 0x1C || n > 0x3B) return out;
        out.value = int(n);
        out.valid = true;
        return out;
    }

    // MW2_MIXER_CORE=<n>: a core of `cores` (the process's mask) that is not in
    // `kept` (the ring consumer's), and at least one core of `cores` outside
    // `kept` left for the sound's other threads. -1 unset; `asked` and not
    // `valid` for anything else.
    inline Asked ParseCore(const char* text, uint32_t cores, uint32_t kept)
    {
        Asked out{ -1, false, false };
        if (!text || !*text) return out;
        out.asked = true;
        char* end = nullptr;
        const long n = std::strtol(text, &end, 10);
        if (end == text || *end || n < 0 || n > 31) return out;
        const uint32_t bit = 1u << n;
        if (!(cores & bit) || (kept & bit) || !(cores & ~kept & ~bit)) return out;
        out.value = int(n);
        out.valid = true;
        return out;
    }

    // MW2_AUDIO_LOAD_CUSHION=<frames>: what audout is to hold at least while the
    // load boost holds its raise. 0 (unset, or not a number of frames from 5 to
    // `most`): no floor.
    inline uint32_t ParseCushion(const char* text, uint32_t most)
    {
        if (!text || !*text) return 0;
        char* end = nullptr;
        const long n = std::strtol(text, &end, 10);
        if (end == text || *end || n < 5 || n > long(most)) return 0;
        return uint32_t(n);
    }
}
