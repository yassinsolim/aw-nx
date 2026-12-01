// aw-nx (2026-11-30, the owner approved Performance mode as an option): the line on screen when the mode changes or is
// refused (switch_performance_mode; sdk/include/rex/ui/switch_sysclk.h has the rules). The mode can be refused at
// the start (the menu closed) and while playing (the battery read again every 60 s), so the line is its own dialog and
// not the menu's: top centre, over the game and over the menu, for kSeconds after each change of state. It asks for no
// ImGui frame otherwise (WantsFrame: one atomic read a present).
// 2026-12-01 (the owner: easy to find, and no fight with a clock tool): the line is due whenever the clocks' notice
// serial moves (a change of state, or the player asking with the shortcut); at start it says how to turn the mode on
// (switch_performance_hint), with the clocks read back while it is on, and who manages the clocks when a tool does.
#pragma once

#include <cfloat>
#include <chrono>
#include <cstdio>
#include <string>

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/switch_sysclk.h>

#include "game_menu.h"       // blur::GameMenuText, blur::GameMenuPerformanceShortcut
#include "game_menu_text.h"  // N_PERFORMANCE_*
#include "renut_engine/overlays/app_imgui.h"

class PerformanceNoticeDialog : public rex::ui::ImGuiDialog {
 public:
  PerformanceNoticeDialog(rex::ui::ImGuiDrawer* drawer, bool hint_at_start)
      : rex::ui::ImGuiDialog(drawer), hint_at_start_(hint_at_start) {}

  bool WantsFrame() const override { return Shows(); }

 protected:
  void OnDraw(ImGuiIO& io) override {
    if (!Shows() || !AppImGuiReady())
      return;
    using namespace rex::ui::switch_sysclk;
    ClockStatus status;
    GetStatus(&status);  // again each frame: the clocks read back arrive a second after a change
    char text[512];
    const bool refused = !status.managed &&
                         (status.state == kPerformanceRefusedBattery || status.state == kPerformanceRefusedUnavailable);
    if (status.managed) {
      std::snprintf(text, sizeof(text), blur::GameMenuText(blur::N_PERFORMANCE_MANAGED), status.manager);
    } else if (status.state == kPerformanceOn) {
      std::snprintf(text, sizeof(text), blur::GameMenuText(blur::N_PERFORMANCE_ON),
                    status.real_mhz[0] ? status.real_mhz[0] : status.asked_mhz[0],
                    status.real_mhz[1] ? status.real_mhz[1] : status.asked_mhz[1]);
    } else if (refused) {
      std::snprintf(text, sizeof(text), "%s",
                    blur::GameMenuText(status.state == kPerformanceRefusedBattery ? blur::N_PERFORMANCE_BATTERY
                                                                                  : blur::N_PERFORMANCE_UNAVAILABLE));
    } else if (at_start_) {
      std::snprintf(text, sizeof(text), blur::GameMenuText(blur::N_PERFORMANCE_HINT),
                    blur::GameMenuPerformanceShortcut().c_str(),
                    rex::cvar::GetFlagByName("input_menu_combo").c_str());
    } else {
      std::snprintf(text, sizeof(text), "%s", blur::GameMenuText(blur::N_PERFORMANCE_OFF));
    }
    ImFont* font = ImGui::GetFont();
    // Whole multiples: the default font is a pixel font (1.5 was small and soft on the console's own screen).
    const float size = ImGui::GetFontSize() * (io.DisplaySize.y > 900.0f ? 3.0f : 2.0f);
    const float wrap = io.DisplaySize.x * 0.8f, pad = size * 0.5f;
    const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, wrap, text);
    const ImVec2 at((io.DisplaySize.x - extent.x) * 0.5f, io.DisplaySize.y * 0.06f);
    ImDrawList* list = ImGui::GetForegroundDrawList();
    list->AddRectFilled(ImVec2(at.x - pad, at.y - pad), ImVec2(at.x + extent.x + pad, at.y + extent.y + pad),
                        IM_COL32(0, 0, 0, 215), pad * 0.5f);
    list->AddRect(ImVec2(at.x - pad, at.y - pad), ImVec2(at.x + extent.x + pad, at.y + extent.y + pad),
                  refused ? IM_COL32(255, 90, 60, 255)
                  : status.managed ? IM_COL32(255, 200, 60, 255)
                                   : IM_COL32(90, 220, 90, 255),
                  pad * 0.5f, 0, 2.0f);
    list->AddText(font, size, at, IM_COL32(255, 255, 255, 255), text, nullptr, wrap);
  }

 private:
  static constexpr int kSeconds = 8, kRefusedSeconds = 15, kStartSeconds = 12;

  // The serial now against the one shown last: a move starts the line's time (a refusal's and the start's are longer).
  // The first move is the start's (Configure): with the hint off, only a mode that is on, refused or left to a tool
  // that the player asked for is worth a line then.
  bool Shows() const {
    using namespace rex::ui::switch_sysclk;
    if (const unsigned serial = NoticeSerial(); serial != serial_) {
      at_start_ = serial_ == 0;
      serial_ = serial;
      const int state = GetPerformanceState();
      const auto now = std::chrono::steady_clock::now();
      if (at_start_ && !hint_at_start_ && state == kPerformanceOff)
        until_ = now;
      else
        until_ = now + std::chrono::seconds(at_start_ ? kStartSeconds
                                            : state == kPerformanceOn || state == kPerformanceOff ? kSeconds
                                                                                                    : kRefusedSeconds);
    }
    return std::chrono::steady_clock::now() < until_;
  }

  const bool hint_at_start_;
  mutable unsigned serial_ = 0;
  mutable bool at_start_ = false;
  mutable std::chrono::steady_clock::time_point until_{};
};
