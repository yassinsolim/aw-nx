#pragma once

// Another thread's stack, as the stall and hang dumps take it (crash.cpp).
//
// The dumper asks the thread with a signal, and the thread's handler answers
// with where it is. This is the old answer: the handler walks and prints its
// own stack, as crash.cpp's ThreadDumpHandler did through DumpBacktrace.

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <csignal>
#include <pthread.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>
#include <execinfo.h>

namespace thread_sample
{
    struct Bounds { uintptr_t lo = 0, hi = 0; };
    struct Frames { uintptr_t pc[64]; int count = 0; };
    struct Target { pid_t tid = 0; Bounds stack; };

    // The calling thread, from ordinary code (it may allocate).
    inline Target Self()
    {
        Target t;
        t.tid = pid_t(syscall(SYS_gettid));
        return t;
    }

    enum class Result { Taken, NoAnswer, Gone, Busy };

    namespace detail
    {
        enum : int { Idle, Asked, Taking, Done };
        inline std::atomic<int> state{Idle};
        inline std::atomic<pid_t> tid{0};
        inline Frames frames;
    }

    inline void OnSignal(int, siginfo_t*, void*)
    {
        const int saved = errno;
        if (pid_t(syscall(SYS_gettid)) == detail::tid.load(std::memory_order_acquire))
        {
            int expect = detail::Asked;
            if (detail::state.compare_exchange_strong(expect, detail::Taking))
            {
                void* at[64];
                const int n = backtrace(at, 64);
                std::fprintf(stderr, "\n[I] ---- thread stack (%d frames) ----\n", n);
                backtrace_symbols_fd(at, n, 2);
                for (int i = 0; i < n; ++i) detail::frames.pc[i] = uintptr_t(at[i]);
                detail::frames.count = n;
                detail::state.store(detail::Done, std::memory_order_release);
            }
        }
        errno = saved;
    }

    inline bool Install(int signal)
    {
        struct sigaction action {};
        action.sa_sigaction = OnSignal;
        action.sa_flags = SA_SIGINFO | SA_RESTART;
        sigemptyset(&action.sa_mask);
        return sigaction(signal, &action, nullptr) == 0;
    }

    inline Result Take(const Target& target, int signal, Frames& out, int timeoutMs = 200)
    {
        out.count = 0;
        detail::frames.count = 0;
        detail::tid.store(target.tid, std::memory_order_release);
        detail::state.store(detail::Asked, std::memory_order_release);
        if (syscall(SYS_tgkill, getpid(), target.tid, signal) != 0)
        {
            detail::state.store(detail::Idle);
            return Result::Gone;
        }
        for (int i = 0; i < timeoutMs; ++i)
        {
            if (detail::state.load(std::memory_order_acquire) == detail::Done)
            {
                out = detail::frames;
                detail::state.store(detail::Idle);
                return Result::Taken;
            }
            usleep(1000);
        }
        detail::state.store(detail::Idle);
        return Result::NoAnswer;
    }
}
