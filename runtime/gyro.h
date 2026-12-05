#pragma once
// Gyro aiming in the running game: the settings from .env (MW2_GYRO...,
// docs/switches.md), the sensor's samples turned into degrees by
// gyro_look.h, and the degrees handed to the title's view by the hook of
// mouse_look.h, which scales them by the sight's zoom and adds them to the
// angles beside the stick. The Switch's sensor is read by runtime/switch/
// gyro_switch.cpp; a PC run is fed by the diagnostic script below.
#include "gyro_look.h"

#include <chrono>
#include <cstddef>

namespace gyro
{
    // The settings, read once (and said in the log).
    const gyro_look::Settings& Configuration();
    // Whether gyro aiming is on at all: the setting is not Off.
    bool On();

    // The first player's left trigger as the title's poll last saw it: the
    // sights are up, or coming up. What "only while aiming" waits for.
    void NoteAiming(bool aiming);

    // The sensor is another one, or was away: nothing kept of the last is
    // this one's. `style` says which it is now.
    void Restart(gyro_look::Style style);

    // New samples from the sensor of `style`, oldest first. The turn they
    // make goes to the title's view if the title is working one out; in a
    // menu, or between levels, it is dropped.
    void Feed(gyro_look::Style style, const gyro_look::Sample* samples, size_t count);

    // For tests on a PC (kernel/input.cpp's script entry `gyro`): from `at`
    // seconds after `epoch` for `held` seconds the sensor reads `gyroDegrees`
    // (degrees a second, about its own axes) and `accel` (G, the direction
    // gravity pulls); in between it reads no turn, with the last entry's
    // gravity. The first entry starts a thread that gives the engine 200
    // samples a second, as the console does. MW2_GYRO_STYLE (handheld, joycon,
    // pro) says which style they stand for, MW2_GYRO_NOISE=<degrees a second>
    // [,<x>/<y>/<z>] adds noise and a bias to the gyroscope. Nothing in a
    // build without diagnostics.
    void AddTestReading(std::chrono::steady_clock::time_point epoch, double at, double held,
                        const float gyroDegrees[3], const float accel[3]);
}
