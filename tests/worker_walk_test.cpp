// Worker2's native walk of the job queues (runtime/worker_walk.h), held to the title's own with no title.
//
//   * The same walk. On 40,000 states of the queues -- counts, the hint, the preferred type, the types a
//     worker takes (Worker2's 5 and 19, and any other set), the title's two queue counts -- the native walk
//     (Poll::Spin, the title's own going round) and Reference (the recompiled walk, instruction for
//     instruction) are run, each on a copy, while a script plays the other threads: a push that lowers the
//     hint, another worker that drains a type, a command another worker took first. They run the same
//     commands in the same order, make the same clears of the hint and of the event, and leave the same
//     counts and hint.
//   * What the native walk does not do, and nothing else: where the hint names a type the worker does not take
//     and another resolves it after k looks, Spin looks k times, Yield and Sleep pause k times (at most 64)
//     and Return does not wait; all four clear the event once and end with the hint as the other left it.
//     Work for the worker that arrives while it waits is run.
//   * Four threads of the title's kind on the same queues, as the console has them -- Worker0 and Worker1 with
//     the title's walk over every type, Worker2 with the native one over 5 and 19 (and with the title's, for
//     the baseline) -- while three threads push 9,000 commands of every type and set the wake event when a
//     worker is idle, the title's way: every command is run once and only once, Worker2 runs only its two
//     types, and every one of its types' commands is run within a bound, in all four polls. And with
//     Worker2 alone: its types' commands are run though a hint for another type stands for ever.
//   * The words: MW2_WORKER_WALK_POLL, the layouts.
#include "worker_walk.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>
#include <cstdlib>
#ifndef _WIN32
#include <sys/resource.h>
#endif

