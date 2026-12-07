// crash.h for Horizon: the CPU exceptions exception_entry.S hands over, the
// thread registry the report reads, and the watchdog.
#include "../crash.h"
#include "horizon.h"
#include "home.h"
#include "core3_switch.h"
#if defined(__SWITCH2__)
extern "C" {
#include <switch2/memory/heap.h>
}
#endif
#include "../diagnostics.h"
#include "../gpu/gpu.h"
#include "../gpu/internal.h"
#include "../gpu/vulkan/pipeline.h"
#include "../gpu/vulkan/renderer.h"
#include "../gpu/vulkan/texture_cache.h"
#include "../hang_marks.h"
#include "../guest_memory.h"
#include "../heap_owner.h"
#include "../kernel/kernel.h"
#include "../log.h"
#include "../platform.h"
#include "../report.h"
#include <ppc_config.h>

#include <switch.h>

#include <malloc.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

extern "C" char _start[];
extern "C" char __start__[];
extern "C" char __end__[];
extern "C" char __rodata_start[];
// libsysbase's sbrk hands out the heap libnx set up between these.
extern "C" char* fake_heap_start;
extern "C" char* fake_heap_end;

// gpu/vulkan/presenter.h, without the Vulkan headers beside <switch.h>.
namespace vk { uint64_t PresentedFrames(); }

uint64_t horizon::HeapFree()
{
#if defined(__SWITCH2__)
    // libounce's malloc is mimalloc (switch2/memory/heap.h): mallinfo and
    // newlib's heap variables do not describe it.
    return heapGetFreeSize();
#else
    // malloc's free pieces, what lies between its end and the zone of large
    // pieces (fake_heap_end is where that begins), and what is free inside
    // the zone.
    const struct mallinfo heap = mallinfo();
    const size_t total = size_t(fake_heap_end - fake_heap_start);
    return size_t(heap.fordblks) + (total > size_t(heap.arena) ? total - size_t(heap.arena) : 0) +
           HeapZoneFree();
#endif
}

namespace
{
    // In the game's folder (home.h), worked out by crash::Install: a fault
    // handler only reads them.
    const char* CrashFile() { static const char* const path = home::At("crash.txt"); return path; }
    const char* ExitFile() { static const char* const path = home::At("exit.txt"); return path; }
    const char* ProfileFile() { static const char* const path = home::At("profile.txt"); return path; }

    // Set once the game is shutting down: its frames stop on purpose then, and
    // the heartbeat's stall report would only hold up the shutdown's writes.
    std::atomic<bool> g_ending{ false };

    std::mutex g_threadsLock;
    std::deque<std::string> g_names;
    thread_local const char* t_name = nullptr;
    struct Registered { const char* name; Handle handle; };
    std::deque<Registered> g_handles;

    // Each registered thread's share of one core over `ms`: a thread stuck in
    // a wait reads 0%, one going round a loop reads near 100%.
    void ReportThreadTimes(unsigned ms)
    {
        std::vector<Registered> threads;
        {
            std::lock_guard g(g_threadsLock);
            threads.assign(g_handles.begin(), g_handles.end());
        }
        std::vector<u64> before(threads.size(), ~0ull);
        for (size_t i = 0; i < threads.size(); i++)
            if (R_FAILED(svcGetInfo(&before[i], InfoType_ThreadTickCount, threads[i].handle, ~0ull)))
                before[i] = ~0ull;
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        const double ticks = double(armGetSystemTickFreq()) * ms / 1000.0;
        for (size_t i = 0; i < threads.size(); i++)
        {
            u64 after = 0;
            if (before[i] == ~0ull ||
                R_FAILED(svcGetInfo(&after, InfoType_ThreadTickCount, threads[i].handle, ~0ull)))
                continue;
            s32 priority = -1, ideal = -9;
            u64 mask = 0;
            svcGetThreadPriority(&priority, threads[i].handle);
            svcGetThreadCoreMask(&ideal, &mask, threads[i].handle);
            std::fprintf(stderr, "%s[w] cpu: %-28s %5.1f%%  priority 0x%X, cores %llX\n", mw2log::Stamp(),
                         threads[i].name, double(after - before[i]) * 100.0 / ticks, unsigned(priority),
                         (unsigned long long)mask);
        }
    }

    // With MW2_REPORT, a line a heartbeat: what the cores did since the one
    // before. A core's idle time is the kernel's, which tells it only to a
    // thread on that core, so this thread goes to each core in turn for the
    // moment the question takes -- one priority above the runtime's threads
    // for those moments, or on the ring consumer's core it would stand
    // behind the consumer until that waited, and behind one that never
    // does this thread's stall report would never come. Each thread's time
    // is asked by its handle, core by core, and a registered one's priority
    // with it; the threads the process made that nobody registered (the
    // driver's, the network's, the timers') are summed as its unnamed ones
    // (horizon::CreatedThreads). What is then neither idle nor a thread of
    // this process went to another program, and the figures in brackets say
    // on which core: the system's programs keep to core 3.
    struct CoreShares
    {
        u64 idle[4]{}, idleAt[4]{};
        bool idleRead[4]{};
        std::map<Handle, std::array<u64, 5>> ticks;   // on each core, then on all of them
        u64 ticksAt = 0;

