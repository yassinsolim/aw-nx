// Written by switch/mark_stores.sh: these stores keep the Switch's memory watch, and the value
// says in which form the library was built (runtime/mmio_hook.h, MW2_PPC_MEMORY_FORM).
#if defined(MW2_PPC_MEMORY_FORM)
extern "C" const int mw2_ppc_stores_marked = MW2_PPC_MEMORY_FORM;
#else
extern "C" const int mw2_ppc_stores_marked = 1;
#endif
