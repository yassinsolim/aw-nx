// MW2_MIXER_TRACE=1 (horizon.h): where a long callback of the audio mixer's
// spends its time, and what holds it.
//
// The mixer's callback (apu/audio.cpp) is the title's code: it wakes XAudio2's
// thread (KeSetEvent), waits for it (KeWaitForMultipleObjects) and hands the
// frame over (XAudioSubmitRenderDriverFrame), which reaches audout and, with
// MW2_TRACE_MOVIES, the log. In the second mission's loading film callbacks of
// 50 to 515 ms were on a core for 0.1 to 0.3 ms and in no wait the runtime
// counts (MW2_CORE_TRACE, NxAtlasLoad, 7 Dec). So:
//
//   * on the mixer's thread every host step inside the callback is timed
//     (horizon::MixerStep: the two kernel calls, the objects' header lock, the
//     sleeps for the dispatcher lock and in the wait, the frame's hand-over,
//     the movie trace's line, audout's count and write, the sink's lock and its
//     two audout requests, the dry line), and a callback of 20 ms or more is
//     kept with its steps;
//   * a thread of the trace's, above every thread of the game's, pauses the
//     mixer every 2 ms once a callback has run 8 ms and takes where it is: the
//     system call it sits in, its frame-pointer chain and the return addresses
//     on its stack, the steps it is in, and whose stderr's lock is; and when
//     another thread holds that lock, that thread's place the same way;
//   * the same thread takes every registered thread's place, priority and
//     time on a core, and the title's waits they are in, once a callback has
//     run 24 ms and again at 72 ms: a long callback that no lock of stderr's
//     explains sits in the wait for the title's own sound thread, and what
//     holds that thread is elsewhere (a film's close stalls the mixer 110 to
//     130 ms: NxLoadBoost, NxDockMP);
//   * the title's file reads and the log's writes to the card are kept with
//     when they began and ended, on which thread.
//
// A thread of its own, under the game's, writes `mixtrace:` lines a second or
// two after each long callback: its steps, its samples grouped by where they
// were (program offsets for `aarch64-none-elf-addr2line -e aw.elf`), the lock's
// holder, and the card's reads and the log's writes that overlapped it; and
// the totals by step at the run's end. Off, every hook is a load of a flag.
#include "horizon.h"
#include "../diagnostics.h"
#include "../kernel/kernel.h"
#include "../log.h"

#include <switch.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

extern "C" char _start[];
extern "C" char __start__[];
extern "C" char __end__[];
extern "C" char __rodata_start[];

std::atomic<bool> horizon::g_mixerTraceOn{ false };

#if !defined(MW2_SWITCH2)
namespace
{
    using horizon::MixerStepId;
    constexpr int kSteps = int(MixerStepId::kCount);
    const char* const kStepNames[kSteps] = {
        "KeSetEvent", "KeWaitForMultipleObjects", "the objects' header lock", "asleep for the dispatcher lock",
        "asleep in the wait", "XAudioSubmitRenderDriverFrame", "the movie trace's sound line (a log line)",
        "audout's count", "audout's write", "the voices' mix", "the sink's lock", "audoutGetReleasedAudioOutBuffer",
        "audoutAppendAudioOutBuffer", "the dry line (a log line)",
    };

    constexpr uint64_t kTicksPerMs = 19'200;   // the system tick: 19.2 MHz
    constexpr uint64_t kLongNs = 20'000'000;
    constexpr uint64_t kSampleAfterTicks = 8 * kTicksPerMs;
    constexpr int64_t kSampleEveryNs = 2'000'000;
    // A long callback is written this long after its end, when the reads and
    // writes that overlapped it have ended too.
    constexpr uint64_t kPrintAfterTicks = 1500 * kTicksPerMs;
    constexpr uint32_t kHandleWaitMask = 0x40000000u;   // libnx's Mutex: a thread sleeps for it

    double Ms(uint64_t ticks) { return double(ticks) / double(kTicksPerMs); }
    // From `from` to `to`, negative when `to` came first.
    double MsFrom(uint64_t from, uint64_t to) { return double(int64_t(to - from)) / double(kTicksPerMs); }

    // A program address as `addr2line -e aw.elf` takes it; 0 outside the program.
    uint64_t Program(uint64_t address)
    {
        const auto start = reinterpret_cast<uintptr_t>(_start);
        const auto size = reinterpret_cast<uintptr_t>(__end__) - reinterpret_cast<uintptr_t>(__start__);
        return address >= start && address - start < size ? address - start : 0;
    }

