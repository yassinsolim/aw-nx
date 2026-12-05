// MW2_LOD_BIAS=<1 to 8>: how many times nearer than on the console a model
// changes to its coarser meshes. 1, and unset, is the console's. The Switch
// sets 4 while the frame is adaptive (switch/system_switch.cpp), and a graphics
// level (MW2_PRESET, graphics_preset.h) gives its own: High 1, Medium 1.5,
// Low 2, Very low and Lowest 4.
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
// is the same on every device in a match.
//
// With a graphics level that sets a draw distance (graphics_preset.h), the
// second distance has one more use, for the world's static models alone: a
// model whose distance is well past the draw distance is not sent at all.
// The title's own cull already has a far plane built from `r_zfar`, so what
// lies wholly beyond is not collected; what this takes is the models that were
// collected with a cell that reaches past it and which the graphics chip would
// clip. The distance it is compared with is the model's own from the eye, not
// its depth, and wider than the plane's at the view's corners, so the limit is
// a multiple of the draw distance (graphics_preset.h's FarSlack). Which
// callers are the world's static passes is each executable's own, kept in
// graphics_preset.cpp with the dvars' routine. MW2_PRESET_FAR=0 sends them,
// `count` counts them without leaving any out.
#include <ppc_recomp_shared.h>
#include "title.h"
#include "env.h"
#include "graphics_preset.h"
#include "live_options.h"
#include "log.h"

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
}

// (model, the distance its meshes are compared with, the distance its last
// mesh is culled by) -> the mesh, or -1 for none
GUEST_HOOK(T_XModelGetLodForDist)
{
    if (graphics_preset::SkipFarObject(uint32_t(ctx.lr), ctx.f2.f64))
    {
        ctx.r3.s64 = -1;
        return;
    }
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
