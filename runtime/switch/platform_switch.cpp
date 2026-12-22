// platform.h for Horizon. Threads are newlib's pthreads, which libnx builds on
// the kernel's; there are no shared libraries to load.
#include "../platform.h"
#include "../log.h"
#include "../heap_owner.h"
#include "../mixer_timing.h"
#include "../diagnostics.h"
#include "horizon.h"
#include <switch.h>
#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <mutex>
#include <vector>

extern "C" char _start[];   // the first byte of the program, from libnx's crt0

namespace
{
    // The thread mw2::Run runs on: on the Switch that is not the process's
    // first thread, whose stack is too small for the guest (main_switch.cpp).
    std::atomic<uint64_t> g_mainThread{ ~0ull };

    uint64_t CurrentThread()
    {
        u64 id = 0;
        svcGetThreadId(&id, CUR_THREAD_HANDLE);
        return id;
    }

    // An application has cores 0 to 2; the fourth is the system's, and a
    // process whose NPDM allows it (an hbl.nsp patched for it, as mw2nx's
    // forwarder is) may use it as well. MW2_CORE3=0 keeps to the three.
    u32 AllCores()
    {
        static const u32 mask = [] {
            u64 process = 0;
            if (R_FAILED(svcGetInfo(&process, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)) || !(process & 0b111))
                process = 0b111;
#ifdef MW2_SWITCH2
            // The Switch 2 gives an application more cores: every one its mask has.
            u32 cores = u32(process & 0xFF);
#else
            u32 cores = u32(process & 0b1111);
#endif
            const char* asked = std::getenv("MW2_CORE3");
            if (asked && asked[0] == '0') cores &= 0b111;
            LOGI("switch: the process may run on cores 0x%X; its threads use 0x%X%s", u32(process), cores,
                 cores & 0b1000 ? "" : (process & 0b1000) ? " (MW2_CORE3=0)" : " (hbl.nsp keeps core 3 out)");
            return cores;
        }();
        return mask;
    }

    // The title's frame threads, the main thread, the recorder and the
    // texture readers: off the ring consumer's core.
    u32 PerformanceCores() { return AllCores() & ~0b100u; }

    // MW2_MIXER_CORE=<n>: the audio mixer alone on core n, the sound's other
    // threads kept off it (SoundCores); -1, unset: it runs where they do. Not
    // the ring consumer's core, and not the last core the others would have.
    s32 MixerCore()
    {
        static const s32 core = [] {
            const char* text = std::getenv("MW2_MIXER_CORE");
            const mixer_timing::Asked asked = mixer_timing::ParseCore(text, AllCores(), 0b100u);
            if (asked.asked && !asked.valid)
                LOGW("switch: MW2_MIXER_CORE=%s is not a core the mixer may have to itself (one of 0x%X, not the ring "
                     "consumer's 2, one left for the sound's other threads): the mixer runs where they do",
                     text, unsigned(PerformanceCores()));
            return s32(asked.value);
        }();
        return core;
    }

    // The sound's threads, raised above the ring consumer, kept off its core:
    // there a millisecond of theirs every 5.333 stopped the one stage every
    // frame passes through; and off the mixer's, where it has one of its own.
    u32 SoundCores()
    {
        const s32 mixer = MixerCore();
        return mixer >= 0 ? PerformanceCores() & ~(1u << mixer) : PerformanceCores();
    }

    // MW2_FRAME_IDEAL=1 (diagnostic): the main thread, the server and the
    // renderer's backend, which make a frame in turn (title.h), each start from
    // a core of their own: the console's processor 0 from core 0, 5 from core 1
    // and 3 from core 3. Unset, all of them have core 0 for their ideal core.
    bool FrameIdeal()
    {
        static const bool on = [] {
            if (!diag::Flag("MW2_FRAME_IDEAL")) return false;
            LOGI("switch: MW2_FRAME_IDEAL=1: ideal cores of the title's threads: processor 0 (main) core 0, "
                 "processor 5 (server) core 1, processor 3 (backend) core %s; core masks as without it",
                 PerformanceCores() & 0b1000 ? "3" : "0 as before (no core 3)");
            return true;
        }();
        return on;
    }

