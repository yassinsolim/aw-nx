#include "memory_watch.h"
#include "watch_wide.h"

#ifndef _WIN32
#include <unistd.h>
#endif
#include "../env.h"
#include "../guest_memory.h"
#include "../log.h"
#include "../report.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif !defined(MW2_SWITCH)
#include <sys/mman.h>
#endif
#if defined(MW2_SWITCH) && defined(__aarch64__)
#include <arm_neon.h>
#endif

#ifdef MW2_SWITCH
// Horizon gives a process no way to change the protection of the views guest
// memory is mapped through (runtime/switch/guest_memory_switch.cpp), so the
// guest's stores keep the watch instead: every one of them, after its data,
// clears the byte here of the 4 KB page of guest address space it wrote
// (runtime/mmio_hook.h), and arming a page sets its bytes in both windows
// onto the physical bank. A page reads written when either byte is clear.
// The runtime's own writes into guest memory say so through WillWrite and
// Wrote.
extern "C" __attribute__((visibility("hidden"), aligned(4096))) uint8_t mw2_dirty[1u << 20] = {};
// Defined in the recompiled code once switch/mark_stores.sh has been through
// it: without it every vector store, reservation and dcbz goes unseen, and a
// library built before then links to this no more.
extern "C" const int mw2_ppc_stores_marked;
#endif

namespace
{
    constexpr uint32_t kPhysicalBytes = guest::kPhysicalEnd - guest::kPhysicalBase;
    constexpr uint32_t kPages = kPhysicalBytes / gpu::watch::kPageBytes;

#ifdef MW2_SWITCH
    static_assert(gpu::watch::kPageBytes == 4096, "mw2_dirty has a byte a 4 KB page");
    constexpr uint32_t kDirtyPhysical = guest::kPhysicalBase >> 12;
    constexpr uint32_t kDirtyAperture = guest::kApertureBase >> 12;

    bool WrittenInTable(uint32_t page)
    {
        const volatile uint8_t* table = mw2_dirty;
        return !table[kDirtyPhysical + page] || !table[kDirtyAperture + page];
    }

    void MarkWritten(uint32_t guestAddress, uint32_t bytes)
    {
        if (!bytes) return;
        const uint32_t first = guestAddress >> 12;
        const uint32_t last = uint32_t(std::min<uint64_t>(uint64_t(guestAddress) + bytes - 1,
                                                           0xFFFFFFFFull) >> 12);
        std::memset(mw2_dirty + first, 0, last - first + 1);
    }
#endif

    // A page's life. The consumer moves Never or Loose to Arming and Arming to
    // Watched; anyone who writes moves Arming or Watched to Loose, and makes
    // the page writable *before* doing so -- so a page is never writable while
    // it reads Watched for longer than it takes the writer's handler to finish.
    // The other half is as binding: a page that reads Loose is writable. A
    // page left Loose and read-only was a write that faulted for ever (the
    // AYN Thor's render backend, a Find Game match of Modern Warfare 2 at its
    // first frame), so the orders below keep to it, and a fault on a Loose
    // page makes it writable once more for the one way round them (Loosen).
    enum State : uint8_t
    {
        kNever = 0,     // never copied; writable; a fault here is not ours
        kLoose = 1,     // copied once, written since; writable
        kArming = 2,    // read-only, being copied
        kWatched = 3,   // read-only, the copy is current
    };
    std::atomic<uint8_t> g_state[kPages];

    // Consumer-only bookkeeping.
    uint64_t g_lastServed[kPages];   // the last submission to read the page's copy
    uint32_t g_armedFrame[kPages];
    uint8_t  g_strikes[kPages];      // how often it was written soon after being copied
    // Let go by Age rather than written: no strike when it is armed again.
    uint8_t  g_aged[kPages];
    // Which copy the page holds: a stamp that rises with every copy made, so
    // "watched" can be asked as "watched since" -- a page written and copied
    // again in between reads Watched with a later stamp.
    uint64_t g_armedAt[kPages];
    // The latest stamp of each sixteen pages: where it is no later than the
    // stamp asked about none of the sixteen is, and their stamps -- eight
    // bytes a page, three quarters of what Unwritten read -- stay unread.
    uint64_t g_latestArmed[kPages / 16 + 1];
    uint64_t g_stamp = 0;