        void Line()
        {
            u64 process = 0, mask = 0;
            s32 ideal = -1, own = 0x2C;
            if (R_FAILED(svcGetInfo(&process, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)) ||
                R_FAILED(svcGetThreadCoreMask(&ideal, &mask, CUR_THREAD_HANDLE)) || !mask ||
                R_FAILED(svcGetThreadPriority(&own, CUR_THREAD_HANDLE)))
                return;
            svcSetThreadPriority(CUR_THREAD_HANDLE, std::min<s32>(own, 0x2B));
            char cores[64] = "";
            int length = 0;
            double busy[4]{};    // of each core read, in % of it
            bool whole = true;   // every core the process has was read now and the last time
            for (int core = 0; core < 4; core++)
            {
                if (!(process & (1ull << core))) continue;
                u64 now = 0;
                const bool got = R_SUCCEEDED(svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, u32(1) << core)) &&
                                 R_SUCCEEDED(svcGetInfo(&now, InfoType_IdleTickCount, INVALID_HANDLE, ~0ull));
                const u64 at = armGetSystemTick();
                if (got && idleRead[core] && at > idleAt[core] && now >= idle[core])
                {
                    const double share =
                        std::min(100.0, 100.0 * double(now - idle[core]) / double(at - idleAt[core]));
                    busy[core] = 100.0 - share;
                    length += std::snprintf(cores + length, sizeof cores - size_t(length), " %.0f", share);
                }
                else
                {
                    whole = false;
                    length += std::snprintf(cores + length, sizeof cores - size_t(length), " -");
                }
                if (got) { idle[core] = now; idleAt[core] = at; idleRead[core] = true; }
            }
            // Back to the cores it had (its ideal core is one of them) and to its priority.
            svcSetThreadCoreMask(CUR_THREAD_HANDLE, ideal, u32(mask));
            svcSetThreadPriority(CUR_THREAD_HANDLE, own);

            // The registered threads by name, then every other the process made.
            struct Asked { Handle handle; const char* name; };
            std::vector<Asked> threads;
            {
                std::lock_guard g(g_threadsLock);
                for (const Registered& thread : g_handles) threads.push_back({ thread.handle, thread.name });
            }
            std::vector<uint32_t> created;
            horizon::CreatedThreads(created);
            for (const uint32_t handle : created)
                if (std::none_of(threads.begin(), threads.end(), [&](const Asked& t) { return t.handle == handle; }))
                    threads.push_back({ Handle(handle), nullptr });

