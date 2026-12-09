// Events, semaphores, mutants, timers and the waits on them: the kernel
// imports over objects.h's dispatcher.
#include <ppc_recomp_shared.h>
#include "../pacing_trace.h"
#include "kernel.h"
#include "objects.h"
#include "../guest.h"
#include "../env.h"
#include "../log.h"
#include "../crash.h"
#include "../diagnostics.h"
#ifdef MW2_SWITCH
#include "../switch/horizon.h"
#endif
#include <atomic>
#include <cstdio>
#include <mutex>
#include <vector>

using namespace kernel;

namespace
{
#if MW2_DIAGNOSTICS
    // A backtrace of a stalled thread ends in pthread_cond_wait and stops being
    // informative exactly where the question starts -- which handle, and who else
    // touches it. This records that, so the watchdog can name it.
    struct WaitRecord
    {
        std::atomic<uint32_t> handle{ 0 };      // 0 when the thread is running
        std::atomic<uint32_t> callers[4]{ 0, 0, 0, 0 };
        std::atomic<bool>     timed{ false };
        const char* thread = nullptr;
    };

    std::mutex g_waitLock;
    std::vector<WaitRecord*> g_waitRecords;

    WaitRecord& MyWait()
    {
        static thread_local WaitRecord* mine = [] {
            auto* w = new WaitRecord();
            w->thread = crash::CurrentThreadName();
            std::lock_guard g(g_waitLock);
            g_waitRecords.push_back(w);
            return w;
        }();
        return *mine;
    }

    struct Blocked
    {
        WaitRecord& w;
        Blocked(uint32_t handle, uint32_t lr, uint32_t r1, bool timed) : w(MyWait())
        {
            w.callers[0].store(lr, std::memory_order_relaxed);
            uint32_t frame = r1;
            for (int i = 1; i < 4 && frame; i++)
            {
                auto* ptr = GuestPtr<be32>(frame);
                if (!ptr) break;
                uint32_t nextFrame = uint32_t(*ptr);
                if (!nextFrame) break;
                auto* retPtr = GuestPtr<be32>(nextFrame - 8);
                if (!retPtr) break;
                w.callers[i].store(uint32_t(*retPtr), std::memory_order_relaxed);
                frame = nextFrame;
            }
            w.timed.store(timed, std::memory_order_relaxed);
            w.handle.store(handle, std::memory_order_release);
        }
        ~Blocked() { w.handle.store(0, std::memory_order_release); }
    };
#else
    struct Blocked { Blocked(uint32_t, uint32_t, uint32_t, bool) {} };
#endif

    const int64_t* ReadTimeout(uint32_t addr, int64_t& storage)
    {
        if (!addr) return nullptr;
        storage = int64_t(uint64_t(*GuestPtr<be64>(addr)));
        return &storage;
    }

    // What a wait on something that is not a dispatcher object -- a file, a
    // notification listener -- finds: it is always signalled.
    struct AlwaysSignalled : Dispatcher
    {
        bool Signalled(uintptr_t) const override { return true; }
    };
    AlwaysSignalled g_always;

    // The objects a wait names, resolved and kept alive for its length. Fixed
    // arrays: a vector's allocations here went through newlib's one heap lock.
    struct WaitList
    {
        std::shared_ptr<Object> keep[64];
        Dispatcher* objects[64];
        uint32_t count = 0;
        bool Add(std::shared_ptr<Object> object)
        {
            if (!object || count == 64) return false;
            auto* dispatcher = dynamic_cast<Dispatcher*>(object.get());
            objects[count] = dispatcher ? dispatcher : &g_always;
            keep[count++] = std::move(object);
            return true;
        }
    };

    // The largest wait NT allows: MAXIMUM_WAIT_OBJECTS.
    constexpr uint32_t kMaximumWaitObjects = 64;
}

