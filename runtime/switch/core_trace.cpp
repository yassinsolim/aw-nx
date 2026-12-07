// MW2_CORE_TRACE=1 (horizon.h): where the processor and the card go, a second
// at a time. The second mission's loading film broke up with the CPU at 1785
// MHz, and whether that was the processor was not known (NxFilmCheck, 7 Dec):
// the registered threads' times alone leave out the system's, which shares
// the fourth core, and say nothing of the cores a thread ran on.
//
//   * Each core's busy share, every process's: Horizon counts the time its idle
//     thread ran on a core, and tells it only to a thread on that core
//     (svcGetInfo IdleTickCount), so a thread kept on each core reads it every
//     quarter second.
//   * Each registered thread's share of a core over the second (the kernel's
//     count of its time), its priority and the cores it may use; and which
//     cores its time went to, as the thread itself finds them each time it is
//     about to wait or sleep (CoreTraceMark: its time since the last mark, on
//     the core it is on). The kernel's count by core is asked for too: where it
//     answers (the counts add up), that is the split shown instead.
//   * The file reads each thread waited for, and the card's reads in all: how
//     many at once at most, a film's own reads and how long the longest took.
//   * The film's steps that second and their decode.
//
// The line is written past the log's folding of repeats, as the heartbeat's
// are. Off, every hook is a load of a flag.
#include "horizon.h"
#include "../diagnostics.h"
#include "../load_boost.h"
#include "../log.h"

#include <switch.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#if !defined(MW2_SWITCH2)
namespace
{
    constexpr int kCores = 4;
    constexpr uint32_t kSlots = 224;
    // A thread's mark is taken at most this often: half a millisecond of the
    // system tick (19.2 MHz).
    constexpr uint64_t kMarkTicks = 19'200'000ull / 2000ull;
    // A thread under this share of a core in a second is left off the line.
    constexpr double kShownShare = 1.0;

    std::atomic<bool> g_on{ false };

    struct Slot
    {
        std::atomic<bool> live{ false };
        Handle handle = INVALID_HANDLE;
        uint32_t guest = 0;   // the title's thread id; 0 for the runtime's own
        char name[40]{};
        std::atomic<uint64_t> on[kCores]{};   // ticks its marks put on each core
        std::atomic<uint64_t> readTicks{ 0 }, readBytes{ 0 }, reads{ 0 };
        // The logger's last readings.
        uint64_t cpu = 0, onBefore[kCores]{}, kernel[kCores]{}, readTicksBefore = 0, readBytesBefore = 0,
                 readsBefore = 0;
        bool read = false;
    };
    Slot g_slots[kSlots];
    std::atomic<uint32_t> g_used{ 0 };
    thread_local Slot* t_slot = nullptr;
    thread_local uint64_t t_markAt = 0, t_markCpu = 0;

    std::mutex g_namesLock;
    std::unordered_map<uint32_t, std::string> g_names;   // the title's names, by its thread id

    // Each core's idle count and when it was read, by the thread kept there.
    std::atomic<uint64_t> g_idle[kCores]{}, g_idleAt[kCores]{};

    // The card's reads: at once now and at most this second; a film's own.
    std::atomic<uint32_t> g_reading{ 0 }, g_readingMost{ 0 };
    std::atomic<uint64_t> g_reads{ 0 }, g_readBytes{ 0 }, g_readTicks{ 0 };
    std::atomic<uint64_t> g_filmReads{ 0 }, g_filmReadTicks{ 0 }, g_filmReadMost{ 0 }, g_filmAhead{ 0 };
    // The film's steps and their decode, in microseconds.
    std::atomic<uint64_t> g_steps{ 0 }, g_decodeUs{ 0 };

    double Ms(uint64_t ticks) { return double(armTicksToNs(ticks)) / 1e6; }

    // One thread a core, kept there, above the game's: a quarter second
    // asleep, a few microseconds awake. libnx allocates their stacks (and the
    // thread-local storage it carves out of a stack's top).
    Thread g_meters[kCores];

