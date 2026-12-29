// MW2_NATIVE_ROUTINES=0: the title's own memcpy and XMemCpy. Unset, the host's.
//
// The title's copies four to 128 bytes at a time through registers the
// recompiled code keeps in memory, with a mark for the write watch after
// every store; the host's needs one mark a page. On Terrace it was 1.75 % of
// all the processor time of a frame (update 17), 3.5 % of the main thread's.
// XMemCpy, sixteen bytes at a time through the recompiled vector permutes, is
// the sound's: 2.8 % of a core in Exo Zombies.
#include <atomic>
#include <cstdint>
#include <cstring>
#include "mmio_hook.h"
#include <ppc_recomp_shared.h>
#include "title.h"
#include "native_routines.h"

#ifdef T_memcpy

namespace
{
    // The title's copies upwards, so ranges that overlap have a result of
    // their own that the host's need not give; neither may a range wrap past
    // the last address or leave the window it begins in. False: nothing done.
    bool Copy(uint8_t* base, uint32_t to, uint32_t from, uint32_t bytes)
    {
        if (!bytes) return true;
        const uint32_t apart = to > from ? to - from : from - to;
        const uint32_t toLast = to + bytes - 1, fromLast = from + bytes - 1;
        if (apart < bytes || toLast < to || fromLast < from) return false;
        const uint32_t target = PPC_EA(to), source = PPC_EA(from);
        if (PPC_EA(toLast) - target != bytes - 1 || PPC_EA(fromLast) - source != bytes - 1) return false;
        std::memcpy(base + target, base + source, bytes);
#ifdef __SWITCH__
        // After the data, as every store of the title's is marked.
        std::atomic_signal_fence(std::memory_order_release);
        for (uint32_t page = target >> 12; page <= (target + bytes - 1) >> 12; page++) MW2_MARK_EA(page << 12);
#endif
        return true;
    }
}

// (to, from, bytes) -> to
GUEST_HOOK(T_memcpy)
{
    if (!native_routines::On() || !Copy(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32)) GUEST_ORIG(T_memcpy)(ctx, base);
}

// The same: its copy goes upwards too.
GUEST_HOOK(T_XMemCpy)
{
    if (!native_routines::On() || !Copy(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32)) GUEST_ORIG(T_XMemCpy)(ctx, base);
}

#endif
