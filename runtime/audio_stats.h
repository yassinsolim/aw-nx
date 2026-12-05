// What the sound did, counted by what the game was doing (audio_phase.h), and
// said once a second while it has something to say. The mixer's thread calls
// it (apu/audio.cpp) and nothing else does, so it takes no lock; its numbers
// are plain and the lines it composes are plain text, which is what a host
// check reads (tests/audio_stats_test.cpp).
//
// Per mixer frame it takes how late the frame was and where the lateness
// arose, and per submitted frame what the sink held and whether the mix had
// sound in it:
//
//   late     the frame was finished more than one frame (5.3 ms) after it was
//            due. Where the time went tells what to look at:
//              woke      the thread was not running when its time came, which
//                        is the system giving the core to something else;
//              waited    the title's callback sat in a wait or on a lock for
//                        most of its time, which is another thread of the
//                        title or the runtime not running;
//              computed  the callback itself ran for most of its time, which is
//                        the mixer's own work (the decoder's burst);
//              starved   neither: the thread was ready and not running while the
//                        callback was under way.
//            Where the host does not count the thread's processor time or its
//            waits (a PC), a long callback is only `ran`.
//   dry      the device found nothing to play (the sink's count, which only
//            grows): the sound the player hears break.
//   dropped  frames the mixer made and the sink was not given, for want of
//            room or because they were owed to nobody (apu/audio.cpp).
//   gaps     runs of 1 to 40 frames of digital silence between two stretches of
//            sound, in the mix as the title handed it over: a voice that ran out
//            of what it plays (a film's sound thread not run, a stream not read
//            in time) breaks up like this with the device never running dry.
//
// A line is composed when the second held a dry spell, a dropped frame, a gap or
// eight late frames (MW2_AUDIO_STATS=1, the default), or anything at all (=2).
#pragma once

#include "audio_phase.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

namespace audio_stats
{
    using audio_phase::Phase;

    constexpr int64_t kFrameNs = 1'000'000'000ll * 256 / 48000;
    constexpr int64_t kSecondNs = 1'000'000'000;
    constexpr uint32_t kBadSecond = 8;            // late frames in a second that are worth a line
    constexpr float kSilence = 1e-4f;             // a frame whose loudest sample is below this has no sound in it
    constexpr uint32_t kLongestGap = 40;          // frames of silence (213 ms) that are a gap and not a pause
    constexpr uint32_t kSoundBefore = 3;          // frames of sound a gap must follow

    struct FrameTimes
    {
        int64_t lateNs = 0;        // finished, less due
        int64_t wokeNs = 0;        // started, less due
        int64_t cpuNs = -1;        // the thread's processor time in the callback; -1 not counted
        int64_t blockedNs = -1;    // its time in waits and on locks; -1 not counted
    };

    enum class Cause : uint8_t { None, Woke, Waited, Computed, Starved };

    // Where a late frame's time went (see above). Not late: None.
    inline Cause CauseOf(const FrameTimes& t)
    {
        if (t.lateNs <= kFrameNs) return Cause::None;
        const int64_t ran = std::max<int64_t>(0, t.lateNs - std::max<int64_t>(0, t.wokeNs));
        if (std::max<int64_t>(0, t.wokeNs) >= ran) return Cause::Woke;
        if (t.blockedNs >= 0 && 2 * t.blockedNs >= ran) return Cause::Waited;
        if (t.cpuNs >= 0 && 2 * t.cpuNs >= ran) return Cause::Computed;
        if (t.cpuNs >= 0 && t.blockedNs >= 0) return Cause::Starved;
        return Cause::Computed;                    // not counted: the callback was long, and that is all that is known
    }

    struct Counts
    {
        uint64_t frames = 0, late = 0, dropped = 0, gaps = 0, dry = 0;
        uint64_t woke = 0, waited = 0, computed = 0, starved = 0;
        uint64_t looked = 0, sounded = 0;   // frames whose mix was looked at, and those with sound in it
        // The share of the frames looked at that had sound in them: a film whose sound thread was
        // never run has none, and no gaps to count either.
        double Share() const { return looked ? 100.0 * double(sounded) / double(looked) : 0.0; }
        int64_t worstNs = 0;
        int64_t seconds100 = 0;    // the time spent in the phase, in 10 ms
    };