    void Meter(void* raw)
    {
        const int core = int(reinterpret_cast<uintptr_t>(raw));
        for (;;)
        {
            u64 idle = 0;
            if (R_SUCCEEDED(svcGetInfo(&idle, InfoType_IdleTickCount, INVALID_HANDLE, UINT64_MAX)))
            {
                g_idle[core].store(idle, std::memory_order_relaxed);
                g_idleAt[core].store(armGetSystemTick(), std::memory_order_release);
            }
            svcSleepThread(250'000'000);
        }
    }

    // "guest thread 13 (routine 824208B8)": 13.
    uint32_t GuestId(const char* name)
    {
        constexpr char kGuest[] = "guest thread ";
        if (std::strncmp(name, kGuest, sizeof kGuest - 1) != 0) return 0;
        return uint32_t(std::strtoul(name + sizeof kGuest - 1, nullptr, 10));
    }

    std::string Label(const Slot& slot, uint32_t index)
    {
        if (slot.guest)
        {
            std::lock_guard held(g_namesLock);
            const auto it = g_names.find(slot.guest);
            return (it != g_names.end() ? it->second : std::string("guest")) + "#" + std::to_string(slot.guest);
        }
        return std::string(slot.name) + "@" + std::to_string(index);
    }

    struct Shown
    {
        double share;
        std::string text;
    };

