// Guest threads. Each gets a host thread, its own guest stack, its own KPCR
// block for r13, and its own PPCContext.
#include <ppc_recomp_shared.h>
#include "kernel.h"
#include "objects.h"
#include "../guest.h"
#include "../log.h"
#include "../env.h"
#include "../crash.h"
#include "../platform.h"
#include "../title.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <algorithm>
#include <cstdio>
#include <memory>
#include <utility>
#include <string>
#include <unordered_map>
#include <vector>

using namespace kernel;

namespace
{
    constexpr uint32_t kDefaultStackSize = 512u * 1024u;

    // The host stack a guest thread runs on. It carries the recompiled
    // functions' frames, which are the guest's, and the guest's are large --
    // this is not the guest stack (kDefaultStackSize, allocated in guest
    // memory), it is the host's own. 8 MB matches what a Linux desktop build
    // gets for free and is what an Android one has to ask for.
    constexpr size_t kHostStackSize = 8u * 1024u * 1024u;

    // The main thread is id 1 (main.cpp); the first thread the title creates is
    // XAudio2's mixer, and game code that runs from its voice callbacks must
    // not pass the title's "is this the main thread" checks.
    std::atomic<uint32_t> g_nextThreadId{ 2 };   // the main thread is 1

    // The cores for a thread the title has on that processor of the console.
    platform::ThreadAffinityRole RoleOn(uint8_t processor)
    {
        return (T_FRAME_PROCESSORS >> processor) & 1 ? platform::ThreadAffinityRole::PerformanceCore
                                                      : platform::ThreadAffinityRole::SpareCore;
    }

    // The title's threads that feed a film's sound, by the names it gives them
    // (RtlRaiseException, exceptions.cpp). Bink asks for its own threads'
    // priorities relative to the thread that opens a film, which on Horizon
    // is the difference between a sound thread that runs when it is wanted
    // and one that waits behind the loader (docs/audio.md): they are raised
    // to the sound's own priority whatever they asked for (MW2_AUDIO_THREADS=0
    // leaves them as asked).
    constexpr int32_t kSoundIncrement = 16;          // time critical: the sound's priority (platform::GuestThreadPriority)

    bool FeedsSound(const std::string& name) { return name == "Bink Snd" || name == "Bink IO"; }

    bool SoundThreadsRaised()
    {
        static const bool on = env::Number("MW2_AUDIO_THREADS", 1) != 0;
        return on;
    }

    struct GuestThread;
    // The guest thread this host thread is; null for any other (the main
    // thread, the audio mixer's).
    thread_local GuestThread* t_self = nullptr;

    std::mutex g_registryLock;
    std::unordered_map<uint32_t, std::weak_ptr<GuestThread>> g_registry;   // by the guest's thread id

    // Signalled once it has exited, which is what a wait on a thread waits for.
    struct GuestThread : Dispatcher
    {
        uint32_t threadId = 0;
        uint32_t xapiStartup = 0;
        uint32_t startAddress = 0;
        uint32_t startContext = 0;
        uint32_t stackBase = 0;
        uint32_t pcr = 0;
        std::atomic<uint8_t> processor{ 0 };
        std::atomic<uint32_t> hostThread{ 0 };   // platform::ThreadId, once it runs
        std::atomic<uintptr_t> hostHandle{ 0 };  // platform::ThreadHandle, once it runs
        std::atomic<int32_t> priority{ 0 };      // KeSetBasePriorityThread's increment
        // What the thread's name puts under what the title asked: 0 none.
        std::atomic<int32_t> floor{ 0 };
        // The increment the host thread runs at: what was asked, or the floor.
        int32_t Increment() const
        {
            const int32_t asked = priority.load(), least = floor.load();
            return least ? std::max(asked, least) : asked;
        }

        // The title named this thread. A name that is a film's sound's raises
        // it (kSoundIncrement), now if it runs and when it starts if not.
        void Named(const std::string& given)
        {
            if (!SoundThreadsRaised() || !FeedsSound(given)) return;
            floor.store(kSoundIncrement);
            if (const uintptr_t handle = hostHandle.load()) platform::GuestThreadPriority(Increment(), handle);
            LOGI("audio: guest thread %u (\"%s\") feeds a film's sound and runs at the sound's priority (it asked %+d)",
                 threadId, given.c_str(), priority.load());
        }