    // A word on a stack that is a return address: just past a BL or BLR in the
    // program's code.
    bool ReturnAddress(uintptr_t word)
    {
        const auto start = reinterpret_cast<uintptr_t>(_start);
        const auto end = reinterpret_cast<uintptr_t>(__rodata_start);
        if ((word & 3) || word < start + 4 || word >= end) return false;
        const uint32_t insn = *reinterpret_cast<const uint32_t*>(word - 4);
        return (insn & 0xFC000000u) == 0x94000000u || (insn & 0xFFFFFC1Fu) == 0xD63F0000u;
    }

    const char* SvcName(uint32_t svc)
    {
        switch (svc)
        {
        case 0x0B: return "SleepThread";
        case 0x18: return "WaitSynchronization";
        case 0x1A: return "ArbitrateLock (a lock another thread holds)";
        case 0x1B: return "ArbitrateUnlock";
        case 0x1C: return "WaitProcessWideKeyAtomic (a condition variable)";
        case 0x1D: return "SignalProcessWideKey";
        case 0x21: return "SendSyncRequest (a request to a system service)";
        case 0x22: return "SendSyncRequestWithUserBuffer (a request to a system service)";
        case 0x29: return "GetInfo";
        case 0x34: return "WaitForAddress";
        case 0x35: return "SignalToAddress";
        default: return "";
        }
    }

    std::atomic<bool>& g_on = horizon::g_mixerTraceOn;
    thread_local bool t_mixer = false;
    std::atomic<uint32_t> g_mixer{ 0 };             // the mixer's thread handle
    std::atomic<uintptr_t> g_stderrLock{ 0 };       // the word of the lock of the stderr the mixer writes to

    // The run's clock against the log's (MW2_LOG_TIME): a tick in log seconds.
    uint64_t g_tick0 = 0;
    double g_stamp0 = NAN;
    double LogSeconds(uint64_t tick) { return g_stamp0 + double(int64_t(tick - g_tick0)) / 19.2e6; }

    // The callback the mixer is in: its number, and when it began (0 between).
    std::atomic<uint64_t> g_seq{ 0 }, g_began{ 0 };
    // Where in it: the steps open now, read by the sampler.
    constexpr uint32_t kDepth = 8;
    std::atomic<uint8_t> g_open[kDepth]{};
    std::atomic<uint32_t> g_depth{ 0 };
    uint64_t g_openAt[kDepth]{};   // the mixer's own

    struct StepDone
    {
        uint8_t id, depth;
        uint32_t atUs, tookUs;
    };
    constexpr int kRecordSteps = 40;
    struct Record
    {
        uint64_t seq = 0, began = 0, ended = 0;
        uint32_t tookUs = 0, cpuUs = 0;
        uint16_t steps = 0, lost = 0;
        StepDone step[kRecordSteps];
    };
    Record g_record;            // the mixer's: the callback it is in
    uint64_t g_cpuAtBegin = 0;  // the mixer's

    struct Total
    {
        uint64_t count = 0, ticks = 0, most = 0, over10 = 0;
    };
    Total g_totals[kSteps];   // the mixer's; read at the end, give or take a step
    std::atomic<uint64_t> g_callbacks{ 0 }, g_long{ 0 };

    uint64_t ThreadTicks(Handle thread)
    {
        u64 ticks = 0;
        return R_SUCCEEDED(svcGetInfo(&ticks, InfoType_ThreadTickCount, thread, UINT64_MAX)) ? ticks : 0;
    }

    // One side puts, one side takes, in fixed places; a put that finds no room
    // is lost and counted.
    template <typename T, uint32_t N>
    struct Ring
    {
        T* slots = nullptr;
        std::atomic<uint32_t> put{ 0 }, took{ 0 };
        std::atomic<uint64_t> lost{ 0 };
        T* Begin()
        {
            const uint32_t p = put.load(std::memory_order_relaxed);
            if (p - took.load(std::memory_order_acquire) >= N)
            {
                lost.fetch_add(1, std::memory_order_relaxed);
                return nullptr;
            }
            return &slots[p % N];
        }
        void Commit() { put.store(put.load(std::memory_order_relaxed) + 1, std::memory_order_release); }
        T* Front()
        {
            const uint32_t t = took.load(std::memory_order_relaxed);
            return t == put.load(std::memory_order_acquire) ? nullptr : &slots[t % N];
        }
        void Pop() { took.store(took.load(std::memory_order_relaxed) + 1, std::memory_order_release); }
    };

