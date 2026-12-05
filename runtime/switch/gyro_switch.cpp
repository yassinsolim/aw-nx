// horizon::input::StartGyro and StopGyro: the Switch's six-axis sensor, read
// for gyro aiming. What its numbers mean, and how they become a turn of the
// view, is gyro_look.h; the settings and the hand-over to the title are
// gyro.h.
//
// One thread reads it, every 8 ms. The sensor keeps its last 17 states, 5 ms
// each, so a thread late by tens of milliseconds loses nothing, and the view
// is handed the turn as it happens instead of at the title's next poll of the
// pad. It reads the console's own sensor in handheld, a Pro Controller's, or
// the right Joy-Con's of a pair, goes over to another when the style
// changes, and starts the sensor again when the game comes back from the HOME
// menu or the sensor stops giving states (a controller that came back).
#include "horizon.h"

#include "../env.h"
#include "../gyro.h"
#include "../log.h"
#include "../platform.h"

#ifdef MW2_SWITCH2

// Not tried there: the Switch 2 is a different set of controllers and a
// different system under the same homebrew.
void horizon::input::StartGyro()
{
    if (gyro::On()) LOGW("gyro: this is the Switch 2 build, which does not read the sensor: gyro aiming does nothing");
}

void horizon::input::StopGyro() {}

#else

#include <switch.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <utility>

namespace
{
    using Clock = std::chrono::steady_clock;
    using gyro_look::Style;

    // gyro_look.h keeps its own copy of libnx's style bits, so that its
    // choice can be tested on a PC; the build stops if they are not the header's.
    static_assert(gyro_look::kTagFullKey == HidNpadStyleTag_NpadFullKey, "libnx's style bits are not gyro_look.h's");
    static_assert(gyro_look::kTagHandheld == HidNpadStyleTag_NpadHandheld, "libnx's style bits are not gyro_look.h's");
    static_assert(gyro_look::kTagJoyDual == HidNpadStyleTag_NpadJoyDual, "libnx's style bits are not gyro_look.h's");
    static_assert(gyro_look::kTagJoyLeft == HidNpadStyleTag_NpadJoyLeft, "libnx's style bits are not gyro_look.h's");
    static_assert(gyro_look::kTagJoyRight == HidNpadStyleTag_NpadJoyRight, "libnx's style bits are not gyro_look.h's");

    // The sensor that is started, for the thread's changes of it and for the
    // way out's stop, which does not wait long for a thread that may be in
    // the middle of one.
    std::timed_mutex g_lock;
    HidSixAxisSensorHandle g_handle{};
    bool g_started = false;
    std::atomic<bool> g_ending{ false };

    bool Begin(HidSixAxisSensorHandle handle)
    {
        std::lock_guard lock(g_lock);
        if (g_ending.load(std::memory_order_relaxed)) return false;
        const Result started = hidStartSixAxisSensor(handle);
        if (R_FAILED(started))
        {
            LOGW("gyro: the sensor would not start (result %08X)", unsigned(started));
            return false;
        }
        // The system zeroes a sensor it finds lying still, as tightly as it
        // does: a steady aim is what this is for.
        const Result drift = hidSetGyroscopeZeroDriftMode(handle, HidGyroscopeZeroDriftMode_Tight);
        g_handle = handle;
        g_started = true;
        LOGI("gyro: the sensor is started, zero drift mode %s", R_SUCCEEDED(drift) ? "tight" : "left as it was");
        return true;
    }

    void End(bool onTheWayOut)
    {
        std::unique_lock lock(g_lock, std::defer_lock);
        if (onTheWayOut)
        {
            // The process ends meanwhile, and takes the sensor with it.
            if (!lock.try_lock_for(std::chrono::milliseconds(300))) return;
        }
        else
            lock.lock();
        if (!g_started) return;
        g_started = false;
        hidResetGyroscopeZeroDriftMode(g_handle);
        hidStopSixAxisSensor(g_handle);
    }

