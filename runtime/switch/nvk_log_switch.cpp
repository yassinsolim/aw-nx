// NVK's Horizon layer (Mesa's nouveau/horizon) says why a channel was lost --
// the GPU's error notifier: its type, info and status, and the channel error's
// type and info words (an MMU fault, a timeout, a bad method) -- through
// nouveau_horizon_log. That hands the line to a logger nvkmd sets up, which
// drops it on the submission and fence paths (they have no object to log
// against), so a lost device came to this log as "the device was lost" alone.
// Linked with --wrap (switch/CMakeLists.txt), its warnings and errors come here
// as well, and the driver's own logger gets them as before.
//
// An MMU fault names a GPU address and nothing else. So every map and unmap of
// GPU addresses (nouveau_horizon_va_bind / _unbind) is kept in a ring, with the
// thread and the renderer's step at the time, and a lost channel's report is
// followed by what the ring knows of the faulting address: what was mapped
// there, and when and by whom it was unmapped.
//
// And what device memory the driver holds (nouveau_horizon_device_account_
// alloc / _free, around every memory of its own out of the heap): the texture
// cache says it when a texture's memory cannot be had (horizon::DriverMemory).
// The device those calls name is kept, for what the driver's cache of freed
// memory holds and to empty it (horizon::DriverCache, TrimDriverCache).
#if !defined(__SWITCH2__)
#include "../crash.h"
#include "../hang_marks.h"
#include "../log.h"
#include "horizon.h"

#include <switch.h>

#include <atomic>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstring>

struct nouveau_horizon_va;
struct nouveau_horizon_memory;

extern "C"
{
    void __real_nouveau_horizon_log(void* device, int level, const char* format, ...);
    void __real_nouveau_horizon_device_mark_lost(void* device);
    int __real_nouveau_horizon_va_bind(nouveau_horizon_va* va, uint64_t vaOffset, nouveau_horizon_memory* memory,
                                       uint64_t memoryOffset, uint64_t range);
    int __real_nouveau_horizon_va_unbind(nouveau_horizon_va* va, uint64_t vaOffset, uint64_t range);
    void __real_nouveau_horizon_va_put(nouveau_horizon_va* va);
    void __real_nouveau_horizon_device_account_alloc(void* device, uint64_t size);
    void __real_nouveau_horizon_device_account_free(void* device, uint64_t size);
    uint64_t nouveau_horizon_va_get_addr(nouveau_horizon_va* va);
    uint64_t nouveau_horizon_va_get_size(nouveau_horizon_va* va);
    void nouveau_horizon_device_get_debug_stats(void* device, void* stats);
    void nouveau_horizon_device_bo_cache_trim(void* device);
}

extern "C" char _start[];
extern "C" char __start__[];
extern "C" char __end__[];

// What the texture cache is doing to the driver's address space, when it is
// (texture_cache.cpp, NvkTag): zero otherwise.
std::atomic<uint64_t> g_nvkTag{ 0 };

namespace
{
    std::atomic<uint64_t> g_driverBytes{ 0 }, g_driverMost{ 0 };
    std::atomic<void*> g_device{ nullptr };

    // nouveau_horizon.h's struct nouveau_horizon_device_debug_stats at Mesa
    // 1a8c1a66d6f (switch/build_mesa.sh; the patch leaves it as it is), for
    // its last five words. Kept inside room to spare: a longer struct would
    // write past it.
    struct DebugStats
    {
        uint64_t memoryCreateCalls, memoryCreateFailures, memoryImportCalls, memoryImportFailures;
        uint64_t nativeMemoriesLive, nativeMemoriesPeak, nativeLiveBySize[5], nativeCreatedBySize[5];
        uint64_t memoryWrappersLive, memoryWrappersPeak;
        uint64_t vaCreateCalls, vaCreateFailures, vasLive, vasPeak, vaBindCalls, vaBindFailures;
        uint64_t mappingsLive, mappingsPeak;
        uint64_t fenceWaitCalls, fenceWaitTimeouts, fenceWaitFailures, fenceWaitNs, fenceWaitMaxNs;
        uint64_t cacheToGpuCalls, cacheToGpuBytes, cacheToGpuNs, cacheToGpuMaxNs;
        uint64_t cacheFromGpuCalls, cacheFromGpuBytes, cacheFromGpuNs, cacheFromGpuMaxNs;
        uint32_t zbcActiveSlotMask, zbcSlotDisableMask, zbcQueriedSlot;
        bool zbcEnabled;
        uint64_t zbcGeneration, zbcQueryCalls, zbcQueryFailures, zbcStateChanges, zbcRefreshCalls, zbcPrograms,
            zbcAddFailures;
        uint64_t boCacheHits, boCacheMisses, boCacheEvictions, boCacheHeld, boCacheEntries;
    };
    union DebugStatsRoom
    {
        DebugStats stats;
        uint8_t room[1024];
    };
}

uint64_t horizon::DriverMemory(uint64_t* most)
{
    if (most) *most = g_driverMost.load(std::memory_order_relaxed);
    return g_driverBytes.load(std::memory_order_relaxed);
}

