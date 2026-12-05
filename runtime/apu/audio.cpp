// The audio render driver: the 5.333 ms mixer cadence and the host output.
//
// Pacing is by the wall clock, with the device as the arbiter: when SDL's queue
// runs low the callback is pumped early (the device clock is a touch faster
// than ours, or a burst of output is due), and when it grows past a limit the
// frames are dropped (the device has stalled, or there is none); the callback
// still runs at the nominal rate either way, because the title's sound state
// machines advance inside it and a silent run must still finish its sounds.
//
// On the Switch (and on a PC build that stands a model of audout in for the
// device, MW2_AUDIO_SIM) the mixer is counted: what late, dry and dropped
// frames there were, and where a late frame's time went, by what the game was
// doing (audio_phase.h, audio_stats.h), in a line once a second while there is
// something to say, and in a line for each phase as it ends.
#include <ppc_recomp_shared.h>
#include "audio.h"
#include "../audio_cushion.h"
#include "../audio_phase.h"
#include "../audio_stats.h"
#include "../audio_probe.h"
#include "../diagnostics.h"
#include "../env.h"
#include "../guest.h"
#include "../log.h"
#include "../movie_trace.h"
#include "../crash.h"
#include "../platform.h"
#include "../read_stats.h"
#include "../kernel/kernel.h"
#include "../kernel/voice.h"

#ifdef MW2_USE_SDL
#include <SDL3/SDL.h>
#endif

#if defined(MW2_ANDROID) || defined(MW2_SWITCH) || defined(MW2_AUDIO_SIM)
// A sink that holds the frames the mixer makes and says how many it holds:
// the mixer keeps it at a cushion (CushionFrames) rather than pumping to a
// low-water mark.
#define AUDIO_PACED 1
#endif
#if defined(MW2_SWITCH) || defined(MW2_AUDIO_SIM)
// audout, or the PC's model of it: one sink, one set of rules.
#define AUDIO_HORIZON 1
#endif

#ifdef MW2_ANDROID
#include "../android/android.h"
namespace sink = android::audio;
#elif defined(MW2_SWITCH)
#include "../switch/horizon.h"
namespace sink = horizon::audio;
#elif defined(MW2_AUDIO_SIM)
#include "audio_sim.h"
namespace sink = audio_sim;
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

namespace
{
    using Clock = std::chrono::steady_clock;

    constexpr uint32_t kFrequency = 48000;
    constexpr uint32_t kChannels = 6;
    constexpr uint32_t kSamplesPerChannel = 256;
    constexpr uint32_t kFrameFloats = kChannels * kSamplesPerChannel;
    constexpr uint32_t kFrameBytes = kFrameFloats * sizeof(float);
    // 256 samples of 48000 a second. To the nanosecond: at 5333 microseconds
    // the mixer made 62 samples in a million more than a device plays.
    constexpr auto     kFrameInterval = std::chrono::nanoseconds(5333333);

    // Queue bounds on the host side, in frames of 5.333 ms.
#ifdef MW2_ANDROID
    constexpr uint32_t kHighWaterFrames = 48;   // drop above this (256 ms)
    constexpr int      kMostCaughtUp = 40;      // frames mixed late before the clock is taken afresh (213 ms)
#elif defined(AUDIO_HORIZON)
    constexpr uint32_t kHighWaterFrames = 28;   // drop above this (149 ms): audout takes 32 frames at most
    constexpr int      kMostCaughtUp = 40;      // as Android's
#else
    constexpr uint32_t kLowWaterFrames  = 3;    // pump early below this
    constexpr uint32_t kHighWaterFrames = 24;   // drop above this (128 ms)
#endif

    constexpr uint32_t kMaxClients = 8;
    constexpr uint32_t kHandleTag = 0x41550000u;
    // Twice what a guest thread gets: the mixer's frames are deep, and an
    // overflow here lands in whichever allocation sits below the stack.
    constexpr uint32_t kStackSize = 1024u * 1024u;

    struct Client
    {
        bool inUse = false;
        uint32_t callback = 0;
        uint32_t context = 0;
        Clock::time_point next{};
    };

    std::mutex g_lock;
    std::condition_variable g_wake;
    Client g_clients[kMaxClients];
    bool g_workerStarted = false;

