// The audio mixer's timing and placement switches (runtime/mixer_timing.h),
// checked on a PC:
//   * a frame is late only past one frame (5.333 ms) after it fell due, and its
//     lateness is put where its time went: the thread started it late (woke),
//     the callback ran on its core (ran), or the callback was off its core
//     (held); without a thread clock a long callback is only `callback`;
//   * a gap is 1 to 40 silent frames between sound (three frames before), not
//     a pause, not the start of a run, not a quiet hiss;
//   * a second's line and the run's line say those numbers, and a second with
//     nothing late, dry, dropped or broken is not worth a line;
//   * MW2_MIXER_PRIORITY takes 0x1C to 0x3B, decimal or hexadecimal, and
//     nothing else; MW2_MIXER_CORE takes a core of the process that is not the
//     ring consumer's and leaves the sound's other threads one; the load
//     cushion takes 5 frames to the sink's most.
#include "mixer_timing.h"

#include <cstdio>
#include <string>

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

    using mixer_timing::Cause;
    using mixer_timing::Classify;
    constexpr int64_t kMs = 1'000'000;
    constexpr int64_t F = mixer_timing::kFrameNs;

    bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

    void Lateness()
    {
        // On time: finished within a frame of its due time, however it was split.
        Check(Classify(0, 0, F, 0) == Cause::OnTime, "a frame finished exactly a frame after it fell due is on time");
        Check(Classify(0, 3 * kMs, F, kMs) == Cause::OnTime, "woken 3 ms late and done in 2: on time");
        Check(Classify(10 * kMs, 2 * kMs, 14 * kMs, 12 * kMs) == Cause::OnTime, "a frame pumped early is on time");
        // Late, by where the time went.
        Check(Classify(0, 9 * kMs, 10 * kMs, kMs) == Cause::Woke, "started 9 ms late, ran 1: woke");
        Check(Classify(0, 3 * kMs, 6 * kMs, kMs) == Cause::Woke, "woke 3, ran 3: the wake is half: woke");
        Check(Classify(0, kMs, 12 * kMs, 10 * kMs) == Cause::Ran, "ran 11 ms, 10 of them on a core: ran");
        Check(Classify(0, kMs, 12 * kMs, 6 * kMs) == Cause::Ran, "on a core for over half the callback: ran");
        Check(Classify(0, kMs, 12 * kMs, 2 * kMs) == Cause::Held, "11 ms in the callback, 2 on a core: held");
        Check(Classify(0, kMs, 12 * kMs, -1) == Cause::Callback, "no thread clock: a long callback is only that");
        Check(Classify(0, kMs, 12 * kMs, -1) != Cause::Woke, "no thread clock does not make a long callback a wake");
        // A frame pumped early and then held a long time is late by its due time.
        Check(Classify(10 * kMs, 5 * kMs, 30 * kMs, kMs) == Cause::Held, "pumped early, then 25 ms off its core: held");
    }

    void Totals()
    {
        mixer_timing::Totals t;
        t.Frame(0, 0, 2 * kMs, 2 * kMs);                    // on time
        t.Frame(0, 20 * kMs, 21 * kMs, kMs);                // woke, 21 ms late
        t.Frame(0, kMs, 12 * kMs, 10 * kMs);                // ran
        t.Frame(0, kMs, 12 * kMs, kMs);                     // held
        Check(t.frames == 4 && t.late == 3, "four frames, three late");
        Check(t.woke == 1 && t.ran == 1 && t.held == 1 && t.callback == 0, "one late frame of each cause");
        Check(t.latestNs == 21 * kMs && t.latestWokeNs == 20 * kMs && t.latestRanNs == kMs && t.latestCpuNs == kMs,
              "the latest frame and its parts are kept");
        Check(t.cpuNs == 14 * kMs, "the callbacks' time on a core is summed");
        const std::string run = mixer_timing::TotalText(t, 10.0);
        Check(Has(run, "4 frames in 10 s, 3 late: woke 1, ran 1, held 1;"), "the run's line counts them: " + run);
        Check(Has(run, "the latest 21.0 ms (woke 20.0, callback 1.0: cpu 1.0, waits -1.0, lock -1.0)"),
              "the run's line has the latest: " + run);
        Check(Has(run, "the callbacks took 0.1% of a core"), "14 ms of cpu in 10 s is 0.1% of a core: " + run);
        Check(!Has(run, "callback 0"), "no `callback` count where every late frame had a cause: " + run);
        mixer_timing::Totals u;
        u.Frame(0, kMs, 12 * kMs, -1);
        Check(Has(mixer_timing::TotalText(u, 1.0), "held 0, callback 1;"), "a long callback with no clock is named so");
        Check(Has(mixer_timing::TotalText(u, 1.0), "cpu -1.0"), "no thread clock reads -1");
        // Where a late callback slept: the title's objects, the dispatcher lock.
        mixer_timing::Totals w;
        w.Frame(0, kMs, 12 * kMs, kMs, 9 * kMs, 2 * kMs);   // held: 9 ms in waits, 2 for the lock
        w.Frame(0, 0, kMs, kMs, 3 * kMs, 3 * kMs);          // on time: its sleeps are not a late frame's
        Check(w.held == 1 && w.lateWaitNs == 9 * kMs && w.lateLockNs == 2 * kMs,
              "the late callbacks' sleeps are summed, an on-time frame's are not");
        Check(Has(mixer_timing::TotalText(w, 1.0), "(woke 1.0, callback 11.0: cpu 1.0, waits 9.0, lock 2.0);"
                                                   " late callbacks' waits 9.0 ms, lock 2.0 ms;"),
              "the run's line says where the latest callback slept: " + mixer_timing::TotalText(w, 1.0));
    }

    void GapCount()
    {
        mixer_timing::Gaps g;
        int gaps = 0;
        auto feed = [&](float peak, int n) { for (int i = 0; i < n; i++) gaps += g.Frame(peak) ? 1 : 0; };
        feed(0.0f, 50);    // the run begins silent: no gap
        feed(0.5f, 10);
        Check(gaps == 0, "silence at the start and then sound: no gap");
        feed(0.0f, 3);
        feed(0.5f, 1);
        Check(gaps == 1, "three silent frames between sound: one gap");
        feed(0.0f, 1);
        feed(0.5f, 5);
        Check(gaps == 1, "a silence after a single frame of sound is not a gap");
        feed(0.0f, 1);
        feed(0.5f, 5);
        Check(gaps == 2, "one silent frame after five of sound: a gap");
        feed(0.0f, 40);
        feed(0.5f, 5);
        Check(gaps == 3, "forty silent frames are still a gap");
        feed(0.0f, 41);
        feed(0.5f, 5);
        Check(gaps == 3, "forty-one silent frames are a pause, not a gap");
        feed(0.00005f, 4);
        feed(0.5f, 5);
        Check(gaps == 4, "a peak under 1e-4 is silence");
        feed(0.001f, 4);
        feed(0.5f, 2);
        Check(gaps == 4, "a quiet hiss is sound, not a gap");
        feed(0.0f, 2);
        Check(gaps == 4, "a silence that has not ended is not counted yet");
    }

    void Seconds()
    {
        mixer_timing::Second s;
        Check(!s.Notable(), "an empty second is not worth a line");
        s.t.Frame(0, 0, kMs, kMs);
        s.Sink(4, 4);
        Check(!s.Notable(), "a second of frames on time is not worth a line");
        s.dropped = 1;
        Check(s.Notable(), "a dropped frame is worth a line");
        mixer_timing::Second l;
        l.t.Frame(0, 20 * kMs, 21 * kMs, kMs);
        l.Sink(2, 6);
        l.Sink(9, 6);
        l.dry = 1;
        l.pumps = 3;
        l.t.gaps = 2;
        Check(l.Notable(), "a late frame is worth a line");
        const std::string text = l.Text();
        Check(Has(text, "mixer: 1 frames, 1 late (woke 1, ran 0, held 0); the latest 21.0 ms (woke 20.0, callback 1.0:"
                        " cpu 1.0, waits -1.0, lock -1.0);"),
              "the second's line: " + text);
        Check(Has(text, "gaps 2, dry +1, dropped +0, early +3; audout had 2 to 9 frames, cushion 6"),
              "the sink's part of the line: " + text);
        l.lockSleeps = 3;
        l.lockSleptNs = 4'500'000;
        Check(Has(l.Text(), "; the dispatcher lock slept 3 times, 4.5 ms"), "the lock's sleeps in the second: " + l.Text());
        mixer_timing::Second g;
        g.t.gaps = 1;
        Check(g.Notable(), "a gap is worth a line");
        Check(Has(g.Text(), "audout had 0 to 0 frames"), "a second with no frame handed over reads 0 to 0");
    }

    void Switches()
    {
        using mixer_timing::ParsePriority;
        auto p = ParsePriority(nullptr, 0x2A);
        Check(!p.asked && p.value == 0x2A, "unset: the sound's priority");
        p = ParsePriority("", 0x2A);
        Check(!p.asked && p.value == 0x2A, "empty: the sound's priority");
        p = ParsePriority("0x28", 0x2A);
        Check(p.asked && p.valid && p.value == 0x28, "0x28 is taken");
        p = ParsePriority("40", 0x2A);
        Check(p.valid && p.value == 40, "decimal 40 is taken");
        p = ParsePriority("0x1C", 0x2A);
        Check(p.valid && p.value == 0x1C, "0x1C, hbloader's highest, is taken");
        p = ParsePriority("0x3B", 0x2A);
        Check(p.valid && p.value == 0x3B, "0x3B, hbloader's lowest, is taken");
        p = ParsePriority("0x1B", 0x2A);
        Check(p.asked && !p.valid && p.value == 0x2A, "0x1B is above what hbloader allows: refused");
        p = ParsePriority("0x3C", 0x2A);
        Check(!p.valid && p.value == 0x2A, "0x3C is below what hbloader allows: refused");
        p = ParsePriority("high", 0x2A);
        Check(p.asked && !p.valid && p.value == 0x2A, "a word is refused");
        p = ParsePriority("0x28x", 0x2A);
        Check(!p.valid, "trailing letters are refused");

        using mixer_timing::ParseCore;
        constexpr uint32_t kFour = 0b1111, kThree = 0b0111, kRing = 0b0100;
        auto c = ParseCore(nullptr, kFour, kRing);
        Check(!c.asked && c.value == -1, "unset: no core of its own");
        c = ParseCore("1", kFour, kRing);
        Check(c.valid && c.value == 1, "core 1 of four is taken");
        c = ParseCore("3", kFour, kRing);
        Check(c.valid && c.value == 3, "core 3 where the process has it is taken");
        c = ParseCore("3", kThree, kRing);
        Check(c.asked && !c.valid && c.value == -1, "core 3 where the process has three cores is refused");
        c = ParseCore("2", kFour, kRing);
        Check(!c.valid, "core 2, the ring consumer's, is refused");
        c = ParseCore("0", 0b0101, kRing);
        Check(!c.valid, "the only core left for the sound's other threads is refused");
        c = ParseCore("x", kFour, kRing);
        Check(!c.valid, "a word is refused");
        c = ParseCore("-1", kFour, kRing);
        Check(!c.valid, "a negative core is refused");

        using mixer_timing::ParseCushion;
        Check(ParseCushion(nullptr, 24) == 0, "the load cushion unset: none");
        Check(ParseCushion("16", 24) == 16, "16 frames are taken");
        Check(ParseCushion("24", 24) == 24, "the sink's most is taken");
        Check(ParseCushion("25", 24) == 0, "past the sink's most: none");
        Check(ParseCushion("4", 24) == 0, "no more than audout holds anyway: none");
        Check(ParseCushion("16ms", 24) == 0, "a unit is not a number of frames: none");
    }
}

int main()
{
    Lateness();
    Totals();
    GapCount();
    Seconds();
    Switches();
    std::printf("mixer timing: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