    uint8_t* g_shadow = nullptr;
    std::atomic<bool> g_enabled{ false };
    // MW2_WATCH_WIDE (gpu::watch::Wide): Unwritten asks sixteen pages at a
    // time. The ring consumer's alone.
    bool g_wide = false;
    // MW2_WATCH_SHORT (gpu::watch::Short): a range of four to fifteen pages
    // asked at once. The ring consumer's alone.
    bool g_short = false;

    std::atomic<uint64_t> g_faults{ 0 }, g_bulkWrites{ 0 };
    std::atomic<uint64_t> g_protects{ 0 }, g_protectNanoseconds{ 0 };
    uint64_t g_arms = 0, g_pagesArmed = 0, g_armedWrittenDuring = 0, g_armFailures = 0;
    uint64_t g_served = 0, g_servedBytes = 0, g_tracked = 0;
    uint64_t g_refusedInFlight = 0, g_refusedBackingOff = 0, g_refusedOutside = 0;

    // The consumer arming pages and the runtime making a range writable
    // (WillWrite) each take two steps, the protection and the state, and
    // neither may fall between the other's two: a range made writable, armed
    // again and only then marked Loose is Loose and read-only. Not for the
    // fault handler, which a lock is no place for and which Arm answers itself.
    std::mutex g_arming;