    class Recorder
    {
    public:
        // `statsLevel`: 0 none, 1 the lines worth the room, 2 every second.
        explicit Recorder(int statsLevel = 1) : m_level(statsLevel) {}

        // A mixer frame finished, in `phase`.
        void Frame(Phase phase, const FrameTimes& t)
        {
            Counts& total = m_phase[Index(phase)];
            total.frames++;
            m_window.frames++;
            const Cause cause = CauseOf(t);
            if (cause == Cause::None) return;
            total.late++;
            m_window.late++;
            switch (cause)
            {
            case Cause::Woke: total.woke++; m_window.woke++; break;
            case Cause::Waited: total.waited++; m_window.waited++; break;
            case Cause::Computed: total.computed++; m_window.computed++; break;
            case Cause::Starved: total.starved++; m_window.starved++; break;
            case Cause::None: break;
            }
            total.worstNs = std::max(total.worstNs, t.lateNs);
            if (t.lateNs > m_worst.lateNs) m_worst = t;
        }

        // A frame was submitted: the frames the sink held after it (UINT32_MAX
        // where it does not say), the loudest sample of its mix (negative where
        // it was not looked at), and whether it was dropped.
        void Submitted(Phase phase, uint32_t heldFrames, float peak, bool dropped)
        {
            if (heldFrames != UINT32_MAX)
            {
                m_held = heldFrames;
                m_leastHeld = std::min(m_leastHeld, heldFrames);
            }
            if (dropped)
            {
                m_phase[Index(phase)].dropped++;
                m_window.dropped++;
            }
            if (peak < 0) return;
            m_phase[Index(phase)].looked++;
            m_window.looked++;
            if (peak >= kSilence)
            {
                m_phase[Index(phase)].sounded++;
                m_window.sounded++;
            }
            if (peak < kSilence)
            {
                // A silence counts toward a gap only after sound: the sound
                // the frames before it made is what it breaks.
                if (m_silentRun || m_soundRun >= kSoundBefore) m_silentRun++;
                else m_soundRun = 0;
                return;
            }
            if (m_silentRun)
            {
                if (m_silentRun <= kLongestGap)
                {
                    m_phase[Index(phase)].gaps++;
                    m_window.gaps++;
                }
                m_soundRun = 0;
            }
            m_silentRun = 0;
            m_soundRun++;
        }

        // The device's count of dry spells so far, in `phase`.
        void Dry(Phase phase, uint64_t total)
        {
            if (total > m_dryTotal)
            {
                m_phase[Index(phase)].dry += total - m_dryTotal;
                m_window.dry += total - m_dryTotal;
            }
            m_dryTotal = total;
        }

        // `nowNs` on any steady clock. Once a second, if there is something
        // worth a line, the line (without the time of day: the log stamps it);
        // otherwise empty. `seconds` is the run's, for the line; `film` the
        // last film opened; `hold` what the cushion holds: its three parts.
        struct Hold { uint32_t frames = 0, spelled = 0, heard = 0, floor = 0; };

        std::string Tick(int64_t nowNs, Phase phase, double seconds, const char* film, const Hold& hold,
                         uint32_t deviceFrames, bool force, bool& said)
        {
            said = false;
            if (!m_began) { m_began = true; m_lastTick = nowNs; }
            if (nowNs - m_lastTick < kSecondNs) return {};
            m_phase[Index(phase)].seconds100 += (nowNs - m_lastTick) / 10'000'000;
            m_lastTick = nowNs;
            const Counts w = m_window;
            const FrameTimes worst = m_worst;
            const uint32_t least = m_leastHeld == UINT32_MAX ? m_held : m_leastHeld;
            m_window = Counts{};
            m_worst = FrameTimes{};
            m_leastHeld = UINT32_MAX;
            if (m_level <= 0) return {};
            // `force`: something outside the mixer's own frames that the line
            // should carry (a read that stood a tenth of a second).
            const bool worthy = force || w.dry || w.dropped || w.gaps || w.late >= kBadSecond ||
                                (m_level >= 2 && (w.late || w.frames));
            if (!worthy) return {};
            said = true;
            return Line(w, worst, phase, seconds, film, hold, deviceFrames, least);
        }

        // Whether Tick would close a second now: asked first, so that what is
        // costly to gather for the line is gathered once a second only.
        bool Due(int64_t nowNs) const { return !m_began || nowNs - m_lastTick >= kSecondNs; }
        int Level() const { return m_level; }

