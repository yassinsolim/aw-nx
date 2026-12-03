// The Switch's heap: newlib's malloc with the large pieces taken out of it
// (heap_zone.h says why), and who holds what of it when asked (the census).
//
// Every allocation of the program comes through newlib's _malloc_r family,
// wrapped here at the link (switch/CMakeLists.txt). A piece of 1 MB or more --
// the driver's device memory (its memalign: the frame arena, a texture cache's
// block, a target), a thread's stack, the guest's 2 MB chunks, the copy the
// pipeline cache is saved from -- comes from the zone at the heap's end, in
// whole 64 KB granules; everything else from malloc as before, which ends
// where the zone begins (fake_heap_end, which newlib's sbrk asks at every
// call). When the zone has no room a large piece is malloc's after all, and
// when malloc has none a small one takes a granule of the zone: either is
// better than no memory, and both are counted.
//
// malloc's own functions call each other through the same wrapped names
// (realloc and memalign call malloc and free): a call made from inside one is
// passed straight on (t_inside), because what it gets back has to be a chunk
// of malloc's.
//
// MW2_HEAP_ZONE=0 leaves the heap as it was. MW2_HEAP_CENSUS=1 keeps a record
// of every live allocation (32 MB) and logs, 75 s into each level and the
// first time a level's heap is short, what is free in which sizes, what each
// owner holds (heap_owner.h), and whose allocations stand between the free
// pieces: the question a session's fourth level asked.
#if !defined(__SWITCH2__)
#include "heap_zone.h"
#include "horizon.h"
#include "../env.h"
#include "../heap_owner.h"
#include "../log.h"

#include <switch.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <malloc.h>
#include <reent.h>

extern "C"
{
    void* __real__malloc_r(struct _reent*, size_t);
    void __real__free_r(struct _reent*, void*);
    void* __real__realloc_r(struct _reent*, void*, size_t);
    void* __real__calloc_r(struct _reent*, size_t, size_t);
    void* __real__memalign_r(struct _reent*, size_t, size_t);
    size_t __real__malloc_usable_size_r(struct _reent*, void*);
    void __malloc_lock(struct _reent*);
    void __malloc_unlock(struct _reent*);
    void* _sbrk_r(struct _reent*, ptrdiff_t);
    extern char* fake_heap_start;
    extern char* fake_heap_end;
    // newlib's malloc (mallocr.c): its bins, of which the third word is the
    // chunk at the heap's end, and where its part of the heap begins.
    extern void* __malloc_av_[];
    extern char* __malloc_sbrk_base;
    void* __wrap__malloc_r(struct _reent*, size_t);
    void __wrap__free_r(struct _reent*, void*);
}

namespace
{
    constexpr size_t kLarge = size_t(1) << 20;

    // malloc's lock, which is recursive: the zone and the records are under it.
    struct Locked
    {
        explicit Locked(struct _reent* reent) : m_reent(reent) { __malloc_lock(reent); }
        ~Locked() { __malloc_unlock(m_reent); }
        struct _reent* m_reent;
    };

    // A call one of malloc's own functions makes: passed straight on.
    thread_local int t_inside = 0;
    struct Inside
    {
        Inside() { t_inside++; }
        ~Inside() { t_inside--; }
    };

    heap::Zone g_zone;
    std::atomic<bool> g_zoneOn{ false };
    // Where the zone begins and ends, for a look without the lock: a live
    // piece of the zone is never below the first, a chunk of malloc's never
    // at or above it.
    std::atomic<uintptr_t> g_boundary{ UINTPTR_MAX };
    std::atomic<uintptr_t> g_zoneEnd{ 0 };
    std::atomic<uint64_t> g_refused{ 0 }, g_refusedBytes{ 0 }, g_spilled{ 0 }, g_strayFrees{ 0 };

    bool InZone(const void* piece)
    {
        const uintptr_t at = uintptr_t(piece);
        return at >= g_boundary.load(std::memory_order_relaxed) && at < g_zoneEnd.load(std::memory_order_relaxed);
    }

