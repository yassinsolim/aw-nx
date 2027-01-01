// A boundary the recorder waits at (gpu/vulkan/segment_gate.h): what the
// consumer decides is what the recorder is told, whether it was there first or
// not; where another thread decides as well, the first decision stands and all
// three agree on it. A lost wake is a wait for ever: the test's time-out.
#include "gpu/vulkan/segment_gate.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <thread>

using vk::renderer::SegmentGate;

namespace
{
    constexpr uint32_t kGates = 1024;
    constexpr uint32_t kRounds = 100;

    void Pause(uint32_t steps)
    {
        for (uint32_t i = 0; i < steps; i++) std::atomic_signal_fence(std::memory_order_seq_cst);
    }

    int Failed(const char* what, uint32_t at)
    {
        std::printf("FAILED: %s (gate %u)\n", what, at);
        return 1;
    }
}

int main()
{
    // One thread: the first decision stands, and opening forgets it.
    for (const bool split : { false, true })
    {
        SegmentGate gate;
        if (gate.Settle(split) != split || gate.Settle(!split) != split || gate.Await() != split)
            return Failed("the first decision did not stand", split);
        gate.Open();
        if (gate.Settle(!split) != !split || gate.Await() != !split)
            return Failed("opened again, it kept the decision before", split);
    }

    // The recorder long asleep at it.
    for (uint32_t i = 0; i < 50; i++)
    {
        SegmentGate gate;
        bool told = false;
        std::thread recorder([&] { told = gate.Await(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        gate.Settle(i & 1);
        recorder.join();
        if (told != bool(i & 1)) return Failed("asleep, told the other decision", i);
    }

    // A frame slot's gates used round after round, the decision and the wait
    // met at every distance, and a third thread splitting some of them.
    auto gates = std::make_unique<SegmentGate[]>(kGates);
    auto decided = std::make_unique<bool[]>(kGates);
    auto told = std::make_unique<bool[]>(kGates);
    for (uint32_t round = 0; round < kRounds; round++)
    {
        for (uint32_t i = 0; i < kGates; i++) gates[i].Open();
        std::thread recorder([&] {
            for (uint32_t i = 0; i < kGates; i++)
            {
                Pause((i * 7 + round) % 61);
                told[i] = gates[i].Await();
            }
        });
        std::atomic<uint32_t> wrong{ UINT32_MAX };
        std::thread ender([&] {
            for (uint32_t i = round % 3; i < kGates; i += 3)
            {
                const bool split = gates[i].Settle(true);
                if (gates[i].Settle(false) != split) wrong = i;
            }
        });
        for (uint32_t i = 0; i < kGates; i++)
        {
            Pause((i * 13 + round) % 89);
            decided[i] = gates[i].Settle((i + round) % 5 == 0);
        }
        recorder.join();
        ender.join();
        if (wrong != UINT32_MAX) return Failed("a decision changed", wrong);
        for (uint32_t i = 0; i < kGates; i++)
        {
            if (told[i] != decided[i]) return Failed("the recorder was told the other decision", i);
            if ((i + round) % 5 == 0 && !decided[i]) return Failed("split by every thread that asked, and joined", i);
            if (i % 3 != round % 3 && decided[i] != ((i + round) % 5 == 0))
                return Failed("not what the one thread that decided said", i);
        }
    }
    std::printf("segment-gate: ok, %u gates\n", kGates * kRounds);
    return 0;
}