        // The phase just left, in a line: how long it was and what it held.
        std::string Summary(Phase phase) const
        {
            const Counts& c = m_phase[Index(phase)];
            char text[256];
            std::snprintf(text, sizeof text,
                          "audio: %s %.1f s in all: dry %llu, late %llu (woke %llu, waited %llu, computed %llu, starved %llu;"
                          " worst %.1f ms), dropped %llu, gaps %llu, sound %.0f%%",
                          audio_phase::Name(phase), double(c.seconds100) / 100.0, (unsigned long long)c.dry,
                          (unsigned long long)c.late, (unsigned long long)c.woke, (unsigned long long)c.waited,
                          (unsigned long long)c.computed, (unsigned long long)c.starved, double(c.worstNs) / 1e6,
                          (unsigned long long)c.dropped, (unsigned long long)c.gaps, c.Share());
            return text;
        }

        const Counts& Of(Phase phase) const { return m_phase[Index(phase)]; }

    private:
        static size_t Index(Phase phase) { return size_t(phase); }

        std::string Line(const Counts& w, const FrameTimes& worst, Phase phase, double seconds, const char* film,
                         const Hold& hold, uint32_t deviceFrames, uint32_t leastFrames) const
        {
            const Counts& c = m_phase[Index(phase)];
            auto ms = [](int64_t ns) { return double(ns) / 1e6; };
            const double frameMs = double(kFrameNs) / 1e6;
            char text[640];
            int n = std::snprintf(
                text, sizeof text,
                "audio: %.1f s %s: dry +%llu (%llu), late +%llu (%llu; woke %llu, waited %llu, computed %llu, starved %llu)",
                seconds, audio_phase::Name(phase), (unsigned long long)w.dry, (unsigned long long)c.dry,
                (unsigned long long)w.late, (unsigned long long)c.late, (unsigned long long)w.woke,
                (unsigned long long)w.waited, (unsigned long long)w.computed, (unsigned long long)w.starved);
            if (w.late && n > 0 && size_t(n) < sizeof text)
            {
                const int64_t woke = std::max<int64_t>(0, worst.wokeNs);
                n += std::snprintf(text + n, sizeof text - size_t(n), ", worst %.1f ms = woke %.1f + ran %.1f", ms(worst.lateNs),
                                   ms(woke), ms(std::max<int64_t>(0, worst.lateNs - woke)));
                if (worst.cpuNs >= 0 && size_t(n) < sizeof text)
                    n += std::snprintf(text + n, sizeof text - size_t(n), " (cpu %.1f", ms(worst.cpuNs));
                if (worst.blockedNs >= 0 && size_t(n) < sizeof text)
                    n += std::snprintf(text + n, sizeof text - size_t(n), "%sblocked %.1f)",
                                       worst.cpuNs >= 0 ? ", " : " (", ms(worst.blockedNs));
                else if (worst.cpuNs >= 0 && size_t(n) < sizeof text)
                    n += std::snprintf(text + n, sizeof text - size_t(n), ")");
            }
            if (n > 0 && size_t(n) < sizeof text)
                n += std::snprintf(text + n, sizeof text - size_t(n),
                                   ", dropped +%llu (%llu), gaps +%llu (%llu), sound %.0f%%, held %.0f ms (least %.0f), cushion %u frames"
                                   " (late %u, silence %u, phase %u)%s%s",
                                   (unsigned long long)w.dropped, (unsigned long long)c.dropped, (unsigned long long)w.gaps,
                                   (unsigned long long)c.gaps, w.Share(), double(m_held) * frameMs, double(leastFrames) * frameMs,
                                   deviceFrames + hold.frames, hold.spelled, hold.heard, hold.floor,
                                   film && *film ? ", film " : "", film && *film ? film : "");
            return std::string(text, size_t(std::max(0, std::min<int>(n, int(sizeof text) - 1))));
        }

        int m_level;
        Counts m_phase[audio_phase::kPhases];
        Counts m_window;
        FrameTimes m_worst;
        bool m_began = false;
        int64_t m_lastTick = 0;
        uint64_t m_dryTotal = 0;
        uint32_t m_held = 0, m_leastHeld = UINT32_MAX;
        uint32_t m_soundRun = 0, m_silentRun = 0;
    };
}
