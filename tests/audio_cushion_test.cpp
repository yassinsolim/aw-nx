// How much the sound sink holds beyond what the device takes at once
// (runtime/audio_cushion.h): nothing while the mixer is on time and the device
// is not heard playing silence; the third most lateness of the last half
// minute's spells, as it was; three frames for each burst of silence the device
// played (a story movie's sound over a level loading behind it, on two fast
// cores: one or two long spells over and over, never three in a quarter-minute,
// and a gap in the sound each -- aw-recomp#22 on a phone, where these two rules
// were found); and, for the Switch, a floor by what the game is doing, with
// the silence's share counted or not.
//
// It asserts, so ctest passes or fails; the header needs nothing of the
// runtime, and the times are the ones a console's log gave.
#include "audio_cushion.h"

#include <cstdint>
#include <cstdio>
#include <initializer_list>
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

    using namespace audio_cushion;
    constexpr int64_t kMs = 1'000'000;
    constexpr int64_t kSecond = 1'000'000'000;

    // A mixer that is on time: a frame every 5.333 ms for `seconds`, from `from`.
    int64_t OnTime(Cushion& c, int64_t from, int seconds, uint64_t silences = 0)
    {
        int64_t at = from;
        for (int64_t end = from + seconds * kSecond; at < end; at += kFrameNs)
        {
            c.Late(0, at);
            c.Underruns(silences, at);
        }
        return at;
    }

    // A spell: one frame that comes `frames` frames late, then the ones owed.
    int64_t Spell(Cushion& c, int64_t at, uint32_t frames, uint64_t silences = 0)
    {
        c.Late(int64_t(frames) * kFrameNs + 1, at);
        c.Underruns(silences, at);
        return at + frames * kFrameNs;
    }

    void NothingWhileOnTime()
    {
        Cushion c;
        OnTime(c, 0, 60);
        Check(c.Frames() == 0, "an on-time mixer with a quiet device adds no cushion");
    }

    void TheThirdSpellAsBefore()
    {
        Cushion c;
        int64_t at = OnTime(c, 0, 5);
        at = Spell(c, at, 9);
        at = OnTime(c, at + 300 * kMs, 1);
        Check(c.Frames() == 0, "one long spell (a level starting) adds nothing");
        at = Spell(c, at, 6);
        at = OnTime(c, at + 300 * kMs, 1);
        Check(c.Frames() == 0, "two long spells add nothing");
        at = Spell(c, at, 4);
        Check(c.Frames() == 4, "the third spell sets the cushion: 4 frames");
        Check(c.Heard() == 0, "lateness alone is not the device's silence");
        Check(c.Spelled() == 4, "and it is the late spells' share");
    }

    void SilenceAddsThreeFramesAtATime()
    {
        Cushion c;
        int64_t at = OnTime(c, 0, 5);
        // 40 callbacks of silence over 100 ms are one burst.
        uint64_t silences = 0;
        for (int i = 0; i < 40; i++)
        {
            silences++;
            c.Late(0, at);
            c.Underruns(silences, at);
            at += 2500 * 1000;
        }
        Check(c.Heard() == kRaiseFrames, "a burst of silence adds three frames, once");
        Check(c.Frames() == kRaiseFrames, "and the cushion is that");
        // The same burst going on 200 ms later adds three more.
        at += 200 * kMs;
        silences++;
        c.Underruns(silences, at);
        Check(c.Heard() == 2 * kRaiseFrames, "silence 200 ms after the last addition adds three more");
        // Silence within 150 ms of it adds nothing.
        at += 50 * kMs;
        silences++;
        c.Underruns(silences, at);
        Check(c.Heard() == 2 * kRaiseFrames, "silence 50 ms after it adds nothing");
    }

    void SilenceInTheFirstSecondsIsTheStart()
    {
        Cushion c;
        uint64_t silences = 8;                 // a stream's first callbacks, before the mixer has filled it
        c.Underruns(silences, 1 * kSecond);
        silences += 4;
        c.Underruns(silences, 2 * kSecond);
        Check(c.Heard() == 0, "silence in the first three seconds adds nothing");
        silences++;
        c.Underruns(silences, 4 * kSecond);
        Check(c.Heard() == kRaiseFrames, "silence after them does");
    }

    void AReopenedStreamStartsAgain()
    {
        Cushion c;
        uint64_t silences = 0;
        int64_t at = OnTime(c, 0, 10);
        c.Reset(at, silences);
        silences += 20;                        // the app came back; the sink was refilling
        c.Underruns(silences, at + 1 * kSecond);
        Check(c.Heard() == 0, "silence just after a restart adds nothing");
        silences++;
        c.Underruns(silences, at + 4 * kSecond);
        Check(c.Heard() == kRaiseFrames, "silence well after it does");
    }

    void ItIsGivenBackSlowly()
    {
        Cushion c;
        uint64_t silences = 0;
        int64_t at = OnTime(c, 0, 5);
        for (int burst = 0; burst < 3; burst++)
        {
            silences++;
            c.Underruns(silences, at);
            at += 300 * kMs;
        }
        Check(c.Heard() == 3 * kRaiseFrames, "three bursts: nine frames");
        // Quiet: nothing is given back for twenty seconds.
        at = OnTime(c, at, 19, silences);
        Check(c.Heard() == 3 * kRaiseFrames, "nothing is given back in the first 19 quiet seconds");
        at = OnTime(c, at, 2, silences);
        Check(c.Heard() == 3 * kRaiseFrames - 1, "a frame is given back after twenty");
        at = OnTime(c, at, 5, silences);
        Check(c.Heard() == 3 * kRaiseFrames - 2, "and one more five seconds on");
        at = OnTime(c, at, 60, silences);
        Check(c.Heard() == 0 && c.Frames() == 0, "all of it is back after a minute and a half");
    }

    void ItHasALimit()
    {
        Cushion c;
        uint64_t silences = 0;
        int64_t at = OnTime(c, 0, 5);
        for (int burst = 0; burst < 40; burst++)
        {
            silences++;
            c.Underruns(silences, at);
            at += 200 * kMs;
        }
        Check(c.Heard() == kMostFrames, "160 ms at most");
        Check(c.Frames() == kMostFrames, "in the cushion too");
    }

    void TheSwitchesLimitIsItsOwn()
    {
        // audout takes 32 buffers and the mixer drops above 28: the device's four
        // and twenty more are 24, which leaves it room to be late.
        Cushion c(20);
        uint64_t silences = 0;
        int64_t at = OnTime(c, 0, 5);
        for (int burst = 0; burst < 40; burst++)
        {
            silences++;
            c.Underruns(silences, at);
            at += 200 * kMs;
        }
        Check(c.Heard() == 20 && c.Frames() == 20, "the Switch's cushion stops at 20 frames, 107 ms");
        Cushion s(20);
        int64_t t = OnTime(s, 0, 5);
        for (int i = 0; i < 3; i++)
        {
            t = Spell(s, t, 30);                // a stall of 160 ms, three times
            t = OnTime(s, t + 300 * kMs, 1);
        }
        Check(s.Frames() == 20, "and so does a spell's, however long");
        Check(s.Frames() + 4 < 28, "under the mixer's high-water mark with the device's four");
    }

    void TheLargerOfTheTwoCounts()
    {
        Cushion c;
        uint64_t silences = 0;
        int64_t at = OnTime(c, 0, 5);
        silences++;
        c.Underruns(silences, at);             // 3 frames from silence
        at += 300 * kMs;
        for (uint32_t frames : { 8u, 7u, 6u })
        {
            at = Spell(c, at, frames, silences);
            at = OnTime(c, at + 300 * kMs, 1, silences);
        }
        Check(c.Frames() == 6, "the third spell, 6 frames, is more than the silence's 3");
        Check(c.Heard() == kRaiseFrames, "the silence's share stays what it was");
    }

    void TheSinkFillsFasterWhenFarBehind()
    {
        Check(HurryDivisor(5, 6) == 50 && HurryDivisor(3, 6) == 50, "a frame or two short: a fiftieth");
        Check(HurryDivisor(2, 6) == 8 && HurryDivisor(0, 12) == 8, "four short or more: an eighth");
    }

    void TheSinkDrainsFasterWhenFarAhead()
    {
        Check(SlowDivisor(5, 4) == 200 && SlowDivisor(7, 4) == 200, "a frame or three over: half a hundredth");
        Check(SlowDivisor(8, 4) == 50 && SlowDivisor(20, 12) == 50, "four over or more: a fiftieth");
    }

    // ---- the phase's floor --------------------------------------------------

    void AFloorHoldsWhileTheMixerIsOnTime()
    {
        Cushion c(20);
        int64_t at = OnTime(c, 0, 5);
        c.Hold(8, true);
        Check(c.Frames() == 8, "a loading screen's floor holds 8 frames over the device's with nothing late");
        Check(c.Floor() == 8 && c.Spelled() == 0 && c.Heard() == 0, "and none of it is the spells' or the silence's");
        at = OnTime(c, at, 30);
        Check(c.Frames() == 8, "for as long as the phase lasts");
        c.Hold(0, true);
        Check(c.Frames() == 0, "and all of it is let go of at once when the phase ends");
    }

    void AFloorIsOnlyAFloor()
    {
        Cushion c(20);
        int64_t at = OnTime(c, 0, 5);
        c.Hold(8, true);
        for (uint32_t frames : { 15u, 14u, 13u })
        {
            at = Spell(c, at, frames);
            at = OnTime(c, at + 300 * kMs, 1);
        }
        Check(c.Frames() == 13, "spells that ask more than the floor win");
        Cushion d(20);
        d.Hold(40, true);
        Check(d.Frames() == 20, "a floor over what the sink can hold is what it can");
    }

    void SilenceCountsOnlyWhereAsked()
    {
        Cushion c(20);
        uint64_t silences = 0;
        int64_t at = OnTime(c, 0, 5);
        c.Hold(0, false);                       // play: the late spells decide, as they always have
        silences++;
        c.Underruns(silences, at);
        Check(c.Heard() == kRaiseFrames, "the silence is heard in play");
        Check(c.Frames() == 0, "and adds nothing to what the sink holds there");
        c.Hold(0, true);                        // a level starts to load: what play heard applies
        Check(c.Frames() == kRaiseFrames, "and counts once the game is loading");
        c.Hold(8, true);
        Check(c.Frames() == 8, "under the floor of the phase it is in");
        silences++;
        at += 400 * kMs;
        c.Underruns(silences, at);
        Check(c.Heard() == 2 * kRaiseFrames && c.Frames() == 8, "more silence adds to its share, not past the floor");
    }

    void TheFloorChangesNoRulesOfTheSpells()
    {
        // The same lateness with and without a floor: what the spells ask is what
        // they ask.
        Cushion with(20), without(20);
        with.Hold(10, true);
        int64_t a = OnTime(with, 0, 5), b = OnTime(without, 0, 5);
        a = Spell(with, a, 9);
        b = Spell(without, b, 9);
        Check(with.Spelled() == without.Spelled(), "the spells' share does not depend on the floor");
        a = OnTime(with, a + 300 * kMs, 1);
        b = OnTime(without, b + 300 * kMs, 1);
        a = Spell(with, a, 4);
        b = Spell(without, b, 4);
        a = OnTime(with, a + 300 * kMs, 1);
        b = OnTime(without, b + 300 * kMs, 1);
        a = Spell(with, a, 12);
        b = Spell(without, b, 12);
        Check(with.Spelled() == without.Spelled() && without.Frames() == 4 && with.Frames() == 10,
              "the third spell is the same, and the floor is under or over it");
    }
}

int main()
{
    NothingWhileOnTime();
    TheThirdSpellAsBefore();
    SilenceAddsThreeFramesAtATime();
    SilenceInTheFirstSecondsIsTheStart();
    AReopenedStreamStartsAgain();
    ItIsGivenBackSlowly();
    ItHasALimit();
    TheSwitchesLimitIsItsOwn();
    TheLargerOfTheTwoCounts();
    TheSinkFillsFasterWhenFarBehind();
    TheSinkDrainsFasterWhenFarAhead();
    AFloorHoldsWhileTheMixerIsOnTime();
    AFloorIsOnlyAFloor();
    SilenceCountsOnlyWhereAsked();
    TheFloorChangesNoRulesOfTheSpells();
    if (g_failures) { std::printf("%d failure(s)\n", g_failures); return 1; }
    std::printf("audio cushion: ok\n");
    return 0;
}