PPC_FUNC(__imp__NtCreateEvent)
{
    // (Handle*, ObjectAttributes, EventType, InitialState): type 0 is a
    // notification event (manual reset), 1 a synchronization event.
    auto event = std::make_shared<Event>();
    event->manualReset = ctx.r5.u32 == 0;
    event->signalled = ctx.r6.u32 != 0;
    const uint32_t handle = InsertHandle(event, crash::CurrentThreadName(), uint32_t(ctx.lr));
    if (auto* out = GuestPtr<be32>(ctx.r3.u32)) *out = handle;
    LOGK("sync: NtCreateEvent handle %08X, manual=%d, init=%d (called from %08X by '%s')",
         handle, event->manualReset, event->signalled.load(), uint32_t(ctx.lr), crash::CurrentThreadName());
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

PPC_FUNC(__imp__NtSetEvent)
{
    std::shared_ptr<Object> hold;
    auto* event = LookupHandleFastAs<Event>(ctx.r3.u32, hold);
    if (!event) { ctx.r3.u64 = X_STATUS_INVALID_HANDLE; return; }
    const bool was = event->Set(crash::CurrentThreadName(), uint32_t(ctx.lr));
    if (auto* previous = GuestPtr<be32>(ctx.r4.u32)) *previous = was ? 1u : 0u;
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

PPC_FUNC(__imp__NtClearEvent)
{
    std::shared_ptr<Object> hold;
    auto* event = LookupHandleFastAs<Event>(ctx.r3.u32, hold);
    if (!event) { ctx.r3.u64 = X_STATUS_INVALID_HANDLE; return; }
    event->Reset(crash::CurrentThreadName(), uint32_t(ctx.lr));
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

// NtPulseEvent(handle, previous state*): what Black Ops III's job system
// wakes its workers with (sub_82157E08).
PPC_FUNC(__imp__NtPulseEvent)
{
    auto event = LookupHandleAs<Event>(ctx.r3.u32);
    if (!event) { ctx.r3.u64 = X_STATUS_INVALID_HANDLE; return; }
    const bool was = event->Pulse(crash::CurrentThreadName(), uint32_t(ctx.lr));
    if (auto* previous = GuestPtr<be32>(ctx.r4.u32)) *previous = was ? 1u : 0u;
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

PPC_FUNC(__imp__NtCreateMutant)
{
    // (Handle*, ObjectAttributes, InitialOwner)
    auto mutant = std::make_shared<Mutant>();
    if (ctx.r5.u32) { mutant->owner = CurrentThread(); mutant->depth = 1; }
    const uint32_t handle = InsertHandle(mutant);
    if (auto* out = GuestPtr<be32>(ctx.r3.u32)) *out = handle;
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

PPC_FUNC(__imp__NtReleaseMutant)
{
    // (Handle, PreviousCount*): the count is NT's signal state, one when free
    // and one less for every acquisition outstanding.
    auto mutant = LookupHandleAs<Mutant>(ctx.r3.u32);
    if (!mutant) { ctx.r3.u64 = X_STATUS_INVALID_HANDLE; return; }
    const int32_t depth = mutant->Release();
    if (auto* previous = GuestPtr<be32>(ctx.r4.u32)) *previous = uint32_t(1 - depth);
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

PPC_FUNC(__imp__NtCreateTimer)
{
    // (Handle*, ObjectAttributes, TimerType): 0 notification, 1 synchronization.
    auto timer = std::make_shared<Timer>();
    timer->manualReset = ctx.r5.u32 == 0;
    const uint32_t handle = InsertHandle(timer);
    if (auto* out = GuestPtr<be32>(ctx.r3.u32)) *out = handle;
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

namespace { std::atomic<uint32_t> g_timerRoutinesDropped{ 0 }; }

PPC_FUNC(__imp__NtSetTimerEx)
{
    // (Handle, DueTime*, ApcRoutine, ApcMode, ApcContext, Resume, PeriodMs, 0)
    auto timer = LookupHandleAs<Timer>(ctx.r3.u32);
    if (!timer) { ctx.r3.u64 = X_STATUS_INVALID_HANDLE; return; }
    if (!ctx.r4.u32) { ctx.r3.u64 = X_STATUS_INVALID_PARAMETER; return; }
    // A completion routine would be queued to the thread that set the timer.
    // Nothing in either title passes one; say so if that changes.
    if (ctx.r5.u32 && g_timerRoutinesDropped++ == 0)
        LOGW("NtSetTimerEx: timer %08X has a completion routine %08X, which is not called",
             ctx.r3.u32, ctx.r5.u32);
    SetTimer(timer, int64_t(uint64_t(*GuestPtr<be64>(ctx.r4.u32))), ctx.r9.u32);
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

PPC_FUNC(__imp__NtCancelTimer)
{
    // (Handle, CurrentState*)
    auto timer = LookupHandleAs<Timer>(ctx.r3.u32);
    if (!timer) { ctx.r3.u64 = X_STATUS_INVALID_HANDLE; return; }
    const bool was = CancelTimer(timer);
    if (auto* state = GuestPtr<be32>(ctx.r4.u32)) *state = was ? 1u : 0u;
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

PPC_FUNC(__imp__NtWaitForSingleObjectEx)
{
    // (Handle, WaitMode, Alertable, Timeout*). An alertable wait is a delivery
    // point for user APCs, and asynchronous reads only transfer when their APC
    // runs -- so skipping delivery here can leave the title reading a buffer
    // nothing ever filled. Only the thread itself queues its APCs, so none can
    // arrive once it is asleep.
    if (ctx.r5.u32 && kernel::DeliverUserApcs(ctx)) { ctx.r3.u64 = X_STATUS_USER_APC; return; }
    std::shared_ptr<Object> hold;
    Object* object = LookupHandleFast(ctx.r3.u32, hold);
    if (!object) { ctx.r3.u64 = X_STATUS_INVALID_HANDLE; return; }
    auto* dispatcher = dynamic_cast<Dispatcher*>(object);
    Dispatcher* const objects[1] = { dispatcher ? dispatcher : &g_always };
    int64_t storage;
    const int64_t* timeout = ReadTimeout(ctx.r6.u32, storage);
    Blocked blocked(ctx.r3.u32, uint32_t(ctx.lr), ctx.r1.u32, timeout != nullptr);
    if (pacing::On()) { pacing::Note(pacing::kKernelWait, uint32_t(ctx.lr)); pacing::NoteCallers(ctx.r1.u32); }
    ctx.r3.u64 = Wait(objects, 1, false, timeout);
    if (pacing::On()) pacing::Note(pacing::kKernelWaitEnd);
}

std::string kernel::DescribeHandle(uint32_t handle)
{
    char text[256];
    auto obj = LookupHandle(handle);
    if (!obj)
        std::snprintf(text, sizeof text, "%08X is no handle (a Ke wait names its object's header)", handle);
    else if (auto* ev = dynamic_cast<Event*>(obj.get()))
        std::snprintf(text, sizeof text,
                      "handle %08X is Event [manual=%d, sig=%d, sets=%u, resets=%u, created by '%s' @ %08X, last set"
                      " by '%s' @ %08X]",
                      handle, ev->manualReset, ev->signalled.load(), ev->setCounter.load(), ev->resetCounter.load(),
                      ev->creatorThread ? ev->creatorThread : "?", ev->creatorLr,
                      ev->lastSignalerThread.load() ? ev->lastSignalerThread.load() : "none",
                      ev->lastSignalerLr.load());
    else
        std::snprintf(text, sizeof text, "handle %08X is %s [created by '%s' @ %08X]", handle, obj->TypeName(),
                      obj->creatorThread ? obj->creatorThread : "?", obj->creatorLr);
    return text;
}

size_t kernel::CopyWaits(WaitCopy* out, size_t most)
{
    size_t count = 0;
#if MW2_DIAGNOSTICS
    std::lock_guard g(g_waitLock);
    for (const WaitRecord* w : g_waitRecords)
    {
        if (count == most) break;
        const uint32_t handle = w->handle.load(std::memory_order_acquire);
        if (!handle) continue;
        WaitCopy& c = out[count++];
        c.thread = w->thread;
        c.handle = handle;
        for (int i = 0; i < 4; i++) c.callers[i] = w->callers[i].load(std::memory_order_relaxed);
        c.timed = w->timed.load(std::memory_order_relaxed);
    }
#else
    (void)out;
    (void)most;
#endif
    return count;
}

// Only useful once something has stopped, so the watchdog and the fault
// handler are the callers.
void kernel::ReportWaits()
{
#if MW2_DIAGNOSTICS
    std::lock_guard g(g_waitLock);
    bool any = false;
    for (const WaitRecord* w : g_waitRecords)
    {
        const uint32_t handle = w->handle.load(std::memory_order_acquire);
        if (!handle) continue;
        if (!any) LOGW("sync: ---- threads blocked in a wait ----");
        any = true;
        LOGW("sync: %-25s waiting on handle %08X%s, stack: %08X -> %08X -> %08X -> %08X",
             w->thread ? w->thread : "(unnamed)", handle,
             w->timed.load(std::memory_order_relaxed) ? " (timeout)" : " (forever)",
             w->callers[0].load(std::memory_order_relaxed),
             w->callers[1].load(std::memory_order_relaxed),
             w->callers[2].load(std::memory_order_relaxed),
             w->callers[3].load(std::memory_order_relaxed));
        if (LookupHandle(handle)) LOGW("sync:   -> %s", DescribeHandle(handle).c_str());
    }
    if (any) LOGW("sync: --------------------------------");
#endif
}

PPC_FUNC(__imp__NtWaitForMultipleObjectsEx)
{
    // (Count, Handles*, WaitType, WaitMode, Alertable, Timeout*). WaitType 0
    // waits for all of them, 1 for any. A loader thread waits here for "work
    // or shutdown", so this is an APC delivery point as the single wait is.
    const uint32_t count = ctx.r3.u32;
    auto* handles = GuestPtr<be32>(ctx.r4.u32);
    if (ctx.r7.u32 && kernel::DeliverUserApcs(ctx)) { ctx.r3.u64 = X_STATUS_USER_APC; return; }
    if (!handles || !count || count > kMaximumWaitObjects)
    { ctx.r3.u64 = X_STATUS_INVALID_PARAMETER; return; }
    WaitList list;
    for (uint32_t i = 0; i < count; i++)
        if (!list.Add(LookupHandle(handles[i]))) { ctx.r3.u64 = X_STATUS_INVALID_HANDLE; return; }
    int64_t storage;
    const int64_t* timeout = ReadTimeout(ctx.r8.u32, storage);
    Blocked blocked(handles[0], uint32_t(ctx.lr), ctx.r1.u32, timeout != nullptr);
    if (pacing::On()) { pacing::Note(pacing::kKernelWait, uint32_t(ctx.lr)); pacing::NoteCallers(ctx.r1.u32); }
    ctx.r3.u64 = Wait(list.objects, count, ctx.r5.u32 == 0, timeout);
    if (pacing::On()) pacing::Note(pacing::kKernelWaitEnd);
}

PPC_FUNC(__imp__KeSetEvent)
{
#ifdef MW2_SWITCH
    const horizon::MixerStep step(horizon::MixerStepId::kSetEvent);
#endif
    // (Event, Increment, Wait): returns the previous state.
    auto event = ObjectAtAs<Event>(ctx.r3.u32);
    ctx.r3.u64 = event && event->Set(crash::CurrentThreadName(), uint32_t(ctx.lr)) ? 1 : 0;
}

PPC_FUNC(__imp__KeResetEvent)
{
    auto event = ObjectAtAs<Event>(ctx.r3.u32);
    ctx.r3.u64 = event && event->Reset(crash::CurrentThreadName(), uint32_t(ctx.lr)) ? 1 : 0;
}

PPC_FUNC(__imp__KeWaitForSingleObject)
{
    // (Object, WaitReason, WaitMode, Alertable, Timeout*)
    if (ctx.r6.u32 && kernel::DeliverUserApcs(ctx)) { ctx.r3.u64 = X_STATUS_USER_APC; return; }
    WaitList list;
    if (!list.Add(ObjectAt(ctx.r3.u32))) { ctx.r3.u64 = X_STATUS_INVALID_PARAMETER; return; }
    int64_t storage;
    const int64_t* timeout = ReadTimeout(ctx.r7.u32, storage);
    Blocked blocked(ctx.r3.u32, uint32_t(ctx.lr), ctx.r1.u32, timeout != nullptr);
    if (pacing::On()) { pacing::Note(pacing::kKernelWait, uint32_t(ctx.lr)); pacing::NoteCallers(ctx.r1.u32); }
    ctx.r3.u64 = Wait(list.objects, 1, false, timeout);
    if (pacing::On()) pacing::Note(pacing::kKernelWaitEnd);
}

// KeWaitForMultipleObjects(Count, Object[], WaitType, WaitReason, WaitMode,
//                          Alertable, Timeout*, WaitBlockArray)
// XAudio2's mixer hands its work to a thread of its own and waits here for
// either "done" or "stop", so the wait type and the index returned both matter.
PPC_FUNC(__imp__KeWaitForMultipleObjects)
{
#ifdef MW2_SWITCH
    const horizon::MixerStep step(horizon::MixerStepId::kWaitObjects);
#endif
    const uint32_t count = ctx.r3.u32;
    auto* objects = GuestPtr<be32>(ctx.r4.u32);
    if (ctx.r8.u32 && kernel::DeliverUserApcs(ctx)) { ctx.r3.u64 = X_STATUS_USER_APC; return; }
    if (!objects || !count || count > kMaximumWaitObjects)
    { ctx.r3.u64 = X_STATUS_INVALID_PARAMETER; return; }
    WaitList list;
    for (uint32_t i = 0; i < count; i++)
        if (!list.Add(ObjectAt(objects[i]))) { ctx.r3.u64 = X_STATUS_INVALID_PARAMETER; return; }
    int64_t storage;
    const int64_t* timeout = ReadTimeout(ctx.r9.u32, storage);
    Blocked blocked(objects[0], uint32_t(ctx.lr), ctx.r1.u32, timeout != nullptr);
    if (pacing::On()) { pacing::Note(pacing::kKernelWait, uint32_t(ctx.lr)); pacing::NoteCallers(ctx.r1.u32); }
    ctx.r3.u64 = Wait(list.objects, count, ctx.r5.u32 == 0, timeout);
    if (pacing::On()) pacing::Note(pacing::kKernelWaitEnd);
}

PPC_FUNC(__imp__KeInitializeSemaphore)
{
    // (Semaphore, Count, Limit), written into the header as the kernel does;
    // the wait list pointing at itself makes it a new object.
    const uint32_t address = ctx.r3.u32;
    *GuestPtr<uint8_t>(address) = 5;
    *GuestPtr<be32>(address + 4) = ctx.r4.u32;
    *GuestPtr<be32>(address + 8) = address + 8;
    *GuestPtr<be32>(address + 12) = address + 8;
    *GuestPtr<be32>(address + 16) = ctx.r5.u32;
    ObjectAt(address);
}

PPC_FUNC(__imp__KeReleaseSemaphore)
{
    // (Semaphore, Increment, Adjustment, Wait): returns the previous count.
    auto semaphore = ObjectAtAs<Semaphore>(ctx.r3.u32);
    ctx.r3.u64 = semaphore ? uint32_t(semaphore->Release(int32_t(ctx.r5.u32))) : 0u;
}

// NT semaphore handles share the same dispatcher object implementation as
// KeInitializeSemaphore/KeReleaseSemaphore. Nt* callers address the object by
// handle, while Ke* callers address its guest dispatcher header.
PPC_FUNC(__imp__NtCreateSemaphore)
{
    // NtCreateSemaphore(Handle*, ObjectAttributes*, InitialCount, MaximumCount):
    // this console's has no access mask, unlike Windows'. CreateSemaphore
    // passes (out, attributes or 0, initial, maximum) in r3 to r6 in Modern
    // Warfare 3's executable and in Advanced Warfare's, whose XAudio2 makes
    // one for its worker threads before it has a mastering voice.
    auto* out = GuestPtr<be32>(ctx.r3.u32);
    const int32_t initialCount = int32_t(ctx.r5.u32);
    const int32_t maximumCount = int32_t(ctx.r6.u32);
    if (!out || initialCount < 0 || maximumCount <= 0 || initialCount > maximumCount)
    {
        ctx.r3.u64 = X_STATUS_INVALID_PARAMETER;
        return;
    }

    auto semaphore = std::make_shared<Semaphore>();
    semaphore->count = initialCount;
    semaphore->limit = maximumCount;
    *out = InsertHandle(semaphore);
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

PPC_FUNC(__imp__NtReleaseSemaphore)
{
    // NtReleaseSemaphore(Handle, ReleaseCount, PreviousCount*).
    auto semaphore = LookupHandleAs<Semaphore>(ctx.r3.u32);
    const int32_t releaseCount = int32_t(ctx.r4.u32);
    if (!semaphore)
    {
        ctx.r3.u64 = X_STATUS_INVALID_HANDLE;
        return;
    }
    if (releaseCount <= 0)
    {
        ctx.r3.u64 = X_STATUS_INVALID_PARAMETER;
        return;
    }

    bool limitExceeded = false;
    const int32_t previousCount = semaphore->Release(releaseCount, &limitExceeded);
    if (limitExceeded)
    {
        ctx.r3.u64 = 0xC0000047u; // STATUS_SEMAPHORE_LIMIT_EXCEEDED
        return;
    }
    if (auto* previous = GuestPtr<be32>(ctx.r5.u32)) *previous = uint32_t(previousCount);
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

PPC_FUNC(__imp__NtClose)
{
    ctx.r3.u64 = CloseHandle(ctx.r3.u32) ? X_STATUS_SUCCESS : X_STATUS_INVALID_HANDLE;
}

PPC_FUNC(__imp__NtDuplicateObject)
{
    auto object = LookupHandle(ctx.r3.u32);
    auto* out = GuestPtr<be32>(ctx.r4.u32);
    if (!object) { ctx.r3.u64 = X_STATUS_INVALID_HANDLE; return; }
    if (out) *out = InsertHandle(object);
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

PPC_FUNC(__imp__ObReferenceObjectByHandle)
{
    // (Handle, ObjectType, Object*): the object's dispatcher header, which the
    // Ke* calls take. The title references each thread it creates this way to
    // set its priority and start it.
    //
    // The title's GetCurrentThread() is (HANDLE)-2, NT's own name for the
    // calling thread (-1 is the process's), and Bink asks it for the priority
    // of the thread that opens a film, to set its own threads' relative to it.
    // Unanswered, GetThreadPriority says 0x7FFFFFFF (its error) and Bink's
    // sums come out as the extremes: its film decoders ("BinkAsy2", "BinkAsy5")
    // at time critical, the sound's own priority on Horizon, where on the cores
    // they share with the audio mixer the mixer started its frames 8 to 12 ms
    // late while a film played (Induction's loading screen and title card);
    // "Bink Snd" and "Bink IO", the threads that carry a film's sound and read
    // its file, at the lowest priority the game has, under the loader. So -2
    // is answered as the calling thread: every title call that names its own
    // thread by it takes effect, and the film's threads sit one step above the
    // title's others, under the runtime's. MW2_SELF_HANDLE=0 leaves it
    // unanswered, as before. Said once either way, the first time it is asked.
    //
    // -1, the process's, has always been answered here as the calling thread
    // (the two were taken for each other), and still is.
    static const bool selfHandle = [] {
        const char* asked = env::Text("MW2_SELF_HANDLE");
        return !(asked && asked[0] == '0' && !asked[1]);
    }();
    auto* out = GuestPtr<be32>(ctx.r5.u32);
    uint32_t header = 0;
    const bool self = ctx.r3.u32 == kCurrentThreadHandle;
    if (ctx.r3.u32 == kCurrentProcessHandle || (selfHandle && self))
        header = *GuestPtr<be32>(ctx.r13.u32 + 256);   // KPCR.CurrentThread
    else
        header = HeaderOf(LookupHandle(ctx.r3.u32));
    static std::atomic<bool> s_said{ false };
    if (self && !s_said.exchange(true, std::memory_order_relaxed))
        LOGI("kernel: the title names its own thread by (HANDLE)-2 (from %08X): %s", uint32_t(ctx.lr),
             selfHandle ? "answered as the calling thread (MW2_SELF_HANDLE=0 leaves it unanswered)"
                        : "not answered (MW2_SELF_HANDLE=0)");
    if (out) *out = header;
    ctx.r3.u64 = header ? X_STATUS_SUCCESS : X_STATUS_INVALID_HANDLE;
}

PPC_FUNC(__imp__ObDereferenceObject) { ctx.r3.u64 = X_STATUS_SUCCESS; }
PPC_FUNC(__imp__ObCreateSymbolicLink) { ctx.r3.u64 = X_STATUS_SUCCESS; }
PPC_FUNC(__imp__ObDeleteSymbolicLink) { ctx.r3.u64 = X_STATUS_SUCCESS; }
