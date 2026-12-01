/**
 * @file        switch_perf.cpp
 * @brief       Performance measurement on the console, without a debugger
 *
 * The first boot that reached the title screen ran at 5-10 fps, with two cores at 97% and the
 * GPU at 99.7% according to the Horizon OC monitor. That does not tell what to optimize: it takes
 * knowing which thread spends the CPU and in which function. Horizon has no perf and no debugger
 * on a retail console, so it is measured from inside. Every 10 s a report is appended to
 * <NRO folder>/logs/rex/rex_profile.log:
 *
 *  - Game FPS: guest presents (IssueSwap).
 *  - Faults per second by type: each one costs an exception, or two with the resume through the
 *    kernel.
 *  - Exact CPU of each thread: the kernel keeps each thread's CPU time (svcGetInfo with
 *    InfoType_ThreadTickCount, 13.0.0+), with its priority, its preferred core and its core mask.
 *  - Where it is spent: sampling at 1 kHz. A high-priority thread pauses a busy thread
 *    (svcSetThreadActivity), reads its pc, its lr and its stack through the x29 chain
 *    (svcGetThreadContext3) and resumes it. The stacks also tell what a thread stopped in the
 *    kernel is waiting for. Addresses come out as image+0x...; they are translated with addr2line
 *    on the ELF.
 *
 * Threads: by wrapping libnx's threadCreate and threadClose (--wrap in rexglue_switch.cmake). Every
 * thread goes through there, pthread ones included, so Mesa's and the SDK's show up too. The name
 * comes from pthread_setname_np (switch_libc_supplement.c).
 *
 * libnx calls: also with --wrap, the calls that cost IPC or walk memory are counted, along with the
 * time the calling thread spends inside: fences (zero-timeout queries and waits), submission
 * kickoffs, new NvMaps (with and without CPU cache), GPU addresses and mappings, armDCacheClean, the
 * window queue and svcSleepThread. Every fence query is at least one ioctl even when the GPU has
 * already finished (see docs/platform-notes.md), so the count per second is needed before changing
 * anything.
 *
 * Careful with the pause: while a thread is paused nothing is done that could take a lock (no
 * malloc, no stdio): if the paused thread held it, this one would wait forever. Between pause and
 * resume there are only system calls. If pausing fails (for example because the SDK had already
 * suspended the thread) it is left alone: resuming it would break that suspension.
 *
 * It goes in the executable (rexglue_switch_startup): the SDK calls RexSwitchPerfCount from
 * libraries, and the wrappers have to be defined before libnx.a enters the link.
 */

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>  // blur-nx (2026-11-16): strtol (switch_profile_stacks_ms)
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <switch.h>

#include "rex/ui/switch_apm.h"

// banjo-nx (2026-10-27): the system core (core/threading_switch.cpp; its header clashes with switch.h).
extern "C" int RexSwitchSystemCore(void);
extern "C" int RexSwitchApplyNamedPriority(unsigned handle, const char* name);  // blur-nx: switch_thread_priorities
extern "C" int RexSwitchSystemCoreMode(void);
extern "C" unsigned RexSwitchAppCoreMask(void);
extern "C" bool RexSwitchCoreIdleSample(int core, unsigned long long* idle_ticks, unsigned long long* at_ticks);
#include "rex/ui/switch_saltynx.h"
#include "rex/ui/switch_sysclk.h"

extern "C" {
void _start(void);
/* rexglue log folder, ending in '/' (switch_crash_hooks.c). */
const char* RexSwitchLogDir(void);
/*
 * From the guest memory core (guest_memory_switch.cpp): how much backing is
 * committed and how much is mapped in total, counting the 360 mirrors.
 */
size_t RexGmCommittedBytes(void);
size_t RexGmMappedBytes(void);
/* 0 = untested, 1 = permissions (watched pages readable), 2 = unmapping. */
int RexGmProtectionMode(void);
Result __real_threadCreate(Thread* t, ThreadFunc entry, void* arg, void* stack_mem,
                           size_t stack_sz, int prio, int cpuid);
Result __real_threadClose(Thread* t);
Result __real_nvFenceWait(NvFence* f, s32 timeout_us);
Result __real_nvGpuChannelKickoff(NvGpuChannel* c);
Result __real_nvMapCreate(NvMap* m, void* cpu_addr, u32 size, u32 align, NvKind kind, bool is_cpu_cacheable);
Result __real_nvAddressSpaceAllocFixed(NvAddressSpace* a, bool sparse, u64 size, iova_t iova);
Result __real_nvioctlNvhostAsGpu_MapBufferEx(u32 fd, u32 flags, u32 kind, u32 nvmap_handle, u32 page_size,
                                             u64 buffer_offset, u64 mapping_size, u64 input_offset, u64* offset);
void __real_armDCacheClean(void* addr, size_t size);
Result __real_nwindowQueueBuffer(NWindow* nw, s32 slot, const NvMultiFence* fence);
Result __real_nwindowDequeueBuffer(NWindow* nw, s32* out_slot, NvMultiFence* out_fence);  // port 145: async present
Result __real_bqDequeueBuffer(Binder* b, bool async, u32 width, u32 height, s32 format, u32 usage, s32* buf,
                              NvMultiFence* fence);
void __real_svcSleepThread(s64 nano);
// aw-nx (2026-11-30): the kernel calls a thread blocks in (WaitNote, BoostBegin below).
Result __real_svcWaitForAddress(void* address, u32 arb_type, s64 value, s64 timeout);
Result __real_svcSignalToAddress(void* address, u32 signal_type, s32 value, s32 count);
Result __real_svcWaitProcessWideKeyAtomic(u32* key, u32* tag_location, u32 self_tag, u64 timeout);
void __real_svcSignalProcessWideKey(u32* key, s32 num);
Result __real_svcArbitrateLock(u32 wait_tag, u32* tag_location, u32 self_tag);
Result __real_svcArbitrateUnlock(u32* tag_location);
Result __real_svcWaitSynchronization(s32* index, const Handle* handles, s32 handleCount, u64 timeout);
Result __real_svcSendSyncRequest(Handle session);
Result __real_svcSetThreadCoreMask(Handle handle, s32 preferred_core, u32 affinity_mask);  // threading_switch.cpp wraps it
}

// banjo-nx (as futari-nx): declared here rather than through rex/cvar.h (this file is built without fmt's include path).
namespace rex::cvar {
std::string GetFlagByName(std::string_view name);
}  // namespace rex::cvar

namespace {

constexpr size_t kMaxThreads = 160;
constexpr u64 kSampleIntervalNs = 1000000ULL;  // 1 ms
constexpr u64 kSecondNs = 1000000000ULL;      // tick for the console overlays

/* internal resolution published to the overlays. The game sets it when choosing the video mode. */
std::atomic<uint32_t> g_resolution{(1280u << 16) | 720u};
constexpr u64 kPassiveIntervalNs = 100000000ULL;  // 100 ms, without pausing threads
// Next to the rexglue logs (in <NRO folder>/logs/rex/) or directly in <NRO
// folder>/ (NFSMW-NX style).
std::string FindStackProfileFlag() {
  const std::string log_dir = RexSwitchLogDir();
  std::string nro_dir;
  constexpr const char kSuffix[] = "logs/rex/";
  if (log_dir.size() > sizeof(kSuffix) - 1 &&
      log_dir.compare(log_dir.size() - (sizeof(kSuffix) - 1),
                      sizeof(kSuffix) - 1, kSuffix) == 0) {
    nro_dir = log_dir.substr(0, log_dir.size() - (sizeof(kSuffix) - 1));
  }
  const std::string candidates[] = {
      log_dir + "perfil_pilas.flag",
      log_dir + "stacks_profile.flag",
      nro_dir.empty() ? std::string() : nro_dir + "perfil_pilas.flag",
      nro_dir.empty() ? std::string() : nro_dir + "stacks_profile.flag",
  };
  for (const std::string &path : candidates) {
    if (path.empty())
      continue;
    if (FILE *flag = std::fopen(path.c_str(), "r")) {
      std::fclose(flag);
      return path;
    }
  }
  return {};
}
std::atomic<bool> g_stacks_active{false};
constexpr u64 kReportSeconds = 10;
/*
 * Let the game start first. This only delays stack sampling and the first report, which read the
 * SD and pause threads. The console overlays (FPS and resolution) are published from second zero:
 * see the warm-up loop in ProfilerMain.
 */
constexpr u64 kStartDelayNs = 8000000000ULL;
constexpr size_t kMaxSamples = 1 << 15;
constexpr size_t kFrames = 10;
// 0-32 renderer/audio counters (see RexSwitchPerfAdd); 40-55 host-runtime overhead (include/rex/sys_counters.h).
constexpr unsigned kCounterCount = 64;
}  // namespace
extern "C" const char* RexAppBuildStamp(void);  // port 193: switch_crash_hooks.c (weak), app/src/build_stamp.cpp
extern "C" uint8_t* RexGmBase(void);            // ssasr-nx (loads batch M1): guest_memory_switch.cpp, the guest window
namespace {
// banjo-nx (2026-11-01, the public build; port 230): whether rex_profile.log is written (logging on, or stack
// sampling).
bool g_write_reports = true;

// In <NRO folder>/logs/rex/ (switch_crash_hooks.c computes it at startup).
std::string ReportPath() {
  return std::string(RexSwitchLogDir()) + "rex_profile.log";
}

// aw-nx (2026-11-30; the stack sampler made the game 12 % faster and nobody knew why): where a thread's time goes
// when it is not running. Every kernel call a thread can block in is wrapped (the linker's --wrap, as svcSleepThread
// was): per thread and per kind, the calls, the time inside, and how long after it was woken (the signaller's stamp
// on the same address) or due (a sleep's or a timed-out wait's end) the thread ran again. What is left of the
// interval after its CPU time and its blocked time is time it could run and had no core. switch_wait_stats.
enum WaitKind : unsigned { kWaitAddress, kWaitCondvar, kWaitLock, kWaitHandles, kWaitIpc, kWaitSleep, kWaitKinds };
constexpr unsigned kWaitBuckets = 6;  // woken or due -> running: under 0.1, 0.3, 1, 3, 10 ms, more
enum : unsigned { kWvCalls, kWvBlockedTicks, kWvWoken, kWvLateTicks, kWvHist, kWvPerKind = kWvHist + kWaitBuckets };
constexpr unsigned kWaitVals = kWaitKinds * kWvPerKind;
constexpr const char* kWaitNames[kWaitKinds] = {"address", "condvar", "lock", "handles", "ipc", "sleep"};
// The modes of the wraps in one word (0 until the profiler thread has read the keys: the wraps then call through).
// Bits 0-4: switch_wake_boost, the kinds of wait a thread of the game's priority (0x3B) leaves one priority higher.
// Horizon does not let a woken thread take a core from one of its own priority: it queues behind it until a core's
// thread blocks or the 10 ms slice ends (never, on core 3). At 0x3A while it is blocked, it takes its last core at
// once when woken, and goes back to 0x3B before it runs any of the game's code (as the current thread it stays at
// the front), so every game thread still runs at one priority and is sliced as before.
constexpr u32 kBoostAddress = 1, kBoostCondvar = 2, kBoostLock = 4, kBoostSleep = 8, kBoostHandles = 16, kBoostAll = 31;
constexpr u32 kWaitStatsBit = 1u << 31;
std::atomic<u32> g_wait_modes{0};
std::vector<std::string> g_boost_skip;  // switch_wake_boost_skip: name prefixes of threads never boosted
bool WaitStatsOn() { return (g_wait_modes.load(std::memory_order_relaxed) & kWaitStatsBit) != 0; }

// aw-nx (2026-11-30): with switch_wait_stats, every core's idle time over the report's interval. A core's idle count
// can only be asked from that core, so the profiler thread (0x2A) visits each of the process's cores once a report.
double g_core_idle_pct[4] = {-1.0, -1.0, -1.0, -1.0};
void SampleCoresIdle() {
  static u64 last_idle[4], last_at[4];
  s32 preferred = -2;
  u64 mask = 0, process_mask = 0;
  if (R_FAILED(svcGetThreadCoreMask(&preferred, &mask, CUR_THREAD_HANDLE)) ||
      R_FAILED(svcGetInfo(&process_mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)))
    return;
  for (int core = 0; core < 4; ++core) {
    g_core_idle_pct[core] = -1.0;
    if (!((process_mask >> core) & 1) || R_FAILED(__real_svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 1u << core)) ||
        int(svcGetCurrentProcessorNumber()) != core)
      continue;
    u64 idle = 0;
    if (R_FAILED(svcGetInfo(&idle, InfoType_IdleTickCount, INVALID_HANDLE, u64(core)))) continue;
    const u64 at = armGetSystemTick();
    if (last_at[core] != 0 && at > last_at[core])
      g_core_idle_pct[core] = 100.0 * double(idle - last_idle[core]) / double(at - last_at[core]);
    last_idle[core] = idle;
    last_at[core] = at;
  }
  __real_svcSetThreadCoreMask(CUR_THREAD_HANDLE, preferred, u32(mask));
}

struct Slot {
  std::atomic<u32> handle{0};
  char name[32]{};
  // Only the profiler thread touches these:
  u32 seen = 0;
  u64 last_ticks = 0;
  bool busy = true;
  double cpu = 0.0;
  // sasrt-nx (2026-11-09; port 58, the guest threads' 16 MB host stacks: ~500 MB of heap in SASRT): the deepest the
  // sampled sp has been below the top of its stack mapping (svcQueryMemory of sp), since the slot's thread registered.
  std::atomic<u64> stack_deepest{0};
  // blur-nx (2026-11-13, M-44 of Blur's docs/cpu-moonshots-50-1113.md; the census of #34 in docs/cpu-near-exact-50-1113.md):
  // the thread's svcSleepThread calls by kind, written by the thread itself (its slot found once, a thread_local), read
  // by the report: yields (0, -1, -2), short sleeps (up to 1 ms) and the ticks spent inside them, longer sleeps.
  std::atomic<u64> yields{0}, sleeps{0}, sleep_ticks{0}, long_sleeps{0};
  u64 last_yields = 0, last_sleeps = 0, last_sleep_ticks = 0, last_long = 0;  // the profiler thread's
  double yields_s = 0.0, sleeps_s = 0.0, sleep_ms = 0.0, long_s = 0.0;
  // aw-nx (2026-11-30): WaitKind's counters, written by the thread itself; the report's last values and differences.
  std::atomic<u64> wv[kWaitVals]{};
  std::atomic<u64> late_worst{0};
  std::atomic<u64> tls{0};  // aw-nx (2026-12-01, switch_core_trace): its thread-local region, noted by the thread itself
  u64 wv_last[kWaitVals]{}, wv_delta[kWaitVals]{}, late_worst_shown = 0;
};
Slot g_slots[kMaxThreads];
std::atomic<u64> g_stack_deepest_all{0};  // port 58: the deepest of any thread so far
// Exclusive core for the hottest guest thread (the game's main thread): -1 = off. See ApplyExclusiveCore.
std::atomic<int> g_exclusive_core{-1};
std::atomic<bool> g_light_core{false};
std::atomic<bool> g_core_render{false};

struct Sample {
  u64 pc;
  u64 lr;
  u64 frames[kFrames];  // return addresses along the x29 chain
  u16 slot;
  // ssasr-nx (2026-11-27, loads batch M1): with switch_profile_addresses, the access of the sampled instruction (kind 0:
  // not a load or store; size 0: a vector structure access, its size not worked out) and where it falls (AddrClass).
  u8 ea_kind;
  u8 ea_size;
  u8 ea_class;
  u64 tick;  // when it was taken (armGetSystemTick), to separate those from long frames
  u64 ea;
};

// ssasr-nx (2026-11-27, loads batch M1: L30, the mirror-window census, with L28's L1 sets, L48's heap placement and
// L78's line-crossing loads): the TLB test (banjo_tlb_test_s) put a scattered access to the 0xE0000000 view at +34 ns,
// against +1-4 ns in the others: that view maps the physical memory 0x1000 further on (xmemory.cpp's map_info, the
// 360's own layout), so its 2 MB chunks never line up with their backing and the kernel maps it with 4 KB pages. Which
// view the game thread's loads go to says whether that is worth anything. So each sample at a load or store decodes the
// instruction (A64's load/store class) and works out its address from the paused thread's registers.
bool g_addr_census = false;
enum : u8 { kAccNone = 0, kAccLoad = 1, kAccStore = 2, kAccPrefetch = 3 };
constexpr unsigned kAddrClasses = 12;
const char* const kAddrClassNames[kAddrClasses] = {
    "?",          "guest 0-1 MB (cards)", "guest 00-3F",     "guest 40-7F", "guest image 80-9F", "guest A0 (64 KB)",
    "guest C0 (16 MB)", "guest E0 (4 KB)", "window over 4 GB", "host stack",  "host module",       "host other"};

u64 CtxReg(const ThreadContext& c, unsigned n, bool sp31) {
  if (n < 29) return c.cpu_gprs[n].x;
  if (n == 29) return c.fp;
  if (n == 30) return c.lr;
  return sp31 ? c.sp : 0;
}

u64 SignExtend(u64 v, unsigned bits) {
  const u64 m = u64(1) << (bits - 1);
  v &= (u64(1) << bits) - 1;
  return (v ^ m) - m;
}

