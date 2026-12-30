// The stall dump must not be able to stop the game (runtime/thread_sample.h).
//
// The stall watch (stutters.cpp) and the GPU hang monitor ask every thread
// where it is with a signal. A thread can be anywhere when the signal comes:
// inside the allocator holding its lock, or writing a log line to a stderr
// pipe whose reader is not reading. On a phone (BACKLOG, 27 Dec 04:27) the
// dump's handler, which walked and printed the stack itself, needed the very
// lock the thread it ran on held; the thread never came back, and every other
// thread that then allocated waited behind it: the game stopped (ANR).
//
// This executable takes the allocator's place: its malloc and free go through
// one ordinary lock, as the phone's allocator does, and a thread can be left
// standing inside it. Each case runs in a child of its own with an alarm, so a
// dump that hangs ends as a failure instead of stopping the run.
//
// Nothing here allocates between parking a thread inside the allocator and
// letting it go: that would wait on the parked thread's lock. Failures are
// written with write(2) for the same reason.

#include "thread_sample.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

// ---- an allocator with a lock ----------------------------------------------

extern "C" void* __libc_malloc(size_t);
extern "C" void* __libc_calloc(size_t, size_t);
extern "C" void* __libc_realloc(void*, size_t);
extern "C" void __libc_free(void*);

namespace
{
    pthread_mutex_t g_heap = PTHREAD_MUTEX_INITIALIZER; // not recursive
    thread_local bool t_inHeap = false;
    thread_local bool t_parkHere = false;
    std::atomic<int> g_reentered{0};
    std::atomic<bool> g_parked{false};
    bool g_release = false;   // read with __atomic_load_n: see g_spin
    int g_report = 2; // where failures go; a case may take stderr away

    void Say(const char* text)
    {
        ssize_t ignored = write(g_report, text, strlen(text));
        (void)ignored;
    }

    void EnterHeap()
    {
        if (t_inHeap)
        {
            // The thread is inside the allocator already: this is the
            // allocation of a handler that interrupted it, and it waits on
            // the lock its own thread holds.
            g_reentered.fetch_add(1);
            Say("  an allocation inside the signal handler, on the allocator's lock its thread holds\n");
        }
        pthread_mutex_lock(&g_heap);
        t_inHeap = true;
        if (t_parkHere)
        {
            t_parkHere = false;
            g_parked.store(true);
            while (!__atomic_load_n(&g_release, __ATOMIC_ACQUIRE)) { }
        }
    }

    void LeaveHeap()
    {
        t_inHeap = false;
        pthread_mutex_unlock(&g_heap);
    }
}

extern "C" __attribute__((noinline)) void* malloc(size_t n)
{
    EnterHeap();
    void* p = __libc_malloc(n);
    LeaveHeap();
    return p;
}

extern "C" void* calloc(size_t n, size_t size)
{
    EnterHeap();
    void* p = __libc_calloc(n, size);
    LeaveHeap();
    return p;
}

extern "C" void* realloc(void* old, size_t n)
{
    EnterHeap();
    void* p = __libc_realloc(old, n);
    LeaveHeap();
    return p;
}

extern "C" __attribute__((noinline)) void free(void* p)
{
    if (!p) return;
    EnterHeap();
    __libc_free(p);
    LeaveHeap();
}

// ---- where the sampled threads stand ---------------------------------------
// Exported (the executable exports its symbols) so dladdr names them.

// The spins read plain flags with the builtins, which are instructions even in
// a Debug build: std::atomic<bool>::load is a call there, and a thread stopped
// between its frame's pop and its ret has its caller only at the stack's top,
// which x86-64 has no register for (arm64's is x30; see SampleTouch).
bool g_spin = true;
std::atomic<bool> g_ready{false};
std::atomic<bool> g_done{false};

extern "C" __attribute__((noinline)) void SampleParkInMalloc()
{
    t_parkHere = true;
    void* p = malloc(48);
    asm volatile("" ::: "memory");
    free(p);
}

// Called first so that SampleInner is not a leaf: x86-64 has no link
// register, so a function stopped before it has made its frame record loses
// its caller from the walk (arm64 takes it from x30).
extern "C" __attribute__((noinline)) void SampleTouch()
{
    asm volatile("" ::: "memory");
}

extern "C" __attribute__((noinline)) void SampleInner()
{
    SampleTouch();
    g_ready.store(true);
    while (__atomic_load_n(&g_spin, __ATOMIC_ACQUIRE)) { }
    asm volatile("" ::: "memory");
}

extern "C" __attribute__((noinline)) void SampleMiddle()
{
    SampleInner();
    asm volatile("" ::: "memory");
}

extern "C" __attribute__((noinline)) void SampleOuter()
{
    SampleMiddle();
    asm volatile("" ::: "memory");
}