using namespace worker_walk;
using namespace std::chrono_literals;

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::printf("FAIL: %s\n", what.c_str());
    }

    // ---- the queues, one thread at a time ---------------------------------------------------------------------
    struct Action
    {
        enum Kind { kPush, kDrain } kind;
        size_t afterRun;        // played after this many calls of Run
        int type;
    };

    // A walk that does not end is a failure by this bound and not a load on the machine: the recording below
    // throws at it. (A mutant of the walk that never returned once grew the log without a bound, to 16.8 GB in
    // 90 s; nothing of the real code grows like that -- the verify mode's recorder, Dry, holds 128 events and
    // says it overflowed -- but a test that records must stop the walk that it records.)
    constexpr size_t kMostEffects = 4000;
    struct RanAway {};

    struct Sim
    {
        Layout layout{ "sim", 0, 0, 0, 0, 0, 35 };
        int32_t hint = kNone, preferred = -1;
        bool takes[kMostTypes] = {};
        int32_t counts[kMostTypes] = {};
        std::vector<Action> script;
        std::vector<size_t> stolen;            // Run calls that find the command taken by another worker
        std::vector<int> executed;
        std::vector<std::string> log;
        int clears = 0, pauses = 0, stopCalls = 0, stopAt = 4;
        size_t runCalls = 0;
        int resolveAfterStops = -1, resolveAfterPauses = -1;   // another worker clears the hint then
        int pushAfterPauses = -1, pushType = 0;                // a push for the worker's types arrives then

        int32_t Preferred() { return preferred; }
        int32_t Hint() { return hint; }
        bool Takes(int type) { return takes[type]; }
        int32_t Count(int type) { return counts[type]; }
        void Say(char kind, int type)
        {
            if (log.size() >= kMostEffects) throw RanAway{};
            log.push_back(std::string(1, kind) + std::to_string(type));
        }
        bool Run(int type)
        {
            runCalls++;
            bool ran = false;
            if (counts[type] > 0)
            {
                counts[type]--;
                if (std::find(stolen.begin(), stolen.end(), runCalls) == stolen.end())
                {
                    executed.push_back(type);
                    ran = true;
                }
            }
            Say(ran ? 'r' : 'n', type);
            for (const Action& a : script)
                if (a.afterRun == runCalls)
                {
                    if (a.kind == Action::kPush)
                    {
                        counts[a.type]++;
                        if (hint > a.type) hint = a.type;
                    }
                    else
                    {
                        counts[a.type] = 0;
                        if (hint == a.type) hint = kNone;
                    }
                }
            return ran;
        }
        void ClearHint(int type)
        {
            Say('c', type);
            if (hint == type) hint = kNone;
        }
        void ClearHintCas(int type) { ClearHint(type); }
        void ClearEvent()
        {
            clears++;
            Say('E', -1);
        }
        void Pause(Poll)
        {
            pauses++;
            Say('P', -1);
            if (pauses == resolveAfterPauses) hint = kNone;
            if (pauses == pushAfterPauses)
            {
                counts[pushType]++;
                if (hint > pushType) hint = pushType;
            }
        }
        bool Stop()
        {
            stopCalls++;
            if (stopCalls == resolveAfterStops) hint = kNone;
            return stopCalls >= stopAt;
        }
        bool Same(const Sim& o) const
        {
            return log == o.log && executed == o.executed && hint == o.hint && clears == o.clears &&
                   std::equal(std::begin(counts), std::end(counts), std::begin(o.counts));
        }
    };

    Sim Worker2(int types = 35)
    {
        Sim sim;
        sim.layout.types = types;
        sim.takes[5] = sim.takes[19] = true;
        return sim;
    }

    // ---- the same walk ---------------------------------------------------------------------------------------
    void TestSameWalk()
    {
        std::mt19937 random(0x57A1);
        auto pick = [&](int n) { return int(random() % unsigned(n)); };
        int different = 0, ranSome = 0, foreign = 0;
        for (int trial = 0; trial < 40000; trial++)
        {
            Sim sim;
            sim.layout.types = pick(2) ? 35 : 37;
            const int n = sim.layout.types;
            switch (pick(4))
            {
            case 0: sim.takes[5] = sim.takes[19] = true; break;
            case 1: for (int t = 0; t < n; t++) sim.takes[t] = true; break;
            case 2: for (int i = pick(5); i > 0; i--) sim.takes[pick(n)] = true; break;
            default: for (int t = 0; t < n; t++) sim.takes[t] = pick(3) == 0; break;
            }
            for (int t = 0; t < n; t++) sim.counts[t] = pick(10) < 7 ? 0 : 1 + pick(3);
            sim.hint = pick(10) < 4 ? kNone : pick(n);
            sim.preferred = pick(10) < 7 ? -1 : pick(n);
            for (int i = pick(4); i > 0; i--)
                sim.script.push_back({ pick(2) ? Action::kPush : Action::kDrain, size_t(1 + pick(6)), pick(n) });
            for (int i = pick(3); i > 0; i--) sim.stolen.push_back(size_t(1 + pick(6)));
            sim.stopAt = 2 + pick(3);
            if (sim.hint != kNone && pick(2)) sim.resolveAfterStops = 1 + pick(3);

            Sim title = sim, native = sim;
            Reference(title, title.layout);
            Walk(native, native.layout, Poll::Spin);
            if (!title.Same(native))
            {
                if (++different <= 3)
                    Check(false, "trial " + std::to_string(trial) + ": the native walk and the title's differ (title " +
                                     std::to_string(title.log.size()) + " effects, native " + std::to_string(native.log.size()) + ")");
            }
            ranSome += !title.executed.empty();
            foreign += sim.hint != kNone && sim.hint != 0 && sim.hint < n && !sim.takes[sim.hint];
        }
        Check(different == 0, "the native walk is the title's on 40,000 states: " + std::to_string(different) + " differ");
        Check(ranSome > 5000 && foreign > 2000, "the states reach commands run and hints on types not taken (" + std::to_string(ranSome) + ", " + std::to_string(foreign) + ")");
    }

    // The same, on the states that matter most: Worker2's own.
    void TestWorkerTwoCases()
    {
        {   // nothing anywhere, hint none: two passes, the event cleared once between
            Sim sim = Worker2();
            Sim ref = sim;
            Walk(sim, sim.layout, Poll::Spin);
            Reference(ref, ref.layout);
            Check(sim.Same(ref) && sim.clears == 1 && sim.executed.empty(), "an empty walk clears the event once and runs nothing");
        }
        {   // commands of its two types in the queues: run, and the hint is cleared
            Sim sim = Worker2();
            sim.counts[5] = 3;
            sim.counts[19] = 2;
            sim.hint = 5;
            Sim ref = sim;
            Walk(sim, sim.layout, Poll::Return);
            Reference(ref, ref.layout);
            Check(sim.Same(ref), "commands of 5 and 19 are run as the title's own runs them");
            Check(sim.executed == std::vector<int>({ 5, 5, 5, 19, 19 }), "type 5's before type 19's, each type's all");
            Check(sim.hint == kNone && sim.counts[5] == 0 && sim.counts[19] == 0, "and the hint is none");
        }
        {   // the preferred type first
            Sim sim = Worker2();
            sim.counts[5] = 1;
            sim.counts[19] = 1;
            sim.preferred = 19;
            Walk(sim, sim.layout, Poll::Return);
            Check(!sim.executed.empty() && sim.executed.front() == 19, "the preferred type's commands are run first");
        }
        {   // a preferred type this worker does not take is not run
            Sim sim = Worker2();
            sim.counts[7] = 2;
            sim.preferred = 7;
            Walk(sim, sim.layout, Poll::Return);
            Check(sim.executed.empty() && sim.counts[7] == 2, "a type the table does not give is never run");
        }
        {   // the hint above a type's number skips it, as the title's does
            Sim sim = Worker2();
            sim.counts[5] = 1;
            sim.counts[19] = 1;
            sim.hint = 6;
            Sim ref = sim;
            Walk(sim, sim.layout, Poll::Spin);
            Reference(ref, ref.layout);
            Check(sim.Same(ref), "a hint above 5 starts the walk above it");
        }
    }

    // ---- what the native walk does not do --------------------------------------------------------------------
    void TestPoll()
    {
        // A hint on a type this worker does not take, which another worker resolves after k looks.
        for (const Poll poll : { Poll::Spin, Poll::Yield, Poll::Sleep, Poll::Return })
        {
            for (const int k : { 1, 5, 200 })
            {
                Sim sim = Worker2();
                sim.hint = 3;
                sim.stopAt = 1000000;
                if (poll == Poll::Spin) sim.resolveAfterStops = k;
                else sim.resolveAfterPauses = k;
                Walk(sim, sim.layout, poll);
                const std::string at = std::string(Name(poll)) + ", resolved after " + std::to_string(k) + ": ";
                Check(sim.clears == 1, at + "the event is cleared once");
                Check(sim.executed.empty(), at + "no command is run");
                if (poll == Poll::Spin)
                {
                    Check(sim.pauses == 0 && sim.stopCalls == k && sim.hint == kNone, at + "it looked " + std::to_string(sim.stopCalls) + " times, no pause, hint resolved");
                }
                else if (poll == Poll::Return)
                {
                    Check(sim.pauses == 0 && sim.hint == 3, at + "no wait: the hint is as the other left it");
                }
                else
                {
                    const int most = int(kPollBudget);
                    Check(sim.pauses == std::min(k, most), at + std::to_string(sim.pauses) + " pauses, at most 64");
                    Check((k <= most) == (sim.hint == kNone), at + "resolved if within the budget");
                }
            }
        }
        // Work for this worker that arrives while it waits is run, in every polling one.
        for (const Poll poll : { Poll::Yield, Poll::Sleep })
        {
            Sim sim = Worker2();
            sim.hint = 3;
            sim.pushAfterPauses = 3;
            sim.pushType = 19;
            Walk(sim, sim.layout, poll);
            Check(sim.executed == std::vector<int>({ 19 }) && sim.pauses == 3, std::string(Name(poll)) + ": a command for type 19 that arrives in the third look is run in it");
        }
        // Return clears the event at once, as the title's does the moment the hint is none.
        {
            Sim sim = Worker2();
            sim.hint = 9;
            Walk(sim, sim.layout, Poll::Return);
            Check(sim.clears == 1 && sim.log.size() > 0 && sim.log.back() == "c19", "Return: the event is cleared, then one pass");
        }
        // Words.
        Poll poll = Poll::Return;
        Check(ParsePoll(nullptr, poll) && poll == Poll::Yield, "no word is yield");
        Check(ParsePoll("", poll) && poll == Poll::Yield, "an empty word is yield");
        for (const Poll p : { Poll::Spin, Poll::Yield, Poll::Sleep, Poll::Return })
            Check(ParsePoll(Name(p), poll) && poll == p, std::string("the word ") + Name(p));
        Check(!ParsePoll("fast", poll) && poll == Poll::Yield, "another word is wrong, and yield");
    }

    // ---- the threads --------------------------------------------------------------------------------------------
    using Clock = std::chrono::steady_clock;

    class World
    {
    public:
        static constexpr int kTypes = 35;
        explicit World(uint32_t jobs) : done(jobs), typeOf(jobs), pushedAt(jobs), ranAt(jobs), ranBy(jobs)
        {
            for (auto& c : count) c = 0;
            for (auto& d : done) d = 0;
            for (auto& r : ranBy) r = -1;
        }

        std::atomic<int32_t> hint{ kNone }, preferred{ -1 };
        std::atomic<int32_t> count[kTypes];
        std::mutex fifoLock[kTypes];
        std::deque<uint32_t> fifo[kTypes];
        std::vector<std::atomic<uint8_t>> done;
        std::vector<uint8_t> typeOf;
        std::vector<int64_t> pushedAt, ranAt;
        std::vector<std::atomic<int8_t>> ranBy;
        std::atomic<uint32_t> nextId{ 0 }, executedCount{ 0 };
        std::atomic<int> idle{ 0 };
        std::atomic<bool> stop{ false };
        std::mutex eventLock;
        std::condition_variable eventCv;
        bool signalled = false;

        static int64_t Ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }

        // The title's push: the element, then the count, then the hint lowered to the type and the event set
        // if a worker is idle (sub_8227D608).
        void Push(int type)
        {
            const uint32_t id = nextId.fetch_add(1);
            typeOf[id] = uint8_t(type);
            pushedAt[id] = Ns();
            {
                std::lock_guard held(fifoLock[type]);
                fifo[type].push_back(id);
            }
            count[type].fetch_add(1);
            int32_t seen = hint.load();
            while (seen > type && !hint.compare_exchange_weak(seen, type)) {}
            if (idle.load() > 0) SetEvent();
        }
        void SetEvent()
        {
            std::lock_guard held(eventLock);
            signalled = true;
            eventCv.notify_all();
        }
        void ResetEvent()
        {
            std::lock_guard held(eventLock);
            signalled = false;
        }
        void Wait()
        {
            std::unique_lock held(eventLock);
            eventCv.wait_for(held, 1ms, [&] { return signalled; });
        }
        // sub_8227E080: a command of the type, claimed by a decrement that is given back if there was none.
        bool RunOne(int type, int who)
        {
            const int32_t old = count[type].fetch_sub(1);
            if (old <= 0)
            {
                count[type].fetch_add(1);
                return false;
            }
            uint32_t id;
            {
                std::lock_guard held(fifoLock[type]);
                id = fifo[type].front();
                fifo[type].pop_front();
            }
            done[id].fetch_add(1);
            ranAt[id] = Ns();
            ranBy[id] = int8_t(who);
            executedCount.fetch_add(1);
            if (idle.load() > 0) SetEvent();
            return true;
        }
    };

    struct Effects
    {
        World& world;
        bool masked;
        int who;
        int32_t Preferred() { return world.preferred.load(); }
        int32_t Hint() { return world.hint.load(); }
        bool Takes(int type) { return !masked || type == 5 || type == 19; }
        int32_t Count(int type) { return world.count[type].load(); }
        bool Run(int type) { return world.RunOne(type, who); }
        void ClearHint(int type)
        {
            int32_t seen = world.hint.load();
            while (seen == type && !world.hint.compare_exchange_weak(seen, kNone)) {}
        }
        void ClearHintCas(int type)
        {
            int32_t seen = world.hint.load();
            for (;;)
            {
                if (seen != type)
                {
                    int32_t same = seen;
                    world.hint.compare_exchange_strong(same, seen);   // the title's store of the same value back
                    return;
                }
                if (world.hint.compare_exchange_weak(seen, kNone)) return;
            }
        }
        void ClearEvent() { world.ResetEvent(); }
        void Pause(Poll poll)
        {
            if (poll == Poll::Yield) std::this_thread::yield();
            else std::this_thread::sleep_for(50us);
        }
        bool Stop() { return world.stop.load(); }
    };

    const Layout kSim{ "sim", 0, 0, 0, 0, 0, 35 };

    // A worker: counts itself idle, waits for the event 1 ms, walks.
    void WorkerLoop(World& world, int who, bool masked, bool native, Poll poll)
    {
        Effects effects{ world, masked, who };
        while (!world.stop.load())
        {
            world.idle.fetch_add(1);
            world.Wait();
            world.idle.fetch_sub(1);
            if (world.stop.load()) break;
            if (native) Walk(effects, kSim, poll);
            else Reference(effects, kSim);
        }
    }

    struct Outcome
    {
        bool allRan = false;
        uint32_t duplicates = 0, workerTwoWrong = 0, missing = 0;
        double maxMaskedMs = 0;
        uint32_t workerTwoRan = 0;
    };

    // `others` workers of the title's kind over every type, Worker2 as given; `producers` threads push
    // `each` commands; `onlyMasked` pushes types 5 and 19 alone (and foreign ones that nobody runs, with no other
    // workers).
    Outcome Stress(bool native, Poll poll, int others, int producers, int each, bool noise)
    {
        const uint32_t total = uint32_t(producers * each);
        World world(total);
        std::vector<std::thread> workers;
        workers.emplace_back(WorkerLoop, std::ref(world), 2, true, native, poll);
        for (int i = 0; i < others; i++) workers.emplace_back(WorkerLoop, std::ref(world), i, false, false, Poll::Spin);
        std::vector<std::thread> pushers;
        for (int p = 0; p < producers; p++)
            pushers.emplace_back([&, p] {
                std::mt19937 random(unsigned(0xBEEF + p));
                for (int i = 0; i < each; i++)
                {
                    int type;
                    if (others == 0) type = (random() % 4 == 0 && noise) ? int(random() % 5) : (random() % 2 ? 5 : 19);
                    else type = random() % 3 == 0 ? (random() % 2 ? 5 : 19) : int(random() % World::kTypes);
                    world.Push(type);
                    if (random() % 16 == 0) std::this_thread::sleep_for(std::chrono::microseconds(10 + random() % 300));
                }
            });
        for (auto& t : pushers) t.join();
        // The commands of types nobody runs (Worker2 alone, with noise) are not waited for.
        uint32_t wanted = total;
        if (others == 0)
        {
            wanted = 0;
            for (uint32_t id = 0; id < total; id++) wanted += world.typeOf[id] == 5 || world.typeOf[id] == 19;
        }
        const auto limit = Clock::now() + 20s;
        auto settled = [&] {
            uint32_t ran = 0;
            for (uint32_t id = 0; id < total; id++)
                if (world.done[id].load() && (others != 0 || world.typeOf[id] == 5 || world.typeOf[id] == 19)) ran++;
            return ran == wanted;
        };
        while (!settled() && Clock::now() < limit) std::this_thread::sleep_for(2ms);
        Outcome out;
        out.allRan = settled();
        world.stop = true;
        world.SetEvent();
        for (auto& t : workers) t.join();
        for (uint32_t id = 0; id < total; id++)
        {
            const uint8_t times = world.done[id].load();
            out.duplicates += times > 1;
            const bool masked = world.typeOf[id] == 5 || world.typeOf[id] == 19;
            if (others != 0 || masked) out.missing += times == 0;
            if (world.ranBy[id].load() == 2)
            {
                out.workerTwoRan++;
                out.workerTwoWrong += !masked;
            }
            if (masked && times)
                out.maxMaskedMs = std::max(out.maxMaskedMs, double(world.ranAt[id] - world.pushedAt[id]) / 1e6);
        }
        return out;
    }

    void TestThreads()
    {
        struct Case { const char* name; bool native; Poll poll; };
        const Case cases[] = { { "the title's walk", false, Poll::Spin }, { "native, spin", true, Poll::Spin }, { "native, yield", true, Poll::Yield },
                               { "native, sleep", true, Poll::Sleep }, { "native, return", true, Poll::Return } };
        for (const Case& c : cases)
        {
            const Outcome o = Stress(c.native, c.poll, 2, 3, 3000, false);
            const std::string at = std::string(c.name) + ", 3 workers: ";
            Check(o.allRan, at + "every command ran");
            Check(o.duplicates == 0 && o.missing == 0, at + "each ran once (" + std::to_string(o.duplicates) + " twice, " + std::to_string(o.missing) + " never)");
            Check(o.workerTwoWrong == 0, at + "Worker2 ran only its types (" + std::to_string(o.workerTwoWrong) + " others)");
            Check(o.maxMaskedMs < 1000, at + "the slowest of types 5 and 19 waited " + std::to_string(o.maxMaskedMs) + " ms");
        }
        // Worker2 alone: its types' commands are run though a hint for another type stands for ever.
        for (const Case& c : cases)
        {
            const Outcome o = Stress(c.native, c.poll, 0, 2, 1500, true);
            const std::string at = std::string(c.name) + ", alone: ";
            Check(o.allRan, at + "every command of types 5 and 19 ran (" + std::to_string(o.missing) + " did not)");
            Check(o.duplicates == 0 && o.workerTwoWrong == 0, at + "each ran once, and only its types");
            Check(o.maxMaskedMs < 1000, at + "the slowest waited " + std::to_string(o.maxMaskedMs) + " ms");
        }
    }

    void TestLayouts()
    {
        for (const Layout* l : { &kTitleUpdate17, &kDisc, &kCampaign })
        {
            const std::string at = l->name;
            Check(l->types == 35 || l->types == 37, at + ": 35 types, 37 in the campaign");
            Check(l->counts - l->hint == 136 || l->counts - l->hint == 264, at + ": the counts are 136 (264 in the campaign) bytes above the hint");
            Check(l->hint >= 0x82000000u && l->hint < 0x90000000u && l->mask >= 0x82000000u && l->mask < 0x90000000u, at + ": addresses in the guest's image and heap");
            Check(l->preferred != l->hint && l->mask != l->preferred, at + ": the words are distinct");
            Check(l->counts + 128u * uint32_t(l->types) > l->counts, at + ": the queues fit");
        }
        Check(kCampaign.types == 37 && kCampaign.eventCell == 0, "the campaign's clear loads its own handle");
        Check(kTitleUpdate17.eventCell && kDisc.eventCell, "the multiplayer's clear is given the handle");
        Check(kMostTypes >= kCampaign.types, "the walk has room for the campaign's types");
    }

    // ---- the dry runs `verify` makes -----------------------------------------------------------------------------
    struct Reading
    {
        int32_t hint = kNone, preferred = -1;
        bool takes[kMostTypes] = {};
        int32_t counts[kMostTypes] = {};
        int32_t Preferred() { return preferred; }
        int32_t Hint() { return hint; }
        bool Takes(int type) { return takes[type]; }
        int32_t Count(int type) { return counts[type]; }
    };

    void TestDry()
    {
        // A hint on a type the worker does not take, nothing to run: the dry walk and the title's both end (the
        // title's would go round for ever, and the dry run stops it), and write down the same.
        Reading foreign;
        foreign.takes[5] = foreign.takes[19] = true;
        foreign.hint = 3;
        Dry<Reading> native(foreign), title(foreign);
        Walk(native, kTitleUpdate17, Poll::Spin);
        Reference(title, kTitleUpdate17);
        Check(native.Same(title) && !native.Overflowed() && native.Size() > 0, "a dry walk on a foreign hint ends and writes down what the title's does");

        // Commands of every type and every type taken: more effects than the recorder holds, which says so,
        // holds its 128 and takes no more memory.
        Reading all;
        for (int t = 0; t < kTitleUpdate17.types; t++)
        {
            all.takes[t] = true;
            all.counts[t] = 1;
        }
        Dry<Reading> a(all), b(all);
        Walk(a, kTitleUpdate17, Poll::Spin);
        Reference(b, kTitleUpdate17);
        Check(a.Overflowed() && b.Overflowed() && a.Size() == Dry<Reading>::kMost && b.Size() == Dry<Reading>::kMost,
              "the recorder holds " + std::to_string(Dry<Reading>::kMost) + " events and says it overflowed");
        Check(a.Same(b), "and two walks that overflowed it with the same first 128 are the same");
    }
}

// A test that goes past its bounds ends the run: 2 GB of address space and a minute, whatever a mutant of the
// walk does. (The threads' tests allocate their arrays up front and nothing grows.)
void Limit()
{
#ifndef _WIN32
    const rlimit memory{ 2ull << 30, 2ull << 30 };
    setrlimit(RLIMIT_AS, &memory);
#endif
    std::thread([] {
        std::this_thread::sleep_for(60s);
        std::printf("FAIL: worker-walk: still running after 60 s\n");
        std::fflush(stdout);
        std::_Exit(2);
    }).detach();
}

template <class Test>
void Run(const char* name, Test&& test)
{
    try
    {
        test();
    }
    catch (const RanAway&)
    {
        Check(false, std::string(name) + ": a walk did not end (past " + std::to_string(kMostEffects) + " effects)");
    }
}

int main()
{
    Limit();
    Run("layouts", TestLayouts);
    Run("the same walk", TestSameWalk);
    Run("worker two's cases", TestWorkerTwoCases);
    Run("the polls", TestPoll);
    Run("the dry runs", TestDry);
    Run("the threads", TestThreads);
    std::printf("worker-walk: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
