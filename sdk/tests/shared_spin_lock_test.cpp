// aw-nx (2026-11-29, kernel_handle_lookup_shared): stress test of rex/thread/shared_spin_lock.h as the kernel's
// handle table uses it (sdk/src/system/util/object_table.cpp): lookups on the reader's side read an entry and retain
// its object; adds, removals and the table's growth on the writer's side.
//
//   1. Exclusion: writers change two words in two steps; a reader that sees them differ, or a writer that finds
//      another writer or a reader inside, is a failure.
//   2. The table: a slot's object is retained under the reader's side and released after; the remover clears the slot
//      under the writer's side and only then drops the table's reference. An object is marked dead when its count
//      reaches 0 (and never freed, so a retain of a dead object is seen, not a crash); the table is reallocated to a
//      new place now and then, the old place poisoned.
//   3. Readers do not wait for each other: a reader inside while another enters (both must get in at the first try).
//
//   shared_spin_lock_test [seconds=4]
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <random>
#include <shared_mutex>
#include <thread>
#include <vector>

#include <rex/thread/shared_spin_lock.h>

using rex::thread::SharedSpinLock;
using namespace std::chrono;

namespace {

std::atomic<long long> g_failures{0};

bool Exclusion(int seconds) {
  SharedSpinLock lock;
  volatile uint64_t a = 0, b = 0;
  std::atomic<int> writers_in{0}, readers_in{0};
  std::atomic<bool> stop{false};
  std::atomic<long long> reads{0}, writes{0}, contended{0};
  std::vector<std::thread> threads;
  for (int r = 0; r < 6; ++r)
    threads.emplace_back([&] {
      long long n = 0, c = 0;
      while (!stop.load(std::memory_order_relaxed)) {
        if (!lock.lock_shared()) ++c;
        readers_in.fetch_add(1);
        if (a != b || writers_in.load() != 0) g_failures.fetch_add(1);
        readers_in.fetch_sub(1);
        lock.unlock_shared();
        ++n;
      }
      reads.fetch_add(n);
      contended.fetch_add(c);
    });
  for (int w = 0; w < 2; ++w)
    threads.emplace_back([&, w] {
      std::mt19937 rng(w + 1);
      long long n = 0;
      while (!stop.load(std::memory_order_relaxed)) {
        {
          std::lock_guard<SharedSpinLock> guard(lock);
          if (writers_in.fetch_add(1) != 0 || readers_in.load() != 0) g_failures.fetch_add(1);
          a = a + 1;
          if (rng() % 64 == 0) std::this_thread::yield();  // a writer that loses its core inside
          b = b + 1;
          writers_in.fetch_sub(1);
        }
        ++n;
        for (volatile unsigned i = rng() % 200; i > 0; i = i - 1) {
        }
      }
      writes.fetch_add(n);
    });
  std::this_thread::sleep_for(std::chrono::seconds(seconds));
  stop = true;
  for (auto& t : threads) t.join();
  const bool ok = g_failures.load() == 0 && a == b && a == static_cast<uint64_t>(writes.load());
  std::printf("exclusion: %lld reads (%lld found a writer), %lld writes, both words %llu: %s\n", reads.load(),
              contended.load(), writes.load(), static_cast<unsigned long long>(a), ok ? "ok" : "FAILED");
  return ok;
}

struct Object {
  std::atomic<int> refs{1};
  std::atomic<bool> dead{false};
  void Retain() {
    if (dead.load() || refs.fetch_add(1) <= 0) g_failures.fetch_add(1);  // retained after its last release
  }
  void Release() {
    if (refs.fetch_sub(1) == 1) dead = true;
  }
};

bool Table(int seconds) {
  constexpr uint32_t kSlots = 64;
  SharedSpinLock lock;
  std::mutex writers;  // the global critical region's place: one writer at a time, taken first
  Object** table = static_cast<Object**>(calloc(kSlots, sizeof(Object*)));
  std::vector<Object*> all;  // never freed while the test runs
  std::mutex all_mutex;
  std::atomic<bool> stop{false};
  std::atomic<long long> lookups{0}, hits{0}, adds{0}, removes{0}, moves{0};
  std::vector<std::thread> threads;
  for (int r = 0; r < 6; ++r)
    threads.emplace_back([&, r] {
      std::mt19937 rng(r * 31 + 7);
      long long n = 0, h = 0;
      while (!stop.load(std::memory_order_relaxed)) {
        Object* object;
        {
          std::shared_lock<SharedSpinLock> guard(lock);
          object = table[rng() % kSlots];
          if (reinterpret_cast<uintptr_t>(object) == 0xDEADDEADDEADDEADull) {
            g_failures.fetch_add(1);  // read the table's old place
            object = nullptr;
          }
          if (object) object->Retain();
        }
        if (object) {
          ++h;
          object->Release();
        }
        ++n;
      }
      lookups.fetch_add(n);
      hits.fetch_add(h);
    });
  for (int w = 0; w < 2; ++w)
    threads.emplace_back([&, w] {
      std::mt19937 rng(w * 977 + 5);
      while (!stop.load(std::memory_order_relaxed)) {
        const uint32_t slot = rng() % kSlots;
        std::lock_guard<std::mutex> region(writers);
        if (rng() % 512 == 0) {
          std::lock_guard<SharedSpinLock> guard(lock);
          Object** moved = static_cast<Object**>(malloc(kSlots * sizeof(Object*)));
          for (uint32_t i = 0; i < kSlots; ++i) {
            moved[i] = table[i];
            table[i] = reinterpret_cast<Object*>(0xDEADDEADDEADDEADull);
          }
          table = moved;  // the old place is leaked on purpose: a late reader finds the poison
          moves.fetch_add(1);
        } else if (table[slot]) {
          Object* object = table[slot];
          {
            std::lock_guard<SharedSpinLock> guard(lock);
            table[slot] = nullptr;
          }
          object->Release();
          removes.fetch_add(1);
        } else {
          Object* object = new Object;
          {
            std::lock_guard<std::mutex> keep(all_mutex);
            all.push_back(object);
          }
          std::lock_guard<SharedSpinLock> guard(lock);
          table[slot] = object;
          adds.fetch_add(1);
        }
      }
    });
  std::this_thread::sleep_for(std::chrono::seconds(seconds));
  stop = true;
  for (auto& t : threads) t.join();
  long long live = 0, wrong = 0;
  for (uint32_t i = 0; i < kSlots; ++i) live += table[i] != nullptr;
  for (Object* object : all) {
    const int refs = object->refs.load();
    if (refs != 0 && refs != 1) ++wrong;  // every lookup's retain was released again
    if ((refs == 0) != object->dead.load()) ++wrong;
  }
  const bool ok = g_failures.load() == 0 && wrong == 0 && adds.load() - removes.load() == live;
  std::printf("table: %lld lookups (%lld found an object), %lld adds, %lld removes, %lld moves of the table, %lld "
              "objects with a wrong count: %s\n",
              lookups.load(), hits.load(), adds.load(), removes.load(), moves.load(), wrong, ok ? "ok" : "FAILED");
  for (Object* object : all) delete object;
  return ok;
}

bool ReadersTogether() {
  SharedSpinLock lock;
  const bool first = lock.lock_shared();
  bool second = false;
  std::thread other([&] {
    second = lock.lock_shared();  // would hang here if a reader excluded a reader
    lock.unlock_shared();
  });
  other.join();
  lock.unlock_shared();
  lock.lock();  // and the word is back at 0: a writer gets in
  lock.unlock();
  const bool ok = first && second;
  std::printf("two readers inside together, then a writer: %s\n", ok ? "ok" : "FAILED");
  return ok;
}

}  // namespace

int main(int argc, char** argv) {
  const int seconds = argc > 1 ? std::atoi(argv[1]) : 4;
  bool ok = ReadersTogether();
  ok &= Exclusion(seconds);
  ok &= Table(seconds);
  std::printf("%lld failures\n%s\n", g_failures.load(), ok ? "ALL OK" : "FAILED");
  return ok ? 0 : 1;
}