    void* ZoneAllocate(struct _reent* reent, size_t bytes, size_t alignment)
    {
        Locked lock(reent);
        if (!g_zone.Started())
        {
            g_zone.Start(uintptr_t(fake_heap_start), uintptr_t(fake_heap_end));
            g_zoneEnd.store(g_zone.End(), std::memory_order_relaxed);
        }
        // malloc's end only moves under this lock.
        void* piece = g_zone.Allocate(bytes, alignment, uintptr_t(_sbrk_r(reent, 0)));
        if (!piece) return nullptr;
        g_boundary.store(g_zone.Boundary(), std::memory_order_relaxed);
        fake_heap_end = reinterpret_cast<char*>(g_zone.Boundary());
        return piece;
    }

    void ZoneFree(struct _reent* reent, void* piece)
    {
        Locked lock(reent);
        if (!g_zone.Free(piece))
        {
            g_strayFrees.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        g_boundary.store(g_zone.Boundary(), std::memory_order_relaxed);
        fake_heap_end = reinterpret_cast<char*>(g_zone.Boundary());
    }

    size_t ZoneSizeOf(struct _reent* reent, const void* piece)
    {
        Locked lock(reent);
        return g_zone.SizeOf(piece);
    }

    // A large piece from the zone, or null: not large, no zone, or no room.
    void* Large(struct _reent* reent, size_t bytes, size_t alignment)
    {
        if (bytes < kLarge || !g_zoneOn.load(std::memory_order_relaxed)) return nullptr;
        return ZoneAllocate(reent, bytes, alignment);
    }

    // A large piece the zone had no room for and malloc had: counted. One
    // neither had is not: the texture cache asks for pieces it gives straight
    // back to learn how large a piece can be had (horizon::LargestPiece).
    void MallocsAfterAll(size_t bytes, const void* piece)
    {
        if (!piece || bytes < kLarge || !g_zoneOn.load(std::memory_order_relaxed)) return;
        g_refused.fetch_add(1, std::memory_order_relaxed);
        g_refusedBytes.fetch_add(bytes, std::memory_order_relaxed);
    }

    // A small piece malloc had no room for: a granule of the zone.
    void* Spill(struct _reent* reent, size_t bytes, size_t alignment)
    {
        if (!bytes || bytes >= kLarge || !g_zoneOn.load(std::memory_order_relaxed)) return nullptr;
        void* piece = ZoneAllocate(reent, bytes, alignment);
        if (piece) g_spilled.fetch_add(1, std::memory_order_relaxed);
        return piece;
    }

    // ---- the census ---------------------------------------------------------

    thread_local uint8_t t_owner = heap::kOther;

    struct Record
    {
        uintptr_t at;
        uint32_t bytes;
        uint32_t owner;
    };
    constexpr uint32_t kRecordBits = 21;
    constexpr uint32_t kRecords = 1u << kRecordBits;
    std::atomic<bool> g_census{ false };
    Record* g_records = nullptr;
    uint32_t g_live = 0;
    uint64_t g_missed = 0;

    uint32_t Slot(uintptr_t at) { return uint32_t((uint64_t(at >> 4) * 0x9E3779B97F4A7C15ull) >> (64 - kRecordBits)); }

    void Note(struct _reent* reent, void* piece, size_t bytes)
    {
        Locked lock(reent);
        if (!g_records) return;
        const uintptr_t at = uintptr_t(piece);
        uint32_t i = Slot(at);
        while (g_records[i].at && g_records[i].at != at) i = (i + 1) & (kRecords - 1);
        if (!g_records[i].at)
        {
            if (uint64_t(g_live) * 8 >= uint64_t(kRecords) * 7) { g_missed++; return; }
            g_live++;
            g_records[i].at = at;
        }
        g_records[i].bytes = uint32_t(std::min<size_t>(bytes, UINT32_MAX));
        g_records[i].owner = t_owner;
    }

    void Forget(struct _reent* reent, void* piece)
    {
        Locked lock(reent);
        if (!g_records) return;
        const uintptr_t at = uintptr_t(piece);
        uint32_t i = Slot(at);
        while (g_records[i].at != at)
        {
            if (!g_records[i].at) return;
            i = (i + 1) & (kRecords - 1);
        }
        // The records after it move up to where a search for them begins.
        for (;;)
        {
            g_records[i].at = 0;
            uint32_t j = i;
            for (;;)
            {
                j = (j + 1) & (kRecords - 1);
                if (!g_records[j].at) { g_live--; return; }
                const uint32_t home = Slot(g_records[j].at);
                if (i <= j ? (i < home && home <= j) : (i < home || home <= j)) continue;
                g_records[i] = g_records[j];
                i = j;
                break;
            }
        }
    }

    // Under the lock. kOwners when nothing recorded it.
    uint8_t OwnerOf(uintptr_t at)
    {
        uint32_t i = Slot(at);
        while (g_records[i].at != at)
        {
            if (!g_records[i].at) return heap::kOwners;
            i = (i + 1) & (kRecords - 1);
        }
        return uint8_t(g_records[i].owner);
    }

    constexpr int kClasses = 7;
    const size_t kClassEnd[kClasses] = { 256, 4096, 65536, size_t(1) << 20, size_t(4) << 20, size_t(16) << 20,
                                         SIZE_MAX };
    const char* const kClassName[kClasses] = { "256 B", "4 KB", "64 KB", "1 MB", "4 MB", "16 MB", "more" };
    int ClassOf(size_t bytes)
    {
        int c = 0;
        while (bytes > kClassEnd[c]) c++;
        return c;
    }

    constexpr size_t kWindow = size_t(4) << 20;
    constexpr uint32_t kWindows = 1024;
    constexpr int kWho = heap::kOwners + 1;   // the last: recorded by nobody

    struct Counted
    {
        uint64_t pieces[kClasses], bytes[kClasses];
    };
    struct Census
    {
        uintptr_t first, top, end, boundary, zoneEnd;
        bool walked;
        uintptr_t brokeAt;
        size_t topBytes, largestFree;
        Counted free, used[kWho];
        // 4 MB windows of malloc's part: what is free in each, what is in use by whom.
        uint32_t windowFree[kWindows];
        uint32_t windowUsed[kWindows][kWho];
        uint32_t windowPieces[kWindows][kWho];
        // In-use runs under 1 MB between two free pieces of 1 MB or more.
        uint64_t walls, wallBytes[kWho], wallPieces[kWho];
        // The zone.
        uint64_t zoneBytes[kWho], zonePieces[kWho], zoneFree, zoneFreeRuns, zoneLargest;
        uint32_t live;
        uint64_t missed;
    };
    Census g_seen;

    void Spread(uintptr_t first, uintptr_t at, size_t size, uint32_t* row, size_t stride)
    {
        // `row` is the first window's cell; the next window's is `stride` on.
        while (size)
        {
            const size_t window = (at - first) / kWindow;
            if (window >= kWindows) return;
            const size_t here = std::min(size, first + (window + 1) * kWindow - at);
            *(row + window * stride) += uint32_t(here);
            at += here;
            size -= here;
        }
    }

    void Walk(struct _reent* reent, Census& s)
    {
        std::memset(&s, 0, sizeof s);
        Locked lock(reent);
        s.live = g_live;
        s.missed = g_missed;
        s.end = uintptr_t(_sbrk_r(reent, 0));
        s.boundary = g_zone.Started() ? g_zone.Boundary() : uintptr_t(fake_heap_end);
        s.zoneEnd = g_zone.Started() ? g_zone.End() : uintptr_t(fake_heap_end);
        uintptr_t at = uintptr_t(__malloc_sbrk_base);
        if ((at + 16) & 15) at += 16 - ((at + 16) & 15);
        s.first = at;
        s.top = uintptr_t(__malloc_av_[2]);
        s.walked = s.top >= at && s.top < s.end;
        bool bigBefore = false;
        uint64_t wall = 0, wallBytes[kWho] = {}, wallPieces[kWho] = {};
        while (s.walked && at < s.top)
        {
            const size_t size = *reinterpret_cast<const size_t*>(at + 8) & ~size_t(3);
            if (size < 32 || (size & 15) || at + size > s.top) { s.brokeAt = at; break; }
            const bool used = (*reinterpret_cast<const size_t*>(at + size + 8) & 1) != 0;
            const int c = ClassOf(size);
            if (!used)
            {
                s.free.pieces[c]++;
                s.free.bytes[c] += size;
                s.largestFree = std::max(s.largestFree, size);
                Spread(s.first, at, size, s.windowFree, 1);
                if (size >= kLarge)
                {
                    if (bigBefore && wall && wall < kLarge)
                    {
                        s.walls++;
                        for (int who = 0; who < kWho; who++)
                        {
                            s.wallBytes[who] += wallBytes[who];
                            s.wallPieces[who] += wallPieces[who];
                        }
                    }
                    bigBefore = true;
                    wall = 0;
                    std::memset(wallBytes, 0, sizeof wallBytes);
                    std::memset(wallPieces, 0, sizeof wallPieces);
                }
            }
            else
            {
                const uint8_t who = OwnerOf(at + 16);
                s.used[who].pieces[c]++;
                s.used[who].bytes[c] += size;
                Spread(s.first, at, size, &s.windowUsed[0][who], kWho);
                const size_t window = (at - s.first) / kWindow;
                if (window < kWindows) s.windowPieces[window][who]++;
                wall += size;
                wallBytes[who] += size;
                wallPieces[who]++;
            }
            at += size;
        }
        if (s.walked) s.topBytes = *reinterpret_cast<const size_t*>(s.top + 8) & ~size_t(3);
        if (g_zone.Started())
            g_zone.Runs([&s](uintptr_t address, size_t bytes, bool used) {
                if (!used)
                {
                    s.zoneFree += bytes;
                    s.zoneFreeRuns++;
                    s.zoneLargest = std::max<uint64_t>(s.zoneLargest, bytes);
                    return;
                }
                const uint8_t who = OwnerOf(address);
                s.zoneBytes[who] += bytes;
                s.zonePieces[who]++;
            });
    }

    const char* Who(int who) { return who < heap::kOwners ? heap::Name(uint8_t(who)) : "not recorded"; }

    void Say(const char* why)
    {
        // One more entry of a line: what does not fit is left out, and the
        // length never passes the line (snprintf answers what it would have
        // written).
        const auto add = [](char* line, size_t size, int& length, const char* format, auto... values) {
            const int wrote = std::snprintf(line + length, size - size_t(length), format, values...);
            if (wrote > 0) length = int(std::min(size - 1, size_t(length) + size_t(wrote)));
        };
        static std::atomic<bool> busy{ false };
        if (busy.exchange(true)) return;
        Census& s = g_seen;
        const auto from = std::chrono::steady_clock::now();
        Walk(_REENT, s);
        const long long took = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - from).count();
        const auto mb = [](uint64_t bytes) { return double(bytes) / 1048576.0; };
        uint64_t freeAll = 0, freePieces = 0;
        for (int c = 0; c < kClasses; c++) { freeAll += s.free.bytes[c]; freePieces += s.free.pieces[c]; }
        LOGI("heap census (%s): malloc's part %.0f MB, %.0f MB of it free in %llu pieces, the largest %.1f MB, and"
             " %.1f MB at its end; %.0f MB between it and the zone; the zone %.0f MB with %.0f MB free in %llu"
             " pieces, the largest %.1f MB; %u allocations recorded, %llu not for want of room; walked in %lld ms%s",
             why, mb(s.end - s.first), mb(freeAll), (unsigned long long)freePieces, mb(s.largestFree),
             mb(s.topBytes), mb(s.boundary - s.end), mb(s.zoneEnd - s.boundary), mb(s.zoneFree),
             (unsigned long long)s.zoneFreeRuns, mb(s.zoneLargest), s.live, (unsigned long long)s.missed, took,
             s.walked ? (s.brokeAt ? "; THE WALK STOPPED at a chunk it could not read" : "") : "; NOT WALKED");
        char line[512];
        int length = 0;
        for (int c = 0; c < kClasses; c++)
            add(line, sizeof line, length, " up to %s: %llu (%.1f MB);",
                                    kClassName[c], (unsigned long long)s.free.pieces[c], mb(s.free.bytes[c]));
        LOGI("heap census: free pieces of malloc's part by size:%s", line);
        for (int who = 0; who < kWho; who++)
        {
            uint64_t pieces = 0, bytes = 0;
            length = 0;
            for (int c = 0; c < kClasses; c++)
            {
                pieces += s.used[who].pieces[c];
                bytes += s.used[who].bytes[c];
                if (s.used[who].pieces[c])
                    add(line, sizeof line, length, " up to %s: %llu (%.1f MB);",
                                            kClassName[c], (unsigned long long)s.used[who].pieces[c],
                                            mb(s.used[who].bytes[c]));
            }
            if (!pieces && !s.zonePieces[who]) continue;
            LOGI("heap census: %s holds %.1f MB of malloc's part in %llu pieces (%s) and %.1f MB of the zone in"
                 " %llu", Who(who), mb(bytes), (unsigned long long)pieces, length ? line + 1 : "none",
                 mb(s.zoneBytes[who]), (unsigned long long)s.zonePieces[who]);
        }
        // Who stands in the windows that are mostly free.
        for (const uint32_t least : { uint32_t(kWindow / 2), uint32_t(kWindow / 10 * 9) })
        {
            uint64_t windows = 0, freeIn = 0, usedIn[kWho] = {}, piecesIn[kWho] = {};
            for (uint32_t w = 0; w < kWindows; w++)
            {
                if (s.windowFree[w] < least) continue;
                windows++;
                freeIn += s.windowFree[w];
                for (int who = 0; who < kWho; who++)
                {
                    usedIn[who] += s.windowUsed[w][who];
                    piecesIn[who] += s.windowPieces[w][who];
                }
            }
            length = 0;
            for (int who = 0; who < kWho; who++)
                if (usedIn[who])
                    add(line, sizeof line, length, " %s %.1f MB (%llu pieces begin"
                                            " there);", Who(who), mb(usedIn[who]), (unsigned long long)piecesIn[who]);
            LOGI("heap census: %llu windows of 4 MB are %s free or more, %.0f MB free in them; in use in them:%s",
                 (unsigned long long)windows, least == kWindow / 2 ? "half" : "nine tenths", mb(freeIn),
                 length ? line : " nothing");
        }
        length = 0;
        for (int who = 0; who < kWho; who++)
            if (s.wallPieces[who])
                add(line, sizeof line, length, " %s %llu pieces (%.2f MB);",
                                        Who(who), (unsigned long long)s.wallPieces[who], mb(s.wallBytes[who]));
        LOGI("heap census: %llu times less than 1 MB in use lies between two free pieces of 1 MB or more; what"
             " lies there:%s", (unsigned long long)s.walls, length ? line : " nothing");
        busy.store(false);
    }