            const u64 at = armGetSystemTick();
            const double span = ticksAt && at > ticksAt ? double(at - ticksAt) : 0.0;
            struct Share { double percent; const char* name; s32 priority; };
            std::vector<Share> shares;
            double all = 0, unnamed = 0, ours[4]{}, unnamedOn[4]{};
            // A kernel that keeps a thread's time by core says so here: Atmosphere's
            // answers nothing for one core, and the brackets are then left out.
            bool byCore = false;
            std::map<Handle, std::array<u64, 5>> read;
            for (const Asked& thread : threads)
            {
                std::array<u64, 5> now{};
                if (R_FAILED(svcGetInfo(&now[4], InfoType_ThreadTickCount, thread.handle, ~0ull)))
                    continue;   // ended, and its handle closed
                for (size_t core = 0; core < 4; core++)
                    if (R_FAILED(svcGetInfo(&now[core], InfoType_ThreadTickCount, thread.handle, u64(core))))
                        now[core] = 0;
                read[thread.handle] = now;
                const auto before = ticks.find(thread.handle);
                // A handle's number given to a newer thread counts from nothing.
                if (span <= 0 || before == ticks.end() || before->second[4] > now[4]) continue;
                const double percent = 100.0 * double(now[4] - before->second[4]) / span;
                for (size_t core = 0; core < 4; core++)
                {
                    if (now[core] <= before->second[core]) continue;
                    const double on = 100.0 * double(now[core] - before->second[core]) / span;
                    byCore = true;
                    ours[core] += on;
                    if (!thread.name) unnamedOn[core] += on;
                }
                all += percent;
                if (!thread.name) { unnamed += percent; continue; }
                if (percent < 2.0) continue;
                s32 priority = -1;
                svcGetThreadPriority(&priority, thread.handle);
                shares.push_back({ percent, thread.name, priority });
            }
            ticks = std::move(read);
            ticksAt = at;
            if (span <= 0) return;
            std::sort(shares.begin(), shares.end(), [](const Share& a, const Share& b) { return a.percent > b.percent; });
            std::string list;
            for (size_t i = 0; i < shares.size() && i < 14; i++)
            {
                char one[96];
                // "guest thread 12 (routine 8228B2C8)" is guest thread 12 here.
                const char* end = std::strstr(shares[i].name, " (routine");
                std::snprintf(one, sizeof one, "%s%.*s %.0f at 0x%X", i ? ", " : "",
                              int(end ? end - shares[i].name : std::strlen(shares[i].name)), shares[i].name,
                              shares[i].percent, unsigned(shares[i].priority));
                list += one;
            }
            const double others = std::max(0.0, busy[0] + busy[1] + busy[2] + busy[3] - all);
            char each[64] = "", rest[224] = "";
            if (byCore)
                std::snprintf(each, sizeof each, " (%.0f %.0f %.0f %.0f on each)", ours[0], ours[1], ours[2], ours[3]);
            if (whole && byCore)
                std::snprintf(rest, sizeof rest, "; its unnamed threads %.0f (%.0f %.0f %.0f %.0f); other programs"
                              " %.0f (%.0f %.0f %.0f %.0f)",
                              unnamed, unnamedOn[0], unnamedOn[1], unnamedOn[2], unnamedOn[3], others,
                              std::max(0.0, busy[0] - ours[0]), std::max(0.0, busy[1] - ours[1]),
                              std::max(0.0, busy[2] - ours[2]), std::max(0.0, busy[3] - ours[3]));
            else if (whole)
                std::snprintf(rest, sizeof rest, "; its unnamed threads %.0f; other programs %.0f", unnamed, others);
            std::fprintf(stderr, "%s[i] cores: idle%s%% of the time over %.1f s; this game's threads %.0f%% of a"
                         " core%s: %s%s\n",
                         mw2log::Stamp(), cores, span / double(armGetSystemTickFreq()), all, each, list.c_str(), rest);
        }
    };

    // The report goes to the log, which is stderr when MW2_LOG_FILE is set, and
    // to a file of its own beside it either way: without a log there is no
    // console to have printed it to.
    FILE* g_report = nullptr;

    void Line(const char* format, ...)
    {
        char text[512];
        va_list args;
        va_start(args, format);
        std::vsnprintf(text, sizeof text, format, args);
        va_end(args);
        std::fputs(text, stderr);
        if (g_report) std::fputs(text, g_report);
    }

    const char* Kind(uint32_t type, uint32_t esr)
    {
        switch (type)
        {
        case ThreadExceptionDesc_InstructionAbort: return "instruction abort";
        case ThreadExceptionDesc_MisalignedPC:     return "misaligned pc";
        case ThreadExceptionDesc_MisalignedSP:     return "misaligned sp";
        case ThreadExceptionDesc_SError:           return "SError";
        case ThreadExceptionDesc_BadSVC:           return "bad svc";
        case ThreadExceptionDesc_Trap:             return "trap";
        default: break;
        }
        switch (esr >> 26)
        {
        case 0x24: return "data abort";
        case 0x22: return "misaligned pc";
        case 0x26: return "misaligned sp";
        case 0x3C: return "brk (a guest trap: an assert inside the title fired)";
        case 0x00: return "undefined instruction";
        default:   return "exception";
        }
    }

    // What the program's address is as `addr2line -e aw.elf` wants it. crt0's
    // _start is the program's first byte and moves with it; __start__ and
    // __end__ are absolute in an NRO's link and do not, but they are still as
    // far apart as the program is long.
    uintptr_t Program(uintptr_t address)
    {
        const auto start = reinterpret_cast<uintptr_t>(_start);
        const auto size = reinterpret_cast<uintptr_t>(__end__) - reinterpret_cast<uintptr_t>(__start__);
        return address >= start && address - start < size ? address - start : 0;
    }

    // Whether 16 bytes at `address` can be read without faulting again here.
    bool Readable(uintptr_t address)
    {
        if (!address || (address & 7)) return false;
        MemoryInfo info{};
        u32 page = 0;
        if (R_FAILED(svcQueryMemory(&info, &page, address))) return false;
        return (info.perm & Perm_R) && address + 16 <= info.addr + info.size;
    }

    void Frame(int depth, uintptr_t address)
    {
        if (const uintptr_t offset = Program(address))
            Line("[E]   #%02d %016lx  aw+%lx\n", depth, (unsigned long)address, (unsigned long)offset);
        else
            Line("[E]   #%02d %016lx\n", depth, (unsigned long)address);
    }

    // Every registered thread's registers, each paused only for as long as it
    // takes to copy them -- a thread paused while it holds stderr's lock
    // would hang the printing -- and then the frame-pointer chains, printed
    // once all of them run again. For `addr2line -e aw.elf`.
    void DumpThreadStacks()
    {
        std::vector<Registered> threads;
        {
            std::lock_guard g(g_threadsLock);
            threads.assign(g_handles.begin(), g_handles.end());
        }
        if (const volatile uint32_t* word = hang::g_poolLock.load())
            Line("%s[E] texture readers' mutex word %08x\n", mw2log::Stamp(), unsigned(*word));
        for (const Registered& t : threads)
        {
            s32 priority = -1, ideal = -9;
            u64 mask = 0;
            svcGetThreadPriority(&priority, t.handle);
            svcGetThreadCoreMask(&ideal, &mask, t.handle);
            Line("%s[E] thread \"%s\": handle %08x priority %d ideal core %d mask %llx\n", mw2log::Stamp(),
                 t.name, unsigned(t.handle), int(priority), int(ideal), (unsigned long long)mask);
        }
        std::vector<ThreadContext> contexts(threads.size());
        std::vector<bool> got(threads.size(), false);
        for (size_t i = 0; i < threads.size(); i++)
        {
            if (threads[i].handle == threadGetCurHandle()) continue;
            if (R_FAILED(svcSetThreadActivity(threads[i].handle, ThreadActivity_Paused))) continue;
            got[i] = R_SUCCEEDED(svcGetThreadContext3(&contexts[i], threads[i].handle));
            svcSetThreadActivity(threads[i].handle, ThreadActivity_Runnable);
        }
        for (size_t i = 0; i < threads.size(); i++)
        {
            if (!got[i]) continue;
            const ThreadContext& c = contexts[i];
            Line("%s[E] ---- stack of \"%s\": pc %016lx (aw+%lx) lr %016lx (aw+%lx) sp %016lx\n",
                 mw2log::Stamp(), threads[i].name, (unsigned long)c.pc.x, (unsigned long)Program(c.pc.x),
                 (unsigned long)c.lr, (unsigned long)Program(c.lr), (unsigned long)c.sp);
            uintptr_t fp = c.fp;
            for (int depth = 0; depth < 24 && Readable(fp); depth++)
            {
                const auto* record = reinterpret_cast<const uintptr_t*>(fp);
                if (!record[1]) break;
                Frame(depth, record[1]);
                if (record[0] <= fp) break;
                fp = record[0];
            }
        }
        std::fflush(stderr);
    }

    // MW2_PROFILE=<ms>: every registered thread's pc that often, each thread
    // paused only while its registers are copied. One in a system call shows
    // the instruction after its svc, which says what it waits in; the two
    // frames above, from the frame-pointer chain, say who asked. The counts go
    // to sdmc:/aw-nx/profile.txt with each MW2_REPORT_EVERY report, as
    // program offsets for `addr2line -e aw.elf`. A thread resumed goes to the
    // back of its priority's queue, a time slice Horizon would not otherwise
    // give: the frame rate under the profiler is not quite the one without.
    //
    // Mesa is built without frame pointers, so the frame records skip its
    // callers: `at` holds kFrames of them and then up to kScanned return
    // addresses found on the stack itself (words just past a BL or BLR in the
    // program's code), which reach past Mesa to the runtime that called it.
    constexpr int kFrames = 4, kScanned = 16;
    struct Sample
    {
        uint64_t pc, lr;
        std::array<uint64_t, kFrames + kScanned> at;
        uint32_t svc;   // ~0u: running
        const char* mark;   // the consumer's or the recorder's hang mark, for those two
        bool operator<(const Sample& o) const
        {
            return std::tie(pc, lr, at, svc, mark) < std::tie(o.pc, o.lr, o.at, o.svc, o.mark);
        }
    };

    bool ReturnAddress(uintptr_t word)
    {
        const auto start = reinterpret_cast<uintptr_t>(_start);
        const auto end = reinterpret_cast<uintptr_t>(__rodata_start);
        if ((word & 3) || word < start + 4 || word >= end) return false;
        const uint32_t insn = *reinterpret_cast<const uint32_t*>(word - 4);
        return (insn & 0xFC000000u) == 0x94000000u || (insn & 0xFFFFFC1Fu) == 0xD63F0000u;
    }
    struct Profiled { const char* name; std::map<Sample, uint32_t> samples; uint32_t total = 0; };
    std::mutex g_profileLock;
    std::map<Handle, Profiled> g_profile;

    void Profile(unsigned ms)
    {
        svcSetThreadPriority(CUR_THREAD_HANDLE, 0x2A);
        const Handle self = threadGetCurHandle();
        std::vector<Registered> threads;
        std::vector<std::pair<size_t, Sample>> taken;
        for (;;)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            {
                std::lock_guard g(g_threadsLock);
                threads.assign(g_handles.begin(), g_handles.end());
            }
            taken.clear();
            for (size_t i = 0; i < threads.size(); i++)
            {
                if (threads[i].handle == self) continue;
                if (R_FAILED(svcSetThreadActivity(threads[i].handle, ThreadActivity_Paused))) continue;
                ThreadContext c{};
                const bool got = R_SUCCEEDED(svcGetThreadContext3(&c, threads[i].handle));
                Sample s{ Program(c.pc.x), Program(c.lr), {}, ~0u, nullptr };
                const char* name = threads[i].name;
                if (name && !std::strcmp(name, "gpu ring consumer")) s.mark = hang::g_at[hang::kConsumer].load();
                else if (name && !std::strcmp(name, "recorder")) s.mark = hang::g_at[hang::kRecorder].load();
                if (got)
                {
                    // Nothing that could take a lock while the thread is paused:
                    // its code and its own stack, as far as the mapping goes.
                    if (s.pc >= 4)
                    {
                        const uint32_t insn = *reinterpret_cast<const uint32_t*>(c.pc.x - 4);
                        if ((insn & 0xFFE0001Fu) == 0xD4000001u) s.svc = (insn >> 5) & 0xFFFF;
                    }
                    uintptr_t fp = c.fp;
                    for (int depth = 0; depth < kFrames && Readable(fp); depth++)
                    {
                        const auto* record = reinterpret_cast<const uintptr_t*>(fp);
                        s.at[depth] = Program(record[1]);
                        if (record[0] <= fp) break;
                        fp = record[0];
                    }
                    MemoryInfo stack{};
                    u32 page = 0;
                    if (!(c.sp & 7) && R_SUCCEEDED(svcQueryMemory(&stack, &page, c.sp)) && (stack.perm & Perm_R))
                    {
                        const uintptr_t end = std::min<uintptr_t>(stack.addr + stack.size, c.sp + 8192);
                        int found = 0;
                        for (uintptr_t at = c.sp; at + 8 <= end && found < kScanned; at += 8)
                        {
                            const uintptr_t word = *reinterpret_cast<const uintptr_t*>(at);
                            if (ReturnAddress(word)) s.at[kFrames + found++] = Program(word);
                        }
                    }
                }
                svcSetThreadActivity(threads[i].handle, ThreadActivity_Runnable);
                if (got) taken.push_back({ i, s });
            }
            std::lock_guard g(g_profileLock);
            for (const auto& [i, s] : taken)
            {
                Profiled& p = g_profile[threads[i].handle];
                p.name = threads[i].name;
                p.samples[s]++;
                p.total++;
            }
        }
    }

    // The samples since the last report, appended, and then forgotten.
    void WriteProfile()
    {
        std::map<Handle, Profiled> profile;
        {
            std::lock_guard g(g_profileLock);
            profile.swap(g_profile);
        }
        if (profile.empty()) return;
        FILE* out = std::fopen(ProfileFile(), "a");
        if (!out) return;
        std::fprintf(out, "== %s\n", mw2log::Stamp());
        for (const auto& [handle, p] : profile)
        {
            std::fprintf(out, "T %08x %u %s\n", unsigned(handle), p.total, p.name);
            for (const auto& [s, n] : p.samples)
            {
                std::fprintf(out, "%u %d %lx %lx", n, s.svc == ~0u ? -1 : int(s.svc), (unsigned long)s.pc,
                             (unsigned long)s.lr);
                for (uint64_t a : s.at) std::fprintf(out, " %lx", (unsigned long)a);
                if (s.mark) std::fprintf(out, " |%s", s.mark);
                std::fputc('\n', out);
            }
        }
        std::fclose(out);
    }

    void Report(uint32_t type, const ThreadExceptionFrameA64& frame, const uint64_t* saved)
    {
        g_report = std::fopen(CrashFile(), "w");
        const uint8_t* base = guest::Base();
        const auto far = static_cast<uintptr_t>(frame.far);
        Line("\n[E] ---- guest fault: %s (type %x, esr %08x) on thread \"%s\" ----\n", Kind(type, frame.esr),
             type, frame.esr, t_name ? t_name : "?");
        Line("[E] last step: %s\n", crash::LastStep());
        Line("[E] pc %016lx (aw+%lx)  lr %016lx (aw+%lx)  sp %016lx\n", (unsigned long)frame.elr_el1,
             (unsigned long)Program(frame.elr_el1), (unsigned long)frame.lr, (unsigned long)Program(frame.lr),
             (unsigned long)frame.sp);
        if ((frame.esr >> 26) == 0x24 || (frame.esr >> 26) == 0x20)
        {
            if (base && far >= uintptr_t(base) && far < uintptr_t(base) + 0x100000000ull)
                Line("[E] guest address %08lx (%s)\n", (unsigned long)(far - uintptr_t(base)),
                     (frame.esr & (1u << 6)) ? "write" : "read");
            else
                Line("[E] host address %016lx, outside the guest space (%s)\n", (unsigned long)far,
                     (frame.esr & (1u << 6)) ? "write" : "read");
        }
        for (int i = 0; i < 9; i++)
            Line("[E] x%-2d %016lx%s", i, (unsigned long)frame.cpu_gprs[i], (i % 3 == 2) ? "\n" : "  ");
        for (int i = 9; i <= 29; i++)
            Line("[E] x%-2d %016lx%s", i, (unsigned long)saved[i - 9], (i % 3 == 2) ? "\n" : "  ");
        Line("\n[E] ---- backtrace ----\n");
        Frame(0, frame.elr_el1);
        Frame(1, frame.lr);
        uintptr_t fp = saved[29 - 9];
        for (int depth = 2; depth < 40 && Readable(fp); depth++)
        {
            const auto* record = reinterpret_cast<const uintptr_t*>(fp);
            if (!record[1]) break;
            Frame(depth, record[1]);
            if (record[0] <= fp) break;
            fp = record[0];
        }
        std::fflush(stderr);
        if (g_report) { std::fclose(g_report); g_report = nullptr; }
    }

    void Watchdog(unsigned seconds)
    {
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        LOGE("watchdog: %u seconds are up", seconds);
        kernel::ReportWaits();
        crash::OnFault();
        std::exit(5);
    }
}

