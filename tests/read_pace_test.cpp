// What the title's reads come to, and the image packs' re-reads paced (runtime/kernel/read_pace.h): the
// rules alone, on a PC, with reads made up here.
//
//   * A file is of a kind by its name: imagefile<n>.pak and *.ipak are the image packs, the other .pak
//     and .pakm files the packs, .ff the zones, .bik* the movies.
//   * The ranges of a file already read are disjoint spans, those that touch made one, and how many
//     bytes of a range lie in them is what the share "read before" is made of -- checked against a bit
//     for every byte over thousands of random reads.
//   * A sequence of reads comes to the reads, bytes, bytes read before, reads of which every byte was,
//     reads in sequence and time in the reads of each kind and each thread, in the stretch since the
//     last Take and in all; a new level makes its reads new to pacing and not to the run's account.
//   * The disc takes its reads in turn at the rate: the first of an idle disc at once, the next after the
//     bytes before it have had their time, none more than the longest wait after its asking.
//   * A read waits its turn only if it is an image pack's, pacing is on, the level was asked for long
//     enough ago, the turn is a paced one and half of what it asks was read before in this level.
//   * Through the title's calls (Before and After), a re-read is held to the rate and a first read,
//     one inside the level's load and one in an unpaced turn go through; each turn's change is told.
//   * The lines the log gets say the figures that were counted.
#include "kernel/read_pace.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace
{
    using namespace readpace;
    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::printf("FAILED: %s\n", what.c_str());
    }

    constexpr uint64_t kMB = 1u << 20;

    bool Contains(const std::vector<std::string>& lines, const std::string& part)
    {
        for (const std::string& line : lines)
            if (line.find(part) != std::string::npos) return true;
        return false;
    }

    void Kinds()
    {
        Check(KindOf("imagefile12.pak") == Kind::kImage, "imagefile12.pak is an image pack");
        Check(KindOf("ImageFile3.PAK") == Kind::kImage, "whatever the case");
        Check(KindOf("D:\\zone\\imagefile9.pak") == Kind::kImage, "and with a folder before it");
        Check(KindOf("english/imagefile1.pak") == Kind::kImage, "either separator");
        Check(KindOf("base.ipak") == Kind::kImage, "an .ipak is one too");
        Check(KindOf("imagefile1.pakm") == Kind::kPack, "an imagefile's .pakm is a pack, not an image pack");
        Check(KindOf("soundfile1.pak") == Kind::kPack, "soundfile1.pak is a pack");
        Check(KindOf("packfile2.pak") == Kind::kPack, "packfile2.pak is a pack");
        Check(KindOf("mp_refraction.ff") == Kind::kZone, "a .ff is a zone");
        Check(KindOf("patch_common_mp.FF") == Kind::kZone, "in either case");
        Check(KindOf("intro.bik") == Kind::kMovie && KindOf("intro.bikbe") == Kind::kMovie, ".bik and .bikbe are movies");
        Check(KindOf("savegame.svg") == Kind::kOther && KindOf("") == Kind::kOther && KindOf("pak") == Kind::kOther,
              "the rest is other, a name with no extension included");
        Check(KindOf("imagefile1.ff") == Kind::kZone, "the extension decides, not the prefix alone");
    }

    // A bit for every byte of a small file: the reference for the ranges.
    struct Bits
    {
        std::vector<bool> read = std::vector<bool>(4000, false);
        uint64_t Overlap(uint64_t at, uint64_t length) const
        {
            uint64_t n = 0;
            for (uint64_t i = at; i < at + length && i < read.size(); i++) n += read[i];
            return n;
        }
        void Add(uint64_t at, uint64_t length)
        {
            for (uint64_t i = at; i < at + length && i < read.size(); i++) read[i] = true;
        }
    };

    void RangesRules()
    {
        {
            Ranges r;
            size_t spans = 0;
            Check(r.Overlap(0, 100) == 0 && r.Count() == 0, "nothing is read before the first read");
            Check(r.Add(100, 100, spans, 8) && spans == 1 && r.Overlap(100, 100) == 100, "a range is taken in");
            Check(r.Overlap(0, 100) == 0 && r.Overlap(200, 50) == 0, "and its neighbours are not in it");
            Check(r.Overlap(50, 100) == 50 && r.Overlap(150, 100) == 50, "a range across its edge is half in");
            Check(r.Overlap(0, 1000) == 100, "a range around it has all of it");
            r.Add(200, 50, spans, 8);
            Check(spans == 1 && r.Count() == 1 && r.Overlap(100, 150) == 150, "a range that abuts it makes one span");
            r.Add(400, 10, spans, 8);
            Check(spans == 2, "one that does not is another");
            r.Add(240, 170, spans, 8);
            Check(spans == 1 && r.Overlap(0, 1000) == 310, "a range that bridges two takes both into one");
            r.Add(150, 20, spans, 8);
            Check(spans == 1 && r.Overlap(0, 1000) == 310, "a range inside changes nothing");
            r.Add(0, 0, spans, 8);
            Check(spans == 1, "and an empty one neither");
            r.Clear(spans);
            Check(spans == 0 && r.Overlap(0, 1000) == 0, "Clear gives the spans back");
        }
        {
            Ranges r;
            size_t spans = 0;
            for (uint64_t i = 0; i < 4; i++) Check(r.Add(i * 100, 10, spans, 4), "four spans fit in four");
            Check(!r.Add(900, 10, spans, 4) && spans == 4 && r.Overlap(900, 10) == 0, "a fifth is refused and left out");
            Check(r.Add(10, 90, spans, 4) && spans == 3, "but one that merges needs no room, and gives some");
            Check(r.Add(900, 10, spans, 4) && spans == 4, "which the next one takes");
            Ranges last;
            size_t more = 0;
            last.Add(~0ull - 5, 100, more, 8);
            Check(more == 1 && last.Overlap(~0ull - 5, 100) == 5, "a range past the end of the numbers stops there and does not wrap");
        }
        // Against a bit a byte, in a thousand random sequences.
        std::mt19937 random(7);
        bool same = true;
        size_t worst = 0;
        for (int round = 0; round < 1000 && same; round++)
        {
            Ranges r;
            Bits bits;
            size_t spans = 0;
            for (int step = 0; step < 40 && same; step++)
            {
                const uint64_t at = random() % 2900, length = random() % 120;
                if (r.Overlap(at, length) != bits.Overlap(at, length)) same = false;
                r.Add(at, length, spans, 1000);
                bits.Add(at, length);
                if (spans != r.Count()) same = false;
                worst = std::max(worst, r.Count());
            }
            for (int look = 0; look < 20 && same; look++)
            {
                const uint64_t at = random() % 3000, length = random() % 200;
                if (r.Overlap(at, length) != bits.Overlap(at, length)) same = false;
            }
        }
        Check(same, "a thousand random sequences of reads: the share read before is the same as a bit a byte says");
        Check(worst > 5, "and they were not trivial");
    }

    void BookCounts()
    {
        Book book;
        const uint32_t image3 = book.Register("imagefile3.pak", "d:\\imagefile3.pak");
        const uint32_t image4 = book.Register("imagefile4.pak", "d:\\imagefile4.pak");
        const uint32_t zone = book.Register("mp_x.ff", "d:\\mp_x.ff");
        Check(book.Register("imagefile3.pak", "d:\\imagefile3.pak") == image3 && image3 != image4,
              "the same key is the same file, another key another");
        Check(book.KindOf(image3) == Kind::kImage && book.KindOf(zone) == Kind::kZone, "its kind comes from its name");
        const char* database = "guest thread 13 (routine 82440848)";
        const char* mainThread = "main thread";

        Check(book.Note(image3, 0, 1000, 2'000'000, database) == 0, "a first read has nothing read before");
        Check(book.Note(image3, 1000, 1000, 1'000'000, database) == 0, "nor the next, which is in sequence");
        Check(book.Note(image3, 0, 1000, 3'000'000, database) == 1000, "the first range again is all read before");
        Check(book.Note(image3, 500, 1000, 1'000'000, mainThread) == 1000, "so is one inside what was read");
        Check(book.Note(image3, 1800, 400, 1'000'000, database) == 200, "a range past the end is partly");
        Check(book.Note(image3, 4000, 0, 0, database) == 0, "a read of nothing (the end of the file) reads nothing before");
        Check(book.Note(image4, 0, 500, 500'000, database) == 0, "another file has its own ranges");
        Check(book.Note(zone, 0, 4096, 4'000'000, mainThread) == 0 && book.Note(zone, 4096, 4096, 1'000'000, mainThread) == 0,
              "a zone read through");

        Window window = book.Take();
        const Counts& image = window.kind[size_t(Kind::kImage)];
        Check(image.reads == 7 && image.bytes == 1000 + 1000 + 1000 + 1000 + 400 + 0 + 500, "the image packs' reads and bytes");
        Check(image.again == 1000 + 1000 + 200, "bytes read before: 2,200 of the 4,900");
        Check(image.readsAgain == 2, "reads of which every byte was: two");
        Check(image.sequential == 1, "reads that began where the last of that file ended: the second");
        Check(image.nanoseconds == 8'500'000 && image.slowest == 3'000'000, "time in the reads, and the slowest");
        const Counts& zones = window.kind[size_t(Kind::kZone)];
        Check(zones.reads == 2 && zones.bytes == 8192 && zones.again == 0 && zones.sequential == 1, "the zone's");
        Check(window.All().reads == 9, "all of them: nine reads");
        Check(window.threads.size() == 2, "two threads read");
        const Window::Thread* d = nullptr;
        const Window::Thread* m = nullptr;
        for (const Window::Thread& t : window.threads) (t.name == database ? d : m) = &t;
        Check(d && m && d->kind[size_t(Kind::kImage)].reads == 6 && m->kind[size_t(Kind::kImage)].reads == 1 &&
                  m->kind[size_t(Kind::kZone)].reads == 2,
              "and each has its own reads");

        // The next stretch starts again; the total has both.
        Check(book.Take().All().reads == 0, "nothing happened since the last Take");
        book.Note(image3, 0, 1000, 1'000'000, database);
        Window second = book.Take();
        Check(second.All().reads == 1 && second.kind[size_t(Kind::kImage)].again == 1000, "the next stretch's own");
        Window total = book.Total();
        Check(total.All().reads == 10 && total.kind[size_t(Kind::kImage)].again == 3200, "the total has every stretch");
        Check(total.threads.size() == 2, "and a thread once");

        // The files read most.
        const auto top = book.Top(2);
        Check(top.size() == 2 && top[0].name == "mp_x.ff" && top[1].name == "imagefile3.pak",
              "the files read most, by bytes");
    }

    void LevelsAndFull()
    {
        Book book;
        const uint32_t file = book.Register("imagefile1.pak", "a");
        book.Note(file, 0, 1000, 1, "t");
        Check(book.SeenInLevel(file, 0, 1000) == 1000, "what was read is read in this level");
        book.LevelBegan();
        Check(book.SeenInLevel(file, 0, 1000) == 0, "a new level has read nothing");
        Check(book.Note(file, 0, 1000, 1, "t") == 1000, "but the run's account remembers: the same range is read before");
        Check(book.SeenInLevel(file, 0, 1000) == 1000, "and the level has it now");

        Book small(3);
        const uint32_t f = small.Register("imagefile1.pak", "a");
        small.Note(f, 0, 10, 1, "t");
        small.Note(f, 100, 10, 1, "t");
        small.Note(f, 200, 10, 1, "t");
        Check(!small.Full() && small.Spans() == 3, "three spans in a table of three");
        small.Note(f, 300, 10, 1, "t");
        Check(small.Full(), "a fourth leaves the table full");
        Check(small.Note(f, 300, 10, 1, "t") == 0, "and what could not be kept is not read before");
        Check(small.Note(f, 0, 10, 1, "t") == 10, "while what was kept still is");
    }

    void PaceRules()
    {
        Pace pace;
        const double rate = 1000.0;   // bytes a second: a read of 500 bytes takes half a second
        const uint64_t s = 1'000'000'000ull;
        Check(pace.Reserve(10 * s, 500, rate, 100 * s) == 10 * s, "an idle disc takes the first read at once");
        Check(pace.Reserve(10 * s, 500, rate, 100 * s) == 10 * s + s / 2, "the next waits for the bytes before it");
        Check(pace.Reserve(10 * s, 500, rate, 100 * s) == 11 * s, "and the one after for both");
        Check(pace.Reserve(20 * s, 500, rate, 100 * s) == 20 * s, "after an idle spell the disc is idle again");
        Pace capped;
        capped.Reserve(0, 1000000, rate, s);
        Check(capped.Reserve(0, 1000000, rate, s) == s, "no read waits longer than the longest, however much is ahead of it");
        Check(capped.Reserve(0, 10, rate, s) == s, "so it does not stack up past it either");
        Check(Pace().Reserve(5, 100, 0.0, s) == 5, "a rate of nothing paces nothing");
    }

    void Rules()
    {
        Settings off;
        Settings on;
        on.megabytes = 4;
        on.afterSeconds = 45;
        Check(!Eligible(off, 100, 0), "with no rate nothing is paced");
        Check(!Eligible(on, -1, 0), "with no level asked for yet nothing is paced");
        Check(!Eligible(on, 10, 0), "ten seconds into a level's load nothing is");
        Check(!Eligible(on, 44.9, 0), "nor at 44.9");
        Check(Eligible(on, 45, 0) && Eligible(on, 600, 12345), "from 45 s on it may be");
        Settings turn = on;
        turn.turnFrames = 600;
        Check(TurnPaced(0, 99999) && TurnPaced(600, 0) && TurnPaced(600, 599) && !TurnPaced(600, 600) &&
                  !TurnPaced(600, 1199) && TurnPaced(600, 1200),
              "a turn is paced for its first 600 frames, not for the next, and so on");
        Check(Eligible(turn, 100, 100) && !Eligible(turn, 100, 700) && Eligible(turn, 100, 1300), "so pacing comes and goes with it");
        Check(Waits(on, Kind::kImage, 100, 0, 1000, 1000), "an image read of what was read before waits");
        Check(Waits(on, Kind::kImage, 100, 0, 1000, 500), "also when half of it was");
        Check(!Waits(on, Kind::kImage, 100, 0, 1000, 499), "not when less than half was");
        Check(!Waits(on, Kind::kZone, 100, 0, 1000, 1000) && !Waits(on, Kind::kPack, 100, 0, 1000, 1000) &&
                  !Waits(on, Kind::kMovie, 100, 0, 1000, 1000) && !Waits(on, Kind::kOther, 100, 0, 1000, 1000),
              "nothing but an image pack does");
        Check(!Waits(on, Kind::kImage, 100, 0, 0, 0), "a read of nothing does not");
        Check(!Waits(on, Kind::kImage, 10, 0, 1000, 1000), "nor one in the load");
    }

    void Lines()
    {
        Book book;
        const uint32_t image = book.Register("imagefile3.pak", "a");
        const uint32_t zone = book.Register("mp_x.ff", "b");
        for (int i = 0; i < 10; i++) book.Note(image, 0, 100 * kMB / 100, 10'000'000, "guest thread 13 (routine 82440848)");
        book.Note(zone, 0, 5 * kMB, 50'000'000, "main thread");
        book.NotePaced(kMB, 20'000'000);
        const Window window = book.Take();
        const auto lines = Describe(window, 10.0, "", true);
        Check(lines.size() == 3, "an interval says three lines: the kinds, the threads and the pace");
        Check(Contains(lines, "io: 10.0 s: 11 reads, 15.0 MB, 9.0 MB of it read before (60 %)"), "the heading's figures");
        Check(Contains(lines, "image packs: 10 reads, 10.0 MB, 9.0 MB before (90 %), 100 ms in the reads (100.0 MB a second while reading)"),
              "the image packs' figures and the rate while reading");
        Check(Contains(lines, "fastfiles: 1 reads, 5.0 MB, 0.0 MB before (0 %), 50 ms in the reads (100.0 MB a second while reading)"),
              "the zone's");
        Check(Contains(lines, "by thread: guest thread 13: 10 reads, 10.0 MB, 100 ms in the reads (1 % of the time)"),
              "the busiest thread first, its routine left out");
        Check(Contains(lines, "main thread: 1 reads, 5.0 MB"), "the other after it");
        Check(Contains(lines, "read pace: 1 image re-reads of 1.0 MB held to the rate, delayed 20 ms in all"), "and the pace's");
        Check(Describe(Window{}, 10.0, "", true).empty(), "a stretch with no reads says nothing, not even a pace line");
        const auto files = DescribeFiles(book.Top(8));
        Check(files.size() == 1 && files[0].find("imagefile3.pak: 10 reads, 10.0 MB (90 % before)") != std::string::npos,
              "the files read most");
    }

    std::atomic<uint64_t> g_frames{ 0 };
    int g_flips = 0;
    bool g_lastArm = false;

    uint64_t Frames() { return g_frames.load(); }
    void ArmChanged(bool paced)
    {
        g_flips++;
        g_lastArm = paced;
    }

    // The title's side: Register, LevelLoading, Before and After, with real time.
    void Through()
    {
        using Clock = std::chrono::steady_clock;
        UseFrameClock(&Frames);
        UseArmNote(&ArmChanged);

        // 10 MB a second: a read of 256 KB is 25 ms of the disc.
        Settings on;
        on.megabytes = 10;
        on.afterSeconds = 0;
        Configure(on);
        const File image = Register("imagefile5.pak", "d:\\imagefile5.pak");
        const File zone = Register("mp_y.ff", "d:\\mp_y.ff");
        Check(image.kind == Kind::kImage && image.counted && zone.kind == Kind::kZone, "files are registered by their kind");
        const uint64_t length = 256 * 1024;
        auto read = [&](const File& file, uint64_t at, uint64_t bytes, const char* thread) {
            const auto began = Clock::now();
            Before(file, at, bytes);
            const double waited = std::chrono::duration<double, std::milli>(Clock::now() - began).count();
            After(file, at, bytes, 1000, thread);
            return waited;
        };

        Check(read(image, 0, length, "t") < 10, "with no level asked for, a first read does not wait");
        Check(read(image, 0, length, "t") < 10, "nor does a re-read: nothing is paced before a level's load");
        LevelLoading();
        Check(read(image, 0, length, "t") < 10, "a read in a new level of what the run read before is new to pacing");
        Check(read(image, 0, length, "t") < 10, "the first re-read finds the disc idle");
        const double second = read(image, 0, length, "t");
        const double third = read(image, 0, length, "t");
        Check(second >= 20 && second < 200, "the second waits for the first's share (25 ms): " + std::to_string(second));
        Check(third >= 20 && third < 200, "the third for the second's, which it follows (25 ms more): " + std::to_string(third));
        Check(read(image, 100 * length, length, "t") < 10, "a first read of a range goes through while the disc is busy");
        Check(read(zone, 0, length, "t") < 10 && read(zone, 0, length, "t") < 10, "so does everything that is not an image pack");
        const Window totals = Totals();
        Check(totals.pacing.waits == 3 && totals.pacing.bytes == 3 * length, "three reads were held to the rate");
        Check(totals.pacing.nanoseconds >= 45'000'000ull && totals.pacing.nanoseconds < 200'000'000ull,
              "for 50 ms in all, or so: " + std::to_string(totals.pacing.nanoseconds));
        Check(g_flips >= 1 && g_lastArm, "pacing came on, and was told");

        // The load: a level asked for 45 s ago is the first rule.
        Settings late = on;
        late.afterSeconds = 3600;
        Configure(late);
        const File again = Register("imagefile6.pak", "d:\\imagefile6.pak");
        LevelLoading();
        read(again, 0, length, "t");
        double most = 0;
        for (int i = 0; i < 4; i++) most = std::max(most, read(again, 0, length, "t"));
        Check(most < 10, "within the load's first hour no re-read waits");
        Check(Totals().pacing.waits == 0, "none is counted as held either");

        // The turn: paced for 100 frames, then not.
        Settings turn = on;
        turn.turnFrames = 100;
        Configure(turn);
        g_flips = 0;
        const File swapped = Register("imagefile7.pak", "d:\\imagefile7.pak");
        LevelLoading();
        read(swapped, 0, length, "t");
        g_frames = 0;
        read(swapped, 0, length, "t");
        Check(g_flips >= 1 && g_lastArm, "the first turn is a paced one and says so");
        const int flips = g_flips;
        g_frames = 100;
        double unpaced = 0;
        for (int i = 0; i < 4; i++) unpaced = std::max(unpaced, read(swapped, 0, length, "t"));
        Check(unpaced < 10 && g_flips == flips + 1 && !g_lastArm, "the next turn is not paced and says so once: " + std::to_string(unpaced));
        g_frames = 200;
        read(swapped, 0, length, "t");
        Check(g_flips == flips + 2 && g_lastArm, "and the third is paced again");
    }

    // Many threads reading at once: the figures add up and nothing is lost.
    void Threads()
    {
        Settings off;
        Configure(off);
        const File image = Register("imagefile9.pak", "d:\\imagefile9.pak");
        std::vector<std::thread> threads;
        const int each = 2000;
        for (int t = 0; t < 4; t++)
            threads.emplace_back([&, t] {
                static const char* names[] = { "a", "b", "c", "d" };
                for (int i = 0; i < each; i++)
                {
                    Before(image, uint64_t(i % 50) * 4096, 4096);
                    After(image, uint64_t(i % 50) * 4096, 4096, 100, names[t]);
                }
            });
        for (std::thread& thread : threads) thread.join();
        const Window total = Totals();
        Check(total.All().reads == 4 * each && total.All().bytes == uint64_t(4 * each) * 4096, "four threads' reads all counted");
        Check(total.threads.size() == 4, "by four threads");
        // Fifty distinct blocks, however the threads interleave: all but 50 of the 8,000 reads were of
        // something read before, and every block was read once first.
        Check(total.All().again == uint64_t(4 * each - 50) * 4096,
              "and what was read before is all of it but the first read of each of the fifty blocks");
    }
}

int main()
{
    Kinds();
    RangesRules();
    BookCounts();
    LevelsAndFull();
    PaceRules();
    Rules();
    Lines();
    Through();
    Threads();
    std::printf("read pace: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