    // The ideal core has to be in the mask at every step (SetThreadAffinity):
    // the mask's first core.
    void KeepOffConsumerCore(Handle thread)
    {
        const u32 cores = SoundCores();
        svcSetThreadCoreMask(thread, -1, AllCores());
        svcSetThreadCoreMask(thread, s32(__builtin_ctz(cores)), cores);
    }

    // Priorities: 0 is the highest an application may have, 0x3F the lowest
    // (hbloader's NPDM allows 0x1C to 0x3B). The process's first thread runs
    // at 0x2C.
    constexpr s32 kNormalPriority = 0x2C;
    // The title's threads: under the runtime's. Horizon shares a core
    // between threads of one priority only at 0x3B; at any other, the first
    // keeps it until it waits. A title thread polling for the GPU would
    // otherwise sit on the core a texture reader or the recorder was woken
    // for, and the GPU it polls for would wait on that thread for ever.
    // One step lower, the title's threads that ask to run above the others
    // (KeSetBasePriorityThread) still stay under the runtime's.
    // MW2_GUEST_PRIORITY=<n> puts them elsewhere: 0x3B, where Horizon
    // shares a core among them every 10 ms, as other recompiled ports do.
    s32 GuestBase()
    {
        static const s32 base = [] {
            const char* asked = std::getenv("MW2_GUEST_PRIORITY");
            const long value = asked ? std::strtol(asked, nullptr, 0) : 0;
            return value >= 0x2D && value <= 0x3B ? s32(value) : s32(0x2E);
        }();
        return base;
    }
    constexpr s32 kAboveGuestPriority = 0x2D;
    constexpr s32 kIdlePriority   = 0x3B;
    // Background work: under the title's threads, or with them at 0x3B.
    s32 LowerPriority() { return std::min(std::max(GuestBase() + 2, s32(0x30)), kIdlePriority); }
    // The sound's threads, above everything: they work a millisecond or two
    // in every 5.333 ms, and one that waited for a core until the thread on
    // it waited too was a gap in the sound. At the title threads' priority,
    // XAudio2's thread waited behind the game's own and the mixer ran at 86%
    // of real time in the campaign.
    constexpr s32 kAudioPriority  = 0x2A;
    // A film's sound and file threads (FilmThreadPriority): one step under
    // the sound's, above the runtime's own threads and the film's decoders.
    constexpr s32 kFilmPriority   = 0x2B;

    // MW2_MIXER_PRIORITY=<n>: the audio mixer's own, above the sound's other
    // threads where n is less than 0x2A. Horizon gives a core to a thread of
    // the same priority only when the one on it waits, and moves a ready
    // thread only to a core with nothing to run: at 0x2A the mixer waits out
    // any thread of the sound's priority on the core it was last on, whatever
    // the other cores run. 0x1C to 0x3B (hbloader's NPDM); unset, 0x2A.
    s32 MixerPriority()
    {
        static const s32 priority = [] {
            const char* text = std::getenv("MW2_MIXER_PRIORITY");
            const mixer_timing::Asked asked = mixer_timing::ParsePriority(text, kAudioPriority);
            if (asked.asked && !asked.valid)
                LOGW("switch: MW2_MIXER_PRIORITY=%s is not a priority from 0x1C to 0x3B: the mixer runs at 0x%X", text,
                     unsigned(kAudioPriority));
            return s32(asked.value);
        }();
        return priority;
    }
}

// Every thread libnx's pthread makes, std::thread's too, goes through here.
// Out of the box they run at 0x3B, the lowest there is, under a main thread at
// 0x2C, and on a 128 KB stack: enough for most, not for a shader compiler that
// recurses through a deep program. The stack is only changed where libnx is
// left to allocate it.
extern "C" Result __real_threadCreate(Thread* t, ThreadFunc entry, void* arg, void* stack_mem,
                                      size_t stack_sz, int prio, int cpuid);
extern "C" Result __wrap_threadCreate(Thread* t, ThreadFunc entry, void* arg, void* stack_mem,
                                      size_t stack_sz, int prio, int cpuid)
{
    constexpr size_t kLeast = 1u << 20;
    if (prio == 0x3B) prio = kNormalPriority;
    if (!stack_mem && stack_sz < kLeast) stack_sz = kLeast;
    const heap::Owned owned(heap::kThreads);
    return __real_threadCreate(t, entry, arg, stack_mem, stack_sz, prio, cpuid);
}

