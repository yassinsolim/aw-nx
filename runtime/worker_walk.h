#pragma once
// Worker2's walk of the engine's job queues, made natively (worker_walk.cpp has the hooks and the three
// executables' addresses; tests/worker_walk_test.cpp holds this file to the title's own).
//
// WHAT THE TITLE DOES. Advanced Warfare's job system is 35 command types (37 in the campaign), each a queue
// head of 128 bytes with a count of the commands waiting (`count`). One word, the HINT, names the lowest type
// that may have a command (`kNone`, 0x7FFFFFFF, for none): whoever pushes a command of type t lowers it to t
// (sub_8227D608, which also sets the wake event when a worker is idle), and a worker that has run the commands
// of a type it found the hint on sets it back to none. Three workers wait on one event for 1 ms at a time and
// walk the queues when it returns: Worker0 and Worker1 take every type (sub_8227E778), Worker2 only the types
// of a table of bytes, in all three executables 5 and 19 (sub_8227E5A0, sub_8227EC70 round it). A walk is
//
//     pass:   the preferred type (a word the thread that waits for a type sets), if this worker takes it and it
//             has commands: run them all, clear the hint if it is the preferred type's, and begin again;
//             else start at the hint (0 where it is none) and for each type from there up that this worker
//             takes: run its commands (Run: sub_8227E080 takes one; begin again if the hint fell below the
//             type), then clear the hint if it is that type's -- one interlocked compare-and-swap, which where
//             the hint is another's is a store of the same value back;
//             at the end, if the walk began from a hint above 0: begin again, at once;
//             else clear the wake event, once, and make one more pass; return.
//
// What costs, by the console's profile (pq1, Ascend, title update 17): 19.6% of Worker2's 14,965 samples in
// sub_8227E5A0 itself, against 0.9% for Worker0's walk of the same shape. The walks are not what is long: a
// pass over Worker2's two types is about 40 loads. The difference is the line "at the end, if the walk began
// from a hint above 0, begin again, at once": a hint that names a type Worker2 does not take (a push of any
// other type: nearly every push) is one only another worker can clear, so Worker2 goes round the walk, finding
// nothing, until Worker0, Worker1 or a helper has run that type's commands -- a spin of the length of those
// commands, on every wake that finds the hint so, taking a core from the threads with work, on a console where
// a match waits for a core. The store back of the same value costs besides, a write to the hint's line from
// every thread.
//
// WHAT THIS DOES INSTEAD. Walk below is the same walk with two changes, and only these:
//   * A hint is cleared with a read first and the compare-and-swap only where it is the type's (ClearHint): the
//     store of the same value back is no store in any order of the PowerPC's, and the others' writes to the
//     hint are the ones that matter. The types it takes are read from the table once a call, so a pass looks at
//     two types, not 35.
//   * The "begin again, at once" is a Poll: the title's own (Spin), the same with the thread yielding between
//     the looks (Yield), with a short sleep (Sleep), or none (Return). The three that are not the title's own
//     stop after kPollBudget looks and go on as Return does. Where the hint is above 0 and nothing is for this
//     worker, the title's own would not go on to clear the wake event until the hint is resolved by another;
//     Yield and Sleep keep that, so Worker0 and Worker1 find the event set as they do; Return clears it at
//     once, as a worker does that finds the hint none.
// What it keeps: the commands run are the ones Run takes, in the order the walk visits the types; none is run
// twice or skipped (Run is the title's, every claim of a command is its own); only types the table gives are
// run; the hint is changed by this worker only to none and only by a compare-and-swap from the type it had
// run or found; the wake event is cleared once a call, before the last pass, so a push that raced the clear
// is seen by that pass. Worker2 may now return to its wait while a command of another type is pending, as it
// does in the title's own the moment the hint is none; the wait is 1 ms and every push of a type it takes sets
// the event if it is idle, so a command of its types waits no longer than the wake.
//
// Reference below is the title's walk, instruction for instruction, for the tests and for `verify`.
#include <cstdint>
#include <cstring>

namespace worker_walk
{
    constexpr int32_t kNone = 0x7FFFFFFF;
    constexpr int kMostTypes = 40;

    // One executable's queues and the words the walk reads (guest addresses).
    struct Layout
    {
        const char* name;
        uint32_t hint;          // the hint word
        uint32_t counts;        // the first queue's count: a type's is at counts + 128 * type
        uint32_t preferred;     // the preferred type, -1 for none
        uint32_t mask;          // a byte a type, not 0 where Worker2 takes the type
        uint32_t eventCell;     // the cell that holds the wake event's handle, 0 where the clear takes none
        int32_t types;          // 35, 37 in the campaign
    };

