// MW2_GPU_EXPERIMENT and MW2_GPU_EXPERIMENT_AFTER: which experiment is asked
// for and from when it is on. The rule alone, so tests/experiment_gate_test.cpp
// checks it without a device; renderer_draw.cpp reads the keys and the clock.
#pragma once

#include <cstdint>
#include <cstring>

namespace vk::experiment
{
    enum : uint32_t { kNone = 0, kScissor = 1, kTrim = 2 };

    // The experiment MW2_GPU_EXPERIMENT's text names; kNone for no text and
    // for one that names none.
    inline uint32_t Named(const char* text)
    {
        if (!text) return kNone;
        return std::strcmp(text, "scissor") == 0 ? uint32_t(kScissor)
             : std::strcmp(text, "trim") == 0    ? uint32_t(kTrim)
                                                 : uint32_t(kNone);
    }

    inline const char* Name(uint32_t which)
    {
        return which == kScissor ? "scissor" : which == kTrim ? "trim" : "none";
    }

    // MW2_GPU_EXPERIMENT_AFTER's text as whole seconds. 0, which is no delay,
    // for no text, for anything but decimal digits and for more than a day.
    constexpr uint64_t kLongestSeconds = 86400;
    inline uint64_t Seconds(const char* text)
    {
        if (!text || !*text) return 0;
        uint64_t seconds = 0;
        for (const char* c = text; *c; c++)
        {
            if (*c < '0' || *c > '9') return 0;
            seconds = seconds * 10 + uint64_t(*c - '0');
            if (seconds > kLongestSeconds) return 0;
        }
        return seconds;
    }

    // An experiment that begins some way into the run: asked once a frame, at
    // the frame's start, and true for exactly one frame, the first at or past
    // the delay.
    struct Gate
    {
        uint32_t asked = kNone;
        uint64_t afterMs = 0;
        bool begun = false;

        bool Pending() const { return asked != kNone && !begun; }
        bool Begins(uint64_t elapsedMs)
        {
            if (!Pending() || elapsedMs < afterMs) return false;
            begun = true;
            return true;
        }
    };

    // What a draw is made with: without a delay (`late` false) the experiment
    // asked for, from the first draw; with one, nothing until it has begun.
    inline uint32_t Active(uint32_t asked, bool late, bool begun)
    {
        return late && !begun ? uint32_t(kNone) : asked;
    }
}
