// aw-nx (2026-11-30): tools/guest_cas.py's REX_GUEST_CAS with the read in place of a swap that stores the value it
// compares with, against the plain swap. Any host (the Switch's form: AArch64 under qemu-user):
//   python3 tools/guest_cas.py --macros /tmp/guest_cas_macros.inc
//   sed -i 's/ \[\[unlikely\]\] __asm__/ __asm__/' /tmp/guest_cas_macros.inc   (GCC 13 refuses the attribute there)
//   aarch64-linux-gnu-g++ -std=c++20 -O2 -static -pthread -I/tmp tools/test_guest_cas.cpp -o /tmp/test_guest_cas
//   qemu-aarch64-static /tmp/test_guest_cas
// 1. One thread: every (word, compared, new) of the edge values and random ones, 32 and 64 bits, in each setting of
//    the three bytes: the result and the word left behind are the plain swap's.
// 2. Four threads on one word: a counter raised only through REX_GUEST_CAS (the new value differs: a real swap)
//    while every thread also runs the same-value form on it (the 360's InterlockedCompareExchange write-back): no
//    increment is lost, and a same-value form that says "equal" saw a value the counter did hold (never above it).
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <random>
#include <thread>
#include <vector>

extern "C" {
unsigned char g_rex_atomic_legacy_barrier = 0;
unsigned char g_rex_guest_cas_seq_cst = 0;
unsigned char g_rex_guest_cas_same_writes = 0;
}
#include "guest_cas_macros.inc"

template <typename T>
static unsigned long long Sweep(const std::vector<T>& values, unsigned long long* different) {
  unsigned long long compared = 0;
  for (T word : values)
    for (T e : values)
      for (T d : values) {
        T a = word, b = word;
        T expected = e;
        const bool plain = __atomic_compare_exchange_n(&a, &expected, d, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        // the generated code's argument types: the compared value signed, the new one unsigned
        const bool form = REX_GUEST_CAS(&b, static_cast<std::make_signed_t<T>>(e), d);
        ++compared;
        if (plain != form || a != b) {
          if (++*different <= 8)
            std::printf("DIFFERENT: word %llx compared %llx new %llx -> plain %d %llx, form %d %llx\n",
                        (unsigned long long)word, (unsigned long long)e, (unsigned long long)d, plain,
                        (unsigned long long)a, form, (unsigned long long)b);
        }
      }
  return compared;
}

int main() {
  unsigned long long compared = 0, different = 0;
  std::mt19937_64 rng(20261130u);
  std::vector<uint32_t> v32 = {0u, 1u, 2u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu, 0xFFFFFF7Fu, 0x01000000u, 37u};
  std::vector<uint64_t> v64 = {0u, 1u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu, 0x100000000ull, 0x7FFFFFFFFFFFFFFFull,
                               0x8000000000000000ull, 0xFFFFFFFFFFFFFFFFull};
  for (int i = 0; i < 40; ++i) {
    v32.push_back(static_cast<uint32_t>(rng()));
    v64.push_back(rng());
  }
  for (int setting = 0; setting < 8; ++setting) {
    g_rex_guest_cas_same_writes = setting & 1;
    g_rex_guest_cas_seq_cst = (setting >> 1) & 1;
    g_rex_atomic_legacy_barrier = (setting >> 2) & 1;
    compared += Sweep(v32, &different);
    compared += Sweep(v64, &different);
  }
  g_rex_guest_cas_same_writes = g_rex_guest_cas_seq_cst = g_rex_atomic_legacy_barrier = 0;

  constexpr uint32_t kPerThread = 200000;
  constexpr int kThreads = 4;
  uint32_t word = 0;
  std::atomic<unsigned long long> same_true{0}, above{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t)
    threads.emplace_back([&] {
      unsigned long long seen = 0, wrong = 0;
      for (uint32_t n = 0; n < kPerThread;) {
        const uint32_t loaded = __atomic_load_n(&word, __ATOMIC_RELAXED);
        // the write-back of a failed compare: stores the loaded word
        if (REX_GUEST_CAS(&word, static_cast<int32_t>(loaded), loaded)) {
          ++seen;
          if (loaded > __atomic_load_n(&word, __ATOMIC_RELAXED)) ++wrong;  // the counter only rises
        }
        if (REX_GUEST_CAS(&word, static_cast<int32_t>(loaded), loaded + 1)) ++n;
      }
      same_true += seen;
      above += wrong;
    });
  for (auto& t : threads) t.join();
  const bool counter_ok = word == kPerThread * kThreads && above == 0;
  std::printf("guest compare-and-swap: %llu swaps compared, %llu different; %d threads: counter %u of %u, %llu "
              "same-value forms said equal, %llu of them above the counter\n",
              compared, different, kThreads, word, kPerThread * kThreads, (unsigned long long)same_true,
              (unsigned long long)above);
  return (different || !counter_ok) ? 1 : 0;
}
