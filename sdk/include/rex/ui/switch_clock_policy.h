// aw-nx (2026-12-01, the owner: Performance mode must not fight a clock tool the player already uses): who sets the
// console's clocks, decided from what was read; no console call in here, so the PC tests it
// (sdk/tests/switch_clock_policy_test.cpp). sdk/src/ui/switch_sysclk.cpp reads the facts and acts on the answer.
//
// What the tools do (read 2026-12-01):
//   - sys-clk (github.com/retronx-team/sys-clk, service "sys:clk") and its forks (Horizon OC: "hoc:clk") look every
//     300 ms and, for each of CPU, GPU and memory, set: their manual override if one is set, else this title's profile,
//     else (the forks) the global profile; with none of those they set nothing. A clock somebody else changed is set
//     back at the next look while they have a target (sysmodule/src/clock_manager.cpp, Tick and RefreshContext). So
//     clocks set behind such a tool's back last 300 ms: a game either asks the tool or leaves the clocks alone.
//   - Their profiles are the player's own choice per title (config.ini, the overlay), and the override is what their
//     overlay's sliders send. A profile or an override that is not ours means the player manages this game's clocks
//     there: nothing is asked and nothing is set.
//   - Without a tool, homebrew sets clocks itself with clkrst (pcv before 8.0.0), as sys-clk's Board::SetHz and
//     RetroArch's libnx_apply_overclock do; Horizon puts its own clocks back when the performance mode changes, so the
//     clocks are looked at again (RetroArch: on AppletHookType_OnPerformanceMode).
//   - sys-clk caps the GPU by power source "to protect the battery from excessive strain" (its README, Capping): the
//     clocks this game sets itself take the same caps (DirectTargetHz).
#ifndef REX_UI_SWITCH_CLOCK_POLICY_H_
#define REX_UI_SWITCH_CLOCK_POLICY_H_

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace rex::ui::clock_policy {

constexpr unsigned kCpu = 0, kGpu = 1;
constexpr unsigned kProfileColumns = 5;  // handheld, charging, USB charger, official charger, docked (every fork)
constexpr uint64_t kGlobalProfileId = 0xA111111111111111ull;  // the forks' global profile (GLOBAL_PROFILE_ID)

// ---- A clock sysmodule's answers, per fork -------------------------------------------------------------------------

// Where the fields of GetCurrentContext (command 2) and GetProfiles (command 5) are for one fork at one API version
// (GetApiVersion, command 0). Not known: the tool is still asked for clocks (SetOverride, command 8, is the same in
// every fork), and who manages is judged from the clocks read back alone.
struct Layout {
  bool known = false;
  const char* tool = "";         // the name shown to the player
  bool in_buffers = false;       // both answers come in a buffer (Horizon OC); as raw data otherwise (sys-clk)
  uint32_t context_bytes = 0;    // raw data: the answer's exact size; a buffer: any size at least the fork's
  int32_t enabled_at = -1;       // the tool's own switch (u8); -1: the fork has none in its context
  uint32_t application_at = 0;   // u64: the title the tool sees
  uint32_t profile_at = 0;       // u32: its column now (0 to 4)
  uint32_t override_at = 0;      // u32[modules]: the manual override, Hz
  uint32_t modules = 0;          // values per profile column: CPU, GPU, memory (and Horizon OC's governor, display)
  int32_t governor_module = -1;  // Horizon OC: the column value that turns its governors on; -1: none
};

inline Layout LayoutFor(const char* service, uint32_t api) {
  Layout l;
  if (!std::strcmp(service, "sys:clk")) {
    l.tool = "sys-clk";
    if (api == 4) {  // sys-clk 2.0.0 to 2.0.2: SysClkContext (common/include/sysclk/clock_manager.h)
      l.known = true;
      l.context_bytes = 88;
      l.enabled_at = 0;
      l.application_at = 8;
      l.profile_at = 16;
      l.override_at = 44;
      l.modules = 3;
    }
  } else if (!std::strcmp(service, "hoc:clk")) {
    l.tool = "Horizon OC";
    l.in_buffers = true;
    l.context_bytes = 0x1000;
    l.modules = 5;
    l.governor_module = 3;
    if (api == 1) {  // 0.41 (ef65b4d, the owner's console): the context starts at applicationId
      l.known = true;
      l.application_at = 0;
      l.profile_at = 8;
      l.override_at = 52;
    } else if (api == 2) {  // 2.x: HocClkContext's "stable" block first (Source/hoc-clk/common/include/hocclk)
      l.known = true;
      l.application_at = 0xB8;
      l.profile_at = 0xC0;
      l.override_at = 40;
    }
  } else {
    l.tool = service;
  }
  return l;
}

inline uint32_t ProfileListBytes(const Layout& l) { return kProfileColumns * l.modules * 4; }

// The tool's own state as its answers give it.
struct ToolView {
  bool valid = false;            // read, and it made sense
  bool enabled = true;           // its own switch (true when the fork has none)
  uint64_t application = 0;      // the title it sees (its profiles are asked for this one)
  uint32_t override_hz[2] = {0, 0};
  bool profile_set = false;      // this title's profile or the global one sets the CPU or the GPU in some column
};

inline uint32_t ReadU32(const uint8_t* bytes, size_t at) {
  uint32_t v;
  std::memcpy(&v, bytes + at, sizeof(v));
  return v;
}

// A CPU or GPU clock a console can run at, or none.
inline bool PlausibleHz(uint32_t hz) { return hz == 0 || (hz >= 50'000'000u && hz <= 4'000'000'000u); }

// The context's bytes into the view; false (the view not valid) when they do not fit the layout: a fork that changed
// its structure answers the same command with other bytes, and nothing checks the size on the way.
inline bool ParseContext(const Layout& l, const uint8_t* bytes, size_t size, ToolView* view) {
  *view = ToolView{};
  if (!l.known || size < l.context_bytes || size < l.override_at + 8 || size < l.application_at + 8 ||
      size < l.profile_at + 4)
    return false;
  if (ReadU32(bytes, l.profile_at) >= kProfileColumns)
    return false;
  if (l.enabled_at >= 0) {
    if (bytes[l.enabled_at] > 1)
      return false;
    view->enabled = bytes[l.enabled_at] != 0;
  }
  for (unsigned m = 0; m < 2; ++m) {
    view->override_hz[m] = ReadU32(bytes, l.override_at + 4 * m);
    if (!PlausibleHz(view->override_hz[m]))
      return false;
  }
  std::memcpy(&view->application, bytes + l.application_at, sizeof(view->application));
  view->valid = true;
  return true;
}

// One profile list (GetProfiles: MHz, [column][module]): does it set the CPU or the GPU, or turn a governor on, in any
// column? Any column: a profile for the dock alone is still the player's word on this game's clocks.
inline bool ProfileSetsClocks(const Layout& l, const uint8_t* list, size_t size) {
  if (!l.known || size < ProfileListBytes(l))
    return false;
  for (unsigned column = 0; column < kProfileColumns; ++column) {
    const size_t row = size_t(column) * l.modules * 4;
    if (ReadU32(list, row + 4 * kCpu) || ReadU32(list, row + 4 * kGpu))
      return true;
    if (l.governor_module >= 0 && ReadU32(list, row + 4 * size_t(l.governor_module)))
      return true;
  }
  return false;
}

// ---- Who manages the clocks -----------------------------------------------------------------------------------------

enum class Manager : int {
  kNobody = 0,    // nobody else: this game may set or ask
  kToolProfile,   // the tool has a profile for this game (or a global one)
  kToolOverride,  // the tool's manual override is set, and it is not this game's
  kOther,         // the clocks are not the console's own and nothing known explains it
};

struct Facts {
  bool tool_present = false;        // a clock sysmodule answers
  ToolView tool;                    // not valid: its layout is not known
  // The override this game sent the tool and counts as its own, in Hz as sent: this session's, or what the flag file
  // says a session that did not exit cleanly left. 0: none.
  uint32_t ours_hz[2] = {0, 0};
  // The tool's context shows an override one look (300 ms) after it was sent: false until then, and the comparison
  // with ours waits.
  bool ours_settled = true;
  uint32_t held_hz[2] = {0, 0};     // the clocks this game set itself (no tool) and expects to read back. 0: none
  uint32_t real_hz[2] = {0, 0};     // read back now. 0: not read
  uint32_t stock_hz[2] = {0, 0};    // the console's own for its performance configuration now. 0: not known
};

inline bool SameHz(uint32_t a, uint32_t b) { return (a > b ? a - b : b - a) <= 1'000'000u; }

// The tool takes requests: present, and not switched off by the player (a tool switched off sets nothing).
inline bool ToolTakesRequests(const Facts& f) { return f.tool_present && (!f.tool.valid || f.tool.enabled); }

// The clocks read back are the console's own (or this game's), as far as can be told. Only a clock above the console's
// own counts against it: Horizon applies a new configuration's clocks up to a second after it reports it (dock,
// undock), so a lower reading is a change still on its way, and an overclock is what must not be fought over.
inline bool ClocksExplained(const Facts& f) {
  for (unsigned m = 0; m < 2; ++m) {
    const uint32_t real = f.real_hz[m];
    if (!real)
      continue;  // not read: nothing to say
    if (f.held_hz[m] && SameHz(real, f.held_hz[m]))
      continue;
    // No table row for this configuration: every clock Horizon itself uses outside its boost mode.
    const uint32_t stock = f.stock_hz[m] ? f.stock_hz[m] : m == kCpu ? 1'020'000'000u : 768'000'000u;
    if (real > stock && !SameHz(real, stock))
      return false;
  }
  return true;
}

inline Manager WhoManages(const Facts& f) {
  if (ToolTakesRequests(f)) {
    if (f.tool.valid) {
      if (f.tool.profile_set)
        return Manager::kToolProfile;
      for (unsigned m = 0; m < 2; ++m) {
        if (f.ours_hz[m] && !f.ours_settled)
          continue;
        // Not ours: set by the player in the tool's overlay, or ours changed or cleared there since.
        if (f.tool.override_hz[m] != f.ours_hz[m] && !(f.ours_hz[m] && SameHz(f.tool.override_hz[m], f.ours_hz[m])))
          return Manager::kToolOverride;
      }
      return Manager::kNobody;
    }
    // A fork whose answers are not known: only the clocks tell, and only while this game asks for nothing (what the
    // tool makes of a request is its own business: it rounds and caps).
    if (!f.ours_hz[kCpu] && !f.ours_hz[kGpu] && !ClocksExplained(f))
      return Manager::kOther;
    return Manager::kNobody;
  }
  return ClocksExplained(f) ? Manager::kNobody : Manager::kOther;
}

// ---- The clocks this game sets itself (no tool) ---------------------------------------------------------------------

enum class Power : int { kBattery = 0, kLowCharger, kFullCharger, kDocked };

// Performance mode's clocks by power source: the CPU's top stock-table clock, and the GPU under sys-clk's caps
// (README, Capping: handheld 460 MHz, 614 on the newer chip; 768 on a charger that is not full-power; 921 otherwise).
inline uint32_t DirectTargetHz(unsigned module, Power power, bool mariko) {
  if (module == kCpu)
    return 1'785'000'000u;
  switch (power) {
    case Power::kBattery:
      return mariko ? 614'400'000u : 460'800'000u;
    case Power::kLowCharger:
      return 768'000'000u;
    default:
      return 921'600'000u;
  }
}

// The console's own CPU and GPU clocks for a performance configuration (apmGetPerformanceConfiguration); false: not in
// the table (sys-clk's common/src/apm_profile_table.c).
inline bool StockHz(uint32_t configuration, uint32_t hz[2]) {
  struct Row {
    uint32_t id, cpu, gpu;
  };
  static constexpr Row kRows[] = {
      {0x00010000, 1'020'000'000, 384'000'000}, {0x00010001, 1'020'000'000, 768'000'000},
      {0x00010002, 1'224'000'000, 691'200'000}, {0x00020000, 1'020'000'000, 230'400'000},
      {0x00020001, 1'020'000'000, 307'200'000}, {0x00020002, 1'224'000'000, 230'400'000},
      {0x00020003, 1'020'000'000, 307'200'000}, {0x00020004, 1'020'000'000, 384'000'000},
      {0x00020005, 1'020'000'000, 307'200'000}, {0x00020006, 1'020'000'000, 384'000'000},
      {0x92220007, 1'020'000'000, 460'800'000}, {0x92220008, 1'020'000'000, 460'800'000},
      {0x92220009, 1'785'000'000, 76'800'000},  {0x9222000A, 1'785'000'000, 76'800'000},
      {0x9222000B, 1'020'000'000, 76'800'000},  {0x9222000C, 1'020'000'000, 76'800'000},
  };
  for (const Row& row : kRows)
    if (row.id == configuration) {
      hz[kCpu] = row.cpu;
      hz[kGpu] = row.gpu;
      return true;
    }
  hz[kCpu] = hz[kGpu] = 0;
  return false;
}

// ---- The battery ----------------------------------------------------------------------------------------------------

// No overclock under 30 % without a full-power charger (2026-11-30: the console went off seconds after an overclock was
// asked for on a hub that charged it at about 2.5 W); after a refusal 35 % is needed, so the mode does not flap.
inline bool BatteryRefuses(uint32_t percent, bool full_power_charger, bool refused_before) {
  return percent < (refused_before ? 35u : 30u) && !full_power_charger;
}

}  // namespace rex::ui::clock_policy

#endif  // REX_UI_SWITCH_CLOCK_POLICY_H_
