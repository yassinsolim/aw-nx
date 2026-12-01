// katamari-nx (2026-10-30): the keys of banjo-nx files this port does not build, because their code is written for
// N&B's addresses (cpu/banjo_reverb_native.cpp, cpu/banjo_xaudio_native.cpp, cpu/banjo_hot_guest.cpp,
// renut_engine/hooks.cpp, renut_engine/frameHooks.cpp). banjo-nx's enhancement table (cpu/banjo_enhancements.cpp) and
// Renut's renderer still read them by name, so they are defined here, off: nothing in this build uses their code.
// Each comes back with its own file once it has been moved to Beautiful Katamari's functions (docs/katamari-notes.md).

#include <rex/cvar.h>
#include <rex/logging.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <thread>

#include "profiler/profiler.h"
#include "renut_engine/display_sync.h"

// N&B's XAudio natives (its reverb and sample-rate converter at N&B's addresses).
REXCVAR_DEFINE_BOOL(banjo_native_reverb, false, "Katamari/Not built", "N&B's native XAudio reverb (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_native_reverb_verify, false, "Katamari/Not built", "Verify mode of the above (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_native_xaudio_src, false, "Katamari/Not built", "N&B's native XAudio SRC (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_native_xaudio_src_verify, false, "Katamari/Not built", "Verify mode of the above (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// The hand-written natives' keys and banjo_hot_count are cpu/banjo_hot_guest.cpp's (Katamari's natives: memset and the
// matrix routines, cpu/hot/banjo_hand_natives.h).

// renut_engine/hooks.cpp's MSAA switch: N&B's own key, read only by its mid-asm hooks at N&B's render-target setup
// (hooks.cpp, which this port does not build). Renut's renderer reads msaa_level (1/2/4) instead (vivapinata-nx's note,
// 2026-11-12; docs/katamari-notes.md, run emu3_nomsaa). Kept so the tomls that name it still load.
REXCVAR_DEFINE_BOOL(disable_msaa, false, "Katamari/Graphics",
                    "Not read in this port (N&B's key): msaa_level sets the samples (4, 2 or 1)");

// The frame cap (renut_engine/frameHooks.cpp's limiter, not built here because of its N&B hooks).
REXCVAR_DEFINE_STRING(frame_cap, "Off", "Katamari/Performance",
                      "Frame rate cap: Off (the game's own, uncapped as on the Xbox 360), a number of frames a second, "
                      "or Auto (60 while the frames fit a refresh, else 40, else 30; back up when they fit again)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// aw-nx (2026-12-01): frame_cap = Auto. Uncapped, a game that makes 45 to 58 frames a second shows each image for one
// or two refreshes of the 60 Hz display in no order. Auto holds the highest of 60, 40 and 30 that the frames' own
// work fits: 30 shows every image for two refreshes, 40 for two and one in turn (NextRelease's own clock for a cap
// that is not a whole number of refreshes). A frame's work is the time from its release to its arrival here, the
// renderer's hold-backs included. Down a step when more than a tenth of the last 60 frames were over the step's
// frame time; up a step after 180 frames at most 3 of whose last 120 would not have fitted the faster step with a
// millisecond to spare. kFrameCapAuto is the cap's code for it (no one caps at 1).
constexpr int kFrameCapAuto = 1;
static int ParseFrameCap(const std::string &v) {
  if (v.empty() || v == "Off" || v == "off")
    return 0;
  if (v == "Auto" || v == "auto")
    return kFrameCapAuto;
  return std::atoi(v.c_str());
}
namespace {
struct AutoCap {
  static constexpr int kLevels[3] = {60, 40, 30};
  int level = 0;        // index into kLevels
  uint32_t since = 0;   // frames since the last change of level
  uint32_t count = 0;   // work times held (up to 120)
  uint32_t next = 0;
  float work_ms[120] = {};
  uint64_t changes = 0;
  uint32_t up_wait = 180;    // frames at a step before the faster one is tried
  bool stepped_up = false;   // the last change was a step up, not yet held 1,800 frames
  // The cap for the next frame, given the work of the one that just arrived.
  int Step(double ms) {
    work_ms[next] = float(ms);
    next = (next + 1) % 120;
    if (count < 120)
      ++count;
    ++since;
    const auto over = [this](uint32_t last, double limit) {
      uint32_t n = 0;
      for (uint32_t k = 1; k <= last && k <= count; ++k)
        n += work_ms[(next + 120 - k) % 120] > limit;
      return n;
    };
    // aw-nx (2026-12-01, console run b-ab2-7: 118 changes in 540 s, 60 and 40 in turn every 5 s in the pod, 47.5 fps
    // against 58.5 uncapped): a frame's work at the slower step says little of the faster one (with time to spare
    // the threads do not queue for the cores, so the work looks as if it fitted). So a step up that is taken back
    // within 900 frames doubles the frames the next one waits (180 up to 3,600); a step up that holds 1,800 frames
    // puts it back to 180.
    if (since >= 60 && level < 2 && over(60, 1000.0 / kLevels[level] + 0.3) > 6) {
      if (stepped_up && since < 900)
        up_wait = std::min<uint32_t>(up_wait * 2, 3600);
      stepped_up = false;
      ++level;
      since = 0;
      ++changes;
    } else if (since >= up_wait && level > 0 && over(120, 1000.0 / kLevels[level - 1] - 1.0) <= 3) {
      stepped_up = true;
      --level;
      since = 0;
      ++changes;
    } else if (stepped_up && since >= 1800) {
      stepped_up = false;
      up_wait = 180;
    }
    return kLevels[level];
  }
};
AutoCap g_auto_cap;
std::atomic<int> g_auto_cap_now{0};
}  // namespace

// katamari-nx (2026-11-02, the user's request: a 30 fps cap in katamari.toml, off by default): renutFrameLimit of
// renut_engine/frameHooks.cpp, called at the end of the game's Swap (d3d/hooks/device.cpp). With the display's refresh
// known (the Switch) a frame is released at a refresh plus the measured phase (renut_engine/display_sync.h), else on its
// own timer; a late frame goes at once. Off, it returns at the first test and starts no thread.
// blur-nx (2026-11-18, the game menu): the cap chosen in the menu, from the next frame (-1: frame_cap's, read at start).
// The key itself stays as read (a string another thread would be writing); the menu writes the player's file.
static std::atomic<int> g_frame_cap_live{-1};
void BlurSetFrameCapLive(int fps) { g_frame_cap_live.store(fps < 0 ? 0 : fps, std::memory_order_relaxed); }
int BlurFrameCapNow() {
  const int live = g_frame_cap_live.load(std::memory_order_relaxed);
  if (live >= 0)
    return live;
  return ParseFrameCap(REXCVAR_GET(frame_cap));
}

// The limiter for one cap (0: none).
static void FrameLimitAt(int fps) {
  using clock = std::chrono::steady_clock;
  // pacman-nx (2026-11-03, pacman_vblank_display_sync, futari-nx's): with no frame cap the display's refresh starts the
  // game's next frame (display_sync.h). The game's speed follows its frames.
  if (fps <= 0) {
    static const bool pacing = banjo::display_sync::FramePacingOn();
    if (pacing)
      banjo::display_sync::WaitForFrameStart();
    return;
  }
  // sa2-nx (2026-10-28, sa2_renut_queue_drain): this release a refresh later, once, when the display thread asks.
  static const bool drain = banjo::display_sync::QueueDrainOn();
  const bool hold = drain && banjo::display_sync::TakeHold();
  constexpr uint64_t kRefreshNs = 16'666'667ull;
  banjo::display_sync::Start();
  static clock::time_point next = clock::now();
  static uint64_t previous_release = 0;
  const clock::time_point wait_start = clock::now();
  clock::time_point now = wait_start;
  const auto frame = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(1.0 / fps));
  constexpr auto kTail = std::chrono::microseconds(400);
  const auto wait_until = [&](clock::time_point target) {
    for (;;) {
      now = clock::now();
      if (now >= target)
        break;
      if (target - now > kTail)
        std::this_thread::sleep_for(target - now - kTail);
      else
        std::this_thread::yield();
    }
  };
  bool anchored = false;
  uint64_t release = banjo::display_sync::NextRelease(
      uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count()), previous_release,
      uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(frame).count()), &anchored);
  if (release && hold)
    release += kRefreshNs;
  if (release) {
    previous_release = release;
    next = clock::time_point(std::chrono::duration_cast<clock::duration>(std::chrono::nanoseconds(release)));
    wait_until(next);
    banjo::display_sync::NoteRelease(release, anchored);
  } else {
    previous_release = 0;
    next += frame;
    if (next <= now)
      next = now;  // a slow frame: from the present, no burst to catch up
    else
      wait_until(next);
  }
  banjo::profiler::RecordLimiterWait(std::chrono::duration<double, std::milli>(clock::now() - wait_start).count());
}

void renutFrameLimit() {
  using clock = std::chrono::steady_clock;
  static const int configured = ParseFrameCap(REXCVAR_GET(frame_cap));
  const int live = g_frame_cap_live.load(std::memory_order_relaxed);
  const int fps = live >= 0 ? live : configured;
  if (fps != kFrameCapAuto) {
    g_auto_cap_now.store(0, std::memory_order_relaxed);
    FrameLimitAt(fps);
    return;
  }
  static clock::time_point released = clock::now();  // the last frame's release (this function's return)
  const int step = g_auto_cap.Step(std::chrono::duration<double, std::milli>(clock::now() - released).count());
  if (g_auto_cap_now.exchange(step, std::memory_order_relaxed) != step)
    REXLOG_INFO("[pacing] frame_cap Auto: {} fps from here ({} changes so far)", step, g_auto_cap.changes);
  FrameLimitAt(step);
  released = clock::now();
}

// banjo-nx's PM4 renderer's D3D-level fast paths (me/banjo_d3d_clear.h, me/banjo_d3d_native.h, defined there because
// banjo_me_hooks.cpp includes them): its hooks are N&B's, so off here (masseffect_renderer_native stays false anyway).
REXCVAR_DEFINE_BOOL(banjo_d3d_api_clear, false, "Katamari/Not built", "banjo-nx's PM4 renderer: Clear markers (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_d3d_api_resolve, false, "Katamari/Not built", "banjo-nx's PM4 renderer: Resolve markers (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_d3d_native_draw_indexed, false, "Katamari/Not built", "banjo-nx's PM4 renderer: native DrawIndexed (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_d3d_native_draw_vertices, false, "Katamari/Not built", "banjo-nx's PM4 renderer: native DrawVertices (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// Game frames presented (banjo-nx counted them in banjo_me_hooks.cpp's Swap hook): Renut's Present hook counts them
// here (d3d/hooks/draw.cpp); the captures' video waits on it.
std::atomic<uint64_t> g_banjo_game_frames{0};


// g_banjo_store_cards (whether the generated code marks the store cards) is cpu/banjo_hot_guest.cpp's again.

// renut_engine/cvar_menu.cpp's toml writer (N&B's in-game settings menu, not built): the keyboard controls dialog
// calls it after a rebind. Not written here: the toml a test or the user wrote stays as it is.
void RenutSaveConfig() {}