// From exception_entry.S, on its own stack, on the thread that faulted. True:
// go on from the frame.
extern "C" bool aw_nx_exception(uint32_t type, ThreadExceptionFrameA64* frame, const uint64_t* saved)
{
    const uint32_t ec = frame->esr >> 26;
    const uint32_t status = frame->esr & 0x3F;
    // A translation fault -- nothing mapped there -- inside the guest's space:
    // the guest touching a page for the first time.
    if (ec == 0x24 && status >= 0x04 && status <= 0x07 &&
        guest::CommitOnTouch(reinterpret_cast<const void*>(frame->far)))
        return true;

    // The process ends when this returns (exception_entry.S): the clocks are
    // given back before the report, which reads memory that may fault again,
    // and the log's lines held in memory go to the card before the report's
    // and with them (switch/log_switch.cpp).
    horizon::RestoreClocks();
    horizon::LogDirect();
    Report(type, *frame, saved);
    crash::OnFault();
    horizon::LogDirect();
    return false;
}

void crash::Install()
{
    CrashFile();
    ExitFile();
    ProfileFile();
    horizon::CoreTraceStart();
    horizon::MixerTraceStart();
    if (const unsigned seconds = unsigned(diag::Number("MW2_WATCHDOG")))
    {
        LOGI("watchdog armed for %u seconds", seconds);
        std::thread(Watchdog, seconds).detach();
    }
    if (const unsigned ms = unsigned(diag::Number("MW2_PROFILE")))
    {
        LOGI("profiling every registered thread every %u ms into %s", ms, ProfileFile());
        std::thread(Profile, ms).detach();
    }
    // MW2_HEARTBEAT=<ms>: a line that often, so a process that vanishes
    // without a word can at least be timed against what it was doing.
    if (const unsigned ms = unsigned(diag::Number("MW2_HEARTBEAT")))
    {
        // MW2_REPORT_EVERY=<s>: the GPU's counters and each thread's share of
        // a core that often, for where a slow scene's time goes.
        const unsigned every = unsigned(diag::Number("MW2_REPORT_EVERY"));
        std::thread([ms, every] {
            uint64_t lastPresented = 0, lastSwapped = 0;
            const bool shares = report::On();
            CoreShares cores;
            unsigned stalled = 0;
            bool reported = false;
            auto lastReport = std::chrono::steady_clock::now();
            for (unsigned beat = 1;; beat++)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(ms));
                // Every half minute in a diagnostics build: the threads running and what a
                // thread's start needs (horizon::LogThreads). A start that fails logs it always.
                if constexpr (diag::kOn)
                    if (beat % 6 == 0)
                    {
                        horizon::LogThreads("every 30 s");
                        horizon::LogHeap();
                    }
                horizon::HeapTick();
                if (shares) cores.Line();
                if (every && std::chrono::steady_clock::now() - lastReport >= std::chrono::seconds(every))
                {
                    lastReport = std::chrono::steady_clock::now();
                    gpu::Report();
                    ReportThreadTimes(1000);
                    WriteProfile();
                }
                u64 used = 0;
                svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
                // The process takes all of its memory at the start, so what
                // is left is the heap's.
                const size_t heapFree = size_t(horizon::HeapFree());
                const uint64_t presented = vk::PresentedFrames();
                const uint64_t swapped = gpu::FrameCount();
                // Past the log's repeat counting: every beat is wanted, as a
                // frame rate over the run.
                // And who holds the heap: the texture cache's blocks (in use),
                // its images alone and its staging, the pipelines made (found
                // in the cache / compiled), each of which the driver keeps
                // shaders for, and what the renderer keeps of its shaders and
                // pipelines.
                const vk::textures::Memory textures = vk::textures::MemoryHeld();
                uint64_t found = 0, compiled = 0;
                vk::pipeline::PipelinesMade(found, compiled);
                const vk::renderer::Held held = vk::renderer::HeldNow();
                std::fprintf(stderr, "%s[i] heartbeat %u: %.1f fps, %.1f swaps/s, %llu MB in use, %zu MB of the heap"
                             " free, last step %s; textures %llu MB of blocks (%llu in use), %llu alone, staging %llu"
                             " MB, %llu reads refused; pipelines %llu found, %llu compiled; shaders %llu handed over,"
                             " %llu waiting for a draw, %llu let go of, %llu drawn; %llu pipelines, %llu replaced\n",
                             mw2log::Stamp(), beat, double(presented - lastPresented) * 1000.0 / ms,
                             double(swapped - lastSwapped) * 1000.0 / ms, (unsigned long long)(used >> 20),
                             heapFree >> 20, crash::LastStep(), (unsigned long long)(textures.blockBytes >> 20),
                             (unsigned long long)(textures.blockUsed >> 20),
                             (unsigned long long)(textures.aloneBytes >> 20),
                             (unsigned long long)(textures.stagingBytes >> 20),
                             (unsigned long long)textures.readsRefused, (unsigned long long)found,
                             (unsigned long long)compiled, (unsigned long long)held.handed,
                             (unsigned long long)held.prepared, (unsigned long long)held.released,
                             (unsigned long long)held.shaders, (unsigned long long)held.pipelines,
                             (unsigned long long)held.replaced);
                // Frames that stop for three beats, once they have begun: what
                // every guest thread waits on and where the GPU's ring is.
                stalled = (presented == lastPresented && presented &&
                           !g_ending.load(std::memory_order_relaxed)) ? stalled + 1 : 0;
                if (stalled >= 3 && stalled % 5 == 3)
                {
                    const auto batch = gpu::detail::CurrentBatchStatus();
                    const auto op = gpu::detail::CurrentOpcodeStatus();
                    const char* stage = gpu::detail::CurrentDrawStage();
                    std::fprintf(stderr, "%s[w] heartbeat: no frame for %u ms; ring batch %s for %llu ms"
                                 " (read %u, write %u, %u available), opcode %s depth %u, work %llu,"
                                 " draw stage %s, vs %016llX ps %016llX; consumer at \"%s\", recorder at \"%s\"\n",
                                 mw2log::Stamp(), stalled * ms, batch.inBatch ? "running" : "idle",
                                 (unsigned long long)batch.elapsedMs, batch.readIndex, batch.wptr,
                                 batch.available, op.name ? op.name : "?", op.depth,
                                 (unsigned long long)op.batchWork, stage ? stage : "none",
                                 (unsigned long long)op.lastVertexHash, (unsigned long long)op.lastPixelHash,
                                 hang::Where(hang::kConsumer), hang::Where(hang::kRecorder));
                    {
                        hang::Pool& pool = hang::g_pool;
                        std::string slots;
                        const uint32_t used = std::min<uint32_t>(pool.slots.load(), hang::kPoolSlots);
                        for (uint32_t i = 0; i < used; i++)
                        {
                            const char* at = pool.at[i].load(std::memory_order_relaxed);
                            char one[96];
                            std::snprintf(one, sizeof one, " [%u: %u/%u %s]", i, pool.taken[i].load(),
                                          pool.done[i].load(), at ? at : "-");
                            slots += one;
                        }
                        std::fprintf(stderr, "%s[w] heartbeat: readers batch %u count %u next %u finished %u;%s;"
                                     " touches %llu last %08X now %08X, commits %llu now %08X\n",
                                     mw2log::Stamp(), pool.batches.load(), pool.count.load(), pool.next.load(),
                                     pool.finished.load(), slots.c_str(),
                                     (unsigned long long)hang::g_touches.load(), hang::g_lastTouch.load(),
                                     hang::g_touching.load(), (unsigned long long)hang::g_commits.load(),
                                     hang::g_committing.load());
                    }
                    if (!reported)
                    {
                        reported = true;
                        kernel::ReportWaits();
                        gpu::Report();
                        ReportThreadTimes(1000);
                        DumpThreadStacks();
                    }
                }
                lastPresented = presented;
                lastSwapped = swapped;
            }
        }).detach();
    }
    // MW2_FAULT_TEST=1: a write to a null page, to see the report arrive.
    if (diag::Flag("MW2_FAULT_TEST"))
    {
        LOGW("fault test: writing to address 0x10");
        *reinterpret_cast<volatile uint32_t*>(uintptr_t(0x10)) = 1;
    }
}