    bool HandleFor(Style style, HidSixAxisSensorHandle& handle)
    {
        switch (style)
        {
        case Style::Handheld:
            return R_SUCCEEDED(hidGetSixAxisSensorHandles(&handle, 1, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld));
        case Style::ProController:
            return R_SUCCEEDED(hidGetSixAxisSensorHandles(&handle, 1, HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey));
        case Style::JoyConPair:
        {
            // Two handles for a pair, the left Joy-Con's first: the right one is the aiming hand's.
            HidSixAxisSensorHandle pair[2]{};
            if (R_FAILED(hidGetSixAxisSensorHandles(pair, 2, HidNpadIdType_No1, HidNpadStyleTag_NpadJoyDual))) return false;
            handle = pair[1];
            return true;
        }
        default:
            return false;
        }
    }

    // A button or a stick of a controller in use (not a stick's rest).
    bool Used(const HidNpadCommonState& state)
    {
        constexpr s32 kStick = 12000;   // of 32767
        return state.buttons != 0 || std::abs(state.analog_stick_l.x) > kStick || std::abs(state.analog_stick_l.y) > kStick ||
               std::abs(state.analog_stick_r.x) > kStick || std::abs(state.analog_stick_r.y) > kStick;
    }

    double SecondsSince(bool ever, Clock::time_point then, Clock::time_point now)
    {
        return ever ? std::chrono::duration<double>(now - then).count() : 1e9;
    }