        bool exited = false;      // under the dispatcher lock
        Event resumeGate;         // signalled when the thread may run

        const char* TypeName() const override { return "thread"; }
        bool Signalled(uintptr_t) const override { return exited; }

        // The host thread holds the object for as long as it runs.
        //
        // Not std::thread: the recompiled code puts the guest's frames on the
        // host stack, and the host's default is not always enough for them.
        // 8 MB is what glibc gives a thread anyway, so only bionic notices
        // the difference (platform::StartThread).
        static void Launch(const std::shared_ptr<GuestThread>& thread)
        {
            // The host thread owns this reference and drops it on the way out.
            auto* held = new std::shared_ptr<GuestThread>(thread);
            char label[48];
            std::snprintf(label, sizeof label, "guest thread %u (routine %08X)", thread->threadId,
                          thread->startAddress);
            const bool started = platform::StartThread(
                [](void* raw)
                {
                    std::unique_ptr<std::shared_ptr<GuestThread>> owner(
                        static_cast<std::shared_ptr<GuestThread>*>(raw));
                    (*owner)->Body();
                },
                held, kHostStackSize, label);
            if (!started)
            {
                delete held;
                LOGE("kernel: a guest thread could not be started");
            }
        }

        void Exit()
        {
            std::lock_guard held(DispatcherLock());
            exited = true;
            Wake();
        }

        void Body()
        {
            Dispatcher* gate = &resumeGate;
            Wait(&gate, 1, false, nullptr);
            hostThread = platform::ThreadId();
            t_self = this;
            platform::SetThreadAffinity(RoleOn(processor));
            platform::GuestThreadPriority();
            // The title may have set its priority while it was suspended.
            hostHandle = platform::ThreadHandle();
            if (const int32_t asked = Increment()) platform::GuestThreadPriority(asked, 0);

            // ExCreateThread's fourth argument is XAPI's thread-startup shim, and the
            // kernel enters that rather than the routine: it installs the per-thread state
            // -- notably the TLS array the KPCR points at, out of which the CRT and zlib
            // allocate -- and then calls the routine. Jumping straight to the routine
            // leaves every allocation from a created thread reading an empty pool.
            const bool viaShim = xapiStartup != 0;
            uint32_t entry = viaShim ? xapiStartup : startAddress;

            PPCFunc* fn = kernel::GuestFunction(entry);
            if (!fn)
            {
                LOGE("thread %u: no recompiled function at %08X", threadId, entry);
                Exit();
                return;
            }

            PPCContext ctx{};
            std::memset(&ctx, 0, sizeof(ctx));
            ctx.r1.u32 = (stackBase + kDefaultStackSize - 0x100) & ~0xFu;
            ctx.r13.u32 = pcr;
            if (viaShim) { ctx.r3.u32 = startAddress; ctx.r4.u32 = startContext; }
            else         { ctx.r3.u32 = startContext; }
            ctx.fpscr.loadFromHost();

            char label[64];
            std::snprintf(label, sizeof label, "guest thread %u (routine %08X)", threadId, startAddress);
            crash::RegisterThread(label);

            fn(ctx, guest::Base());
            LOGK("thread %u returned", threadId);
            crash::UnregisterThread();
            Exit();
        }
    };
}

uint32_t kernel::NewThreadId() { return g_nextThreadId++; }