    // The three executables', read off the recompiled code (worker_walk.cpp says how they were found). Worker2's
    // table gives it types 5 and 19 in all three.
    inline constexpr Layout kTitleUpdate17{ "title update 17", 0x8495F588u, 0x8495F610u, 0x82826DECu, 0x8282743Cu, 0x83B2E6A0u, 35 };
    inline constexpr Layout kDisc{ "the disc's multiplayer", 0x84734288u, 0x84734310u, 0x82886DECu, 0x82887434u, 0x839DB004u, 35 };
    inline constexpr Layout kCampaign{ "the campaign", 0x84C7F808u, 0x84C7F910u, 0x82825768u, 0x82825804u, 0, 37 };

    // What a walk does where the hint names another's type after a pass that found nothing.
    enum class Poll : uint8_t { Spin, Yield, Sleep, Return };
    // Looks a Yield or a Sleep may make before the walk stops waiting for the hint. How long that is, the
    // scheduler says: a yield that gives the core to a ready thread lasts as long as that thread runs.
    constexpr uint32_t kPollBudget = 64;

    inline const char* Name(Poll poll)
    {
        switch (poll)
        {
        case Poll::Spin: return "spin";
        case Poll::Yield: return "yield";
        case Poll::Sleep: return "sleep";
        default: return "return";
        }
    }
    // False for a word that is none of the four; no word is Yield.
    inline bool ParsePoll(const char* text, Poll& poll)
    {
        poll = Poll::Yield;
        if (!text || !*text) return true;
        const struct { const char* word; Poll poll; } words[] = {
            { "spin", Poll::Spin }, { "yield", Poll::Yield }, { "sleep", Poll::Sleep }, { "return", Poll::Return } };
        for (const auto& w : words)
            if (std::strcmp(text, w.word) == 0)
            {
                poll = w.poll;
                return true;
            }
        return false;
    }

    // A walk is written against these (the guest's, a test's, or a recorder's):
    //   int32_t Preferred();        the preferred type's word
    //   int32_t Hint();             the hint's
    //   bool    Takes(int type);    the table's byte for the type is not 0
    //   int32_t Count(int type);    the type's count of commands
    //   bool    Run(int type);      sub_8227E080(type, 0): true if it ran a command
    //   void    ClearHint(int t);   hint: t -> none if it is t, by compare-and-swap, with no write otherwise
    //   void    ClearHintCas(int t);the title's: the compare-and-swap, and a store of the same value back if not
    //   void    ClearEvent();       the wake event cleared
    //   void    Pause(Poll);        a yield or a short sleep
    //   bool    Stop();             a walk that may spin is asked, at each look again, whether it is to end
    //                               there (a test's or a dry run's; false for the title)

    // The title's walk (sub_8227E5A0 of title update 17; sub_8227DAA8 and sub_825E1200 are the same), in its
    // own order. The labels are the instructions' addresses in title update 17.
    template <class E>
    uint32_t Reference(E& e, const Layout& layout)
    {
        uint32_t ran = 0;
        bool first = true;                                             // r23: the event is cleared once
        for (;;)
        {
            // 8227E5CC
            const int32_t preferred = e.Preferred();                   // lwz r31,0(preferred); blt
            if (preferred >= 0 && e.Takes(preferred) && e.Count(preferred) > 0)
            {
                if (e.Run(preferred))                                  // 8227E600: bne 8227E6FC
                {
                    ran++;
                    while (e.Run(preferred)) ran++;                    // 8227E6FC
                    e.ClearHintCas(preferred);                         // 8227E714
                    continue;
                }
            }
            // 8227E618
            const int32_t hint = e.Hint();
            const int32_t start = hint != kNone ? hint : 0;            // r28
            bool again = false;
            for (int32_t type = start; type < layout.types; type++)    // 8227E648 .. 8227E6C4
            {
                if (!e.Takes(type)) continue;
                bool ranThis = false;                                  // r26
                if (e.Count(type) > 0)
                {
                    while (e.Run(type))                                // 8227E678
                    {
                        ran++;
                        if (e.Hint() < type)                           // 8227E668: blt 8227E5CC
                        {
                            again = true;
                            break;
                        }
                        ranThis = true;
                    }
                    if (again) break;
                    if (ranThis)                                       // 8227E744
                    {
                        e.ClearHintCas(type);
                        again = true;
                        break;
                    }
                }
                e.ClearHintCas(type);                                  // 8227E694
            }
            if (again) continue;
            // 8227E6DC
            if (start != 0)
            {
                if (e.Stop()) return ran;
                continue;
            }
            if (!first) return ran;                                    // 8227E76C
            e.ClearEvent();
            first = false;
        }
    }

