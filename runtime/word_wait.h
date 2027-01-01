#pragma once
// A thread asleep until a word changes, by the system's own wait on an
// address: Horizon's address arbiter, Linux's and Android's futex.
//
// std::atomic's wait is the same thing only where the library knows the
// system's call. devkitA64's libstdc++ knows none for Horizon: every wait
// there yields a few times and then sleeps on a condition variable out of a
// table of sixteen shared by address, and every notify takes that entry's
// mutex and wakes all of its sleepers, whatever word they wait for.
#include <atomic>
#include <cstdint>

namespace word
{
    // Returns once `word` is not `seen`, and may return sooner: the caller
    // looks again. A Wake that follows the change is not missed, whether it
    // comes before the sleep or after.
    void Wait(std::atomic<uint32_t>& word, uint32_t seen);
    void WakeOne(std::atomic<uint32_t>& word);
    void WakeAll(std::atomic<uint32_t>& word);
}
