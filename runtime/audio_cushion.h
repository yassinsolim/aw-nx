// How far ahead of the device the mixer keeps the sound sink, beyond what the
// device takes at once. The policy alone, with no clock of its own and nothing
// of a sink in it, so that a host check can drive it with the lateness a
// console logged (tests/audio_cushion_test.cpp); the Switch's audout sink
// (switch/audio_switch.cpp) and the PC's stand-in for it (apu/audio_sim.cpp)
// both ask it, and apu/audio.cpp reads the answer. The idea and the first two
// rules are the Android sink's (the same mixer, android/audio.cpp), which
// found them on a phone held to two cores with a level loading behind a
// movie; the third is for the Switch.
//
// A processor with more to do than it has cores for runs the mixer, and what
// the mixer waits for (the title's sound threads, in the same frame), tens of
// milliseconds late several times a second. Each late spell is a gap in the
// sound unless the sink holds enough to play through it, and what the sink
// holds is latency: a gunshot behind its muzzle flash, a movie's speech behind
// its picture. So the sink holds as little as the device needs while the
// mixer is on time, and more as it is not, from three things it knows:
//
//  - How late the mixer has been (Late): the third most lateness of this
//    quarter-minute's spells or of the one before's. The third, because one or
//    two long ones are a level starting, where the sound would be late by
//    them for half a minute to cover a pause that is over. That is also why it
//    is not enough alone: a story movie's sound over a level loading behind it
//    is those one or two long spells, again and again, and the gap in it is
//    the crackle (aw-recomp#22 on a phone).
//
//  - Whether the device has played silence (Underruns): the cushion was not
//    enough, whatever the spells said. Each burst of silence adds three frames
//    (16 ms), no sooner than 150 ms after the last addition, up to the most; a
//    quiet twenty seconds give them back, a frame in five. Silence in the
//    first seconds of a stream, before the mixer has filled it, or after the
//    stream was started again (Reset) is not heard: it is the start.
//
//  - What the game is doing (Hold): a boot, a level's load and the film shown
//    over it are where the sound broke up, and a spell there is not heard
//    before it is a gap. The phase (audio_phase.h) says how many frames the
//    sink holds at least, and whether the silence it has heard counts: not in
//    play, where the sound is as close to the picture as the device allows
//    and the late spells alone decide, as they always have.
//
// Times are in nanoseconds on any steady clock; a frame is the mixer's 256
// samples at 48 kHz.
#pragma once

#include <algorithm>
#include <cstdint>

namespace audio_cushion
{
    constexpr uint32_t kFrameSamples = 256;
    constexpr uint32_t kRate = 48000;
    constexpr int64_t kFrameNs = 1'000'000'000ll * kFrameSamples / kRate;

    constexpr uint32_t kMostFrames = 30;                   // 160 ms: the most a sink with room for it holds beyond the device's
    constexpr int64_t kLatePeriodNs = 15'000'000'000;
    constexpr int64_t kSpellApartNs = 250'000'000;

    constexpr uint32_t kRaiseFrames = 3;
    constexpr int64_t kRaiseApartNs = 150'000'000;
    constexpr int64_t kQuietNs = 20'000'000'000;
    constexpr int64_t kGiveBackNs = 5'000'000'000;
    constexpr int64_t kStartNs = 3'000'000'000;

    // A period's three longest spells, the longest first, in frames.
    struct Spells
    {
        uint32_t worst[3]{};
        void Add(uint32_t frames)
        {
            for (uint32_t& place : worst)
                if (frames > place) std::swap(frames, place);
        }
    };

    class Cushion
    {
    public:
        // `most` is the most frames beyond the device's own the sink may be
        // asked to hold: what its buffers and its high-water mark allow (the
        // Switch's audout takes 32 buffers and the mixer drops above 28, so it
        // asks for 20).
        explicit Cushion(uint32_t most = kMostFrames) : m_most(most) {}

        // The mixer finished a frame `lateNs` after it was due, at `nowNs`.
        void Late(int64_t lateNs, int64_t nowNs)
        {
            // The frames mixed straight after a late one are late with it: a
            // spell is over when none has been late for a quarter of a
            // second, and after a second in any case -- a processor that is
            // always busy makes one late frame run into the next, and that
            // is many spells, not one.
            if (m_spellFrames && (nowNs - m_lastLateAt >= kSpellApartNs || nowNs - m_spellBegan >= 4 * kSpellApartNs))
            {
                m_now.Add(m_spellFrames);
                m_spellFrames = 0;
            }
            if (nowNs >= m_periodEnds)
            {
                m_before = m_now;
                m_now = Spells{};
                m_periodEnds = nowNs + kLatePeriodNs;
            }
            // The cushion has a frame for the mixer's lateness already.
            if (lateNs > kFrameNs)
            {
                if (!m_spellFrames) m_spellBegan = nowNs;
                m_spellFrames = std::max(m_spellFrames, std::min(m_most, uint32_t((lateNs - 1) / kFrameNs)));
                m_lastLateAt = nowNs;
            }
        }