    std::atomic<int64_t> g_levelAt{ 0 };          // ms; 0 when its census is made
    std::atomic<bool> g_shortSeen{ false }, g_shortSaid{ false };
    int64_t NowMs()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
}

uint8_t heap::SetOwner(uint8_t owner)
{
    const uint8_t was = t_owner;
    t_owner = owner;
    return was;
}

void horizon::ConfigureHeap()
{
    const bool zone = !env::Text("MW2_HEAP_ZONE") || env::Flag("MW2_HEAP_ZONE");
    g_zoneOn.store(zone, std::memory_order_relaxed);
    if (env::Flag("MW2_HEAP_CENSUS"))
    {
        struct _reent* reent = _REENT;
        void* records = __wrap__malloc_r(reent, size_t(kRecords) * sizeof(Record));
        if (records)
        {
            std::memset(records, 0, size_t(kRecords) * sizeof(Record));
            Locked lock(reent);
            g_records = static_cast<Record*>(records);
        }
        g_census.store(records != nullptr, std::memory_order_relaxed);
    }
    LOGI("heap: pieces of 1 MB or more come from a zone of their own at the heap's end: %s%s",
         zone ? "yes" : "no (MW2_HEAP_ZONE=0)",
         g_census.load() ? "; every allocation is recorded for the census (MW2_HEAP_CENSUS)" : "");
}