    constexpr int kChain = 10, kScan = 12;
    struct Place
    {
        uint64_t pc = 0, lr = 0;
        uint64_t chain[kChain]{};   // the frame-pointer chain's return addresses, as program offsets
        uint64_t scan[kScan]{};     // return addresses found on the stack, as program offsets
        uint32_t svc = ~0u;         // the system call it is in; ~0u none, ~1u it could not be paused
    };
    struct Sample
    {
        uint64_t tick = 0, mixerTicks = 0;
        Place at;
        uint32_t lockWord = 0;      // stderr's lock word: its holder's handle, and the waiters' bit
        uint8_t open[4]{}, depth = 0;
    };
    struct HolderSample
    {
        uint64_t tick = 0;
        uint32_t handle = 0;
        Place at;
    };
    constexpr int kSamples = 96, kHolders = 8;
    // Every registered thread at one moment of a long callback.
    constexpr int kSurveys = 2, kSurveyed = 96;
    constexpr uint64_t kSurveyAfterTicks[kSurveys] = { 24 * kTicksPerMs, 72 * kTicksPerMs };
    struct ThreadPlace
    {
        const char* name = nullptr;   // crash::RegisterThread's
        uint32_t handle = 0;
        s32 priority = -1, ideal = -1;
        u64 mask = 0;                 // the cores it may run on
        uint64_t ticks = 0;           // its time on a core so far
        Place at;
    };
    struct Survey
    {
        uint64_t tick = 0;
        uint16_t threads = 0, waits = 0;
        ThreadPlace t[kSurveyed];
        kernel::WaitCopy w[kSurveyed];
    };
    struct SampleSet
    {
        uint64_t seq = 0, began = 0;
        uint16_t count = 0, holders = 0, surveys = 0;
        Sample s[kSamples];
        HolderSample h[kHolders];
        Survey survey[kSurveys];
    };
    Ring<Record, 16> g_records;
    Ring<SampleSet, 6> g_sets;

    struct Io
    {
        std::atomic<uint64_t> stamp{ 0 };   // its number + 1 once written
        uint64_t began = 0, ended = 0, bytes = 0;
        uint32_t thread = 0;
        int kind = 0;
    };
    constexpr uint32_t kIos = 2048;
    Io* g_ios = nullptr;
    std::atomic<uint64_t> g_ioNext{ 0 };

    // Threads of the runtime's that crash::RegisterThread does not know.
    struct Named
    {
        std::atomic<uint32_t> handle{ 0 };
        const char* name = nullptr;
    };
    Named g_named[8];
    std::atomic<uint32_t> g_namedUsed{ 0 };

    std::string NameOf(uint32_t handle)
    {
        char label[96];
        if (horizon::ThreadLabel(handle, label, sizeof label)) return label;
        for (uint32_t i = 0; i < std::min<uint32_t>(g_namedUsed.load(), 8); i++)
            if (g_named[i].handle.load(std::memory_order_acquire) == handle && g_named[i].name)
                return g_named[i].name;
        std::snprintf(label, sizeof label, "handle %x", unsigned(handle));
        return label;
    }

    // Where a paused thread is. Only its own code and stack are read: nothing
    // that could take a lock it may hold.
    void Locate(const ThreadContext& c, Place& at)
    {
        at.pc = Program(c.pc.x);
        at.lr = Program(c.lr);
        for (const uint64_t pc : { c.pc.x, c.pc.x - 4 })
            if (Program(pc) && !(pc & 3))
            {
                const uint32_t insn = *reinterpret_cast<const uint32_t*>(pc);
                if ((insn & 0xFFE0001Fu) == 0xD4000001u) { at.svc = (insn >> 5) & 0xFFFF; break; }
            }
        MemoryInfo stack{};
        u32 page = 0;
        if ((c.sp & 7) || R_FAILED(svcQueryMemory(&stack, &page, c.sp)) || !(stack.perm & Perm_R)) return;
        const uintptr_t low = c.sp, high = stack.addr + stack.size;
        uintptr_t fp = c.fp;
        for (int depth = 0; depth < kChain && fp >= low && fp + 16 <= high && !(fp & 7); depth++)
        {
            const auto* record = reinterpret_cast<const uintptr_t*>(fp);
            at.chain[depth] = Program(record[1]);
            if (record[0] <= fp) break;
            fp = record[0];
        }
        int found = 0;
        for (uintptr_t word = low; word + 8 <= std::min<uintptr_t>(high, low + 16384) && found < kScan; word += 8)
        {
            const uintptr_t value = *reinterpret_cast<const uintptr_t*>(word);
            if (ReturnAddress(value)) at.scan[found++] = Program(value);
        }
    }