void crash::RegisterThread(const char* name)
{
    report::ThreadStarted(name);
    horizon::CoreTraceThread(name);
    core3::ThreadNamed(name);   // a rule of the fourth core's may name it (core3_switch.h)
    std::lock_guard g(g_threadsLock);
    t_name = g_names.emplace_back(name).c_str();
    g_handles.push_back({ t_name, threadGetCurHandle() });
    // Whose its allocations are, until a narrower scope says (heap_owner.h).
    const auto named = [name](const char* part) { return std::strstr(name, part) != nullptr; };
    heap::SetOwner(named("shader")                                ? heap::kShaders
                   : named("pipeline")                            ? heap::kPipelines
                   : named("texture")                             ? heap::kTextures
                   : named("gpu") || named("recorder")            ? heap::kRenderer
                   : named("present")                             ? heap::kPresenter
                   : named("audio") || named("voice")             ? heap::kAudio
                                                                  : heap::kTitle);
}

const char* crash::CurrentThreadName() { return t_name; }
void crash::UnregisterThread()
{
    horizon::CoreTraceThreadEnded();
    report::ThreadEnded();
}

// The title named the calling thread (kernel/exceptions.cpp): the reports of
// the threads' shares say that name from here on, before the one it was
// registered under. A string of its own: another thread may be printing the
// old one.
void horizon::ThreadNamed(const char* name)
{
    if (!t_name || !name || !name[0]) return;
    core3::ThreadNamed(name);
    std::lock_guard g(g_threadsLock);
    const Handle self = threadGetCurHandle();
    const char* both = g_names.emplace_back(std::string(name) + ", " + t_name).c_str();
    for (Registered& thread : g_handles)
        if (thread.handle == self) thread.name = both;
}