        // The device has played silence `total` times so far (it only grows),
        // heard at `nowNs`, the mixer's frame being made.
        void Underruns(uint64_t total, int64_t nowNs)
        {
            if (!m_began) { m_began = true; m_ignoreUntil = nowNs + kStartNs; }
            if (nowNs < m_ignoreUntil)
            {
                m_heard = total;
                return;
            }
            if (total != m_heard)
            {
                m_heard = total;
                m_brokeAt = nowNs;
                if (!m_raised || nowNs - m_raisedAt >= kRaiseApartNs)
                {
                    m_boost = std::min(m_most, m_boost + kRaiseFrames);
                    m_raised = true;
                    m_raisedAt = nowNs;
                    m_gaveAt = nowNs;
                }
                return;
            }
            // Quiet for long enough: a frame back every few seconds.
            if (m_boost && nowNs - m_brokeAt >= kQuietNs && nowNs - m_gaveAt >= kGiveBackNs)
            {
                m_boost--;
                m_gaveAt = nowNs;
            }
        }

        // The stream was started again (the app came back, the output was
        // reopened): what the device plays before the mixer has filled it is
        // not heard as silence for a few seconds.
        void Reset(int64_t nowNs, uint64_t total)
        {
            m_began = true;
            m_ignoreUntil = nowNs + kStartNs;
            m_heard = total;
        }

        // What the game is doing: the frames the sink holds at least (beyond
        // the device's own), and whether the silence heard counts for now.
        void Hold(uint32_t floorFrames, bool boostCounts)
        {
            m_floor = std::min(floorFrames, m_most);
            m_boostCounts = boostCounts;
        }

        // Frames beyond what the device takes at once, as of the last call.
        uint32_t Frames() const
        {
            Spells withThis = m_now;
            withThis.Add(m_spellFrames);
            return std::max({ withThis.worst[2], m_before.worst[2], m_boostCounts ? m_boost : 0u, m_floor });
        }

        // The parts of Frames, for the log: what the late spells ask, what
        // the silence has added (counted or not), and the phase's floor.
        uint32_t Spelled() const
        {
            Spells withThis = m_now;
            withThis.Add(m_spellFrames);
            return std::max(withThis.worst[2], m_before.worst[2]);
        }
        uint32_t Heard() const { return m_boost; }
        uint32_t Floor() const { return m_floor; }

    private:
        uint32_t m_most;
        Spells m_now, m_before;                         // this period's and the last one's
        uint32_t m_spellFrames = 0;                     // the spell under way
        int64_t m_periodEnds = 0, m_lastLateAt = 0, m_spellBegan = 0;

        uint32_t m_boost = 0;
        uint64_t m_heard = 0;
        bool m_began = false, m_raised = false;
        int64_t m_ignoreUntil = 0, m_brokeAt = 0, m_raisedAt = 0, m_gaveAt = 0;

        uint32_t m_floor = 0;
        bool m_boostCounts = true;
    };

    // How much faster than its clock the mixer fills the sink, as a share of
    // a frame, when the sink holds `held` frames and is to hold `wanted`: a
    // fiftieth for a frame or two short, an eighth for more, which a cushion
    // just raised needs (a fiftieth is a frame in a hundred and some
    // milliseconds, and a gap does not wait that long).
    constexpr uint32_t HurryDivisor(uint32_t held, uint32_t wanted)
    {
        return wanted >= held + 4 ? 8u : 50u;
    }

    // How much slower than its clock it runs while the sink holds more than
    // it is to: half a hundredth for the frame or so the mixer's own time
    // adds, a fiftieth once it holds four frames more than wanted (the
    // cushion was just let go, the film or the load is over), which takes
    // the surplus off in a couple of seconds and changes no sample: the
    // device plays every frame, the mixer is only later making the next.
    constexpr uint32_t SlowDivisor(uint32_t held, uint32_t wanted)
    {
        return held >= wanted + 4 ? 50u : 200u;
    }
}
