// Gyro aiming in the running game (gyro.h): the settings, the engine of
// gyro_look.h behind one lock, and the turn it makes handed to the title's
// view by mouse_look.h -- the hook the Android port has on
// AimAssist_UpdateGamePadInput, which adds an angle to the view's two angles
// scaled by the sight's zoom, beside what the stick does.
//
// Where the title is not working a view out (a menu, a level loading) the
// turn is dropped: the Android port's finger becomes a stick there, as the
// mouse does, and a console turned in the hand must not move a menu.
#include "gyro.h"

#include "diagnostics.h"
#include "env.h"
#include "log.h"
#include "mouse_look.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace
{
    using Clock = std::chrono::steady_clock;
    using gyro_look::Sample;
    using gyro_look::Style;
    using gyro_look::Turn;

    struct
    {
        std::mutex lock;
        gyro_look::Engine engine;
        Style style = Style::None;
        std::atomic<bool> aiming{ false };
        uint64_t fed = 0;
    } g;

    long long Nanoseconds(Clock::time_point when)
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(when.time_since_epoch()).count();
    }

    const char* ModeName(gyro_look::Mode mode)
    {
        switch (mode)
        {
        case gyro_look::Mode::Always: return "always";
        case gyro_look::Mode::WhileAiming: return "only while aiming (the left trigger held)";
        default: return "off";
        }
    }
}

const gyro_look::Settings& gyro::Configuration()
{
    static const gyro_look::Settings settings = [] {
        const gyro_look::Settings s = gyro_look::Read([](const char* name) { return env::Text(name); });
        if (!s.recognised)
            LOGW("gyro: MW2_GYRO=%s is not a mode (off, always, aim): gyro aiming stays off", env::Text("MW2_GYRO"));
        g.engine.Configure(s);
        LOGI("gyro: %s, sensitivity %.2f, left and right %s, up and down %s, dead band %.2f degrees a second, drift %s",
             ModeName(s.mode), double(s.sensitivity), s.invertRight ? "turned round" : "as they are",
             s.invertDown ? "turned round" : "as they are", double(s.deadBand),
             s.learnBias ? "learned at rest" : "not learned");
        return s;
    }();
    return settings;
}

bool gyro::On() { return Configuration().mode != gyro_look::Mode::Off; }

void gyro::NoteAiming(bool aiming) { g.aiming.store(aiming, std::memory_order_relaxed); }

void gyro::Restart(Style style)
{
    if (!On()) return;
    std::lock_guard lock(g.lock);
    g.engine.Reset();
    g.style = style;
}

void gyro::Feed(Style style, const Sample* samples, size_t count)
{
    if (count == 0 || !On()) return;
    Turn sum;
    {
        std::lock_guard lock(g.lock);
        if (style != g.style)
        {
            g.engine.Reset();
            g.style = style;
        }
        const bool aiming = g.aiming.load(std::memory_order_relaxed);
        for (size_t i = 0; i < count; i++)
        {
            const Turn turn = g.engine.Feed(style, samples[i], aiming);
            sum.right += turn.right;
            sum.down += turn.down;
        }
        g.fed += count;
    }
    if (sum.right == 0.0f && sum.down == 0.0f) return;
    // Only a title that is working its view out takes a turn: in a menu what
    // the hand did is not the view's.
    if (!mouse_look::Taking()) return;
    mouse_look::TurnExactly(sum.right, sum.down, Nanoseconds(Clock::now()));
}

// ---- the script's sensor, for runs on a PC -----------------------------------
namespace
{
    struct Reading
    {
        Clock::time_point from, until;
        float gyro[3];      // revolutions a second
        float accel[3];
    };
    std::mutex g_testLock;
    std::vector<Reading> g_readings;
    bool g_testStarted = false;

    Style TestStyle()
    {
        const char* text = env::Text("MW2_GYRO_STYLE");
        if (text && (text[0] == 'p' || text[0] == 'P')) return Style::ProController;
        if (text && (text[0] == 'j' || text[0] == 'J')) return Style::JoyConPair;
        return Style::Handheld;
    }