void crash::DumpAllThreads(const char* reason)
{
    if (reason) std::fprintf(stderr, "\n[E] ==== HANG / THREAD DUMP: %s ====\n", reason);
    platform::PrintBacktrace("caller thread backtrace");
}

void crash::StartHangMonitor() {}
void crash::StopHangMonitor() { g_ending.store(true, std::memory_order_relaxed); }

// How the process is leaving, written before it does: an exit nobody logged
// otherwise looks, from the outside, exactly like a crash. The first caller
// writes it; the frame-pointer chain is the caller's. The clocks are given
// back first, so a report that faults part-way cannot leave them changed.
extern "C" void aw_nx_report_exit(const char* how, int code)
{
    horizon::RestoreClocks();
    static std::atomic<bool> once{ false };
    if (once.exchange(true)) return;
    horizon::LogDirect();
    std::fflush(stderr);
    g_report = std::fopen(ExitFile(), "w");
    Line("\n[E] ---- %s (%d) on thread \"%s\" ----\n", how, code, t_name ? t_name : "?");
    Line("[E] last step: %s\n", crash::LastStep());
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    struct mallinfo heap = mallinfo();
    Line("[E] process memory %llu of %llu MB; heap arena %zu MB, %zu MB of it free; %zu MB of the heap free\n",
         (unsigned long long)(used >> 20), (unsigned long long)(total >> 20), size_t(heap.arena) >> 20,
         size_t(heap.fordblks) >> 20, size_t(horizon::HeapFree()) >> 20);
    Handle limits = INVALID_HANDLE;
    s64 threads = -1, threadLimit = -1;
    // Only where the loader allows the calls: kaiHEN (the Switch 2) ends the
    // process at one it does not, and the report would end here.
    if (envIsSyscallHinted(0x30) && envIsSyscallHinted(0x31) &&
        R_SUCCEEDED(svcGetInfo(reinterpret_cast<u64*>(&limits), InfoType_ResourceLimit, INVALID_HANDLE, 0)) &&
        limits != INVALID_HANDLE)
    {
        svcGetResourceLimitCurrentValue(&threads, limits, LimitableResource_Threads);
        svcGetResourceLimitLimitValue(&threadLimit, limits, LimitableResource_Threads);
        svcCloseHandle(limits);
    }
    Line("[E] threads: %lld of the %lld the system allows\n", (long long)threads, (long long)threadLimit);
    auto fp = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
    for (int depth = 0; depth < 40 && Readable(fp); depth++)
    {
        const auto* record = reinterpret_cast<const uintptr_t*>(fp);
        if (!record[1]) break;
        Frame(depth, record[1]);
        if (record[0] <= fp) break;
        fp = record[0];
    }
    std::fflush(stderr);
    horizon::LogDirect();
    if (g_report) { std::fclose(g_report); g_report = nullptr; }
}

