#pragma once

// Another thread's stack, as the stall and hang dumps take it (crash.cpp).
//
// The dumper asks the thread with a signal, and the thread's handler answers
// with where it is. The thread can be anywhere when the signal comes: inside
// the allocator holding its lock, inside the unwinder's cache, or writing a
// log line to a stderr pipe its reader is not reading. A handler that walked
// the stack with the unwinder and printed it needed those very things, and on
// a phone the thread never came back and the game stopped (BACKLOG, 27 Dec
// 04:27): the dumper gave up on it after its bound, but the thread still held
// the allocator's lock, and every thread that allocated after it waited.
//
// So the handler does nothing a signal handler may not: it follows the frame
// pointers from where the thread stopped, within the stack's bounds noted
// when the thread was registered, into one slot set aside for it, and says it
// is done. The dumper names and prints the frames on its own thread
// afterwards. The game and its recompiled code are built with frame pointers
// (cmake/android.cmake, cmake/game_library.cmake), as is this check's test.

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <csignal>
#include <dlfcn.h>
#include <pthread.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <ucontext.h>
#include <unistd.h>

namespace thread_sample
{
    struct Bounds { uintptr_t lo = 0, hi = 0; };
    // pc[1] is from the link register, not from a frame record, if callerFromLr.
    struct Frames { uintptr_t pc[64]; int count = 0; bool callerFromLr = false; };
    struct Target { pid_t tid = 0; Bounds stack; };

    // The calling thread and its stack, from ordinary code (it may allocate:
    // on the main thread the C library reads /proc/self/maps for it).
    inline Target Self()
    {
        Target t;
        t.tid = pid_t(syscall(SYS_gettid));
        pthread_attr_t attr;
        if (pthread_getattr_np(pthread_self(), &attr) == 0)
        {
            void* base = nullptr;
            size_t size = 0;
            if (pthread_attr_getstack(&attr, &base, &size) == 0 && base && size)
                t.stack = {uintptr_t(base), uintptr_t(base) + size};
            pthread_attr_destroy(&attr);
        }
        return t;
    }

    // A thread stopped in a function that has made its frame record and then a
    // call holds that call's return address in the link register (arm64 x30),
    // which points into the function itself. The walk cannot tell that from
    // the caller of a leaf, so it lists x30 as frame #01 (callerFromLr). The
    // dumper calls this before it prints: it drops frame #01 when it is in
    // the same function as frame #00, which no caller of a function is, except
    // when the function calls itself. For ordinary code, not for a signal
    // handler: it names the addresses with dladdr.
    inline void DropRepeatedCaller(Frames& f)
    {
        if (!f.callerFromLr || f.count < 2) return;
        f.callerFromLr = false;
        Dl_info stopped, caller;
        if (!dladdr(reinterpret_cast<void*>(f.pc[0]), &stopped) || !stopped.dli_saddr) return;
        if (!dladdr(reinterpret_cast<void*>(f.pc[1] - 1), &caller) || caller.dli_saddr != stopped.dli_saddr) return;
        for (int i = 2; i < f.count; ++i) f.pc[i - 1] = f.pc[i];
        --f.count;
    }

    enum class Result { Taken, NoAnswer, Gone, Busy };

    namespace detail
    {
        // One question at a time. Idle -> Asked by the dumper; Asked ->
        // Taking by the asked thread's handler, which walks, then -> Done;
        // Asked -> Idle by the dumper when the bound has passed. A late
        // answer finds the state not Asked, or the question not its own, and
        // does nothing.
        enum : int { Idle, Asked, Taking, Done };
        inline std::atomic<int> state{Idle};
        inline std::atomic<bool> claimed{false};
        inline std::atomic<pid_t> tid{0};
        inline Bounds bounds;
        inline Frames frames;

        inline uintptr_t Strip(uintptr_t address)
        {
#if defined(__aarch64__)
            // A return address may carry a pointer authentication code
            // (case C0062's phone checks them): XPACLRI takes it off x30, and
            // is a no-op where there is none.
            register uintptr_t x30 asm("x30") = address;
            asm volatile("hint #7" : "+r"(x30));
            return x30;
#else
            return address;
#endif
        }

