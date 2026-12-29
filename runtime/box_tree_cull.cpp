// MW2_NATIVE_ROUTINES=0: the title's own code walks its map's tree of boxes.
// Unset, box_tree_cull.h does: the same answer, a byte an item, in the
// host's own four-at-a-time arithmetic.
//
// It is the hottest work Advanced Warfare gives its threads: on Terrace the
// two functions of the walk that touch boxes were 9.4 % of all the processor
// time of a frame (update 17, sub_822B1918 and sub_822B1C50), spread over the
// main thread, the server's and the workers', each view a job of its own.
#include <cstdint>
// The stores' marks for the write watch, and the Switch 2's fold.
#include "mmio_hook.h"
#include <ppc_recomp_shared.h>
#include "title.h"
#include "box_tree_cull.h"
#include "env.h"
#include "log.h"
#include "native_routines.h"

#ifdef T_BoxTreeCull

namespace
{
    constexpr box_tree::Layout kLayout = T_BoxTreeCullLayout;

    struct Guest
    {
        uint8_t* base;
        uint32_t Load16(uint32_t address) const { return PPC_LOAD_U16(address); }
        uint32_t Load32(uint32_t address) const { return PPC_LOAD_U32(address); }
        const uint8_t* At(uint32_t address) const { return base + PPC_EA(address); }
        void See(uint32_t address) const { PPC_STORE_U8(address, 1); }
    };
}

// (the root node, the view's planes: pointers to each and how many)
GUEST_HOOK(T_BoxTreeCull)
{
    if (native_routines::On())
    {
        ctx.fpscr.enableFlushMode();
        box_tree::Walk<Guest> walk(Guest{ base }, kLayout, ctx.r13.u32);
        const uint32_t list = ctx.r4.u32;
        if (walk.Planes(list, PPC_LOAD_U32(list + kLayout.planeCount)))
        {
            walk.From(ctx.r3.u32);
            return;
        }
    }
    GUEST_ORIG(T_BoxTreeCull)(ctx, base);
}

#endif