    bool Take(uint32_t thread, Place& at)
    {
        if (R_FAILED(svcSetThreadActivity(thread, ThreadActivity_Paused)))
        {
            at.svc = ~1u;
            return false;
        }
        ThreadContext c{};
        const bool got = R_SUCCEEDED(svcGetThreadContext3(&c, thread));
        if (got) Locate(c, at);
        svcSetThreadActivity(thread, ThreadActivity_Runnable);
        return got;
    }

    // Every registered thread as it is now, one paused at a time; the title's
    // waits copied as they stand. An ended thread cannot be paused and is left
    // out.
    void TakeSurvey(Survey& survey)
    {
        horizon::RegisteredThread listed[kSurveyed];
        const size_t count = horizon::RegisteredThreads(listed, kSurveyed);
        survey.tick = armGetSystemTick();
        survey.threads = 0;
        for (size_t i = 0; i < count; i++)
        {
            ThreadPlace& t = survey.t[survey.threads];
            t = ThreadPlace{};
            t.name = listed[i].name;
            t.handle = listed[i].handle;
            if (!Take(t.handle, t.at)) continue;
            svcGetThreadPriority(&t.priority, t.handle);
            svcGetThreadCoreMask(&t.ideal, &t.mask, t.handle);
            t.ticks = ThreadTicks(t.handle);
            survey.threads++;
        }
        survey.waits = uint16_t(kernel::CopyWaits(survey.w, kSurveyed));
    }

    // Above every thread of the game's, on the last core the process has. Every
    // 2 ms for the first 48 samples of a callback, then every 8 ms: 480 ms of it.
    void Sampler(void*)
    {
        SampleSet* set = nullptr;
        uint64_t setSeq = 0;
        uint32_t looks = 0;
        for (;;)
        {
            svcSleepThread(kSampleEveryNs);
            const uint64_t seq = g_seq.load(std::memory_order_acquire);
            const uint64_t began = g_began.load(std::memory_order_acquire);
            if (set && (!began || seq != setSeq))
            {
                if (set->count) g_sets.Commit();
                set = nullptr;
            }
            const uint32_t mixer = g_mixer.load(std::memory_order_relaxed);
            if (!began || !mixer || armGetSystemTick() - began < kSampleAfterTicks) continue;
            if (!set)
            {
                set = g_sets.Begin();
                if (!set) continue;
                set->seq = setSeq = seq;
                set->began = began;
                set->count = set->holders = set->surveys = 0;
                looks = 0;
            }
            if (set->surveys < kSurveys && armGetSystemTick() - began >= kSurveyAfterTicks[set->surveys])
                TakeSurvey(set->survey[set->surveys++]);
            if (set->count >= kSamples || (set->count >= kSamples / 2 && ++looks % 4)) continue;
            Sample& s = set->s[set->count];
            s = Sample{};
            s.tick = armGetSystemTick();
            const uint32_t depth = g_depth.load(std::memory_order_relaxed);
            s.depth = uint8_t(std::min<uint32_t>(depth, 255));
            for (uint32_t i = 0; i < std::min<uint32_t>(depth, 4); i++)
                s.open[i] = g_open[std::min<uint32_t>(depth, kDepth) - 1 - i].load(std::memory_order_relaxed);
            Take(mixer, s.at);
            if (const uintptr_t word = g_stderrLock.load(std::memory_order_relaxed))
                s.lockWord = *reinterpret_cast<const volatile uint32_t*>(word);
            s.mixerTicks = ThreadTicks(mixer);
            set->count++;
            // Another thread holding stderr's lock, which the mixer may wait for:
            // where that one is, every fourth sample.
            const uint32_t holder = s.lockWord & ~kHandleWaitMask;
            if (holder && holder != mixer && set->holders < kHolders && set->count % 4 == 1)
            {
                HolderSample& h = set->h[set->holders++];
                h = HolderSample{};
                h.tick = armGetSystemTick();
                h.handle = holder;
                Take(holder, h.at);
            }
        }
    }

