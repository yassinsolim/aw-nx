// The priority a title thread runs at for the increment it asked (runtime/
// guest_priority.h), and what the Bink library's threads asked of the console
// before a thread's own handle was the caller's (kernel/sync_objects.cpp): the
// error return of GetThreadPriority plus a level, which came out as the sound's
// priority for the video decoders and the lowest there is for Bink's sound and
// read threads -- the opposite of what the library meant.
//
// It asserts, so ctest passes or fails; the mapping is a function of numbers.
#include "guest_priority.h"

#include <climits>
#include <cstdint>
#include <cstdio>
#include <string>

namespace
{
    int g_failures = 0;

    void Check(bool ok, const std::string& what)
    {
        if (ok) return;
        g_failures++;
        std::printf("FAILED: %s\n", what.c_str());
    }

    using namespace guest_priority;

    // What Bink asks for a thread: the caller's priority from GetThreadPriority,
    // plus the level, in 32 bits as the recompiled code adds them.
    int Asked(int callerPriority, int level) { return int(uint32_t(callerPriority) + uint32_t(level)); }

    void TheConsolesIncrements()
    {
        Check(For(16) == kAudio && For(15) == kAudio, "time critical (and 15) is the sound's priority, 0x2A");
        Check(For(14) == kAboveGuest && For(1) == kAboveGuest, "above normal is over the title's threads, 0x2D");
        Check(For(0) == kGuest, "normal is the title's, 0x2E");
        Check(For(-1) == kGuest + 1 && For(-14) == kGuest + 1, "below normal is one step under, 0x2F");
        Check(For(-15) == kLeastBackground && For(-16) == kLeastBackground, "idle (and -15) is 0x30, under every thread of the title's");
        Check(Lower() == kLeastBackground, "what runs to be last runs there");
        Check(kAudio < kRuntime && kRuntime < kAboveGuest && kAboveGuest < kGuest && kGuest < kLeastBackground,
              "the order: sound, runtime, above, title, last");
    }

    void WithTheTitlesThreadsAtIdle()
    {
        Check(For(0, kIdle) == kIdle, "where every thread of the title's is at 0x3B, normal is that");
        Check(For(INT_MIN, kIdle) == kIdle, "and the lowest cannot be under it");
        Check(For(16, kIdle) == kAudio, "the sound's does not move");
    }

    void WhatBinkAskedWithTheErrorReturn()
    {
        const int kErrorReturn = 0x7FFFFFFF;   // GetThreadPriority(THREAD_PRIORITY_ERROR_RETURN)
        // The decoders (level 0): INT_MAX, time critical -- at the mixer's own priority.
        Check(For(Asked(kErrorReturn, 0)) == kAudio, "the error return alone is the sound's priority: the video decoders");
        // The sound and read threads (level +1, +2): the sum wraps to INT_MIN and up -- idle.
        Check(For(Asked(kErrorReturn, 1)) == kLeastBackground, "the error return plus 1 is idle: Bink's sound thread");
        Check(For(Asked(kErrorReturn, 2)) == kLeastBackground, "and plus 2: its read thread");
    }

    void WhatBinkAsksOfTheCallersOwn()
    {
        for (int caller : { -1, 0, 1 })
        {
            Check(For(Asked(caller, 0)) >= kAboveGuest && For(Asked(caller, 0)) <= kGuest + 1,
                  "with the caller's own priority the decoders are among the title's threads");
            Check(For(Asked(caller, 2)) >= kAudio, "and the levels above it are over them");
        }
        Check(For(Asked(0, 0)) > kAudio, "never the mixer's own priority");
    }
}

int main()
{
    TheConsolesIncrements();
    WithTheTitlesThreadsAtIdle();
    WhatBinkAskedWithTheErrorReturn();
    WhatBinkAsksOfTheCallersOwn();
    if (g_failures) { std::printf("%d failure(s)\n", g_failures); return 1; }
    std::printf("guest priority: ok\n");
    return 0;
}
