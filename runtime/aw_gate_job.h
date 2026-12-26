// How a job of Advanced Warfare's campaign takes a lock on the worker the
// database thread waits for (aw_gate_job.cpp, where the stall is described).
//
// The title puts its first job worker and its database thread on one hardware
// thread, 1, and has them take turns by an event, the gate: the worker opens
// it while it has nothing to do and closes it before it runs a job, and the
// database thread, after every block it reads, waits at it for as long as it
// takes. The title's own wait on that hardware thread (sub_825C2790) opens
// the gate, sleeps a moment and closes it again. A wait for a critical
// section does not, and when the lock's owner is itself waiting for the
// database thread the worker does not open the gate again.
//
// So on that hardware thread the lock is tried and not waited for, and
// between two tries the worker waits the title's moment, which opens the
// gate. The job then runs as the title wrote it, with the lock already its
// thread's. On every other hardware thread nothing changes: the title's code
// sets the gate only on hardware thread 1.
//
// What the log is told of the waits is decided here too and written by the
// hook: few enough lines that a series of console runs can show the rule at
// work, or a wait that never ends, and never a line a frame.
//
// No title's memory is touched here: the rule runs on a PC with a lock and
// threads of its own (tests/gate_job_test.cpp).
#pragma once

#include <cstdint>
#include <mutex>

namespace aw::gate_job
{
    constexpr uint32_t kGatedProcessor = 1;    // the hardware thread the database thread shares

    constexpr uint64_t kStillWaitingFrom = 1000;   // moments: a wait that goes on gets its first line here
    constexpr unsigned kWorthALine = 100;          // moments: a tenth of a second and more
    constexpr uint64_t kCountedFrom = 10;          // waits: their count gets its first line here

    // Whether `n` is a power of ten and at least `least`.
    constexpr bool PowerOfTenFrom(uint64_t n, uint64_t least)
    {
        if (n == 0 || n < least) return false;
        while (n % 10 == 0) n /= 10;
        return n == 1;
    }

    // Whether a wait that is still going on gets a line after its `moments`th
    // moment: at 1000 and at each further power of ten, so at most 17 lines
    // however long it lasts.
    constexpr bool StillWaitingLine(uint64_t moments) { return PowerOfTenFrom(moments, kStillWaitingFrom); }

    // The waits of one moment and more in one run of the program, and which
    // lines the one that just ended gets. Any thread may call it.
    class Waits
    {
    public:
        struct Told
        {
            bool first = false;        // the run's first wait
            bool lengthy = false;      // kWorthALine moments and more
            bool counted = false;      // the count has reached 10, 100, 1000, ...
            uint64_t count = 0;        // the waits so far, this one among them
            uint64_t moments = 0;      // in all of them
            unsigned longest = 0;      // of them, in moments
        };

        // A job got its lock after `moments` moments. None is no wait: it is
        // not counted and gets no line.
        Told Ended(unsigned moments)
        {
            Told told;
            if (moments == 0) return told;
            std::lock_guard<std::mutex> hold(mutex_);
            ++count_;
            moments_ += moments;
            if (moments > longest_) longest_ = moments;
            told.first = count_ == 1;
            told.lengthy = moments >= kWorthALine;
            told.counted = PowerOfTenFrom(count_, kCountedFrom);
            told.count = count_;
            told.moments = moments_;
            told.longest = longest_;
            return told;
        }

    private:
        std::mutex mutex_;
        uint64_t count_ = 0;
        uint64_t moments_ = 0;
        unsigned longest_ = 0;
    };

    // Runs `job` on the hardware thread `processor`. On the gated one the
    // lock is taken first by `tryEnter`, with `moment` between two tries, and
    // given back by `leave` after the job; the answer is how many moments it
    // waited. Elsewhere the job runs alone and the answer is 0.
    template<class TryEnter, class Leave, class Moment, class Job>
    unsigned Run(uint32_t processor, TryEnter&& tryEnter, Leave&& leave, Moment&& moment, Job&& job)
    {
        if (processor != kGatedProcessor)
        {
            job();
            return 0;
        }
        unsigned moments = 0;
        while (!tryEnter())
        {
            moment();
            ++moments;
        }
        job();
        leave();
        return moments;
    }
}
