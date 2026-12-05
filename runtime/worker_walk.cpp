// Worker2's walk of the job queues, made natively: MW2_WORKER_WALK=off|verify|on (native_check.h), and
// `walk:` lines. worker_walk.h says what the title's walk is, what costs in it, and what the native one changes;
// tests/worker_walk_test.cpp holds it to the title's own, with real threads.
//
//   MW2_WORKER_WALK=off       (unset) the title's own walk makes every call. It is counted and timed all the
//                             same, and the calls that began with the hint on a type Worker2 does not take --
//                             the ones the title's own goes round on until another worker has run that type --
//                             are told from the rest: how many, and what each took.
//   MW2_WORKER_WALK=verify    the title's own makes every call, and each is held against the native one on
//                             the words as they stand before it: the native walk and the title's walk (worker_
//                             walk.h's Reference, instruction for instruction) are both run dry -- no command
//                             run, nothing cleared -- and write down what each would do; they are to be the
//                             same. And whether the native one would have run a command, against whether the
//                             title's own did: a push or another worker between the two looks makes a few
//                             differ. More than 1 call in 100 deciding differently, over 1,000 calls, is a
//                             MISMATCH.
//   MW2_WORKER_WALK=on        the native walk makes the calls. One in 1,024 is held as in verify, and the
//                             title's own walk is back for the rest of the run at a MISMATCH.
//   MW2_WORKER_WALK_TURN=<frames>   with `on`: the native walk and the title's own take turns every so many of
//                             the title's frames, each timed; the report's seconds say which arm they were
//                             ("walk native", "walk title's own").
//   MW2_WORKER_WALK_POLL=yield|spin|sleep|return   what the native walk does where the title's goes round
//                             at once (worker_walk.h): yield (the default) between looks, the same without
//                             yielding, with a 50 us sleep, or not at all. The three that wait stop after 64
//                             looks.
//
// Nothing else of the job system is touched: the commands are run by the title's own sub_8227E080, and the wake
// event is cleared by its own routine.
#include "worker_walk.h"
#include "env.h"
#include "log.h"
#include "log_line.h"
#include "native_check.h"

#if defined(AW_TITLE)
#include <ppc_recomp_shared.h>
#include "title.h"
#include "gpu/gpu.h"
#include "guest.h"
#include "report.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

// ---- the title's three executables ------------------------------------------------------------------------
// Found by the shape of the walk (a loop over 35 or 37 queue heads of 128 bytes, a table of bytes that says
// which Worker2 takes, an interlocked compare-and-swap on the hint) and read off the recompiled code:
//   title update 17   walk sub_8227E5A0, runs sub_8227E080, clears the event with sub_82144100 (handle in the
//                     cell at 83B2E6A0); the hint 8495F588, counts from 8495F610, the preferred type 82826DEC,
//                     the table at 8282743C (bytes 5 and 19 are 1).
//   the disc          walk sub_8227DAA8, runs sub_8227D520, clears with sub_82138E70 (handle at 839DB004); the
//                     hint 84734288, counts from 84734310, preferred 82886DEC, table 82887434.
//   the campaign      walk sub_825E1200 (37 types), runs sub_825E0A28, clears with sub_8241FF60, which loads
//                     the handle itself; the hint 84C7F808, counts from 84C7F910, preferred 82825768, table
//                     82825804.
// The first line the routine writes says the hint's address and which types the table gives Worker2: 5 and 19
// in all three, or the layout is not the executable's.
#if defined(AW_TITLE_MP) && defined(AW_TITLE_TU17)
#define WALK_AT 8227E5A0
#define WALK_RUN_AT 8227E080
#define WALK_CLEAR_AT 82144100
constexpr worker_walk::Layout kLayout = worker_walk::kTitleUpdate17;
#elif defined(AW_TITLE_MP)
#define WALK_AT 8227DAA8
#define WALK_RUN_AT 8227D520
#define WALK_CLEAR_AT 82138E70
constexpr worker_walk::Layout kLayout = worker_walk::kDisc;
#else
#define WALK_AT 825E1200
#define WALK_RUN_AT 825E0A28
#define WALK_CLEAR_AT 8241FF60
constexpr worker_walk::Layout kLayout = worker_walk::kCampaign;
#endif

namespace
{
    // Commands the title's own walk ran on this thread: sub_8227E080 is hooked to count them, for `verify`.
    thread_local bool t_counting = false;
    thread_local uint32_t t_ran = 0;

    void Entry(PPCContext& ctx, uint8_t* base);
}

// The walk the title's Worker2 loop calls: the routine's, which is the title's own unless MW2_WORKER_WALK=on.
GUEST_HOOK(WALK_AT)
{
    Entry(ctx, base);
}