    std::string Offsets(const uint64_t* at, int count)
    {
        std::string out;
        char part[24];
        for (int i = 0; i < count && at[i]; i++)
        {
            std::snprintf(part, sizeof part, "%saw+%lx", out.empty() ? "" : " ", (unsigned long)at[i]);
            out += part;
        }
        return out.empty() ? "-" : out;
    }

    std::string PlaceText(const Place& at)
    {
        char head[200];
        if (at.svc == ~1u) return "(could not be paused)";
        if (at.svc != ~0u)
            std::snprintf(head, sizeof head, "svc 0x%X %s at aw+%lx, lr aw+%lx", at.svc, SvcName(at.svc),
                          (unsigned long)at.pc, (unsigned long)at.lr);
        else
            std::snprintf(head, sizeof head, "running at aw+%lx, lr aw+%lx", (unsigned long)at.pc,
                          (unsigned long)at.lr);
        return std::string(head) + "; chain " + Offsets(at.chain, kChain) + "; on its stack " + Offsets(at.scan, kScan);
    }

    void Line(const char* format, ...) __attribute__((format(printf, 1, 2)));
    void Line(const char* format, ...)
    {
        char text[1600];
        va_list args;
        va_start(args, format);
        std::vsnprintf(text, sizeof text, format, args);
        va_end(args);
        // Past the log's folding of repeats, as the heartbeat's lines are.
        std::fprintf(stderr, "%s[i] mixtrace: %s\n", mw2log::Stamp(), text);
    }

    // One survey: a line a thread, with its time on a core since the survey
    // before, and the title's wait it was in.
    void PrintSurvey(const Survey& s, uint64_t began, const Survey* before)
    {
        Line("  every thread %.1f ms into it: %u registered threads that could be paused, %u of them in the title's"
             " waits", Ms(s.tick - began), unsigned(s.threads), unsigned(s.waits));
        for (int i = 0; i < s.threads; i++)
        {
            const ThreadPlace& t = s.t[i];
            char label[96] = "";
            char ran[64] = "";
            if (horizon::ThreadLabel(t.handle, label + 2, sizeof label - 3))
            {
                label[0] = ' ';
                label[1] = '"';
                std::strcat(label, "\"");
            }
            if (before)
                for (int j = 0; j < before->threads; j++)
                    if (before->t[j].handle == t.handle)
                    {
                        std::snprintf(ran, sizeof ran, ", %.2f ms on a core since the look before",
                                      Ms(t.ticks - before->t[j].ticks));
                        break;
                    }
            std::string wait;
            for (int j = 0; j < s.waits; j++)
            {
                const kernel::WaitCopy& w = s.w[j];
                if (!w.thread || w.thread != t.name) continue;
                char text[400];
                std::snprintf(text, sizeof text, "; in the title's wait%s from %08X < %08X < %08X < %08X: %s",
                              w.timed ? " with a timeout" : "", w.callers[0], w.callers[1], w.callers[2], w.callers[3],
                              kernel::DescribeHandle(w.handle).c_str());
                wait = text;
                break;
            }
            Line("    %s%s (handle %x, priority 0x%X, core %d of mask %llx%s): %s%s", t.name ? t.name : "?", label,
                 unsigned(t.handle), unsigned(t.priority), int(t.ideal), (unsigned long long)t.mask, ran,
                 PlaceText(t.at).c_str(), wait.c_str());
        }
    }