uint64_t horizon::HeapZoneFree()
{
    if (!g_zoneOn.load(std::memory_order_relaxed)) return 0;
    Locked lock(_REENT);
    return g_zone.Started() ? g_zone.FreeBytes() : 0;
}

void horizon::LogHeap()
{
    if (!g_zoneOn.load(std::memory_order_relaxed)) return;
    struct _reent* reent = _REENT;
    size_t used = 0, free = 0, largest = 0, between = 0, pieces = 0;
    {
        Locked lock(reent);
        if (!g_zone.Started()) return;
        used = g_zone.UsedBytes();
        free = g_zone.FreeBytes();
        largest = g_zone.LargestFree();
        between = g_zone.Boundary() - uintptr_t(_sbrk_r(reent, 0));
        g_zone.Runs([&pieces](uintptr_t, size_t, bool inUse) { pieces += inUse; });
    }
    const struct mallinfo info = mallinfo();
    LOGI("heap: the zone of large pieces holds %zu MB in %zu pieces and has %zu MB free inside it, the largest"
         " %zu MB; %zu MB lie between it and malloc's part (%zu MB, %zu MB of it free); %llu large pieces found no"
         " room in the zone (%llu MB) and were malloc's, %llu small ones found none in malloc's and took a granule"
         " of the zone; %llu frees of an address in the zone that is no piece of it",
         used >> 20, pieces, free >> 20, largest >> 20, between >> 20, size_t(info.arena) >> 20,
         size_t(info.fordblks) >> 20, (unsigned long long)g_refused.load(),
         (unsigned long long)(g_refusedBytes.load() >> 20), (unsigned long long)g_spilled.load(),
         (unsigned long long)g_strayFrees.load());
}

