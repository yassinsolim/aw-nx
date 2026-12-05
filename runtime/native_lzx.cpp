// The fastfile stream decoder, made natively: MW2_NATIVE_LZX=off|verify|on (native_check.h), and an `lzx:` line
// that says what a call of the title's own costs.
//
// The title streams a level's zones through the XDK's LZX decoder: 5.9 % of the Database thread's samples on the
// console in a match with six bots on Ascend (the study's pt2 profile), and most of a level's load. The decoder
// is rewritten for the host in native_lzx.h, adapted from Black Ops II's port for the Switch
// (AlvaroEPena/bo2-360-nx at dd18996, GPL-3.0, app/src/bo2zm_native_lzx.cpp), whose measurement was 1.9 times
// the recompiled function a call. Advanced Warfare has the same function, instruction for instruction, found
// again in each of the three executables by its instructions (the recompiled functions of the three trees agree
// in all 267 but the address of one constant vector and of the helper that saves their registers):
//
//   the title update 17's multiplayer (awmp17)   sub_82152CC8
//   the disc's multiplayer (awmp)                sub_82147A48
//   the disc's campaign (aw)                     sub_8264C168
//
// The function's only caller is a tail call of it (sub_821530F8 in the update's), so what a caller reads of
// it is r3 -- the position reached less the end asked for, or -1 when the input ran out -- and the guest
// memory it writes: the window from the position to a match's length past the end, and the decoder's state
// up to S+11960. Its twin for blocks of no aligned offset tree (sub_82152560 in the update's, 223
// instructions) was not in the console's profile and is not hooked.
//
//   MW2_NATIVE_LZX=off      (unset) the title's own, counted and timed: the `lzx:` line's figures for run 1
//   MW2_NATIVE_LZX=verify   the title's own makes every call and each is held against the native one's: every
//                           byte it writes, r3 and the callee-saved registers, and the state; the line says
//                           "N calls, 0 differed"
//   MW2_NATIVE_LZX=on       the native one makes the calls, one in 1,024 held against the title's own and off
//                           for the rest of the run at the first difference
//   MW2_NATIVE_LZX_TURN=<frames>  the two take turns inside one run, each timed
#include <ppc_recomp_shared.h>
#include "title.h"
#include "native_check.h"
#include "native_lzx.h"
#include "gpu/gpu.h"
#include "gpu/memory_watch.h"
#include "report.h"

#if defined(AW_TITLE)

#if defined(AW_TITLE_MP) && defined(AW_TITLE_TU17)
#define NATIVE_LZX_AT 82152CC8
#elif defined(AW_TITLE_MP)
#define NATIVE_LZX_AT 82147A48
#else
#define NATIVE_LZX_AT 8264C168
#endif

GUEST_HOOK(NATIVE_LZX_AT)
{
    using Contract = native_lzx::Contract<PPCContext>;
    static native_check::Routine<PPCContext> routine{
        [] {
            native_check::Routine<PPCContext>::Spec spec;
            spec.tag = "lzx";
            spec.what = "the fastfile stream decoder, " GUEST_NAME(NATIVE_LZX_AT);
            spec.key = "MW2_NATIVE_LZX";
            spec.original = [](PPCContext& c, uint8_t* b) { GUEST_ORIG(NATIVE_LZX_AT)(c, b); };
            spec.native = [](PPCContext& c, uint8_t* b)
            {
                Contract::Native(c, b, [](PPCContext& c2, uint8_t* b2) { GUEST_ORIG(NATIVE_LZX_AT)(c2, b2); },
                                 [](uint32_t at, uint32_t bytes) { gpu::watch::Wrote(at, bytes); });
            };
            spec.regions = &Contract::WrittenBy;
            spec.same = &Contract::SameRegisters;
            spec.asked = &Contract::Asked;
            spec.produced = &Contract::Made;
            spec.inputs = &Contract::Given;
            spec.frames = &gpu::FrameCount;
            spec.arm = [](bool native) { report::Variant(native ? "lzx native" : "lzx title's own"); };
            return spec;
        }(),
        native_check::FromEnvironment("MW2_NATIVE_LZX") };
    routine.Run(ctx, base);
}

#endif