    // The native walk. `poll` is what it does where the title's own would go round at once.
    template <class E>
    uint32_t Walk(E& e, const Layout& layout, Poll poll)
    {
        // The types this worker takes, ascending: read once a call.
        int takes[kMostTypes];
        int count = 0;
        for (int type = 0; type < layout.types && count < kMostTypes; type++)
            if (e.Takes(type)) takes[count++] = type;

        uint32_t ran = 0;
        bool first = true;
        uint32_t budget = kPollBudget;
        for (;;)
        {
            const int32_t preferred = e.Preferred();
            if (preferred >= 0 && preferred < layout.types && e.Takes(preferred) && e.Count(preferred) > 0 &&
                e.Run(preferred))
            {
                ran++;
                while (e.Run(preferred)) ran++;
                e.ClearHint(preferred);
                continue;
            }
            const int32_t hint = e.Hint();
            const int32_t start = hint != kNone ? hint : 0;
            bool again = false;
            for (int i = 0; i < count; i++)
            {
                const int type = takes[i];
                if (type < start) continue;
                if (e.Count(type) > 0)
                {
                    bool ranThis = false;
                    while (e.Run(type))
                    {
                        ran++;
                        if (e.Hint() < type)
                        {
                            again = true;
                            break;
                        }
                        ranThis = true;
                    }
                    if (again) break;
                    if (ranThis)
                    {
                        e.ClearHint(type);
                        again = true;
                        break;
                    }
                }
                e.ClearHint(type);
            }
            if (again) continue;
            if (start != 0 && poll != Poll::Return && budget)
            {
                if (e.Stop()) return ran;
                if (poll != Poll::Spin) budget--;
                if (poll != Poll::Spin) e.Pause(poll);
                continue;
            }
            if (!first) return ran;
            e.ClearEvent();
            first = false;
        }
    }

    // What a walk did to the title's words, written down by a dry run: Run is refused (no command is run), the
    // hint and the event are not touched, everything else is read as it is. Two walks over the same words write
    // the same events down if they decide the same.
    struct Event
    {
        enum Kind : uint8_t { kRun, kClear, kClearEvent, kPause };
        Kind kind;
        int16_t type;
        bool operator==(const Event& o) const { return kind == o.kind && type == o.type; }
        bool operator!=(const Event& o) const { return !(*this == o); }
    };

    template <class Reader>
    class Dry
    {
    public:
        static constexpr int kMost = 128;
        explicit Dry(Reader& reader, int passes = 2) : reader_(reader), passes_(passes) {}
        int32_t Preferred() { return reader_.Preferred(); }
        int32_t Hint() { return reader_.Hint(); }
        bool Takes(int type) { return reader_.Takes(type); }
        int32_t Count(int type) { return reader_.Count(type); }
        bool Run(int type)
        {
            Note(Event::kRun, type);
            return false;
        }
        void ClearHint(int type) { Note(Event::kClear, type); }
        void ClearHintCas(int type) { Note(Event::kClear, type); }
        void ClearEvent() { Note(Event::kClearEvent, -1); }
        void Pause(Poll) { Note(Event::kPause, -1); }
        // A walk that goes round again ends after `passes` of them: with nothing run and nothing cleared,
        // it would go round for ever.
        bool Stop() { return ++rounds_ >= passes_; }

        int Size() const { return count_; }
        bool Overflowed() const { return overflowed_; }
        const Event& At(int i) const { return events_[i]; }
        bool Same(const Dry& other) const
        {
            if (count_ != other.count_ || overflowed_ != other.overflowed_) return false;
            for (int i = 0; i < count_; i++)
                if (events_[i] != other.events_[i]) return false;
            return true;
        }
        // The first difference, for the line that says what differed.
        int FirstDifference(const Dry& other) const
        {
            const int n = count_ < other.count_ ? count_ : other.count_;
            for (int i = 0; i < n; i++)
                if (events_[i] != other.events_[i]) return i;
            return n;
        }

    private:
        void Note(Event::Kind kind, int type)
        {
            if (count_ == kMost)
            {
                overflowed_ = true;
                return;
            }
            events_[count_++] = { kind, int16_t(type) };
        }
        Reader& reader_;
        int passes_;
        int rounds_ = 0;
        Event events_[kMost];
        int count_ = 0;
        bool overflowed_ = false;
    };
}