    // Both windows onto the physical bank: a write through either lands on the
    // page, so both have to be read-only for a write to be seen.
    bool Protect(uint32_t firstPage, uint32_t pages, bool writable)
    {
#ifdef MW2_SWITCH
        // Armed: both windows' bytes set before the caller reads the pages,
        // so that a store the guest makes after that clears a byte that is
        // seen. Made writable: nothing, a page always is.
        if (!writable)
        {
            std::memset(mw2_dirty + kDirtyPhysical + firstPage, 1, pages);
            std::memset(mw2_dirty + kDirtyAperture + firstPage, 1, pages);
            std::atomic_thread_fence(std::memory_order_seq_cst);
        }
        return true;
#endif
        uint8_t* base = guest::Base();
        const size_t offset = size_t(firstPage) * gpu::watch::kPageBytes;
        const size_t length = size_t(pages) * gpu::watch::kPageBytes;
        const bool timed = report::On();
        std::chrono::steady_clock::time_point began;
        if (timed) began = std::chrono::steady_clock::now();
        bool ok = true;
        for (uint32_t window : { guest::kPhysicalBase, guest::kApertureBase })
        {
#ifdef _WIN32
            DWORD was;
            ok &= VirtualProtect(base + window + offset, length, writable ? PAGE_READWRITE : PAGE_READONLY, &was) != 0;
#elif defined(MW2_SWITCH)
            (void)base; (void)offset; (void)length;
#else
            ok &= mprotect(base + window + offset, length, writable ? PROT_READ | PROT_WRITE : PROT_READ) == 0;
#endif
        }
        if (timed)
        {
            g_protects.fetch_add(2, std::memory_order_relaxed);
            g_protectNanoseconds.fetch_add(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                               std::chrono::steady_clock::now() - began).count()),
                                           std::memory_order_relaxed);
        }
        return ok;
    }

    // The writer's half of the protocol. Safe in a signal handler.
    //
    // A page found Loose is made writable all the same. A writer that read
    // Watched, made the page writable and was put aside before it marked it
    // could mark it an arming later: another writer had loosened the page, it
    // was armed again (read-only, Watched), and the first writer's exchange
    // found the Watched it expected. That left the page Loose and read-only
    // with nobody to put it right: every write to it faulted, was answered
    // "already loose" and faulted again, for ever. Black Ops III's zombies
    // stopped there some twenty seconds into a match, a worker thread spinning
    // on one store while the main thread waited for its job. Now the next
    // fault on such a page repairs it.
    void Loosen(uint32_t page)
    {
        for (;;)
        {
            uint8_t state = g_state[page].load(std::memory_order_acquire);
            if (state == kNever) return;
            Protect(page, 1, true);
            // Armed since it was read as Loose: round again, or the arming
            // would end Watched over a page this just made writable.
            if (state == kLoose ? g_state[page].load(std::memory_order_acquire) == kLoose
                                : g_state[page].compare_exchange_weak(state, kLoose, std::memory_order_acq_rel))
                return;
        }
    }

    // Offset into the bank of a guest address in either window, or -1.
    int64_t PhysicalOffset(uint64_t guestAddress)
    {
        for (uint64_t window : { uint64_t(guest::kPhysicalBase), uint64_t(guest::kApertureBase) })
            if (guestAddress >= window && guestAddress < window + kPhysicalBytes)
                return int64_t(guestAddress - window);
        return -1;
    }

    // Copies a run of pages into the shadow and watches them. True when every
    // one came out Watched: a write during the copy leaves its page Loose.
    bool Arm(uint32_t first, uint32_t count, uint64_t frame)
    {
        std::lock_guard held(g_arming);
        for (uint32_t p = first; p < first + count; p++)
        {
            const uint8_t was = g_state[p].load(std::memory_order_relaxed);
            // Paced by how soon the page was written after it was last copied.
            // Anything inside a thousand frames counts: the title's dynamic
            // geometry goes round a ring that comes back to a page every few
            // frames, and copying it back in after each lap cost a fault and
            // two mprotects a page for data the next lap overwrites unread.
            if (was == kLoose && !g_aged[p])
                g_strikes[p] = (frame - g_armedFrame[p] < 1024)
                                   ? uint8_t(std::min(g_strikes[p] + 1, 10))
                                   : 0;
            g_aged[p] = 0;
            g_armedFrame[p] = uint32_t(frame);
            g_state[p].store(kArming, std::memory_order_release);
        }
        g_arms++;
        g_stamp++;
        for (uint32_t p = first; p < first + count; p++) g_armedAt[p] = g_stamp;
        for (uint32_t b = first / 16; b <= (first + count - 1) / 16; b++) g_latestArmed[b] = g_stamp;
        if (!Protect(first, count, false))
        {
            // Out of mappings, most likely. Nothing is watched, nothing is served.
            Protect(first, count, true);
            for (uint32_t p = first; p < first + count; p++)
                g_state[p].store(kLoose, std::memory_order_release);
            g_armFailures++;
            return false;
        }
        if (g_shadow)
            std::memcpy(g_shadow + size_t(first) * gpu::watch::kPageBytes,
                        guest::Base() + guest::kPhysicalBase + size_t(first) * gpu::watch::kPageBytes,
                        size_t(count) * gpu::watch::kPageBytes);
        bool all = true;
        for (uint32_t p = first; p < first + count; p++)
        {
#ifdef MW2_SWITCH
            // Stored to since its bytes were set: Loose, and nothing to undo.
            if (WrittenInTable(p))
            {
                g_state[p].store(kLoose, std::memory_order_release);
                g_armedWrittenDuring++;
                all = false;
                continue;
            }
#endif
            uint8_t arming = kArming;
            if (!g_state[p].compare_exchange_strong(arming, kWatched, std::memory_order_acq_rel))
            {
                // A writer's handler took the page while it was being armed.
                // It made the page writable before marking it, but that may
                // have been before the protection above landed, on either
                // window: writable again, which is what Loose promises.
                Protect(p, 1, true);
                g_armedWrittenDuring++;
                all = false;
            }
        }
        g_pagesArmed += count;
        return all;
    }
}