// The access of A64 instruction `i` at `pc` with the registers of `c`: its kind, address and size in bytes.
u8 DecodeAccess(u32 i, u64 pc, const ThreadContext& c, u64& ea, u8& size) {
  ea = 0;
  size = 0;
  if ((i & 0x0A000000u) != 0x08000000u) return kAccNone;  // op0 x1x0: loads and stores
  const u64 xn = CtxReg(c, (i >> 5) & 31, true);
  const bool v = (i >> 26) & 1;
  if ((i & 0x3F000000u) == 0x08000000u) {  // exclusive, acquire, release
    ea = xn;
    size = u8(1u << (i >> 30));
    if ((i >> 21) & 1) size = u8(size * 2);
    return ((i >> 22) & 1) ? kAccLoad : kAccStore;
  }
  if ((i & 0x3B000000u) == 0x18000000u) {  // literal
    ea = pc + (SignExtend((i >> 5) & 0x7FFFF, 19) << 2);
    const unsigned opc = i >> 30;
    if (!v && opc == 3) return kAccPrefetch;
    size = v ? u8(4u << opc) : u8(opc == 1 ? 8 : 4);
    return kAccLoad;
  }
  if ((i & 0xBE000000u) == 0x0C000000u) {  // vector structures (ld1/st1 and the rest), base only
    ea = xn;
    return ((i >> 22) & 1) ? kAccLoad : kAccStore;
  }
  if ((i & 0x38000000u) == 0x28000000u) {  // pairs
    const unsigned opc = i >> 30;
    const unsigned scale = v ? 2 + opc : (opc == 2 ? 3 : 2);
    const unsigned mode = (i >> 23) & 3;  // 0 offset (no allocate), 1 post-index, 2 offset, 3 pre-index
    ea = mode == 1 ? xn : xn + (SignExtend((i >> 15) & 0x7F, 7) << scale);
    size = u8(2u << scale);
    return ((i >> 22) & 1) ? kAccLoad : kAccStore;
  }
  if ((i & 0x38000000u) == 0x38000000u) {  // one register
    const unsigned sz = i >> 30, opc = (i >> 22) & 3;
    const unsigned scale = (v && (opc & 2)) ? 4 : sz;
    u8 kind;
    if (!v && sz == 3 && opc == 2) {
      kind = kAccPrefetch;
    } else if (v) {
      kind = (opc & 1) ? kAccLoad : kAccStore;
    } else {
      kind = opc == 0 ? kAccStore : kAccLoad;
    }
    if ((i >> 24) & 1) {  // unsigned scaled offset
      ea = xn + (u64((i >> 10) & 0xFFF) << scale);
    } else if (!((i >> 21) & 1)) {  // unscaled, post-index, unprivileged, pre-index
      ea = ((i >> 10) & 3) == 1 ? xn : xn + SignExtend((i >> 12) & 0x1FF, 9);
    } else if (((i >> 10) & 3) == 2) {  // register offset
      u64 m = CtxReg(c, (i >> 16) & 31, false);
      const unsigned option = (i >> 13) & 7;
      if (option == 2) {
        m = u32(m);
      } else if (option == 6) {
        m = u64(s64(s32(u32(m))));
      }
      ea = xn + (m << (((i >> 12) & 1) ? scale : 0));
    } else {
      return kAccNone;  // the v8.1 atomics: not on this CPU
    }
    size = u8(1u << scale);
    return kind;
  }
  return kAccNone;
}

// Where an address falls: a guest view (the window's 4 GB), past it, the thread's own stack, the executable, the rest.
u8 AddrClass(u64 ea, u64 sp, u64 gm, u64 image) {
  if (gm && ea >= gm && ea - gm < 0x100000000ull) {
    const u64 g = ea - gm;
    if (g < 0x100000) return 1;
    if (g < 0x40000000) return 2;
    if (g < 0x80000000) return 3;
    if (g < 0xA0000000) return 4;
    if (g < 0xC0000000) return 5;
    if (g < 0xE0000000) return 6;
    return 7;
  }
  if (gm && ea >= gm + 0x100000000ull && ea < gm + 0x130000000ull) return 8;
  if (ea + 0x10000 >= sp && ea < sp + 0x100000) return 9;
  if (ea >= image && ea < image + 0x10000000) return 10;
  return 11;
}

/*
 * Long frame windows. The renderer calls RexSwitchPerfHitch with the interval of every frame over
 * 45 ms; the report separates the samples taken inside those intervals and says what each thread was
 * doing right then (section "during the hitches"). Only works with stacks_profile.flag.
 */
constexpr size_t kMaxHitches = 256;
struct WindowHitch {
  u64 start;
  u64 end;
};
WindowHitch g_hitches[kMaxHitches];
std::atomic<u32> g_num_hitches{0};
Sample g_samples[kMaxSamples];
size_t g_sample_count = 0;

// blur-nx (2026-11-13, cycle 3, M-39's kind: Blur's docs/cpu-moonshots-50-1113.md): the counters in kCounterShards sets
// on lines of their own, a thread's set picked by its TLS slot (tpidrro_el0, one register read; libnx's slots are 0x200
// bytes apart). They were one array every thread added to: the kernel's REX_SYS_COUNT sites alone ~20,000 times a
// second in Blur's races (ObjectTable lookups 11,700, signals with nobody blocked 8,000), each add an exclusive
// load/store loop on a line other cores had just written. Two threads that share a set still count right (atomic
// adds); CounterRead sums the sets. The max counters (RexSwitchPerfMax, 23) are set 0's alone (nothing adds to them).
constexpr unsigned kCounterShards = 8;
struct alignas(64) CounterShard {
  std::atomic<u64> c[kCounterCount];
};
CounterShard g_counter_shards[kCounterShards];

inline std::atomic<u64>& CounterOf(unsigned id) {
  const uintptr_t tls = reinterpret_cast<uintptr_t>(armGetTls());
  return g_counter_shards[(tls >> 9) % kCounterShards].c[id];
}

u64 CounterRead(unsigned id) {
  u64 sum = 0;
  for (const CounterShard& shard : g_counter_shards) {
    sum += shard.c[id].load(std::memory_order_relaxed);
  }
  return sum;
}

/*
 * Wrapped libnx calls (see the file header): how many, how much time inside and, where it makes
 * sense, how many bytes. They are constant-initialized, so they are valid even if someone calls
 * before the constructors.
 */
enum : unsigned {
  kFenceQuery,     // nvFenceWait with wait 0
  kFenceWait,       // nvFenceWait with wait
  kKickoff,           // nvGpuChannelKickoff
  kNvMapCached,     // nvMapCreate with CPU cache
  kNvMapNoCache,     // nvMapCreate without CPU cache
  kReserveAddress,  // nvAddressSpaceAllocFixed
  kMappingGpu,          // nvioctlNvhostAsGpu_MapBufferEx
  kCacheClean,        // armDCacheClean
  kQueueBuffer,       // nwindowQueueBuffer
  kDequeueBuffer,     // bqDequeueBuffer
  kSleep0,            // svcSleepThread(0)
  kSleepYield,        // svcSleepThread(-1 o -2)
  kSleepShort,        // up to 1 ms
  kSleepLong,        // over 1 ms
  kCallsCount,
};
struct Calls {
  std::atomic<u64> n{0};
  std::atomic<u64> ticks{0};
  std::atomic<u64> bytes{0};
};
// blur-nx (2026-11-13, cycle 3, M-39's kind: Blur's docs/cpu-moonshots-50-1113.md): the counters in kCallShards sets, a
// thread's set picked by its TLS slot (tpidrro_el0, one register read; libnx's slots are 0x200 bytes apart), each set on
// lines of its own. They were one array every thread added to: svcSleepThread alone ~4,500 times a second from the job
// workers' yields (each add an exclusive load/store loop on a line the other cores had just written). Two threads that
// share a set still count right (the adds are atomic); the report sums the sets.
constexpr unsigned kCallShards = 8;
struct alignas(64) CallShard {
  Calls calls[kCallsCount];
};
CallShard g_call_shards[kCallShards];

inline Calls& CallsOf(unsigned id) {
  const uintptr_t tls = reinterpret_cast<uintptr_t>(armGetTls());
  return g_call_shards[(tls >> 9) % kCallShards].calls[id];
}

// blur-nx (2026-11-17, the Renut audit's #29): the wrapped libnx calls' counters (the "libnx per second" line), off
// with the title's switch_perf_count_calls = false (read by ProfilerMain after its warm-up; counted until then): a
// shipping config that reads no reports skips a clock read and two atomics per kick, mapping, cache clean and yield.
std::atomic<bool> g_count_calls{true};

inline void Note(unsigned id, u64 from, u64 bytes = 0) {
  if (!g_count_calls.load(std::memory_order_relaxed)) return;
  const u64 ticks = armGetSystemTick() - from;
  Calls& l = CallsOf(id);
  l.n.fetch_add(1, std::memory_order_relaxed);
  l.ticks.fetch_add(ticks, std::memory_order_relaxed);
  if (bytes) {
    l.bytes.fetch_add(bytes, std::memory_order_relaxed);
  }
}

/*
 * Automatic A/B tests. Each report (10 s) removes one part of the GPU work: those commands (draw or
 * dispatch) stop being recorded, but everything else stays the same, so the state does not break.
 * The image looks wrong while the mode lasts; that is expected. If with "nothing" it is just as
 * slow, the cost is not in the work but in something fixed (submissions, driver).
 */
struct Mode {
  u32 mask;
  const char* name;
};
constexpr Mode kModes[] = {
    {0, "normal"},
    {1, "no draws"},
    {2, "no transfers"},
    {4, "no resolves"},
    {8, "no texture loads"},
    {16, "no presentation effect"},
    {32, "no tile dispatch"},
    {63, "nothing"},
};
constexpr size_t kModeCount = sizeof(kModes) / sizeof(kModes[0]);

/*
 * A/B tests, started by hand
 *
 * They used to be enabled with this constant and rotate on their own from startup. That is no good:
 * the game takes a while to reach a race, and on the way it spent its time in modes with drawing
 * turned off. Once they were left on by mistake and the game did not even reach the title screen.
 *
 * Now the player starts the rotation with L+R+ZL from inside the race, which is the only place where
 * the measurement is useful. From then on it removes one part of the GPU work per report, goes once
 * through the eight modes and returns to "normal".
 *
 * How to read it. If with "nothing" the game is just as slow, the cost is not in the GPU work but
 * in something fixed: submissions, the driver, or the guest itself. If FPS shoots up, the mode where
 * it rises most points to the culprit.
 */
std::atomic<bool> g_ab_active{false};
std::atomic<u32> g_skip_mask{0};

extern "C" void RexSwitchPerfToggleAb(void) {
  const bool new_value = !g_ab_active.load(std::memory_order_relaxed);
  g_ab_active.store(new_value, std::memory_order_relaxed);
  if (!new_value) {
    g_skip_mask.store(0, std::memory_order_relaxed);
  }
}

/*
 * Horizon limits how much memory a process may map (LimitableResource_Memory). Our
 * guest memory model maps each chunk several times (the shadow and once per 360
 * view), so that limit is the real ceiling, not free memory. When it runs out,
 * even committing 4 KB fails with 2001-0103 (resource exhausted).
 */
void LimitOfMapping(u64* used_mb, u64* cap_mb, u64* process_mb, u64* total_mb) {
  *used_mb = *cap_mb = *process_mb = *total_mb = 0;
  u64 v = 0;
  if (R_SUCCEEDED(svcGetInfo(&v, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0))) {
    *process_mb = v >> 20;
  }
  if (R_SUCCEEDED(svcGetInfo(&v, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0))) {
    *total_mb = v >> 20;
  }
  Handle reslimit = INVALID_HANDLE;
  if (R_FAILED(svcGetInfo(&v, InfoType_ResourceLimit, CUR_PROCESS_HANDLE, 0))) {
    return;
  }
  reslimit = static_cast<Handle>(v);
  s64 actual = 0, cap = 0;
  if (R_SUCCEEDED(svcGetResourceLimitCurrentValue(&actual, reslimit, LimitableResource_Memory))) {
    *used_mb = static_cast<u64>(actual) >> 20;
  }
  if (R_SUCCEEDED(svcGetResourceLimitLimitValue(&cap, reslimit, LimitableResource_Memory))) {
    *cap_mb = static_cast<u64>(cap) >> 20;
  }
  svcCloseHandle(reslimit);
}

u64 g_base = 0, g_text_lo = 0, g_text_hi = 0;
Thread g_thread;

void Register(Handle h) {
  if (!h) {
    return;
  }
  for (auto& s : g_slots) {
    u32 expected = 0;
    if (s.handle.compare_exchange_strong(expected, h)) {
      s.name[0] = 0;
      s.stack_deepest.store(0, std::memory_order_relaxed);  // port 58
      s.last_yields = s.yields.load(std::memory_order_relaxed);  // blur-nx (M-44): a reused slot's counts go on
      s.last_sleeps = s.sleeps.load(std::memory_order_relaxed);
      s.last_sleep_ticks = s.sleep_ticks.load(std::memory_order_relaxed);
      s.last_long = s.long_sleeps.load(std::memory_order_relaxed);
      for (unsigned k = 0; k < kWaitVals; ++k) s.wv_last[k] = s.wv[k].load(std::memory_order_relaxed);
      return;
    }
  }
}

void Unregister(Handle h) {
  if (!h) {
    return;
  }
  for (auto& s : g_slots) {
    u32 expected = h;
    if (s.handle.compare_exchange_strong(expected, 0)) {
      return;
    }
  }
}

bool InText(u64 addr) { return addr >= g_text_lo && addr < g_text_hi; }

void PrintAddr(FILE* f, u64 addr) {
  if (InText(addr)) {
    std::fprintf(f, "image+0x%" PRIx64, addr - g_base);
  } else {
    std::fprintf(f, "0x%016" PRIx64, addr);
  }
}

/*
 * Is the pc right after a system call? Then the thread is waiting in the kernel,
 * not using CPU.
 */
bool AfterSvc(u64 pc) {
  if (!InText(pc) || pc < g_text_lo + 4) {
    return false;
  }
  // A thread blocked in the kernel reports either the svc itself or the instruction after it as its pc
  // (on this firmware the svc itself: every thread showed 0 % in the kernel with only the pc - 4 check).
  auto is_svc = [](u32 insn) { return (insn & 0xFFE0001Fu) == 0xD4000001u; };
  return is_svc(*reinterpret_cast<const u32*>(pc - 4)) ||
         (InText(pc + 4) && is_svc(*reinterpret_cast<const u32*>(pc)));
}

struct Count {
  u64 addr;
  u32 n;
};

std::vector<Count> Histogram(std::vector<u64>& addrs) {
  std::sort(addrs.begin(), addrs.end());
  std::vector<Count> out;
  for (u64 a : addrs) {
    if (out.empty() || out.back().addr != a) {
      out.push_back({a, 1});
    } else {
      ++out.back().n;
    }
  }
  std::sort(out.begin(), out.end(), [](const Count& x, const Count& y) { return x.n > y.n; });
  return out;
}

// renut-ultimate (with ssasr-nx's thread names): an unnamed guest thread, by either form of its name.
static bool GuestThreadName(const char* n) {
  return std::strncmp(n, "XThread", 7) == 0 || std::strncmp(n, "XT@", 3) == 0;
}

/*
 * Exclusive core (RexSwitchPerfExclusiveCore): once the hottest guest thread ("XThread...", the game's main
 * thread in gameplay) uses more than 60 % of a core, it is pinned to core K alone and every other registered
 * thread loses core K from its mask (threads pinned to K alone are left alone). Re-applied at every report
 * so that threads created later move off K too. Same work, different placement: the main thread no longer
 * shares its core with the ring thread and the C20 worker, which run at a higher priority (0x2C < 0x3B).
 */
void ApplyExclusiveCore(FILE* f, const std::vector<size_t>& order) {
  static u32 pinned = 0;
  const int k = g_exclusive_core.load(std::memory_order_relaxed);
  if (k < 0 || k > 2) return;
  const u64 bit = 1ull << k;
  if (!pinned) {
    for (size_t i : order) {
      const Slot& s = g_slots[i];
      if (!GuestThreadName(s.name)) continue;
      if (s.cpu < 60.0) break;
      if (R_SUCCEEDED(svcSetThreadCoreMask(s.handle.load(), k, bit))) {
        pinned = s.handle.load();
        std::fprintf(f, "-- exclusive core %d for \"%s\" (CPU %.1f%%)\n", k, s.name, s.cpu);
      }
      break;
    }
    if (!pinned) return;
  }
  // 20 + K: also raise the second-hottest guest thread (UE3's render thread, the main thread's critical
  // path since C45) above the ring thread and the C20 worker (0x2C), which preempted it on cores 0-1.
  static u32 raised = 0;
  if (g_core_render.load(std::memory_order_relaxed) && !raised) {
    for (size_t i : order) {
      const Slot& s = g_slots[i];
      if (s.handle.load() == pinned || !GuestThreadName(s.name)) continue;
      if (s.cpu < 35.0) break;
      if (R_SUCCEEDED(svcSetThreadPriority(s.handle.load(), 0x2B))) {
        raised = s.handle.load();
        std::fprintf(f, "-- priority 0x2B for \"%s\" (CPU %.1f%%)\n", s.name, s.cpu);
      }
      break;
    }
  }
  const bool light = g_light_core.load(std::memory_order_relaxed);
  for (size_t i = 0; i < kMaxThreads; ++i) {
    const u32 h = g_slots[i].handle.load();
    if (!h || h == pinned) continue;
    s32 preferred = -1;
    u64 mask = 0;
    if (R_FAILED(svcGetThreadCoreMask(&preferred, &mask, h))) continue;
    // Light guest threads (audio, streaming: under 35 % of a core) may use the main thread's spare time on K,
    // which leaves cores 0-1 to the ring and render threads. Same priority as the main thread (0x3B): they
    // only run on K while it waits.
    if (light && GuestThreadName(g_slots[i].name) && g_slots[i].cpu < 35.0) {
      if (mask == 0x6 || mask == 0x5 || mask == 0x3) svcSetThreadCoreMask(h, -3, mask | bit);
      continue;
    }
    if (!(mask & bit) || mask == bit) continue;
    const u64 new_entry = mask & ~bit;
    if (preferred == k || (preferred >= 0 && !(new_entry & (1ull << preferred)))) preferred = -1;
    svcSetThreadCoreMask(h, preferred, new_entry);
  }
}

