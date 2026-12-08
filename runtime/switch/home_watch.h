#pragma once
// The HOME menu and the clocks the game holds: when the game lets the system
// suspend it. The rules are here, kept apart from libnx so
// tests/home_watch_test.cpp checks them on a PC; system_switch.cpp's thread
// for the applet's messages (WatchHome) carries a step out.
//
// Why. libnx starts an application under the focus handling that has the
// system suspend it the moment the HOME menu comes up, and tell it nothing
// (AppletFocusHandlingMode_SuspendHomeSleep). Nothing of the game's runs while
// it is suspended, and Horizon-OC's hoc-clk keeps what it was asked for: on
// the console a game holding the GPU at 921.6 and the memory at 1600 MHz for
// performance mode logged them so 0.8 s before the HOME press, and its next
// line came 32 s later, back in the game, with the memory still at 1600; it
// gave back only then, half a second on, for "play stopped" (8 Dec). The
// boosts' holds (runtime/load_boost.h) stayed raised under the HOME menu.
//
// So while a boost may hold a clock the game asks not to be suspended
// (NoSuspend: the system tells it that the focus went to the background, and
// lets it run). When it hears of the HOME menu -- on a thread of its own, so a
// present the HOME menu holds up does not hold it up -- it gives back what the
// boosts hold in that pass, reads the clocks back once hoc-clk has put them in
// place, and only then asks for SuspendHomeSleep, under which the system
// suspends a game behind the HOME menu at once. Back in front it asks for
// NoSuspend again, for the next time.
//
// While it waits to be suspended the system may say the game is in focus:
// under SuspendHomeSleep it says so of a game behind the HOME menu. That is not
// believed until the game has been suspended and runs again -- time gone by
// between two of its looks, or the system's own count of the time the process
// spent suspended -- or until kGiveUpMs have passed with no suspension.
//
// A library applet in front (the error dialog of a hand-over, the system's own
// menu held up on the HOME button) is OutOfFocus: the game is drawn under it
// and the system does not suspend it there, so it counts as in front, as it
// always has.
#include <cstdint>

namespace homewatch
{
    // AppletFocusState's values.
    enum class Focus : uint8_t { InFocus = 1, OutOfFocus = 2, Background = 3 };

    // The focus handlings the watch asks for (libnx's AppletFocusHandlingMode):
    // told and running behind the HOME menu, or suspended there at once.
    enum class Handling : uint8_t { NoSuspend, SuspendHomeSleep };

    // While it waits to be suspended the watch looks this often, with or
    // without a message ...
    inline constexpr int64_t kLookMs = 50;
    // ... and this much time gone between two looks, or counted by the system
    // as suspended since the ask, is a suspension: a visit to the HOME menu is
    // seconds, a look late for any other reason milliseconds.
    inline constexpr int64_t kSuspendedMs = 250;
    // No suspension this long after the ask: told again, and in front if the
    // system says so.
    inline constexpr int64_t kGiveUpMs = 5000;

    // What a look asks of the runtime, in this order.
    struct Step
    {
        bool front = true;        // what horizon::InFocus answers from now on
        bool giveBack = false;    // what the boosts hold goes back now, and the clocks are read back
        bool ask = false;         // the system is asked for `handling` (SuspendHomeSleep: Asking first)
        Handling handling = Handling::NoSuspend;
        bool readAgain = false;   // the focus as the system has it now, and another look
        int64_t lookInMs = -1;    // the next look without a message; -1: at the next message
        bool back = false;        // for the log: it was suspended, and runs again
        bool gaveUp = false;      // for the log: no suspension came within kGiveUpMs
    };

    class Watch
    {
    public:
        // A look. `focus`: what the system says now (its last message, or read
        // again); `now` in ms; `suspendedMs`: the time the process has spent
        // suspended, up to a constant (appletGetProgramTotalActiveTime's other
        // side), -1 where the system does not say.
        Step Update(Focus focus, int64_t now, int64_t suspendedMs)
        {
            Step step;
            if (waiting_)
            {
                const bool suspended = now - lookedAt_ >= kSuspendedMs ||
                                       (suspendedMs >= 0 && askedSuspended_ >= 0 &&
                                        suspendedMs - askedSuspended_ >= kSuspendedMs);
                lookedAt_ = now;
                step.front = false;
                if (!suspended && now - askedAt_ < kGiveUpMs)
                {
                    step.lookInMs = kLookMs;
                    return step;
                }
                // It runs again: told again, and the focus read afresh says
                // where it is.
                waiting_ = false;
                step.ask = true;
                step.handling = Handling::NoSuspend;
                step.readAgain = true;
                step.back = suspended;
                step.gaveUp = !suspended;
                return step;
            }
            step.front = focus != Focus::Background;
            if (step.front) return step;
            // Behind the HOME menu: given back first, then suspended.
            waiting_ = true;
            step.giveBack = true;
            step.ask = true;
            step.handling = Handling::SuspendHomeSleep;
            step.lookInMs = kLookMs;
            Asking(now, suspendedMs);
            return step;
        }

        // The ask for SuspendHomeSleep goes now, after the give-back (which
        // reads the clocks back for up to a second): the time to count a
        // suspension from.
        void Asking(int64_t now, int64_t suspendedMs)
        {
            askedAt_ = lookedAt_ = now;
            askedSuspended_ = suspendedMs;
        }

        bool Waiting() const { return waiting_; }

    private:
        bool waiting_ = false;
        int64_t askedAt_ = 0, lookedAt_ = 0, askedSuspended_ = -1;
    };
}
