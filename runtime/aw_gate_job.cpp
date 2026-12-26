// Advanced Warfare's campaign: the Lua collection job does not wait for the
// menus' lock with the database thread's gate shut.
//
// A Save and Quit sometimes stopped on the loading screen for good (4 of 116
// runs on the Switch). One such run's thread dump shows a cycle made of the
// title's own objects, and of nothing this runtime adds:
//
//   * The main thread is in the menus' Lua with their lock held (critical
//     section 43 of the title's table, 844AEE34) and asks for an asset the
//     database thread has not loaded yet. It waits for it in the title's
//     loop: a remote screen update, a millisecond's sleep, again.
//   * The database thread, after each block it reads, sets the workers'
//     event, yields, and -- being on hardware thread 1 -- waits without a
//     limit for the gate (sub_8241FF70). It holds critical section 32 of the
//     same table, which the thread closing the loading movie waits for.
//   * The gate is opened only by threads on that hardware thread. One is
//     the job worker there (sub_825E1870, only when its argument is 2): it
//     sets it when it has no job and clears it before it runs one. The
//     others are the title's wait below (sub_825C2790, and the same lines
//     twice inside sub_825C2940), which sets it only when the processor byte
//     is 1.
//   * That worker is in job 34, the menus' Lua collection (sub_821C8D78),
//     which the main thread queues once a frame, and the job's first act is
//     to wait for the menus' lock.
//
// Nothing in that needs the Switch. The title sets no time limit on the
// enter of a critical section or on the wait at the gate, and this runtime
// adds none (kernel/sync.cpp), so the same four states would stay stuck on
// the console too.
//
// How often they come about there is not known. What follows is a reading of
// the code that nothing measures -- how often that worker takes job 34 has
// not been counted on either machine. By that reading they are less likely
// on the console: the job goes to whichever of three workers takes it first;
// the other two have a hardware thread each, while this one shares its own
// with the database thread, which is busy exactly when the main thread can be
// waiting for it, and it clears the gate and yields before it looks for a
// job. Here every thread of the title has a core to run on or waits for one
// like any other.
//
// The title has a wait for a thread on that hardware thread: sub_825C2790
// opens the gate, sleeps a moment and closes it. It has one direct caller,
// sub_825C2808, a wait for a queue, and sub_825C2940 has the same lines twice
// in itself; which jobs reach those is not shown. A wait for a critical
// section does not go through it. So on hardware thread 1 this job takes the
// menus' lock by trying it, with that moment between two tries
// (aw_gate_job.h), and then runs as the title wrote it: its own entry of the
// lock is a second one by the thread that has it. The database thread goes on
// as it does beside an idle worker, the main thread gets its asset and gives
// the lock back, and the collection runs then. On the other workers the job
// is untouched.
//
// Only this job has been seen waiting for a lock there, and in one dump:
// three of the four stalls have none, and may be this cycle or another. Only
// it is changed. Other jobs reach waiting enters of other critical sections
// (41, 38 and 16 of the table, by a scan of the dispatcher's callees to depth
// 3); whether their owners can wait for the database thread is not shown, and
// they are left as they are. The multiplayer executable has the same engine
// and no entry in title.h.
//
// The log is told of the waits, in a bounded number of lines that
// aw_gate_job.h decides: one while a wait is at its 1000th moment and at each
// further power of ten, so that a wait that never ends is seen; one for the
// run's first wait of a moment or more; one for a wait of 100 moments or
// more; and one with the count of waits when it reaches 10, 100, 1000, ...
#include <ppc_recomp_shared.h>
#include "title.h"
#include "guest.h"
#include "log.h"
#include "aw_gate_job.h"

#ifdef T_LUI_CollectJob

GUEST_HOOK(T_LUI_CollectJob)
{
    constexpr uint32_t kProcessorOffset = 268;      // KPCR.CurrentProcessorNumber, as the title reads it
    static aw::gate_job::Waits waits;               // of this run of the program

    const uint64_t argument = ctx.r3.u64;
    const uint64_t caller = ctx.lr;
    uint64_t waiting = 0;
    const unsigned moments = aw::gate_job::Run(*GuestPtr<uint8_t>(ctx.r13.u32 + kProcessorOffset),
        [&] {
            ctx.r3.u64 = T_CRITSECT_LUI;
            GUEST_FUNC(T_Sys_TryEnterCriticalSection)(ctx, base);
            return ctx.r3.u32 != 0;
        },
        [&] {
            ctx.r3.u64 = T_CRITSECT_LUI;
            GUEST_FUNC(T_Sys_LeaveCriticalSection)(ctx, base);
        },
        [&] {
            GUEST_FUNC(T_Job_WaitAMoment)(ctx, base);
            if (aw::gate_job::StillWaitingLine(++waiting))
                LOGI("lui: the collection job is still waiting for the menus' lock after %llu moments",
                     (unsigned long long)waiting);
        },
        [&] {
            ctx.r3.u64 = argument;
            ctx.lr = caller;
            GUEST_ORIG(T_LUI_CollectJob)(ctx, base);
        });
    const aw::gate_job::Waits::Told told = waits.Ended(moments);
    if (told.lengthy)
        LOGI("lui: the collection job waited %u moments for the menus' lock with the database thread's gate open",
             moments);
    if (told.first)
        LOGI("lui: the collection job's first wait for the menus' lock in this run took %u moments", moments);
    if (told.counted)
        LOGI("lui: the collection job has waited for the menus' lock %llu times in this run, %llu moments in all, "
             "%u the longest",
             (unsigned long long)told.count, (unsigned long long)told.moments, told.longest);
}

#endif