extern "C" __attribute__((noinline)) void SampleWrite()
{
    g_ready.store(true);
    // A log line, to a stderr whose reader has stopped reading: the write
    // waits, as the game's does when its log thread is held up.
    static const char line[] = "a log line\n";
    ssize_t ignored = write(2, line, sizeof line - 1);
    (void)ignored;
    asm volatile("" ::: "memory");
}

namespace
{
    thread_sample::Target g_target;
    std::atomic<bool> g_targetSet{false};

    long NowMs()
    {
        timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    }

    bool g_failed = false;
    void Check(bool ok, const char* what)
    {
        if (ok) return;
        g_failed = true;
        Say("  FAIL: ");
        Say(what);
        Say("\n");
    }

    bool Named(uintptr_t pc, const char* name)
    {
        Dl_info info;
        if (!dladdr(reinterpret_cast<void*>(pc), &info) || !info.dli_sname) return false;
        return strcmp(info.dli_sname, name) == 0;
    }

    // True if both addresses are in the same function (as far as dladdr can tell).
    bool SameFunction(uintptr_t a, uintptr_t b)
    {
        Dl_info x, y;
        if (!dladdr(reinterpret_cast<void*>(a), &x) || !dladdr(reinterpret_cast<void*>(b), &y)) return false;
        return x.dli_saddr && x.dli_saddr == y.dli_saddr;
    }

    void Show(const thread_sample::Frames& f)
    {
        for (int i = 0; i < f.count; ++i)
        {
            Dl_info info;
            const bool named = dladdr(reinterpret_cast<void*>(f.pc[i]), &info) && info.dli_sname;
            char line[256];
            snprintf(line, sizeof line, "    #%02d %#lx %s\n", i, (unsigned long)f.pc[i],
                     named ? info.dli_sname : "?");
            Say(line);
        }
    }

    int Find(const thread_sample::Frames& f, const char* name, int from = 0)
    {
        for (int i = from; i < f.count; ++i)
            if (Named(f.pc[i], name)) return i;
        return -1;
    }

    // Joins `thread` within `ms`; false if it is still running.
    bool JoinWithin(pthread_t thread, int ms)
    {
        timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec += ms / 1000;
        until.tv_nsec += long(ms % 1000) * 1000000;
        if (until.tv_nsec >= 1000000000) { until.tv_sec += 1; until.tv_nsec -= 1000000000; }
        return pthread_timedjoin_np(thread, nullptr, &until) == 0;
    }

    void* RunParked(void*)
    {
        g_target = thread_sample::Self();
        g_targetSet.store(true);
        SampleParkInMalloc();
        g_done.store(true);
        return nullptr;
    }

    void* RunNested(void*)
    {
        g_target = thread_sample::Self();
        g_targetSet.store(true);
        SampleOuter();
        g_done.store(true);
        return nullptr;
    }

    void* RunWriting(void*)
    {
        g_target = thread_sample::Self();
        g_targetSet.store(true);
        SampleWrite();
        g_done.store(true);
        return nullptr;
    }

    void WaitFor(std::atomic<bool>& flag)
    {
        while (!flag.load()) usleep(1000);
    }

    // ---- the cases ----------------------------------------------------------

    // The phone's hang: the thread is inside the allocator, holding its lock,
    // when the dump asks it. The answer has to come anyway, without an
    // allocation, and the thread has to go on afterwards.
    void InsideTheAllocator()
    {
        pthread_t thread;
        pthread_create(&thread, nullptr, RunParked, nullptr);
        WaitFor(g_targetSet);
        WaitFor(g_parked);

        thread_sample::Frames frames;
        const long start = NowMs();
        const auto result = thread_sample::Take(g_target, SIGUSR1, frames);
        const long took = NowMs() - start;
        __atomic_store_n(&g_release, true, __ATOMIC_RELEASE);
        const bool finished = JoinWithin(thread, 1000);

        Check(result == thread_sample::Result::Taken, "the thread inside the allocator answered");
        Check(took < 1000, "the answer came within the dump's bound");
        Check(g_reentered.load() == 0, "the handler made no allocation");
        Check(finished && g_done.load(), "the thread came out of the allocator afterwards");
        if (finished)
        {
            Check(Find(frames, "malloc") >= 0, "the stack shows the allocator");
            Check(Find(frames, "SampleParkInMalloc") >= 0, "the stack shows its caller");
            if (g_failed) Show(frames);
        }
    }

