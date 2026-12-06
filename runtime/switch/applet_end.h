#pragma once
// The way an application ends its own process on the Switch, for the game's
// programs (runtime/switch/system_switch.cpp: every way out of them) and for
// the launcher when a loader would otherwise start it again.
//
// Ended without asking the system to close the application, a process that
// hbloader took over was a crash to the HOME menu -- "The software was closed
// because an error occurred." (bo2-switch-port met the same). ISelfController's
// Exit asks, as libnx's own exit does for a program that is the application,
// and the system ends the process meanwhile.
#include <switch.h>

namespace applet
{
    [[noreturn]] inline void EndApplication()
    {
        appletUnlockExit();
        if (R_SUCCEEDED(serviceDispatch(appletGetServiceSession_SelfController(), 0)))
            svcSleepThread(20'000'000'000ll);
        svcExitProcess();
        __builtin_unreachable();
    }
}