void gpu::watch::Stop()
{
    // Every page writable again before the handler stops answering for
    // them, or the title's next write to one is taken for a crash.
    g_shadow = nullptr;
    for (uint32_t page = 0; page < kPages; page++) Loosen(page);
    g_enabled.store(false, std::memory_order_release);
}

void gpu::watch::Start(uint8_t* shadow, uint32_t bytes)
{
#ifdef MW2_SWITCH
    // Kept by the guest's stores (mw2_dirty above), and without a shadow:
    // that is 512 MB more than the console has to spare.
    (void)shadow; (void)bytes;
    if (mw2_ppc_stores_marked && (!env::Text("MW2_WATCH") || env::Flag("MW2_WATCH")))
    {
        LOGI("gpu: guest memory watched by the guest's own stores");
        g_shadow = nullptr;
        g_enabled.store(true, std::memory_order_release);
        g_wide = env::Flag("MW2_WATCH_WIDE");
        g_short = env::Flag("MW2_WATCH_SHORT");
    }
    else
        LOGI("gpu: no memory watch (MW2_WATCH=0); readers hash what they read");
    return;
#endif
    // A host page larger than the unit protected here cannot be made to
    // work: the protection would always spill onto pages this code has not
    // recorded, and their next write would be taken for a crash. Better to
    // go without the watch than to die at the first one.
#if !defined(_WIN32) && !defined(MW2_SWITCH)
    const long hostPage = sysconf(_SC_PAGESIZE);
    if (hostPage > 0 && size_t(hostPage) > kPageBytes)
    {
        LOGW("gpu: the host's pages are %ld bytes and the watch works in %u;"
             " no watch, no shadow of guest memory", hostPage, kPageBytes);
        Stop();
        return;
    }
#endif
    g_shadow = shadow && bytes >= kPhysicalBytes ? shadow : nullptr;
    g_enabled.store(true, std::memory_order_release);
}

gpu::watch::Costs gpu::watch::CostsSoFar()
{
    return { g_faults.load(std::memory_order_relaxed), g_protects.load(std::memory_order_relaxed),
             g_protectNanoseconds.load(std::memory_order_relaxed) };
}

bool gpu::watch::Enabled() { return g_enabled.load(std::memory_order_relaxed); }

bool gpu::watch::HandleFault(const void* address)
{
    if (!g_enabled.load(std::memory_order_relaxed)) return false;
    uint8_t* base = guest::Base();
    const uint8_t* at = static_cast<const uint8_t*>(address);
    if (!base || at < base || at >= base + 0x100000000ull) return false;
    const int64_t offset = PhysicalOffset(uint64_t(at - base));
    if (offset < 0) return false;
    const uint32_t page = uint32_t(offset / kPageBytes);
    // Never watched: the fault is somebody else's.
    if (g_state[page].load(std::memory_order_acquire) == kNever)
    {
        // Said once. A write into the physical bank that faults on a page
        // this code never protected means the protection is landing wider
        // than it is recorded -- the host's pages are bigger than ours --
        // and the crash that follows is this code's doing, not the title's.
        static std::atomic<bool> said{ false };
        if (!said.exchange(true, std::memory_order_relaxed))
        {
            LOGE("gpu: a write to guest %08X faulted on a page the watch never armed."
                 " If this is followed by a crash, the host's page size is the reason.",
                 uint32_t(uint64_t(at - base)));
        }
        return false;
    }
    // Loose already: another thread's handler got there first and the page is
    // writable, or is being armed again and the retry will fault properly.
    Loosen(page);
    g_faults.fetch_add(1, std::memory_order_relaxed);
    return true;
}

namespace
{
    // A page's state as the consumer asks it. On Horizon a store clears its
    // byte without touching the state, so an armed page whose byte is clear
    // is Loose from here on.
    uint8_t StateOf(uint32_t page)
    {
        const uint8_t state = g_state[page].load(std::memory_order_acquire);
#ifdef MW2_SWITCH
        if (state >= kArming && WrittenInTable(page))
        {
            g_state[page].store(kLoose, std::memory_order_release);
            return kLoose;
        }
#endif
        return state;
    }

