// MW2_LOD_BIAS=<1 to 8>: how many times nearer than on the console a model
// changes to its coarser meshes. 1, and unset, is the console's. The Switch
// sets 4 while the frame is adaptive (switch/system_switch.cpp).
//
// Advanced Warfare's three executables have the same function (title.h) and
// the same dead settings: R_RegisterDvars (sub_825A3C08 in its campaign)
// registers r_forceLod and r_*LodDist for a XModelSetTestLods (sub_824D71F0)
// that is a `blr`. Its r_clampLodScale (0 to 2) is a floor under both of the
// scales its callers multiply the distance by (sub_825D07A0), the cull's as
// well as the meshes', so raising it would also stop drawing models sooner.
//
// A model carries up to four meshes, each with the distance it is drawn
// within, and XModelGetLodForDist picks one: the first whose distance the
// model's own (scaled for the field of view by its callers) is under. The
// title registers the PC game's settings for this -- r_highLodDist,
// r_mediumLodDist, r_lowLodDist, r_lowestLodDist and r_forceLod, cheats all
// (R_RegisterDvars, sub_823A2F98 in the disc's campaign) -- but what they
// would set, XModelSetTestLods (sub_82300BC8), is a lone `blr` in the
// console's build: forcing the lowest mesh with them draws the same indices
// as before. The PC's r_lodScaleRigid and r_lodBiasRigid are not in the
// executables at all. So the choice is made here, where every caller passes:
// the first of the function's two distances, the one the meshes are compared
// with, is multiplied. The second, which only decides whether a model beyond
// its last mesh's distance is drawn at all, is left alone, so nothing
// disappears sooner than on the console and what a player can see of another
// is the same on every device in a match. MW2_SMALL_MODELS (small_models.h),
// off unless asked, is the exception: it leaves out a map's own fixed models
// where they are tiny on the screen, and no player, weapon or vehicle.
#include <ppc_recomp_shared.h>
#include "title.h"
#include "env.h"
#include "live_options.h"
#include "log.h"
#include "small_models.h"

#include <atomic>

#ifdef T_XModelGetLodForDist

namespace
{
    constexpr double kConsole = 1.0, kMost = 8.0;
    // 0 until the switch has been read.
    std::atomic<double> g_bias{ 0.0 };

    double Given(double asked)
    {
        if (!(asked >= kConsole && asked <= kMost))
        {
            LOGW("detail: MW2_LOD_BIAS is from 1 to 8, not %g", asked);
            return kConsole;
        }
        if (asked != kConsole)
            LOGI("detail: a model changes to its coarser meshes %g times nearer than on the console (MW2_LOD_BIAS)", asked);
        return asked;
    }

    double Bias()
    {
        double bias = g_bias.load(std::memory_order_relaxed);
        if (bias != 0.0) return bias;
        const double given = Given(env::Real("MW2_LOD_BIAS", kConsole));
        // A bias set while this read the switch is the newer of the two.
        return g_bias.compare_exchange_strong(bias, given, std::memory_order_relaxed) ? given : bias;
    }

#ifdef T_StaticModelLodFirst
    // MW2_SMALL_MODELS, in lines of a 720-line picture; 0 is off.
    double SmallModels()
    {
        static const double lines = [] {
            const double asked = env::Real("MW2_SMALL_MODELS", 0.0);
            if (asked == 0.0) return 0.0;
            if (!(asked > 0.0 && asked <= small_models::kMost))
            {
                LOGW("detail: MW2_SMALL_MODELS is from 0 to %g, not %g", small_models::kMost, asked);
                return 0.0;
            }
            LOGI("detail: a map's fixed model of fewer than %g lines of 720 is not drawn (MW2_SMALL_MODELS)", asked);
            return asked;
        }();
        return lines;
    }
#endif
}

// (model, the distance its meshes are compared with, the distance its last
// mesh is culled by) -> the mesh, or -1 for none
GUEST_HOOK(T_XModelGetLodForDist)
{
#ifdef T_StaticModelLodFirst
    if (const double lines = SmallModels(); lines != 0.0)
    {
        // The adders of a map's fixed models stand together in the
        // executable, so who asks is told by where the call returns to.
        constexpr uint32_t kFirst = GUEST_ADDR(T_StaticModelLodFirst), kLast = GUEST_ADDR(T_StaticModelLodLast);
        if (uint32_t(ctx.lr) - kFirst <= kLast - kFirst && !small_models::g_leftIn.load(std::memory_order_relaxed))
        {
            PPCRegister radius;
            radius.u32 = PPC_LOAD_U32(ctx.r3.u32 + small_models::kRadiusOffset);
            if (small_models::Below(radius.f32, ctx.f2.f64, lines))
            {
                ctx.r3.s64 = -1;
                return;
            }
        }
    }
#endif
    ctx.f1.f64 *= Bias();
    GUEST_ORIG(T_XModelGetLodForDist)(ctx, base);
}

bool live::SetDetailBias(double bias)
{
    g_bias.store(Given(bias), std::memory_order_relaxed);
    return true;
}

#else

bool live::SetDetailBias(double) { return false; }

#endif