    diag::Stat g_callbacks, g_frames, g_dropped, g_earlyPumps;   // the audio thread's
    // How long the title's callback took, and how many frames were mixed
    // more than a frame after they were due (the mixer's thread's).
    std::atomic<uint64_t> g_callbackNs{ 0 }, g_callbackMostNs{ 0 }, g_mixedLate{ 0 };
    std::atomic<bool> g_outputOpen{ false };
#ifdef AUDIO_PACED
    // The frame being mixed was due more than a frame ago (WorkerMain).
    std::atomic<bool> g_catchingUp{ false };
#endif

#ifdef MW2_USE_SDL
    SDL_AudioStream* g_stream = nullptr;
    std::mutex g_streamLock;
#endif

    // MW2_NO_AUDIO=1: no playback device; the mixer and the decoder still run.
    bool OutputDisabled()
    {
        static const bool off = env::Flag("MW2_NO_AUDIO");
        return off;
    }

#ifdef AUDIO_HORIZON
    // What the sink holds at least while the game is in each phase, in frames
    // beyond the device's four (audio_cushion.h): where the sound broke up
    // was a boot's loading screen, a level's load and the film shown over it,
    // and a gap there is heard before the mixer has been late three times.
    // Play holds none: the sound as close to the picture as the device
    // allows. MW2_AUDIO_PHASE_HOLD=0 holds none anywhere.
    constexpr uint32_t kBootHold = 8, kMenuHold = 4, kLoadingHold = 8, kCutsceneHold = 10;

    uint32_t HoldFor(audio_phase::Phase phase)
    {
        switch (phase)
        {
        case audio_phase::Phase::Boot:     return kBootHold;
        case audio_phase::Phase::Menu:     return kMenuHold;
        case audio_phase::Phase::Loading:  return kLoadingHold;
        case audio_phase::Phase::Cutscene: return kCutsceneHold;
        case audio_phase::Phase::Play:     return 0;
        }
        return 0;
    }

    bool PhaseHold()
    {
        static const bool on = env::Number("MW2_AUDIO_PHASE_HOLD", 1) != 0;
        return on;
    }

    // What the silence audout has played adds to the cushion (audio_cushion.h
    // Underruns): 0 never, 1 outside play (the default), 2 everywhere, as the
    // Android sink does.
    uint32_t SilenceHold()
    {
        static const uint32_t mode = uint32_t(env::Number("MW2_AUDIO_SILENCE_HOLD", 1));
        return mode;
    }

    // The mixer's counters (MW2_AUDIO_STATS: 0 none, 1 the seconds worth a
    // line, 2 every second), kept by the mixer's thread alone.
    audio_stats::Recorder g_stats(int(env::Number("MW2_AUDIO_STATS", 1)));
    audio_phase::Phase g_phase = audio_phase::Phase::Boot;           // the phase the counters are in
    audio_phase::Phase g_seen = audio_phase::Phase::Boot;            // and the one the game has been in since g_seenAt
    Clock::time_point g_seenAt{}, g_began{};
    uint32_t g_hold = UINT32_MAX;
    bool g_holdBoost = true;
    bool g_traced = false;

    // What the thread's own processor time is, for telling a callback that ran
    // from one that waited: the Switch counts it for a thread; a PC does not
    // (a late callback there is `ran`, or `waited` where the kernel's waits
    // account for it).
    int64_t ThreadCpuNs()
    {
#ifdef MW2_SWITCH
        return int64_t(horizon::ThreadCpuNanoseconds());
#else
        return -1;
#endif
    }
#endif

    // MW2_AUDIO_DUMP=<file.wav>: the title's mix as it submits it, six
    // channels of 32-bit floats at 48 kHz, to check that a run nobody listens
    // to (a scripted one, a device on a desk, a PC with no sound device) has
    // sound and what kind. Every frame is in it, those the output had no
    // room for too. The header is rewritten every second of sound, because
    // a run ends by the process being killed.
    void Dump(uint32_t samplesGuestAddress)
    {
        static const char* path = diag::Text("MW2_AUDIO_DUMP");
        if (!path) return;
        static std::FILE* file = std::fopen(path, "wb");
        static uint32_t bytes = 0, frames = 0;
        if (!file)
        {
            static bool warned = false;
            if (!warned) { warned = true; LOGW("audio: could not write %s", path); }
            return;
        }
        // The host is little-endian, as the file is.
        struct [[gnu::packed]] Header
        {
            char riff[4]; uint32_t riffSize; char wave[4];
            char fmt[4]; uint32_t fmtSize; uint16_t tag, channels; uint32_t rate, byteRate;
            uint16_t blockAlign, bits; char data[4]; uint32_t dataSize;
        };
        // Six planes of 256 big-endian floats to interleaved host floats.
        const uint32_t* in = reinterpret_cast<const uint32_t*>(guest::Base() + guest::Fold(samplesGuestAddress));
        float frame[kFrameFloats];
        for (uint32_t s = 0; s < kSamplesPerChannel; s++)
            for (uint32_t c = 0; c < kChannels; c++)
            {
                uint32_t bits; std::memcpy(&bits, &in[c * kSamplesPerChannel + s], 4);
                bits = __builtin_bswap32(bits);
                std::memcpy(&frame[s * kChannels + c], &bits, 4);
            }
        if (frames == 0) { const Header blank{}; std::fwrite(&blank, sizeof blank, 1, file); }
        std::fwrite(frame, sizeof(float), kFrameFloats, file);
        bytes += kFrameFloats * sizeof(float);
        if (frames++ % (48000 / kSamplesPerChannel) == 0)
        {
            const Header header{ { 'R', 'I', 'F', 'F' }, 36 + bytes, { 'W', 'A', 'V', 'E' },
                                 { 'f', 'm', 't', ' ' }, 16, 3 /* IEEE float */, uint16_t(kChannels), 48000,
                                 48000 * kChannels * 4, uint16_t(kChannels * 4), 32, { 'd', 'a', 't', 'a' }, bytes };
            std::fseek(file, 0, SEEK_SET);
            std::fwrite(&header, sizeof header, 1, file);
            std::fseek(file, 0, SEEK_END);
            std::fflush(file);
        }
    }