    // Every page of the range watched, copying in those that can be. A copy is
    // never replaced while a submission on the GPU can read it. For the
    // shadow, pages the title keeps writing wait longer each time before they
    // are copied again (`backOff`).
    bool Ready(uint32_t first, uint32_t last, uint64_t (*completed)(), uint64_t frame,
               bool backOff)
    {
        uint32_t p = first;
        while (p <= last && StateOf(p) == kWatched) p++;
        if (p > last) return true;

        uint64_t done = UINT64_MAX;
        for (uint32_t q = p; q <= last; q++)
        {
            const uint8_t state = StateOf(q);
            if (state == kWatched) continue;
            if (g_lastServed[q] && done == UINT64_MAX) done = completed();
            if (g_lastServed[q] && g_lastServed[q] > done) { g_refusedInFlight++; return false; }
            if (backOff && state == kLoose &&
                frame < uint64_t(g_armedFrame[q]) + (1u << g_strikes[q]))
            { g_refusedBackingOff++; return false; }
        }
        bool all = true;
        for (uint32_t q = p; q <= last;)
        {
            if (g_state[q].load(std::memory_order_acquire) == kWatched) { q++; continue; }
            uint32_t run = 1;
            while (q + run <= last && g_state[q + run].load(std::memory_order_acquire) != kWatched)
                run++;
            all &= Arm(q, run, frame);
            q += run;
        }
        return all;
    }

    bool Pages(uint32_t physical, uint32_t bytes, uint32_t& first, uint32_t& last)
    {
        if (!g_enabled.load(std::memory_order_relaxed) || !bytes) return false;
        if (uint64_t(physical) + bytes > kPhysicalBytes) { g_refusedOutside++; return false; }
        first = physical / gpu::watch::kPageBytes;
        last = uint32_t((uint64_t(physical) + bytes - 1) / gpu::watch::kPageBytes);
        return true;
    }
}

void gpu::watch::WillWrite(uint32_t guestAddress, uint32_t bytes)
{
    if (!g_enabled.load(std::memory_order_relaxed) || !bytes) return;
#ifdef MW2_SWITCH
    // Marked now and again once written (Wrote): a page armed in between
    // would otherwise read unwritten over bytes that were about to change.
    MarkWritten(guestAddress, bytes);
    return;
#endif
    const int64_t offset = PhysicalOffset(guestAddress);
    if (offset < 0) return;
    const uint32_t first = uint32_t(offset / kPageBytes);
    const uint32_t last = uint32_t(std::min<uint64_t>(uint64_t(offset) + bytes - 1,
                                                       kPhysicalBytes - 1) / kPageBytes);
    bool any = false;
    for (uint32_t p = first; p <= last && !any; p++)
        any = g_state[p].load(std::memory_order_acquire) >= kArming;
    if (!any) return;
    // Writable first, then marked: the same order a fault takes, so a page is
    // never Loose while still read-only. One re-armed afterwards faults as
    // usual; none is armed in between, which the lock is for.
    std::lock_guard held(g_arming);
    Protect(first, last - first + 1, true);
    for (uint32_t p = first; p <= last; p++)
    {
        uint8_t state = g_state[p].load(std::memory_order_acquire);
        while (state >= kArming &&
               !g_state[p].compare_exchange_weak(state, kLoose, std::memory_order_acq_rel)) {}
    }
    g_bulkWrites.fetch_add(1, std::memory_order_relaxed);
}

