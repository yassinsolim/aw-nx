// aw-nx (2026-12-01): who manages the console's clocks (sdk/include/rex/ui/switch_clock_policy.h), from the answers a
// clock sysmodule gives and the clocks read back. The structures below are the tools' own (copied field for field from
// the files named), so a layout's offsets are checked against the source they came from, on the PC.
//   clang++ -O2 -std=c++20 -Isdk/include sdk/tests/switch_clock_policy_test.cpp -o out/tests/switch_clock_policy_test.exe
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "rex/ui/switch_clock_policy.h"

using namespace rex::ui::clock_policy;

namespace {

int g_failed = 0, g_checked = 0;

#define CHECK(cond, ...)                 \
  do {                                   \
    ++g_checked;                         \
    if (!(cond)) {                       \
      ++g_failed;                        \
      std::printf("FAILED %s: ", #cond); \
      std::printf(__VA_ARGS__);          \
      std::printf("\n");                 \
    }                                    \
  } while (0)

// retronx-team/sys-clk 2.0.0 to 2.0.2, common/include/sysclk/clock_manager.h (SYSCLK_IPC_API_VERSION 4).
struct SysClkContext {
  uint8_t enabled;
  uint64_t applicationId;
  uint32_t profile;
  uint32_t freqs[3];
  uint32_t realFreqs[3];
  uint32_t overrideFreqs[3];
  uint32_t temps[3];
  int32_t power[2];
  uint32_t ramLoad[2];
};

// Horizon-OC/Horizon-OC at ef65b4d (0.41, API 1), Source/sys-clk/common/include/sysclk/clock_manager.h: its start.
struct HocContext1 {
  uint64_t applicationId;
  uint32_t profile;
  uint32_t freqs[5];
  uint32_t realFreqs[5];
  uint32_t overrideFreqs[5];
  uint32_t temps[11];
};

// Horizon-OC/Horizon-OC main (API 2), Source/hoc-clk/common/include/hocclk/clock_manager.h: the "stable" block and
// what follows it.
struct HocContext2 {
  struct {
    uint32_t freqs[5];
    uint32_t realFreqs[5];
    uint32_t overrideFreqs[5];
    int32_t temps[11];
    int32_t power[2];
    uint32_t partLoad[10];
    uint32_t voltages[7];
  } stable;
  uint64_t applicationId;
  uint32_t profile;
  uint32_t freqs[5];
};

void Layouts() {
  const Layout sys = LayoutFor("sys:clk", 4);
  CHECK(sys.known && !sys.in_buffers && sys.modules == 3 && sys.governor_module < 0, "sys-clk 2.x");
  CHECK(sys.context_bytes == sizeof(SysClkContext), "%u against %zu", sys.context_bytes, sizeof(SysClkContext));
  CHECK(sys.enabled_at == int(offsetof(SysClkContext, enabled)), "enabled");
  CHECK(sys.application_at == offsetof(SysClkContext, applicationId), "application");
  CHECK(sys.profile_at == offsetof(SysClkContext, profile), "profile");
  CHECK(sys.override_at == offsetof(SysClkContext, overrideFreqs), "override at %u", sys.override_at);
  CHECK(ProfileListBytes(sys) == 60, "%u", ProfileListBytes(sys));
  CHECK(!std::strcmp(sys.tool, "sys-clk"), "%s", sys.tool);

  const Layout old = LayoutFor("sys:clk", 0);  // sys-clk 1.0.x: another structure
  CHECK(!old.known && !std::strcmp(old.tool, "sys-clk"), "sys-clk 1.0.x is named and not parsed");

  const Layout hoc1 = LayoutFor("hoc:clk", 1);
  CHECK(hoc1.known && hoc1.in_buffers && hoc1.modules == 5 && hoc1.governor_module == 3 && hoc1.enabled_at < 0,
        "Horizon OC 0.41");
  CHECK(hoc1.application_at == offsetof(HocContext1, applicationId), "application");
  CHECK(hoc1.profile_at == offsetof(HocContext1, profile), "profile");
  CHECK(hoc1.override_at == offsetof(HocContext1, overrideFreqs), "override at %u", hoc1.override_at);
  CHECK(ProfileListBytes(hoc1) == 100, "%u", ProfileListBytes(hoc1));

  const Layout hoc2 = LayoutFor("hoc:clk", 2);
  CHECK(hoc2.known && hoc2.in_buffers && hoc2.modules == 5, "Horizon OC 2.x");
  CHECK(hoc2.application_at == offsetof(HocContext2, applicationId), "application at %u against %zu",
        hoc2.application_at, offsetof(HocContext2, applicationId));
  CHECK(hoc2.profile_at == offsetof(HocContext2, profile), "profile");
  CHECK(hoc2.override_at == offsetof(HocContext2, stable.overrideFreqs), "override at %u", hoc2.override_at);
  CHECK(hoc2.context_bytes >= 0x500, "the server wants a buffer of at least its structure (0x500)");
  CHECK(!std::strcmp(hoc2.tool, "Horizon OC"), "%s", hoc2.tool);

  CHECK(!LayoutFor("hoc:clk", 3).known, "a later Horizon OC is not guessed");
  const Layout other = LayoutFor("sys:oc", 1);
  CHECK(!other.known && !std::strcmp(other.tool, "sys:oc"), "an unknown service is shown by its name");
}

void Contexts() {
  ToolView view;
  {
    SysClkContext c{};
    c.enabled = 1;
    c.applicationId = 0x0100000000001234ull;
    c.profile = 3;
    c.freqs[0] = 1785000000u;
    c.overrideFreqs[0] = 1224000000u;
    c.overrideFreqs[1] = 460800000u;
    c.overrideFreqs[2] = 1600000000u;
    CHECK(ParseContext(LayoutFor("sys:clk", 4), reinterpret_cast<const uint8_t*>(&c), sizeof(c), &view), "parsed");
    CHECK(view.valid && view.enabled && view.application == c.applicationId, "sys-clk's context");
    CHECK(view.override_hz[kCpu] == 1224000000u && view.override_hz[kGpu] == 460800000u, "its override");
    c.enabled = 0;
    CHECK(ParseContext(LayoutFor("sys:clk", 4), reinterpret_cast<const uint8_t*>(&c), sizeof(c), &view) &&
              !view.enabled,
          "switched off");
    c.profile = 9;  // not a column: another structure behind the same command
    CHECK(!ParseContext(LayoutFor("sys:clk", 4), reinterpret_cast<const uint8_t*>(&c), sizeof(c), &view) &&
              !view.valid,
          "a profile that is no column is not taken");
    c.profile = 0;
    c.overrideFreqs[1] = 7;  // 7 Hz is no clock
    CHECK(!ParseContext(LayoutFor("sys:clk", 4), reinterpret_cast<const uint8_t*>(&c), sizeof(c), &view),
          "an override that is no clock is not taken");
    c.overrideFreqs[1] = 0;
    c.enabled = 5;
    CHECK(!ParseContext(LayoutFor("sys:clk", 4), reinterpret_cast<const uint8_t*>(&c), sizeof(c), &view),
          "a switch that is neither 0 nor 1 is not taken");
    c.enabled = 1;
    CHECK(!ParseContext(LayoutFor("sys:clk", 4), reinterpret_cast<const uint8_t*>(&c), sizeof(c) - 8, &view),
          "a short answer is not taken");
    CHECK(!ParseContext(LayoutFor("sys:clk", 0), reinterpret_cast<const uint8_t*>(&c), sizeof(c), &view),
          "a layout not known parses nothing");
  }
  {
    static uint8_t buffer[0x1000];
    HocContext1 c{};
    c.applicationId = 0x01004D300C5AE000ull;
    c.profile = 2;
    c.overrideFreqs[0] = 1785000000u;
    c.overrideFreqs[1] = 921000000u;
    c.overrideFreqs[3] = 2;  // the governor's slot: not a clock, not looked at
    std::memcpy(buffer, &c, sizeof(c));
    CHECK(ParseContext(LayoutFor("hoc:clk", 1), buffer, sizeof(buffer), &view), "parsed");
    CHECK(view.valid && view.enabled && view.application == c.applicationId, "Horizon OC 0.41's context");
    CHECK(view.override_hz[kCpu] == 1785000000u && view.override_hz[kGpu] == 921000000u, "its override");
    CHECK(!ParseContext(LayoutFor("hoc:clk", 1), buffer, 0x500, &view), "a buffer smaller than asked is not taken");
  }
  {
    static uint8_t buffer[0x1000];
    HocContext2 c{};
    c.applicationId = 42;
    c.profile = 4;
    c.stable.overrideFreqs[1] = 768000000u;
    std::memcpy(buffer, &c, sizeof(c));
    CHECK(ParseContext(LayoutFor("hoc:clk", 2), buffer, sizeof(buffer), &view), "parsed");
    CHECK(view.application == 42 && view.override_hz[kCpu] == 0 && view.override_hz[kGpu] == 768000000u,
          "Horizon OC 2.x's context");
  }
}

void Profiles() {
  const Layout sys = LayoutFor("sys:clk", 4), hoc = LayoutFor("hoc:clk", 1);
  uint32_t list3[5][3] = {};
  CHECK(!ProfileSetsClocks(sys, reinterpret_cast<const uint8_t*>(list3), sizeof(list3)), "an empty profile");
  list3[0][2] = 1600;  // memory alone: not the CPU's or the GPU's clock
  CHECK(!ProfileSetsClocks(sys, reinterpret_cast<const uint8_t*>(list3), sizeof(list3)), "memory alone");
  list3[4][0] = 1224;  // the CPU, docked only
  CHECK(ProfileSetsClocks(sys, reinterpret_cast<const uint8_t*>(list3), sizeof(list3)), "the CPU in the dock's column");
  CHECK(!ProfileSetsClocks(sys, reinterpret_cast<const uint8_t*>(list3), sizeof(list3) - 4), "a short list");
  std::memset(list3, 0, sizeof(list3));
  list3[1][1] = 460;
  CHECK(ProfileSetsClocks(sys, reinterpret_cast<const uint8_t*>(list3), sizeof(list3)), "the GPU while charging");

  uint32_t list5[5][5] = {};
  CHECK(!ProfileSetsClocks(hoc, reinterpret_cast<const uint8_t*>(list5), sizeof(list5)), "an empty profile");
  list5[0][4] = 60;  // the display's refresh rate: not a clock of ours
  list5[0][2] = 1862;
  CHECK(!ProfileSetsClocks(hoc, reinterpret_cast<const uint8_t*>(list5), sizeof(list5)), "display and memory alone");
  list5[2][3] = 1;  // a governor on: the tool moves the clocks by itself
  CHECK(ProfileSetsClocks(hoc, reinterpret_cast<const uint8_t*>(list5), sizeof(list5)), "a governor");
  std::memset(list5, 0, sizeof(list5));
  list5[3][1] = 921;
  CHECK(ProfileSetsClocks(hoc, reinterpret_cast<const uint8_t*>(list5), sizeof(list5)), "the GPU on the charger");
  // A 3-wide list read 5 wide would take the next column's CPU for a governor: the width is the layout's.
  CHECK(!ProfileSetsClocks(LayoutFor("hoc:clk", 3), reinterpret_cast<const uint8_t*>(list5), sizeof(list5)),
        "a layout not known reads no profile");
}

Facts Tool(bool valid = true) {
  Facts f;
  f.tool_present = true;
  f.tool.valid = valid;
  f.stock_hz[kCpu] = f.real_hz[kCpu] = 1020000000u;
  f.stock_hz[kGpu] = f.real_hz[kGpu] = 460800000u;
  return f;
}

Facts NoTool() {
  Facts f;
  f.stock_hz[kCpu] = f.real_hz[kCpu] = 1020000000u;
  f.stock_hz[kGpu] = f.real_hz[kGpu] = 460800000u;
  return f;
}

void Managers() {
  // A tool that is idle for this game: nobody manages, and the tool is the one asked.
  {
    Facts f = Tool();
    CHECK(WhoManages(f) == Manager::kNobody && ToolTakesRequests(f), "an idle tool");
  }
  // The player's profile.
  {
    Facts f = Tool();
    f.tool.profile_set = true;
    CHECK(WhoManages(f) == Manager::kToolProfile, "a profile");
    f.ours_hz[kCpu] = f.tool.override_hz[kCpu] = 1785000000u;  // even while ours is in force
    CHECK(WhoManages(f) == Manager::kToolProfile, "a profile made while ours is in force");
  }
  // The overlay's sliders.
  {
    Facts f = Tool();
    f.tool.override_hz[kGpu] = 768000000u;
    CHECK(WhoManages(f) == Manager::kToolOverride, "an override that is not ours");
  }
  // Ours, as the tool shows it.
  {
    Facts f = Tool();
    f.ours_hz[kCpu] = f.tool.override_hz[kCpu] = 1785000000u;
    f.ours_hz[kGpu] = f.tool.override_hz[kGpu] = 921000000u;
    f.real_hz[kCpu] = 1785000000u;
    f.real_hz[kGpu] = 921600000u;  // the tool's table: 921.6
    CHECK(WhoManages(f) == Manager::kNobody, "our own override, in force");
    f.tool.override_hz[kGpu] = 921600000u;  // a fork that stores the table's value
    CHECK(WhoManages(f) == Manager::kNobody, "ours, rounded by the tool");
    f.tool.override_hz[kGpu] = 614400000u;  // the player moved the slider
    CHECK(WhoManages(f) == Manager::kToolOverride, "ours changed in the overlay");
    f.tool.override_hz[kGpu] = 0;  // or reset it
    CHECK(WhoManages(f) == Manager::kToolOverride, "ours cleared in the overlay");
  }
  // Just sent: the tool's context shows it at its next look.
  {
    Facts f = Tool();
    f.ours_hz[kCpu] = 1785000000u;
    f.ours_hz[kGpu] = 921000000u;
    f.ours_settled = false;
    CHECK(WhoManages(f) == Manager::kNobody, "ours not shown yet");
    f.ours_hz[kGpu] = 0;  // the CPU alone asked; a GPU override there is the player's
    f.tool.override_hz[kGpu] = 768000000u;
    CHECK(WhoManages(f) == Manager::kToolOverride, "the other clock's override while ours settles");
  }
  // A tool switched off sets nothing: its profile and override are not in force, and it is not asked.
  {
    Facts f = Tool();
    f.tool.enabled = false;
    f.tool.profile_set = true;
    f.tool.override_hz[kCpu] = 1224000000u;
    CHECK(WhoManages(f) == Manager::kNobody && !ToolTakesRequests(f), "a tool switched off");
  }
  // A fork whose answers are not known.
  {
    Facts f = Tool(false);
    CHECK(WhoManages(f) == Manager::kNobody && ToolTakesRequests(f), "stock clocks: asked as before");
    f.real_hz[kCpu] = 1224000000u;
    CHECK(WhoManages(f) == Manager::kOther, "clocks already raised: the tool's");
    f.ours_hz[kCpu] = 1785000000u;  // while this game asks, the clocks are the tool's answer to it
    f.real_hz[kCpu] = 1785000000u;
    CHECK(WhoManages(f) == Manager::kNobody, "ours through a fork not known");
  }
  // No tool at all.
  {
    Facts f = NoTool();
    CHECK(WhoManages(f) == Manager::kNobody && !ToolTakesRequests(f), "stock clocks, no tool");
    f.real_hz[kGpu] = 768000000u;  // handheld configuration, docked clock: something raised it
    CHECK(WhoManages(f) == Manager::kOther, "a clock above the console's own");
    f.real_hz[kGpu] = 307200000u;  // below: Horizon still applying a configuration
    CHECK(WhoManages(f) == Manager::kNobody, "a clock below the console's own");
    f.real_hz[kGpu] = 460800000u;
    f.held_hz[kCpu] = f.real_hz[kCpu] = 1785000000u;
    CHECK(WhoManages(f) == Manager::kNobody, "our own clock read back");
    f.real_hz[kCpu] = 1020000000u;  // Horizon put its own back (dock, undock, sleep)
    CHECK(WhoManages(f) == Manager::kNobody, "our clock reset by Horizon: set again, not a manager");
    f.real_hz[kCpu] = 1581000000u;  // neither ours nor Horizon's
    CHECK(WhoManages(f) == Manager::kOther, "a clock that is neither ours nor the console's");
    f.real_hz[kCpu] = 0;  // not read
    f.real_hz[kGpu] = 0;
    CHECK(WhoManages(f) == Manager::kNobody, "clocks not read say nothing");
  }
  // A configuration the table does not have: Horizon's own highest clocks are the line.
  {
    Facts f;
    f.real_hz[kCpu] = 1020000000u;
    f.real_hz[kGpu] = 768000000u;
    CHECK(WhoManages(f) == Manager::kNobody, "docked clocks, configuration not known");
    f.real_hz[kGpu] = 844800000u;
    CHECK(WhoManages(f) == Manager::kOther, "above them");
  }
}

void DirectClocks() {
  for (bool mariko : {false, true})
    for (Power p : {Power::kBattery, Power::kLowCharger, Power::kFullCharger, Power::kDocked})
      CHECK(DirectTargetHz(kCpu, p, mariko) == 1785000000u, "the CPU is 1785 everywhere");
  CHECK(DirectTargetHz(kGpu, Power::kBattery, false) == 460800000u, "battery");
  CHECK(DirectTargetHz(kGpu, Power::kBattery, true) == 614400000u, "battery, the newer chip");
  CHECK(DirectTargetHz(kGpu, Power::kLowCharger, false) == 768000000u, "a low-power charger");
  CHECK(DirectTargetHz(kGpu, Power::kLowCharger, true) == 768000000u, "a low-power charger, the newer chip");
  CHECK(DirectTargetHz(kGpu, Power::kFullCharger, false) == 921600000u, "a full-power charger");
  CHECK(DirectTargetHz(kGpu, Power::kDocked, false) == 921600000u, "docked");

  uint32_t hz[2] = {1, 1};
  CHECK(StockHz(0x92220008, hz) && hz[kCpu] == 1020000000u && hz[kGpu] == 460800000u, "the 460.8 handheld profile");
  CHECK(StockHz(0x00010001, hz) && hz[kCpu] == 1020000000u && hz[kGpu] == 768000000u, "docked");
  CHECK(StockHz(0x00020003, hz) && hz[kGpu] == 307200000u, "handheld");
  CHECK(!StockHz(0x12345678, hz) && hz[kCpu] == 0 && hz[kGpu] == 0, "a configuration not in the table");
}

void Battery() {
  CHECK(BatteryRefuses(29, false, false), "29 %% on battery");
  CHECK(!BatteryRefuses(30, false, false), "30 %%");
  CHECK(!BatteryRefuses(5, true, false), "a full-power charger at any level");
  CHECK(BatteryRefuses(34, false, true), "34 %% after a refusal");
  CHECK(!BatteryRefuses(35, false, true), "35 %% after a refusal");
  CHECK(!BatteryRefuses(10, true, true), "a full-power charger after a refusal");
}

}  // namespace

int main() {
  Layouts();
  Contexts();
  Profiles();
  Managers();
  DirectClocks();
  Battery();
  std::printf("switch_clock_policy_test: %d checks, %d failed\n", g_checked, g_failed);
  return g_failed ? 1 : 0;
}