uint64_t horizon::DriverCache()
{
    void* device = g_device.load(std::memory_order_acquire);
    if (!device) return 0;
    DebugStatsRoom stats{};
    nouveau_horizon_device_get_debug_stats(device, &stats);
    return stats.stats.boCacheHeld;
}

uint64_t horizon::TrimDriverCache()
{
    void* device = g_device.load(std::memory_order_acquire);
    if (!device) return 0;
    const uint64_t held = DriverCache();
    if (held) nouveau_horizon_device_bo_cache_trim(device);
    return held;
}

extern "C" void __wrap_nouveau_horizon_device_account_alloc(void* device, uint64_t size)
{
    if (!g_device.load(std::memory_order_relaxed)) g_device.store(device, std::memory_order_release);
    const uint64_t now = g_driverBytes.fetch_add(size, std::memory_order_relaxed) + size;
    uint64_t most = g_driverMost.load(std::memory_order_relaxed);
    while (now > most && !g_driverMost.compare_exchange_weak(most, now, std::memory_order_relaxed)) {}
    __real_nouveau_horizon_device_account_alloc(device, size);
}

extern "C" void __wrap_nouveau_horizon_device_account_free(void* device, uint64_t size)
{
    g_driverBytes.fetch_sub(size, std::memory_order_relaxed);
    __real_nouveau_horizon_device_account_free(device, size);
}

namespace
{
    // nouveau_horizon.h's levels: debug, info, warning, error.
    constexpr int kWarning = 2, kError = 3;

    // The program's own addresses, as `addr2line -e awmp.elf` takes them
    // (crash_switch.cpp's Program): crt0's _start moves with the program.
    uintptr_t Program(uintptr_t address)
    {
        const auto start = reinterpret_cast<uintptr_t>(_start);
        const auto size = reinterpret_cast<uintptr_t>(__end__) - reinterpret_cast<uintptr_t>(__start__);
        return address >= start && address - start < size ? address - start : 0;
    }

    constexpr int kFrames = 12;

    struct Mapping
    {
        uint64_t when = 0;        // armTicksToNs
        uint64_t address = 0, size = 0;
        const char* thread = nullptr;
        const char* consumerAt = nullptr;
        // The return addresses up the frame-pointer chain (Mesa's frames that
        // keep no frame record are passed over).
        uintptr_t callers[kFrames]{};
        // 1 mapped, 0 unmapped, 2 the address range let go (its last reference).
        uint8_t kind = 0;
        uint64_t tag = 0;         // g_nvkTag at the time
    };
    constexpr uint32_t kMappings = 1u << 16;
    Mapping g_mappings[kMappings];
    std::atomic<uint64_t> g_next{ 0 };

    void Note(uint8_t kind, uint64_t address, uint64_t size, const void* caller)
    {
        const uint64_t at = g_next.fetch_add(1, std::memory_order_relaxed);
        Mapping& m = g_mappings[at % kMappings];
        m.when = armTicksToNs(armGetSystemTick());
        m.address = address;
        m.size = size;
        m.thread = crash::CurrentThreadName();
        m.consumerAt = hang::Where(hang::kConsumer);
        m.tag = g_nvkTag.load(std::memory_order_relaxed);
        m.callers[0] = reinterpret_cast<uintptr_t>(caller);
        // A frame record is {previous fp, lr}; each is above the one before on
        // this thread's stack.
        const uintptr_t* fp = static_cast<const uintptr_t*>(__builtin_frame_address(0));
        const uintptr_t low = reinterpret_cast<uintptr_t>(fp);
        for (int i = 1; i < kFrames; i++)
        {
            const uintptr_t* next = fp ? reinterpret_cast<const uintptr_t*>(fp[0]) : nullptr;
            const uintptr_t n = reinterpret_cast<uintptr_t>(next);
            if (!next || (n & 15) || n <= reinterpret_cast<uintptr_t>(fp) || n - low > (1u << 20))
            {
                for (; i < kFrames; i++) m.callers[i] = 0;
                break;
            }
            fp = next;
            m.callers[i] = fp[1];
        }
        m.kind = kind;
    }

    void Say(const char* what, const Mapping& m, uint64_t now)
    {
        char frames[320];
        int at = 0;
        for (int i = 0; i < kFrames && m.callers[i] && at < int(sizeof frames) - 24; i++)
        {
            const uintptr_t offset = Program(m.callers[i]);
            at += std::snprintf(frames + at, sizeof frames - at, offset ? " aw+%lx" : " %lx",
                                (unsigned long)(offset ? offset : m.callers[i]));
        }
        frames[at] = 0;
        char tag[112] = "", gone[40] = "";
        if (m.tag >> 48 & 0xFF)
            std::snprintf(gone, sizeof gone, ", view destroyed %u frames before", unsigned(m.tag >> 48 & 0xFF));
        if (m.tag)
            std::snprintf(tag, sizeof tag, " [texture %ux%u, %u frames unbound%s%s]", unsigned(m.tag >> 16 & 0xFFFF),
                          unsigned(m.tag & 0xFFFF), unsigned(m.tag >> 32 & 0xFFFF), (m.tag >> 56 & 1) ? ", orphaned" : "",
                          gone);
        LOGE("nvk:   %s %s %016" PRIX64 "+%" PRIX64 " %.3f s ago on \"%s\" (consumer at \"%s\")%s, from%s", what,
             m.kind == 1 ? "mapped" : m.kind == 2 ? "let go" : "unmapped", m.address, m.size, double(now - m.when) / 1e9,
             m.thread ? m.thread : "?", m.consumerAt ? m.consumerAt : "-", tag, frames);
    }

