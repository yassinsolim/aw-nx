// aw-nx (2026-12-01): aw_lod_bias, grafted from aw-nx's runtime/model_detail.cpp (MW2_LOD_BIAS; the earlier runtime's
// Switch build set 4: the campaign's opening went from 44.7 to 49.5 fps there).
//
// A model carries up to four meshes, each with the distance it is drawn within, and XModelGetLodForDist(model, the
// distance its meshes are compared with, the distance its last mesh is culled by) picks one. The console build has no
// working setting for it (r_forceLod and the r_*LodDist dvars feed a function that is a lone `blr`; the PC's
// r_lodScaleRigid is not in the executable), so the choice is made here, where every caller passes: the first
// distance is multiplied, so a model changes to its coarser meshes that many times nearer. The second distance, which
// decides whether a model beyond its last mesh is drawn at all, is left alone: nothing disappears sooner.
//
// Changes the picture (coarser models nearer) and with it what the game skins and draws: off (1) by default.
//
// The hooked function is named by its address here before post_codegen.py runs (the post-codegen passes keep calls of
// it whole).
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_DOUBLE(aw_lod_bias, 1.0, "Banjo/Enhancements",
                      "Advanced Warfare: how many times nearer than on the console a model changes to its coarser "
                      "meshes (1 to 8; 1: the console's). Fewer vertices to skin and draw; changes the picture")
    .range(1.0, 8.0);

// XModelGetLodForDist in the campaign's default.xex (aw-nx's runtime/title.h, T_XModelGetLodForDist).
REX_EXTERN(__imp__sub_824D7188);
REX_HOOK_RAW(sub_824D7188) {
  const double bias = REXCVAR_GET(aw_lod_bias);
  if (bias != 1.0) ctx.f1.f64 *= bias;
  __imp__sub_824D7188(ctx, base);
}
