/*
 * Docked clocks when Reverse-NX says docked.
 *
 * Reverse-NX only lies to the game. Nobody lies to the sysmodule that sets the clocks (sys-clk and its
 * forks, including Horizon OC's sys-clk-plus): to choose between the handheld and docked columns of the
 * profile it asks the hardware (`Board::GetProfile()` -> `apmExtGetPerformanceMode()`), so with the
 * console in hand it always takes the handheld column, whether the profile is the game's or the global
 * one.
 *
 * sys-clk has a command to learn about Reverse-NX (`SysClkIpcCmd_SetReverseNXRTMode`), but in Horizon OC
 * it is empty: `IpcService::SetReverseNXRTMode(mode) { return 0; }`, and the call to
 * `rnxSync->ToggleSync(...)` is commented out in its clock_manager. That is why nothing happens however
 * much the mode is changed.
 *
 * What does work in Horizon OC is the manual override, which is what its own overlay uses when the
 * sliders are moved, and which takes precedence over everything in its loop:
 *
 *     targetHz = overrideFreqs[module];                                       // 1st: what sys:clk is told
 *     if (!targetHz) targetHz = GetAutoClockHz(applicationId, ..., profile);  // 2nd: this game's profile
 *     if (!targetHz) targetHz = GetAutoClockHz(GLOBAL_PROFILE_ID, ..., ...);  // 3rd: the global one
 *
 * So here the sysmodule itself is asked for the numbers configured for the docked column (command 5,
 * GetProfiles, first the game's and otherwise the global profile's, the same way its loop does) and
 * they are sent with command 8 (SetOverride) while Reverse-NX says docked. On returning to handheld
 * they are released.
 *
 * No frequency is invented: if nothing is set in that column, nothing is touched.
 *
 * Careful: the override does not expire. It is released on returning to handheld, when the switch is
 * turned off and when the game exits cleanly (destructor), but if the game closes abnormally it stays
 * set until it is touched in the Horizon OC overlay or the console is restarted.
 *
 * The expensive lesson: `smGetService` for a service that is not registered does not return an error,
 * it leaves the thread waiting forever for someone to register it. That hung the profiler thread as
 * soon as docked mode was selected (Horizon OC does not register "sys:clk"), and with that thread the
 * Reverse-NX heartbeat stopped too (hence the mode never returned to Handheld) and, behind that sm
 * request, the audio. Now sm command 65100 (AtmosphereHasService) is asked first, which answers yes or
 * no and never blocks.
 *
 * References: Horizon-OC/sys-clk-plus (common/include/sysclk/ipc.h, sysmodule/src/clock_manager.cpp and
 * config.cpp); Atmosphere-NX/Atmosphere (sm_user_interface.hpp) for command 65100.
 */

#include "rex/ui/switch_sysclk.h"

#include "rex/ui/switch_clock_policy.h"

#if REX_PLATFORM_SWITCH

#include <switch.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

/* This object is compiled separately (rexglue_switch_startup) and has no fmt: warnings go to stderr. */