    void OpenOutput()
    {
#ifdef MW2_ANDROID
        if (OutputDisabled()) { LOGI("audio: output disabled (MW2_NO_AUDIO)"); return; }
        // AAudio, in its low-latency mode where the device has one. The sink
        // does the 5.1-to-stereo fold and any rate conversion the device
        // needs (runtime/android/audio.cpp).
        if (!android::audio::Open())
        {
            LOGW("audio: no AAudio stream; frames are discarded");
            return;
        }
        g_outputOpen = true;
        LOGI("audio: AAudio open; feeding 5.1 float at 48 kHz");
#elif defined(MW2_SWITCH)
        if (OutputDisabled()) { LOGI("audio: output disabled (MW2_NO_AUDIO)"); return; }
        // audout: the sink folds 5.1 to stereo 16-bit (runtime/switch/audio_switch.cpp).
        if (!horizon::audio::Open())
        {
            LOGW("audio: audout would not start; frames are discarded");
            return;
        }
        g_outputOpen = true;
        LOGI("audio: audout open; feeding 5.1 float at 48 kHz");
#elif defined(MW2_AUDIO_SIM)
        // The stand-in for audout (apu/audio_sim.cpp): plays nothing.
        if (!audio_sim::Open())
        {
            LOGW("audio: the simulated audout would not start; frames are discarded");
            return;
        }
        g_outputOpen = true;
        LOGI("audio: a simulated audout open (this build plays nothing); feeding 5.1 float at 48 kHz");
#elif defined(MW2_USE_SDL)
        if (OutputDisabled()) { LOGI("audio: output disabled (MW2_NO_AUDIO)"); return; }
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        {
            LOGW("audio: SDL audio would not start (%s)", SDL_GetError());
            return;
        }
        SDL_AudioSpec spec{};
        spec.format = SDL_AUDIO_F32;
        spec.channels = int(kChannels);
        spec.freq = int(kFrequency);
        std::lock_guard<std::mutex> guard(g_streamLock);
        g_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (!g_stream)
        {
            LOGW("audio: no playback device (%s); the driver is %s", SDL_GetError(), SDL_GetCurrentAudioDriver());
            return;
        }
        SDL_AudioSpec deviceSpec{};
        int deviceFrames = 0;
        SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(g_stream), &deviceSpec, &deviceFrames);
        SDL_ResumeAudioStreamDevice(g_stream);
        g_outputOpen = true;
        LOGI("audio: %s, device %d Hz %d ch, %d-sample buffers; feeding 5.1 float at 48 kHz",
             SDL_GetCurrentAudioDriver(), deviceSpec.freq, deviceSpec.channels, deviceFrames);
#else
        LOGI("audio: built without SDL; frames are discarded");
#endif
    }

    // Frames of 5.333 ms the host still holds, or 0 without a device.
    uint32_t QueuedFrames()
    {
#ifdef AUDIO_PACED
        return sink::QueuedFrames();
#elif defined(MW2_USE_SDL)
        std::lock_guard<std::mutex> guard(g_streamLock);
        if (!g_stream) return 0;
        int bytes = SDL_GetAudioStreamQueued(g_stream);
        return bytes > 0 ? uint32_t(bytes) / kFrameBytes : 0;
#else
        return 0;
#endif
    }