    void Log()
    {
        uint64_t idleBefore[kCores]{}, idleAtBefore[kCores]{};
        for (int c = 0; c < kCores; c++)
        {
            idleBefore[c] = g_idle[c].load(std::memory_order_relaxed);
            idleAtBefore[c] = g_idleAt[c].load(std::memory_order_acquire);
        }
        uint64_t last = armGetSystemTick();
        bool kernelSplit = true;   // until the kernel's counts by core are found not to add up
        bool kernelSaid = false;
        for (;;)
        {
            svcSleepThread(1'000'000'000);
            const uint64_t now = armGetSystemTick();
            const double span = double(now - last);
            last = now;

            // Each core's busy share.
            double busy[kCores];
            for (int c = 0; c < kCores; c++)
            {
                const uint64_t idle = g_idle[c].load(std::memory_order_relaxed);
                const uint64_t at = g_idleAt[c].load(std::memory_order_acquire);
                busy[c] = at > idleAtBefore[c] && idleAtBefore[c]
                              ? 100.0 * (1.0 - double(idle - idleBefore[c]) / double(at - idleAtBefore[c]))
                              : -1.0;
                if (at > idleAtBefore[c]) { idleBefore[c] = idle; idleAtBefore[c] = at; }
            }

            // Each thread's share, its cores, its priority and mask, its reads.
            std::vector<Shown> shown;
            double ours[kCores]{}, unplaced = 0.0, all = 0.0;
            bool kernelAddsUp = true, kernelAny = false;
            const uint32_t used = std::min(g_used.load(std::memory_order_acquire), kSlots);
            for (uint32_t i = 0; i < used; i++)
            {
                Slot& slot = g_slots[i];
                if (!slot.live.load(std::memory_order_acquire)) continue;
                u64 cpu = 0;
                if (R_FAILED(svcGetInfo(&cpu, InfoType_ThreadTickCount, slot.handle, UINT64_MAX))) continue;
                u64 kernel[kCores]{};
                bool kernelRead = true;
                for (int c = 0; c < kCores; c++)
                    if (R_FAILED(svcGetInfo(&kernel[c], InfoType_ThreadTickCount, slot.handle, u64(c))))
                        kernelRead = false;
                uint64_t on[kCores];
                for (int c = 0; c < kCores; c++) on[c] = slot.on[c].load(std::memory_order_relaxed);
                const uint64_t readTicks = slot.readTicks.load(std::memory_order_relaxed),
                               readBytes = slot.readBytes.load(std::memory_order_relaxed),
                               reads = slot.reads.load(std::memory_order_relaxed);
                if (!slot.read)
                {
                    slot.read = true;
                    slot.cpu = cpu;
                    for (int c = 0; c < kCores; c++) { slot.onBefore[c] = on[c]; slot.kernel[c] = kernel[c]; }
                    slot.readTicksBefore = readTicks;
                    slot.readBytesBefore = readBytes;
                    slot.readsBefore = reads;
                    continue;
                }
                const double ran = double(cpu - slot.cpu);
                const double share = 100.0 * ran / span;
                double marked[kCores], kernelShare[kCores], markedSum = 0.0, kernelSum = 0.0;
                for (int c = 0; c < kCores; c++)
                {
                    marked[c] = 100.0 * double(on[c] - slot.onBefore[c]) / span;
                    kernelShare[c] = kernelRead ? 100.0 * double(kernel[c] - slot.kernel[c]) / span : 0.0;
                    markedSum += marked[c];
                    kernelSum += kernelShare[c];
                }
                if (kernelRead && share >= 5.0)
                {
                    kernelAny = true;
                    if (kernelSum < 0.8 * share || kernelSum > 1.2 * share) kernelAddsUp = false;
                }
                const double* split = kernelSplit && kernelRead ? kernelShare : marked;
                const double splitSum = kernelSplit && kernelRead ? kernelSum : markedSum;
                all += share;
                if (splitSum > 0.0)
                    for (int c = 0; c < kCores; c++) ours[c] += split[c] * share / splitSum;
                else unplaced += share;
                const double readMs = Ms(readTicks - slot.readTicksBefore);
                const uint64_t readKb = (readBytes - slot.readBytesBefore) >> 10;
                const uint64_t readCount = reads - slot.readsBefore;
                if (share >= kShownShare || readCount)
                {
                    s32 priority = -1, ideal = -1;
                    u64 mask = 0;
                    svcGetThreadPriority(&priority, slot.handle);
                    svcGetThreadCoreMask(&ideal, &mask, slot.handle);
                    char text[200];
                    int at = std::snprintf(text, sizeof text, "%s %.0f%% %X/%X@%d", Label(slot, i).c_str(), share,
                                           unsigned(priority), unsigned(mask), int(ideal));
                    if (splitSum > 0.5)
                    {
                        at += std::snprintf(text + at, sizeof text - size_t(at), " [");
                        for (int c = 0; c < kCores; c++)
                            at += std::snprintf(text + at, sizeof text - size_t(at), "%s%.0f", c ? " " : "",
                                                split[c] * share / splitSum);
                        at += std::snprintf(text + at, sizeof text - size_t(at), "]");
                    }
                    if (readCount)
                        std::snprintf(text + at, sizeof text - size_t(at), " r%llu %lluK %.0fms",
                                      (unsigned long long)readCount, (unsigned long long)readKb, readMs);
                    shown.push_back({ share, text });
                }
                slot.cpu = cpu;
                for (int c = 0; c < kCores; c++) { slot.onBefore[c] = on[c]; slot.kernel[c] = kernel[c]; }
                slot.readTicksBefore = readTicks;
                slot.readBytesBefore = readBytes;
                slot.readsBefore = reads;
            }
            if (kernelAny && !kernelSaid)
            {
                kernelSaid = true;
                kernelSplit = kernelAddsUp;
                std::fprintf(stderr, "%s[i] cores: the kernel's count of a thread's time by core %s: the cores shown are"
                             " %s\n", mw2log::Stamp(), kernelAddsUp ? "adds up" : "does not add up",
                             kernelAddsUp ? "the kernel's" : "where the thread's own marks found it");
            }
            std::sort(shown.begin(), shown.end(), [](const Shown& a, const Shown& b) { return a.share > b.share; });

            // The card's reads and the film's.
            const uint64_t reads = g_reads.exchange(0), readBytes = g_readBytes.exchange(0),
                           readTicks = g_readTicks.exchange(0);
            const uint32_t most = g_readingMost.exchange(g_reading.load(std::memory_order_relaxed));
            const uint64_t filmReads = g_filmReads.exchange(0), filmTicks = g_filmReadTicks.exchange(0),
                           filmMost = g_filmReadMost.exchange(0), filmAhead = g_filmAhead.exchange(0);
            const uint64_t steps = g_steps.exchange(0), decodeUs = g_decodeUs.exchange(0);

            std::string line = "cores: busy";
            char part[160];
            for (int c = 0; c < kCores; c++)
            {
                std::snprintf(part, sizeof part, " %.0f", busy[c]);
                line += part;
            }
            line += " | ours";
            for (int c = 0; c < kCores; c++)
            {
                std::snprintf(part, sizeof part, " %.0f", ours[c]);
                line += part;
            }
            std::snprintf(part, sizeof part, " +%.0f unplaced = %.0f%%", unplaced, all);
            line += part;
            std::snprintf(part, sizeof part,
                          " | card %llu reads %.1f MB %.0f ms, %u at once; film %llu reads %.0f ms (longest %.0f), %llu from"
                          " memory",
                          (unsigned long long)reads, double(readBytes) / 1048576.0, Ms(readTicks), unsigned(most),
                          (unsigned long long)filmReads, Ms(filmTicks), Ms(filmMost), (unsigned long long)filmAhead);
            line += part;
            std::snprintf(part, sizeof part, " | film %s%llu steps%s", loadboost::SoundMovieOpen() ? "open, " : "",
                          (unsigned long long)steps, loadboost::Raised() ? ", raised" : "");
            line += part;
            if (steps)
            {
                std::snprintf(part, sizeof part, " (decode %.1f ms)", double(decodeUs) / 1000.0 / double(steps));
                line += part;
            }
            line += " |";
            for (const Shown& s : shown) line += " " + s.text + ";";
            std::fprintf(stderr, "%s[i] %s\n", mw2log::Stamp(), line.c_str());
        }
    }
}

void horizon::CoreTraceStart()
{
    static const bool on = diag::Flag("MW2_CORE_TRACE");
    if (!on || g_on.exchange(true)) return;
    u64 mask = 0;
    if (R_FAILED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0))) mask = 0b111;
    int meters = 0;
    for (int c = 0; c < kCores; c++)
    {
        if (!(mask & (1u << c))) continue;
        // 0x1C, the NPDM's highest: a few microseconds four times a second.
        if (R_SUCCEEDED(threadCreate(&g_meters[c], Meter, reinterpret_cast<void*>(uintptr_t(c)), nullptr, 0x10000,
                                     0x1C, c)) &&
            R_SUCCEEDED(threadStart(&g_meters[c])))
            meters++;
    }
    std::thread(Log).detach();
    LOGI("cores: MW2_CORE_TRACE=1: a `cores:` line a second, each core's busy share (every process's) from %d meter"
         " threads, the game's threads' shares, cores, priorities and masks, and the card's reads", meters);
}