void gpu::watch::Wrote(uint32_t guestAddress, uint32_t bytes)
{
#ifdef MW2_SWITCH
    if (!g_enabled.load(std::memory_order_relaxed) || !bytes) return;
    // The bytes before the mark, as a guest store has them.
    std::atomic_thread_fence(std::memory_order_release);
    MarkWritten(guestAddress, bytes);
    g_bulkWrites.fetch_add(1, std::memory_order_relaxed);
#else
    (void)guestAddress; (void)bytes;
#endif
}

void gpu::watch::Age(uint64_t frame)
{
#ifdef MW2_SWITCH
    // A store's mark can land before its data does -- nothing orders the two
    // -- and a page armed between them reads unwritten over bytes that are
    // not what was read. Rare, and no write from the runtime that forgot to
    // say so can be ruled out either; so every page is let go once in a
    // while, a slice a frame, and whatever reads it signs it again.
    static const uint32_t lap = uint32_t(env::Number("MW2_WATCH_AGE", 512));
    if (!lap || !g_enabled.load(std::memory_order_relaxed)) return;
    static uint32_t cursor = 0;
    const uint32_t slice = std::max<uint32_t>(1, kPages / lap);
    for (uint32_t i = 0; i < slice; i++, cursor = (cursor + 1) % kPages)
        if (g_state[cursor].load(std::memory_order_relaxed) >= kArming)
        {
            g_aged[cursor] = 1;
            g_state[cursor].store(kLoose, std::memory_order_release);
        }
    (void)frame;
#else
    (void)frame;
#endif
}

bool gpu::watch::Serve(uint32_t physical, uint32_t bytes, uint64_t recording, uint64_t (*completed)(),
                       uint64_t frame)
{
    uint32_t first, last;
    if (!g_shadow || !Pages(physical, bytes, first, last) ||
        !Ready(first, last, completed, frame, true))
        return false;
    for (uint32_t q = first; q <= last; q++) g_lastServed[q] = recording;
    g_served++;
    g_servedBytes += bytes;
    return true;
}

uint64_t gpu::watch::Track(uint32_t physical, uint32_t bytes, uint64_t (*completed)(), uint64_t frame)
{
    uint32_t first, last;
    if (!Pages(physical, bytes, first, last) || !Ready(first, last, completed, frame, false))
        return 0;
    g_tracked++;
    return g_stamp;
}

uint64_t gpu::watch::TrackSteady(uint32_t physical, uint32_t bytes, uint64_t (*completed)(), uint64_t frame)
{
    uint32_t first, last;
    if (!Pages(physical, bytes, first, last) || !Ready(first, last, completed, frame, true))
        return 0;
    g_tracked++;
    return g_stamp;
}

uint64_t gpu::watch::Stamp() { return g_stamp; }

void gpu::watch::Wide(bool on) { g_wide = on; }
void gpu::watch::Short(bool on) { g_short = on; }