// ssasr-nx (2026-11-27, loads batch M1): the address census's lines, one block per thread with 50 or more samples at a
// load or store in this window (samples sorted by slot; those waiting in the kernel left out).
void AddressCensus(FILE* f, const std::vector<Sample>& samples, const std::vector<size_t>& order) {
  const u64 gm = reinterpret_cast<u64>(RexGmBase());
  bool header = false;
  for (size_t i : order) {
    u32 running = 0, mem = 0, crossing = 0;
    u32 kinds[4]{}, cls[kAddrClasses]{};
    std::vector<u32> regions(256, 0);  // the guest's 16 MB regions
    std::vector<u32> sets(256, 0);     // L1 data sets: host virtual address bits 6-13 (32 KB, 2 ways, 64-byte lines)
    std::vector<u64> pages, blocks;
    std::vector<const Sample*> mems;  // loads batch M5: the busiest sets' lines
    for (const Sample& m : samples) {
      if (m.slot != i || AfterSvc(m.pc)) continue;
      ++running;
      if (!m.ea_kind) continue;
      ++mem;
      mems.push_back(&m);
      ++kinds[m.ea_kind & 3];
      ++cls[m.ea_class < kAddrClasses ? m.ea_class : 0];
      if (m.ea_size && (m.ea & 63) + m.ea_size > 64) ++crossing;
      if (m.ea_class >= 1 && m.ea_class <= 7) ++regions[u32((m.ea - gm) >> 24) & 255];
      ++sets[(m.ea >> 6) & 255];
      pages.push_back(m.ea >> 12);
      blocks.push_back(m.ea >> 21);
    }
    if (mem < 50) continue;
    if (!header) {
      std::fprintf(f, "\n== addresses at the sampled loads and stores (switch_profile_addresses) ==\n");
      header = true;
    }
    std::sort(pages.begin(), pages.end());
    std::sort(blocks.begin(), blocks.end());
    const size_t npages = size_t(std::unique(pages.begin(), pages.end()) - pages.begin());
    const size_t nblocks = size_t(std::unique(blocks.begin(), blocks.end()) - blocks.begin());
    const Slot& s = g_slots[i];
    std::fprintf(f,
                 "-- thread \"%s\": %u samples running, %u at a load or store (%u loads, %u stores, %u prefetches), %u "
                 "crossing a 64-byte line; %zu distinct 4 KB pages, %zu distinct 2 MB blocks\n",
                 s.name[0] ? s.name : "?", running, mem, kinds[kAccLoad], kinds[kAccStore], kinds[kAccPrefetch],
                 crossing, npages, nblocks);
    std::fprintf(f, "   where:");
    for (unsigned c = 1; c < kAddrClasses; ++c) {
      if (cls[c]) std::fprintf(f, " %s %.1f%% (%u);", kAddrClassNames[c], double(cls[c]) * 100.0 / double(mem), cls[c]);
    }
    if (cls[0]) std::fprintf(f, " ? %u;", cls[0]);
    std::fputc('\n', f);
    std::vector<std::pair<u32, u32>> top;
    for (u32 r = 0; r < 256; ++r) {
      if (regions[r]) top.push_back({regions[r], r});
    }
    std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::fprintf(f, "   guest 16 MB regions (%zu):", top.size());
    for (size_t k = 0; k < top.size() && k < 16; ++k) {
      std::fprintf(f, " %08X %.1f%%", top[k].second << 24, double(top[k].first) * 100.0 / double(mem));
    }
    std::fputc('\n', f);
    top.clear();
    for (u32 r = 0; r < 256; ++r) {
      if (sets[r]) top.push_back({sets[r], r});
    }
    std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::fprintf(f, "   L1 sets used %zu of 256; the most in one set:", top.size());
    for (size_t k = 0; k < top.size() && k < 8; ++k) {
      std::fprintf(f, " %u (set %02X)", top[k].first, top[k].second);
    }
    std::fputc('\n', f);
    // ssasr-nx (2026-11-27, loads batch M6): the executable's most sampled lines (its globals, tables, literal pools),
    // as image offsets for the map file: which of them are read-only data, the one place L26 found a TLB cost.
    {
      std::vector<std::pair<u64, u32>> lines;
      for (const Sample* m : mems) {
        if (m->ea_class != 10) continue;
        const u64 line = (m->ea - g_base) >> 6;
        auto it = std::find_if(lines.begin(), lines.end(), [line](const auto& p) { return p.first == line; });
        if (it != lines.end()) {
          ++it->second;
        } else if (lines.size() < 512) {
          lines.push_back({line, 1});
        }
      }
      std::sort(lines.begin(), lines.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
      std::fprintf(f, "   module lines (%zu):", lines.size());
      for (size_t k = 0; k < lines.size() && k < 16; ++k) {
        std::fprintf(f, " %u image+0x%" PRIx64 ";", lines[k].second, lines[k].first << 6);
      }
      std::fputc('\n', f);
    }
    // ssasr-nx (2026-11-27, loads batch L80): the rest (not guest memory, the thread's stack or the executable: the
    // host heap, PPCContext, the renderer's memory) by the kernel's region (svcQueryMemory, here in the report, not in
    // the sampler): its type, permissions and attributes, so a read of uncached or device-mapped memory (a GPU buffer
    // read back on the CPU: hundreds of ns a line) would show.
    {
      struct Region {
        u64 addr, size;
        u32 type, attr, perm, samples, loads;
      };
      std::vector<Region> regs;
      u32 rest = 0;
      for (const Sample* m : mems) {
        if (m->ea_class != 11) continue;
        ++rest;
        auto it = std::find_if(regs.begin(), regs.end(),
                               [m](const Region& r) { return m->ea >= r.addr && m->ea - r.addr < r.size; });
        if (it == regs.end()) {
          MemoryInfo mi{};
          u32 pi = 0;
          if (regs.size() >= 256 || R_FAILED(svcQueryMemory(&mi, &pi, m->ea)) || mi.size == 0) continue;
          regs.push_back({mi.addr, mi.size, mi.type, mi.attr, mi.perm, 0, 0});
          it = regs.end() - 1;
        }
        ++it->samples;
        if ((m->ea_kind & 3) == kAccLoad) ++it->loads;
      }
      std::sort(regs.begin(), regs.end(), [](const Region& a, const Region& b) { return a.samples > b.samples; });
      u32 uncached = 0, device = 0;
      for (const Region& r : regs) {
        if (r.attr & MemAttr_IsUncached) uncached += r.samples;
        if (r.attr & MemAttr_IsDeviceMapped) device += r.samples;
      }
      std::fprintf(f, "   the rest by region (%zu regions, %u samples; uncached %u, device-mapped %u):", regs.size(),
                   rest, uncached, device);
      for (size_t k = 0; k < regs.size() && k < 8; ++k) {
        const Region& r = regs[k];
        std::fprintf(f, " %u (%u loads) 0x%" PRIx64 "+%" PRIu64 " KB type %u attr %X perm %X;", r.samples, r.loads,
                     r.addr, r.size >> 10, r.type, r.attr, r.perm);
      }
      std::fputc('\n', f);
    }
    // ssasr-nx (2026-11-27, loads batch M5): the distinct lines of the three busiest sets, with their samples and
    // places (guest address, image+offset, stack, or the host address): one line many times is a hot line; three or
    // more, each often, in a 2-way set is a conflict.
    for (size_t k = 0; k < top.size() && k < 3; ++k) {
      std::vector<std::pair<u64, u32>> lines;  // (line address, samples)
      u8 line_class[16]{};
      for (const Sample* m : mems) {
        if (((m->ea >> 6) & 255) != top[k].second) continue;
        const u64 line = m->ea >> 6;
        auto it = std::find_if(lines.begin(), lines.end(), [line](const auto& p) { return p.first == line; });
        if (it != lines.end()) {
          ++it->second;
        } else if (lines.size() < 16) {
          line_class[lines.size()] = m->ea_class;
          lines.push_back({line, 1});
        }
      }
      std::fprintf(f, "   set %02X: %zu lines:", top[k].second, lines.size());
      for (size_t j = 0; j < lines.size() && j < 8; ++j) {
        const u64 a = lines[j].first << 6;
        const u8 c = line_class[j];
        if (c >= 1 && c <= 7) {
          std::fprintf(f, " %u guest %08X;", lines[j].second, u32(a - gm));
        } else if (c == 10) {
          std::fprintf(f, " %u image+0x%" PRIx64 ";", lines[j].second, a - g_base);
        } else {
          std::fprintf(f, " %u %s 0x%" PRIx64 ";", lines[j].second, c < kAddrClasses ? kAddrClassNames[c] : "?", a);
        }
      }
      std::fputc('\n', f);
    }
  }
}

void Report(u64 elapsed_ticks, u64 tick_freq, u64 counters_last[kCounterCount],
            const char* mode) {
  const double seconds = double(elapsed_ticks) / double(tick_freq);

  u64 counters_now[kCounterCount];
  for (unsigned i = 0; i < kCounterCount; ++i) {
    counters_now[i] = CounterRead(i);
  }

  // CPU of each thread over the interval, as % of one core.
  std::vector<size_t> order;
  for (size_t i = 0; i < kMaxThreads; ++i) {
    Slot& s = g_slots[i];
    const u32 h = s.handle.load();
    if (!h) {
      s.seen = 0;
      continue;
    }
    u64 ticks = 0;
    if (R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCount, h, UINT64_MAX))) {
      continue;
    }
    if (s.seen != h) {  // new thread: no interval yet
      s.seen = h;
      s.last_ticks = ticks;
      s.busy = true;
      s.cpu = 0.0;
      continue;
    }
    s.cpu = double(ticks - s.last_ticks) * 100.0 / double(elapsed_ticks);
    s.last_ticks = ticks;
    {  // blur-nx (2026-11-13, M-44): the thread's sleeps and yields in the interval
      const double seconds = double(elapsed_ticks) / double(armGetSystemTickFreq());
      const u64 y = s.yields.load(std::memory_order_relaxed), n = s.sleeps.load(std::memory_order_relaxed);
      const u64 t = s.sleep_ticks.load(std::memory_order_relaxed), l = s.long_sleeps.load(std::memory_order_relaxed);
      s.yields_s = double(y - s.last_yields) / seconds;
      s.sleeps_s = double(n - s.last_sleeps) / seconds;
      s.sleep_ms = n != s.last_sleeps ? double(t - s.last_sleep_ticks) * 1000.0 / double(armGetSystemTickFreq()) /
                                            double(n - s.last_sleeps)
                                      : 0.0;
      s.long_s = double(l - s.last_long) / seconds;
      s.last_yields = y;
      s.last_sleeps = n;
      s.last_sleep_ticks = t;
      s.last_long = l;
    }
    for (unsigned k = 0; k < kWaitVals; ++k) {  // aw-nx: the waits of the interval
      const u64 v = s.wv[k].load(std::memory_order_relaxed);
      s.wv_delta[k] = v - s.wv_last[k];
      s.wv_last[k] = v;
    }
    s.late_worst_shown = s.late_worst.exchange(0, std::memory_order_relaxed);
    /*
     * All threads are sampled, including those that use no CPU. In a hang caused by
     * a wait, the thread that matters is exactly that one: the stopped one.
     */
    s.busy = true;
    order.push_back(i);
  }
  std::sort(order.begin(), order.end(),
            [](size_t a, size_t b) { return g_slots[a].cpu > g_slots[b].cpu; });

  FILE* f = g_write_reports ? std::fopen(ReportPath().c_str(), "a") : nullptr;  // banjo-nx (port 230)
  if (!f) {
    g_sample_count = 0;
    return;
  }

  ApplyExclusiveCore(f, order);

  u64 lim_used = 0, lim_cap = 0, proc_used = 0, proc_total = 0;
  LimitOfMapping(&lim_used, &lim_cap, &proc_used, &proc_total);

  double total_cpu = 0.0;
  for (size_t i : order) {
    total_cpu += g_slots[i].cpu;
  }
  std::fprintf(f,
               "==== %.1f s | mode: %s | game %.1f fps | CPU total %.0f%% (400%% = 4 cores) | faults/s: "
               "emulated read %.0f, SDK handler %.0f, emulated retry %.0f, SEH %.0f, "
               "physical committed %.0f, views %.0f | guest %zu/%zu MB (backing/mapped) | "
               "mapping limit %llu/%llu MB, process %llu/%llu MB | "
               "samples %zu | watching: %s | samplers: %.0f new/s, %.0f stalls/s\n",
               seconds, mode, double(counters_now[0] - counters_last[0]) / seconds, total_cpu,
               double(counters_now[1] - counters_last[1]) / seconds,
               double(counters_now[2] - counters_last[2]) / seconds,
               double(counters_now[3] - counters_last[3]) / seconds,
               double(counters_now[4] - counters_last[4]) / seconds,
               double(counters_now[17] - counters_last[17]) / seconds,
               double(counters_now[18] - counters_last[18]) / seconds,
               RexGmCommittedBytes() >> 20, RexGmMappedBytes() >> 20,
               (u64)lim_used, (u64)lim_cap, (u64)proc_used, (u64)proc_total, g_sample_count,
                (RexGmProtectionMode() == 1   ? "permissions (readable pages)"
                 : RexGmProtectionMode() == 2 ? "unmapping (every read faults)"
                                              : "untested"),
                double(counters_now[20] - counters_last[20]) / seconds,
                double(counters_now[19] - counters_last[19]) / seconds);
  // Work the game sends to the GPU, per presented frame. One screen is
  // 1280x720 = 921,600 pixels.
  const auto delta = [&](unsigned id) { return double(counters_now[id] - counters_last[id]); };
  const double frames = delta(0);
  // Mix clipping before conversion to 16 bits (21 samples above 1.0, 22 buffers with a peak of 0.98 or
  // more, 23 maximum peak of the interval in ten-thousandths) and the console mode, for the crackling
  // in handheld mode.
  const u64 audio_peak = g_counter_shards[0].c[23].exchange(0, std::memory_order_relaxed);  // a max: set 0's
  std::fprintf(f,
               "     audio: %.0f client blocks mixed, %.0f requests without data, "
               "%.0f/%.0f audout buffers with non-zero PCM, %.0f saturated samples (above 1.0 before clipping), "
               "%.0f buffers with a peak of 0.98 or more, maximum peak %.3f | audout played %.0f samples (%.0f Hz), "
               "%.0f wakes with every buffer released | console in %s mode\n",
               delta(24), delta(25), delta(26), delta(27), delta(21), delta(22), double(audio_peak) / 10000.0,
               delta(57), delta(57) / seconds, delta(58),
               rex::ui::switch_saltynx::BaseMode(appletGetOperationMode() == AppletOperationMode_Console)
                   ? "docked"
                   : "handheld");
  // Reverse-NX state as is, without interpretation. A whole test session was wasted because its
  // overlay said "Docked" while "Controlled by system" was Yes, and in that case its mode does not
  // rule: it only mirrors the console's. This shows at a glance which of the two is happening.
  {
    const auto reverse = rex::ui::switch_saltynx::ReverseState();
    const bool real = appletGetOperationMode() == AppletOperationMode_Console;
    if (!reverse.has) {
      std::fprintf(f, "     Reverse-NX: no block (console %s, it rules)\n",
                   real ? "docked" : "in hand");
    } else {
      std::fprintf(f,
                   "     Reverse-NX: says %s, rules %s (Controlled by system %s), the game has asked: %s; "
                   "real console %s -> obeying %s\n",
                   reverse.in_base ? "docked" : "handheld", reverse.by_default ? "the console" : "Reverse-NX",
                   reverse.by_default ? "Yes" : "No", reverse.plugin_active ? "yes" : "no",
                   real ? "docked" : "in hand",
                   rex::ui::switch_saltynx::BaseMode(real) ? "docked" : "handheld");
    }
  }
  // Real console clocks (clkrst, 8.0.0+) and the cores the process may use. It tells whether the
  // session ran overclocked and with which CPU limit it was measured: performance tests run without
  // overclock.
  {
    static bool started = false;
    static bool has_clkrst = false;
    static ClkrstSession sessions[3]{};
    static u64 cores_mask = 0;
    if (!started) {
      started = true;
      if (R_FAILED(svcGetInfo(&cores_mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0))) {
        cores_mask = 0;
      }
      if (R_SUCCEEDED(clkrstInitialize())) {
        static const PcvModuleId modules[3] = {PcvModuleId_CpuBus, PcvModuleId_GPU, PcvModuleId_EMC};
        has_clkrst = true;
        for (unsigned i = 0; i < 3; ++i) {
          if (R_FAILED(clkrstOpenSession(&sessions[i], modules[i], 3))) {
            has_clkrst = false;
          }
        }
      }
    }
    u32 hz[3] = {0, 0, 0};
    if (has_clkrst) {
      for (unsigned i = 0; i < 3; ++i) {
        clkrstGetClockRate(&sessions[i], &hz[i]);
      }
    }
    unsigned cores = 0;
    for (unsigned i = 0; i < 64; ++i) {
      cores += unsigned((cores_mask >> i) & 1);
    }
    // SoC and board temperature (ts service, sessions on [10.0.0+]). The system lowers clocks around
    // 70 degrees and Erista gets there before Mariko: without this, "it is slow" cannot be told apart
    // from "it is hot". On the OLED model the board sensor reads wrong, because it sits next to the
    // charging IC.
    static bool ts_started = false;
    static bool has_ts = false;
    static TsSession ts_soc{}, ts_board{};
    if (!ts_started) {
      ts_started = true;
      if (R_SUCCEEDED(tsInitialize())) {
        has_ts = R_SUCCEEDED(tsOpenSession(&ts_soc, TsDeviceCode_LocationExternal)) &&
                 R_SUCCEEDED(tsOpenSession(&ts_board, TsDeviceCode_LocationInternal));
      }
    }
    float degrees_soc = 0.0f, degrees_board = 0.0f;
    if (has_ts) {
      tsSessionGetTemperature(&ts_soc, &degrees_soc);
      tsSessionGetTemperature(&ts_board, &degrees_board);
    }
    std::fprintf(f,
                 "     clocks: CPU %.1f MHz, GPU %.1f MHz, memory %.1f MHz%s | process cores %u "
                 "(mask 0x%llX) | SoC %.1f C, board %.1f C%s\n",
                 double(hz[0]) / 1.0e6, double(hz[1]) / 1.0e6, double(hz[2]) / 1.0e6,
                 has_clkrst ? "" : " (clkrst not available)", cores,
                 (unsigned long long)cores_mask, double(degrees_soc), double(degrees_board),
                 has_ts ? "" : " (ts not available)");
    // banjo-nx (2026-10-27): the system core (4-core mode, threading_switch.h): how much of it nobody used over the
    // interval (sampled by the audio output thread, which runs there), and the mode.
    const int system_core = RexSwitchSystemCore();
    if (system_core >= 0) {
      static unsigned long long last_idle = 0, last_at = 0;
      unsigned long long idle = 0, at = 0;
      if (RexSwitchCoreIdleSample(system_core, &idle, &at)) {
        if (last_at != 0 && at > last_at) {
          std::fprintf(f, "     system core %d: idle %.1f%% (banjo_system_core %d; game threads on 0x%X)\n",
                       system_core, 100.0 * double(idle - last_idle) / double(at - last_at),
                       RexSwitchSystemCoreMode(), RexSwitchAppCoreMask());
        }
        last_idle = idle;
        last_at = at;
      }
    }
    if (WaitStatsOn())  // aw-nx (2026-11-30): SampleCoresIdle
      std::fprintf(f, "     cores idle: 0 %.1f%%, 1 %.1f%%, 2 %.1f%%, 3 %.1f%% (-1: not known)\n", g_core_idle_pct[0],
                   g_core_idle_pct[1], g_core_idle_pct[2], g_core_idle_pct[3]);
  }
  // libnx calls: per second, with the ms per second the calling threads spend inside.
  {
    static u64 last[kCallsCount][3];
    double n[kCallsCount], ms[kCallsCount], mb[kCallsCount];
    for (unsigned i = 0; i < kCallsCount; ++i) {
      u64 vn = 0, vt = 0, vb = 0;  // blur-nx (2026-11-13): the sets summed (CallShard)
      for (const CallShard& shard : g_call_shards) {
        vn += shard.calls[i].n.load(std::memory_order_relaxed);
        vt += shard.calls[i].ticks.load(std::memory_order_relaxed);
        vb += shard.calls[i].bytes.load(std::memory_order_relaxed);
      }
      n[i] = double(vn - last[i][0]) / seconds;
      ms[i] = double(vt - last[i][1]) * 1000.0 / double(tick_freq) / seconds;
      mb[i] = double(vb - last[i][2]) / 1048576.0 / seconds;
      last[i][0] = vn;
      last[i][1] = vt;
      last[i][2] = vb;
    }
    std::fprintf(f,
                 "     libnx per second (calls and ms inside): fences queried %.0f (%.1f ms), waited %.0f "
                 "(%.1f ms) | kickoff %.0f (%.1f ms) | NvMap new %.1f cached (%.1f MB) and %.1f uncached "
                 "(%.1f MB), %.1f ms | GPU addresses %.1f (%.1f ms), mappings %.1f (%.1f MB, %.1f ms) | "
                 "armDCacheClean %.0f (%.1f MB, %.1f ms) | window queue %.1f (%.1f ms), dequeue buffer %.1f "
                 "(%.1f ms) | svcSleepThread: 0 %.0f, yield %.0f, up to 1 ms %.0f (%.1f ms), more %.0f\n",
                 n[kFenceQuery], ms[kFenceQuery], n[kFenceWait], ms[kFenceWait], n[kKickoff],
                 ms[kKickoff], n[kNvMapCached], mb[kNvMapCached], n[kNvMapNoCache], mb[kNvMapNoCache],
                 ms[kNvMapCached] + ms[kNvMapNoCache], n[kReserveAddress], ms[kReserveAddress],
                 n[kMappingGpu], mb[kMappingGpu], ms[kMappingGpu], n[kCacheClean], mb[kCacheClean], ms[kCacheClean],
                 n[kQueueBuffer], ms[kQueueBuffer], n[kDequeueBuffer], ms[kDequeueBuffer], n[kSleep0],
                 n[kSleepYield], n[kSleepShort], ms[kSleepShort], n[kSleepLong]);
  }
  if (WaitStatsOn()) {  // aw-nx (2026-11-30): every thread's wake-ups by how late the thread ran
    std::fprintf(f, "     woken or due -> running, per second by lateness (under 0.1 / 0.3 / 1 / 3 / 10 ms / more):");
    for (unsigned kind = 0; kind < kWaitKinds; ++kind) {
      u64 sum[kWaitBuckets]{};
      for (const Slot& s : g_slots)
        for (unsigned b = 0; b < kWaitBuckets; ++b) sum[b] += s.wv_delta[kind * kWvPerKind + kWvHist + b];
      std::fprintf(f, " %s %.0f / %.0f / %.0f / %.0f / %.0f / %.0f |", kWaitNames[kind], double(sum[0]) / seconds,
                   double(sum[1]) / seconds, double(sum[2]) / seconds, double(sum[3]) / seconds,
                   double(sum[4]) / seconds, double(sum[5]) / seconds);
    }
    std::fputc('\n', f);
  }
  // Host-runtime overhead (rex/sys_counters.h): wake-ups spent polling and lock stalls, per second.
  std::fprintf(f,
               "     system per second: alertable waits: %.0f poll-slice wakes, %.0f woken by APC hint | "
               "WaitMultiple: %.0f parked, %.0f woken by signal, %.0f safety re-polls, %.0f legacy 1 ms polls | "
               "timestamp timer ticks %.0f | UpdateGuestClock %.0f calls, %.0f contended | ObjectTable lookups "
               "%.0f, %.0f contended | VolumeChangeMask %.0f | vblank thread wakes %.0f | native audio DSP calls "
               "%.0f, %.0f mismatches | critical-section host waits %.0f | signals with nobody blocked (no wake "
               "syscall, thread_signal_skip_idle) %.0f | event calls that took no mutex "
               "(thread_event_noop_lockfree) %.0f\n",
               delta(40) / seconds, delta(41) / seconds, delta(42) / seconds, delta(43) / seconds,
               delta(44) / seconds, delta(45) / seconds, delta(46) / seconds, delta(47) / seconds,
               delta(48) / seconds, delta(49) / seconds, delta(50) / seconds, delta(51) / seconds,
               delta(52) / seconds, delta(53) / seconds, delta(54) / seconds, delta(55) / seconds,
               delta(56) / seconds, delta(59) / seconds);
  if (frames > 0) {
    std::fprintf(f,
                 "     per frame: %.0f draws | scissor %.1f screens | %.1f submits | "
                 "%.1f resolves (%.2f screens) | transfers: %.1f calls, %.1f render "
                 "targets, %.1f draws | %.1f textures loaded | %.2f MB of shared "
                 "memory uploaded | pipelines created in the interval: %.0f\n",
                 delta(5) / frames, delta(6) / frames / 921600.0, delta(7) / frames,
                 delta(9) / frames, delta(10) / frames / 921600.0, delta(11) / frames,
                 delta(12) / frames, delta(13) / frames, delta(14) / frames,
                 delta(15) / frames / 1048576.0, delta(16));
    std::fprintf(f,
                 "     draws by surface width: 1600+ %.0f | 1280-1599 %.0f | "
                 "640-1279 %.0f | 256-639 %.0f | under 256 %.0f\n",
                 delta(28) / frames, delta(29) / frames, delta(30) / frames, delta(31) / frames,
                 delta(32) / frames);
  }

  for (unsigned i = 0; i < kCounterCount; ++i) {
    counters_last[i] = counters_now[i];
  }

  std::vector<Sample> samples(g_samples, g_samples + g_sample_count);
  g_sample_count = 0;
  std::sort(samples.begin(), samples.end(),
            [](const Sample& a, const Sample& b) { return a.slot < b.slot; });

  // What each thread was doing during the long frames of this interval.
  {
    const u32 nt = std::min<u32>(g_num_hitches.exchange(0), kMaxHitches);
    if (nt && !samples.empty()) {
      std::vector<WindowHitch> v(g_hitches, g_hitches + nt);
      std::sort(v.begin(), v.end(), [](const WindowHitch& a, const WindowHitch& b) { return a.start < b.start; });
      double ms_total = 0.0;
      for (const WindowHitch& w : v) {
        ms_total += double(w.end - w.start) * 1000.0 / double(tick_freq);
      }
      const auto inside = [&v](u64 t) {
        auto it = std::upper_bound(v.begin(), v.end(), t, [](u64 x, const WindowHitch& w) { return x < w.start; });
        return it != v.begin() && t <= (it - 1)->end;
      };
      std::fprintf(f, "\n== during the hitches: %u frames over 45 ms (%.0f ms in total) ==\n", nt, ms_total);
      for (size_t i : order) {
        std::vector<u64> pcs;
        std::vector<const Sample*> all;
        size_t inside_svc = 0;
        for (const Sample& m : samples) {
          if (m.slot != i || !inside(m.tick)) {
            continue;
          }
          all.push_back(&m);
          if (AfterSvc(m.pc)) {
            ++inside_svc;
          } else {
            pcs.push_back(m.pc);
          }
        }
        if (all.size() < 5) {
          continue;
        }
        const Slot& s = g_slots[i];
        std::fprintf(f, "-- thread \"%s\": %zu samples during the hitches, %.0f%% waiting in the kernel\n",
                     s.name[0] ? s.name : "?", all.size(), double(inside_svc) * 100.0 / double(all.size()));
        const auto h = Histogram(pcs);
        for (size_t k = 0; k < h.size() && k < 25; ++k) {
          std::fprintf(f, "   %5.1f%%  pc ", double(h[k].n) * 100.0 / double(all.size()));
          PrintAddr(f, h[k].addr);
          std::fputc('\n', f);
        }
        std::sort(all.begin(), all.end(), [](const Sample* a, const Sample* b) {
          return std::memcmp(a->frames, b->frames, sizeof(a->frames)) < 0;
        });
        std::vector<std::pair<const Sample*, u32>> stack_groups;
        for (const Sample* m : all) {
          if (stack_groups.empty() || std::memcmp(stack_groups.back().first->frames, m->frames, sizeof(m->frames)) != 0) {
            stack_groups.push_back({m, 1});
          } else {
            ++stack_groups.back().second;
          }
        }
        std::sort(stack_groups.begin(), stack_groups.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        for (size_t k = 0; k < stack_groups.size() && k < 10; ++k) {
          std::fprintf(f, "   %5.1f%%  stack", double(stack_groups[k].second) * 100.0 / double(all.size()));
          for (size_t j = 0; j < kFrames && stack_groups[k].first->frames[j]; ++j) {
            std::fputs(j == 0 ? " " : " <- ", f);
            PrintAddr(f, stack_groups[k].first->frames[j]);
          }
          std::fputc('\n', f);
        }
      }
    }
  }

  if (g_addr_census) AddressCensus(f, samples, order);  // ssasr-nx (loads batch M1)

  for (size_t i : order) {
    const Slot& s = g_slots[i];
    /*
     * Threads that use no CPU are listed too, with less detail: in a hang their
     * stacks are needed to know what they are waiting for.
     */
    const bool active = s.cpu >= 1.0;
    u64 tid = 0;
    svcGetThreadId(&tid, s.handle.load());
    // Horizon priority, preferred core and allowed cores: who can take the CPU from whom.
    s32 priority = -1;
    s32 preferred = -1;
    u64 mask = 0;
    svcGetThreadPriority(&priority, s.handle.load());
    svcGetThreadCoreMask(&preferred, &mask, s.handle.load());
    std::fprintf(f,
                 "\n-- thread %" PRIu64 " \"%s\": CPU %.1f%% | priority 0x%X, preferred core %d, "
                 "mask 0x%llX | stack %llu KB deepest sampled (all threads %llu KB) | per second: yields %.0f, "
                 "sleeps up to 1 ms %.0f (%.2f ms each), longer sleeps %.1f\n",
                 tid, s.name[0] ? s.name : "?", s.cpu, static_cast<unsigned>(priority),
                 static_cast<int>(preferred), static_cast<unsigned long long>(mask),
                 static_cast<unsigned long long>(s.stack_deepest.load(std::memory_order_relaxed) >> 10),
                 static_cast<unsigned long long>(g_stack_deepest_all.load(std::memory_order_relaxed) >> 10),
                 s.yields_s, s.sleeps_s, s.sleep_ms, s.long_s);
    if (WaitStatsOn()) {  // aw-nx (2026-11-30): see WaitKind
      const double ms = 1000.0 / double(tick_freq) / seconds;  // ticks in the interval -> ms a second
      double blocked = 0.0, late = 0.0;
      std::fprintf(f, "   waits a second (calls, ms inside; woken or due: count, ms until it ran):");
      for (unsigned kind = 0; kind < kWaitKinds; ++kind) {
        const u64* v = &s.wv_delta[kind * kWvPerKind];
        blocked += double(v[kWvBlockedTicks]) * ms;
        late += double(v[kWvLateTicks]) * ms;
        std::fprintf(f, " %s %.0f, %.1f; %.0f, %.1f |", kWaitNames[kind], double(v[kWvCalls]) / seconds,
                     double(v[kWvBlockedTicks]) * ms, double(v[kWvWoken]) / seconds, double(v[kWvLateTicks]) * ms);
      }
      std::fprintf(f, " all: inside %.1f ms, of it late %.1f ms (worst %.2f ms) | neither running nor inside %.1f ms\n",
                   blocked, late, double(s.late_worst_shown) * 1000.0 / double(tick_freq),
                   1000.0 - s.cpu * 10.0 - blocked);
    }

    auto lo = std::lower_bound(samples.begin(), samples.end(), i,
                               [](const Sample& a, size_t v) { return a.slot < v; });
    auto hi = std::upper_bound(samples.begin(), samples.end(), i,
                               [](size_t v, const Sample& a) { return v < a.slot; });
    const size_t n = size_t(hi - lo);
    if (n == 0) {
      std::fprintf(f, "   no samples\n");
      continue;
    }
    std::vector<u64> pcs, lrs;
    size_t in_svc = 0;
    for (auto it = lo; it != hi; ++it) {
      if (AfterSvc(it->pc)) {
        ++in_svc;
        continue;
      }
      pcs.push_back(it->pc);
      lrs.push_back(it->lr);
    }
    std::fprintf(f, "   %zu samples, %.0f%% waiting in the kernel\n", n,
                 double(in_svc) * 100.0 / double(n));
    const auto pc_hist = Histogram(pcs);
    const size_t busy = pcs.size();
    // banjo-nx (as futari-nx): every pc of an active thread with its raw count, so tools/switch_hot_functions.py can
    // add a function's addresses up into its self time (the top 80 split hot functions and dropped their tail).
    for (size_t k = 0; k < pc_hist.size() && k < (active ? 100000u : 3u); ++k) {
      std::fprintf(f, "   %5.1f%%  pc ", double(pc_hist[k].n) * 100.0 / double(busy));
      PrintAddr(f, pc_hist[k].addr);
      std::fprintf(f, " x%u\n", unsigned(pc_hist[k].n));
    }
    const auto lr_hist = Histogram(lrs);
    for (size_t k = 0; k < lr_hist.size() && k < (active ? 40u : 3u); ++k) {
      std::fprintf(f, "   %5.1f%%  lr ", double(lr_hist[k].n) * 100.0 / double(busy));
      PrintAddr(f, lr_hist[k].addr);
      std::fputc('\n', f);
    }
    // banjo-nx (2026-10-28): who calls the C library's copies (a leaf keeps its caller in lr): the samples whose pc is
    // in memcpy, memmove or memset (their first 0x800 bytes), by lr, as "lrleaf image+0x... xN" lines.
    if (active) {
      static const u64 kLeaf[3] = {reinterpret_cast<u64>(&std::memcpy), reinterpret_cast<u64>(&std::memmove),
                                   reinterpret_cast<u64>(&std::memset)};
      std::vector<u64> leaf_lrs;
      for (auto it = lo; it != hi; ++it) {
        for (const u64 start : kLeaf) {
          if (it->pc - start < 0x800) {
            leaf_lrs.push_back(it->lr);
            break;
          }
        }
      }
      const auto leaf_hist = Histogram(leaf_lrs);
      for (size_t k = 0; k < leaf_hist.size() && k < 30u; ++k) {
        std::fprintf(f, "   %5.1f%%  lrleaf ", double(leaf_hist[k].n) * 100.0 / double(busy));
        PrintAddr(f, leaf_hist[k].addr);
        std::fprintf(f, " x%u\n", unsigned(leaf_hist[k].n));
      }
    }

    // Full stacks, waits included: they say what the thread is waiting for.
    std::vector<const Sample*> by_stack;
    for (auto it = lo; it != hi; ++it) {
      by_stack.push_back(&*it);
    }
    std::sort(by_stack.begin(), by_stack.end(), [](const Sample* a, const Sample* b) {
      return std::memcmp(a->frames, b->frames, sizeof(a->frames)) < 0;
    });
    struct StackCount {
      const Sample* s;
      u32 n;
    };
    std::vector<StackCount> stacks;
    for (const Sample* s : by_stack) {
      if (stacks.empty() ||
          std::memcmp(stacks.back().s->frames, s->frames, sizeof(s->frames)) != 0) {
        stacks.push_back({s, 1});
      } else {
        ++stacks.back().n;
      }
    }
    std::sort(stacks.begin(), stacks.end(),
              [](const StackCount& a, const StackCount& b) { return a.n > b.n; });
    for (size_t k = 0; k < stacks.size() && k < (active ? 30u : 3u); ++k) {
      std::fprintf(f, "   %5.1f%%  stack", double(stacks[k].n) * 100.0 / double(n));
      for (size_t j = 0; j < kFrames && stacks[k].s->frames[j]; ++j) {
        std::fputs(j == 0 ? " " : " <- ", f);
        PrintAddr(f, stacks[k].s->frames[j]);
      }
      std::fputc('\n', f);
    }
    // Kernel waits (svc) grouped by their first callers only: full stacks of waits are scattered across many
    // distinct stacks and never reach the list above, so a contended lock had no visible owner.
    if (active && in_svc) {
      struct Wait {
        u64 frames[5];
        u32 n;
      };
      std::vector<Wait> waits;
      for (auto it = lo; it != hi; ++it) {
        if (!AfterSvc(it->pc)) continue;
        Wait e{};
        for (size_t j = 0; j < 5 && j < kFrames; ++j) e.frames[j] = it->frames[j];
        auto same = std::find_if(waits.begin(), waits.end(), [&](const Wait& o) {
          return std::memcmp(o.frames, e.frames, sizeof(e.frames)) == 0;
        });
        if (same == waits.end()) {
          e.n = 1;
          waits.push_back(e);
        } else {
          ++same->n;
        }
      }
      std::sort(waits.begin(), waits.end(), [](const Wait& a, const Wait& b) { return a.n > b.n; });
      for (size_t k = 0; k < waits.size() && k < 12; ++k) {
        std::fprintf(f, "   %5.1f%%  wait", double(waits[k].n) * 100.0 / double(n));
        for (size_t j = 0; j < 5 && waits[k].frames[j]; ++j) {
          std::fputs(j == 0 ? " " : " <- ", f);
          PrintAddr(f, waits[k].frames[j]);
        }
        std::fputc('\n', f);
      }
    }
  }
  std::fputc('\n', f);
  std::fclose(f);
}