void horizon::HeapLevelChanged()
{
    g_levelAt.store(NowMs(), std::memory_order_relaxed);
    g_shortSaid.store(false, std::memory_order_relaxed);
    g_shortSeen.store(false, std::memory_order_relaxed);
}

void horizon::HeapShort() { g_shortSeen.store(true, std::memory_order_relaxed); }

void horizon::HeapTick()
{
    if (!g_census.load(std::memory_order_relaxed)) return;
    const int64_t at = g_levelAt.load(std::memory_order_relaxed);
    if (at && NowMs() - at >= 75000)
    {
        g_levelAt.store(0, std::memory_order_relaxed);
        Say("75 s into the level");
    }
    if (g_shortSeen.load(std::memory_order_relaxed) && !g_shortSaid.exchange(true)) Say("the heap is short");
}

// ---- newlib's malloc, wrapped ----------------------------------------------

extern "C" void* __wrap__malloc_r(struct _reent* reent, size_t bytes)
{
    if (t_inside) return __real__malloc_r(reent, bytes);
    void* piece = Large(reent, bytes, 16);
    if (!piece)
    {
        {
            Inside inside;
            piece = __real__malloc_r(reent, bytes);
        }
        MallocsAfterAll(bytes, piece);
        if (!piece) piece = Spill(reent, bytes, 16);
    }
    if (piece && g_census.load(std::memory_order_relaxed)) Note(reent, piece, bytes);
    return piece;
}