// The command runner, hooked to count what the title's own walk runs while `verify` holds a call.
GUEST_HOOK(WALK_RUN_AT)
{
    GUEST_ORIG(WALK_RUN_AT)(ctx, base);
    if (t_counting && ctx.r3.u32) t_ran++;
}

GUEST_ORIGINAL(WALK_CLEAR_AT);

namespace
{
    using worker_walk::Poll;

    uint32_t Load32(uint32_t address)
    {
        return __builtin_bswap32(__atomic_load_n(reinterpret_cast<const uint32_t*>(GuestPtr<uint8_t>(address)), __ATOMIC_RELAXED));
    }

    uint64_t Now()
    {
        return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    }

    // The words the walk reads, as they stand.
    class Reader
    {
    public:
        int32_t Preferred() { return int32_t(Load32(kLayout.preferred)); }
        int32_t Hint() { return int32_t(Load32(kLayout.hint)); }
        bool Takes(int type) { return *GuestPtr<const uint8_t>(kLayout.mask + uint32_t(type)) != 0; }
        int32_t Count(int type) { return int32_t(Load32(kLayout.counts + 128u * uint32_t(type))); }
    };

    // The walk's effects on the guest: the title's own routines for what is theirs, a compare-and-swap for the
    // hint (the title's instructions do the same, and mark the page of the store for the memory watch, which
    // the job queues' page is not one of).
    class Guest : public Reader
    {
    public:
        Guest(PPCContext& ctx, uint8_t* base) : ctx_(ctx), base_(base) {}

        bool Run(int type)
        {
            ctx_.r3.u64 = uint64_t(type);
            ctx_.r4.u64 = 0;
            GUEST_ORIG(WALK_RUN_AT)(ctx_, base_);
            return ctx_.r3.u32 != 0;
        }
        void ClearHint(int type)
        {
            uint32_t* word = reinterpret_cast<uint32_t*>(GuestPtr<uint8_t>(kLayout.hint));
            const uint32_t mine = __builtin_bswap32(uint32_t(type)), none = __builtin_bswap32(uint32_t(worker_walk::kNone));
            for (;;)
            {
                const uint32_t seen = __atomic_load_n(word, __ATOMIC_RELAXED);
                if (seen != mine) return;
                if (__sync_bool_compare_and_swap(word, seen, none)) return;
            }
        }
        void ClearHintCas(int type) { ClearHint(type); }
        void ClearEvent()
        {
            if (kLayout.eventCell) ctx_.r3.u64 = Load32(kLayout.eventCell);
            GUEST_ORIG(WALK_CLEAR_AT)(ctx_, base_);
        }
        void Pause(Poll poll)
        {
            if (poll == Poll::Yield) std::this_thread::yield();
            else std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
        bool Stop() { return false; }

    private:
        PPCContext& ctx_;
        uint8_t* base_;
    };

    // Whether the hint, as a walk finds it, names a type this worker does not take: the walk the title's own
    // goes round on.
    bool ForeignHint()
    {
        Reader reader;
        const int32_t hint = reader.Hint();
        return hint > 0 && hint < kLayout.types && !reader.Takes(hint);
    }

    struct Arm
    {
        std::atomic<uint64_t> calls{ 0 }, ns{ 0 }, foreign{ 0 }, foreignNs{ 0 }, ran{ 0 };
    };
    struct Then
    {
        uint64_t calls = 0, ns = 0, foreign = 0, foreignNs = 0;
    };

    // What the native walk and the title's would do on the words as they stand, both dry.
    struct Decision
    {
        bool same = true;
        bool wouldRun = false;      // the native walk would run a command
        std::string why;
    };

    Decision Decide()
    {
        Reader reader;
        worker_walk::Dry<Reader> native(reader), title(reader);
        worker_walk::Walk(native, kLayout, Poll::Spin);
        worker_walk::Reference(title, kLayout);
        Decision decision;
        for (int i = 0; i < native.Size(); i++)
            decision.wouldRun = decision.wouldRun || native.At(i).kind == worker_walk::Event::kRun;
        if (native.Same(title)) return decision;
        decision.same = false;
        const int at = native.FirstDifference(title);
        auto say = [&](const worker_walk::Dry<Reader>& d) {
            if (at >= d.Size()) return std::string("ends");
            const worker_walk::Event& e = d.At(at);
            const char* kinds[] = { "run", "clear hint", "clear event", "pause" };
            return std::string(kinds[e.kind]) + (e.type >= 0 ? " " + std::to_string(e.type) : std::string());
        };
        decision.why = "event " + std::to_string(at) + " of " + std::to_string(native.Size()) + " (native) and " +
                       std::to_string(title.Size()) + " (the title's): native " + say(native) + ", the title's " + say(title);
        return decision;
    }