PPC_FUNC(__imp__ExCreateThread)
{
    auto* handleOut  = GuestPtr<be32>(ctx.r3.u32);
    uint32_t stackSize = ctx.r4.u32 ? ctx.r4.u32 : kDefaultStackSize;
    auto* threadIdOut = GuestPtr<be32>(ctx.r5.u32);
    uint32_t xapiStartup  = ctx.r6.u32;
    uint32_t startAddress = ctx.r7.u32;
    uint32_t startContext = ctx.r8.u32;
    uint32_t creationFlags = ctx.r9.u32;

    if (startAddress < PPC_CODE_BASE || startAddress >= PPC_CODE_BASE + PPC_CODE_SIZE)
    {
        LOGW("ExCreateThread: start address %08X is not guest code", startAddress);
        ctx.r3.u64 = X_STATUS_INVALID_PARAMETER;
        return;
    }

    auto t = std::make_shared<GuestThread>();
    t->threadId = g_nextThreadId++;
    t->xapiStartup = xapiStartup;
    t->startAddress = startAddress;
    t->startContext = startContext;
    t->stackBase = kernel::AllocateGuest(std::max(stackSize, kDefaultStackSize), 0x1000);

    t->pcr = kernel::CreateThreadBlock(t->threadId);
    if (!t->stackBase || !t->pcr) { ctx.r3.u64 = X_STATUS_NO_MEMORY; return; }

    // The top byte of the flags is a mask naming the hardware thread to start
    // on (one bit; Xenia's GetFakeCpuNumber). XAudio2 creates one mixing thread
    // per processor it was given and each waits, by processor number, for the
    // others to check in -- with every thread reporting 0 that barrier never
    // completes and the mixer stalls after its first frame.
    if (const uint32_t mask = creationFlags >> 24)
    {
        t->processor = uint8_t(__builtin_ctz(mask));
        *GuestPtr<uint8_t>(t->pcr + 268) = t->processor.load();   // KPCR.CurrentProcessorNumber
    }

    uint32_t handle = InsertHandle(t, crash::CurrentThreadName(), uint32_t(ctx.lr));
    if (handleOut) *handleOut = handle;
    if (threadIdOut) *threadIdOut = t->threadId;
    {
        std::lock_guard registry(g_registryLock);
        g_registry[t->threadId] = t;
    }
    // The KTHREAD is the thread's dispatcher header: ObReferenceObjectByHandle
    // hands it out and KeResumeThread and KeSetAffinityThread take it.
    constexpr uint32_t kCurrentThreadOffset = 256;   // KPCR.CurrentThread
    constexpr uint8_t kThreadObject = 6;
    AttachHeader(t, *GuestPtr<be32>(t->pcr + kCurrentThreadOffset), kThreadObject);

    GuestThread::Launch(t);
    constexpr uint32_t kCreateSuspended = 1;
    if (!(creationFlags & kCreateSuspended)) t->resumeGate.Set();

    LOGK("ExCreateThread -> id %u handle %08X at %08X, %u KB stack at %08X, processor %u"
         " (flags %08X), r13 %08X%s",
         t->threadId, handle, startAddress, stackSize / 1024, t->stackBase, unsigned(t->processor),
         creationFlags, t->pcr,
         (creationFlags & kCreateSuspended) ? " (suspended)" : "");
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

PPC_FUNC(__imp__NtResumeThread)
{
    auto t = LookupHandleAs<GuestThread>(ctx.r3.u32);
    if (auto* previous = GuestPtr<be32>(ctx.r4.u32)) *previous = 1;
    if (t) t->resumeGate.Set();
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

// Takes the thread object (its KTHREAD) rather than a handle. XAudio2 creates
// its mixing thread suspended and starts it this way.
PPC_FUNC(__imp__KeResumeThread)
{
    auto t = ObjectAtAs<GuestThread>(ctx.r3.u32);
    if (t) t->resumeGate.Set();
    else LOGW("KeResumeThread: %08X is not a guest thread", ctx.r3.u32);
    ctx.r3.u64 = 0;
}

PPC_FUNC(__imp__NtSuspendThread)
{
    // Suspending a running host thread safely is not possible here; report
    // success so the title's bookkeeping stays consistent.
    if (auto* previous = GuestPtr<be32>(ctx.r4.u32)) *previous = 0;
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

PPC_FUNC(__imp__ExTerminateThread)
{
    LOGK("ExTerminateThread(%u)", ctx.r3.u32);
    ctx.r3.u64 = X_STATUS_SUCCESS;
}

// XSetThreadProcessor reaches the kernel as a one-bit affinity mask over the
// console's six hardware threads. The number behind it is not bookkeeping:
// IW4 reads the processor out of its own KPCR (a byte at r13+268) and
// dispatches on it. The renderer's command-buffer jobs are only ever accepted
// on processors 1 and 2, so with every thread reporting 0 they are refused for
// ever and the first frame of a level never finishes.
PPC_FUNC(__imp__KeSetAffinityThread)
{
    constexpr uint32_t kProcessorOffset = 268;   // KPCR.CurrentProcessorNumber
    const uint32_t affinity = ctx.r4.u32;
    auto t = ObjectAtAs<GuestThread>(ctx.r3.u32);
    if (t && affinity)
    {
        const uint8_t processor = uint8_t(__builtin_ctz(affinity));
        t->processor = processor;
        *GuestPtr<uint8_t>(t->pcr + kProcessorOffset) = processor;
        // Before it runs it takes its cores itself, by the processor it then has.
        if (const uint32_t thread = t->hostThread) platform::SetThreadAffinity(RoleOn(processor), thread);
    }
    else if (affinity)
        LOGW("KeSetAffinityThread: %08X is not a guest thread", ctx.r3.u32);
    ctx.r3.u64 = affinity;
}

// KeSetBasePriorityThread(thread, increment): the console's priorities, which
// Horizon needs as the console did (platform::GuestThreadPriority). Answers
// the increment the thread had before. Said once for each increment a thread
// asks, up to four, with the priority it then runs at where the host says:
// the Database thread asks for +1 and +0 sixty times a second, and the first
// 64 lines of a run were all its.
PPC_FUNC(__imp__KeSetBasePriorityThread)
{
    constexpr uint32_t kCurrentThreadOffset = 256;   // KPCR.CurrentThread
    const uint32_t object = ctx.r3.u32;
    const int32_t increment = int32_t(ctx.r4.u32);
    static thread_local int32_t t_ownPriority = 0;   // a thread that is no GuestThread: the main thread
    int32_t before = 0, applied = increment;
    uint32_t id = 0, routine = 0;
    if (auto t = ObjectAtAs<GuestThread>(object))
    {
        before = t->priority.exchange(increment);
        id = t->threadId;
        routine = t->startAddress;
        applied = t->Increment();
        if (const uintptr_t handle = t->hostHandle.load()) platform::GuestThreadPriority(applied, handle);
    }
    else if (object == *GuestPtr<be32>(ctx.r13.u32 + kCurrentThreadOffset))
    {
        before = std::exchange(t_ownPriority, increment);
        id = 1;
        platform::GuestThreadPriority(increment, 0);
    }
    static std::mutex s_askedLock;
    static std::unordered_map<uint32_t, std::vector<int32_t>> s_asked;   // by the thread's id
    bool say = false;
    {
        std::lock_guard asked(s_askedLock);
        std::vector<int32_t>& seen = s_asked[id];
        if (seen.size() < 4 && std::find(seen.begin(), seen.end(), increment) == seen.end())
        {
            seen.push_back(increment);
            say = true;
        }
    }
    if (say)
    {
        const int runs = platform::GuestPriority(applied);
        char at[48] = "";
        if (runs >= 0) std::snprintf(at, sizeof at, ", runs at priority 0x%X", unsigned(runs));
        LOGI("thread %u (routine %08X) asks for priority %+d (was %+d)%s", id, routine, increment, before, at);
    }
    ctx.r3.u64 = uint32_t(before);
}

// The title named a guest thread (kernel.h).
void kernel::NameThread(uint32_t id, const std::string& name)
{
    std::shared_ptr<GuestThread> held;
    GuestThread* t = nullptr;
    if (id == 0 || id == 0xFFFFFFFFu) t = t_self;
    else
    {
        std::lock_guard registry(g_registryLock);
        const auto found = g_registry.find(id);
        if (found != g_registry.end()) held = found->second.lock();
        t = held.get();
    }
    if (t) t->Named(name);
}

PPC_FUNC(__imp__KeQueryBasePriorityThread)
{
    auto t = ObjectAtAs<GuestThread>(ctx.r3.u32);
    ctx.r3.u64 = t ? uint32_t(t->priority.load()) : 0;
}

// NtYieldExecution(): the processor to whoever is ready for it. Black Ops
// III's SwitchToThread (sub_826C72E0) tells its caller whether another thread
// ran by the answer not being STATUS_NO_YIELD_PERFORMED; the host does not
// say, so one did.
PPC_FUNC(__imp__NtYieldExecution) { std::this_thread::yield(); ctx.r3.u64 = X_STATUS_SUCCESS; }
PPC_FUNC(__imp__ExRegisterTitleTerminateNotification) { ctx.r3.u64 = 0; }
