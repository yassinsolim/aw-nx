#pragma once
// The guard of AW_NX_SP_UNMARKED (a build option, OFF; runtime/mmio_hook.h).
//
// With it the guest's stores at an offset from r1 leave no dirty mark, which is
// right only while no guest stack is in the memory the GPU's watch reads, the
// physical bank from guest::kPhysicalBase up (gpu/memory_watch.cpp). Every
// stack comes from the heap, which ends there, so this cannot speak today: it
// is for the day a stack comes from somewhere else. Whoever makes a guest
// stack names it here.
#include <atomic>
#include <cstdint>
#include "../guest_memory.h"
#include "../log.h"

namespace kernel
{
    // True when it warned: a build with the option, and the first stack named
    // that reaches the watched memory. Nothing at all without the option.
    inline bool NoteGuestStack([[maybe_unused]] uint32_t base, [[maybe_unused]] uint32_t bytes)
    {
#if defined(AW_NX_SP_UNMARKED)
        static std::atomic<bool> said{ false };
        if (uint64_t(base) + bytes <= guest::kPhysicalBase || said.exchange(true, std::memory_order_relaxed))
            return false;
        LOGW("AW_NX_SP_UNMARKED: the guest stack at %08X (%u bytes) reaches the memory the GPU's watch reads "
             "(%08X up): stores into it leave no mark, and what the renderer reads there can be stale",
             base, bytes, guest::kPhysicalBase);
        return true;
#else
        return false;
#endif
    }
}