extern "C" void __wrap__free_r(struct _reent* reent, void* piece)
{
    if (!piece) return;
    if (t_inside)
    {
        __real__free_r(reent, piece);
        return;
    }
    if (g_census.load(std::memory_order_relaxed)) Forget(reent, piece);
    if (InZone(piece))
    {
        ZoneFree(reent, piece);
        return;
    }
    Inside inside;
    __real__free_r(reent, piece);
}

extern "C" void* __wrap__calloc_r(struct _reent* reent, size_t count, size_t size)
{
    if (t_inside) return __real__calloc_r(reent, count, size);
    const size_t bytes = count * size;
    const bool whole = !size || bytes / size == count;
    void* piece = whole ? Large(reent, bytes, 16) : nullptr;
    if (piece) std::memset(piece, 0, bytes);
    else
    {
        {
            Inside inside;
            piece = __real__calloc_r(reent, count, size);
        }
        if (whole) MallocsAfterAll(bytes, piece);
        if (!piece && whole && (piece = Spill(reent, bytes, 16))) std::memset(piece, 0, bytes);
    }
    if (piece && g_census.load(std::memory_order_relaxed)) Note(reent, piece, bytes);
    return piece;
}

extern "C" void* __wrap__memalign_r(struct _reent* reent, size_t alignment, size_t bytes)
{
    if (t_inside) return __real__memalign_r(reent, alignment, bytes);
    void* piece = Large(reent, bytes, alignment);
    if (!piece)
    {
        {
            Inside inside;
            piece = __real__memalign_r(reent, alignment, bytes);
        }
        MallocsAfterAll(bytes, piece);
        if (!piece) piece = Spill(reent, bytes, alignment);
    }
    if (piece && g_census.load(std::memory_order_relaxed)) Note(reent, piece, bytes);
    return piece;
}