void platform::Initialise() { g_mainThread.store(CurrentThread(), std::memory_order_relaxed); }

uint32_t platform::ThreadId() { return uint32_t(CurrentThread()); }

bool platform::IsMainThread() { return CurrentThread() == g_mainThread.load(std::memory_order_relaxed); }

// The kernel keeps no name for a thread.
void platform::SetThreadName(const char*) {}

void platform::LowerThreadPriority() { svcSetThreadPriority(CUR_THREAD_HANDLE, LowerPriority()); }
void platform::IdleThreadPriority() { svcSetThreadPriority(CUR_THREAD_HANDLE, kIdlePriority); }
void platform::GuestThreadPriority() { svcSetThreadPriority(CUR_THREAD_HANDLE, GuestBase()); }

void horizon::RaiseAudioPriority()
{
    const Result rc = svcSetThreadPriority(CUR_THREAD_HANDLE, kAudioPriority);
    KeepOffConsumerCore(CUR_THREAD_HANDLE);
    LOGI("switch: an audio thread (%u) runs at priority 0x%X, off the ring consumer's core%s", platform::ThreadId(),
         unsigned(kAudioPriority), R_SUCCEEDED(rc) ? "" : " -- refused");
}

void horizon::RaiseMixerPriority()
{
    const s32 priority = MixerPriority(), core = MixerCore();
    const Result rc = svcSetThreadPriority(CUR_THREAD_HANDLE, priority);
    u32 cores = SoundCores();
    if (core >= 0)
    {
        cores = 1u << core;
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, -1, AllCores());
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, cores);
    }
    else KeepOffConsumerCore(CUR_THREAD_HANDLE);
    LOGI("switch: the audio mixer (%u) runs at priority 0x%X%s on cores 0x%X%s%s", platform::ThreadId(),
         unsigned(priority), priority < kAudioPriority ? ", above the sound's other threads" : "", unsigned(cores),
         core >= 0 ? ", the sound's other threads kept off it" : ", off the ring consumer's core",
         R_SUCCEEDED(rc) ? "" : " -- refused");
}

uintptr_t platform::ThreadHandle() { return uintptr_t(threadGetCurHandle()); }

// The console's increments, from IDLE's -16 to TIME_CRITICAL's +16 (the title
// asks for 17 too): time critical with the sound's threads, above normal over
// the title's other threads and under the runtime's, below normal and idle
// under the title's. In the campaign the title raises its sound thread to time
// critical, which, at the title's one priority, waited for a core while the
// title's busier threads kept theirs: its XAudio2 callback took 3.2 ms of the
// 5.333 ms a frame lasts, and audout ran dry 1568 times in six minutes; so,
// 0.6 ms and once. MW2_GUEST_PRIORITIES=0 keeps every title thread at one
// priority.
void platform::GuestThreadPriority(int increment, uintptr_t handle)
{
    static const bool honoured = [] {
        const char* asked = std::getenv("MW2_GUEST_PRIORITIES");
        return !(asked && asked[0] == '0');
    }();
    if (!honoured) return;
    const s32 base = GuestBase();
    const s32 priority = increment >= 15  ? kAudioPriority
                       : increment > 0    ? std::min(kAboveGuestPriority, base)
                       : increment == 0   ? base
                       : increment > -15  ? std::min(base + 1, kIdlePriority)
                                          : LowerPriority();
    const Handle thread = handle ? Handle(handle) : CUR_THREAD_HANDLE;
    svcSetThreadPriority(thread, priority);
    if (priority == kAudioPriority) KeepOffConsumerCore(thread);
}

// Bink asks for its film threads as the console's increments, relative to the
// thread that opens the film (the title's "Cinematic", +1): the decoders
// ("BinkAsy2", "BinkAsy5") at its +1, the file reader ("Bink IO") at +2, the
// thread that hands the film's sound to XAudio2 ("Bink Snd") at +3, so that
// on the console the sound and the reading preempt the decoding. Above,
// every increment from +1 to +14 is one priority, 0x2D, the decoders' and the
// Cinematic thread's too, and Horizon does not take a core from a thread for
// another of its priority: "Bink Snd" waits for a decoder to finish its frame.
void platform::FilmThreadPriority(uintptr_t handle)
{
    svcSetThreadPriority(handle ? Handle(handle) : CUR_THREAD_HANDLE, kFilmPriority);
}

