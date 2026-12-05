// What a sink keeps in hand for the mixer's lateness, as the sink says it:
// audio_cushion.h's rules with the sink's own device frames and room, the
// answer the mixer asks for every frame (apu/audio.cpp), and the one line the
// log gets when it changes. The Switch's audout sink and the PC's stand-in for
// it (apu/audio_sim.cpp) each hold one, so the two are the same code.
//
// The mixer's thread is the only one that feeds it (Late, Hold); the sink's
// others only read what it settled on.
#pragma once

#include "audio_cushion.h"
#include "log.h"

#include <atomic>
#include <cstdint>

namespace audio_governor
{
    class Governor
    {
    public:
        // `deviceFrames` is what the device takes at once, `most` what the
        // sink may hold beyond it.
        Governor(uint32_t deviceFrames, uint32_t most) : m_device(deviceFrames), m_cushion(most) {}

        // The mixer finished a frame `lateNs` after it was due, at `nowNs`, and
        // the device has played silence `dryTotal` times so far.
        void MixedLate(int64_t lateNs, int64_t nowNs, uint64_t dryTotal)
        {
            m_cushion.Late(lateNs, nowNs);
            m_cushion.Underruns(dryTotal, nowNs);
            Settle(nowNs);
        }

        // What the game is doing (audio_cushion.h).
        void Hold(uint32_t floorFrames, bool boostCounts, int64_t nowNs)
        {
            m_cushion.Hold(floorFrames, boostCounts);
            Settle(nowNs);
        }

        // The stream started again: what the device plays before the mixer
        // has filled it is not heard as silence.
        void Reset(int64_t nowNs, uint64_t dryTotal) { m_cushion.Reset(nowNs, dryTotal); }

        uint32_t DeviceFrames() const { return m_device; }
        // What the sink should hold when the mixer is on time, in frames.
        uint32_t CushionFrames() const { return m_device + m_frames.load(std::memory_order_relaxed); }

        // The parts of the beyond-the-device frames, for the counters' lines.
        uint32_t Spelled() const { return m_cushion.Spelled(); }
        uint32_t Heard() const { return m_cushion.Heard(); }
        uint32_t Floor() const { return m_cushion.Floor(); }
        uint32_t Frames() const { return m_cushion.Frames(); }

    private:
        // The log hears of a change in what is held, no oftener than every
        // couple of seconds: the late spells move it every few frames in a
        // bad stretch.
        void Settle(int64_t nowNs)
        {
            const uint32_t wanted = m_cushion.Frames();
            const uint32_t had = m_frames.exchange(wanted, std::memory_order_relaxed);
            if (wanted == had || nowNs - m_saidAt < 2'000'000'000) return;
            m_saidAt = nowNs;
            LOGT("audio: the sink holds %u ms when the mixer is on time (it was %u): the late spells ask %u frames,"
                 " silence heard %u, the phase %u, beyond the device's %u",
                 unsigned((m_device + wanted) * audio_cushion::kFrameNs / 1'000'000),
                 unsigned((m_device + had) * audio_cushion::kFrameNs / 1'000'000), m_cushion.Spelled(),
                 m_cushion.Heard(), m_cushion.Floor(), m_device);
        }

        uint32_t m_device;
        audio_cushion::Cushion m_cushion;                // the mixer's thread
        std::atomic<uint32_t> m_frames{ 0 };
        int64_t m_saidAt = 0;
    };
}