/*
 * The one-second tick for the console overlays, separate from the profile loop.
 *
 * Two loops use it: the warm-up one (from second zero) and the normal one (from kStartDelayNs on).
 * When it lived only in the normal loop there was neither FPS nor resolution until 8 seconds had
 * passed: they appeared with the EA logo instead of with the first splash screen, which comes much
 * earlier.
 *
 * It is cheap: two counter reads and a few bytes in shared memory. Update also re-attaches the
 * block if it is missing, so the overlay can be opened at any time.
 */
struct TicOverlay {
  u64 tic = 0;
  u64 presented = 0;
  double media[10] = {};
  size_t pos = 0;

  void Boot(u64 now) {
    tic = now;
    presented = CounterRead(0);
    // Publish what is known right away: the resolution is valid from the first instant (g_resolution
    // starts at 1280x720 and the game corrects it when choosing the video mode), so the overlay's RES
    // row can show up even before the first frame.
    const uint32_t res = g_resolution.load(std::memory_order_relaxed);
    rex::ui::switch_saltynx::Update(0.0, 0.0, res >> 16, res & 0xFFFF, presented);
  }

  // Once per second. `with_clocks` turns off the Reverse-NX and clock sysmodule part, which is better
  // left alone during warm-up.
  void Step(u64 now, u64 freq, bool with_clocks) {
    if (now - tic < freq) {
      return;
    }
    const double seconds = double(now - tic) / double(freq);
    const u64 presented_now = CounterRead(0);
    const double fps = seconds > 0.0 ? double(presented_now - presented) / seconds : 0.0;
    media[pos] = fps;
    pos = (pos + 1) % 10;
    double sum = 0.0;
    size_t how_many = 0;
    for (double v : media) {
      if (v > 0.0) {
        sum += v;
        ++how_many;
      }
    }
    const uint32_t res = g_resolution.load(std::memory_order_relaxed);
    rex::ui::switch_saltynx::Update(fps, how_many ? sum / double(how_many) : fps, res >> 16, res & 0xFFFF,
                                        presented_now);
    // Reverse-NX is also told that the game keeps asking for the mode (its overlay requires it to show
    // the controls) and, if the system rules, the real mode is mirrored.
    // And if requested, the clock sysmodule is asked for its docked clocks.
    if (with_clocks) {
      const bool docked_real = appletGetOperationMode() == AppletOperationMode_Console;
      const bool docked = rex::ui::switch_saltynx::BaseMode(docked_real);
      rex::ui::switch_sysclk::FollowMode(docked, docked_real);
    }
    rex::ui::switch_sysclk::Poll();  // aw-nx (2026-11-30): an overclock that is wanted, against the battery (60 s)
    /*
     * The memory clock is watched here too. It is outside the if above on purpose: the
     * system raises the EMC right after we request the GPU profile, that is, during
     * warm-up, which is when with_clocks is false. It is one clkrst read per second for
     * the first 20 and one every 30 after that; when we have not changed anything it
     * does not even do that.
     */
    RexSwitchApmWatch();
    presented = presented_now;
    tic = now;
  }
};

