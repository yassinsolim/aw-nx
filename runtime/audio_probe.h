// Scheduling probes (MW2_TRACE_AUDIO=1, diagnostics): three threads that do
// nothing but sleep two milliseconds and note how much later than that they
// were running again, one at each priority the sound's threads can have --
// the mixer's and the sound's (the audio class), the title's own (its other
// threads) and the lowest (where Bink's sound and read threads ran before they
// were told apart, audio_cushion.h) -- so that one log says how long a thread
// of each class waits for a core while the game loads, beside the mixer's own
// lateness (apu/audio.cpp). Each is a few hundred wake-ups a second, which is
// what makes it a measurement key and not a default.
#pragma once

#include <cstdint>
#include <string>

namespace audio_probe
{
    enum Class : uint8_t { kAudio, kTitle, kLowest, kClasses };

    // Starts the probe threads, once.
    void Start();

    // What the last second held for the line, and starts again: empty
    // unless some class's worst wake-up was over `worthNs` or `always`.
    std::string Take(int64_t worthNs, bool always);
}
