/*
 * Ask Horizon OC (sys-clk and its forks) to apply the configured docked column while Reverse-NX
 * says docked. Details and why it is needed: src/ui/switch_sysclk.cpp.
 */
#ifndef REX_UI_SWITCH_SYSCLK_H_
#define REX_UI_SWITCH_SYSCLK_H_

#include <cstdint>

#include "rex/platform.h"

namespace rex::ui::switch_sysclk {

enum PerformanceState : int {
  kPerformanceOff = 0,
  kPerformanceOn = 1,
  kPerformanceRefusedBattery = 2,    // wanted, not given: the battery
  kPerformanceRefusedNoSysmodule = 3,  // wanted, not given: no clock sysmodule answers
};
#if REX_PLATFORM_SWITCH

// Once per second. "effective" is the mode the game obeys (Reverse-NX's if set) and "real" the
// hardware's: something is done whenever they differ, in either direction, which is exactly what
// the clock sysmodule cannot see (it looks at the hardware).
//   effective docked   + real handheld -> clocks go up to the configured docked column.
//   effective handheld + real docked   -> they go down to the handheld column, and if that column
//                                         is empty to the stock clocks (GPU 307.2 MHz and memory
//                                         1331.2), which is what "Fake Handheld" is expected to do.
//                                         Note: the sysmodule's overlay will keep saying "Docked"
//                                         because that is its profile; what changes are the actual MHz.
void FollowMode(bool effective_docked, bool docked_real);

// Turns all of this on or off (the game passes it from its cvar). Turning it off releases the clocks.
void Enable(bool enabled);

// aw-nx (2026-11-30): the clocks this game asks of the clock sysmodule already on the console (sys-clk or a fork:
// Horizon OC's hoc:clk) with its manual override, the command its own overlay sends. The sysmodule keeps its own
// limits (without an overclock loader it stays within the stock tables). Two sources:
//   - the keys (switch_overclock_cpu_mhz / _gpu_mhz), each on its own: 0 asks for nothing and releases that clock if
//     this game holds it or a session before this one left it set (the flag file beside the settings says so);
//   - Performance mode (switch_performance_mode, the game menu's row): CPU 1785 and GPU 921 MHz while on, over the
//     keys; off: back to the keys (stock by default). The renderer drops MSAA while PerformanceActive().
// The battery is read first: under 30 % without a charger that gives enough power nothing is asked for and what is held
// is released (kPerformanceRefusedBattery; after a refusal 35 % is needed, so the mode does not flap at the limit).
// Released when the game exits cleanly; after a game closed from HOME the next start releases what its keys do not ask.
// At start (once): the flag file's path, the keys and the mode as the settings have them. Applies them.
// test_battery (switch_overclock_test_battery, a test's): 0 the console's battery; P: taken as P % with no charger
// from the start; -P: the same from the first reading after the start (the refusal while playing).
void Configure(const char* flag_path, unsigned cpu_key_mhz, unsigned gpu_key_mhz, bool performance_mode,
               int test_battery);
// The mode from now on (the game menu); applied before it returns.
void SetPerformanceMode(bool on);
int GetPerformanceState();
inline bool PerformanceActive() { return GetPerformanceState() == kPerformanceOn; }
// Once per second (switch_perf.cpp): while an overclock is wanted, the battery again every 60 s.
void Poll();

#else

inline void FollowMode(bool, bool) {}
inline void Enable(bool) {}
inline int GetPerformanceState() { return 0; }
inline bool PerformanceActive() { return false; }

#endif  // REX_PLATFORM_SWITCH

}  // namespace rex::ui::switch_sysclk

#endif  // REX_UI_SWITCH_SYSCLK_H_