#ifdef AUDIO_HORIZON
    // The phase the counters are in follows the game's (audio_phase.h), a
    // phase having to last a fifth of a second to count: a film's file opened
    // and let go of again in a frame is not a cutscene. A phase just left is
    // said in a line, with what it held.
    void FollowPhase(Clock::time_point now)
    {
        const audio_phase::Phase now_ = audio_phase::Now();
        if (now_ != g_seen) { g_seen = now_; g_seenAt = now; }
        if (g_seen == g_phase || now - g_seenAt < std::chrono::milliseconds(200)) return;
        if (g_stats.Of(g_phase).frames)
            LOGT("%s", g_stats.Summary(g_phase).c_str());
        const std::string film = audio_phase::LastFilm();
        LOGT("audio: %.1f s: %s -> %s%s%s", std::chrono::duration<double>(now - g_began).count(),
             audio_phase::Name(g_phase), audio_phase::Name(g_seen), film.empty() ? "" : ", last film ",
             film.c_str());
        g_phase = g_seen;
    }

    // What the sink is asked to hold for the phase and for the silence heard.
    void FollowHold()
    {
        const uint32_t floor = PhaseHold() ? HoldFor(g_phase) : 0;
        const bool boost = SilenceHold() >= 2 || (SilenceHold() == 1 && g_phase != audio_phase::Phase::Play);
        if (floor == g_hold && boost == g_holdBoost) return;
        g_hold = floor;
        g_holdBoost = boost;
        sink::Hold(floor, boost);
    }

    // One mixer frame counted, and once a second the line for what the second
    // held. `due` is when the frame was owed, `woke` when the mixer began it,
    // `ended` when the title's callback returned.
    void Account(Clock::time_point due, Clock::time_point woke, Clock::time_point ended, int64_t cpu0,
                 uint64_t blocked0, uint64_t locked0)
    {
        auto ns = [](Clock::duration d) { return int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count()); };
        FollowPhase(ended);
        FollowHold();
        audio_stats::FrameTimes t;
        t.lateNs = ns(ended - due);
        t.wokeNs = ns(woke - due);
        if (cpu0 >= 0) t.cpuNs = std::max<int64_t>(0, ThreadCpuNs() - cpu0);
        t.blockedNs = int64_t(kernel::BlockedNanoseconds() - blocked0);
        g_stats.Frame(g_phase, t);
        g_stats.Dry(g_phase, sink::Underruns());
        if (g_traced && t.lateNs > 4'000'000)
        {
            static Clock::time_point second{};
            static uint32_t said = 0;
            if (ended - second >= std::chrono::seconds(1)) { second = ended; said = 0; }
            if (said++ < 40)
                LOGT("audio: a frame %.1f ms late: woke %.1f ms after it was due, ran %.1f ms (cpu %.1f, blocked %.1f"
                     " of it %.1f on the dispatcher's lock), %u frames in the sink",
                     double(t.lateNs) / 1e6, double(t.wokeNs) / 1e6, double(t.lateNs - std::max<int64_t>(0, t.wokeNs)) / 1e6,
                     double(t.cpuNs) / 1e6, double(t.blockedNs) / 1e6,
                     double(kernel::LockedNanoseconds() - locked0) / 1e6, sink::QueuedFrames());
        }
        const int64_t nowNs = ns(ended.time_since_epoch());
        if (!g_stats.Due(nowNs)) return;
        // The reads of the second: a film's or a streamed sound's file that
        // stood a tenth of a second is a gap in the sound that is not the
        // mixer's.
        const read_stats::Window film = read_stats::Take(read_stats::kFilm);
        const read_stats::Window sound = read_stats::Take(read_stats::kSound);
        const read_stats::Window other = read_stats::Take(read_stats::kOther);
        const bool stalled = film.longestNs >= 100'000'000 || sound.longestNs >= 100'000'000;
        uint32_t spelled = 0, heard = 0, floor = 0;
        sink::Parts(spelled, heard, floor);
        audio_stats::Recorder::Hold hold;
        hold.spelled = spelled;
        hold.heard = heard;
        hold.floor = floor;
        hold.frames = std::max({ spelled, g_holdBoost ? heard : 0u, floor });
        const std::string film_ = audio_phase::LastFilm();
        bool said = false;
        std::string line = g_stats.Tick(nowNs, g_phase, std::chrono::duration<double>(ended - g_began).count(),
                                        film_.c_str(), hold, sink::DeviceFrames(), stalled, said);
        const uint64_t slowest = sink::TakeSlowestCall();
        if (g_traced)
        {
            // How late a thread of each priority ran again after a sleep.
            const std::string probes = audio_probe::Take(4'000'000, g_stats.Level() >= 2);
            if (!probes.empty()) LOGT("%s", probes.c_str());
        }
        if (!said) return;
        char more[256];
        int n = 0;
        if (slowest >= 2'000'000)
            n += std::snprintf(more + n, sizeof more - size_t(n), ", the audio service's slowest call %.1f ms",
                               double(slowest) / 1e6);
        if (film.reads || sound.reads || other.reads)
            n += std::snprintf(more + n, sizeof more - size_t(n),
                               ", reads (n, slowest ms): film %llu %.0f, sound %llu %.0f, other %llu %.0f",
                               (unsigned long long)film.reads, double(film.longestNs) / 1e6,
                               (unsigned long long)sound.reads, double(sound.longestNs) / 1e6,
                               (unsigned long long)other.reads, double(other.longestNs) / 1e6);
        if (n > 0) line.append(more, size_t(n));
        LOGT("%s", line.c_str());
    }
