// D3D's waits for the command processor's reports (runtime/gpu/arena.cpp),
// both sides' threads run for real over a fake progress block: a report ends
// the wait for it however close the two come, though a report nobody waits for
// wakes nobody, and a wait nothing ends lasts as long as it was given.
#include "gpu/gpu.h"
#include "gpu/internal.h"
#include "guest.h"
#include "kernel/kernel.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

namespace
{
    alignas(64) uint8_t g_memory[4096]{};
    constexpr uint32_t kBlock = 0x100;
    using Clock = std::chrono::steady_clock;

    int Failed(const char* what, uint32_t at)
    {
        std::printf("FAILED: %s (report %u)\n", what, at);
        return 1;
    }
}

uint8_t* guest::Base() { return g_memory; }
uint32_t kernel::ToPhysical(uint32_t address) { return address; }
// Atomic here, as an aligned store is on the machines the game runs on.
void gpu::detail::WritePhysical(uint32_t address, uint32_t value)
{
    std::atomic_ref(reinterpret_cast<uint32_t&>(g_memory[address])).store(__builtin_bswap32(value));
}

int main()
{
    gpu::SetArenaProgressBlock(kBlock);

    // Nothing reported: as long as asked, and no longer by much.
    auto began = Clock::now();
    gpu::AwaitProgressChange(kBlock, 0, 20000);
    if (Clock::now() - began < std::chrono::milliseconds(19)) return Failed("a wait nothing ended was cut short", 0);

    // A reporter and a waiter that follow each other's word. A lost wake shows
    // as the whole of a wait given ten seconds.
    constexpr uint32_t kReports = 20000;
    std::atomic<uint32_t> seen{ 0 };
    began = Clock::now();
    std::thread waiter([&] {
        for (uint32_t i = 0; i < kReports; i++)
        {
            gpu::AwaitProgressChange(kBlock, i, 10'000'000);
            seen.store(i + 1, std::memory_order_release);
        }
    });
    bool stale = false;
    for (uint32_t i = 1; i <= kReports; i++)
    {
        for (uint32_t step = 0; step < i % 113; step++) std::atomic_signal_fence(std::memory_order_seq_cst);
        // Every so often long enough for the waiter to be asleep.
        if (i % 400 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        gpu::detail::ArenaProgress(kBlock + 4, i << 8);
        gpu::detail::ArenaProgress(kBlock, i);
        // A trailer from before it moves nothing.
        gpu::detail::ArenaProgress(kBlock, i - 1);
        if (uint32_t(*GuestPtr<be32>(kBlock)) != i) { stale = true; break; }
        while (seen.load(std::memory_order_acquire) != i) std::this_thread::yield();
    }
    if (stale) { waiter.detach(); return Failed("a stale report was taken", gpu::GetArenaSequence()); }
    waiter.join();
    if (Clock::now() - began > std::chrono::seconds(9)) return Failed("a report did not wake its waiter", kReports);

    // And D3D's own test: the sequence asked for, in the position's low bits.
    // Past every position above, so it is not reached until it is reported.
    constexpr uint32_t kFar = 0x7F000000;
    std::thread reporter([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        gpu::detail::ArenaProgress(kBlock + 4, kFar | ((kReports + 1) & 3));
        gpu::detail::ArenaProgress(kBlock, kReports + 1);
    });
    gpu::AwaitArenaProgress(kBlock, kFar, kReports + 1);
    const uint32_t position = *GuestPtr<be32>(kBlock + 4);
    reporter.join();
    if (position != (kFar | ((kReports + 1) & 3))) return Failed("the position waited for was not there", position);

    std::printf("arena-progress: ok, %u reports\n", kReports);
    return 0;
}
