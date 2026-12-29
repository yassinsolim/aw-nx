// MW2_NATIVE_ROUTINES=0: the title's own std::sort of its streamed images.
// Unset, priority_sort.h: the same order, without a call for every two
// images compared.
//
// The thread that streams images gives every one of them (5,600 of four
// levels) a new priority each frame and sorts those it holds. On Terrace the
// sort was a third of that thread's work, 6 % of a core (update 17).
#include <cstdint>
#include "mmio_hook.h"
#include <ppc_recomp_shared.h>
#include "title.h"
#include "native_routines.h"
#include "priority_sort.h"

#ifdef T_SortImages

// std::sort's own loop (first, last, how deep it may go, the comparison), of
// any list of two-byte ids; only the one by priority is done here.
GUEST_HOOK(T_SortImages)
{
    const uint32_t first = ctx.r3.u32, last = ctx.r4.u32;
    if (native_routines::On() && ctx.r6.u32 == T_SortImagesByPriority && last > first
        && priority_sort::Sort(base + PPC_EA(first), (last - first) / 2, base + PPC_EA(T_ImagePriorities)))
    {
#ifdef __SWITCH__
        for (uint32_t page = PPC_EA(first) >> 12; page <= PPC_EA(last - 1) >> 12; page++) MW2_MARK_EA(page << 12);
#endif
        return;
    }
    GUEST_ORIG(T_SortImages)(ctx, base);
}

#endif