        // Follows the frame records: each is {caller's record, return
        // address}, on the stack, above where the thread stopped and above
        // the record before it. Reads nothing outside the stack's bounds.
        inline void Walk(const ucontext_t& context, const Bounds& stack, Frames& out)
        {
            out.count = 0;
            out.callerFromLr = false;
            uintptr_t pc = 0, fp = 0, sp = 0, lr = 0;
#if defined(__aarch64__)
            pc = context.uc_mcontext.pc;
            fp = context.uc_mcontext.regs[29];
            sp = context.uc_mcontext.sp;
            lr = Strip(context.uc_mcontext.regs[30]);
            constexpr uintptr_t align = 15;
#elif defined(__x86_64__)
            pc = context.uc_mcontext.gregs[REG_RIP];
            fp = context.uc_mcontext.gregs[REG_RBP];
            sp = context.uc_mcontext.gregs[REG_RSP];
            constexpr uintptr_t align = 7;
#else
            (void)context;
            (void)stack;
            return;
#endif
            out.pc[out.count++] = pc;
            const uintptr_t lo = stack.lo > sp ? stack.lo : sp;
            const uintptr_t hi = stack.hi;
            auto inside = [&](uintptr_t record) {
                return (record & align) == 0 && record >= lo && record <= hi - 2 * sizeof(uintptr_t);
            };
            if (hi <= lo) return;
            // Stopped before its own record was made (a leaf, or a prologue):
            // its caller is only in the link register. (If the record was
            // made and a call came after, x30 is that call's return address
            // and this adds a repeat of the function stopped; the dumper
            // drops it with DropRepeatedCaller.)
            if (lr && (!inside(fp) || Strip(reinterpret_cast<const uintptr_t*>(fp)[1]) != lr))
            {
                out.pc[out.count++] = lr;
                out.callerFromLr = true;
            }
            while (out.count < 64 && inside(fp))
            {
                const uintptr_t* record = reinterpret_cast<const uintptr_t*>(fp);
                const uintptr_t next = record[0];
                const uintptr_t ret = Strip(record[1]);
                if (!ret) break;
                out.pc[out.count++] = ret;
                if (next <= fp) break;
                fp = next;
            }
        }
    }

    // The handler. Async-signal-safe: atomics, one system call, reads of the
    // thread's own stack, writes to the slot.
    inline void OnSignal(int, siginfo_t*, void* context)
    {
        const int saved = errno;
        // A late answer to an earlier question (the thread had the signal
        // blocked, or was away more than the bound) is not this thread's
        // question, and must not touch the slot: the slot is the next
        // thread's, and a visit that moved it out of Asked would make that
        // thread's own signal find it taken and do nothing.
        int expect = detail::Asked;
        if (context && pid_t(syscall(SYS_gettid)) == detail::tid.load(std::memory_order_relaxed) &&
            detail::state.compare_exchange_strong(expect, detail::Taking, std::memory_order_acq_rel))
        {
            if (pid_t(syscall(SYS_gettid)) == detail::tid.load(std::memory_order_relaxed))
            {
                detail::Walk(*static_cast<const ucontext_t*>(context), detail::bounds, detail::frames);
                detail::state.store(detail::Done, std::memory_order_release);
            }
            else
            {
                // The question changed under the first look: leave it open.
                detail::state.store(detail::Asked, std::memory_order_release);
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

    // Asks `target` for its stack with `signal` (whose handler is OnSignal)
    // and waits up to `timeoutMs` for the answer. Allocates nothing and takes
    // no lock, so a dump from a signal handler can call it. Busy if another
    // dump's question is open past the bound; Gone if the thread has ended.
    inline Result Take(const Target& target, int signal, Frames& out, int timeoutMs = 200)
    {
        out.count = 0;
        out.callerFromLr = false;
        for (int i = 0;; ++i)
        {
            bool expect = false;
            if (detail::claimed.compare_exchange_strong(expect, true, std::memory_order_acquire)) break;
            if (i >= timeoutMs) return Result::Busy;
            usleep(1000);
        }
        auto finish = [&](Result result) {
            if (result == Result::Taken) out = detail::frames;
            detail::state.store(detail::Idle, std::memory_order_relaxed);
            detail::claimed.store(false, std::memory_order_release);
            return result;
        };

        detail::frames.count = 0;
        detail::bounds = target.stack;
        detail::tid.store(target.tid, std::memory_order_relaxed);
        detail::state.store(detail::Asked, std::memory_order_release);
        if (syscall(SYS_tgkill, getpid(), target.tid, signal) != 0)
        {
            int expect = detail::Asked;
            detail::state.compare_exchange_strong(expect, detail::Idle);
            return finish(Result::Gone);
        }
        for (int i = 0; i < timeoutMs; ++i)
        {
            if (detail::state.load(std::memory_order_acquire) == detail::Done) return finish(Result::Taken);
            // Halfway: if an earlier late answer was in the slot just as the
            // signal came, the signal found it taken and did nothing. Ask
            // once more; an answered thread finds the slot not Asked.
            if (i == timeoutMs / 2 && i > 0) syscall(SYS_tgkill, getpid(), target.tid, signal);
            usleep(1000);
        }
        // Past the bound: withdraw the question, unless a walk is under way.
        // A walk reads only the stack and cannot wait on anything, so it ends.
        for (;;)
        {
            int expect = detail::Asked;
            if (detail::state.compare_exchange_strong(expect, detail::Idle, std::memory_order_acq_rel))
                return finish(Result::NoAnswer);
            if (expect == detail::Done)
            {
                std::atomic_thread_fence(std::memory_order_acquire);
                return finish(Result::Taken);
            }
            usleep(100);
        }
    }
}
