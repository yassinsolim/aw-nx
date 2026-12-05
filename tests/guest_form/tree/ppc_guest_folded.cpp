// Written by switch/mark_stores.sh: these sources reach guest memory through PPC_GB and PPC_SP_*,
// which fold the 0xC0000000 window onto 0xA0000000 on the Switch 2 (runtime/mmio_hook.h).
#if defined(__SWITCH2__)
extern "C" const int mw2_ppc_aperture_folded = 1;
#endif