// Three cores, or four where the process has the system's. The ring consumer,
// the one stage every frame passes through, has core 2 to itself as far as the
// others let it: they may still run there when it waits, which a mask that
// kept them off would waste. The title's frame threads are kept to the rest.
void platform::SetThreadAffinity(ThreadAffinityRole role, uint32_t thread, int processor)
{
    // Only the calling thread: Horizon names threads by handle, and a thread
    // id does not lead back to one.
    if (thread && thread != ThreadId()) return;
    s32 ideal = -1;   // unchanged
    u32 mask = AllCores();
    switch (role)
    {
    case ThreadAffinityRole::PrimeCore:       ideal = 2; mask = 0b100; break;
    case ThreadAffinityRole::PerformanceCore: ideal = 0; mask = PerformanceCores(); break;
    case ThreadAffinityRole::WorkerCore:
    case ThreadAffinityRole::SpareCore:
    case ThreadAffinityRole::Default:         break;
    }
    // MW2_FRAME_IDEAL: the threads that make a frame get a core each.
    bool move = false;
    if (role == ThreadAffinityRole::PerformanceCore && processor >= 0 && FrameIdeal())
    {
        const s32 own = processor == 0 ? 0 : processor == 5 ? 1 : processor == 3 ? 3 : -1;
        if (own >= 0 && (mask >> own & 1))
        {
            ideal = own;
            move = true;
        }
    }
    if (ideal >= 0)
    {
        // The ideal core has to be in the mask at every step, the current one too.
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, -1, AllCores());
        // The kernel does not move a thread for a new ideal core, only for a
        // mask that leaves out the core it is on. The other cores stay in the
        // mask: an idle one takes the thread if its ideal core is busy.
        if (const u32 at = svcGetCurrentProcessorNumber(); move && at != u32(ideal))
            svcSetThreadCoreMask(CUR_THREAD_HANDLE, ideal, mask & ~(1u << at));
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, ideal, mask);
    }
    else svcSetThreadCoreMask(CUR_THREAD_HANDLE, -1, mask);
}

uint32_t platform::CoreCount(ThreadAffinityRole role)
{
    switch (role)
    {
    case ThreadAffinityRole::PrimeCore:       return 1;
    case ThreadAffinityRole::PerformanceCore: return uint32_t(__builtin_popcount(PerformanceCores()));
    case ThreadAffinityRole::WorkerCore:
    case ThreadAffinityRole::SpareCore:       return uint32_t(__builtin_popcount(AllCores()));
    case ThreadAffinityRole::Default:         return 0;
    }
    return 0;
}

// The frame-pointer chain, as offsets into the program: what
// `aarch64-none-elf-addr2line -e aw.elf` takes. The runtime is built with frame
// pointers; the recompiled code is not, so the chain may stop inside it.
void platform::PrintBacktrace(const char* why)
{
    std::fprintf(stderr, "[E] ---- %s ----\n", why ? why : "backtrace");
    const uintptr_t program = reinterpret_cast<uintptr_t>(_start);
    auto* frame = static_cast<uintptr_t*>(__builtin_frame_address(0));
    for (int depth = 0; frame && depth < 48; depth++)
    {
        if (reinterpret_cast<uintptr_t>(frame) & 0xF) break;
        const uintptr_t lr = frame[1];
        if (!lr) break;
        std::fprintf(stderr, "[E]   #%02d %016lx  aw+%lx\n", depth, (unsigned long)lr,
                     (unsigned long)(lr - program));
        auto* next = reinterpret_cast<uintptr_t*>(frame[0]);
        if (next <= frame) break;
        frame = next;
    }
    std::fflush(stderr);
}

// No thread clocks the report could read across threads, and no load figures.
uintptr_t platform::ThreadClock() { return 0; }
bool platform::ThreadTime(uintptr_t, uint64_t&) { return false; }
bool platform::ThreadReadyTime(uint32_t, uint64_t&) { return false; }
bool platform::ProcessorLoad(Load&) { return false; }

platform::Memory platform::MemoryState()
{
    Memory m;
    u64 total = 0, used = 0;
    if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        R_SUCCEEDED(svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0)))
    {
        m.installed = m.usable = m.commitLimit = total;
        m.free = total > used ? total - used : 0;
        m.committed = m.processCommitted = m.processPeak = used;
    }
    return m;
}