    // A stack is the stack: the function interrupted, then its callers, in
    // order, as the walk gives them on every thread that is not in the way.
    void OrdinaryStack()
    {
        pthread_t thread;
        pthread_create(&thread, nullptr, RunNested, nullptr);
        WaitFor(g_targetSet);
        WaitFor(g_ready);

        thread_sample::Frames frames;
        const auto result = thread_sample::Take(g_target, SIGUSR1, frames);
        __atomic_store_n(&g_spin, false, __ATOMIC_RELEASE);
        Check(JoinWithin(thread, 1000), "the sampled thread ran on");
        Check(result == thread_sample::Result::Taken, "the spinning thread answered");
        // The dump lists the frames after dropping a caller the link register
        // only repeats (crash.cpp does the same before it prints). On arm64 a
        // function that has made a call holds that call's return address in x30,
        // which points into the function itself; it must not show as frame #01.
        // (x86-64 has no link register, so this cannot fail there.)
        thread_sample::DropRepeatedCaller(frames);
        Check(frames.count < 2 || !SameFunction(frames.pc[0], frames.pc[1] - 1),
              "the function interrupted is not listed again as its own caller");
        const int inner = Find(frames, "SampleInner");
        const int middle = Find(frames, "SampleMiddle", inner + 1);
        const int outer = Find(frames, "SampleOuter", middle + 1);
        Check(inner == 0, "the first frame is the function interrupted");
        Check(inner >= 0 && middle > inner, "its caller follows it");
        Check(middle >= 0 && outer > middle, "and its caller's caller follows that");
        if (g_failed) Show(frames);
    }

    // The game's stderr is a pipe its log thread reads. While that thread is
    // held up, the pipe fills and every write to it waits; a handler that
    // prints waits with it, and so does the thread it interrupted.
    void StderrIsFull()
    {
        int pipeEnds[2];
        if (pipe(pipeEnds) != 0) { Check(false, "a pipe"); return; }
        g_report = dup(2);
        fcntl(pipeEnds[1], F_SETFL, O_NONBLOCK);
        static char block[4096];
        while (write(pipeEnds[1], block, sizeof block) > 0) { }
        fcntl(pipeEnds[1], F_SETFL, 0);
        dup2(pipeEnds[1], 2);

        pthread_t thread;
        pthread_create(&thread, nullptr, RunWriting, nullptr);
        WaitFor(g_targetSet);
        WaitFor(g_ready);
        usleep(20000); // into its write

        thread_sample::Frames frames;
        const auto result = thread_sample::Take(g_target, SIGUSR1, frames);
        // The reader catches up: the write the thread was in goes through.
        static char sink[1 << 16];
        fcntl(pipeEnds[0], F_SETFL, O_NONBLOCK);
        bool finished = false;
        for (int i = 0; i < 1000 && !finished; ++i)
        {
            while (read(pipeEnds[0], sink, sizeof sink) > 0) { }
            finished = g_done.load();
            if (!finished) usleep(1000);
        }
        Check(result == thread_sample::Result::Taken, "the thread writing to a full stderr answered");
        Check(finished && JoinWithin(thread, 1000), "its write went through once the reader read");
    }

    // A thread that cannot answer (the signal blocked) costs the dump its
    // bound and no more; its late answer does not count for the next thread;
    // a thread that has ended is not asked.
    void NoAnswerAndGone()
    {
        sigset_t usr1;
        sigemptyset(&usr1);
        sigaddset(&usr1, SIGUSR1);
        pthread_sigmask(SIG_BLOCK, &usr1, nullptr); // the new threads inherit it
        pthread_t blocked;
        pthread_create(&blocked, nullptr, RunNested, nullptr);
        pthread_sigmask(SIG_UNBLOCK, &usr1, nullptr);
        WaitFor(g_targetSet);
        WaitFor(g_ready);

        thread_sample::Frames frames;
        const long start = NowMs();
        const auto result = thread_sample::Take(g_target, SIGUSR1, frames, 100);
        const long took = NowMs() - start;
        Check(result == thread_sample::Result::NoAnswer, "a thread with the signal blocked does not answer");
        Check(took < 600, "and the dump waits its bound, not longer");

        __atomic_store_n(&g_spin, false, __ATOMIC_RELEASE);
        Check(JoinWithin(blocked, 1000), "the blocked thread ran on");
        const pid_t ended = g_target.tid;
        usleep(20000);
        thread_sample::Target gone = g_target;
        gone.tid = ended;
        Check(thread_sample::Take(gone, SIGUSR1, frames) == thread_sample::Result::Gone,
              "a thread that has ended is not waited for");

        // The next thread's answer is its own.
        __atomic_store_n(&g_spin, true, __ATOMIC_RELEASE);
        g_ready.store(false);
        g_targetSet.store(false);
        pthread_t next;
        pthread_create(&next, nullptr, RunNested, nullptr);
        WaitFor(g_targetSet);
        WaitFor(g_ready);
        const auto second = thread_sample::Take(g_target, SIGUSR1, frames);
        __atomic_store_n(&g_spin, false, __ATOMIC_RELEASE);
        Check(JoinWithin(next, 1000), "the next thread ran on");
        Check(second == thread_sample::Result::Taken, "the next thread answered");
        Check(Find(frames, "SampleInner") == 0, "with its own stack");
    }