    void Loop(void*)
    {
        using namespace std::chrono_literals;
        // MW2_GYRO_LOG=1: what the sensor reads, once a second, for finding out which way
        // its axes point (docs/switches.md).
        const bool logReadings = env::Flag("MW2_GYRO_LOG");
        Style style = Style::None;
        HidSixAxisSensorHandle handle{};
        bool haveHandle = false, started = false, focused = true, usedHandheldEver = false, usedPadEver = false;
        bool saidSingle = false;
        uint64_t last = 0;
        unsigned restarts = 0;
        Clock::time_point lastState = Clock::now(), nextStart = lastState, usedHandheld = lastState, usedPad = lastState,
                          nextReading = lastState;
        gyro_look::Sample latest;

        while (!g_ending.load(std::memory_order_relaxed))
        {
            std::this_thread::sleep_for(8ms);
            const Clock::time_point now = Clock::now();
            // Behind the HOME menu the system does not give the game its controllers.
            if (!horizon::InFocus())
            {
                focused = false;
                continue;
            }

            // What is held: which controllers are there, and which was used last.
            const u32 handheldStyles = hidGetNpadStyleSet(HidNpadIdType_Handheld);
            const u32 padStyles = hidGetNpadStyleSet(HidNpadIdType_No1);
            bool rightConnected = false;
            HidNpadCommonState pad;
            if ((handheldStyles & HidNpadStyleTag_NpadHandheld) && hidGetNpadStatesHandheld(HidNpadIdType_Handheld, &pad, 1) &&
                Used(pad))
            {
                usedHandheld = now;
                usedHandheldEver = true;
            }
            if ((padStyles & HidNpadStyleTag_NpadFullKey) && hidGetNpadStatesFullKey(HidNpadIdType_No1, &pad, 1) && Used(pad))
            {
                usedPad = now;
                usedPadEver = true;
            }
            if ((padStyles & HidNpadStyleTag_NpadJoyDual) && hidGetNpadStatesJoyDual(HidNpadIdType_No1, &pad, 1))
            {
                rightConnected = (pad.attributes & HidNpadAttribute_IsRightConnected) != 0;
                if (Used(pad))
                {
                    usedPad = now;
                    usedPadEver = true;
                }
            }
            const Style wanted = gyro_look::Choose(handheldStyles, padStyles, rightConnected, style,
                                                   SecondsSince(usedHandheldEver, usedHandheld, now),
                                                   SecondsSince(usedPadEver, usedPad, now));

            if (wanted != style)
            {
                End(false);
                style = wanted;
                started = false;
                haveHandle = false;
                last = 0;
                nextStart = now;
                gyro::Restart(style);
                if (style == Style::None)
                {
                    const bool single = (padStyles & (HidNpadStyleTag_NpadJoyLeft | HidNpadStyleTag_NpadJoyRight)) != 0;
                    if (single && !std::exchange(saidSingle, true))
                        LOGI("gyro: a single Joy-Con is held sideways, which is not read; a Pro Controller, a pair or the console in handheld are");
                    else if (!single)
                        LOGI("gyro: no controller to read");
                }
                else
                {
                    haveHandle = HandleFor(style, handle);
                    LOGI("gyro: reading %s%s", gyro_look::Name(style), haveHandle ? "" : " (no handle for it: tried again in two seconds)");
                }
            }
            else if (!focused)
            {
                // Back from the HOME menu: the system may have stopped the sensor meanwhile,
                // and what was kept of the turn is not this one's.
                if (style != Style::None)
                {
                    started = false;
                    last = 0;
                    nextStart = now;
                    gyro::Restart(style);
                }
            }
            focused = true;
            if (style == Style::None) continue;

            if (!haveHandle)
            {
                if (now < nextStart) continue;
                nextStart = now + 2s;
                haveHandle = HandleFor(style, handle);
                if (!haveHandle) continue;
            }
            if (!started)
            {
                if (now < nextStart) continue;
                // Not again for a moment whether it went well or not: it is a call to the system.
                nextStart = now + 2s;
                started = Begin(handle);
                lastState = now;
                last = 0;
                if (started && restarts++ < 8) LOGI("gyro: started %s (start %u)", gyro_look::Name(style), restarts);
                if (!started) continue;
            }

            HidSixAxisSensorState states[17];
            const size_t total = hidGetSixAxisSensorStates(handle, states, 17);
            gyro_look::State ring[17];
            for (size_t i = 0; i < total; i++)
            {
                const HidSixAxisSensorState& in = states[i];
                gyro_look::State& out = ring[i];
                out.number = in.sampling_number;
                out.nanoseconds = in.delta_time;
                out.gyro[0] = in.angular_velocity.x;
                out.gyro[1] = in.angular_velocity.y;
                out.gyro[2] = in.angular_velocity.z;
                out.accel[0] = in.acceleration.x;
                out.accel[1] = in.acceleration.y;
                out.accel[2] = in.acceleration.z;
                out.connected = (in.attributes & HidSixAxisSensorAttribute_IsConnected) != 0;
            }
            gyro_look::Sample batch[17];
            size_t count = 0;
            gyro_look::Fresh(ring, total, last, [&](const gyro_look::State& state) {
                if (!state.connected || count >= 17) return;
                gyro_look::Sample& sample = batch[count++];
                sample.seconds = gyro_look::Seconds(state);
                for (int i = 0; i < 3; i++)
                {
                    sample.gyro[i] = state.gyro[i];
                    sample.accel[i] = state.accel[i];
                }
            });
            if (count > 0)
            {
                lastState = now;
                latest = batch[count - 1];
                gyro::Feed(style, batch, count);
            }
            else if (now - lastState > 1s)
            {
                // A sensor that was started and gives nothing: a controller that came back, or
                // a system that stopped it. Once more from the start.
                if (restarts < 8) LOGI("gyro: no new state from %s for a second: starting the sensor again", gyro_look::Name(style));
                started = false;
                lastState = now;
                nextStart = now;
            }
            if (logReadings && now >= nextReading)
            {
                nextReading = now + 1s;
                LOGI("gyro: %s reads acceleration %.3f %.3f %.3f G (the way gravity pulls), turn %.1f %.1f %.1f degrees a second",
                     gyro_look::Name(style), double(latest.accel[0]), double(latest.accel[1]), double(latest.accel[2]),
                     double(latest.gyro[0] * gyro_look::kDegrees), double(latest.gyro[1] * gyro_look::kDegrees),
                     double(latest.gyro[2] * gyro_look::kDegrees));
            }
        }
    }
}

void horizon::input::StartGyro()
{
    // Off, nothing is asked of the system: no thread, no sensor started.
    if (!gyro::On()) return;
    static std::once_flag once;
    std::call_once(once, [] {
        if (!platform::StartThread(&Loop, nullptr, 64 * 1024, "gyro")) LOGE("gyro: the thread that reads the sensor could not be started");
    });
}

void horizon::input::StopGyro()
{
    g_ending.store(true, std::memory_order_relaxed);
    End(true);
}

#endif  // MW2_SWITCH2
