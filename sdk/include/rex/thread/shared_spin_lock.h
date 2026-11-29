#pragma once
/**
 * @file        thread/shared_spin_lock.h
 * @brief       A reader-writer lock in one word whose readers never wait for each other and nobody sleeps in the
 *              kernel.
 *
 * aw-nx (2026-11-29, kernel_handle_lookup_shared). For data read very often for a few instructions and written
 * rarely (the kernel's handle table: Advanced Warfare looks 25,000 handles up a second in Seoul, from six threads).
 * A mutex there makes the readers wait for each other, and on Horizon a guest thread (priority 59, time-sliced, more
 * of them runnable than cores) that loses its core inside the lock holds every other lookup up until it runs again:
 * the console's sampler had the game's main thread 3.9 % of its samples in that mutex.
 *
 * Here a reader adds itself to the word and is in unless a writer's bit is set; readers do not exclude each other, so
 * one that loses its core holds up nobody but a writer. A writer sets its bit (new readers then stay out) and waits
 * for the readers inside to leave. Waiting is a CPU yield, and after kSpins of them the scheduler's (the other side
 * may have lost its core). Not recursive, not fair between writers, and a reader must not ask for the write lock.
 * Models std::shared_mutex's lock / unlock / lock_shared / unlock_shared (std::shared_lock, std::lock_guard).
 */

#include <atomic>
#include <cstdint>
#include <thread>

namespace rex::thread {

class SharedSpinLock {
 public:
  SharedSpinLock() = default;
  SharedSpinLock(const SharedSpinLock&) = delete;
  SharedSpinLock& operator=(const SharedSpinLock&) = delete;

  // True when the first try got in (no writer was there).
  bool lock_shared() {
    if (!(state_.fetch_add(1, std::memory_order_acquire) & kWriter)) {
      return true;
    }
    for (;;) {
      // A writer holds or wants the lock: out again (it waits for the count to drop), and back once its bit is gone.
      state_.fetch_sub(1, std::memory_order_release);
      for (uint32_t spins = 0; state_.load(std::memory_order_relaxed) & kWriter; ++spins) {
        Pause(spins);
      }
      if (!(state_.fetch_add(1, std::memory_order_acquire) & kWriter)) {
        return false;
      }
    }
  }
  void unlock_shared() { state_.fetch_sub(1, std::memory_order_release); }

  void lock() {
    for (uint32_t spins = 0;; ++spins) {
      uint32_t seen = state_.load(std::memory_order_relaxed);
      if (!(seen & kWriter) &&
          state_.compare_exchange_weak(seen, seen | kWriter, std::memory_order_acquire, std::memory_order_relaxed)) {
        break;
      }
      Pause(spins);
    }
    // The bit is this writer's: readers that add themselves from now on see it and leave without reading. Those
    // already inside finish (a few loads and a retain each).
    for (uint32_t spins = 0; state_.load(std::memory_order_acquire) != kWriter; ++spins) {
      Pause(spins);
    }
  }
  void unlock() { state_.fetch_and(~kWriter, std::memory_order_release); }

 private:
  static constexpr uint32_t kWriter = 0x80000000u;
  static constexpr uint32_t kSpins = 64;

  static void Pause(uint32_t spins) {
    if (spins < kSpins) {
#if defined(__aarch64__)
      asm volatile("yield" ::: "memory");
#elif defined(__x86_64__) || defined(__i386__)
      __builtin_ia32_pause();
#endif
    } else {
      std::this_thread::yield();
    }
  }

  std::atomic<uint32_t> state_{0};
};

}  // namespace rex::thread