// sa2-nx, second CPU round (2026-10-12): what one access of FPCR costs on this CPU. The recompiled code switches the
// host's float flush mode with `msr fpcr`, and every choice between "a test in each conversion" and "a switch" (the
// generator's fp_moves_modeless, fp_mode_lookahead and fp_copy_pairs) hangs on that cost, which had never been
// measured on the A57. Four loops of the same shape, the best of five runs each: empty, a read, a write of the
// value already there, a write that toggles FZ (what a real switch does). Run once, for the report's header.
// renut-ultimate (2026-11-13, from sasrt-nx's handoff of 2026-11-13): also FPSR's read and clear, and one exclusive
// increment of a cache-resident word, relaxed (ldxr/stxr) and acquire/release (ldaxr/stlxr): what a guest lwarx/stwcx.
// pair costs in each form (sasrt-nx's A57, handheld: 17.6 and 26.4 ns).
struct FpcrCost {
  double read_ns, write_same_ns, write_toggle_ns;
  double fpsr_read_ns = 0, fpsr_clear_ns = 0;
  double llsc_relaxed_ns = 0, llsc_acqrel_ns = 0;
};
FpcrCost MeasureFpcrCost(u64 tick_freq) {
  constexpr int kCount = 200000;
  u64 saved;
  asm volatile("mrs %0, fpcr" : "=r"(saved));
  const auto loop = [&](int kind) {
    u64 best = ~u64(0);
    for (int run = 0; run < 5; ++run) {
      u64 v = saved;
      const u64 t0 = armGetSystemTick();
      for (int i = 0; i < kCount; ++i) {
        if (kind == 1) {
          asm volatile("mrs %0, fpcr" : "=r"(v));
        } else if (kind == 2) {
          asm volatile("msr fpcr, %0" : : "r"(v));
        } else if (kind == 3) {
          v ^= u64(1) << 24;  // FZ
          asm volatile("msr fpcr, %0" : : "r"(v));
        } else if (kind == 4) {
          asm volatile("mrs %0, fpsr" : "=r"(v));
        } else if (kind == 5) {
          asm volatile("msr fpsr, %0" : : "r"(u64(0)));
        } else if (kind == 6 || kind == 7) {  // an exclusive increment, as a guest lwarx/stwcx.
          static u32 word = 0;
          u32 t, fail;
          if (kind == 6)
            asm volatile("1: ldxr %w0, [%2]\n add %w0, %w0, #1\n stxr %w1, %w0, [%2]\n cbnz %w1, 1b"
                         : "=&r"(t), "=&r"(fail) : "r"(&word) : "memory");
          else
            asm volatile("1: ldaxr %w0, [%2]\n add %w0, %w0, #1\n stlxr %w1, %w0, [%2]\n cbnz %w1, 1b"
                         : "=&r"(t), "=&r"(fail) : "r"(&word) : "memory");
        } else {
          asm volatile("" : "+r"(v));
        }
      }
      const u64 t = armGetSystemTick() - t0;
      if (t < best) best = t;
      asm volatile("msr fpcr, %0" : : "r"(saved));
    }
    return double(best) * 1e9 / double(tick_freq) / double(kCount);
  };
  const double empty = loop(0);
  u64 fpsr_saved;
  asm volatile("mrs %0, fpsr" : "=r"(fpsr_saved));
  FpcrCost out{loop(1) - empty, loop(2) - empty, loop(3) - empty};
  out.fpsr_read_ns = loop(4) - empty;
  out.fpsr_clear_ns = loop(5) - empty;
  out.llsc_relaxed_ns = loop(6) - empty;
  out.llsc_acqrel_ns = loop(7) - empty;
  asm volatile("msr fpsr, %0" : : "r"(fpsr_saved));
  return out;
}

// aw-nx (2026-12-01, SwitchSkinning): switch_core3_probe, who takes core 3 from the game. The core trace says another
// process ran there half the time, not which: the kernel names no other process's thread (svcGetLastThreadInfo
// answers "unknown thread") and gives no other process's CPU time. What a process can measure is how much of core 3
// the threads ABOVE a priority take: a thread of ours pinned there spins for a moment at each priority in turn, and
// the part of that moment it did not run went to threads of a better (or, by turns, the same) priority, the system's
// and the homebrew modules' alike (a module's main thread priority is in its NPDM). At the seconds listed, written
// to logs/rex/rex_core3_probe.txt with the running processes' program ids (pm:info). A measurement: the game loses
// core 3 for the two seconds it takes. Nothing is stopped or changed outside this process.
struct Core3Probe {
  Thread thread;
  std::vector<u64> times;  // seconds after the start
  u64 tick_freq = 0;
  u64 start = 0;
};
Core3Probe g_core3_probe;

void Core3ProbeMain(void*) {
  Core3Probe& p = g_core3_probe;
  char path[256];
  std::snprintf(path, sizeof(path), "%srex_core3_probe.txt", RexSwitchLogDir());
  static const u8 kPriorities[] = {0x3B, 0x38, 0x34, 0x30, 0x2F, 0x2E, 0x2D, 0x2C, 0x2B, 0x2A,
                                   0x28, 0x26, 0x24, 0x22, 0x20, 0x1E, 0x1C};
  bool listed = false;
  for (const u64 at : p.times) {
    while ((armGetSystemTick() - p.start) / p.tick_freq < at) __real_svcSleepThread(200000000ull);
    FILE* f = std::fopen(path, "a");
    if (!f) return;
    if (!listed) {
      listed = true;
      u64 pids[256];
      s32 n = 0;
      const Result rc = svcGetProcessList(&n, pids, 256);
      const Result pi = pminfoInitialize();
      std::fprintf(f, "processes: rc 0x%x, %d; pm:info 0x%x\n", rc, n, pi);
      for (s32 i = 0; i < n && R_SUCCEEDED(rc) && R_SUCCEEDED(pi); ++i) {
        u64 program = 0;
        if (R_SUCCEEDED(pminfoGetProgramId(&program, pids[i])))
          std::fprintf(f, "P %" PRIu64 " %016" PRIx64 "\n", pids[i], program);
      }
      if (R_SUCCEEDED(pi)) pminfoExit();
    }
    std::fprintf(f, "probe at %" PRIu64 " s (priority: ran %% of the moment, core 3 idle %%)\n", at);
    for (const u8 priority : kPriorities) {
      const Result rc = svcSetThreadPriority(CUR_THREAD_HANDLE, priority);
      if (R_FAILED(rc)) {
        std::fprintf(f, "Q 0x%02X not allowed (0x%x)\n", priority, rc);
        continue;
      }
      u64 cpu0 = 0, cpu1 = 0, idle0 = 0, idle1 = 0;
      svcGetInfo(&idle0, InfoType_IdleTickCount, INVALID_HANDLE, 3);
      svcGetInfo(&cpu0, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, u64(-1));
      const u64 t0 = armGetSystemTick(), span = p.tick_freq * 120 / 1000;
      volatile u64 spin = 0;
      while (armGetSystemTick() - t0 < span) spin = spin + 1;
      const u64 t1 = armGetSystemTick();
      svcGetInfo(&cpu1, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, u64(-1));
      svcGetInfo(&idle1, InfoType_IdleTickCount, INVALID_HANDLE, 3);
      std::fprintf(f, "Q 0x%02X %.1f %.1f\n", priority, 100.0 * double(cpu1 - cpu0) / double(t1 - t0),
                   100.0 * double(idle1 - idle0) / double(t1 - t0));
      svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);
      __real_svcSleepThread(30000000ull);  // the game gets the core back between the steps
    }
    std::fclose(f);
  }
}

// aw-nx (2026-12-01, SwitchCores): switch_core_trace, where each core's time goes inside a frame. The 10 s report
// says how much CPU a thread had, not when, nor on which core, nor what the frame waited for. A burst (the times of
// switch_core_trace, seconds after the start; switch_core_trace_ms long) records:
//  - per core, every switch_core_trace_us: that core's idle time and WHO RAN THERE. A sampler thread pinned to the
//    core at 0x29 wakes, which switches out whoever ran, and asks the kernel for the core's last thread
//    (svcGetLastThreadInfo: its thread-local region names it; a thread of another process, or the idle one, is
//    refused and written as the result code). The kernel's per-core thread times (InfoType_ThreadTickCount with a
//    core) read 0 here, so the samples are points, 1,000 a second a core; the lowest core's sampler also reads every
//    traced thread's CPU time (exact once the thread was switched out, which the samplers see to every window);
//  - every blocking kernel call of every thread (the wait statistics' wraps): from, to, when it was signalled or due,
//    the address waited on, and every signal of an address with its thread (who woke whom);
//  - the game's frame marks (the render thread's present: 0; the game thread's Swap: 1).
// The burst is written to logs/rex/rex_coretrace_<n>.txt when it ends (hw/tools/coretrace16.py reads it). The
// samplers cost about 2 % of each core while a burst runs and nothing between bursts (their threads are gone).
constexpr u32 kCtMaxSlots = 48, kCtMaxEvents = 1u << 18, kCtMaxMarks = 2048, kCtSignal = kWaitKinds + 1;
struct CtEvent {
  u64 from;
  u32 ticks, late, addr;  // late: ticks from the signal or the due time to running again (UINT32_MAX: not known)
  u16 slot;
  u8 kind;  // a WaitKind, kWaitKinds: a yield, kCtSignal: a signal of addr
};
struct CoreTrace {
  std::atomic<u32> active{0};
  u32 handles[kCtMaxSlots]{}, slot_of[kCtMaxSlots]{}, slot_count = 0, cap = 0;
  u64 window_ns = 1000000, start = 0;
  u64* at[4]{};
  u64* idle[4]{};
  u64* who[4]{};  // the last thread's thread-local region, or 1 << 63 | the refusal's result code
  u32* cpu = nullptr;  // by the lowest core's sampler: [window * slot_count + k], the thread's CPU ticks since the last
  int cpu_core = -1;
  bool last_thread_ok = false;
  std::atomic<u32> samples[4]{};
  CtEvent* events = nullptr;
  std::atomic<u32> event_count{0}, mark_count{0};
  u64 marks[kCtMaxMarks]{};
  Thread threads[4]{};
  bool started[4]{};
};
CoreTrace g_ct;

inline bool CtOn() { return g_ct.active.load(std::memory_order_relaxed) != 0; }

void CoreTraceSampler(void* arg) {
  const int core = int(reinterpret_cast<uintptr_t>(arg));
  const u32 n = core == g_ct.cpu_core ? g_ct.slot_count : 0;
  u64 last[kCtMaxSlots]{}, last_idle = 0;
  for (u32 k = 0; k < n; ++k) svcGetInfo(&last[k], InfoType_ThreadTickCount, g_ct.handles[k], UINT64_MAX);
  svcGetInfo(&last_idle, InfoType_IdleTickCount, INVALID_HANDLE, u64(core));
  while (CtOn()) {
    __real_svcSleepThread(s64(g_ct.window_ns));
    const u32 i = g_ct.samples[core].load(std::memory_order_relaxed);
    if (i >= g_ct.cap) break;
    u64 who = 0;
    if (g_ct.last_thread_ok) {
      LastThreadContext context;
      u32 flags = 0;
      const Result rc = svcGetLastThreadInfo(&context, &who, &flags);
      if (R_FAILED(rc)) who = (1ull << 63) | rc;
    }
    g_ct.who[core][i] = who;
    g_ct.at[core][i] = armGetSystemTick();
    u64 idle = last_idle;
    svcGetInfo(&idle, InfoType_IdleTickCount, INVALID_HANDLE, u64(core));
    g_ct.idle[core][i] = idle - last_idle;
    last_idle = idle;
    for (u32 k = 0; k < n; ++k) {
      u64 t = last[k];
      svcGetInfo(&t, InfoType_ThreadTickCount, g_ct.handles[k], UINT64_MAX);
      g_ct.cpu[size_t(i) * n + k] = u32(t - last[k]);
      last[k] = t;
    }
    g_ct.samples[core].store(i + 1, std::memory_order_release);
  }
}

// The profiler thread starts a burst: the busiest threads of the last report, a sampler per core of the process.
bool CoreTraceStart(u64 burst_ms, u64 window_us) {
  CoreTrace& t = g_ct;
  u64 process_mask = 0;
  if (R_FAILED(svcGetInfo(&process_mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0))) return false;
  t.window_ns = window_us * 1000;
  const u32 cap = u32(burst_ms * 1000 / window_us) + 64;
  if (!t.events) t.events = static_cast<CtEvent*>(std::malloc(sizeof(CtEvent) * kCtMaxEvents));
  if (!t.events) return false;
  if (cap != t.cap) {
    std::free(t.cpu);
    t.cpu = static_cast<u32*>(std::malloc(sizeof(u32) * cap * kCtMaxSlots));
    bool ok = t.cpu != nullptr;
    for (int c = 0; c < 4; ++c) {
      std::free(t.at[c]);
      std::free(t.idle[c]);
      std::free(t.who[c]);
      t.at[c] = static_cast<u64*>(std::malloc(sizeof(u64) * cap));
      t.idle[c] = static_cast<u64*>(std::malloc(sizeof(u64) * cap));
      t.who[c] = static_cast<u64*>(std::malloc(sizeof(u64) * cap));
      ok = ok && t.at[c] && t.idle[c] && t.who[c];
    }
    t.cap = ok ? cap : 0;
    if (!ok) return false;
  }
  t.last_thread_ok = envIsSyscallHinted(0x2F);  // svcGetLastThreadInfo, where the loader allows it
  t.cpu_core = __builtin_ctzll(process_mask | 16);
  std::vector<size_t> order;
  for (size_t i = 0; i < kMaxThreads; ++i)
    if (g_slots[i].handle.load() && g_slots[i].seen) order.push_back(i);
  std::sort(order.begin(), order.end(), [](size_t a, size_t b) { return g_slots[a].cpu > g_slots[b].cpu; });
  t.slot_count = u32(std::min<size_t>(order.size(), kCtMaxSlots));
  for (u32 k = 0; k < t.slot_count; ++k) {
    t.slot_of[k] = u32(order[k]);
    t.handles[k] = g_slots[order[k]].handle.load();
  }
  t.event_count.store(0);
  t.mark_count.store(0);
  t.start = armGetSystemTick();
  t.active.store(1, std::memory_order_release);
  for (int c = 0; c < 4; ++c) {
    t.samples[c].store(0);
    t.started[c] = ((process_mask >> c) & 1) &&
                   R_SUCCEEDED(__real_threadCreate(&t.threads[c], CoreTraceSampler,
                                                   reinterpret_cast<void*>(uintptr_t(c)), nullptr, 0x4000, 0x29, c)) &&
                   R_SUCCEEDED(threadStart(&t.threads[c]));
  }
  return true;
}

void CoreTraceEnd(unsigned number, u64 tick_freq) {
  CoreTrace& t = g_ct;
  const u64 end = armGetSystemTick();
  t.active.store(0, std::memory_order_release);
  for (int c = 0; c < 4; ++c) {
    if (!t.started[c]) continue;
    threadWaitForExit(&t.threads[c]);
    threadClose(&t.threads[c]);
    t.started[c] = false;
  }
  __real_svcSleepThread(20000000);  // a wait that began in the burst may still be writing its event
  svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);  // the writing takes no core from the game
  char path[320];
  std::snprintf(path, sizeof(path), "%srex_coretrace_%u.txt", RexSwitchLogDir(), number);
  if (FILE* f = std::fopen(path, "w")) {
    static char buffer[1 << 16];
    std::setvbuf(f, buffer, _IOFBF, sizeof(buffer));
    std::fprintf(f, "B %u %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %d %d\n", number, t.start, end, tick_freq,
                 t.window_ns, int(t.last_thread_ok), t.cpu_core);
    for (u32 k = 0; k < t.slot_count; ++k) {
      s32 priority = -1, preferred = -2;
      u64 mask = 0;
      svcGetThreadPriority(&priority, t.handles[k]);
      svcGetThreadCoreMask(&preferred, &mask, t.handles[k]);
      std::fprintf(f, "T %u %u 0x%X %d 0x%X %s\n", k, t.slot_of[k], unsigned(priority), int(preferred), unsigned(mask),
                   g_slots[t.slot_of[k]].name[0] ? g_slots[t.slot_of[k]].name : "?");
    }
    for (size_t i = 0; i < kMaxThreads; ++i)
      if (const u64 tls = g_slots[i].tls.load(std::memory_order_relaxed))
        std::fprintf(f, "N %zu %" PRIx64 " %s\n", i, tls, g_slots[i].name[0] ? g_slots[i].name : "?");
    for (int c = 0; c < 4; ++c) {
      const u32 n = t.samples[c].load(std::memory_order_acquire);
      for (u32 i = 0; i < n; ++i) {
        std::fprintf(f, "C %d %" PRIu64 " %" PRIu64 " %" PRIx64, c, t.at[c][i] - t.start, t.idle[c][i], t.who[c][i]);
        if (c == t.cpu_core)
          for (u32 k = 0; k < t.slot_count; ++k)
            if (const u32 v = t.cpu[size_t(i) * t.slot_count + k]) std::fprintf(f, " %u:%u", k, v);
        std::fputc('\n', f);
      }
    }
    const u32 marks = std::min(t.mark_count.load(), kCtMaxMarks);
    for (u32 i = 0; i < marks; ++i)
      std::fprintf(f, "M %u %" PRIu64 "\n", unsigned(t.marks[i] & 1), (t.marks[i] >> 1) - t.start);
    const u32 events = std::min(t.event_count.load(), kCtMaxEvents);
    for (u32 i = 0; i < events; ++i) {
      const CtEvent& e = t.events[i];
      std::fprintf(f, "E %u %u %" PRId64 " %u %d %x\n", unsigned(e.slot), unsigned(e.kind), s64(e.from - t.start),
                   e.ticks, e.late == UINT32_MAX ? -1 : int(e.late), e.addr);
    }
    std::fprintf(f, "X %u events%s\n", events, t.event_count.load() > kCtMaxEvents ? " (more were dropped)" : "");
    std::fclose(f);
  }
  svcSetThreadPriority(CUR_THREAD_HANDLE, 0x2A);
}