    void Print(const Record& r, const SampleSet* set)
    {
        // The steps in the order they began, each with its parts inside it.
        std::vector<StepDone> steps(r.step, r.step + r.steps);
        std::stable_sort(steps.begin(), steps.end(), [](const StepDone& a, const StepDone& b) {
            return std::tie(a.atUs, a.depth) < std::tie(b.atUs, b.depth);
        });
        std::string text;
        char part[160];
        for (const StepDone& s : steps)
        {
            if (s.tookUs < 50 && s.depth) continue;
            std::snprintf(part, sizeof part, "%s%s%s %.1f@%.1f", text.empty() ? "" : "; ",
                          std::string(s.depth, '>').c_str(), kStepNames[s.id], s.tookUs / 1000.0, s.atUs / 1000.0);
            text += part;
        }
        Line("callback %llu took %.1f ms from %.3f s, %.2f ms of it on a core; its steps (> inside, ms@ms from its start)"
             ": %s%s", (unsigned long long)r.seq, r.tookUs / 1000.0, LogSeconds(r.began), r.cpuUs / 1000.0,
             text.empty() ? "none" : text.c_str(), r.lost ? " (more not kept)" : "");

        if (set && set->count)
        {
            // Samples by where they were: the system call and the first frames.
            struct Key
            {
                uint32_t svc;
                uint64_t pc, lr, c0, c1, c2;
                bool operator<(const Key& o) const
                {
                    return std::tie(svc, pc, lr, c0, c1, c2) < std::tie(o.svc, o.pc, o.lr, o.c0, o.c1, o.c2);
                }
            };
            std::map<Key, std::pair<int, const Sample*>> places;
            std::map<uint32_t, int> owners;   // stderr's lock's holder, sample by sample
            int lockedByOther = 0;
            const uint32_t mixer = g_mixer.load();
            for (int i = 0; i < set->count; i++)
            {
                const Sample& s = set->s[i];
                auto& entry = places[{ s.at.svc, s.at.pc, s.at.lr, s.at.chain[0], s.at.chain[1], s.at.chain[2] }];
                if (!entry.first) entry.second = &s;
                entry.first++;
                const uint32_t owner = s.lockWord & ~kHandleWaitMask;
                if (owner) owners[owner]++;
                if (owner && owner != mixer) lockedByOther++;
            }
            const Sample& first = set->s[0];
            const Sample& last = set->s[set->count - 1];
            std::string holders;
            for (const auto& [owner, n] : owners)
            {
                std::snprintf(part, sizeof part, "%s%s in %d", holders.empty() ? "" : ", ",
                              owner == mixer ? "the mixer" : NameOf(owner).c_str(), n);
                holders += part;
            }
            Line("  %u samples %.1f to %.1f ms into it; the mixer ran %.2f ms between the first and the last; stderr's"
                 " lock held by another thread in %d (%s)", set->count, Ms(first.tick - set->began),
                 Ms(last.tick - set->began), Ms(last.mixerTicks - first.mixerTicks), lockedByOther,
                 holders.empty() ? "free in all" : holders.c_str());
            std::vector<std::pair<int, const Sample*>> ranked;
            for (const auto& [key, entry] : places) ranked.push_back(entry);
            std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            for (size_t i = 0; i < std::min<size_t>(ranked.size(), 3); i++)
            {
                const Sample& s = *ranked[i].second;
                std::string open;
                for (int k = 0; k < std::min<int>(s.depth, 4); k++)
                    open += std::string(k ? " < " : "") + kStepNames[std::min<int>(s.open[k], kSteps - 1)];
                Line("    %d x in [%s] %s", ranked[i].first, open.empty() ? "the title's code" : open.c_str(),
                     PlaceText(s.at).c_str());
            }
            for (int i = 0; i < set->holders; i++)
            {
                const HolderSample& h = set->h[i];
                Line("    the lock's holder %s, %.1f ms into it: %s", NameOf(h.handle).c_str(), Ms(h.tick - set->began),
                     PlaceText(h.at).c_str());
            }
            for (int k = 0; k < set->surveys; k++)
                PrintSurvey(set->survey[k], set->began, k ? &set->survey[k - 1] : nullptr);
        }
        else Line("  no samples (the sampler takes them from %.0f ms on)", Ms(kSampleAfterTicks));

        // The card meanwhile.
        if (!g_ios) return;
        std::string reads, writes;
        int readCount = 0;
        uint64_t readBytes = 0, readLongest = 0;
        for (uint32_t i = 0; i < kIos; i++)
        {
            const Io& io = g_ios[i];
            if (!io.stamp.load(std::memory_order_acquire) || io.began >= r.ended || io.ended <= r.began) continue;
            if (io.kind == horizon::kIoLogFlush || io.kind == horizon::kIoLogWrite)
            {
                std::snprintf(part, sizeof part, "%s%s %s %llu KB from %+.1f ms for %.1f ms",
                              writes.empty() ? "" : "; ", NameOf(io.thread).c_str(),
                              io.kind == horizon::kIoLogFlush ? "flushed stderr (its lock held)" : "wrote the log",
                              (unsigned long long)(io.bytes >> 10), MsFrom(r.began, io.began), Ms(io.ended - io.began));
                writes += part;
                continue;
            }
            readCount++;
            readBytes += io.bytes;
            readLongest = std::max(readLongest, io.ended - io.began);
            if (readCount <= 6)
            {
                std::snprintf(part, sizeof part, "%s%s%s %llu KB from %+.1f ms for %.1f ms", reads.empty() ? "" : "; ",
                              io.kind == horizon::kIoFilmRead ? "film, " : "", NameOf(io.thread).c_str(),
                              (unsigned long long)(io.bytes >> 10), MsFrom(r.began, io.began), Ms(io.ended - io.began));
                reads += part;
            }
        }
        Line("  the card meanwhile: %d reads of the title's (%llu KB, the longest %.1f ms)%s%s%s; the log: %s", readCount,
             (unsigned long long)(readBytes >> 10), Ms(readLongest), reads.empty() ? "" : ": ", reads.c_str(),
             readCount > 6 ? "; ..." : "", writes.empty() ? "no write" : writes.c_str());
    }