#endif

    // The worker owns a guest stack and thread block: the callback is guest
    // code and reads its thread id out of r13 like any other.
    struct GuestCaller
    {
        uint32_t stackBase = 0, stackTop = 0, pcr = 0;

        bool Prepare()
        {
            stackBase = kernel::AllocateGuest(kStackSize, 0x1000);
            const uint32_t id = kernel::NewThreadId();
            pcr = kernel::CreateThreadBlock(id);
            if (!stackBase || !pcr) return false;
            stackTop = (stackBase + kStackSize - 0x100) & ~0xFu;
            return true;
        }

        void Call(uint32_t address, uint32_t a0)
        {
            PPCFunc* fn = kernel::GuestFunction(address);
            if (!fn)
            {
                static bool warned = false;
                if (!warned) { warned = true; LOGW("audio: no recompiled function at callback %08X", address); }
                return;
            }
            PPCContext ctx{};
            ctx.r1.u32 = stackTop;
            ctx.r13.u32 = pcr;
            ctx.r3.u32 = a0;
            ctx.fpscr.loadFromHost();
            fn(ctx, guest::Base());
        }
    };

    void WorkerMain()
    {
        crash::RegisterThread("audio worker");
        GuestCaller caller;
        if (!caller.Prepare()) { LOGE("audio: could not set up the worker's guest state"); return; }
        OpenOutput();
#ifdef MW2_ANDROID
        // Late, this thread is a click: it runs ahead of everything of the
        // title's that is only slow when late.
        android::perf::RaiseAudioPriority();
        Clock::time_point due{};
#elif defined(MW2_SWITCH)
        // Horizon lets a thread keep its core until it waits, whoever else
        // of its priority is ready: this one goes ahead of all of them.
        horizon::RaiseAudioPriority();
        Clock::time_point due{};
#elif defined(MW2_AUDIO_SIM)
        // The same, on the PC's model of it (platform.cpp, MW2_SIM_HORIZON).
        platform::GuestThreadPriority(16, 0);
        Clock::time_point due{};
#endif
#ifdef AUDIO_HORIZON
        g_began = g_seenAt = Clock::now();
        g_traced = diag::Flag("MW2_TRACE_AUDIO");
        if (g_traced) audio_probe::Start();
#endif

#ifndef MW2_ANDROID
        Clock::time_point lastPump = Clock::now();
#endif
        for (;;)
        {
            uint32_t callback = 0, context = 0;
#ifdef AUDIO_HORIZON
            Clock::time_point woke{};
            int64_t cpu0 = -1;
            uint64_t blocked0 = 0, locked0 = 0;
#endif
            {
                std::unique_lock<std::mutex> guard(g_lock);
                Client* pick = nullptr;
                for (auto& c : g_clients)
                    if (c.inUse && (!pick || c.next < pick->next)) pick = &c;
                if (!pick)
                {
                    g_wake.wait(guard);
                    continue;
                }
                const auto now = Clock::now();
#ifdef AUDIO_PACED
#ifdef AUDIO_HORIZON
                // audout plays what it holds and then nothing. Holding less
                // than it needs when the mixer is on time -- at the start, or
                // after a stall longer than the cushion -- the next frame is
                // mixed now rather than at its time, so the sound runs that
                // much ahead of the clock again rather than from hand to
                // mouth. Once a millisecond at most, should audout take none.
                // What it holds is asked once for the turn of the loop: each
                // asking is a call to the audio service.
                const uint32_t held = g_outputOpen ? sink::QueuedFrames() : 0;
                const bool starving = g_outputOpen && held < sink::DeviceFrames() &&
                                      now - lastPump >= std::chrono::milliseconds(1);
                if (pick->next > now && !starving)
#else
                // Android's clock: no early pump.
                if (pick->next > now)
#endif
#else
                // Android's clock: no early pump.
                if (pick->next > now)
#endif
                {
                    g_wake.wait_until(guard, pick->next);
                    continue;
                }
#ifdef AUDIO_HORIZON
                if (pick->next > now) g_earlyPumps++;
#endif
#ifdef AUDIO_PACED
                // A frame that comes late is still mixed, and the ones due
                // since are mixed straight after it: the title's sound runs
                // on the count of these frames, and one that was passed over
                // left every sound playing that much behind the picture for
                // the rest of its length (a cutscene's whole sound track is
                // one sound). Behind by a lot, the process was stopped.
                if (pick->next + kMostCaughtUp * kFrameInterval < now) pick->next = now;
                g_catchingUp.store(pick->next + kFrameInterval < now, std::memory_order_relaxed);
                // The device plays on its own clock, which is not this one
                // to a part in ten thousand, and what the mixer makes beyond
                // what the device plays stays in the sink for good: 3.3 ms
                // more every minute on the Retroid Pocket Flip 2 (the 5333
                // microseconds the interval was, and the clocks), the sound
                // 100 ms behind the picture after half an hour, which a
                // cutscene's speech shows. So the mixer follows the device:
                // half a hundredth slower while the sink holds more than it
                // does when both are on time, as much faster while it is
                // empty when a frame is due.
                // And it follows itself: where frames are mixed late time
                // and again (a processor with more to do than it has cores
                // for), the sink is given that much to play meanwhile
                // (CushionFrames grows by it), and filled a fiftieth faster
                // while it holds less.
                auto interval = kFrameInterval;
                if (g_outputOpen)
                {
#ifdef AUDIO_HORIZON
                    const uint32_t cushion = sink::CushionFrames();
                    // A cushion just raised is filled an eighth fast, and one
                    // just let go of is drained a fiftieth slow, which a gap
                    // (the first) and a game that has started to play (the
                    // second) do not wait a few seconds for.
                    if (held > cushion) interval += kFrameInterval / audio_cushion::SlowDivisor(held, cushion);
                    else if (held + 2 <= cushion && cushion > sink::DeviceFrames())
                        interval -= kFrameInterval / audio_cushion::HurryDivisor(held, cushion);
                    else if (held == 0) interval -= kFrameInterval / 200;
#else
                    const uint32_t held = sink::QueuedFrames();
                    const uint32_t cushion = sink::CushionFrames();
                    if (held > cushion) interval += kFrameInterval / 200;
                    else if (held + 2 <= cushion && cushion > sink::DeviceFrames())
                        interval -= kFrameInterval / 50;
                    else if (held == 0) interval -= kFrameInterval / 200;
#endif
                }
                due = pick->next;
                pick->next += interval;
#else
                Clock::time_point due = pick->next;
                // Behind by a lot (the process was stopped): resynchronise rather
                // than pump a burst.
                if (due + 40 * kFrameInterval < now) due = now;
                const bool starving = QueuedFrames() < kLowWaterFrames && g_outputOpen &&
                                      now - lastPump >= std::chrono::milliseconds(1);
                if (due > now && !starving)
                {
                    g_wake.wait_until(guard, due);
                    continue;
                }
                if (starving && due > now) g_earlyPumps++;
                pick->next = std::max(due, now - kFrameInterval) + kFrameInterval;
#endif
                callback = pick->callback;
                context = pick->context;
#ifdef AUDIO_HORIZON
                woke = now;
#endif
            }
#ifndef MW2_ANDROID
            lastPump = Clock::now();
#endif
            g_callbacks++;
            // The callback takes the context it registered: the title's own object.
            const auto began = Clock::now();
#ifdef AUDIO_HORIZON
            // What the thread has run and waited so far, to say after the
            // callback where its time went.
            if (g_stats.Level()) { cpu0 = ThreadCpuNs(); blocked0 = kernel::BlockedNanoseconds(); locked0 = kernel::LockedNanoseconds(); }
#endif
            caller.Call(callback, context);
            const auto ended = Clock::now();
            const uint64_t tookNs = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(ended - began).count());
            g_callbackNs.fetch_add(tookNs, std::memory_order_relaxed);
            if (tookNs > g_callbackMostNs.load(std::memory_order_relaxed))
                g_callbackMostNs.store(tookNs, std::memory_order_relaxed);
#ifdef AUDIO_PACED
            const int64_t lateNs = std::chrono::duration_cast<std::chrono::nanoseconds>(ended - due).count();
            if (lateNs > int64_t(std::chrono::nanoseconds(kFrameInterval).count())) g_mixedLate++;
            sink::MixedLate(lateNs);
#ifdef AUDIO_HORIZON
            // `woke` is when the loop took the frame, which for one pumped
            // early is before it was due: no lateness there.
            Account(due, std::max(woke, due), ended, g_stats.Level() ? cpu0 : -1, blocked0, locked0);
#endif
#endif
        }
    }

    void EnsureWorker()
    {
        if (g_workerStarted) return;
        g_workerStarted = true;
        // The mixer callback is guest code and runs on this thread, so the
        // thread needs a host stack the guest's frames fit in (platform.h).
        if (!platform::StartThread([](void*) { WorkerMain(); }, nullptr,
                                   8u * 1024u * 1024u, "audio mixer"))
        {
            LOGE("audio: the mixer thread could not be started");
            g_workerStarted = false;
        }
    }
}