namespace
{
    struct ThreadStart
    {
        void (*body)(void*);
        void* argument;
        size_t stack;
        char name[48];
    };

    // The threads StartThread started that have not returned, their stacks,
    // and how many were started and refused (horizon::LogThreads); the
    // starts and ends logged one by one, a few thousand at most.
    std::atomic<int64_t> g_threadsLive{ 0 };
    std::atomic<uint64_t> g_threadStacks{ 0 }, g_threadsStarted{ 0 }, g_threadsRefused{ 0 };
    std::atomic<uint32_t> g_threadLines{ 0 };
    constexpr uint32_t kThreadLines = 3000;

    // The guest threads' 8 MB stacks are kept when a thread ends, for the next
    // one (StartThread), rather than handed back to malloc: a match starts a
    // thread of the title's, and malloc's pieces of 8 MB were gone after 8 to
    // 15 matches of textures and buffers coming and going, with 194 MB still
    // free in smaller ones -- the start failed and the title froze waiting for
    // its thread (fx4, fx5; 1 Dec). libnx carves the thread's TLS and reent out
    // of the top of a stack it is given, hence the extra.
    constexpr size_t kPooledStack = size_t(8) << 20;
    constexpr size_t kPooledExtra = 0x40000;
    std::mutex g_stackLock;
    std::vector<void*> g_stackPool;   // free, each kPooledStack + kPooledExtra
    std::atomic<uint64_t> g_stacksMade{ 0 }, g_stacksReused{ 0 };

    void* TakeStack()
    {
        {
            std::lock_guard held(g_stackLock);
            if (!g_stackPool.empty())
            {
                void* stack = g_stackPool.back();
                g_stackPool.pop_back();
                g_stacksReused.fetch_add(1, std::memory_order_relaxed);
                return stack;
            }
        }
        void* stack = memalign(0x1000, kPooledStack + kPooledExtra);
        if (stack) g_stacksMade.fetch_add(1, std::memory_order_relaxed);
        return stack;
    }

    void* RunThread(void* raw)
    {
        ThreadStart start = *static_cast<ThreadStart*>(raw);
        delete static_cast<ThreadStart*>(raw);
        start.body(start.argument);
        const uint64_t stacks = g_threadStacks.fetch_sub(start.stack, std::memory_order_relaxed) - start.stack;
        const int64_t live = g_threadsLive.fetch_sub(1, std::memory_order_relaxed) - 1;
        if (g_threadLines.fetch_add(1, std::memory_order_relaxed) < kThreadLines)
            LOGI("threads: - %s (%zu KB stack); %lld running, %llu MB of stacks", start.name, start.stack >> 10,
                 (long long)live, (unsigned long long)(stacks >> 20));
        return nullptr;
    }
}

extern "C" void horizon_CollectThreads(void);     // posix_switch.c
extern "C" size_t horizon_DetachedThreads(void);  // posix_switch.c

// posix_switch.c, once a thread that was given `stack` has ended and been closed.
extern "C" void horizon_StackFinished(void* stack)
{
    std::lock_guard held(g_stackLock);
    g_stackPool.push_back(stack);
}

bool platform::StartThread(void (*body)(void*), void* argument, size_t stackBytes, const char* name)
{
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0) return false;
    // libnx takes a stack in whole pages. Newlib passes on only the stack from
    // the attributes, never the detach state; the thread is detached below.
    const size_t stack = (stackBytes + 0xFFF) & ~size_t(0xFFF);
    if (stackBytes) pthread_attr_setstacksize(&attributes, stack);
    auto* start = new ThreadStart{ body, argument, stack, {} };
    std::snprintf(start->name, sizeof start->name, "%s", name ? name : "a thread");
    char label[sizeof start->name];
    std::memcpy(label, start->name, sizeof label);
    // Counted before it can end.
    const uint64_t stacks = g_threadStacks.fetch_add(stack, std::memory_order_relaxed) + stack;
    const int64_t live = g_threadsLive.fetch_add(1, std::memory_order_relaxed) + 1;
    void* pooled = nullptr;
#ifndef MW2_SWITCH2
    if (stack == kPooledStack)
    {
        horizon_CollectThreads();   // the stacks of the threads that have ended back in the pool first
        pooled = TakeStack();
        if (pooled) pthread_attr_setstack(&attributes, pooled, kPooledStack + kPooledExtra);
    }
