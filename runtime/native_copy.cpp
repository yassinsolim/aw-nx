// The title's memcpy, made by the host's.
//
// On the console the title's own memcpy is in the samples of every one of its
// threads: a tenth of a thread in all, in a match with six bots (4 December
// 2026; docs/runtime.md, "The Switch's cores"). Recompiled it is the console's
// routine still -- the destination brought to a boundary of eight, words of 64
// bits loaded and stored through the byte order, blocks of 128 -- where the
// host has a memcpy written for its own processor. A copy is the same bytes
// whoever makes it, so with MW2_NATIVE_COPY=1 the host's makes it wherever
// the two ranges lie apart. Ranges that overlap are left to the title's own,
// whose forward order is then part of the answer.
//
// What the title's stores do besides storing, the host's copy does after it:
// on Horizon each of them marks its page written for the readers that keep a
// copy of guest memory (gpu/memory_watch.h), so the destination's pages are
// marked. On the Switch 2 an address in the bank's second window is taken to
// the first, as every access of the title's is (guest_memory.h).
//
//   MW2_NATIVE_COPY=1        the host's memcpy for ranges that lie apart
//   MW2_NATIVE_COPY=verify   the title's own makes every copy, and each one
//                            whose ranges lie apart is then held against what
//                            the host's would have left: the destination equal
//                            to the source, and returned. The end of the run
//                            says how many were held and how many differed
//   MW2_NATIVE_COPY_TURN=<frames>  the host's and the title's take turns every
//                            so many world frames, each second's report line
//                            saying which: what it is worth, inside one run
//
// Off unless asked: no console has run it.
#include <ppc_recomp_shared.h>
#include "title.h"
#include "native_copy.h"
#include "env.h"
#include "guest_memory.h"
#include "log.h"
#include "report.h"
#include "gpu/memory_watch.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string_view>

#if defined(T_memcpy)

namespace
{
    enum : uint32_t { kTitle, kHost, kVerify };
    std::atomic<uint32_t> g_now{ kTitle };
    uint32_t g_chosen = kTitle;   // what MW2_NATIVE_COPY names; what a turn goes back to
    std::atomic<uint64_t> g_held{ 0 }, g_heldBytes{ 0 }, g_different{ 0 }, g_overlapping{ 0 };

    using native_copy::Apart;

    // (to = r3, from = r4, size = r5) -> to (r3), which is all a caller may
    // read of the registers afterwards.
    template <typename Original>
    inline void Copy(PPCContext& ctx, uint8_t* base, Original&& original)
    {
        const uint32_t now = g_now.load(std::memory_order_relaxed);
        const uint32_t to = ctx.r3.u32, from = ctx.r4.u32, size = ctx.r5.u32;
        if (now == kTitle || !Apart(to, from, size))
        {
            if (now == kVerify) g_overlapping.fetch_add(1, std::memory_order_relaxed);
            original(ctx, base);
            return;
        }
        if (now == kHost)
        {
            std::memcpy(base + guest::Fold(to), base + guest::Fold(from), size);
            gpu::watch::Stored(to, size);
            return;
        }
        original(ctx, base);
        g_held.fetch_add(1, std::memory_order_relaxed);
        g_heldBytes.fetch_add(size, std::memory_order_relaxed);
        const bool returned = ctx.r3.u32 == to;
        if (returned && std::memcmp(base + guest::Fold(to), base + guest::Fold(from), size) == 0) return;
        // Another thread writing either range meanwhile reads as a difference too.
        if (g_different.fetch_add(1, std::memory_order_relaxed) < 8)
            LOGW("copy: the title's copy of %u bytes from %08X to %08X %s", size, from, to,
                 returned ? "left a destination that is not its source" : "returned another address");
    }
}

GUEST_HOOK(T_memcpy)
{
    Copy(ctx, base, [](PPCContext& c, uint8_t* b) { GUEST_ORIG(T_memcpy)(c, b); });
}

#if defined(T_memcpy_blocks)
GUEST_HOOK(T_memcpy_blocks)
{
    Copy(ctx, base, [](PPCContext& c, uint8_t* b) { GUEST_ORIG(T_memcpy_blocks)(c, b); });
}
#endif

void native_copy::Start()
{
    const char* asked = env::Text("MW2_NATIVE_COPY");
    const std::string_view which = asked ? asked : "";
    g_chosen = which == "verify" ? kVerify : env::Flag("MW2_NATIVE_COPY") ? kHost : kTitle;
    if (g_chosen == kTitle && env::Number("MW2_NATIVE_COPY_TURN") && which != "0") g_chosen = kHost;
    g_now.store(g_chosen, std::memory_order_relaxed);
    if (g_chosen == kHost) LOGI("copy: MW2_NATIVE_COPY: the title's memcpy is the host's where its ranges lie apart");
    if (g_chosen == kVerify) LOGI("copy: MW2_NATIVE_COPY=verify: each of the title's copies is held against the host's");
}

void native_copy::Frame(bool world)
{
    static const unsigned turn = unsigned(env::Number("MW2_NATIVE_COPY_TURN"));
    if (!turn || !world || g_chosen != kHost) return;
    static unsigned frames = 0;
    static bool said = false;
    if (!said)
    {
        said = true;
        report::Variant(g_now.load(std::memory_order_relaxed) == kHost ? "host copy on" : "host copy off");
    }
    if (++frames < turn) return;
    frames = 0;
    const uint32_t now = g_now.load(std::memory_order_relaxed) == kHost ? kTitle : kHost;
    g_now.store(now, std::memory_order_relaxed);
    report::Variant(now == kHost ? "host copy on" : "host copy off");
}

void native_copy::Report()
{
    if (g_chosen != kVerify) return;
    LOGI("copy: %llu of the title's copies held against the host's, %llu MB: %llu differed; %llu more had ranges"
         " that overlap, which are the title's either way",
         (unsigned long long)g_held.load(), (unsigned long long)(g_heldBytes.load() >> 20),
         (unsigned long long)g_different.load(), (unsigned long long)g_overlapping.load());
}

#else

void native_copy::Start() {}
void native_copy::Frame(bool) {}
void native_copy::Report() {}

#endif
