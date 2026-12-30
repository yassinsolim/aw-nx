// MW2_STREAM_EVERY (runtime/stream_rate.h): which frames have their pass.
#include "stream_rate.h"

#include <cstdio>

int main()
{
    int failures = 0;
    for (uint32_t every = 1; every <= stream_rate::kMost; every++)
    {
        stream_rate::Frames frames;
        uint32_t since = every;     // the first pass may come at once
        for (int frame = 0, passes = 0; frame < 840; frame++)
        {
            since++;
            if (!frames.Due(every)) continue;
            if (passes++ && since != every)
            {
                std::printf("FAIL: a pass after %u frames, not %u\n", since, every);
                failures++;
            }
            since = 0;
        }
        if (since >= every) { std::printf("FAIL: the last of every %u is overdue\n", every); failures++; }
    }

    // An arm of a turn that takes over in the middle of a longer wait has its
    // pass at once where it asks for every frame.
    stream_rate::Frames frames;
    frames.leftOut = 3;
    if (!frames.Due(1) || !frames.Due(1)) { std::printf("FAIL: every frame has a pass\n"); failures++; }

    // `stream` in an arm's name is every second frame where nothing is asked.
    stream_rate::Turn(true);
    if (stream_rate::g_turn != stream_rate::kArm) { std::printf("FAIL: the arm's frames\n"); failures++; }
    stream_rate::Turn(false);
    if (stream_rate::g_turn != 1) { std::printf("FAIL: an arm without it is the title's\n"); failures++; }

    if (!failures) std::printf("stream rate: ok\n");
    return failures ? 1 : 0;
}
