// aw-nx (2026-11-30, the owner approved Performance mode as an option): the line on screen when the mode changes or
// is refused (switch_performance_mode; sdk/include/rex/ui/switch_sysclk.h has the rules). The mode can be refused at
// the start (the menu closed) and while playing (the battery read again every 60 s), so the line is its own dialog and
// not the menu's: top centre, over the game and over the menu, for kSeconds after each change of state. It asks for no
// ImGui frame otherwise (WantsFrame: one atomic read a present).
#pragma once

#include <cfloat>
#include <chrono>

#include <imgui.h>

#include <rex/ui/imgui_dialog.h>
#include <rex/ui/switch_sysclk.h>

#include "game_menu.h"       // blur::GameMenuText
#include "game_menu_text.h"  // N_PERFORMANCE_*
#include "renut_engine/overlays/app_imgui.h"

class PerformanceNoticeDialog : public rex::ui::ImGuiDialog {
 public:
  explicit PerformanceNoticeDialog(rex::ui::ImGuiDrawer* drawer) : rex::ui::ImGuiDialog(drawer) {}

  bool WantsFrame() const override { return Shows(); }

 protected:
  void OnDraw(ImGuiIO& io) override {
    if (!Shows() || !AppImGuiReady())
      return;
    using namespace rex::ui::switch_sysclk;
    const bool refused = state_ == kPerformanceRefusedBattery || state_ == kPerformanceRefusedNoSysmodule;
    const char* text = blur::GameMenuText(state_ == kPerformanceOn                  ? blur::N_PERFORMANCE_ON
                                          : state_ == kPerformanceRefusedBattery    ? blur::N_PERFORMANCE_BATTERY
                                          : state_ == kPerformanceRefusedNoSysmodule ? blur::N_PERFORMANCE_NO_SYSMODULE
                                                                                     : blur::N_PERFORMANCE_OFF);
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
                  refused ? IM_COL32(255, 90, 60, 255) : IM_COL32(90, 220, 90, 255), pad * 0.5f, 0, 2.0f);
    list->AddText(font, size, at, IM_COL32(255, 255, 255, 255), text, nullptr, wrap);
  }

 private:
  static constexpr int kSeconds = 8, kRefusedSeconds = 15;

  // The state now against the one shown last: a change starts the line's time (a refusal's is longer).
  bool Shows() const {
    using namespace rex::ui::switch_sysclk;
    const auto now = std::chrono::steady_clock::now();
    if (const int state = GetPerformanceState(); state != state_) {
      state_ = state;
      until_ = now + std::chrono::seconds(state == kPerformanceOn || state == kPerformanceOff ? kSeconds : kRefusedSeconds);
    }
    return now < until_;
  }

  mutable int state_ = rex::ui::switch_sysclk::kPerformanceOff;
  mutable std::chrono::steady_clock::time_point until_{};
};