void horizon::CoreTraceThread(const char* name)
{
    // Every registered thread has a place, whether or not the trace runs: a
    // thread registered before the switches were read is still seen.
    const uint32_t index = g_used.fetch_add(1, std::memory_order_acq_rel);
    if (index >= kSlots) return;
    Slot& slot = g_slots[index];
    slot.handle = threadGetCurHandle();
    slot.guest = GuestId(name);
    std::snprintf(slot.name, sizeof slot.name, "%s", name);
    u64 cpu = 0;
    if (R_SUCCEEDED(svcGetInfo(&cpu, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, UINT64_MAX))) t_markCpu = cpu;
    t_slot = &slot;
    slot.live.store(true, std::memory_order_release);
}

void horizon::CoreTraceThreadEnded()
{
    if (Slot* slot = t_slot) slot->live.store(false, std::memory_order_release);
    t_slot = nullptr;
}

void horizon::CoreTraceNamed(uint32_t guest, const char* name)
{
    if (!guest || !name) return;
    std::lock_guard held(g_namesLock);
    g_names[guest] = name;
}

void horizon::CoreTraceMark()
{
    Slot* slot = t_slot;
    if (!slot || !g_on.load(std::memory_order_relaxed)) return;
    const uint64_t now = armGetSystemTick();
    if (now - t_markAt < kMarkTicks) return;
    t_markAt = now;
    u64 cpu = 0;
    if (R_FAILED(svcGetInfo(&cpu, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, UINT64_MAX))) return;
    const uint32_t core = svcGetCurrentProcessorNumber() & (kCores - 1);
    if (cpu > t_markCpu) slot->on[core].fetch_add(cpu - t_markCpu, std::memory_order_relaxed);
    t_markCpu = cpu;
}

uint64_t horizon::CoreTraceReadBegin()
{
    if (!g_on.load(std::memory_order_relaxed)) return 0;
    const uint32_t now = g_reading.fetch_add(1, std::memory_order_relaxed) + 1;
    uint32_t most = g_readingMost.load(std::memory_order_relaxed);
    while (now > most && !g_readingMost.compare_exchange_weak(most, now, std::memory_order_relaxed)) {}
    return armGetSystemTick();
}

