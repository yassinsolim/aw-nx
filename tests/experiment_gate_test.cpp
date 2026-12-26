// MW2_GPU_EXPERIMENT_AFTER: an experiment that begins some way into the run
// (runtime/gpu/vulkan/experiment_gate.h). Without the delay it is on from the
// first draw, as before the key existed; with it, off until the first frame
// at or past the delay and on from that frame, which is said once.
#include "../runtime/gpu/vulkan/experiment_gate.h"

#include <cstdio>

namespace
{
    int g_checks = 0, g_failed = 0;
    void Check(bool ok, const char* what)
    {
        ++g_checks;
        if (!ok) { ++g_failed; std::printf("FAILED: %s\n", what); }
    }
}

int main()
{
    using namespace vk::experiment;

    Check(Named(nullptr) == kNone, "no text names no experiment");
    Check(Named("scissor") == kScissor, "scissor");
    Check(Named("trim") == kTrim, "trim");
    Check(Named("") == kNone && Named("Scissor") == kNone && Named("trim ") == kNone && Named("1") == kNone,
          "anything else names none");

    Check(Seconds(nullptr) == 0 && Seconds("") == 0, "no text is no delay");
    Check(Seconds("0") == 0, "0 is no delay");
    Check(Seconds("45") == 45 && Seconds("045") == 45 && Seconds("86400") == 86400, "whole seconds");
    Check(Seconds("45s") == 0 && Seconds("-5") == 0 && Seconds("4.5") == 0 && Seconds(" 45") == 0,
          "anything but digits is no delay");
    Check(Seconds("86401") == 0 && Seconds("99999999999999999999999999") == 0, "more than a day is no delay");

    // No delay: what was asked for from the first draw, whatever the gate says.
    Check(Active(kScissor, false, false) == kScissor && Active(kTrim, false, false) == kTrim &&
          Active(kNone, false, false) == kNone, "without a delay the experiment is on from the start");
    // A delay: nothing until it has begun, then what was asked for.
    Check(Active(kScissor, true, false) == kNone && Active(kTrim, true, false) == kNone,
          "with a delay nothing before it has begun");
    Check(Active(kScissor, true, true) == kScissor && Active(kTrim, true, true) == kTrim,
          "with a delay the experiment once it has begun");

    // The gate over a run's frames: 30 a second, a delay of 45 s.
    {
        Gate gate{ kTrim, 45000 };
        Check(gate.Pending(), "a gate with an experiment and a delay is pending");
        uint32_t began = 0, firstFrame = 0;
        uint64_t firstMs = 0;
        bool before = true, after = true;
        for (uint32_t frame = 0; frame < 3000; frame++)
        {
            const uint64_t ms = uint64_t(frame) * 1000 / 30;
            const bool begins = gate.Begins(ms);
            if (begins && !began++) { firstFrame = frame; firstMs = ms; }
            const uint32_t active = Active(gate.asked, true, gate.begun);
            if (ms < 45000 && active != kNone) before = false;
            if (ms >= 45000 && active != kTrim) after = false;
        }
        Check(began == 1, "the gate says it begins at one frame and no other");
        Check(firstFrame == 1350 && firstMs == 45000, "that frame is the first at or past the delay");
        Check(before, "no frame before the delay has the experiment");
        Check(after, "every frame from the delay on has it");
        Check(!gate.Pending(), "a gate that has begun is not pending");
    }
    // A frame that takes long past the delay begins it all the same, once.
    {
        Gate gate{ kScissor, 10000 };
        Check(!gate.Begins(0) && !gate.Begins(9999), "not before the delay");
        Check(gate.Begins(25000), "the first frame past the delay");
        Check(!gate.Begins(25033) && !gate.Begins(10000), "and never again");
    }
    // Nothing asked for: no frame begins anything, with or without a delay.
    {
        Gate none{ kNone, 1000 }, unset;
        bool any = false;
        for (uint64_t ms = 0; ms < 5000; ms += 100) any = any || none.Begins(ms) || unset.Begins(ms);
        Check(!any && !none.Pending() && !unset.Pending(), "a gate with no experiment never begins");
    }

    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