namespace rex::ui::switch_sysclk {
namespace {

constexpr unsigned kModules = 3;   // CPU, GPU, MEM
constexpr unsigned kProfiles = 5;  // handheld, +charging, +USB charging, +official charger, docked
constexpr unsigned kDockedProfile = 4;
constexpr unsigned kHandheldProfile = 0;

/*
 * Stock handheld clocks, used when nothing is set in that column. They are the factory ones, without a
 * drop of overclock: CPU the same in both modes (not touched), GPU 307.2 and memory 1331.2. With the
 * console in the dock the sysmodule takes the docked column and stays at 768/1600, so for Reverse-NX's
 * "Fake Handheld" to mean anything they have to be forced.
 */
constexpr uint32_t kHandheldOfSeriesHz[kModules] = {0u, 307200000u, 1331200000u};
constexpr uint64_t kGlobalProfile = 0xA111111111111111ull;  // sys-clk GLOBAL_PROFILE_ID

constexpr uint32_t kOrderProfiles = 5;   // SysClkIpcCmd_GetProfiles
constexpr uint32_t kOrderOverride = 8;   // SysClkIpcCmd_SetOverride

/* SysClkTitleProfileList: the configured MHz, per profile and module. */
struct ProfilesList {
  uint32_t mhz[kProfiles][kModules];
};

/* SysClkIpc_SetOverride_Args. */
struct ArgsOverride {
  uint32_t shader_module;
  uint32_t hz;
};

void Warning(const char* text) { std::fprintf(stderr, "%s\n", text); }
void WarningNum(const char* text, long long number) {
  std::fprintf(stderr, "%s 0x%llX (%lld)\n", text, (unsigned long long)number, number);
}

Service g_service{};
bool g_open = false;
int g_attempts = 0;
bool g_applied = false;             // we are forcing the clocks of a mode that is not the real one
bool g_applied_docked = false;   // and in which direction (true docked, false handheld)
bool g_set[kModules] = {false, false, false};  // which modules WE have changed
std::atomic<int> g_enabled{0};  // off by default: this raises the clocks, which must be requested explicitly

// aw-nx (2026-11-30): the keys' clocks and Performance mode (the header). g_mutex: the game menu (the UI thread) and
// the once-a-second thread both get here.
constexpr unsigned kPerformanceMhz[2] = {1785, 921};  // CPU, GPU (921.6 as the sysmodule's table has it)
std::mutex g_mutex;
bool g_configured = false;
char g_flag_path[512] = "";
unsigned g_key_mhz[2] = {0, 0};   // switch_overclock_cpu_mhz / _gpu_mhz
unsigned g_left_mhz[2] = {0, 0};  // what the flag file says a session before this one asked the tool for
unsigned g_now_mhz[2] = {0, 0};   // what this session holds of the tool: its override, as asked (0: nothing)
bool g_performance_wanted = false;
bool g_refused = false;           // the battery refused it last time: 35 % to give it again
u64 g_checked_tick = 0;
int g_test_battery = 0;           // a test's battery (Configure): 0 the console's; P from the start, -P after it
std::atomic<int> g_performance_state{kPerformanceOff};

// aw-nx (2026-12-01): who manages the clocks (rex/ui/switch_clock_policy.h has the rules and what was read of the
// tools). g_mutex for all of it; the status the UI reads is a copy under its own short lock.
clock_policy::Layout g_layout;      // the sysmodule's answers (Open)
char g_tool[24] = "";               // its name for the player
bool g_test_no_tool = false;        // a test's: the sysmodule is not looked for (the clocks this game sets itself)
u64 g_test_foreign_until = 0;       // a test's: the tick at which its stand-in for the player's own override goes
u64 g_sent_tick = 0;                // the last override sent: the tool's context shows it a look later
uint32_t g_held_hz[2] = {0, 0};     // the clocks this game set itself (no tool) and expects to read back
uint32_t g_before_hz[2] = {0, 0};   // what they read before it did
int g_manager = -1;                 // clock_policy::Manager at the last look (-1: not looked yet)
bool g_other_seen = false;          // Manager::kOther seen and not yet believed (a look a second later decides)
u64 g_other_tick = 0;               // when
bool g_readback_due = false;        // the clocks changed: read back a second later for the status
u64 g_changed_tick = 0;
std::mutex g_status_mutex;
ClockStatus g_status{};
std::atomic<unsigned> g_notice{0};

Result RequestProfiles(uint64_t tid, ProfilesList* output) {
  return serviceDispatchIn(&g_service, kOrderProfiles, tid,
                           .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                           .buffers = {{output, sizeof(*output)}});
}

/*
 * sys-clk command 0: GetApiVersion. It checks that on the other side there really is a
 * sysmodule with this interface and not something else with a similar name.
 */
Result RequestVersionApi(uint32_t* output) {
  return serviceDispatchOut(&g_service, 0, *output);
}

/*
 * sys-clk command 1: GetVersionString. Read-only. It identifies the exact fork and version, which
 * is the only way to know which commands its API really has without sending it anything blindly.
 */
Result RequestVersionText(char* output, size_t bytes) {
  return serviceDispatch(&g_service, 1,
                         .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                         .buffers = {{output, bytes}});
}

/*
 * aw-nx (2026-12-01): sys-clk commands 2 (GetCurrentContext) and 5 (GetProfiles), read-only, by the fork's layout
 * (rex/ui/switch_clock_policy.h: the fields' places per fork and API version, checked against the forks' own headers
 * by sdk/tests/switch_clock_policy_test.cpp). sys-clk answers both as raw data; Horizon OC into a buffer, and refuses
 * one smaller than its structure (which is why no raw size was ever accepted on the owner's console). Nothing checks
 * a raw answer's size on the way, so ParseContext looks at what the bytes say before anything is believed.
 */
uint8_t g_answer[0x1000];  // a sysmodule's answer; g_mutex held

bool ReadToolContext(clock_policy::ToolView* view) {
  std::memset(g_answer, 0, sizeof(g_answer));
  size_t bytes = g_layout.context_bytes;
  Result rc;
  if (g_layout.in_buffers) {
    rc = serviceDispatch(&g_service, 2, .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                         .buffers = {{g_answer, bytes}});
  } else {
    struct Raw {
      uint8_t b[88];  // sys-clk 2.x's SysClkContext
    } raw{};
    if (bytes != sizeof(raw)) {
      return false;
    }
    rc = serviceDispatchOut(&g_service, 2, raw);
    std::memcpy(g_answer, raw.b, sizeof(raw));
  }
  return R_SUCCEEDED(rc) && clock_policy::ParseContext(g_layout, g_answer, bytes, view);
}

bool ReadToolProfile(uint64_t tid, bool* sets_clocks) {
  const size_t bytes = clock_policy::ProfileListBytes(g_layout);
  std::memset(g_answer, 0, bytes);
  Result rc;
  if (g_layout.in_buffers) {
    rc = serviceDispatchIn(&g_service, kOrderProfiles, tid,
                           .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                           .buffers = {{g_answer, bytes}});
  } else {
    ProfilesList raw{};
    if (bytes != sizeof(raw)) {
      return false;
    }
    rc = serviceDispatchInOut(&g_service, kOrderProfiles, tid, raw);
    std::memcpy(g_answer, &raw, sizeof(raw));
  }
  if (R_FAILED(rc)) {
    return false;
  }
  *sets_clocks = clock_policy::ProfileSetsClocks(g_layout, g_answer, bytes);
  return true;
}

// The tool's own state: its context, and whether its profile for the title it sees (or the global one) sets clocks.
// Not valid when the layout is not known or an answer does not come: the clocks read back are what is left to go by.
bool ReadTool(clock_policy::ToolView* view) {
  *view = clock_policy::ToolView{};
  if (!g_layout.known || !ReadToolContext(view)) {
    *view = clock_policy::ToolView{};
    return false;
  }
  uint64_t tid = view->application;
  if (!tid) {
    svcGetInfo(&tid, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
  }
  bool title = false, global = false;
  if (!ReadToolProfile(tid, &title) || !ReadToolProfile(clock_policy::kGlobalProfileId, &global)) {
    *view = clock_policy::ToolView{};
    return false;
  }
  view->profile_set = title || global;
  return true;
}

/*
 * The clocks themselves, for when no tool is on the console: clkrst (8.0.0+; pcv before), as sys-clk's Board::SetHz
 * and Board::GetHz and RetroArch's libnx_apply_overclock use them. The two sessions stay open (switch_perf.cpp keeps
 * its own the same way).
 */
int g_clocks_open = 0;  // 0 not tried, 1 clkrst, 2 pcv, -1 neither
ClkrstSession g_clock_sessions[2];

bool OpenClocks() {
  if (g_clocks_open == 0) {
    g_clocks_open = -1;
    if (hosversionAtLeast(8, 0, 0)) {
      if (R_SUCCEEDED(clkrstInitialize())) {
        if (R_SUCCEEDED(clkrstOpenSession(&g_clock_sessions[0], PcvModuleId_CpuBus, 3))) {
          if (R_SUCCEEDED(clkrstOpenSession(&g_clock_sessions[1], PcvModuleId_GPU, 3))) {
            g_clocks_open = 1;
          } else {
            clkrstCloseSession(&g_clock_sessions[0]);
          }
        }
        if (g_clocks_open != 1) {
          clkrstExit();
        }
      }
    } else if (R_SUCCEEDED(pcvInitialize())) {
      g_clocks_open = 2;
    }
    if (g_clocks_open < 0) {
      Warning("[clocks] the console's clocks cannot be read (clkrst / pcv not given to this program)");
    }
  }
  return g_clocks_open > 0;
}

// CPU and GPU now, in Hz; 0 where not read (an emulator answers 0 too).
void ReadReal(uint32_t hz[2]) {
  hz[0] = hz[1] = 0;
  if (!OpenClocks()) {
    return;
  }
  for (unsigned m = 0; m < 2; ++m) {
    u32 value = 0;
    const Result rc = g_clocks_open == 1 ? clkrstGetClockRate(&g_clock_sessions[m], &value)
                                         : pcvGetClockRate(m ? PcvModule_GPU : PcvModule_CpuBus, &value);
    hz[m] = R_SUCCEEDED(rc) ? value : 0;
  }
}

bool SetClock(unsigned m, uint32_t hz) {
  if (!OpenClocks()) {
    return false;
  }
  const Result rc = g_clocks_open == 1 ? clkrstSetClockRate(&g_clock_sessions[m], hz)
                                       : pcvSetClockRate(m ? PcvModule_GPU : PcvModule_CpuBus, hz);
  std::fprintf(stderr, "[clocks] %s set to %.1f MHz by this game: result 0x%X\n", m ? "GPU" : "CPU", double(hz) / 1e6,
               (unsigned)rc);
  return R_SUCCEEDED(rc);
}

// The console's own clocks for its performance configuration now, and whether it is docked.
void ReadStock(uint32_t hz[2], bool* docked) {
  hz[0] = hz[1] = 0;
  *docked = false;
  ApmPerformanceMode mode = ApmPerformanceMode_Invalid;
  if (R_FAILED(apmGetPerformanceMode(&mode))) {
    return;
  }
  *docked = mode == ApmPerformanceMode_Boost;
  u32 configuration = 0;
  if (R_SUCCEEDED(apmGetPerformanceConfiguration(mode, &configuration))) {
    clock_policy::StockHz(configuration, hz);
  }
}

// The newer chip (Mariko: sys-clk lets its GPU go to 614 MHz on battery). Not told: the older one's lower limit.
bool IsMariko() {
  static int mariko = -1;
  if (mariko < 0) {
    mariko = 0;
    if (R_SUCCEEDED(splInitialize())) {
      u64 type = 0;  // 0 Icosa, 1 Copper (Erista); 2 Hoag, 3 Iowa, 4 Calcio, 5 Aula (Mariko)
      if (R_SUCCEEDED(splGetConfig(SplConfigItem_HardwareType, &type)) && type >= 2 && type <= 5) {
        mariko = 1;
      }
      splExit();
    }
  }
  return mariko == 1;
}

Result PutOverride(uint32_t shader_module, uint32_t hz) {
  const ArgsOverride args{shader_module, hz};
  return serviceDispatchIn(&g_service, kOrderOverride, args);
}

/*
 * Is that service registered? sm command 65100 (AtmosphereHasService). It answers yes or no; it never
 * waits. Without this, requesting a service that does not exist hangs the thread forever. On 12.0.0+
 * sm speaks TIPC, and CMIF on earlier versions.
 */
bool HasService(const char* name) {
  const SmServiceName encoded = smEncodeName(name);
  bool has = false;
  if (hosversionAtLeast(12, 0, 0)) {
    TipcService* sm = smGetServiceSessionTipc();
    if (!sm || R_FAILED(tipcDispatchInOut(sm, 65100, encoded, has))) {
      return false;
    }
  } else {
    Service* sm = smGetServiceSession();
    if (!sm || R_FAILED(serviceDispatchInOut(sm, 65100, encoded, has))) {
      return false;
    }
  }
  return has;
}

bool Open() {
  if (g_open) {
    return true;
  }
  if (g_attempts >= 5) {
    return false;  // not installed; do not keep insisting forever
  }
  ++g_attempts;
  /*
   * Not only "sys:clk".
   *
   * Horizon OC 2.4.2 does not register that name, and giving up there with a warning meant the clocks
   * never followed Reverse-NX on such a console. sys-clk-plus does use "sys:clk" with the same
   * commands (5 GetProfiles, 8 SetOverride), so the interface is the usual one; what changes between
   * forks is the name. The known ones are tried and the log says which exist, which is the only way to
   * find out the name on a console that is not at hand.
   *
   * HasService answers yes or no and never waits, so asking about several is free.
   */
  static const char* const kNames[] = {"sys:clk",  "hoc:clk", "hocclk",
                                         "sysclk",   "clk:sys", "sys:oc"};
  const char* chosen = nullptr;
  char found[160];
  found[0] = '\0';
  for (const char* name : kNames) {
    if (!HasService(name)) {
      continue;
    }
    if (found[0]) {
      std::strncat(found, ", ", sizeof(found) - std::strlen(found) - 1);
    }
    std::strncat(found, name, sizeof(found) - std::strlen(found) - 1);
    if (!chosen) {
      chosen = name;
    }
  }
  if (!chosen) {
    if (g_attempts == 1) {
      Warning("[clocks] no known clock sysmodule found (tried: sys:clk, hoc:clk, "
            "hocclk, sysclk, clk:sys, sys:oc): there is nobody to ask");
    }
    g_attempts = 5;  // do not ask again
    return false;
  }
  const Result rc = smGetService(&g_service, chosen);
  if (R_FAILED(rc)) {
    if (g_attempts == 1) {
      std::fprintf(stderr, "[clocks] '%s' exists but could not be opened. Error 0x%X\n", chosen,
                   (unsigned)rc);
    }
    return false;
  }
  // Make sure it really speaks our interface before sending it clock commands.
  uint32_t version = 0;
  if (R_FAILED(RequestVersionApi(&version))) {
    std::fprintf(stderr,
                 "[clocks] '%s' opened but does not answer GetApiVersion: it is not the sys-clk "
                 "interface, nothing is touched (services found: %s)\n",
                 chosen, found);
    serviceClose(&g_service);
    g_attempts = 5;
    return false;
  }
  char version_text[64];
  std::memset(version_text, 0, sizeof(version_text));
  if (R_SUCCEEDED(RequestVersionText(version_text, sizeof(version_text)))) {
    version_text[sizeof(version_text) - 1] = 0;
    char line[160];
    std::snprintf(line, sizeof(line), "[clocks] sysmodule version: %s", version_text);
    Warning(line);
  } else {
    Warning("[clocks] the sysmodule does not answer GetVersionString (command 1)");
  }
  g_layout = clock_policy::LayoutFor(chosen, version);
  std::snprintf(g_tool, sizeof(g_tool), "%s", g_layout.tool);
  std::fprintf(stderr, "[clocks] sysmodule '%s' (%s), API %u, its context and profiles %s (services found: %s)\n",
               chosen, g_tool, (unsigned)version,
               g_layout.known ? "readable" : "not known for this version: judged by the clocks read back", found);
  g_open = true;
  Warning("[clocks] ready: the clocks can follow Reverse-NX");
  return true;
}

/*
 * The MHz of the docked column: first this game's and, if there are none, the global profile's. It is
 * the same order the sysmodule follows.
 */
void ReadProfile(unsigned profile, uint32_t output[kModules]) {
  std::memset(output, 0, sizeof(uint32_t) * kModules);

  uint64_t tid = 0;
  svcGetInfo(&tid, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);

  ProfilesList list{};
  if (tid && R_SUCCEEDED(RequestProfiles(tid, &list))) {
    for (unsigned m = 0; m < kModules; ++m) {
      output[m] = list.mhz[profile][m];
    }
  }
  bool missing = false;
  for (unsigned m = 0; m < kModules; ++m) {
    if (!output[m]) {
      missing = true;
    }
  }
  if (!missing) {
    return;
  }
  ProfilesList global{};
  if (R_SUCCEEDED(RequestProfiles(kGlobalProfile, &global))) {
    for (unsigned m = 0; m < kModules; ++m) {
      if (!output[m]) {
        output[m] = global.mhz[profile][m];
      }
    }
  }
}

void Apply(bool a_docked) {
  // The state is marked whatever happens: if nothing is configured, there is no need to retry every
  // second or to repeat the warning.
  g_applied = true;
  uint32_t mhz[kModules] = {0, 0, 0};
  ReadProfile(a_docked ? kDockedProfile : kHandheldProfile, mhz);
  uint32_t hz[kModules] = {0, 0, 0};
  for (unsigned m = 0; m < kModules; ++m) {
    hz[m] = mhz[m] * 1000000u;
  }
  if (!a_docked) {
    // Going down to handheld has to do something: if that column is empty the stock clocks are used,
    // which is what "Fake Handheld" is expected to mean.
    for (unsigned m = 0; m < kModules; ++m) {
      if (!hz[m]) {
        hz[m] = kHandheldOfSeriesHz[m];
      }
    }
  }
  if (!hz[0] && !hz[1] && !hz[2]) {
    Warning("[clocks] nothing is set in that column: nothing is touched");
    return;
  }
  for (unsigned m = 0; m < kModules; ++m) {
    if (hz[m] && R_SUCCEEDED(PutOverride(m, hz[m]))) {
      g_set[m] = true;
    }
  }
  std::fprintf(stderr,
               "[clocks] %s by Reverse-NX: CPU %u kHz, GPU %u kHz, memory %u kHz (0 = as it was)\n",
               a_docked ? "docked" : "handheld", hz[0] / 1000u, hz[1] / 1000u, hz[2] / 1000u);
}

void Drop() {
  g_applied = false;
  bool any = false;
  for (unsigned m = 0; m < kModules; ++m) {
    // Only what we set is released: a clock forced by hand from the overlay is not cleared.
    if (g_set[m]) {
      PutOverride(m, 0);
      g_set[m] = false;
      if (m < 2) {
        g_now_mhz[m] = 0;  // the keys' or Performance mode's: asked for again at the next Poll if still wanted
      }
      any = true;
    }
  }
  if (any) {
    Warning("[clocks] released: the sysmodule sets them back");
  }
}

// A clock this game set itself goes back to the console's own, while it still reads as this game's.
void PutBack(unsigned m, const clock_policy::Facts& f) {
  const uint32_t back = f.stock_hz[m] ? f.stock_hz[m] : g_before_hz[m];
  if (back && clock_policy::SameHz(f.real_hz[m], g_held_hz[m]) && !clock_policy::SameHz(f.real_hz[m], back)) {
    SetClock(m, back);
  }
  g_held_hz[m] = 0;
}

/* In case the game exits cleanly: never leave the docked clocks set in handheld mode, nor an overclock. */
__attribute__((destructor)) void OnExit() {
  if (g_held_hz[0] || g_held_hz[1]) {
    clock_policy::Facts f;
    bool docked = false;
    ReadStock(f.stock_hz, &docked);
    ReadReal(f.real_hz);
    PutBack(0, f);
    PutBack(1, f);
    if (g_flag_path[0]) {
      std::remove(g_flag_path);
    }
  }
  if (g_open) {
    if (g_test_foreign_until) {
      PutOverride(0, 0);
    }
    Drop();
    if (g_flag_path[0]) {
      std::remove(g_flag_path);  // nothing is left set
    }
  }
}

}  // namespace

namespace {

// What is set and would outlive a game closed from HOME: the tool's override ("cpu gpu", MHz as asked) or the clocks
// this game set itself ("cpu gpu d", kHz). The next start reads it (Configure).
void WriteFlag() {
  if (!g_flag_path[0]) {
    return;
  }
  const bool direct = g_held_hz[0] || g_held_hz[1];
  if (!direct && !g_now_mhz[0] && !g_now_mhz[1]) {
    std::remove(g_flag_path);
    return;
  }
  if (FILE* f = std::fopen(g_flag_path, "w")) {
    if (direct) {
      std::fprintf(f, "%u %u d\n", unsigned(g_held_hz[0] / 1000u), unsigned(g_held_hz[1] / 1000u));
    } else {
      std::fprintf(f, "%u %u\n", g_now_mhz[0], g_now_mhz[1]);
    }
    std::fclose(f);
  }
}

// One look at everything the decision needs; g_mutex held.
struct Look {
  clock_policy::Facts facts;
  clock_policy::Power power = clock_policy::Power::kBattery;
  u32 percent = 100;
  int charger = 0;
  bool battery_known = false, full_charger = false;
};

void Gather(bool first, bool any, Look* look) {
  clock_policy::Facts& f = look->facts;
  f = clock_policy::Facts{};
  f.tool_present = !g_test_no_tool && Open();
  if (f.tool_present) {
    ReadTool(&f.tool);
  }
  for (unsigned m = 0; m < 2; ++m) {
    if (first && g_left_mhz[m] && f.tool.valid) {
      // What a session before this one left: gone when the tool shows no override (it was restarted since); a flag
      // that does not say how much (1) takes what is there as this game's.
      if (!f.tool.override_hz[m]) {
        g_left_mhz[m] = 0;
      } else if (g_left_mhz[m] == 1) {
        g_left_mhz[m] = f.tool.override_hz[m] / 1000000u;
      }
    }
    f.ours_hz[m] = (g_now_mhz[m] ? g_now_mhz[m] : first ? g_left_mhz[m] : 0) * 1000000u;
    f.held_hz[m] = g_held_hz[m];
  }
  f.ours_settled = !g_sent_tick || armGetSystemTick() - g_sent_tick >= armGetSystemTickFreq();
  bool docked = false;
  ReadStock(f.stock_hz, &docked);
  // The clocks are read where they decide something: no tool whose own state says it all, and something to judge.
  if (g_held_hz[0] || g_held_hz[1] || (!f.tool.valid && (any || f.tool_present))) {
    ReadReal(f.real_hz);
  }
  PsmChargerType charger = PsmChargerType_Unconnected;
  static const bool psm = R_SUCCEEDED(psmInitialize());
  look->percent = 100;
  look->battery_known =
      psm && R_SUCCEEDED(psmGetBatteryChargePercentage(&look->percent)) && R_SUCCEEDED(psmGetChargerType(&charger));
  if (g_test_battery > 0 || (g_test_battery < 0 && !first)) {
    look->percent = u32(g_test_battery > 0 ? g_test_battery : -g_test_battery);
    charger = PsmChargerType_Unconnected;
    look->battery_known = true;
    static bool said = false;
    if (!said) {
      said = true;
      std::fprintf(stderr,
                   "[clocks] TEST: the battery taken as %u %% with no charger (switch_overclock_test_battery)\n",
                   (unsigned)look->percent);
    }
  }
  look->charger = int(charger);
  look->full_charger = charger == PsmChargerType_EnoughPower;
  look->power = docked ? clock_policy::Power::kDocked
                : look->full_charger ? clock_policy::Power::kFullCharger
                : charger == PsmChargerType_LowPower ? clock_policy::Power::kLowCharger
                                                     : clock_policy::Power::kBattery;
}

const char* StateText(int state) {
  return state == kPerformanceOn ? "on (MSAA off)"
         : state == kPerformanceRefusedBattery ? "refused (the battery): stock clocks, the MSAA setting kept"
         : state == kPerformanceRefusedUnavailable ? "refused (the console did not take the clocks): stock clocks"
         : state == kPerformanceManaged ? "left to the tool that manages the clocks: nothing asked, the MSAA setting kept"
                                        : "off";
}

// The clocks wanted now against the ones held; g_mutex held. `first`: the start (every wanted clock is asked for
// whatever the flag says, and what a session before left that is not wanted is released).
void UpdateLocked(bool first) {
  using clock_policy::Manager;
  const u64 now = armGetSystemTick();
  g_checked_tick = now;
  const bool any = g_performance_wanted || g_key_mhz[0] || g_key_mhz[1];
  Look look;
  Gather(first, any, &look);
  // 2026-12-01: who manages the clocks comes before anything is asked or set. "Other" (clocks above the console's own
  // that nothing explains) is believed when a look a second later says the same (Poll's; at the start, a wait): the
  // clocks of a configuration Horizon is still leaving read like that for up to a second.
  Manager manager = clock_policy::WhoManages(look.facts);
  if (manager == Manager::kOther && g_manager != int(Manager::kOther)) {
    if (first) {
      svcSleepThread(1'200'000'000ull);
      Gather(first, any, &look);
      manager = clock_policy::WhoManages(look.facts);
    } else if (!g_other_seen) {
      g_other_seen = true;
      g_other_tick = now;
      return;
    } else if (now - g_other_tick < armGetSystemTickFreq() * 9 / 10) {
      return;
    }
  }
  g_other_seen = false;
  const clock_policy::Facts& f = look.facts;
  const bool via_tool = clock_policy::ToolTakesRequests(f);
  const char* const manager_name = manager == Manager::kNobody ? "" : f.tool_present ? g_tool : "another tool";
  if (int(manager) != g_manager) {
    if (manager == Manager::kNobody) {
      std::fprintf(stderr, "[clocks] nobody else manages the clocks: %s\n",
                   via_tool ? "the sysmodule is the one asked"
                   : f.tool_present ? "the sysmodule is switched off, this game sets them itself"
                                    : "no clock sysmodule, this game sets them itself");
    } else {
      std::fprintf(stderr, "[clocks] managed by %s (%s): nothing is asked or set\n", manager_name,
                   manager == Manager::kToolProfile ? "its profile for this game, or its global one, sets clocks"
                   : manager == Manager::kToolOverride ? "its manual override is set there, and is not this game's"
                                                       : "the clocks read back are above the console's own");
    }
    g_manager = int(manager);
  }
  // The battery (2026-11-30: the console went off seconds after an overclock was asked for, on a hub that charged it
  // at about 2.5 W for 90 minutes; taken for a flat battery). Below 30 % without a charger that gives enough power no
  // overclock is asked for or set: stock clocks, and the line says why.
  const bool low =
      any && look.battery_known && clock_policy::BatteryRefuses(look.percent, look.full_charger, g_refused);
  if (first || low != g_refused) {
    std::fprintf(stderr, "[clocks] battery %u %%, charger %d (0 none, 1 enough power, 2 low power, 3 not supported)%s\n",
                 (unsigned)look.percent, look.charger, look.battery_known ? "" : " [not read]");
  }
  unsigned ask_mhz[2] = {0, 0};  // of the tool
  uint32_t set_hz[2] = {0, 0};   // by this game
  int state = kPerformanceOff;
  if (manager != Manager::kNobody) {
    if (g_performance_wanted) {
      state = kPerformanceManaged;
    }
  } else if (any && low) {
    if (!g_refused) {
      Warning("[clocks] no overclock: the battery is under 30 % and no charger gives enough power");
    }
    if (g_performance_wanted) {
      state = kPerformanceRefusedBattery;
    }
  } else if (g_performance_wanted) {
    state = kPerformanceOn;
    for (unsigned m = 0; m < 2; ++m) {
      if (via_tool) {
        ask_mhz[m] = kPerformanceMhz[m];
      } else {
        set_hz[m] = clock_policy::DirectTargetHz(m, look.power, IsMariko());
      }
    }
  } else if (via_tool) {
    ask_mhz[0] = g_key_mhz[0];
    ask_mhz[1] = g_key_mhz[1];
  } else if (first && any) {
    Warning("[clocks] switch_overclock_cpu_mhz / _gpu_mhz are asked of a clock sysmodule, and none takes requests");
  }
  g_refused = any && low;
  bool changed = false;
  // The tool's override: asked for, or given back.
  for (unsigned m = 0; m < 2; ++m) {
    const char* const name = m ? "GPU" : "CPU";
    const unsigned held = g_now_mhz[m] ? g_now_mhz[m] : first ? g_left_mhz[m] : 0;
    if (ask_mhz[m]) {
      if (!first && g_now_mhz[m] == ask_mhz[m]) {
        continue;
      }
      const Result rc = PutOverride(m, ask_mhz[m] * 1000000u);
      if (R_SUCCEEDED(rc)) {
        g_set[m] = true;  // released by Drop when the game exits cleanly
        g_now_mhz[m] = ask_mhz[m];
        g_sent_tick = now;
        changed = true;
      }
      std::fprintf(stderr, "[clocks] asked the sysmodule for %s %u MHz: result 0x%X\n", name, ask_mhz[m], (unsigned)rc);
    } else if (held) {
      // A clock on its own (2026-11-30: a key left at 0 kept the clock of the session before; both were released only
      // when both keys were 0). Released while it is still this game's (2026-12-01): an override the player has set or
      // changed in the tool since is the player's and stays.
      const bool ours =
          !f.tool.valid || !f.ours_settled || clock_policy::SameHz(f.tool.override_hz[m], held * 1000000u);
      if (g_open && ours) {
        const Result rc = PutOverride(m, 0);
        std::fprintf(stderr, "[clocks] %s released (%s): result 0x%X\n", name,
                     g_now_mhz[m] ? "held by this session" : "left set by a session before this one", (unsigned)rc);
      } else {
        std::fprintf(stderr, "[clocks] %s: the override there is not this game's any more: left as it is\n", name);
      }
      g_set[m] = false;
      g_now_mhz[m] = 0;
      changed = true;
    }
  }
  // The clocks this game sets itself (no tool): set, set again after Horizon put its own back (dock, undock, sleep) or
  // the power source changed the limit, or put back.
  bool unavailable = false;
  for (unsigned m = 0; m < 2; ++m) {
    if (set_hz[m]) {
      if (!f.real_hz[m]) {
        unavailable = true;  // clocks that cannot be read back are not set blind
        continue;
      }
      if (!g_held_hz[m]) {
        g_before_hz[m] = f.real_hz[m];
      }
      if (!clock_policy::SameHz(f.real_hz[m], set_hz[m])) {
        if (!SetClock(m, set_hz[m])) {
          unavailable = true;
          continue;
        }
        changed = true;
      }
      if (g_held_hz[m] != set_hz[m]) {
        g_held_hz[m] = set_hz[m];
        changed = true;
      }
    } else if (g_held_hz[m]) {
      PutBack(m, f);
      changed = true;
    }
  }
  if (unavailable) {
    for (unsigned m = 0; m < 2; ++m) {
      if (g_held_hz[m]) {
        PutBack(m, f);
      }
    }
    state = kPerformanceRefusedUnavailable;
  }
  if (first) {
    g_left_mhz[0] = g_left_mhz[1] = 0;
  }
  if (changed || first) {
    WriteFlag();
  }
  if (changed) {
    g_changed_tick = now;
    g_readback_due = true;
  }
  const int before = g_performance_state.load(std::memory_order_relaxed);
  if (state != before) {
    std::fprintf(stderr, "[clocks] Performance mode: %s\n", StateText(state));
    g_performance_state.store(state, std::memory_order_relaxed);
  }
  {
    std::lock_guard<std::mutex> status(g_status_mutex);
    g_status.state = state;
    g_status.managed = manager != Manager::kNobody;
    std::snprintf(g_status.manager, sizeof(g_status.manager), "%s", manager_name);
    std::snprintf(g_status.tool, sizeof(g_status.tool), "%s", f.tool_present ? g_tool : "");
    g_status.via_tool = via_tool;
    for (unsigned m = 0; m < 2; ++m) {
      g_status.asked_mhz[m] = g_now_mhz[m] ? g_now_mhz[m] : g_held_hz[m] / 1000000u;  // whole MHz, as the tools show
      if (changed) {
        g_status.real_mhz[m] = 0;
      }
    }
  }
  if (first || state != before) {
    g_notice.fetch_add(1, std::memory_order_relaxed);
  }
}

}  // namespace

void FollowMode(bool effective_docked, bool docked_real) {
  // Both directions. Faking docked mode with the console in hand is not enough: the opposite case
  // (console in the dock and Reverse-NX on "Fake Handheld") left everything untouched and the
  // sysmodule kept the docked column, that is, GPU 768 MHz and memory 1600. It acts whenever the
  // effective mode and the real one differ.
  std::lock_guard<std::mutex> lock(g_mutex);
  const bool want =
      g_enabled.load(std::memory_order_relaxed) != 0 && effective_docked != docked_real;
  if (want == g_applied && (!want || effective_docked == g_applied_docked)) {
    return;
  }
  if (!Open()) {
    return;
  }
  if (want) {
    if (g_applied && effective_docked != g_applied_docked) {
      Drop();  // direction change: remove the old one, then apply the new one
    }
    g_applied_docked = effective_docked;
    Apply(effective_docked);
  } else {
    Drop();
  }
}

void Enable(bool enabled) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_enabled.store(enabled ? 1 : 0, std::memory_order_relaxed);
  if (!enabled && g_applied) {
    Drop();
  }
}

// aw-nx (2026-11-30, the owner's overclock profiles and Performance mode): see the header.
void Configure(const char* flag_path, unsigned cpu_key_mhz, unsigned gpu_key_mhz, bool performance_mode,
               int test_battery, bool test_no_sysmodule, int test_foreign_seconds) {
  std::lock_guard<std::mutex> lock(g_mutex);
  std::snprintf(g_flag_path, sizeof(g_flag_path), "%s", flag_path ? flag_path : "");
  if (FILE* f = g_flag_path[0] ? std::fopen(g_flag_path, "r") : nullptr) {
    unsigned cpu = 0, gpu = 0;
    char kind = 0;
    const int read = std::fscanf(f, "%u %u %c", &cpu, &gpu, &kind);
    if (read == 3 && kind == 'd') {  // the clocks a session before this one set itself, kHz
      g_held_hz[0] = cpu * 1000u;
      g_held_hz[1] = gpu * 1000u;
    } else if (read >= 2) {
      g_left_mhz[0] = cpu;
      g_left_mhz[1] = gpu;
    } else {
      g_left_mhz[0] = g_left_mhz[1] = 1;  // a flag that does not say which: both
    }
    std::fclose(f);
  }
  g_key_mhz[0] = cpu_key_mhz;
  g_key_mhz[1] = gpu_key_mhz;
  g_performance_wanted = performance_mode;
  g_test_battery = test_battery;
  g_test_no_tool = test_no_sysmodule;
  if (g_test_no_tool) {
    Warning("[clocks] TEST: the clock sysmodule is not looked for (switch_overclock_test_no_sysmodule)");
  }
  if (test_foreign_seconds > 0 && Open()) {
    // A test's stand-in for an override the player set in the tool's overlay: the CPU at its stock clock (so nothing
    // runs faster for it, and nothing is wrong if it were ever left), not counted as this game's. The tool's context
    // shows it at its next look, hence the wait.
    const Result rc = PutOverride(0, 1020000000u);
    g_test_foreign_until = armGetSystemTick() + u64(test_foreign_seconds) * armGetSystemTickFreq();
    std::fprintf(stderr,
                 "[clocks] TEST: a CPU override of 1020 MHz sent as if set in the tool's overlay, for %d s "
                 "(switch_overclock_test_foreign_seconds): result 0x%X\n",
                 test_foreign_seconds, (unsigned)rc);
    svcSleepThread(1'000'000'000ull);
  }
  g_configured = true;
  UpdateLocked(true);
}

void SetPerformanceMode(bool on) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_configured) {
    return;
  }
  if (on != g_performance_wanted) {
    g_performance_wanted = on;
    UpdateLocked(false);
  }
  if (!g_other_seen) {  // the player asked: the line shows again whatever the answer (a look pending: Poll's)
    g_notice.fetch_add(1, std::memory_order_relaxed);
  }
}

void Refresh() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_configured) {
    UpdateLocked(false);
  }
}