void ProfilerMain(void*) {
  const u64 tick_freq = armGetSystemTickFreq();

  /*
   * The overlay first, without waiting for kStartDelayNs. Those 8 seconds are for stack sampling and
   * the first report (which read the SD and pause threads), not for this: publishing FPS and
   * resolution is a few bytes in shared memory, and it has to show already at the first splash screen.
   * During warm-up the tick keeps running every second, so attaching the block is also retried if
   * SaltyNX is slow.
   */
  TicOverlay overlay;
  const u64 start = armGetSystemTick();
  overlay.Boot(start);
  const u64 warmup = (kStartDelayNs / 1000000ULL) * tick_freq / 1000ULL;
  while (armGetSystemTick() - start < warmup) {
    __real_svcSleepThread(kPassiveIntervalNs);
    overlay.Step(armGetSystemTick(), tick_freq, false);
  }

  // blur-nx (2026-11-17, audit #29): switch_perf_count_calls (the title's cvar; true when it has none).
  {
    const std::string value = rex::cvar::GetFlagByName("switch_perf_count_calls");
    if (value == "false" || value == "0") g_count_calls.store(false, std::memory_order_relaxed);
  }
  // Invasive sampling is only enabled explicitly, for diagnostics.
  // The normal mode keeps FPS, CPU and counters, without stopping the game.
  bool sample_stacks = false;
  const std::string flag_path = FindStackProfileFlag();  // asura-nx
  if (!flag_path.empty()) {
    sample_stacks = true;
  }
  // banjo-nx (as futari-nx): also from the config, so a profiling config works without copying the flag file to
  // the SD card (the title defines the cvar switch_profile_stacks).
  {
    const std::string value = rex::cvar::GetFlagByName("switch_profile_stacks");
    if (value == "true" || value == "1") sample_stacks = true;
  }
  g_stacks_active.store(sample_stacks, std::memory_order_relaxed);  // asura-nx (RexSwitchPerfStacksActive)
  {  // ssasr-nx (2026-11-27, loads batch M1): the address census (the title's cvar switch_profile_addresses)
    const std::string value = rex::cvar::GetFlagByName("switch_profile_addresses");
    g_addr_census = sample_stacks && (value == "true" || value == "1");
  }
  // blur-nx (2026-11-16, the 15 ms batch): the interval between two stack samples, from the title's cvar
  // switch_profile_stacks_ms (1 when it has none). Each sample pauses one game thread (svcSetThreadActivity), reads its
  // context and stack and resumes it, from a thread above every game thread: at 1 ms that is ~1,000 pauses and ~5,000
  // system calls a second, which no report counts (the sampler leaves itself out).
  u64 sample_interval_ns = kSampleIntervalNs;
  {
    const std::string value = rex::cvar::GetFlagByName("switch_profile_stacks_ms");
    const long ms = value.empty() ? 0 : std::strtol(value.c_str(), nullptr, 10);
    if (ms >= 1 && ms <= 100) sample_interval_ns = u64(ms) * 1000000ULL;
  }
  // aw-nx (2026-11-30): the title's keys of the wait statistics, the wake boost and the re-queue (read by name). The
  // modes word is stored last: the wraps read the skip list only once it is set.
  const auto key_int = [](const char* name, long lo, long hi, long fallback) {
    const std::string value = rex::cvar::GetFlagByName(name);
    const long v = value.empty() ? fallback : std::strtol(value.c_str(), nullptr, 0);
    return v < lo || v > hi ? fallback : v;
  };
  const long requeue_mode = key_int("switch_requeue", 0, 2, 0);
  const u64 requeue_ns = u64(key_int("switch_requeue_ms", 1, 100, 1)) * 1000000ULL;
  {
    const std::string skip = rex::cvar::GetFlagByName("switch_wake_boost_skip");
    for (size_t at = 0; at < skip.size();) {
      size_t end = skip.find(',', at);
      if (end == std::string::npos) end = skip.size();
      if (end > at) g_boost_skip.push_back(skip.substr(at, end - at));
      at = end + 1;
    }
    const std::string stats = rex::cvar::GetFlagByName("switch_wait_stats");
    g_wait_modes.store(u32(key_int("switch_wake_boost", 0, kBoostAll, 0)) |
                           (stats == "true" || stats == "1" ? kWaitStatsBit : 0),
                       std::memory_order_release);
  }
  // aw-nx (2026-12-01): switch_core_trace = "200,260,330" (seconds after the start), each a burst of
  // switch_core_trace_ms (2500) in windows of switch_core_trace_us (1000). It needs the waits' wraps: the statistics on.
  std::vector<u64> ct_times;
  {
    const std::string list = rex::cvar::GetFlagByName("switch_core_trace");
    for (size_t at = 0; at < list.size();) {
      size_t end = list.find(',', at);
      if (end == std::string::npos) end = list.size();
      const long v = std::strtol(list.substr(at, end - at).c_str(), nullptr, 10);
      if (v > 0) ct_times.push_back(u64(v));
      at = end + 1;
    }
    std::sort(ct_times.begin(), ct_times.end());
    if (!ct_times.empty()) g_wait_modes.fetch_or(kWaitStatsBit, std::memory_order_release);
  }
  const u64 ct_ms = u64(key_int("switch_core_trace_ms", 100, 10000, 2500));
  const u64 ct_us = u64(key_int("switch_core_trace_us", 250, 20000, 1000));
  size_t ct_next = 0;
  u64 ct_until = 0;
  // aw-nx (2026-12-01): switch_core3_probe = "150,200" (seconds after the start): Core3ProbeMain.
  {
    const std::string list = rex::cvar::GetFlagByName("switch_core3_probe");
    for (size_t at = 0; at < list.size();) {
      size_t end = list.find(',', at);
      if (end == std::string::npos) end = list.size();
      const long v = std::strtol(list.substr(at, end - at).c_str(), nullptr, 10);
      if (v > 0) g_core3_probe.times.push_back(u64(v));
      at = end + 1;
    }
    std::sort(g_core3_probe.times.begin(), g_core3_probe.times.end());
    if (!g_core3_probe.times.empty()) {
      g_core3_probe.tick_freq = armGetSystemTickFreq();
      g_core3_probe.start = armGetSystemTick();
      if (R_SUCCEEDED(__real_threadCreate(&g_core3_probe.thread, Core3ProbeMain, nullptr, nullptr, 0x8000, 0x3B, 3)))
        threadStart(&g_core3_probe.thread);
    }
  }

  u64 counters_last[kCounterCount]{};
  for (unsigned i = 0; i < kCounterCount; ++i) {
    counters_last[i] = CounterRead(i);
  }
  // banjo-nx (2026-11-01, the public build; port 230): rex_profile.log only with logging on (log_level not "off"),
  // or with stack sampling; port 193's copy of the last one only then too.
  g_write_reports = rex::cvar::GetFlagByName("log_level") != "off" || sample_stacks;
  // Port 193 (TFU-nx's): the last launch's report kept as rex_profile.prev.log, and the build stamp first.
  if (g_write_reports) {
    const std::string prev = std::string(RexSwitchLogDir()) + "rex_profile.prev.log";
    std::remove(prev.c_str());
    if (std::rename(ReportPath().c_str(), prev.c_str()) != 0) std::remove(ReportPath().c_str());
  }
  if (FILE* f = g_write_reports ? std::fopen(ReportPath().c_str(), "w") : nullptr) {
    std::fprintf(f, "%s\n", RexAppBuildStamp());
    std::fprintf(f, "image 0x%016" PRIx64 ", code up to 0x%016" PRIx64 "\n\n", g_base,
                 g_text_hi);
    std::fprintf(f, "Stack sampling: %s (%u ms)\n", sample_stacks ? "active" : "disabled",
                 unsigned(sample_interval_ns / 1000000ULL));
    const FpcrCost fpcr = MeasureFpcrCost(tick_freq);
    std::fprintf(f,
                 "FPCR on this CPU (per access, loop overhead taken off): read %.1f ns, write of the same value "
                 "%.1f ns, write that toggles the flush mode %.1f ns (one cycle is 0.98 ns at 1020 MHz); FPSR: read "
                 "%.1f ns, write of zero %.1f ns; an exclusive increment: relaxed (ldxr/stxr) %.1f ns, acquire/release "
                 "(ldaxr/stlxr) %.1f ns\n",
                 fpcr.read_ns, fpcr.write_same_ns, fpcr.write_toggle_ns, fpcr.fpsr_read_ns, fpcr.fpsr_clear_ns,
                 fpcr.llsc_relaxed_ns, fpcr.llsc_acqrel_ns);
    std::fclose(f);
  }

  // The console overlays read from SaltyNX's shared memory. That is already running from second
  // zero (see the warm-up loop above); only the normal loop continues here.

  // A short first report just to set the starting CPU time.
  u64 report_start = armGetSystemTick();
  Report(1, tick_freq, counters_last, "startup");
  report_start = armGetSystemTick();

  size_t rr = 0;
  size_t mode_index = 0;
  while (true) {
    __real_svcSleepThread(sample_stacks ? sample_interval_ns : requeue_mode ? requeue_ns : kPassiveIntervalNs);
    if (ct_until != 0 || ct_next < ct_times.size()) {
      const u64 now = armGetSystemTick();
      if (ct_until != 0) {
        if (now >= ct_until) {
          CoreTraceEnd(unsigned(ct_next), tick_freq);
          ct_until = 0;
        }
      } else if (now - start >= ct_times[ct_next] * tick_freq) {
        ++ct_next;
        if (CoreTraceStart(ct_ms, ct_us)) ct_until = armGetSystemTick() + ct_ms * tick_freq / 1000;
      }
    }

    // aw-nx (2026-11-30): switch_requeue 2 is the sampler's pause and resume of one thread and nothing else (1 is this
    // thread's wake-up alone): which part of the sampler made the game faster.
    for (size_t tries = 0; !sample_stacks && requeue_mode == 2 && tries < kMaxThreads; ++tries) {
      const size_t idx = rr;
      rr = (rr + 1) % kMaxThreads;
      const u32 h = g_slots[idx].handle.load();
      if (!h) continue;
      if (R_SUCCEEDED(svcSetThreadActivity(h, ThreadActivity_Paused))) svcSetThreadActivity(h, ThreadActivity_Runnable);
      break;
    }

    for (size_t tries = 0; sample_stacks && tries < kMaxThreads; ++tries) {
      const size_t idx = rr;
      rr = (rr + 1) % kMaxThreads;
      Slot& s = g_slots[idx];
      const u32 h = s.handle.load();
      if (!h || !s.busy) {
        continue;
      }
      if (R_FAILED(svcSetThreadActivity(h, ThreadActivity_Paused))) {
        break;
      }
      ThreadContext ctx;
      const Result rc = svcGetThreadContext3(&ctx, h);
      if (R_SUCCEEDED(rc)) {  // sasrt-nx (2026-11-09; port 58): the stack's depth at this sample (top: the mapping's end)
        MemoryInfo dmi;
        u32 dpi = 0;
        if (R_SUCCEEDED(svcQueryMemory(&dmi, &dpi, ctx.sp)) && (dmi.perm & Perm_R)) {
          const u64 top = dmi.addr + dmi.size;
          const u64 depth = top > ctx.sp ? top - ctx.sp : 0;
          if (depth > s.stack_deepest.load(std::memory_order_relaxed)) {
            s.stack_deepest.store(depth, std::memory_order_relaxed);
            if (depth > g_stack_deepest_all.load(std::memory_order_relaxed))
              g_stack_deepest_all.store(depth, std::memory_order_relaxed);
          }
        }
      }
      if (R_SUCCEEDED(rc) && g_sample_count < kMaxSamples) {
        Sample& out = g_samples[g_sample_count++];
        out = {};
        out.pc = ctx.pc.x;
        out.lr = ctx.lr;
        out.slot = static_cast<u16>(idx);
        out.tick = armGetSystemTick();
        // ssasr-nx (loads batch M1): the sampled instruction's access (it has not run yet: its registers are its inputs)
        if (g_addr_census && InText(out.pc) && (out.pc & 3) == 0) {
          out.ea_kind = DecodeAccess(*reinterpret_cast<const u32*>(out.pc), out.pc, ctx, out.ea, out.ea_size);
          if (out.ea_kind)
            out.ea_class = AddrClass(out.ea, ctx.sp, reinterpret_cast<u64>(RexGmBase()), g_base);
        }
        // The stack, with the thread still paused: it is our own memory and
        // there are no locks. Only frames within the region of its sp.
        MemoryInfo smi;
        u32 spi = 0;
        if (R_SUCCEEDED(svcQueryMemory(&smi, &spi, ctx.sp)) && (smi.perm & Perm_R)) {
          const u64 lo = smi.addr, hi = smi.addr + smi.size;
          u64 fp = ctx.fp;
          // banjo-nx (2026-10-20, SASRT's report): x29 can hold anything (recompiled code uses it as a general
          // register); fp + 16 wrapped past 2^64 for fp near it and passed, and the walk read 0xFFFFFFFFFFFFFFF8.
          for (size_t k = 0; k < kFrames && fp >= lo && fp < hi && hi - fp >= 16 && (fp & 7) == 0; ++k) {
            out.frames[k] = reinterpret_cast<const u64*>(fp)[1];
            const u64 next = reinterpret_cast<const u64*>(fp)[0];
            if (next <= fp) {
              break;
            }
            fp = next;
          }
        }
      }
      svcSetThreadActivity(h, ThreadActivity_Runnable);
      break;
    }

    const u64 now = armGetSystemTick();
    // Once per second, FPS and resolution for the overlay (the profile report runs every 10 s).
    overlay.Step(now, tick_freq, true);
    if (now - report_start >= kReportSeconds * tick_freq) {
      // sasrt-nx (2026-11-11, port 71): the report sorts and groups up to 32k stack samples and writes ~800 lines to
      // the SD, and it ran here at 0x2A, above every game thread, on a core the game's threads use. Only the 1 ms
      // samples need 0x2A (to be on time): the report is written at the game's lowest priority (0x3B), from the system
      // core when the process has one (RexSwitchSystemCore, four-core mode), then the sampler goes back to its priority
      // and core. Very likely this removed a ~100 ms render stall in every 10 s window: sasrt-nx's fixed-resolution
      // races at the handheld clocks, stack sampling off, had a ~105 ms worst frame in 5 of 7 windows before the move and
      // 17-28 ms in every window after (different builds and drivers, not a same-build A/B). Its earlier long frames
      // every 10 s with screenshots were the test bot's own (sys-botbase's pixelPeek stalls the game ~250 ms a capture).
      if (WaitStatsOn()) SampleCoresIdle();  // aw-nx (2026-11-30): at 0x2A still, so each core is reached at once
      s32 report_core = -2;
      u64 report_mask = 0;
      const int system_core = RexSwitchSystemCore();
      const bool moved = system_core >= 0 &&
                         R_SUCCEEDED(svcGetThreadCoreMask(&report_core, &report_mask, CUR_THREAD_HANDLE)) &&
                         R_SUCCEEDED(svcSetThreadCoreMask(CUR_THREAD_HANDLE, system_core, 1ull << system_core));
      svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);
      // aw-nx (2026-11-30): the interval is from one report's reading of the counters to the next one's. It was from
      // the end of a report to the start of the next, while the counters (frames, each thread's CPU time) ran through
      // the report's own writing: 0.25 s of a 10 s report, and 1.3 s with the stack sampler on (it sorts and writes
      // the samples), so every "fps" and "CPU %" was 2.7 % too high, and 13 % with the sampler: the whole of the
      // "+12 % with the sampler on" (the renderer's own 10 s lines had 34.4 and 33.4 fps in those runs against 34.0
      // and 34.8 without; 47 reports in 538 s instead of 53).
      const u64 read_at = armGetSystemTick();
      Report(read_at - report_start, tick_freq, counters_last, kModes[mode_index].name);
      if (moved) svcSetThreadCoreMask(CUR_THREAD_HANDLE, report_core, report_mask);
      svcSetThreadPriority(CUR_THREAD_HANDLE, 0x2A);
      if (g_ab_active.load(std::memory_order_relaxed)) {
        mode_index = (mode_index + 1) % kModeCount;
        g_skip_mask.store(kModes[mode_index].mask, std::memory_order_relaxed);
        if (mode_index == 0) {
          // Full cycle: it turns itself off and the game looks right again.
          g_ab_active.store(false, std::memory_order_relaxed);
        }
      }
      report_start = read_at;
    }
  }
}

/* Priority 102: after switch_crash_hooks.c, before the SDK. */
__attribute__((constructor(102))) void StartProfiler() {
  g_base = reinterpret_cast<u64>(&_start);
  MemoryInfo mi;
  u32 page_info = 0;
  if (R_SUCCEEDED(svcQueryMemory(&mi, &page_info, g_base))) {
    g_text_lo = mi.addr;
    g_text_hi = mi.addr + mi.size;
  }
  Register(envGetMainThreadHandle());
  std::strncpy(g_slots[0].name, "main (UI)", sizeof(g_slots[0].name) - 1);
  // 0x2A: above everything in the game (audio runs at 0x2B), so the samples
  // are taken on time. It sleeps almost all the time.
  if (R_SUCCEEDED(__real_threadCreate(&g_thread, ProfilerMain, nullptr, nullptr, 0x10000, 0x2A,
                                      -2))) {
    threadStart(&g_thread);
  }
}

}  // namespace