    // Thread A cannot answer in time (the signal is blocked), so its question
    // is withdrawn; the moment A unblocks it, its late answer arrives while the
    // dump is asking thread B. The late answer must not use up B's question:
    // B has to be told its own stack every time.
    int g_lateIter = -1, g_lateReady = -1, g_lateStop = 0, g_lateHave = 0;
    thread_sample::Target g_lateA, g_lateB;

    void* RunLateA(void*)
    {
        g_lateA = thread_sample::Self();
        __atomic_add_fetch(&g_lateHave, 1, __ATOMIC_RELEASE);
        sigset_t usr1;
        sigemptyset(&usr1);
        sigaddset(&usr1, SIGUSR1);
        for (int seen = -1;;)
        {
            pthread_sigmask(SIG_BLOCK, &usr1, nullptr);
            __atomic_store_n(&g_lateReady, seen + 1, __ATOMIC_RELEASE);
            int iter;
            while ((iter = __atomic_load_n(&g_lateIter, __ATOMIC_ACQUIRE)) == seen)
                if (__atomic_load_n(&g_lateStop, __ATOMIC_ACQUIRE)) return nullptr;
            seen = iter;
            pthread_sigmask(SIG_UNBLOCK, &usr1, nullptr); // its late answer comes now
        }
    }

    void* RunLateB(void*)
    {
        g_lateB = thread_sample::Self();
        __atomic_add_fetch(&g_lateHave, 1, __ATOMIC_RELEASE);
        while (!__atomic_load_n(&g_lateStop, __ATOMIC_ACQUIRE)) { }
        return nullptr;
    }

    void LateAnswer()
    {
        pthread_t a, b;
        pthread_create(&a, nullptr, RunLateA, nullptr);
        pthread_create(&b, nullptr, RunLateB, nullptr);
        while (__atomic_load_n(&g_lateHave, __ATOMIC_ACQUIRE) < 2) usleep(100);

        const int rounds = 600;
        int lost = 0, notWithdrawn = 0;
        thread_sample::Frames frames;
        for (int i = 0; i < rounds; ++i)
        {
            while (__atomic_load_n(&g_lateReady, __ATOMIC_ACQUIRE) != i) { }
            if (thread_sample::Take(g_lateA, SIGUSR1, frames, 1) != thread_sample::Result::NoAnswer)
                ++notWithdrawn;
            __atomic_store_n(&g_lateIter, i, __ATOMIC_RELEASE); // A unblocks: its late answer races the next question
            for (int k = 0; k < (i % 64) * 50; ++k) asm volatile("");
            if (thread_sample::Take(g_lateB, SIGUSR1, frames, 20) != thread_sample::Result::Taken)
                ++lost;
        }
        __atomic_store_n(&g_lateStop, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&g_lateIter, rounds + 5, __ATOMIC_RELEASE);
        Check(JoinWithin(a, 1000) && JoinWithin(b, 1000), "both threads ran on");
        Check(notWithdrawn == 0, "every question to the blocked thread was withdrawn");
        if (lost)
        {
            char line[128];
            snprintf(line, sizeof line, "  %d of %d answers lost to a late answer\n", lost, rounds);
            Say(line);
        }
        Check(lost == 0, "a late answer does not cost the next thread its own");
    }

    struct Case { const char* name; void (*run)(); };
    const Case kCases[] = {
        {"a thread inside the allocator", InsideTheAllocator},
        {"an ordinary stack", OrdinaryStack},
        {"a thread writing to a full stderr", StderrIsFull},
        {"no answer, and a thread that has ended", NoAnswerAndGone},
        {"a late answer and the next thread", LateAnswer},
    };
}

int main()
{
    int failures = 0;
    for (const Case& c : kCases)
    {
        std::printf("%s\n", c.name);
        std::fflush(stdout);
        const pid_t child = fork();
        if (child == 0)
        {
            alarm(5); // a dump that hangs ends here, as a failure
            if (!thread_sample::Install(SIGUSR1)) _exit(3);
            c.run();
            _exit(g_failed ? 1 : 0);
        }
        int status = 0;
        waitpid(child, &status, 0);
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
            continue;
        ++failures;
        if (WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM)
            std::printf("  FAIL: the case hung and was ended after 5 s: the dump stopped the process\n");
        else if (WIFSIGNALED(status))
            std::printf("  FAIL: the case died of signal %d\n", WTERMSIG(status));
        else
            std::printf("  FAIL: exit %d\n", WEXITSTATUS(status));
    }
    std::printf(failures ? "%d case(s) failed\n" : "all cases passed\n", failures);
    return failures ? 1 : 0;
}
