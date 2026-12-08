// The HOME menu's rules (runtime/switch/home_watch.h), checked on a PC: what
// the watch asks for, look by look, and a run of the game against a model of
// the system's applet manager, driven the way system_switch.cpp's WatchHome
// drives the rules.
//
// The model is the reverse-engineered one the yuzu project wrote of the
// system's applet manager (src/core/hle/service/am/lifecycle_manager.cpp,
// applet.cpp): an application behind the HOME menu is suspended at once unless
// it asked for NoSuspend, and is then not runnable until it is in front again;
// under SuspendHomeSleep it is told nothing of the HOME menu (its focus stays
// InFocus) and no focus message comes; under NoSuspend its focus is Background
// and each change is a FocusStateChanged message. libnx's NoSuspend asks for
// the messages, its SuspendHomeSleep does not.
//
//   * Behind the HOME menu the boosts' clocks are given back and read back at
//     their own rates before the system suspends the game, whatever hoc-clk's
//     tick; the game runs behind the HOME menu a second at most, and never
//     counts as in front there.
//   * Back in front, the game is in front again within a tenth of a second,
//     and told of the next HOME menu (NoSuspend) again; a second visit goes
//     the same way.
//   * The same where the suspension lands a little after the ask, where the
//     system says Background under SuspendHomeSleep, and where it does not
//     count the time suspended (the gap between two looks says it).
//   * A system that runs the game a moment behind the HOME menu: given back
//     again and suspended again, never in front.
//   * A system that never suspends it: no clock raised behind the HOME menu,
//     never in front there; in front within kGiveUpMs of the return.
//   * A library applet in front (OutOfFocus): in front, nothing given back,
//     nothing asked.
#include "switch/home_watch.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }

    using homewatch::Focus;
    using homewatch::Handling;
    using homewatch::Step;
    using homewatch::Watch;

    // ---- the rules, look by look ------------------------------------------

    void LookByLook()
    {
        {
            Watch watch;
            const Step in = watch.Update(Focus::InFocus, 1000, 0);
            Check(in.front && !in.giveBack && !in.ask && in.lookInMs < 0, "in focus: in front, nothing asked");
            const Step applet = watch.Update(Focus::OutOfFocus, 1100, 0);
            Check(applet.front && !applet.giveBack && !applet.ask && applet.lookInMs < 0,
                  "a library applet in front: in front as before, nothing given back or asked");
        }
        {
            Watch watch;
            const Step away = watch.Update(Focus::Background, 1000, 0);
            Check(!away.front && away.giveBack && away.ask && away.handling == Handling::SuspendHomeSleep &&
                      away.lookInMs == homewatch::kLookMs && !away.readAgain,
                  "behind the HOME menu: not in front, given back, then asked to be suspended");
            watch.Asking(1400, 0);
            const Step said = watch.Update(Focus::InFocus, 1410, 0);
            Check(!said.front && !said.giveBack && !said.ask && said.lookInMs == homewatch::kLookMs,
                  "waiting to be suspended: the system's InFocus is not believed");
            const Step late = watch.Update(Focus::InFocus, 1410 + homewatch::kSuspendedMs - 10, 0);
            Check(!late.front && !late.ask, "a look a little late is no suspension");
            const Step back = watch.Update(Focus::InFocus, 1410 + homewatch::kSuspendedMs - 10 + 31000, 0);
            Check(!back.front && back.ask && back.handling == Handling::NoSuspend && back.readAgain && back.back &&
                      !back.gaveUp && !back.giveBack,
                  "31 s between two looks: it was suspended; told again, and the focus read again");
            const Step front = watch.Update(Focus::InFocus, 1410 + homewatch::kSuspendedMs + 31000, 0);
            Check(front.front && !front.ask && !front.giveBack && front.lookInMs < 0, "read again: in front");
        }
        {
            // The system's count says it, the looks on time.
            Watch watch;
            watch.Update(Focus::Background, 1000, 500);
            watch.Asking(1300, 500);
            Check(!watch.Update(Focus::InFocus, 1350, 500).ask, "nothing counted suspended: still waiting");
            const Step back = watch.Update(Focus::InFocus, 1400, 500 + homewatch::kSuspendedMs);
            Check(back.back && back.ask && back.handling == Handling::NoSuspend && back.readAgain,
                  "the system counts a suspension since the ask: back");
        }
        {
            // No suspension at all.
            Watch watch;
            watch.Update(Focus::Background, 1000, 0);
            watch.Asking(1000, 0);
            int64_t now = 1000;
            Step step;
            while (now < 1000 + homewatch::kGiveUpMs - homewatch::kLookMs)
            {
                now += homewatch::kLookMs;
                step = watch.Update(Focus::InFocus, now, 0);
                if (step.ask) break;
            }
            Check(!step.ask, "no suspension: waiting until kGiveUpMs");
            step = watch.Update(Focus::InFocus, 1000 + homewatch::kGiveUpMs, 0);
            Check(step.ask && step.handling == Handling::NoSuspend && step.readAgain && step.gaveUp && !step.back,
                  "no suspension in kGiveUpMs: told again, the focus read again");
        }
    }

    // ---- a run against the applet manager ---------------------------------

    struct Am
    {
        bool front = true;                               // in front, or behind the HOME menu
        Handling handling = Handling::SuspendHomeSleep;  // libnx's at the start
        bool told = false;                               // focus changes are messages
        Focus said = Focus::InFocus;                     // what GetCurrentFocusState answers
        bool changed = false;                            // a FocusStateChanged waits
        // What a system may do otherwise than the model.
        bool saysBackgroundSuspended = false;   // Background behind the HOME menu under SuspendHomeSleep too
        int64_t suspendLateMs = 0;              // the suspension lands this long after the ask
        bool neverSuspends = false;
        int64_t suspendAt = -1, runAwayUntil = -1;

        Focus Wants() const
        {
            if (front) return Focus::InFocus;
            if (handling == Handling::NoSuspend || saysBackgroundSuspended) return Focus::Background;
            return Focus::InFocus;
        }
        void Refresh()
        {
            const Focus wants = Wants();
            if (wants == said) return;
            said = wants;
            changed = true;
        }
        void Ask(Handling h, int64_t now)
        {
            handling = h;
            told = h == Handling::NoSuspend;
            suspendAt = now + suspendLateMs;
            Refresh();
        }
        bool Runs(int64_t now) const
        {
            if (front || handling == Handling::NoSuspend || neverSuspends || now < runAwayUntil) return true;
            return now < suspendAt;
        }
        bool Message() const { return told && changed; }
    };

    struct Game
    {
        Am am;
        Watch watch;
        Focus focus = Focus::InFocus;
        bool front = true;
        int64_t now = 0, lookIn = -1, waitFrom = 0;
        bool inAsk = false, ran = true;
        bool counts = true;
        int64_t suspended = 0;
        // The boosts' clocks: raised until given back, which hoc-clk shows at
        // its next tick (every 300 ms at hocPhase).
        bool raised = true, shownRaised = true;
        int64_t hocPhase = 0;
        // What was seen.
        int giveBacks = 0, asksSuspend = 0, asksTold = 0, backs = 0, gaveUps = 0, suspensions = 0;
        int64_t suspendedAt = -1, frontAt = -1, frontAway = 0, runAway = 0;
        bool raisedAtSuspension = false;

        explicit Game(Am model = Am{}) : am(model)
        {
            // StartHomeWatch.
            am.Ask(Handling::NoSuspend, 0);
            asksTold = 1;
        }

        void Tick()
        {
            if ((now - hocPhase) % 300 == 0) shownRaised = raised;
            const bool runs = am.Runs(now);
            if (ran && !runs)
            {
                suspensions++;
                suspendedAt = now;
                raisedAtSuspension = shownRaised;
            }
            ran = runs;
            if (!runs) suspended++;
            else if (!am.front)
            {
                runAway++;
                if (front) frontAway++;
            }
        }
        void Advance(int64_t ms)
        {
            for (int64_t i = 0; i < ms; i++)
            {
                now++;
                Tick();
            }
        }
        int64_t SuspendedMs() const { return counts ? suspended : -1; }

        // WatchHome's look and what follows it.
        void Look()
        {
            for (;;)
            {
                const Step step = watch.Update(focus, now, SuspendedMs());
                const bool was = front;
                front = step.front;
                if (step.giveBack)
                {
                    giveBacks++;
                    raised = false;
                    // GiveBackForHome's read-back: every 50 ms until the clocks
                    // have left the boost's rate, a second at most.
                    for (int wait = 0; shownRaised && wait < 20; wait++) Advance(50);
                }
                if (!was && front) frontAt = now;
                backs += step.back;
                gaveUps += step.gaveUp;
                lookIn = step.lookInMs;
                waitFrom = now;
                if (step.ask)
                {
                    if (step.handling == Handling::SuspendHomeSleep)
                    {
                        watch.Asking(now, SuspendedMs());
                        asksSuspend++;
                    }
                    else asksTold++;
                    am.Ask(step.handling, now);
                    if (!am.Runs(now))
                    {
                        inAsk = true;   // suspended inside the ask; it returns when the game runs again
                        return;
                    }
                }
                if (!step.readAgain) return;
                focus = am.said;
            }
        }

        // `home`: the HOME press; `back`: the return to the game (or -1).
        void Run(int64_t until, int64_t home, int64_t back, int64_t awayRunFrom = -1, int64_t awayRunMs = 0)
        {
            while (now < until)
            {
                Advance(1);
                if (now == home)
                {
                    am.front = false;
                    am.Refresh();
                }
                if (now == back)
                {
                    am.front = true;
                    am.Refresh();
                }
                if (now == awayRunFrom) am.runAwayUntil = now + awayRunMs;
                if (!am.Runs(now)) continue;
                if (inAsk)
                {
                    inAsk = false;
                    waitFrom = now;
                }
                const bool message = am.Message();
                if (!message && !(lookIn >= 0 && now - waitFrom >= lookIn)) continue;
                if (message)
                {
                    am.changed = false;
                    focus = am.said;
                }
                Look();
            }
        }
    };

    std::string Seen(const Game& g)
    {
        char text[400];
        std::snprintf(text, sizeof text,
                      "suspended at %.3f (clocks raised then: %d), in front again at %.3f; give-backs %d, asked to "
                      "suspend %d, told %d; backs %d, gave up %d; ran behind HOME %lld ms (in front %lld ms)",
                      double(g.suspendedAt) / 1000.0, int(g.raisedAtSuspension), double(g.frontAt) / 1000.0,
                      g.giveBacks, g.asksSuspend, g.asksTold, g.backs, g.gaveUps, (long long)g.runAway,
                      (long long)g.frontAway);
        return text;
    }

    void OneVisit(const char* name, Am model, bool counts, int64_t hocPhase)
    {
        Game g(model);
        g.counts = counts;
        g.hocPhase = hocPhase;
        g.Run(60000, 10000, 40000);
        const std::string at = std::string(name) + ": " + Seen(g);
        Check(g.suspensions == 1 && g.suspendedAt >= 10000 && g.suspendedAt <= 11100,
              at + ": suspended within a second of the HOME press");
        Check(!g.raisedAtSuspension, at + ": the clocks were back at their own before the suspension");
        Check(g.frontAway == 0, at + ": never in front behind the HOME menu");
        Check(g.runAway <= 1100, at + ": ran behind the HOME menu a second at most");
        Check(g.frontAt >= 40000 && g.frontAt <= 40100 && g.front, at + ": in front within 0.1 s of the return");
        Check(g.giveBacks == 1 && g.asksSuspend == 1 && g.asksTold == 2 && g.backs == 1 && g.gaveUps == 0,
              at + ": one give-back, one ask to be suspended, told again once");
        Check(g.am.handling == Handling::NoSuspend && !g.watch.Waiting(), at + ": told of the next HOME menu");
        // And a second visit.
        g.raised = g.shownRaised = true;
        g.Run(120000, 70000, 100000);
        const std::string again = std::string(name) + ", a second visit: " + Seen(g);
        Check(g.suspensions == 2 && g.suspendedAt >= 70000 && g.suspendedAt <= 71100 && !g.raisedAtSuspension,
              again + ": given back and suspended again");
        Check(g.frontAway == 0 && g.frontAt >= 100000 && g.frontAt <= 100100 && g.front, again + ": in front again");
    }

    void AgainstTheSystem()
    {
        for (const int64_t phase : { 0, 37, 150, 299 })
        {
            const std::string at = "hoc-clk's tick at " + std::to_string(phase) + " ms";
            OneVisit(("the model, " + at).c_str(), Am{}, true, phase);
            Am late;
            late.suspendLateMs = 30;
            OneVisit(("suspended 30 ms after the ask, " + at).c_str(), late, true, phase);
            Am says;
            says.saysBackgroundSuspended = true;
            OneVisit(("Background said under SuspendHomeSleep, " + at).c_str(), says, true, phase);
            OneVisit(("no count of the time suspended, " + at).c_str(), Am{}, false, phase);
            OneVisit(("no count, suspended 30 ms late, " + at).c_str(), late, false, phase);
        }
        // Run a moment behind the HOME menu (the system resumes it for 200 ms).
        {
            Game g;
            g.Run(60000, 10000, 40000, 20000, 200);
            const std::string at = "run a moment behind the HOME menu: " + Seen(g);
            Check(g.frontAway == 0, at + ": never in front there");
            Check(g.asksSuspend == 2 && g.giveBacks == 2 && g.suspensions == 2, at + ": given back and suspended again");
            Check(g.frontAt >= 40000 && g.frontAt <= 40100 && g.front, at + ": in front again at the return");
        }
        // A system that never suspends it.
        {
            Am never;
            never.neverSuspends = true;
            Game g(never);
            g.Run(60000, 10000, 40000);
            const std::string at = "never suspended: " + Seen(g);
            Check(g.suspensions == 0 && g.frontAway == 0, at + ": never in front behind the HOME menu");
            Check(!g.raised && !g.shownRaised, at + ": the clocks given back");
            Check(g.gaveUps >= 1, at + ": gave up waiting");
            Check(g.front && g.frontAt >= 40000 && g.frontAt <= 40000 + homewatch::kGiveUpMs + 2000,
                  at + ": in front again within kGiveUpMs of the return");
        }
        // A library applet in front: nothing.
        {
            Game g;
            g.Run(5000, -1, -1);
            g.am.said = Focus::OutOfFocus;
            g.am.changed = true;
            g.Run(10000, -1, -1);
            Check(g.front && g.giveBacks == 0 && g.asksSuspend == 0 && g.raised,
                  "a library applet in front: in front, nothing given back, nothing asked: " + Seen(g));
        }
    }
}

int main()
{
    LookByLook();
    AgainstTheSystem();
    std::printf("home-watch: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