    // Under the game's threads: it writes lines, which may wait for the log.
    void Printer()
    {
        svcSetThreadPriority(CUR_THREAD_HANDLE, 0x30);
        for (;;)
        {
            svcSleepThread(250'000'000);
            for (;;)
            {
                // The sets first: a long callback's record is committed before
                // its end is published, so the set the sampler then commits
                // never comes without its record.
                SampleSet* set = g_sets.Front();
                Record* r = g_records.Front();
                // A set of a callback under 20 ms has no record.
                if (set && (!r || set->seq < r->seq))
                {
                    g_sets.Pop();
                    continue;
                }
                if (!r || armGetSystemTick() - r->ended < kPrintAfterTicks) break;
                const bool mine = set && set->seq == r->seq;
                Print(*r, mine ? set : nullptr);
                if (mine) g_sets.Pop();
                g_records.Pop();
            }
        }
    }

    Thread g_sampler;
}

void horizon::MixerTraceStart()
{
    static const bool on = diag::Flag("MW2_MIXER_TRACE");
    if (!on || g_on.load()) return;
    g_records.slots = new Record[16];
    g_sets.slots = new SampleSet[6];
    g_ios = new Io[kIos];
    g_tick0 = armGetSystemTick();
    if (const char* stamp = mw2log::Stamp(); stamp && *stamp) g_stamp0 = std::strtod(stamp, nullptr);
    u64 mask = 0;
    if (R_FAILED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0))) mask = 0b111;
    const int core = (mask & 0b1000) ? 3 : 2;
    const bool sampler = R_SUCCEEDED(threadCreate(&g_sampler, Sampler, nullptr, nullptr, 0x10000, 0x1C, core)) &&
                         R_SUCCEEDED(threadStart(&g_sampler));
    std::thread(Printer).detach();
    g_on.store(true, std::memory_order_release);
    LOGI("mixtrace: MW2_MIXER_TRACE=1: the mixer's callbacks timed step by step; one of 20 ms or more is written with"
         " its steps, where it sat (sampled every 2 ms from 8 ms on by a thread on core %d%s), whose stderr's lock was,"
         " every registered thread and the title's waits at 24 and 72 ms of it, and the card's reads and the log's"
         " writes meanwhile; program offsets for addr2line -e aw.elf",
         core, sampler ? "" : ": NOT STARTED");
}

void horizon::MixerTraceThread()
{
    if (!g_on.load(std::memory_order_acquire)) return;
    t_mixer = true;
    g_stderrLock.store(reinterpret_cast<uintptr_t>(&stderr->_lock.lock), std::memory_order_relaxed);
    g_mixer.store(threadGetCurHandle(), std::memory_order_release);
    LOGI("mixtrace: the mixer is handle %x; stderr's lock at %p", unsigned(threadGetCurHandle()),
         static_cast<void*>(&stderr->_lock.lock));
}

void horizon::MixerTraceCallback(bool begins, uint64_t tookNs)
{
    if (!t_mixer) return;
    const uint64_t now = armGetSystemTick();
    if (begins)
    {
        g_record.seq = g_seq.load(std::memory_order_relaxed) + 1;
        g_record.began = now;
        g_record.steps = g_record.lost = 0;
        g_cpuAtBegin = ThreadTicks(CUR_THREAD_HANDLE);
        g_seq.store(g_record.seq, std::memory_order_release);
        g_began.store(now, std::memory_order_release);
        return;
    }
    g_callbacks.fetch_add(1, std::memory_order_relaxed);
    // The record before the end is published: the sampler's set for this
    // callback, committed once it sees the end, must find it there.
    if (tookNs >= kLongNs)
    {
        g_long.fetch_add(1, std::memory_order_relaxed);
        if (Record* r = g_records.Begin())
        {
            *r = g_record;
            r->ended = now;
            r->tookUs = uint32_t(std::min<uint64_t>(tookNs / 1000, UINT32_MAX));
            r->cpuUs = uint32_t(armTicksToNs(ThreadTicks(CUR_THREAD_HANDLE) - g_cpuAtBegin) / 1000);
            g_records.Commit();
        }
    }
    g_began.store(0, std::memory_order_release);
}