bool gpu::watch::Unwritten(uint32_t physical, uint32_t bytes, uint64_t since)
{
    uint32_t first, last;
    if (!since || !Pages(physical, bytes, first, last)) return false;
    uint32_t q = first;
#if defined(MW2_SWITCH) && defined(__aarch64__)
    // Sixteen pages at a time: each Watched, neither of its bytes in the
    // dirty table cleared and armed no later than the stamp -- what StateOf
    // and the stamp ask of a page. The first sixteen that are not all that
    // are asked a page at a time below, which marks a written page Loose as
    // StateOf does. A texture's 2 MB is 512 pages, and asked one by one a
    // page's tables were 7% of the ring consumer's time at Induction's
    // street, most of it textures asked again at a segment's end. The pages
    // past a range's last whole sixteen are asked with the sixteen that end
    // at its last page (watch_wide.h): a texture's levels seldom end on one.
    // The lanes of the sixteen pages from `at` that are not Watched or have
    // a byte cleared.
    const auto written = [](uint32_t at) {
        // Read as sixteen bytes: a state is one byte and nothing more.
        static_assert(sizeof(std::atomic<uint8_t>) == 1, "g_state is read sixteen states to a register");
        const uint8x16_t state = vld1q_u8(reinterpret_cast<const uint8_t*>(&g_state[at]));
        // The states before the dirty bytes, as StateOf's acquire has it.
        std::atomic_thread_fence(std::memory_order_acquire);
        const uint8x16_t physicalBytes = vld1q_u8(mw2_dirty + kDirtyPhysical + at);
        const uint8x16_t apertureBytes = vld1q_u8(mw2_dirty + kDirtyAperture + at);
        uint8x16_t bad = vmvnq_u8(vceqq_u8(state, vdupq_n_u8(kWatched)));
        bad = vorrq_u8(bad, vceqzq_u8(physicalBytes));
        return vorrq_u8(bad, vceqzq_u8(apertureBytes));
    };
    if (g_wide)
    {
        const uint64x2_t stamp = vdupq_n_u64(since);
        q = wide::Walk(first, last, [&](uint32_t at) {
            const uint8x16_t bad = written(at);
            if (g_latestArmed[at / 16] <= since && g_latestArmed[(at + 15) / 16] <= since) return !vmaxvq_u8(bad);
            uint64x2_t late = vcgtq_u64(vld1q_u64(&g_armedAt[at]), stamp);
            for (uint32_t k = 2; k < 16; k += 2) late = vorrq_u64(late, vcgtq_u64(vld1q_u64(&g_armedAt[at + k]), stamp));
            return !(vmaxvq_u8(bad) | vmaxvq_u32(vreinterpretq_u32_u64(late)));
        });
    }
    // Fewer than sixteen: the pages past the range are read and not counted.
    // Where either block of stamps has a later one, a page at a time below.
    if (g_short && wide::Short(first, last, kPages) &&
        g_latestArmed[first / 16] <= since && g_latestArmed[last / 16] <= since &&
        !vmaxvq_u8(vandq_u8(written(first), vld1q_u8(wide::Lanes(last - first + 1)))))
        return true;
#endif
    for (; q <= last; q++)
        if (StateOf(q) != kWatched || g_armedAt[q] > since)
            return false;
    return true;
}

uint32_t gpu::watch::WrittenSince(uint32_t physical, uint32_t bytes, uint64_t since, uint32_t* pages,
                                  uint32_t most)
{
    uint32_t first, last;
    if (!since || !Pages(physical, bytes, first, last)) return UINT32_MAX;
    uint32_t count = 0;
    for (uint32_t q = first; q <= last; q++)
        if (StateOf(q) != kWatched || g_armedAt[q] > since)
        {
            if (count == most) return UINT32_MAX;
            pages[count++] = q - first;
        }
    return count;
}

void gpu::watch::Report()
{
    if (!g_arms) { LOGI("gpu: the watch of guest memory was never used"); return; }
    uint32_t watched = 0, loose = 0;
    for (uint32_t p = 0; p < kPages; p++)
    {
        const uint8_t state = g_state[p].load(std::memory_order_relaxed);
        watched += state == kWatched;
        loose += state == kLoose;
    }
    LOGI("gpu: shadow of guest memory served %llu ranges (%llu MB); %llu copies of %llu pages,"
         " %llu written during the copy, %llu failed; refused %llu in flight, %llu backing off,"
         " %llu outside",
         (unsigned long long)g_served, (unsigned long long)(g_servedBytes >> 20),
         (unsigned long long)g_arms, (unsigned long long)g_pagesArmed,
         (unsigned long long)g_armedWrittenDuring, (unsigned long long)g_armFailures,
         (unsigned long long)g_refusedInFlight, (unsigned long long)g_refusedBackingOff,
         (unsigned long long)g_refusedOutside);
    LOGI("gpu: %llu write faults, %llu ranges written by the runtime; %llu texture and vertex ranges"
         " watched; %u pages watched at the end, %u written since their copy",
         (unsigned long long)g_faults.load(), (unsigned long long)g_bulkWrites.load(),
         (unsigned long long)g_tracked, watched, loose);
}
