// The sound's counters (runtime/audio_stats.h): what a late frame's time was
// (the thread not woken, a wait, the mixer's own work, neither), the dry spells,
// dropped frames and gaps in the mix counted to the phase they happened in, and
// the line that is said once a second, and only when there is something to say.
// The console's log is read by these lines, so what is in them is checked.
//
// It asserts, so ctest passes or fails; the recorder takes its times from its
// caller and has no thread of its own.
#include "audio_stats.h"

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

    bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

    using namespace audio_stats;
    constexpr int64_t kMs = 1'000'000;
    constexpr int64_t kSecond = 1'000'000'000;

    FrameTimes Late(int64_t lateMs, int64_t wokeMs = 0, int64_t cpuMs = -1, int64_t blockedMs = -1)
    {
        FrameTimes t;
        t.lateNs = lateMs * kMs;
        t.wokeNs = wokeMs * kMs;
        t.cpuNs = cpuMs < 0 ? -1 : cpuMs * kMs;
        t.blockedNs = blockedMs < 0 ? -1 : blockedMs * kMs;
        return t;
    }

    Recorder::Hold NoHold() { return Recorder::Hold{}; }

    // A second of `frames` frames, the first `late` of them late, then the tick; the line.
    std::string Second(Recorder& r, int64_t at, Phase phase, int frames, int late, bool& said, int64_t lateMs = 20)
    {
        for (int i = 0; i < frames; i++) r.Frame(phase, i < late ? Late(lateMs, 0, lateMs - 2, 0) : Late(1));
        return r.Tick(at, phase, double(at) / double(kSecond), "", NoHold(), 4, false, said);
    }

    void WhereTheTimeWent()
    {
        Check(CauseOf(Late(3)) == Cause::None, "a frame under a frame late is not late");
        Check(CauseOf(Late(20, 15, 2, 1)) == Cause::Woke, "15 of 20 ms before the thread ran at all: it was not woken");
        Check(CauseOf(Late(20, 0, 2, 15)) == Cause::Waited, "most of it in waits and locks: it waited for another thread");
        Check(CauseOf(Late(20, 0, 18, 1)) == Cause::Computed, "most of it on the processor: the mixer's own work");
        Check(CauseOf(Late(20, 0, 3, 4)) == Cause::Starved, "neither: ready and not running");
        Check(CauseOf(Late(20)) == Cause::Computed, "with nothing counted (a PC), a long callback is computed");
        Check(CauseOf(Late(20, 0, -1, 3)) == Cause::Computed, "and a few waits do not make it waited");
    }

    void AQuietSecondSaysNothing()
    {
        Recorder r;
        bool said = true;
        Second(r, 0, Phase::Menu, 187, 0, said);
        const std::string line = Second(r, kSecond, Phase::Menu, 187, 3, said);
        Check(!said && line.empty(), "three late frames in a second are not worth a line");
        Check(r.Of(Phase::Menu).late == 3 && r.Of(Phase::Menu).frames == 374, "but they are counted");
    }

    void ABadSecondSaysWhatHappened()
    {
        Recorder r;
        bool said = false;
        Second(r, 0, Phase::Menu, 10, 0, said);
        const std::string line = Second(r, kSecond, Phase::Loading, 187, 9, said);
        Check(said, "nine late frames in a second are worth a line");
        Check(Has(line, "loading") && Has(line, "late +9 (9"), "which names the phase and the count");
        Check(Has(line, "computed 9"), "and where the time went");
        Check(Has(line, "worst 20.0 ms"), "and the worst frame");
        Check(Has(line, "cushion 4 frames"), "and what the sink holds");
        const std::string next = Second(r, 2 * kSecond, Phase::Loading, 187, 0, said);
        Check(!said && next.empty(), "and the next quiet second says nothing again");
    }

    void ADrySpellIsAlwaysWorthALine()
    {
        Recorder r;
        bool said = false;
        Second(r, 0, Phase::Boot, 10, 0, said);
        r.Dry(Phase::Boot, 0);
        r.Dry(Phase::Cutscene, 2);
        const std::string line = Second(r, kSecond, Phase::Cutscene, 187, 0, said);
        Check(said && Has(line, "dry +2 (2)") && Has(line, "cutscene"), "dry spells are counted to the phase they were heard in");
        Check(r.Of(Phase::Cutscene).dry == 2 && r.Of(Phase::Boot).dry == 0, "and only that");
        r.Dry(Phase::Cutscene, 2);
        const std::string again = Second(r, 2 * kSecond, Phase::Cutscene, 187, 0, said);
        Check(!said && again.empty(), "a count that did not grow is not another spell");
    }

    void DroppedFramesAreCounted()
    {
        Recorder r;
        bool said = false;
        Second(r, 0, Phase::Play, 10, 0, said);
        r.Submitted(Phase::Play, 29, -1.0f, true);
        const std::string line = Second(r, kSecond, Phase::Play, 187, 0, said);
        Check(said && Has(line, "dropped +1 (1)"), "a dropped frame is worth a line");
    }

    void TheLevelsOfSaying()
    {
        bool said = false;
        Recorder none(0);
        Second(none, 0, Phase::Play, 10, 0, said);
        none.Dry(Phase::Play, 5);
        Second(none, kSecond, Phase::Play, 187, 20, said);
        Check(!said, "level 0 says nothing");
        Check(none.Of(Phase::Play).late == 20 && none.Of(Phase::Play).dry == 5, "and counts all the same");
        Recorder every(2);
        Second(every, 0, Phase::Play, 10, 0, said);
        const std::string line = Second(every, kSecond, Phase::Play, 187, 0, said);
        Check(said && Has(line, "play"), "level 2 says every second");
        Recorder forced;
        Second(forced, 0, Phase::Play, 10, 0, said);
        for (int i = 0; i < 187; i++) forced.Frame(Phase::Play, Late(1));
        const std::string reads = forced.Tick(kSecond, Phase::Play, 1.0, "", NoHold(), 4, true, said);
        Check(said && !reads.empty(), "a second can be forced into a line by what the mixer does not see");
    }

    void AGapIsSilenceBetweenSound()
    {
        Recorder r;
        for (int i = 0; i < 5; i++) r.Submitted(Phase::Cutscene, 5, 0.3f, false);
        for (int i = 0; i < 3; i++) r.Submitted(Phase::Cutscene, 5, 0.0f, false);
        r.Submitted(Phase::Cutscene, 5, 0.3f, false);
        Check(r.Of(Phase::Cutscene).gaps == 1, "three frames of digital silence between sound are a gap");
        for (int i = 0; i < 4; i++) r.Submitted(Phase::Cutscene, 5, 0.3f, false);
        for (int i = 0; i < 60; i++) r.Submitted(Phase::Cutscene, 5, 0.0f, false);
        r.Submitted(Phase::Cutscene, 5, 0.3f, false);
        Check(r.Of(Phase::Cutscene).gaps == 1, "sixty are a pause, not a gap");
    }

    void SilenceBeforeAnySoundIsNoGap()
    {
        Recorder r;
        for (int i = 0; i < 200; i++) r.Submitted(Phase::Boot, 5, 0.0f, false);
        r.Submitted(Phase::Boot, 5, 0.3f, false);
        Check(r.Of(Phase::Boot).gaps == 0, "the silence a boot starts with is not a gap");
        r.Submitted(Phase::Boot, 5, 0.3f, false);
        r.Submitted(Phase::Boot, 5, 0.0f, false);
        r.Submitted(Phase::Boot, 5, 0.3f, false);
        Check(r.Of(Phase::Boot).gaps == 0, "nor is one frame of silence after one of sound: the sound has to have started");
    }

    void TheGapIsInThePhaseItHappenedIn()
    {
        Recorder r;
        for (int i = 0; i < 5; i++) r.Submitted(Phase::Loading, 5, 0.3f, false);
        r.Submitted(Phase::Loading, 5, 0.0f, false);
        r.Submitted(Phase::Cutscene, 5, 0.3f, false);
        Check(r.Of(Phase::Cutscene).gaps == 1 && r.Of(Phase::Loading).gaps == 0, "it is counted where the sound came back");
    }

    void TheSummaryHasTheCounts()
    {
        Recorder r;
        r.Frame(Phase::Cutscene, Late(30, 0, 25, 1));
        r.Frame(Phase::Cutscene, Late(12, 10, 1, 0));
        r.Dry(Phase::Cutscene, 3);
        const std::string text = r.Summary(Phase::Cutscene);
        Check(Has(text, "cutscene") && Has(text, "dry 3") && Has(text, "late 2") && Has(text, "computed 1") &&
                  Has(text, "woke 1") && Has(text, "worst 30.0 ms"),
              "the summary of a phase has its counts: " + text);
    }

    void LeastHeldComesFromTheSecond()
    {
        Recorder r;
        bool said = false;
        Second(r, 0, Phase::Play, 10, 0, said);
        r.Submitted(Phase::Play, 5, 0.3f, false);
        r.Submitted(Phase::Play, 1, 0.3f, false);
        r.Submitted(Phase::Play, 4, 0.3f, false);
        r.Dry(Phase::Play, 1);
        const std::string line = Second(r, kSecond, Phase::Play, 187, 0, said);
        Check(Has(line, "held 21 ms (least 5)"), "the line says what the sink held last and at least: " + line);
    }
}

int main()
{
    WhereTheTimeWent();
    AQuietSecondSaysNothing();
    ABadSecondSaysWhatHappened();
    ADrySpellIsAlwaysWorthALine();
    DroppedFramesAreCounted();
    TheLevelsOfSaying();
    AGapIsSilenceBetweenSound();
    SilenceBeforeAnySoundIsNoGap();
    TheGapIsInThePhaseItHappenedIn();
    TheSummaryHasTheCounts();
    LeastHeldComesFromTheSecond();
    if (g_failures) { std::printf("%d failure(s)\n", g_failures); return 1; }
    std::printf("audio stats: ok\n");
    return 0;
}