int GetPerformanceState() { return g_performance_state.load(std::memory_order_relaxed); }

unsigned NoticeSerial() { return g_notice.load(std::memory_order_relaxed); }

void GetStatus(ClockStatus* out) {
  std::lock_guard<std::mutex> status(g_status_mutex);
  *out = g_status;
}

void Poll() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_configured) {
    return;
  }
  const u64 now = armGetSystemTick(), second = armGetSystemTickFreq();
  if (g_test_foreign_until && now >= g_test_foreign_until) {
    g_test_foreign_until = 0;
    const Result rc = PutOverride(0, 0);
    std::fprintf(stderr, "[clocks] TEST: the stand-in override cleared, as if reset in the tool's overlay: result 0x%X\n",
                 (unsigned)rc);
    g_checked_tick = now - 58 * second;  // the next look in two seconds, not in a minute
  }
  if (g_readback_due && now - g_changed_tick >= second) {
    g_readback_due = false;
    uint32_t hz[2];
    ReadReal(hz);
    std::fprintf(stderr, "[clocks] read back: CPU %.1f MHz, GPU %.1f MHz\n", double(hz[0]) / 1e6, double(hz[1]) / 1e6);
    std::lock_guard<std::mutex> status(g_status_mutex);
    g_status.real_mhz[0] = hz[0] / 1000000u;  // 921.6 reads 921, as the tools' tables name it
    g_status.real_mhz[1] = hz[1] / 1000000u;
  }
  // Every second while this game holds clocks itself (Horizon puts its own back when docked or undocked, and the
  // power source moves the GPU's limit) or a look is pending; every 60 s while an overclock is wanted (the battery,
  // and whether the player has given the tool a profile or moved its override since). Stock: nothing is read.
  const bool watch = g_held_hz[0] || g_held_hz[1] || g_other_seen;
  if (!watch && !(g_performance_wanted || g_key_mhz[0] || g_key_mhz[1])) {
    return;
  }
  if (now - g_checked_tick >= (watch ? second * 9 / 10 : 60 * second)) {  // 0.9: this is called once a second
    UpdateLocked(false);
  }
}

}  // namespace rex::ui::switch_sysclk

extern "C" void RexSwitchClocksReverseEnable(int enabled) {
  rex::ui::switch_sysclk::Enable(enabled != 0);
}

extern "C" void RexSwitchClocksConfigure(const char* flag_path, unsigned cpu_key_mhz, unsigned gpu_key_mhz,
                                         int performance_mode, int test_battery, int test_no_sysmodule,
                                         int test_foreign_seconds) {
  rex::ui::switch_sysclk::Configure(flag_path, cpu_key_mhz, gpu_key_mhz, performance_mode != 0, test_battery,
                                    test_no_sysmodule != 0, test_foreign_seconds);
}

extern "C" int RexSwitchPerformanceState(void) { return rex::ui::switch_sysclk::GetPerformanceState(); }

#endif  // REX_PLATFORM_SWITCH
