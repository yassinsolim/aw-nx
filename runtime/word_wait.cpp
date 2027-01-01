#include "word_wait.h"

#if defined(MW2_SWITCH)
// Not <switch.h>, as in kernel/objects.cpp.
extern "C" {
#include <switch/types.h>
#include <switch/kernel/svc.h>
}
#elif defined(__linux__)
#include <climits>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

static_assert(sizeof(std::atomic<uint32_t>) == sizeof(uint32_t) && std::atomic<uint32_t>::is_always_lock_free,
              "the system reads the word itself");

void word::Wait(std::atomic<uint32_t>& word, uint32_t seen)
{
#if defined(MW2_SWITCH)
    // The arbiter compares signed 32-bit values.
    svcWaitForAddress(&word, ArbitrationType_WaitIfEqual, int32_t(seen), -1);
#elif defined(__linux__)
    syscall(SYS_futex, &word, FUTEX_WAIT_PRIVATE, seen, nullptr, nullptr, 0);
#else
    word.wait(seen, std::memory_order_seq_cst);
#endif
}

void word::WakeOne(std::atomic<uint32_t>& word)
{
#if defined(MW2_SWITCH)
    svcSignalToAddress(&word, SignalType_Signal, 0, 1);
#elif defined(__linux__)
    syscall(SYS_futex, &word, FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
#else
    word.notify_one();
#endif
}

void word::WakeAll(std::atomic<uint32_t>& word)
{
#if defined(MW2_SWITCH)
    // No count, or a negative one, is every sleeper.
    svcSignalToAddress(&word, SignalType_Signal, 0, -1);
#elif defined(__linux__)
    syscall(SYS_futex, &word, FUTEX_WAKE_PRIVATE, INT_MAX, nullptr, nullptr, 0);
#else
    word.notify_all();
#endif
}