uint32_t apu::audio::RegisterClient(uint32_t callback, uint32_t callbackContext)
{
    std::lock_guard<std::mutex> guard(g_lock);
    for (uint32_t i = 0; i < kMaxClients; i++)
    {
        Client& c = g_clients[i];
        if (c.inUse) continue;
        c.callback = callback;
        c.context = callbackContext;
#if defined(AW_TITLE) || defined(BO3_TITLE)
        // This XAudio2 (XDK 21256) registers a callback that starts by loading
        // its object from where its argument points (`lwz r3,0(r3)`), and the
        // context it registers is not such a place: what stands there is the
        // object's table of functions. So the driver hands the callback the
        // address of a word that holds the context, as Xenia's does for every
        // title. Handed the context itself, the mixer waited for ever on an
        // "event" read out of that table, and no frame was ever submitted.
        // The earlier titles' callbacks are served the context as it is.
        if (const uint32_t cell = kernel::AllocateGuest(4, 4))
        {
            *GuestPtr<be32>(cell) = callbackContext;
            c.context = cell;
        }
#endif
        // The first callback only once the registering call has returned and
        // the title has finished setting its object up.
        c.next = Clock::now() + std::chrono::milliseconds(100);
        c.inUse = true;
        EnsureWorker();
        g_wake.notify_all();
        LOGK("audio: client %u registered, callback %08X context %08X", i, callback, callbackContext);
        return kHandleTag | i;
    }
    LOGW("audio: no free client slot");
    return 0;
}