// libnx's own fatal path: a service it could not start, a heap it could not get.
extern "C" [[noreturn]] void __real_diagAbortWithResult(Result);
extern "C" [[noreturn]] void __wrap_diagAbortWithResult(Result rc)
{
    char how[64];
    std::snprintf(how, sizeof how, "libnx aborted with result %08X", rc);
    aw_nx_report_exit(how, int(rc));
    __real_diagAbortWithResult(rc);
}

// The two ways out the kernel offers a program, for whatever calls them
// directly rather than through exit() or abort().
extern "C" Result __real_svcBreak(u32 reason, uintptr_t address, uintptr_t size);
extern "C" Result __wrap_svcBreak(u32 reason, uintptr_t address, uintptr_t size)
{
    // Bit 31 marks a notification for a debugger; the program goes on after it.
    if (!(reason & 0x80000000u))
    {
        uint32_t result = 0;
        if (address && size >= sizeof result && Readable(address & ~uintptr_t(7)))
            result = *reinterpret_cast<const uint32_t*>(address);
        char how[80];
        std::snprintf(how, sizeof how, "svcBreak (reason %X, result %08X)", reason, result);
        aw_nx_report_exit(how, int(reason));
    }
    return __real_svcBreak(reason, address, size);
}

extern "C" [[noreturn]] void __real_svcExitProcess(void);
extern "C" [[noreturn]] void __wrap_svcExitProcess(void)
{
    aw_nx_report_exit("svcExitProcess", 0);
    __real_svcExitProcess();
}

extern "C" [[noreturn]] void MW2ReportBadIndirectCall(unsigned int guestAddress)
{
    std::fprintf(stderr, "\n[E] ---- indirect call to %08X has no recompiled function ----\n", guestAddress);
    LOGE("indirect call to %08X has no recompiled function", guestAddress);
    if (guestAddress == 0)
        std::fprintf(stderr, "[E] target is null: the guest read a function pointer that was never written\n");
    else if (guestAddress < PPC_CODE_BASE || guestAddress >= PPC_CODE_BASE + PPC_CODE_SIZE)
        std::fprintf(stderr, "[E] target is outside the recompiled code range\n");
    else
        std::fprintf(stderr, "[E] target is inside the code range but was not identified as a function start\n");
    platform::PrintBacktrace("indirect call backtrace");
    crash::OnFault();
    std::exit(4);
}
