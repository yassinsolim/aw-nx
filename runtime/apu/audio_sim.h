#pragma once
// A stand-in for the Switch's audout on a PC (a build with MW2_AUDIO_SIM, for
// measurements only: it plays nothing). The mixer in apu/audio.cpp runs on it
// exactly as it does on the Switch -- the same early pumps, the same cushion
// (audio_governor.h), the same drops -- and audout's one fact is modelled: a
// device that plays one 256-sample buffer every 5.333 ms from the moment it is
// handed one, finds its queue empty when the mixer is late, and says so.
// Which is what the sound's counters (audio_stats.h) and the stress runs of
// docs/audio.md need from a sink, and nothing a PC has.
#include <cstdint>

namespace audio_sim
{
    bool Open();
    // `frames` is samples per channel; the buffer is interleaved 5.1 float.
    void Write(const float* samples, uint32_t frames);
    // What the device holds and has not played yet, in 256-sample frames.
    uint32_t QueuedFrames();
    uint32_t DeviceFrames();
    uint32_t CushionFrames();
    void MixedLate(int64_t nanoseconds);
    void Hold(uint32_t floorFrames, bool boostCounts);
    void Parts(uint32_t& spelled, uint32_t& heard, uint32_t& floor);
    uint64_t TakeSlowestCall();
    // The times the device found nothing left to play.
    uint64_t Underruns();
}