extern "C" void* __wrap__realloc_r(struct _reent* reent, void* piece, size_t bytes)
{
    if (t_inside) return __real__realloc_r(reent, piece, bytes);
    if (!piece) return __wrap__malloc_r(reent, bytes);
    if (InZone(piece))
    {
        const size_t had = ZoneSizeOf(reent, piece);
        // In place while it stays large and uses half of what it has.
        if (bytes >= kLarge && bytes <= had && bytes > had / 2)
        {
            if (g_census.load(std::memory_order_relaxed)) Note(reent, piece, bytes);
            return piece;
        }
        void* moved = __wrap__malloc_r(reent, bytes);
        if (!moved) return bytes <= had ? piece : nullptr;
        std::memcpy(moved, piece, std::min(had, bytes));
        __wrap__free_r(reent, piece);
        return moved;
    }
    // Grown large: to the zone.
    if (void* moved = Large(reent, bytes, 16))
    {
        std::memcpy(moved, piece, std::min(__real__malloc_usable_size_r(reent, piece), bytes));
        if (g_census.load(std::memory_order_relaxed)) Note(reent, moved, bytes);
        __wrap__free_r(reent, piece);
        return moved;
    }
    void* moved = nullptr;
    {
        Inside inside;
        moved = __real__realloc_r(reent, piece, bytes);
    }
    MallocsAfterAll(bytes, moved);
    if (!moved)
    {
        moved = Spill(reent, bytes, 16);
        if (!moved) return nullptr;
        std::memcpy(moved, piece, std::min(__real__malloc_usable_size_r(reent, piece), bytes));
        if (g_census.load(std::memory_order_relaxed)) Note(reent, moved, bytes);
        __wrap__free_r(reent, piece);
        return moved;
    }
    if (g_census.load(std::memory_order_relaxed))
    {
        if (moved != piece) Forget(reent, piece);
        Note(reent, moved, bytes);
    }
    return moved;
}

extern "C" size_t __wrap__malloc_usable_size_r(struct _reent* reent, void* piece)
{
    if (!t_inside && InZone(piece)) return ZoneSizeOf(reent, piece);
    return __real__malloc_usable_size_r(reent, piece);
}

#else  // the Switch 2: libounce's malloc, as it is

#include "horizon.h"

void horizon::ConfigureHeap() {}
uint64_t horizon::HeapZoneFree() { return 0; }
void horizon::LogHeap() {}
void horizon::HeapLevelChanged() {}
void horizon::HeapShort() {}
void horizon::HeapTick() {}

#endif  // !__SWITCH2__