#endif
    pthread_t thread{};
    // The stacks of the threads that have ended go back first: a title that
    // ends a thread and starts the next (Bink, for each movie) otherwise asks
    // for 8 MB more while the last 8 MB are still held. Once more, after a
    // moment, if that was not enough: a thread that has returned may not have
    // finished exiting.
    horizon_CollectThreads();
    int made = pthread_create(&thread, &attributes, &RunThread, start);
    if (made != 0)
    {
        svcSleepThread(2000000);
        horizon_CollectThreads();
        made = pthread_create(&thread, &attributes, &RunThread, start);
    }
    pthread_attr_destroy(&attributes);
    if (made != 0)
    {
        if (pooled) horizon_StackFinished(pooled);
        delete start;
        g_threadStacks.fetch_sub(stack, std::memory_order_relaxed);
        g_threadsLive.fetch_sub(1, std::memory_order_relaxed);
        g_threadsRefused.fetch_add(1, std::memory_order_relaxed);
        LOGE("platform: a thread of %zu KB (%s) could not be started (%d)", stackBytes / 1024, label, made);
        horizon::LogThreads("a thread could not be started");
        return false;
    }
    g_threadsStarted.fetch_add(1, std::memory_order_relaxed);
    if (g_threadLines.fetch_add(1, std::memory_order_relaxed) < kThreadLines)
        LOGI("threads: + %s (%zu KB stack); %lld running, %llu MB of stacks", label, stack >> 10, (long long)live,
             (unsigned long long)(stacks >> 20));
    pthread_detach(thread);
    return true;
}

uint64_t horizon::LargestPiece()
{
    for (size_t size = size_t(64) << 20; size >= (size_t(1) << 20); size >>= 1)
        if (void* piece = memalign(0x1000, size))
        {
            free(piece);
            return size;
        }
    return 0;
}

void horizon::LogThreads(const char* why)
{
#ifndef MW2_SWITCH2
    // What a thread's start needs (libnx threadCreate, which newlib's
    // pthread_create calls and answers ENOMEM for whatever of it fails): its
    // stack in one piece from malloc, room for it in the stack region, and a
    // thread under the system's limit.
    const size_t largest = size_t(LargestPiece());
    virtmemLock();
    const bool stackRoom = virtmemFindStack((size_t(8) << 20) + 0x10000, 0x4000) != nullptr;
    virtmemUnlock();
    s64 threads = -1, threadLimit = -1;
    u64 limit = 0;
    if (R_SUCCEEDED(svcGetInfo(&limit, InfoType_ResourceLimit, INVALID_HANDLE, 0)) && limit)
    {
        svcGetResourceLimitCurrentValue(&threads, Handle(limit), LimitableResource_Threads);
        svcGetResourceLimitLimitValue(&threadLimit, Handle(limit), LimitableResource_Threads);
        svcCloseHandle(Handle(limit));
    }
    size_t pooled = 0;
    {
        std::lock_guard held(g_stackLock);
        pooled = g_stackPool.size();
    }
    LOGI("threads (%s): %lld running that StartThread started (%llu MB of stacks), %zu detached and not yet"
         " collected, %llu started, %llu refused; 8 MB stacks: %zu kept free, %llu made, %llu reused; the system's"
         " threads %lld of %lld; malloc's largest piece %s%zu MB of %llu MB free; room for an 8 MB stack: %s",
         why, (long long)g_threadsLive.load(), (unsigned long long)(g_threadStacks.load() >> 20),
         horizon_DetachedThreads(), (unsigned long long)g_threadsStarted.load(),
         (unsigned long long)g_threadsRefused.load(), pooled, (unsigned long long)g_stacksMade.load(),
         (unsigned long long)g_stacksReused.load(), (long long)threads, (long long)threadLimit,
         largest == (size_t(64) << 20) ? ">= " : "", largest >> 20, (unsigned long long)(HeapFree() >> 20),
         stackRoom ? "yes" : "no");
#else
    (void)why;
#endif
}

void* platform::OpenLibrary(const char*) { return nullptr; }
void* platform::LoadedLibrary(const char*) { return nullptr; }
void* platform::Symbol(void*, const char*) { return nullptr; }