extern "C" {

/*
 * banjo-nx: optional per-thread hooks for an app-side profiler (app/src/profiler, ported from
 * UnleashedRecomp-NX). Weak: titles that do not define them pay one null check per thread event.
 */
void RexSwitchAppThreadCreated(u32 handle) __attribute__((weak));
void RexSwitchAppThreadNamed(u32 handle, const char* name) __attribute__((weak));
void RexSwitchAppThreadClosed(u32 handle) __attribute__((weak));

Result __wrap_threadCreate(Thread* t, ThreadFunc entry, void* arg, void* stack_mem,
                           size_t stack_sz, int prio, int cpuid) {
  const Result rc = __real_threadCreate(t, entry, arg, stack_mem, stack_sz, prio, cpuid);
  if (R_SUCCEEDED(rc) && t) {
    Register(t->handle);
    if (RexSwitchAppThreadCreated) {
      RexSwitchAppThreadCreated(t->handle);
    }
  }
  return rc;
}

Result __wrap_threadClose(Thread* t) {
  if (t) {
    Unregister(t->handle);
    if (RexSwitchAppThreadClosed) {
      RexSwitchAppThreadClosed(t->handle);
    }
  }
  return __real_threadClose(t);
}

/* libnx calls that cost IPC or walk memory. See CallShard. */
Result __wrap_nvFenceWait(NvFence* f, s32 timeout_us) {
  const u64 from = armGetSystemTick();
  const Result rc = __real_nvFenceWait(f, timeout_us);
  Note(timeout_us == 0 ? kFenceQuery : kFenceWait, from);
  return rc;
}

// Port 167 (from fnxf_xiii): plume_deko3d_commands.cpp, the channel's report of a failed kickoff (weak: a build
// without plume's deko3d back end has none).
extern "C" __attribute__((weak)) void RexSwitchGpuKickoffFailed(NvGpuChannel* channel, uint32_t rc);

Result __wrap_nvGpuChannelKickoff(NvGpuChannel* c) {
  const u64 from = armGetSystemTick();
  const Result rc = __real_nvGpuChannelKickoff(c);
  Note(kKickoff, from);
  if (R_FAILED(rc) && RexSwitchGpuKickoffFailed)
    RexSwitchGpuKickoffFailed(c, rc);
  return rc;
}

/*
 * blur-nx (2026-11-23, the boot crash of 17:32:19; the user: "fix the crash"): deko3d's dkMemBlockCreate aborts the
 * process when nvMapCreate or the GPU mapping (nvAddressSpaceMap -> nvioctlNvhostAsGpu_MapBufferEx) fails: its
 * MemBlock::initialize returns DkResult_Fail and dkMemBlockCreate calls RaiseError -> diagAbortWithResult (2359-0001),
 * with no failure path for the caller. It failed as the title screen loaded, three audout appends refused as ring-full
 * (0x1099: the audio service had stopped taking buffers) just before, as in the 11-13 21:16 crash during a race load.
 * So a failed call is made again, after waits of 1, 2, 4 ... 250 ms, for up to switch_nv_map_retry_ms (libnx's
 * nvMapCreate closes its handle when it fails; a GPU mapping that failed leaves nothing behind), and each failure, saved
 * or not, is reported through RexSwitchNvRetryLogHook (plume's deko3d log) with the result codes, the time, the
 * process's unused memory and its count of memory regions. The last one is kept for __wrap_diagAbortWithResult below.
 */
void (*RexSwitchNvRetryLogHook)(const char* line) = nullptr;

struct RexNvFailure {
  u32 seq, which;           // which: 1 nvMapCreate, 2 the GPU mapping (MapBufferEx)
  u32 rc_first, rc_last;    // the first failure, the last call's result
  u32 calls, ok, ms;        // calls made, whether the last succeeded, the time from the first failure
  u32 flags_kind;           // nvMapCreate: kind | cacheable << 31; MapBufferEx: flags | kind << 16
  u64 size, addr;           // nvMapCreate: the CPU address; MapBufferEx: the nvmap handle
};
static std::atomic<u32> g_rex_nv_fail_seq{0};
static RexNvFailure g_rex_nv_last_fail{};
static std::atomic<s64> g_rex_nv_retry_ms{-1};

static u32 RexNvRetryBudgetMs(void) {
  s64 v = g_rex_nv_retry_ms.load(std::memory_order_relaxed);
  if (v < 0) {
    const std::string s = rex::cvar::GetFlagByName("switch_nv_map_retry_ms");
    v = s.empty() ? 10000 : std::strtol(s.c_str(), nullptr, 10);
    if (v < 0) v = 0;
    g_rex_nv_retry_ms.store(v, std::memory_order_relaxed);
  }
  return static_cast<u32>(v);
}

// blur_nv_fail_inject (Blur's cvar, a test): every this many pins and GPU mappings, the first call is failed here
// (LibnxNvidiaError_Timeout, without reaching nvservices) so the second tries above are seen to work. Read at the first
// call (the config is loaded before deko3d's device is made).
static std::atomic<s64> g_rex_nv_inject{-1};
static std::atomic<u32> g_rex_nv_inject_calls{0};
static bool RexNvInjectFailure(void) {
  s64 k = g_rex_nv_inject.load(std::memory_order_relaxed);
  if (k < 0) {
    const std::string s = rex::cvar::GetFlagByName("blur_nv_fail_inject");
    k = s.empty() ? 0 : std::strtol(s.c_str(), nullptr, 10);
    if (k < 0) k = 0;
    g_rex_nv_inject.store(k, std::memory_order_relaxed);
  }
  return k > 0 && (g_rex_nv_inject_calls.fetch_add(1, std::memory_order_relaxed) + 1) % static_cast<u32>(k) == 0;
}

// The process's memory regions as svcQueryMemory lists them (the kernel's blocks after merging), and those with an
// attribute set (device-shared, uncached, locked).
static void RexCountMemoryRegions(u32& regions, u32& with_attr) {
  regions = with_attr = 0;
  MemoryInfo mi;
  u32 page_info = 0;
  u64 addr = 0;
  while (regions < 200000) {
    if (R_FAILED(svcQueryMemory(&mi, &page_info, addr)) || mi.size == 0) break;
    ++regions;
    if (mi.type != MemType_Unmapped && mi.attr != 0) ++with_attr;
    const u64 next = mi.addr + mi.size;
    if (next <= addr) break;
    addr = next;
  }
}

}  // extern "C" (a template cannot have C linkage)
template <typename Call>
static Result RexNvRetry(u32 which, Result rc, u64 size, u64 addr, u32 flags_kind, Call&& call) {
  const u64 t0 = armGetSystemTick();
  const u32 budget = RexNvRetryBudgetMs();
  const Result first = rc;
  u32 calls = 1;
  u64 wait_ms = 1;
  while (R_FAILED(rc)) {
    const u64 spent = armTicksToNs(armGetSystemTick() - t0) / 1000000ULL;
    if (spent >= budget) break;
    __real_svcSleepThread(static_cast<s64>(std::min<u64>(wait_ms, budget - spent)) * 1000000LL);
    wait_ms = std::min<u64>(wait_ms * 2, 250);
    rc = call();
    ++calls;
  }
  RexNvFailure f{};
  f.seq = g_rex_nv_fail_seq.fetch_add(1, std::memory_order_relaxed) + 1;
  f.which = which;
  f.rc_first = first;
  f.rc_last = rc;
  f.calls = calls;
  f.ok = R_SUCCEEDED(rc) ? 1 : 0;
  f.ms = static_cast<u32>(armTicksToNs(armGetSystemTick() - t0) / 1000000ULL);
  f.flags_kind = flags_kind;
  f.size = size;
  f.addr = addr;
  g_rex_nv_last_fail = f;
  if (RexSwitchNvRetryLogHook) {
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    u32 regions = 0, with_attr = 0;
    RexCountMemoryRegions(regions, with_attr);
    char line[384];
    snprintf(line, sizeof(line),
             "nv failure %u: %s of %" PRIu64 " KiB (%s 0x%" PRIx64 ", 0x%X) failed with 0x%X (%04u-%04u): %s after "
             "%u calls in %u ms (the last 0x%X); process %" PRIu64 " MB unused, %u memory regions (%u with an attribute)",
             f.seq, which == 1 ? "nvMapCreate" : "the GPU mapping", size >> 10, which == 1 ? "at" : "nvmap handle",
             addr, flags_kind, first, 2000 + R_MODULE(first), R_DESCRIPTION(first),
             f.ok ? "made" : "STILL FAILING", calls, f.ms, rc, total > used ? (total - used) >> 20 : 0, regions,
             with_attr);
    RexSwitchNvRetryLogHook(line);
  }
  return rc;
}
extern "C" {

Result __wrap_nvMapCreate(NvMap* m, void* cpu_addr, u32 size, u32 align, NvKind kind, bool is_cpu_cacheable) {
  const u64 from = armGetSystemTick();
  Result rc = RexNvInjectFailure() ? MAKERESULT(Module_LibnxNvidia, LibnxNvidiaError_Timeout)
                                   : __real_nvMapCreate(m, cpu_addr, size, align, kind, is_cpu_cacheable);
  if (R_FAILED(rc)) {
    rc = RexNvRetry(1, rc, size, reinterpret_cast<u64>(cpu_addr),
                    static_cast<u32>(kind) | (is_cpu_cacheable ? 0x80000000u : 0u),
                    [&] { return __real_nvMapCreate(m, cpu_addr, size, align, kind, is_cpu_cacheable); });
  }
  Note(is_cpu_cacheable ? kNvMapCached : kNvMapNoCache, from, size);
  return rc;
}

/*
 * blur-nx (2026-11-23): deko3d's errors end in diagAbortWithResult, which writes nothing: the 17:32:19 crash left an
 * empty rex_crash.log, and Atmosphère's report dumps only the first 0x100 bytes of the thread's TLS (plume's DKBLOCK1
 * crumb is at 0x138). Here rex_crash.log is written first (the reason with the last nv failure, the stack, the recent
 * stderr), and a record ("RXABORT1": the result, the last nv failure, the crumb) is left in this frame, which the
 * report's stack dump (0x100 bytes from the break's stack pointer, 32 below this frame) shows. abort() and the exit hook
 * (Module_Libnx 101 and 103) have written rex_crash.log already.
 */
void __real_diagAbortWithResult(Result res) NX_NORETURN;
void RexSwitchCrashLog(const char* reason, const ThreadExceptionDump* ctx, u64 stack, u64 pc);

static __attribute__((noinline)) void RexAbortReport(Result res, u64 frame, u64 pc) {
  if (R_MODULE(res) == Module_Libnx && (R_DESCRIPTION(res) == 101 || R_DESCRIPTION(res) == 103)) return;
  const RexNvFailure f = g_rex_nv_last_fail;
  char reason[320];
  if (f.seq) {
    snprintf(reason, sizeof(reason),
             "diagAbortWithResult(0x%X = %04u-%04u); the last nv failure (%u): %s of %" PRIu64 " KiB, 0x%" PRIx64
             ", 0x%X: 0x%X first, 0x%X last, %u calls, %u ms, %s",
             res, 2000 + R_MODULE(res), R_DESCRIPTION(res), f.seq, f.which == 1 ? "nvMapCreate" : "the GPU mapping",
             f.size >> 10, f.addr, f.flags_kind, f.rc_first, f.rc_last, f.calls, f.ms, f.ok ? "made" : "not made");
  } else {
    snprintf(reason, sizeof(reason), "diagAbortWithResult(0x%X = %04u-%04u); no nv failure before it", res,
             2000 + R_MODULE(res), R_DESCRIPTION(res));
  }
  RexSwitchCrashLog(reason, NULL, frame, pc);
}

NX_NORETURN void __wrap_diagAbortWithResult(Result res) {
  struct Record {
    char magic[8];
    u32 res;
    RexNvFailure nv;
    u8 crumb[0x44];
  };
  volatile Record r;
  const char magic[8] = {'R', 'X', 'A', 'B', 'O', 'R', 'T', '1'};
  for (int i = 0; i < 8; ++i) r.magic[i] = magic[i];
  r.res = res;
  const RexNvFailure f = g_rex_nv_last_fail;
  const u8* fb = reinterpret_cast<const u8*>(&f);
  volatile u8* rb = reinterpret_cast<volatile u8*>(&r.nv);
  for (size_t i = 0; i < sizeof(f); ++i) rb[i] = fb[i];
  const volatile u8* tls = static_cast<const volatile u8*>(armGetTls()) + 0x138;
  for (size_t i = 0; i < sizeof(r.crumb); ++i) r.crumb[i] = tls[i];
  RexAbortReport(res, reinterpret_cast<u64>(__builtin_frame_address(0)),
                 reinterpret_cast<u64>(__builtin_return_address(0)));
  __asm__ volatile("" : : "r"(&r) : "memory");
  __real_diagAbortWithResult(res);
}

Result __wrap_nvAddressSpaceAllocFixed(NvAddressSpace* a, bool sparse, u64 size, iova_t iova) {
  const u64 from = armGetSystemTick();
  const Result rc = __real_nvAddressSpaceAllocFixed(a, sparse, size, iova);
  Note(kReserveAddress, from, size);
  return rc;
}

Result __wrap_nvioctlNvhostAsGpu_MapBufferEx(u32 fd, u32 flags, u32 kind, u32 nvmap_handle, u32 page_size,
                                             u64 buffer_offset, u64 mapping_size, u64 input_offset, u64* offset) {
  const u64 from = armGetSystemTick();
  Result rc = RexNvInjectFailure() ? MAKERESULT(Module_LibnxNvidia, LibnxNvidiaError_Timeout)
                                   : __real_nvioctlNvhostAsGpu_MapBufferEx(fd, flags, kind, nvmap_handle, page_size,
                                                                           buffer_offset, mapping_size, input_offset,
                                                                           offset);
  if (R_FAILED(rc)) {  // blur-nx (2026-11-23): see RexNvRetry
    rc = RexNvRetry(2, rc, mapping_size, nvmap_handle, (flags & 0xFFFF) | (kind << 16), [&] {
      return __real_nvioctlNvhostAsGpu_MapBufferEx(fd, flags, kind, nvmap_handle, page_size, buffer_offset,
                                                   mapping_size, input_offset, offset);
    });
  }
  Note(kMappingGpu, from, mapping_size);
  return rc;
}

void __wrap_armDCacheClean(void* addr, size_t size) {
  const u64 from = armGetSystemTick();
  __real_armDCacheClean(addr, size);
  Note(kCacheClean, from, size);
}

/*
 * The presentation interval (masseffect_interval_swap).
 *
 * It is reapplied on every present, not when the chain is created, on purpose: the WSI sets it to 1
 * when creating the swapchain, and the chain is recreated when switching from docked to handheld.
 * With 0 nothing is touched and the swapchain mode rules (IMMEDIATE -> interval 0).
 *
 * libnx only accepts interval 0 if the NWindow has three or more buffers; the Horizon WSI always
 * configures exactly 3, so the condition holds. 2 is always accepted.
 *
 * Warning: it is 0 and must stay that way. Measured: with the current frame time, setting 2 sends
 * 22 % of the frames to 66.7 ms. It only makes sense with a median frame time below 31 ms.
 */
std::atomic<unsigned> g_interval_swap{0};

/*
 * renut-ultimate (2026-11-16, port 145; tw2de_nx's tw2de_async_present of 2026-11-13, ON at the user's word: "port the
 * speed ups as on by default"; the key banjo_async_present, app/src/renut_engine/gpu/banjo_renut_tuning.cpp): the
 * window's two binder calls off the presenting thread.
 *
 * nwindowQueueBuffer and the bqDequeueBuffer inside nwindowDequeueBuffer are binder transactions answered by the
 * compositor's process: tw2de_nx measured 1.40 and 1.33 ms a call in its heaviest 10 s, 2.7 ms a frame in which the
 * renderer's feed thread only waits. With the key on, a helper thread makes them: the queue call returns at once, the
 * helper queues the buffer and right away dequeues the next one, which the next nwindowDequeueBuffer call takes
 * (waiting for the helper if it is not there yet). The same calls on the window in the same order (queue N, dequeue,
 * queue N+1, ...), so the same buffers at the same vblanks; only the caller no longer waits for the answers. A dequeue
 * that finds no free buffer blocks the helper as it blocked the caller, and the caller then waits at its next dequeue:
 * the pacing at the frame cap is the same. RexSwitchPerfPresentQuiesce: before a swapchain lets go of the window
 * (libnx refuses to release its buffers while one is dequeued), the buffer dequeued ahead is cancelled (plume).
 */
struct AsyncPresent {
  Mutex mutex = 0;
  CondVar work = 0, done = 0;
  Thread thread{};
  std::atomic<int> state{0};   // 0 not asked yet, 1 on (the helper runs), -1 off
  bool queue_pending = false;  // a queue call the helper has not finished (the dequeue after it included)
  NWindow* nw = nullptr;
  s32 queue_slot = -1;
  bool queue_has_fence = false;
  NvMultiFence queue_fence{};
  bool held = false;           // the dequeue made ahead, not yet taken by a caller
  Result held_rc = 0;
  s32 held_slot = -1;
  NvMultiFence held_fence{};
};
static AsyncPresent g_async;

static void AsyncPresentMain(void*) {
  AsyncPresent& a = g_async;
  mutexLock(&a.mutex);
  for (;;) {
    while (!a.queue_pending) condvarWait(&a.work, &a.mutex);
    NWindow* const nw = a.nw;
    const s32 slot = a.queue_slot;
    const bool has_fence = a.queue_has_fence;
    const NvMultiFence fence = a.queue_fence;
    mutexUnlock(&a.mutex);
    const u64 from = armGetSystemTick();
    __real_nwindowQueueBuffer(nw, slot, has_fence ? &fence : nullptr);
    Note(kQueueBuffer, from);
    s32 next = -1;
    NvMultiFence next_fence{};
    const Result rc = __real_nwindowDequeueBuffer(nw, &next, &next_fence);
    mutexLock(&a.mutex);
    a.held = true;
    a.held_rc = rc;
    a.held_slot = next;
    a.held_fence = next_fence;
    a.queue_pending = false;
    condvarWakeAll(&a.done);
  }
}

// Whether the helper makes the calls (decided at the first queue call: the config is read by then).
static bool AsyncPresentOn() {
  AsyncPresent& a = g_async;
  int state = a.state.load(std::memory_order_acquire);
  if (state == 0) [[unlikely]] {
    const std::string value = rex::cvar::GetFlagByName("banjo_async_present");
    state = -1;
    if (value == "true" || value == "1") {
      // Cores 0 and 2 (not the feed thread's core 1), at the top priority the process may use: it runs for
      // microseconds between its waits.
      if (R_SUCCEEDED(threadCreate(&a.thread, AsyncPresentMain, nullptr, nullptr, 0x10000, 0x2C, 2))) {
        svcSetThreadCoreMask(a.thread.handle, 2, 0x5);
        if (R_SUCCEEDED(threadStart(&a.thread))) state = 1;
      }
    }
    a.state.store(state, std::memory_order_release);
  }
  return state > 0;
}

// The queue call handed to the helper. False: not handed (the caller makes it).
static bool AsyncPresentQueue(NWindow* nw, s32 slot, const NvMultiFence* fence) {
  AsyncPresent& a = g_async;
  mutexLock(&a.mutex);
  while (a.queue_pending) condvarWait(&a.done, &a.mutex);
  if (a.held) {
    // A buffer dequeued ahead that no caller took: this slot did not come from it. Not expected (a caller dequeues
    // before it queues); the caller makes this call itself.
    mutexUnlock(&a.mutex);
    return false;
  }
  a.nw = nw;
  a.queue_slot = slot;
  a.queue_has_fence = fence != nullptr;
  if (fence) a.queue_fence = *fence;
  a.queue_pending = true;
  condvarWakeOne(&a.work);
  mutexUnlock(&a.mutex);
  return true;
}

Result __wrap_nwindowDequeueBuffer(NWindow* nw, s32* out_slot, NvMultiFence* out_fence) {
  AsyncPresent& a = g_async;
  if (a.state.load(std::memory_order_acquire) <= 0) return __real_nwindowDequeueBuffer(nw, out_slot, out_fence);
  mutexLock(&a.mutex);
  while (a.queue_pending) condvarWait(&a.done, &a.mutex);
  if (a.held && a.nw == nw) {
    a.held = false;
    const Result rc = a.held_rc;
    if (R_SUCCEEDED(rc)) {
      if (out_slot) *out_slot = a.held_slot;
      if (out_fence) *out_fence = a.held_fence;
    }
    mutexUnlock(&a.mutex);
    return rc;
  }
  mutexUnlock(&a.mutex);
  return __real_nwindowDequeueBuffer(nw, out_slot, out_fence);
}

void RexSwitchPerfPresentQuiesce(NWindow* nw) {
  AsyncPresent& a = g_async;
  if (a.state.load(std::memory_order_acquire) <= 0) return;
  mutexLock(&a.mutex);
  while (a.queue_pending) condvarWait(&a.done, &a.mutex);
  if (a.held && a.nw == nw) {
    a.held = false;
    if (R_SUCCEEDED(a.held_rc)) nwindowCancelBuffer(nw, a.held_slot, &a.held_fence);
  }
  mutexUnlock(&a.mutex);
}

Result __wrap_nwindowQueueBuffer(NWindow* nw, s32 slot, const NvMultiFence* fence) {
  const u64 from = armGetSystemTick();
  const unsigned request = g_interval_swap.load(std::memory_order_relaxed);
  if (request != 0 && nw != nullptr && nw->swap_interval != request) {
    nwindowSetSwapInterval(nw, request);
  }
  // Port 145 (banjo_async_present): handed to the helper when it runs.
  if (AsyncPresentOn() && AsyncPresentQueue(nw, slot, fence))
    return 0;
  const Result rc = __real_nwindowQueueBuffer(nw, slot, fence);
  Note(kQueueBuffer, from);
  return rc;
}

Result __wrap_bqDequeueBuffer(Binder* b, bool async, u32 width, u32 height, s32 format, u32 usage, s32* buf,
                              NvMultiFence* fence) {
  const u64 from = armGetSystemTick();
  const Result rc = __real_bqDequeueBuffer(b, async, width, height, format, usage, buf, fence);
  Note(kDequeueBuffer, from);
  return rc;
}

// blur-nx (2026-11-13, M-44): the calling thread's slot, found once (none: not registered, e.g. the main thread).
Slot* CurrentSlot() {
  thread_local size_t index = SIZE_MAX;
  if (index == SIZE_MAX) [[unlikely]] {
    const u32 h = threadGetCurHandle();
    index = kMaxThreads;
    for (size_t i = 0; i < kMaxThreads; ++i) {
      if (g_slots[i].handle.load(std::memory_order_relaxed) == h) {
        index = i;
        g_slots[i].tls.store(reinterpret_cast<u64>(armGetTls()), std::memory_order_relaxed);
        break;
      }
    }
  }
  return index < kMaxThreads ? &g_slots[index] : nullptr;
}

void AddOwn(std::atomic<u64>& counter, u64 value) {  // one writer: a load and a store
  counter.store(counter.load(std::memory_order_relaxed) + value, std::memory_order_relaxed);
}

thread_local s8 tl_boost = -1;  // -1: not decided, 0: never, 1: this thread is boosted
thread_local u8 tl_boost_tries = 0;

bool ResolveBoost() {
  Slot* slot = CurrentSlot();
  if (!slot) {
    tl_boost = 0;
    return false;
  }
  if (!slot->name[0] && ++tl_boost_tries < 64) return false;  // not named yet (the skip list goes by name)
  s32 priority = -1;
  tl_boost = R_SUCCEEDED(svcGetThreadPriority(&priority, CUR_THREAD_HANDLE)) && priority == 0x3B ? 1 : 0;
  for (const std::string& prefix : g_boost_skip)
    if (std::strncmp(slot->name, prefix.c_str(), prefix.size()) == 0) tl_boost = 0;
  return tl_boost == 1;
}

inline bool BoostBegin(u32 modes, u32 kind) {
  if (!(modes & kind)) return false;
  if (tl_boost < 0 ? !ResolveBoost() : tl_boost != 1) return false;
  return R_SUCCEEDED(svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3A));
}
inline void BoostEnd() { svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B); }