void horizon::CoreTraceReadEnd(uint64_t began, uint64_t bytes, int film)
{
    if (!began) return;
    const uint64_t took = armGetSystemTick() - began;
    g_reading.fetch_sub(1, std::memory_order_relaxed);
    if (film == 2)
    {
        g_filmAhead.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    g_reads.fetch_add(1, std::memory_order_relaxed);
    g_readBytes.fetch_add(bytes, std::memory_order_relaxed);
    g_readTicks.fetch_add(took, std::memory_order_relaxed);
    if (Slot* slot = t_slot)
    {
        slot->reads.fetch_add(1, std::memory_order_relaxed);
        slot->readBytes.fetch_add(bytes, std::memory_order_relaxed);
        slot->readTicks.fetch_add(took, std::memory_order_relaxed);
    }
    if (film == 1)
    {
        g_filmReads.fetch_add(1, std::memory_order_relaxed);
        g_filmReadTicks.fetch_add(took, std::memory_order_relaxed);
        uint64_t most = g_filmReadMost.load(std::memory_order_relaxed);
        while (took > most && !g_filmReadMost.compare_exchange_weak(most, took, std::memory_order_relaxed)) {}
    }
}

void horizon::CoreTraceStep(double decodeMs)
{
    if (!g_on.load(std::memory_order_relaxed)) return;
    g_steps.fetch_add(1, std::memory_order_relaxed);
    g_decodeUs.fetch_add(uint64_t(std::max(0.0, decodeMs) * 1000.0), std::memory_order_relaxed);
}

int horizon::CoreTraceCore()
{
    return g_on.load(std::memory_order_relaxed) ? int(svcGetCurrentProcessorNumber() & (kCores - 1)) : -1;
}

// The rest of a long callback's time is not "ready and not run" alone, as this
// line said up to 7 Dec: a sleep for a lock of the host's (stdio's, malloc's)
// or in a request to a system service is counted by none of the three, and
// in the second mission's loading film that was all of it (MW2_MIXER_TRACE).
void horizon::CoreTraceMixer(int began, uint64_t tookNs, uint64_t cpuNs, uint64_t waitNs, uint64_t otherNs)
{
    if (began < 0 || tookNs < 20'000'000ull) return;
    const uint64_t accounted = cpuNs + waitNs + otherNs;
    std::fprintf(stderr,
                 "%s[i] cores: the mixer's callback took %.1f ms: %.1f on a core, %.1f waiting for the title's objects,"
                 " %.1f in its spin locks, delays and the decoder's lock, %.1f off its core otherwise (ready and not"
                 " run, or asleep in a host lock or a system request; MW2_MIXER_TRACE says which); begun on core %d,"
                 " ended on core %u\n",
                 mw2log::Stamp(), double(tookNs) / 1e6, double(cpuNs) / 1e6, double(waitNs) / 1e6,
                 double(otherNs) / 1e6, double(tookNs > accounted ? tookNs - accounted : 0) / 1e6, began,
                 unsigned(svcGetCurrentProcessorNumber() & (kCores - 1)));
}

bool horizon::ThreadLabel(uint32_t handle, char* out, size_t size)
{
    const uint32_t used = std::min(g_used.load(std::memory_order_acquire), kSlots);
    for (uint32_t i = 0; i < used; i++)
    {
        const Slot& slot = g_slots[i];
        if (slot.handle != handle || !slot.live.load(std::memory_order_acquire)) continue;
        std::snprintf(out, size, "%s", Label(slot, i).c_str());
        return true;
    }
    return false;
}
#else
void horizon::CoreTraceStart() {}
void horizon::CoreTraceThread(const char*) {}
void horizon::CoreTraceThreadEnded() {}
void horizon::CoreTraceNamed(uint32_t, const char*) {}
void horizon::CoreTraceMark() {}
uint64_t horizon::CoreTraceReadBegin() { return 0; }
void horizon::CoreTraceReadEnd(uint64_t, uint64_t, int) {}
void horizon::CoreTraceStep(double) {}
int horizon::CoreTraceCore() { return -1; }
void horizon::CoreTraceMixer(int, uint64_t, uint64_t, uint64_t, uint64_t) {}
bool horizon::ThreadLabel(uint32_t, char*, size_t) { return false; }
#endif
