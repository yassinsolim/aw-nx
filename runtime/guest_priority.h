// The priority a thread of the title runs at, from the increment it (or the
// thread that made it) gave KeSetBasePriorityThread: the console's, from IDLE's
// -16 to TIME_CRITICAL's +16, as Horizon's own numbers (0 the highest an
// application may have, 0x3F the lowest). Horizon gives a core to the highest
// priority ready for it, and to a thread of the same priority only once the
// one on it waits, so the numbers decide who runs when the game has more
// threads than cores: the sound's first, the runtime's next, the title's
// threads under them, and what is asked of a thread to run last, last.
//
// The Switch applies them (switch/platform_switch.cpp); a PC applies them
// only for a measurement of that scheduler's effects (platform.cpp,
// MW2_SIM_HORIZON). A function of numbers, so a host check can say what a
// thread that asked for what ends up at (tests/guest_priority_test.cpp).
#pragma once

#include <algorithm>

namespace guest_priority
{
    constexpr int kAudio = 0x2A;        // the mixer, XAudio2's threads, the title's sound threads
    constexpr int kRuntime = 0x2C;      // the runtime's own threads (switch/platform_switch.cpp)
    constexpr int kAboveGuest = 0x2D;   // a title thread that asked to run above the others
    constexpr int kGuest = 0x2E;        // the title's threads
    constexpr int kIdle = 0x3B;         // where Horizon shares a core among threads every 10 ms
    constexpr int kLeastBackground = 0x30;

    // What the work that must not take time from the frame runs at, under
    // the title's threads or with them at 0x3B.
    constexpr int Lower(int base = kGuest) { return std::min(std::max(base + 2, kLeastBackground), kIdle); }

    // A title thread's priority for the increment it asked: 15 and over the
    // sound's (the console's kernel takes anything above 15 as time critical,
    // as it takes anything below -15 as idle), above 0 under the runtime's
    // and over the title's, 0 the title's, below 0 one step under, and idle's
    // under every thread of the game's.
    constexpr int For(int increment, int base = kGuest)
    {
        return increment >= 15  ? kAudio
             : increment > 0    ? std::min(kAboveGuest, base)
             : increment == 0   ? base
             : increment > -15  ? std::min(base + 1, kIdle)
                                : Lower(base);
    }
}