void apu::audio::UnregisterClient(uint32_t handle)
{
    const uint32_t i = handle & 0xFFFF;
    if ((handle & 0xFFFF0000u) != kHandleTag || i >= kMaxClients) return;
    std::lock_guard<std::mutex> guard(g_lock);
    Client& c = g_clients[i];
    if (!c.inUse) return;
    c = Client{};
    LOGK("audio: client %u unregistered", i);
}

void apu::audio::SubmitFrame(uint32_t handle, uint32_t samplesGuestAddress)
{
    const uint32_t i = handle & 0xFFFF;
    if ((handle & 0xFFFF0000u) != kHandleTag || i >= kMaxClients || !samplesGuestAddress) return;
    g_frames++;
    Dump(samplesGuestAddress);
    if (movies::On())
    {
        double queuedMs = QueuedFrames() * (kSamplesPerChannel * 1000.0 / kFrequency), deviceMs = -1.0;
        uint64_t underruns = 0;
#ifdef MW2_ANDROID
        android::audio::Latency(queuedMs, deviceMs);
        underruns = android::audio::Underruns();
#elif defined(AUDIO_HORIZON)
        underruns = sink::Underruns();
#endif
        movies::Sound(queuedMs, deviceMs, underruns);
    }
#ifdef AUDIO_PACED
    if (!g_outputOpen) return;
#ifdef AUDIO_HORIZON
    // What the sink holds, asked once: each asking is a call to the audio
    // service, and the mixer is waited for.
    const uint32_t held = sink::QueuedFrames();
    if (held > kHighWaterFrames) { g_dropped++; g_stats.Submitted(g_phase, held, -1.0f, true); return; }
#else
    if (sink::QueuedFrames() > kHighWaterFrames) { g_dropped++; return; }
#endif
    // The device played silence where a late frame should have been, so the
    // frames mixed late are owed to nobody once the sink holds what it does
    // when the mixer is on time: played as well, they would stay in the sink
    // and every sound after them would be that much later for good.
#ifdef AUDIO_HORIZON
    if (g_catchingUp.load(std::memory_order_relaxed) && held >= sink::CushionFrames())
    {
        g_dropped++;
        g_stats.Submitted(g_phase, held, -1.0f, true);
        return;
    }
#else
    if (g_catchingUp.load(std::memory_order_relaxed) &&
        sink::QueuedFrames() >= sink::CushionFrames()) { g_dropped++; return; }
#endif
    {
        // Six planes of 256 big-endian floats to interleaved host floats,
        // the same conversion the SDL path makes; the sink folds them down.
        const uint32_t* in = reinterpret_cast<const uint32_t*>(guest::Base() + guest::Fold(samplesGuestAddress));
        alignas(16) float out[kFrameFloats];
        float peak = 0.0f;
        for (uint32_t s = 0; s < kSamplesPerChannel; s++)
            for (uint32_t c = 0; c < kChannels; c++)
            {
                uint32_t bits; std::memcpy(&bits, &in[c * kSamplesPerChannel + s], 4);
                bits = __builtin_bswap32(bits);
                std::memcpy(&out[s * kChannels + c], &bits, 4);
                peak = std::max(peak, std::fabs(out[s * kChannels + c]));
            }
        // The other players' voices are no part of the title's mix: the
        // console sent them to the headset (kernel/voice.cpp). Into the
        // first client's frames only, or two clients would play them twice.
        if (i == 0) kernel::voice::Mix(out, kSamplesPerChannel, kChannels);
        sink::Write(out, kSamplesPerChannel);
#ifdef AUDIO_HORIZON
        // Whether the title's mix had sound in it, for the gaps: a voice that
        // has run out of what it plays breaks up with the device never dry.
        g_stats.Submitted(g_phase, held + 1, peak, false);
#endif
    }
    return;
#endif
#ifdef MW2_USE_SDL
    std::lock_guard<std::mutex> guard(g_streamLock);
    if (!g_stream) return;
    const int queued = SDL_GetAudioStreamQueued(g_stream);
    if (queued > int(kHighWaterFrames * kFrameBytes)) { g_dropped++; return; }

    // Six planes of 256 big-endian floats to interleaved host floats.
    const uint32_t* in = reinterpret_cast<const uint32_t*>(guest::Base() + guest::Fold(samplesGuestAddress));
    alignas(16) float out[kFrameFloats];
    for (uint32_t s = 0; s < kSamplesPerChannel; s++)
        for (uint32_t c = 0; c < kChannels; c++)
        {
            uint32_t bits; std::memcpy(&bits, &in[c * kSamplesPerChannel + s], 4);
            bits = __builtin_bswap32(bits);
            std::memcpy(&out[s * kChannels + c], &bits, 4);
        }
    // The other players' voices are no part of the title's mix: the console
    // sent them to the headset (kernel/voice.cpp). Into the first client's
    // frames only, or two clients would play them twice.
    if (i == 0) kernel::voice::Mix(out, kSamplesPerChannel, kChannels);
    if (!SDL_PutAudioStreamData(g_stream, out, int(kFrameBytes)))
    {
        static bool warned = false;
        if (!warned) { warned = true; LOGW("audio: put failed (%s)", SDL_GetError()); }
    }
#endif
}

void apu::audio::Report()
{
    if (!g_callbacks) return;
    LOGI("audio: %llu callbacks, %llu frames submitted, %llu dropped, %llu early pumps; output %s",
         (unsigned long long)g_callbacks.load(), (unsigned long long)g_frames.load(),
         (unsigned long long)g_dropped.load(), (unsigned long long)g_earlyPumps.load(),
         g_outputOpen ? "open" : "closed");
    LOGI("audio: the title's callback took %.0f us on average, %.1f ms at most; %llu frames mixed more than"
         " a frame late%s",
         double(g_callbackNs.load()) / 1e3 / double(g_callbacks.load()), double(g_callbackMostNs.load()) / 1e6,
         (unsigned long long)g_mixedLate.load(),
#ifdef AUDIO_HORIZON
         (std::string("; audout ran dry ") + std::to_string(sink::Underruns()) + " times").c_str()
#else
         ""
#endif
    );
#ifdef AUDIO_HORIZON
    // By phase, for the ones the game was in.
    for (uint32_t p = 0; p < audio_phase::kPhases; p++)
        if (g_stats.Of(audio_phase::Phase(p)).frames)
            LOGI("%s", g_stats.Summary(audio_phase::Phase(p)).c_str());
#endif
}