    // Normally distributed, from a xorshift: the same noise every run.
    struct Noise
    {
        uint64_t state = 0x9E3779B97F4A7C15ull;
        double Uniform()
        {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            return double(state >> 11) * (1.0 / 9007199254740992.0);
        }
        double Gauss()
        {
            const double a = std::max(Uniform(), 1e-12), b = Uniform();
            return std::sqrt(-2.0 * std::log(a)) * std::cos(6.283185307179586 * b);
        }
    };

    void TestFeeder()
    {
        const Style style = TestStyle();
        // MW2_GYRO_NOISE=<sigma>[,<x>/<y>/<z>]: degrees a second of noise on every
        // axis of the gyroscope, and a bias on each.
        double sigma = 0.0;
        float bias[3] = {};
        if (const char* text = env::Text("MW2_GYRO_NOISE"))
        {
            float x = 0, y = 0, z = 0;
            sigma = std::atof(text);
            if (const char* comma = std::strchr(text, ','))
                std::sscanf(comma + 1, "%f/%f/%f", &x, &y, &z);
            bias[0] = x;
            bias[1] = y;
            bias[2] = z;
        }
        LOGI("gyro: the input script's readings, as %s, at 200 samples a second%s", gyro_look::Name(style),
             sigma > 0.0 || bias[0] != 0.0f || bias[1] != 0.0f || bias[2] != 0.0f ? ", with noise and a bias" : "");
        constexpr auto kStep = std::chrono::milliseconds(5);
        constexpr int kBatch = 4;
        Noise noise;
        float rest[3] = { 0.0f, -1.0f, 0.0f };      // upright in front of the player, until an entry says otherwise
        auto next = Clock::now();
        std::vector<Sample> batch;
        for (;;)
        {
            next += kStep * kBatch;
            std::this_thread::sleep_until(next);
            batch.clear();
            for (int k = 0; k < kBatch; k++)
            {
                const auto at = next - kStep * (kBatch - 1 - k);
                Sample sample;
                sample.seconds = 0.005;
                std::memcpy(sample.accel, rest, sizeof rest);
                {
                    std::lock_guard lock(g_testLock);
                    for (const Reading& reading : g_readings)
                    {
                        if (at < reading.from) continue;
                        // Gravity stays where the last entry that began left it.
                        std::memcpy(rest, reading.accel, sizeof rest);
                        std::memcpy(sample.accel, reading.accel, sizeof rest);
                        if (at < reading.until) std::memcpy(sample.gyro, reading.gyro, sizeof sample.gyro);
                    }
                }
                if (sigma > 0.0 || bias[0] != 0.0f || bias[1] != 0.0f || bias[2] != 0.0f)
                {
                    for (int i = 0; i < 3; i++)
                    {
                        sample.gyro[i] += float((bias[i] + sigma * noise.Gauss()) / gyro_look::kDegrees);
                        sample.accel[i] += float(0.001 * noise.Gauss());
                    }
                }
                batch.push_back(sample);
            }
            gyro::Feed(style, batch.data(), batch.size());
        }
    }
}

void gyro::AddTestReading(Clock::time_point epoch, double at, double held, const float gyroDegrees[3],
                          const float accel[3])
{
    if constexpr (!diag::kOn) return;
    if (!On())
    {
        static bool said = false;
        if (!std::exchange(said, true)) LOGW("gyro: the input script has a gyro entry and MW2_GYRO is off: it is not read");
        return;
    }
    Reading reading;
    reading.from = epoch + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(at));
    reading.until = epoch + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(at + held));
    for (int i = 0; i < 3; i++)
    {
        reading.gyro[i] = gyroDegrees[i] / gyro_look::kDegrees;
        reading.accel[i] = accel[i];
    }
    bool start = false;
    {
        std::lock_guard lock(g_testLock);
        g_readings.push_back(reading);
        start = !std::exchange(g_testStarted, true);
    }
    if (start) std::thread(TestFeeder).detach();
}
