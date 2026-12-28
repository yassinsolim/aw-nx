// MW2_JOB_NAP=<microseconds>: how long the engine's job worker sleeps where
// the lowest job type with work waiting is closed for now and its scan can
// find nothing until another thread opens it (switch/job_nap.sh puts the call
// there). The console's worker scans again at once, on a hardware thread it
// has to itself; here that is a third of one of the three cores a game has.
// Unset is 100; 0 scans again at once.
#include "job_nap.h"
#include "../env.h"
#include "../log.h"

#include <atomic>
#include <switch.h>

namespace
{
    std::atomic<bool> g_on{ true };

    s64 NapNs()
    {
        static const s64 ns = [] {
            const uint64_t us = env::Number("MW2_JOB_NAP", 100);
            if (us) LOGI("jobs: the worker sleeps %llu us before it scans a closed job type again (MW2_JOB_NAP)",
                         static_cast<unsigned long long>(us));
            else LOGI("jobs: the worker scans a closed job type without a pause (MW2_JOB_NAP=0)");
            return s64(us) * 1000;
        }();
        return ns;
    }
}

void job_nap::Set(bool on) { g_on.store(on, std::memory_order_relaxed); }

extern "C" void mw2_job_nap()
{
    const s64 ns = NapNs();
    if (ns && g_on.load(std::memory_order_relaxed)) svcSleepThread(ns);
}
