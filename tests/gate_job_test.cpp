// The rule a job of Advanced Warfare's campaign takes a lock by on the worker
// the database thread waits for (runtime/aw_gate_job.h), checked on a PC with
// a lock, a gate and threads made here: no title's memory is read.
//
//   * Three threads set up as the stall's were -- the lock's owner waiting
//     for the database thread, that one waiting at the gate after every
//     block, the job on hardware thread 1 wanting the lock -- finish when the
//     job takes the lock by the rule.
//   * The same three with the job waiting for the lock as the title's does
//     do not finish until the gate is opened by hand: the cycle is the
//     model's, and the first check is not passing on timing.
//   * The job runs once with the lock held, and the lock is free afterwards.
//   * On any other hardware thread the job runs as the title wrote it: the
//     lock is not tried and no moment is waited.
//   * What the log is told: a wait that goes on gets a line at its 1000th
//     moment and at each further power of ten and at no other; the run's first
//     wait gets one, a wait of 100 moments and more gets one, the count of
//     waits gets one at 10, 100, 1000, ..., so that a hundred thousand short
//     waits get six lines between them, and from four threads as from one.

// The checks build as Release by default (tests/CMakeLists.txt), which defines
// NDEBUG: without this every assert below would compile to nothing.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "aw_gate_job.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

using namespace aw::gate_job;
using namespace std::chrono_literals;

namespace
{
    // The title's gate: an event that stays set until it is cleared.
    class Gate
    {
    public:
        void Set()
        {
            { std::lock_guard<std::mutex> hold(mutex_); open_ = true; }
            changed_.notify_all();
        }
        void Reset() { std::lock_guard<std::mutex> hold(mutex_); open_ = false; }
        void Wait()
        {
            std::unique_lock<std::mutex> hold(mutex_);
            changed_.wait(hold, [this] { return open_; });
        }

    private:
        std::mutex mutex_;
        std::condition_variable changed_;
        bool open_ = false;
    };

    // The three threads of the stall. `job` is what the worker runs once the
    // owner has the lock; the answer is whether all three were done within
    // `limit`. With `openByHand` the gate is then set for good, which lets
    // threads that were stuck finish, and they are joined either way.
    struct Stall
    {
        static constexpr int kBlocks = 8;      // what the database thread reads, a gate wait after each

        Gate gate;
        std::recursive_mutex lock;             // a critical section: its owner may enter it again
        std::atomic<bool> owned{ false };
        std::atomic<bool> loaded{ false };
        std::atomic<int> done{ 0 };

        // The title's moment on hardware thread 1: the gate open while it sleeps.
        void Moment()
        {
            gate.Set();
            std::this_thread::sleep_for(1ms);
            gate.Reset();
        }