    // What the ring knows of `address`: every map and unmap that covers it,
    // newest first, and the last few unmaps anywhere.
    void Explain(uint64_t address)
    {
        const uint64_t now = armTicksToNs(armGetSystemTick());
        const uint64_t end = g_next.load(std::memory_order_relaxed);
        const uint64_t begin = end > kMappings ? end - kMappings : 0;
        LOGE("nvk: GPU address %016" PRIX64 " in the last %" PRIu64 " maps and unmaps:", address, end - begin);
        unsigned covering = 0, unmaps = 0;
        for (uint64_t i = end; i-- > begin && covering < 12;)
        {
            const Mapping& m = g_mappings[i % kMappings];
            if (address >= m.address && address - m.address < m.size) { Say("covering:", m, now); covering++; }
        }
        if (!covering)
        {
            // The nearest the ring knows either side of it.
            const Mapping *below = nullptr, *above = nullptr;
            for (uint64_t i = begin; i < end; i++)
            {
                const Mapping& m = g_mappings[i % kMappings];
                if (m.address <= address && (!below || m.address >= below->address)) below = &m;
                if (m.address > address && (!above || m.address <= above->address)) above = &m;
            }
            LOGE("nvk:   nothing in the ring covers it");
            if (below) Say("nearest below:", *below, now);
            if (above) Say("nearest above:", *above, now);
        }
        for (uint64_t i = end; i-- > begin && unmaps < 12;)
        {
            const Mapping& m = g_mappings[i % kMappings];
            if (m.kind != 1) { Say("recent:", m, now); unmaps++; }
        }
    }

    // "... info=[a,b,c,d]}": the channel error's words. An MMU fault's second
    // and third are its address's high and low halves: the fault of 2026-12-01
    // at 1E_D01A0000 had [258,30,3491364864,1], 64 KB the driver let go of
    // 0.09 s before.
    void ExplainLost(const char* message)
    {
        const char* info = std::strstr(message, "error={");
        if (info) info = std::strstr(info, "info=[");
        unsigned words[4]{};
        if (!info || std::sscanf(info, "info=[%u,%u,%u,%u]", &words[0], &words[1], &words[2], &words[3]) != 4) return;
        Explain(uint64_t(words[2]) | (uint64_t(words[1]) << 32));
    }
}

extern "C" void __wrap_nouveau_horizon_log(void* device, int level, const char* format, ...)
{
    char message[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(message, sizeof message, format, args);
    va_end(args);
    if (level >= kError)
        LOGE("nvk: %s", message);
    else if (level == kWarning)
        LOGW("nvk: %s", message);
    if (level >= kError && std::strstr(message, " lost: ")) ExplainLost(message);
    __real_nouveau_horizon_log(device, level, "%s", message);
}

// And where the device was called lost from, the first time: a fence wait the
// kernel refused, or a channel's error. An address in the NRO (its .map).
extern "C" void __wrap_nouveau_horizon_device_mark_lost(void* device)
{
    static bool said = false;
    if (!said)
    {
        said = true;
        LOGE("nvk: the device is marked lost, called from %p (this wrapper is at %p)", __builtin_return_address(0),
             reinterpret_cast<void*>(&__wrap_nouveau_horizon_device_mark_lost));
    }
    __real_nouveau_horizon_device_mark_lost(device);
}

extern "C" int __wrap_nouveau_horizon_va_bind(nouveau_horizon_va* va, uint64_t vaOffset,
                                              nouveau_horizon_memory* memory, uint64_t memoryOffset, uint64_t range)
{
    const int status = __real_nouveau_horizon_va_bind(va, vaOffset, memory, memoryOffset, range);
    if (status == 0) Note(1, nouveau_horizon_va_get_addr(va) + vaOffset, range, __builtin_return_address(0));
    return status;
}

extern "C" int __wrap_nouveau_horizon_va_unbind(nouveau_horizon_va* va, uint64_t vaOffset, uint64_t range)
{
    Note(0, nouveau_horizon_va_get_addr(va) + vaOffset, range, __builtin_return_address(0));
    return __real_nouveau_horizon_va_unbind(va, vaOffset, range);
}

// A put that may be the last: the range is noted before it can be freed.
extern "C" void __wrap_nouveau_horizon_va_put(nouveau_horizon_va* va)
{
    if (va) Note(2, nouveau_horizon_va_get_addr(va), nouveau_horizon_va_get_size(va), __builtin_return_address(0));
    __real_nouveau_horizon_va_put(va);
}
#endif