bool horizon::MixerStepBegin(MixerStepId id)
{
    if (!t_mixer) return false;
    const uint32_t depth = g_depth.load(std::memory_order_relaxed);
    if (depth < kDepth)
    {
        g_open[depth].store(uint8_t(id), std::memory_order_relaxed);
        g_openAt[depth] = armGetSystemTick();
    }
    g_depth.store(depth + 1, std::memory_order_release);
    return true;
}

void horizon::MixerStepEnd()
{
    const uint32_t depth = g_depth.load(std::memory_order_relaxed) - 1;
    g_depth.store(depth, std::memory_order_release);
    if (depth >= kDepth) return;
    const uint64_t now = armGetSystemTick(), took = now - g_openAt[depth];
    const int id = g_open[depth].load(std::memory_order_relaxed);
    Total& t = g_totals[id];
    t.count++;
    t.ticks += took;
    t.most = std::max(t.most, took);
    if (took >= 10 * kTicksPerMs) t.over10++;
    if (!g_began.load(std::memory_order_relaxed)) return;
    if (g_record.steps >= kRecordSteps)
    {
        g_record.lost++;
        return;
    }
    g_record.step[g_record.steps++] = { uint8_t(id), uint8_t(depth),
                                        uint32_t((g_openAt[depth] - g_record.began) * 1000 / kTicksPerMs),
                                        uint32_t(took * 1000 / kTicksPerMs) };
}

uint64_t horizon::MixerTraceIoBegin()
{
    return g_on.load(std::memory_order_relaxed) ? armGetSystemTick() : 0;
}

void horizon::MixerTraceIoEnd(uint64_t began, uint64_t bytes, int kind)
{
    if (!began || !g_ios) return;
    const uint64_t n = g_ioNext.fetch_add(1, std::memory_order_relaxed);
    Io& io = g_ios[n % kIos];
    io.stamp.store(0, std::memory_order_relaxed);
    io.began = began;
    io.ended = armGetSystemTick();
    io.bytes = bytes;
    io.thread = threadGetCurHandle();
    io.kind = kind;
    io.stamp.store(n + 1, std::memory_order_release);
}

void horizon::MixerTraceNameThread(const char* name)
{
    const uint32_t i = g_namedUsed.fetch_add(1, std::memory_order_relaxed);
    if (i >= 8) return;
    g_named[i].name = name;
    g_named[i].handle.store(threadGetCurHandle(), std::memory_order_release);
}

void horizon::MixerTraceReport()
{
    if (!g_on.load()) return;
    std::string text;
    char part[200];
    for (int i = 0; i < kSteps; i++)
    {
        const Total& t = g_totals[i];
        if (!t.count) continue;
        std::snprintf(part, sizeof part, "%s%s %llu times, %.1f ms in all, %.1f at most, %llu of 10 ms or more",
                      text.empty() ? "" : "; ", kStepNames[i], (unsigned long long)t.count, Ms(t.ticks), Ms(t.most),
                      (unsigned long long)t.over10);
        text += part;
    }
    LOGI("mixtrace: %llu callbacks, %llu of 20 ms or more (%llu not kept, %llu sample sets not kept); the mixer's steps:"
         " %s", (unsigned long long)g_callbacks.load(), (unsigned long long)g_long.load(),
         (unsigned long long)g_records.lost.load(), (unsigned long long)g_sets.lost.load(), text.c_str());
}
#else
void horizon::MixerTraceStart() {}
void horizon::MixerTraceThread() {}
void horizon::MixerTraceCallback(bool, uint64_t) {}
bool horizon::MixerStepBegin(MixerStepId) { return false; }
void horizon::MixerStepEnd() {}
uint64_t horizon::MixerTraceIoBegin() { return 0; }
void horizon::MixerTraceIoEnd(uint64_t, uint64_t, int) {}
void horizon::MixerTraceNameThread(const char*) {}
void horizon::MixerTraceReport() {}
#endif
