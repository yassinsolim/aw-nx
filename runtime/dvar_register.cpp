// The one routine every dvar's registration goes through in Advanced
// Warfare's three programs (title.h's T_Dvar_Register), hooked here once for
// what the runtime does with a registration: the anisotropy's least as
// r_texFilterAnisoMin's default, before the dvar is made
// (texture_filtering.cpp), and in the campaign the load boost's two dvars,
// kept once they are (load_boost.cpp).
#include <ppc_recomp_shared.h>
#include "title.h"

#if defined(T_Dvar_Register)

#include "guest.h"
#include "load_boost.h"
#include "texture_filtering.h"

// (name r3, type r4, flags r5, value r6:r7, domain r8) -> the dvar.
GUEST_HOOK(T_Dvar_Register)
{
    const uint32_t name = ctx.r3.u32;
    if (name) ctx.r6.u64 = anisotropy::Registering(GuestPtr<const char>(name), ctx.r4.u32, ctx.r6.u64, ctx.r8.u64);
    GUEST_ORIG(T_Dvar_Register)(ctx, base);
#if !defined(AW_TITLE_MP)
    loadboost::Registered(name, ctx.r3.u32);
#endif
}

#endif