    class Instance
    {
    public:
        static Instance& Get()
        {
            static Instance instance;
            return instance;
        }

        void Call(PPCContext& ctx, uint8_t* base)
        {
            if (mode_ == native_check::Mode::kVerify) Verified(ctx, base);
            else routine_->Run(ctx, base);
            Report();
        }

        void Title(PPCContext& ctx, uint8_t* base)
        {
            Counted(title_, [&] { GUEST_ORIG(WALK_AT)(ctx, base); });
        }

        void Native(PPCContext& ctx, uint8_t* base)
        {
            if (disabled_.load(std::memory_order_relaxed))
            {
                Title(ctx, base);
                return;
            }
            if (!native_check::detail::g_inside && settings_.sampleEvery && ++calls_ % settings_.sampleEvery == 0) Hold();
            Counted(native_, [&] {
                Guest guest(ctx, base);
                native_.ran.fetch_add(worker_walk::Walk(guest, kLayout, poll_), std::memory_order_relaxed);
            });
        }

    private:
        Instance()
        {
            settings_ = native_check::FromEnvironment("MW2_WORKER_WALK");
            mode_ = settings_.mode;
            const char* poll = env::Text("MW2_WORKER_WALK_POLL");
            if (!worker_walk::ParsePoll(poll, poll_))
                LOGW("walk: MW2_WORKER_WALK_POLL=%s is none of yield, spin, sleep, return: yield", poll);
            // The routine counts, times and takes the turns; what it would hold against each other it cannot
            // (the walk runs the title's commands), so the holding is this file's: its own is off.
            native_check::Settings given = settings_;
            if (mode_ == native_check::Mode::kVerify) given.mode = native_check::Mode::kOff;
            given.sampleEvery = 0;
            native_check::Routine<PPCContext>::Spec spec;
            spec.tag = "walk";
            spec.what = "Worker2's walk of the job queues, " GUEST_NAME(WALK_AT);
            spec.key = "MW2_WORKER_WALK";
            spec.original = [](PPCContext& c, uint8_t* b) { Get().Title(c, b); };
            spec.native = [](PPCContext& c, uint8_t* b) { Get().Native(c, b); };
            spec.frames = &gpu::FrameCount;
            spec.arm = [](bool native) { report::Variant(native ? "walk native" : "walk title's own"); };
            routine_ = new native_check::Routine<PPCContext>(spec, given);
            native_check::detail::Say(std::string("walk: ") + kLayout.name + ": the hint at " + Hex(kLayout.hint) + ", " +
                                      std::to_string(kLayout.types) + " types, taken by Worker2: " + Taken() +
                                      (mode_ == native_check::Mode::kOff ? std::string()
                                                                          : std::string("; where a walk begins on a type it does not take, the native one: ") +
                                                                                worker_walk::Name(poll_)));
            last_ = Now();
            next_.store(last_ + kInterval);
        }

        static std::string Hex(uint32_t value)
        {
            char text[16];
            std::snprintf(text, sizeof text, "%08X", value);
            return text;
        }
        static std::string Taken()
        {
            Reader reader;
            std::string types;
            for (int type = 0; type < kLayout.types; type++)
                if (reader.Takes(type)) types += (types.empty() ? "" : ", ") + std::to_string(type);
            return types.empty() ? "none" : types;
        }

        // One arm's call, counted: how many began on a hint it goes round on, and what they took.
        template <class Body>
        void Counted(Arm& arm, Body&& body)
        {
            if (native_check::detail::g_inside)
            {
                body();
                return;
            }
            const bool foreign = ForeignHint();
            const uint64_t began = Now();
            body();
            const uint64_t took = Now() - began;
            arm.calls.fetch_add(1, std::memory_order_relaxed);
            arm.ns.fetch_add(took, std::memory_order_relaxed);
            if (foreign)
            {
                arm.foreign.fetch_add(1, std::memory_order_relaxed);
                arm.foreignNs.fetch_add(took, std::memory_order_relaxed);
            }
        }

        // `on`'s one in 1,024: held as `verify` holds every call, on the decisions alone.
        void Hold()
        {
            const Decision decision = Decide();
            const uint64_t held = held_.fetch_add(1, std::memory_order_relaxed) + 1;
            if (decision.same) return;
            const uint64_t differed = differed_.fetch_add(1, std::memory_order_relaxed) + 1;
            if (differed <= 8) native_check::detail::Say("walk: MISMATCH " + decision.why);
            if (held >= kHeldLeast && differed * 100 > held && !disabled_.exchange(true))
            {
                report::Variant("walk title's own");
                native_check::detail::Say("walk: the native walk is off for the rest of the run");
            }
        }