        template<class Job>
        bool Play(Job&& job, std::chrono::milliseconds limit, bool openByHand)
        {
            std::thread owner([this] {
                lock.lock();
                owned = true;
                while (!loaded) std::this_thread::sleep_for(1ms);   // the asset it asked for
                lock.unlock();
                ++done;
            });
            std::thread database([this] {
                for (int block = 0; block < kBlocks; ++block) gate.Wait();
                loaded = true;
                ++done;
            });
            std::thread worker([this, &job] {
                while (!owned) std::this_thread::yield();
                job();
                ++done;
            });

            const auto until = std::chrono::steady_clock::now() + limit;
            while (done < 3 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(1ms);
            const bool finished = done == 3;
            if (!finished && !openByHand)
            {
                // Stuck threads cannot be joined: say so and leave.
                std::puts("gate job: the three threads did not finish");
                std::fflush(stdout);
                std::_Exit(1);
            }
            if (openByHand) gate.Set();
            owner.join();
            database.join();
            worker.join();
            return finished;
        }
    };
}

int main()
{
    // ---- the stall's three threads, the job by the rule ----------------------
    {
        Stall stall;
        int held = 0, collected = 0;
        unsigned moments = 0;
        const bool finished = stall.Play([&] {
            moments = Run(kGatedProcessor,
                [&] { if (!stall.lock.try_lock()) return false; ++held; return true; },
                [&] { --held; stall.lock.unlock(); },
                [&] { stall.Moment(); },
                [&] {
                    stall.lock.lock();                 // the title's job takes it itself
                    assert(held == 1);                 // and it was the job's thread's already
                    ++collected;
                    stall.lock.unlock();
                });
        }, 10000ms, false);
        assert(finished);
        assert(collected == 1);
        assert(held == 0);
        assert(moments > 0);                           // the owner had the lock: it was waited for
        assert(stall.loaded);
        assert(stall.lock.try_lock());                 // free afterwards
        stall.lock.unlock();
    }

    // ---- the same three, the job as the title wrote it ------------------------
    {
        Stall stall;
        int collected = 0;
        const bool finished = stall.Play([&] {
            stall.lock.lock();
            ++collected;
            stall.lock.unlock();
        }, 300ms, true);
        assert(!finished);                             // nothing opened the gate
        assert(collected == 1);                        // it ran once the gate was opened by hand
    }

    // ---- what the rule calls, and in which order ------------------------------
    {
        // Another hardware thread: the job alone.
        for (uint32_t processor : { 0u, 2u, 3u, 4u, 5u })
        {
            int tries = 0, leaves = 0, moments = 0, ran = 0;
            const unsigned waited = Run(processor,
                [&] { ++tries; return true; }, [&] { ++leaves; }, [&] { ++moments; }, [&] { ++ran; });
            assert(waited == 0 && ran == 1 && tries == 0 && leaves == 0 && moments == 0);
        }
        // The gated one, the lock free: taken at the first try, no moment.
        {
            int tries = 0, leaves = 0, moments = 0, ran = 0;
            const unsigned waited = Run(kGatedProcessor,
                [&] { ++tries; return true; }, [&] { assert(ran == 1); ++leaves; }, [&] { ++moments; },
                [&] { assert(tries == 1 && leaves == 0); ++ran; });
            assert(waited == 0 && ran == 1 && tries == 1 && leaves == 1 && moments == 0);
        }
        // The gated one, the lock busy for three tries: a moment after each.
        {
            int tries = 0, leaves = 0, moments = 0, ran = 0;
            const unsigned waited = Run(kGatedProcessor,
                [&] { return ++tries > 3; }, [&] { ++leaves; },
                [&] { assert(ran == 0 && moments == tries - 1); ++moments; },
                [&] { assert(tries == 4 && moments == 3); ++ran; });
            assert(waited == 3 && ran == 1 && tries == 4 && leaves == 1 && moments == 3);
        }
    }

    // ---- the log: a wait that goes on -----------------------------------------
    {
        for (uint64_t moments : { 0ull, 1ull, 2ull, 9ull, 10ull, 99ull, 100ull, 101ull, 500ull, 999ull })
            assert(!StillWaitingLine(moments));
        assert(StillWaitingLine(1000));
        for (uint64_t moments : { 1001ull, 1010ull, 1100ull, 2000ull, 5000ull, 9000ull, 9999ull, 11000ull, 20000ull })
            assert(!StillWaitingLine(moments));

        // Every power of ten from 1000 that 64 bits hold, and neither neighbour
        // nor a multiple of any: 17 lines for a wait however long.
        int powers = 0;
        for (uint64_t power = 1000;; power *= 10)
        {
            ++powers;
            assert(StillWaitingLine(power));
            assert(!StillWaitingLine(power - 1) && !StillWaitingLine(power + 1));
            assert(!StillWaitingLine(power * 2) || power > UINT64_MAX / 2);
            assert(!StillWaitingLine(power + power / 10));
            if (power > UINT64_MAX / 10) break;
        }
        assert(powers == 17);
        assert(!StillWaitingLine(UINT64_MAX));

        // The rule with the lock busy for three million tries, the moments
        // counted as the hook counts them: four lines, the last at a million.
        {
            uint64_t tries = 0, waiting = 0, last = 0;
            int lines = 0, ran = 0;
            const unsigned waited = Run(kGatedProcessor,
                [&] { return ++tries > 3000000; }, [] {},
                [&] { if (StillWaitingLine(++waiting)) { ++lines; last = waiting; assert(ran == 0); } },
                [&] { ++ran; });
            assert(waited == 3000000 && waiting == 3000000 && ran == 1);
            assert(lines == 4 && last == 1000000);
        }
        // And busy for 999 tries: none.
        {
            uint64_t tries = 0, waiting = 0;
            int lines = 0;
            const unsigned waited = Run(kGatedProcessor,
                [&] { return ++tries > 999; }, [] {},
                [&] { if (StillWaitingLine(++waiting)) ++lines; }, [] {});
            assert(waited == 999 && lines == 0);
        }
    }

    // ---- the log: the waits that ended ------------------------------------------
    {
        Waits waits;
        const auto lines = [](const Waits::Told& told) { return int(told.first) + int(told.lengthy) + int(told.counted); };

        // The lock was free: no wait, no line, however often.
        for (int frame = 0; frame < 1000; ++frame)
        {
            const Waits::Told told = waits.Ended(0);
            assert(lines(told) == 0 && told.count == 0);
        }
        // The run's first wait: one line, with its length.
        Waits::Told told = waits.Ended(3);
        assert(told.first && !told.lengthy && !told.counted);
        assert(told.count == 1 && told.moments == 3 && told.longest == 3);
        // No wait in between changes nothing.
        assert(lines(waits.Ended(0)) == 0);
        // The second, just short of a line of its own.
        told = waits.Ended(99);
        assert(lines(told) == 0 && told.count == 2 && told.moments == 102 && told.longest == 99);
        // 100 moments and more: the line there was before.
        told = waits.Ended(100);
        assert(!told.first && told.lengthy && !told.counted);
        assert(told.count == 3 && told.moments == 202 && told.longest == 100);
        // The fourth to the ninth: nothing.
        for (int wait = 4; wait <= 9; ++wait)
        {
            told = waits.Ended(1);
            assert(lines(told) == 0 && told.count == uint64_t(wait));
        }
        // The tenth: the count, with the moments of all and the longest.
        told = waits.Ended(2);
        assert(!told.first && !told.lengthy && told.counted);
        assert(told.count == 10 && told.moments == 202 + 6 + 2 && told.longest == 100);
        // On to a hundred thousand, a wait a frame: a line at 100, 1000, 10000
        // and 100000 and at no other count.
        int counted = 0;
        for (uint64_t wait = 11; wait <= 100000; ++wait)
        {
            told = waits.Ended(1);
            assert(!told.first && !told.lengthy && told.count == wait);
            if (told.counted)
            {
                ++counted;
                assert(wait == 100 || wait == 1000 || wait == 10000 || wait == 100000);
            }
        }
        assert(counted == 4);
        assert(told.moments == 210 + (100000 - 10) && told.longest == 100);
        // A longer one later is the longest from then on.
        told = waits.Ended(4000);
        assert(told.lengthy && !told.first && !told.counted && told.longest == 4000 && told.count == 100001);
    }
    // A first wait that is a long one gets both lines; every run its own first.
    {
        Waits waits;
        Waits::Told told = waits.Ended(250);
        assert(told.first && told.lengthy && !told.counted && told.count == 1 && told.longest == 250);
        told = waits.Ended(250);
        assert(!told.first && told.lengthy && !told.counted && told.count == 2 && told.moments == 500);
    }
    // Four threads, 2500 waits each: one first, the count's lines at 10, 100,
    // 1000 and 10000 once each, and every wait counted.
    {
        Waits waits;
        std::atomic<int> firsts{ 0 }, counted{ 0 }, lengthy{ 0 };
        std::atomic<uint64_t> countedSum{ 0 }, most{ 0 };
        std::vector<std::thread> threads;
        for (int thread = 0; thread < 4; ++thread)
            threads.emplace_back([&] {
                for (int wait = 0; wait < 2500; ++wait)
                {
                    const Waits::Told told = waits.Ended(1);
                    if (told.first) ++firsts;
                    if (told.lengthy) ++lengthy;
                    if (told.counted) { ++counted; countedSum += told.count; }
                    uint64_t seen = most.load();
                    while (told.count > seen && !most.compare_exchange_weak(seen, told.count)) {}
                }
            });
        for (std::thread& thread : threads) thread.join();
        assert(firsts == 1 && lengthy == 0);
        assert(counted == 4 && countedSum == 10 + 100 + 1000 + 10000);
        assert(most == 10000);
        const Waits::Told told = waits.Ended(1);
        assert(told.count == 10001 && told.moments == 10001 && told.longest == 1);
    }

    std::puts("gate job: all checks passed");
    return 0;
}