// The last signal of an address (an event's word, a condition variable, a mutex): a small table, the address checked.
// Statistics only: a torn pair costs one wrong sample.
struct WakeStamp {
  std::atomic<u64> key{0}, tick{0};
};
WakeStamp g_wake_stamps[1024];
inline WakeStamp& StampOf(const void* address) {
  const uintptr_t a = reinterpret_cast<uintptr_t>(address);
  return g_wake_stamps[((a >> 2) ^ (a >> 12)) & 1023];
}
inline void CtNote(unsigned kind, u64 from, u64 to, u64 late_from, const void* address);
inline void StampSignal(const void* address) {
  WakeStamp& s = StampOf(address);
  const u64 now = armGetSystemTick();
  s.tick.store(now, std::memory_order_relaxed);
  s.key.store(reinterpret_cast<uintptr_t>(address), std::memory_order_relaxed);
  if (CtOn()) CtNote(kCtSignal, now, now, 0, address);
}
inline u64 StampRead(const void* address) {
  const WakeStamp& s = StampOf(address);
  return s.key.load(std::memory_order_relaxed) == reinterpret_cast<uintptr_t>(address)
             ? s.tick.load(std::memory_order_relaxed)
             : 0;
}

inline void CtNote(unsigned kind, u64 from, u64 to, u64 late_from, const void* address) {
  Slot* slot = CurrentSlot();
  const u32 i = g_ct.event_count.fetch_add(1, std::memory_order_relaxed);
  if (i >= kCtMaxEvents) return;
  g_ct.events[i] = {from, u32(to - from), late_from >= from && late_from <= to ? u32(to - late_from) : UINT32_MAX,
                    u32(reinterpret_cast<uintptr_t>(address)), u16(slot ? slot - g_slots : 0xFFFF), u8(kind)};
}
// One wait of 'kind' from 'from' to 'now'. late_from: when the thread was woken or due (0: not known).
void WaitNote(unsigned kind, u64 from, u64 now, u64 late_from, const void* address = nullptr) {
  if (CtOn()) CtNote(kind, from, now, late_from, address);
  Slot* slot = CurrentSlot();
  if (!slot) return;
  std::atomic<u64>* v = &slot->wv[kind * kWvPerKind];
  AddOwn(v[kWvCalls], 1);
  AddOwn(v[kWvBlockedTicks], now - from);
  if (late_from < from || late_from > now) return;
  static const u64 edges[kWaitBuckets - 1] = {armNsToTicks(100000), armNsToTicks(300000), armNsToTicks(1000000),
                                              armNsToTicks(3000000), armNsToTicks(10000000)};
  const u64 late = now - late_from;
  unsigned bucket = 0;
  while (bucket < kWaitBuckets - 1 && late >= edges[bucket]) ++bucket;
  AddOwn(v[kWvWoken], 1);
  AddOwn(v[kWvLateTicks], late);
  AddOwn(v[kWvHist + bucket], 1);
  if (late > slot->late_worst.load(std::memory_order_relaxed)) slot->late_worst.store(late, std::memory_order_relaxed);
}

// A timed-out wait was due at its timeout; any other return is looked up in the stamps.
inline u64 LateFrom(Result rc, u64 from, u64 timeout_ns, const void* address) {
  if (R_VALUE(rc) == KERNELRESULT(TimedOut)) return s64(timeout_ns) > 0 ? from + armNsToTicks(timeout_ns) : 0;
  return address ? StampRead(address) : 0;
}

void __wrap_svcSleepThread(s64 nano) {
  const u32 modes = g_wait_modes.load(std::memory_order_relaxed);
  const bool boosted = nano > 0 && BoostBegin(modes, kBoostSleep);
  if (!g_count_calls.load(std::memory_order_relaxed) && !(modes & kWaitStatsBit)) {  // blur-nx (2026-11-17, audit #29)
    __real_svcSleepThread(nano);
    if (boosted) BoostEnd();
    return;
  }
  const u64 from = armGetSystemTick();
  __real_svcSleepThread(nano);
  if (boosted) BoostEnd();
  Note(nano == 0 ? kSleep0 : nano < 0 ? kSleepYield : nano <= 1000000 ? kSleepShort : kSleepLong, from);
  const u64 now = armGetSystemTick();
  if (Slot* slot = CurrentSlot()) {  // blur-nx (2026-11-13, M-44): the thread's own counters
    if (nano <= 0) {
      AddOwn(slot->yields, 1);
    } else if (nano <= 1000000) {
      AddOwn(slot->sleeps, 1);
      AddOwn(slot->sleep_ticks, now - from);
    } else {
      AddOwn(slot->long_sleeps, 1);
    }
  }
  if ((modes & kWaitStatsBit) && nano > 0) WaitNote(kWaitSleep, from, now, from + armNsToTicks(u64(nano)));
  if (nano <= 0 && CtOn()) CtNote(kWaitKinds, from, now, 0, nullptr);
}

Result __wrap_svcWaitForAddress(void* address, u32 arb_type, s64 value, s64 timeout) {
  const u32 modes = g_wait_modes.load(std::memory_order_relaxed);
  if (!modes) return __real_svcWaitForAddress(address, arb_type, value, timeout);
  const bool boosted = timeout != 0 && BoostBegin(modes, kBoostAddress);
  const u64 from = armGetSystemTick();
  const Result rc = __real_svcWaitForAddress(address, arb_type, value, timeout);
  if (boosted) BoostEnd();
  if (modes & kWaitStatsBit)
    WaitNote(kWaitAddress, from, armGetSystemTick(), LateFrom(rc, from, u64(timeout), address), address);
  return rc;
}

Result __wrap_svcSignalToAddress(void* address, u32 signal_type, s32 value, s32 count) {
  if (g_wait_modes.load(std::memory_order_relaxed) & kWaitStatsBit) StampSignal(address);
  return __real_svcSignalToAddress(address, signal_type, value, count);
}

// libnx's condition variable: key is the mutex, tag_location the condition (what svcSignalProcessWideKey names).
Result __wrap_svcWaitProcessWideKeyAtomic(u32* key, u32* tag_location, u32 self_tag, u64 timeout) {
  const u32 modes = g_wait_modes.load(std::memory_order_relaxed);
  if (!modes) return __real_svcWaitProcessWideKeyAtomic(key, tag_location, self_tag, timeout);
  const bool boosted = timeout != 0 && BoostBegin(modes, kBoostCondvar);
  const u64 from = armGetSystemTick();
  const Result rc = __real_svcWaitProcessWideKeyAtomic(key, tag_location, self_tag, timeout);
  if (boosted) BoostEnd();
  if (modes & kWaitStatsBit)
    WaitNote(kWaitCondvar, from, armGetSystemTick(), LateFrom(rc, from, timeout, tag_location), tag_location);
  return rc;
}

void __wrap_svcSignalProcessWideKey(u32* key, s32 num) {
  if (g_wait_modes.load(std::memory_order_relaxed) & kWaitStatsBit) StampSignal(key);
  __real_svcSignalProcessWideKey(key, num);
}

// A contended mutex: the thread sleeps until the owner's unlock hands it over.
Result __wrap_svcArbitrateLock(u32 wait_tag, u32* tag_location, u32 self_tag) {
  const u32 modes = g_wait_modes.load(std::memory_order_relaxed);
  if (!modes) return __real_svcArbitrateLock(wait_tag, tag_location, self_tag);
  const bool boosted = BoostBegin(modes, kBoostLock);
  const u64 from = armGetSystemTick();
  const Result rc = __real_svcArbitrateLock(wait_tag, tag_location, self_tag);
  if (boosted) BoostEnd();
  if (modes & kWaitStatsBit) WaitNote(kWaitLock, from, armGetSystemTick(), StampRead(tag_location), tag_location);
  return rc;
}

Result __wrap_svcArbitrateUnlock(u32* tag_location) {
  if (g_wait_modes.load(std::memory_order_relaxed) & kWaitStatsBit) StampSignal(tag_location);
  return __real_svcArbitrateUnlock(tag_location);
}

Result __wrap_svcWaitSynchronization(s32* index, const Handle* handles, s32 handleCount, u64 timeout) {
  const u32 modes = g_wait_modes.load(std::memory_order_relaxed);
  if (!modes) return __real_svcWaitSynchronization(index, handles, handleCount, timeout);
  const bool boosted = timeout != 0 && BoostBegin(modes, kBoostHandles);
  const u64 from = armGetSystemTick();
  const Result rc = __real_svcWaitSynchronization(index, handles, handleCount, timeout);
  if (boosted) BoostEnd();
  if (modes & kWaitStatsBit) WaitNote(kWaitHandles, from, armGetSystemTick(), LateFrom(rc, from, timeout, nullptr));
  return rc;
}

// A request to a system service (files, audio, the GPU's driver): blocked until it answers.
Result __wrap_svcSendSyncRequest(Handle session) {
  if (!(g_wait_modes.load(std::memory_order_relaxed) & kWaitStatsBit)) return __real_svcSendSyncRequest(session);
  const u64 from = armGetSystemTick();
  const Result rc = __real_svcSendSyncRequest(session);
  WaitNote(kWaitIpc, from, armGetSystemTick(), 0);
  return rc;
}

/*
 * Counters: 0 = guest present, 1 = read emulated through the shadow,
 * 2 = fault resolved by an SDK handler, 3 = retry emulated through the
 * shadow, 4 = SEH. 28..32 = draws per surface width from IssueDraw
 * (1600 or more, 1280-1599, 640-1279, 256-639, under 256).
 */
// asura-nx: whether stack sampling runs (the profiler overlay's pacing panel says it).
bool RexSwitchPerfStacksActive(void) {
  return g_stacks_active.load(std::memory_order_relaxed);
}

// A long frame, in armGetSystemTick ticks (see WindowHitch).
void RexSwitchPerfHitch(u64 start, u64 end) {
  const u32 i = g_num_hitches.fetch_add(1);
  if (i < kMaxHitches) {
    g_hitches[i] = {start, end};
  }
}

void RexSwitchPerfExclusiveCore(int core) {
  // 10 + K: core K, light guest threads allowed on it too.
  // 10 + K: light guest threads allowed on K; 20 + K: the render thread raised above the ring thread.
  // Both may be combined: 30 + K.
  if (core < 0) return;
  g_core_render.store(core >= 20, std::memory_order_relaxed);
  g_light_core.store((core % 20) >= 10, std::memory_order_relaxed);
  g_exclusive_core.store(core % 10, std::memory_order_relaxed);
}

void RexSwitchPerfResolution(unsigned w, unsigned h) {
  g_resolution.store(((w & 0xFFFF) << 16) | (h & 0xFFFF), std::memory_order_relaxed);
}

// See g_interval_swap, next to the nwindowQueueBuffer wrapper. 0 = touch nothing (the normal case).
void RexSwitchPerfIntervalSwap(unsigned vblanks) {
  g_interval_swap.store(vblanks, std::memory_order_relaxed);
}

// aw-nx (2026-12-01): a frame mark in the core trace's burst (0: the render thread's present, 1: the game's Swap).
void RexSwitchCoreTraceMark(unsigned kind) {
  if (!CtOn()) return;
  const u32 i = g_ct.mark_count.fetch_add(1, std::memory_order_relaxed);
  if (i < kCtMaxMarks) g_ct.marks[i] = (armGetSystemTick() << 1) | (kind & 1);
}

void RexSwitchPerfCount(unsigned id) {
  if (id < kCounterCount) {
    CounterOf(id).fetch_add(1, std::memory_order_relaxed);
  }
  if (id == 0) {
    if (CtOn()) RexSwitchCoreTraceMark(0);
    // Counter 0 is presents. The console overlay clears the "alive" mark and the resolution mark and
    // only waits 100 ms, so it has to be answered on every frame, not once per second. It is writing a
    // few bytes to shared memory.
    const uint32_t res = g_resolution.load(std::memory_order_relaxed);
    rex::ui::switch_saltynx::Beat(res >> 16, res & 0xFFFF);
  }
}

/*
 * 5 draws, 6 scissor area of the draws (pixels), 7 queue submissions,
 * 9 resolves, 10 resolve area, 11 render target transfer calls,
 * 12 render targets transferred, 13 transfer draws, 14 textures loaded,
 * 15 shared memory bytes uploaded, 16 pipelines created, 17 physical memory
 * chunks committed on touch, 18 chunks mapped into a view on touch,
 * 21 clipped audio samples, 22 audio buffers with a peak of 0.98 or more.
 */
void RexSwitchPerfAdd(unsigned id, u64 value) {
  if (id < kCounterCount) {
    CounterOf(id).fetch_add(value, std::memory_order_relaxed);
  }
}

/* max counter (23 = audio mix peak in ten-thousandths; the report resets it to 0). */
void RexSwitchPerfMax(unsigned id, u64 value) {
  if (id >= kCounterCount) {
    return;
  }
  std::atomic<u64>& max = g_counter_shards[0].c[id];  // blur-nx (2026-11-13): set 0's (CounterShard)
  u64 actual = max.load(std::memory_order_relaxed);
  while (value > actual && !max.compare_exchange_weak(actual, value, std::memory_order_relaxed)) {
  }
}

/*
 * Bits: 1 draws, 2 transfers, 4 resolves, 8 texture loads,
 * 16 presentation effect, 32 tiled dispatch.
 */
bool RexSwitchPerfSkip(unsigned bit) {
  return (g_skip_mask.load(std::memory_order_relaxed) & bit) != 0;
}

void RexSwitchPerfSetThreadName(u32 handle, const char* name) {
  if (!handle || !name) {
    return;
  }
  // blur-nx (2026-11-12, CPU batch 3): a named thread's priority from switch_thread_priorities (threading_switch.cpp).
  RexSwitchApplyNamedPriority(handle, name);
  if (RexSwitchAppThreadNamed) {
    RexSwitchAppThreadNamed(handle, name);
  }
  for (auto& s : g_slots) {
    if (s.handle.load() == handle) {
      char tmp[sizeof(s.name)]{};
      std::strncpy(tmp, name, sizeof(tmp) - 1);
      std::memcpy(s.name, tmp, sizeof(tmp));
      return;
    }
  }
}

}  // extern "C"