        // `verify`: the title's walk makes the call; the native one is held against it.
        void Verified(PPCContext& ctx, uint8_t* base)
        {
            const Decision decision = Decide();
            t_counting = true;
            t_ran = 0;
            Title(ctx, base);
            const uint32_t ran = t_ran;
            t_counting = false;
            const uint64_t held = held_.fetch_add(1, std::memory_order_relaxed) + 1;
            if (!decision.same)
            {
                const uint64_t differed = differed_.fetch_add(1, std::memory_order_relaxed) + 1;
                if (differed <= 8) native_check::detail::Say("walk: MISMATCH " + decision.why);
            }
            if (decision.wouldRun && !ran) wantedOnly_.fetch_add(1, std::memory_order_relaxed);
            if (!decision.wouldRun && ran) ranOnly_.fetch_add(1, std::memory_order_relaxed);
            if (ran) titleRan_.fetch_add(ran, std::memory_order_relaxed);
            if (held == kHeldLeast && differed_.load() * 100 > held)
                native_check::detail::Say("walk: MISMATCH: the native walk and the title's decide differently in more than 1 call in 100");
        }

        // The line every ten seconds: what each arm took, and what the held calls came to.
        void Report()
        {
            const uint64_t now = Now();
            uint64_t due = next_.load(std::memory_order_relaxed);
            if (now < due || !next_.compare_exchange_strong(due, now + kInterval)) return;
            const double seconds = double(now - last_) / 1e9;
            last_ = now;
            Line("the title's own", title_, titleThen_, seconds);
            Line("native", native_, nativeThen_, seconds);
            if (const uint64_t held = held_.load())
                native_check::detail::Say("walk: held against the title's walk: " + std::to_string(held) + " calls, " +
                                          std::to_string(differed_.load()) + " decided differently; " +
                                          std::to_string(wantedOnly_.load()) +
                                          " where the native one would have run a command and the title's ran none, " +
                                          std::to_string(ranOnly_.load()) +
                                          " where the title's ran one and the native one would not (a push or another worker between "
                                          "the two looks makes a few); the title's ran " + std::to_string(titleRan_.load()) + " commands");
        }

        static void Line(const char* arm, const Arm& now, Then& then, double seconds)
        {
            const Then n{ now.calls.load(), now.ns.load(), now.foreign.load(), now.foreignNs.load() };
            const uint64_t calls = n.calls - then.calls, ns = n.ns - then.ns, foreign = n.foreign - then.foreign,
                           foreignNs = n.foreignNs - then.foreignNs;
            then = n;
            if (!calls) return;
            char line[512];
            std::snprintf(line, sizeof line,
                          "walk: %s, the last %.1f s: %llu calls (%.0f a second), %.1f us a call, %.2f%% of a core; %llu began on a "
                          "hint for a type Worker2 does not take (%.0f%%), %.1f us each, the others %.1f us each",
                          arm, seconds, (unsigned long long)calls, double(calls) / seconds, double(ns) / 1e3 / double(calls),
                          double(ns) / 1e9 / seconds * 100.0, (unsigned long long)foreign, double(foreign) * 100.0 / double(calls),
                          foreign ? double(foreignNs) / 1e3 / double(foreign) : 0.0,
                          calls > foreign ? double(ns - foreignNs) / 1e3 / double(calls - foreign) : 0.0);
            native_check::detail::Say(line);
        }

        static constexpr uint64_t kInterval = 10ull * 1000 * 1000 * 1000;
        static constexpr uint64_t kHeldLeast = 1000;
        native_check::Settings settings_;
        native_check::Mode mode_ = native_check::Mode::kOff;
        Poll poll_ = Poll::Yield;
        native_check::Routine<PPCContext>* routine_ = nullptr;   // never freed: it reports at the end of the run
        Arm title_, native_;
        Then titleThen_, nativeThen_;
        std::atomic<uint64_t> next_{ 0 };
        uint64_t last_ = 0;
        std::atomic<uint64_t> calls_{ 0 }, held_{ 0 }, differed_{ 0 }, wantedOnly_{ 0 }, ranOnly_{ 0 }, titleRan_{ 0 };
        std::atomic<bool> disabled_{ false };
    };

    void Entry(PPCContext& ctx, uint8_t* base)
    {
        Instance::Get().Call(ctx, base);
    }
}

#endif
