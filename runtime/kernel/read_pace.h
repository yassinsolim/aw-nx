#pragma once
// The title's reads of its streamed files, counted, and the image packs' re-reads
// paced the way a disc would have paced them.
//
// What it is for (docs/switches.md, MW2_READ_PACE). Advanced Warfare streams its
// textures from imagefile<n>.pak into a pool that is full in play, so it
// evicts images and reads them back. On the 360 the disc bounded that loop: the
// installed game read at most what the hard disk gave, a few MB a second for
// scattered reads. Here a read returns as fast as the card does, and the loop
// runs as fast as the processor lets it: on one map of the console's (4
// December 2026) the pool moved 85,005 blocks in 292 s and the renderer read
// 34 new textures a second, with the Database thread's top three functions the
// pool's allocator search, the fastfile decoder and a memmove.
//
// Black Ops II's port for the Switch (AlvaroEPena/bo2-360-nx, GPL-3.0,
// sdk/src/filesystem/devices/host_path_file.cpp, "switch_io_ipak_mb_s", and
// app/src/bo2zm_autoexec.cpp) holds its .ipak reads to a rate -- 32 MB a second
// in menus and loads, 4 in a match, where the game read 6.4 -- and got 4.3 % more
// frames from it in an A/B on the console. This is that design, written again
// for this title's read path, with two differences: what it holds back is the
// re-reads of the image packs (a range of a file already read since the level
// began), so first reads and a level's load go at the card's speed whatever the
// clock says; and it waits no longer than a second for one read.
//
// Counting comes first and is always on: every read is tallied by the kind of file
// it is of (the image packs, the other packs, the fastfiles, the movies, the
// rest) and by the thread that made it, with how much of it was read before
// within the run, and the log says so every ten seconds (`io:` lines) and at
// the end. That is the answer to whether the streaming is bound by the reads or
// by the pool's own work: the reads' share of the Database thread's time, and
// how much of what it reads it has read before.
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace readpace
{
    // What a file is to the counts, by its name: imagefile<n>.pak (and *.ipak)
    // hold textures' larger levels; the other .pak and .pakm files sounds and
    // the like; .ff the zones the Database thread decodes; .bik the movies.
    enum class Kind : uint8_t { kImage, kPack, kZone, kMovie, kOther };
    inline constexpr size_t kKinds = 5;
    const char* Name(Kind kind);
    Kind KindOf(std::string_view fileName);

    // The ranges of one file read so far: disjoint spans of bytes, in order,
    // those that touch made one.
    class Ranges
    {
    public:
        // How many bytes of [at, at + length) lie in ranges already taken in.
        uint64_t Overlap(uint64_t at, uint64_t length) const;
        // Takes [at, at + length) in. `spans` is how many spans the owner holds in
        // all of its ranges, which this keeps; false, and nothing taken in, when
        // the range would be a new span and `most` are held.
        bool Add(uint64_t at, uint64_t length, size_t& spans, size_t most);
        void Clear(size_t& spans);
        size_t Count() const { return spans_.size(); }

    private:
        struct Span { uint64_t begin, end; };
        std::vector<Span> spans_;
    };

    // What was counted of some reads: one kind of file, by one thread or all.
    struct Counts
    {
        uint64_t reads = 0, bytes = 0;
        uint64_t again = 0;            // of those bytes, the ones read before in the run
        uint64_t readsAgain = 0;       // reads of which every byte had been
        uint64_t sequential = 0;       // reads that began where the one before in that file ended
        uint64_t nanoseconds = 0;      // spent in the reads themselves
        uint64_t slowest = 0;          // the longest of them
        void Add(const Counts& other);
    };

    struct Pacing
    {
        uint64_t waits = 0;            // reads made to wait their turn
        uint64_t nanoseconds = 0;      // and for how long in all
        uint64_t longest = 0;
        uint64_t bytes = 0;            // what those reads were
        void Add(const Pacing& other);
    };

    // Everything counted over some stretch of time.
    struct Window
    {
        Counts kind[kKinds];
        struct Thread
        {
            std::string name;
            Counts kind[kKinds];
        };
        std::vector<Thread> threads;
        Pacing pacing;
        Counts All() const;
        void Add(const Window& other);
    };

    // One file's totals, for the end of the run.
    struct FileTotals
    {
        std::string name;
        Kind kind = Kind::kOther;
        Counts counts;
    };

    // The reads of a run: which files, which ranges of each were read, and the
    // tallies. No clock and no thread in here: the callers give both, which is
    // what lets a test say what a sequence of reads comes to.
    class Book
    {
    public:
        explicit Book(size_t mostSpans = 1u << 17) : most_(mostSpans) {}

        // A file by its key, the same id for the same key; `name` is what the
        // kind is taken from and what the log calls it.
        uint32_t Register(std::string_view name, std::string_view key);
        Kind KindOf(uint32_t file) const;

        // Of [at, at + length) of the file, how many bytes were read since the
        // level began (LevelBegan): what pacing asks before a read.
        uint64_t SeenInLevel(uint32_t file, uint64_t at, uint64_t length) const;

        // A read made: `got` bytes at `at`, in `nanoseconds`, by the thread
        // called `thread` (null for one nobody named). Returns how many of the
        // bytes had been read before in the run.
        uint64_t Note(uint32_t file, uint64_t at, uint64_t got, uint64_t nanoseconds, const char* thread);
        // A read made to wait before it was made.
        void NotePaced(uint64_t bytes, uint64_t waitedNanoseconds);

        // A level's loading has begun: its reads are new again, to pacing. The
        // run's own account of what was read before is not touched.
        void LevelBegan();

        // What was counted since the last Take, which starts the next stretch.
        Window Take();
        // Everything since the start, the stretch under way included.
        Window Total() const;
        // The files read most, by bytes.
        std::vector<FileTotals> Top(size_t count) const;
        // Spans held, and whether a range was left out for want of room (the
        // run's "read before" is then a lower bound).
        size_t Spans() const { return runSpans_; }
        bool Full() const { return full_; }

    private:
        struct File
        {
            std::string name;
            Kind kind = Kind::kOther;
            Counts counts;
            uint64_t lastEnd = ~0ull;
            Ranges run, level;
        };
        Window::Thread& ThreadFor(const char* name);

        size_t most_;
        std::vector<File> files_;
        std::unordered_map<std::string, uint32_t> ids_;
        size_t runSpans_ = 0, levelSpans_ = 0;
        bool full_ = false;
        Window window_, total_;
        std::unordered_map<const char*, size_t> threadAt_;
    };

    // The disc: one clock that every paced read takes its turn on. A read
    // begins when the bytes asked for before it have had their time at the
    // rate, and takes its own share after; a read that finds the disc idle
    // begins at once.
    class Pace
    {
    public:
        // Asked at `now` (nanoseconds on any clock) for `bytes` at `rate` bytes
        // a second: when the read may begin, never more than `longest` after
        // `now`.
        uint64_t Reserve(uint64_t now, uint64_t bytes, double rate, uint64_t longest);

    private:
        uint64_t next_ = 0;
    };

    // MW2_READ_PACE and its two companions.
    struct Settings
    {
        double megabytes = 0;          // MW2_READ_PACE: MB a second; 0 is off
        uint32_t turnFrames = 0;       // MW2_READ_PACE_TURN: paced and not paced in turn, every so many of the title's frames
        double afterSeconds = 45;      // MW2_READ_PACE_AFTER: the level's load is over this long after it was asked for
        double Rate() const { return megabytes * 1048576.0; }
    };
    // Whether a turn of the A/B is a paced one.
    bool TurnPaced(uint32_t turnFrames, uint64_t frames);
    // Pacing may be on: on, a level asked for `secondsSinceLevel` ago (negative:
    // none yet) and so far through its load, and a paced turn.
    bool Eligible(const Settings& settings, double secondsSinceLevel, uint64_t frames);
    // Whether a read waits its turn: an image pack's, while pacing may be on,
    // of which at least half was read before in this level.
    bool Waits(const Settings& settings, Kind kind, double secondsSinceLevel, uint64_t frames,
               uint64_t length, uint64_t seenInLevel);

    // The lines of the log for a stretch of `seconds`: what was read, by kind
    // and by thread, and how pacing held it. `heading` names the stretch.
    std::vector<std::string> Describe(const Window& window, double seconds, const char* heading, bool pacingOn);
    std::vector<std::string> DescribeFiles(const std::vector<FileTotals>& files);

    // ---- the title's side, from kernel/files.cpp -------------------------

    struct File
    {
        uint32_t id = 0;
        Kind kind = Kind::kOther;
        bool counted = false;      // a file the reads of which are counted
    };
    // A file opened for reading: `name` is its own name, `key` tells it from every
    // other file (the same pack opened twice has the one key).
    File Register(std::string_view name, std::string_view key);
    // The title has asked for a level's loading screen (NoteLevel).
    void LevelLoading();
    // About to read `length` bytes at `at` of the file: waits when it is to.
    void Before(const File& file, uint64_t at, uint64_t length);
    // The read was made.
    void After(const File& file, uint64_t at, uint64_t got, uint64_t nanoseconds, const char* thread);
    // The end of the run: the totals, and the files read most.
    void Report();

    // The title's frames, by which MW2_READ_PACE_TURN counts (gpu::FrameCount);
    // and where a turn's change is told (report::Variant, so each second's line
    // says which arm it was).
    void UseFrameClock(uint64_t (*frames)());
    void UseArmNote(void (*arm)(bool paced));
    // For a test: the settings in place of the environment's, the account
    // started again, and what it holds.
    void Configure(const Settings& settings);
    Window Totals();
}
