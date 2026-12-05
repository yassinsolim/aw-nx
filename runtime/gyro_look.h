#pragma once
// Gyro aiming's arithmetic: what the Switch's six-axis sensor says, as a turn
// of the view. Nothing here knows libnx or the game; runtime/switch/
// gyro_switch.cpp reads the sensor and runtime/gyro.cpp hands the turn to the
// title's view (mouse_look.h), and tests/gyro_look_test.cpp checks this file
// on a PC against a console made of the frame below.
//
// The model is the Android port's (android/.../GyroInput.kt, TouchLook.kt's
// GyroLook): off to begin with; always, or only while Aim is held; a
// sensitivity of its own (degrees of view for a degree the controller turns);
// each axis can be turned round on its own; sideways as a compass needle
// turns, up and down by tipping the top edge. The turn is added to the
// view's angles on top of the stick, scaled by the sight's zoom, by the hook
// the Android port has on the title's AimAssist_UpdateGamePadInput. The phone
// gives an attitude and GyroLook differences two of them; the console gives
// a rate, so the rate is integrated for the time of each sample.
//
// ---- THE FRAME, AND WHY EVERY SIGN BELOW IS WHAT IT IS ----------------------
// libnx documents none of this: hid.h says "Acceleration", "AngularVelocity",
// "Angle" and "Direction" and no more. The frame is the one the Switch's
// emulators and SDL's Switch driver reproduce for the games that read it
// (yuzu's SDL and Joy-Con drivers, Ryujinx's NpadController and
// MotionInput, SDL_hidapi_switch.c, Linux's hid-nintendo.c, NX2Saria's
// input_motion_axes, mGBA's switch/main.c; each agrees with the others), and
// it is the same for the console in handheld, a Joy-Con of a pair and a Pro
// Controller, in the hold each is made for:
//
//   x  to the right of the screen (a Pro Controller's or a Joy-Con's right),
//   y  to the top edge (the screen's top; the Pro Controller's shoulder
//      buttons; a Joy-Con's stick end or its + end),
//   z  out of the face (out of the screen, the buttons, the sticks),
//
// a right-handed frame; the angular velocity is in revolutions a second and
// follows the right-hand rule (a turn is positive when it looks counter-
// clockwise from the positive end of its axis); the acceleration is in G and
// is the direction gravity pulls, the opposite sign of an Android
// accelerometer's: flat on a table, face up, it reads (0, 0, -1); held
// upright in front of the player, the screen towards them, (0, -1, 0).
//
// From that: a turn to the right is clockwise seen from above, a rotation
// about the direction gravity pulls, so its rate is the angular velocity's
// part along the direction the accelerometer reads (positive); looking up is
// the top edge coming towards the player, a rotation about +x (positive).
//
// These signs are DERIVED from those sources, not seen on a console. What
// would turn them round is one of: the console's own sensor in handheld
// reported another way than a controller's, or the accelerometer's sign. The
// launcher's two Gyro rows turn the two outputs round without touching the
// code, and CONSOLE-AB.md says how to see in half a minute which one.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace gyro_look
{
    // ---- what is read ---------------------------------------------------------
    enum class Style : uint8_t
    {
        None,
        Handheld,       // the console's own sensor
        JoyConPair,     // the right Joy-Con of a pair, the aiming hand
        ProController,
    };

    inline const char* Name(Style style)
    {
        switch (style)
        {
        case Style::Handheld: return "the console in handheld";
        case Style::JoyConPair: return "the right Joy-Con";
        case Style::ProController: return "the Pro Controller";
        default: return "nothing";
        }
    }

    // libnx's HidNpadStyleTag bits (hid.h), which switch/gyro_switch.cpp checks
    // against the header it is built with.
    inline constexpr uint32_t kTagFullKey = 1u << 0;
    inline constexpr uint32_t kTagHandheld = 1u << 1;
    inline constexpr uint32_t kTagJoyDual = 1u << 2;
    inline constexpr uint32_t kTagJoyLeft = 1u << 3;
    inline constexpr uint32_t kTagJoyRight = 1u << 4;

    // What player one aims with. The console in handheld, or the first
    // controller -- a Pro Controller, else a pair's right Joy-Con
    // (`rightConnected`: that half is there) -- whichever is there; and if
    // both are, the one whose buttons or sticks were used last, because a
    // console docked with its Joy-Cons still on is "in handheld", and the
    // hand on a Pro Controller is not turning the console. `idleHandheld` and
    // `idlePad` are the seconds since each was used (large for never), and
    // with neither used, or both just now, the one `current` names stays.
    // A single Joy-Con is held sideways, which the console reports in
    // another frame: it is not read.
    inline Style Choose(uint32_t handheldStyles, uint32_t padStyles, bool rightConnected,
                        Style current = Style::None, double idleHandheld = 1e9, double idlePad = 1e9)
    {
        Style pad = Style::None;
        if (padStyles & kTagFullKey) pad = Style::ProController;
        else if ((padStyles & kTagJoyDual) && rightConnected) pad = Style::JoyConPair;
        if (!(handheldStyles & kTagHandheld)) return pad;
        if (pad == Style::None) return Style::Handheld;
        if (idleHandheld < idlePad) return Style::Handheld;
        if (idlePad < idleHandheld) return pad;
        return current == Style::Handheld ? Style::Handheld : pad;
    }

    // ---- the settings -----------------------------------------------------------
    enum class Mode : uint8_t
    {
        Off,
        Always,
        WhileAiming,    // while the left trigger is held, as the Android port's Aim
    };

    inline constexpr float kLeastSensitivity = 0.25f, kMostSensitivity = 4.0f;
    inline constexpr float kMostDeadBand = 5.0f;

    struct Settings
    {
        Mode mode = Mode::Off;
        float sensitivity = 1.0f;       // degrees of view for a degree the controller turns
        bool invertRight = false;       // left and right turned round
        bool invertDown = false;        // up and down turned round
        float deadBand = 1.0f;          // degrees a second under which a turn is scaled towards none
        bool learnBias = true;          // the sensor's drift at rest learned and taken off
        bool recognised = true;         // false: the mode asked for is not one (and gyro is off)
    };

    namespace detail
    {
        inline bool Same(const char* a, const char* b)
        {
            for (; *a && *b; ++a, ++b)
                if (std::tolower(static_cast<unsigned char>(*a)) != std::tolower(static_cast<unsigned char>(*b)))
                    return false;
            return *a == *b;
        }
        inline bool On(const char* value) { return value && *value && !(value[0] == '0' && value[1] == 0); }
        inline float Number(const char* text, float fallback, float least, float most)
        {
            if (!text || !*text) return fallback;
            char* end = nullptr;
            const float value = std::strtof(text, &end);
            if (end == text || !std::isfinite(value)) return fallback;
            return std::min(std::max(value, least), most);
        }
    }

    // The settings as .env gives them (docs/switches.md): MW2_GYRO ("", off,
    // always, aim), MW2_GYRO_SENSITIVITY, MW2_GYRO_INVERT_X, MW2_GYRO_INVERT_Y,
    // MW2_GYRO_DEADBAND, MW2_GYRO_BIAS. `get` gives a name's value, or null.
    template <class Get>
    Settings Read(Get&& get)
    {
        Settings s;
        const char* mode = get("MW2_GYRO");
        if (!mode || !*mode || detail::Same(mode, "0") || detail::Same(mode, "off") ||
            detail::Same(mode, "no") || detail::Same(mode, "false"))
            s.mode = Mode::Off;
        else if (detail::Same(mode, "1") || detail::Same(mode, "always") || detail::Same(mode, "on") ||
                 detail::Same(mode, "yes") || detail::Same(mode, "true"))
            s.mode = Mode::Always;
        else if (detail::Same(mode, "2") || detail::Same(mode, "aim") || detail::Same(mode, "aiming") ||
                 detail::Same(mode, "ads") || detail::Same(mode, "sights"))
            s.mode = Mode::WhileAiming;
        else
            s.recognised = false;
        s.sensitivity = detail::Number(get("MW2_GYRO_SENSITIVITY"), 1.0f, kLeastSensitivity, kMostSensitivity);
        s.invertRight = detail::On(get("MW2_GYRO_INVERT_X"));
        s.invertDown = detail::On(get("MW2_GYRO_INVERT_Y"));
        s.deadBand = detail::Number(get("MW2_GYRO_DEADBAND"), 1.0f, 0.0f, kMostDeadBand);
        const char* bias = get("MW2_GYRO_BIAS");
        s.learnBias = !(bias && *bias && bias[0] == '0' && bias[1] == 0);
        return s;
    }

    // ---- one reading of the sensor ----------------------------------------------
    struct Sample
    {
        double seconds = 0;         // since the sample before it
        float gyro[3] = {};         // revolutions a second, the frame above
        float accel[3] = {};        // G, the direction gravity pulls
    };

    struct Turn
    {
        float right = 0, down = 0;  // degrees, as the view's hook takes them
    };

    inline constexpr float kDegrees = 360.0f;   // of a revolution

    namespace detail
    {
        inline float Dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
        inline float Length(const float* a) { return std::sqrt(Dot(a, a)); }
        inline bool Finite(const float* a) { return std::isfinite(a[0]) && std::isfinite(a[1]) && std::isfinite(a[2]); }
        inline void Cross(const float* a, const float* b, float* out)
        {
            out[0] = a[1] * b[2] - a[2] * b[1];
            out[1] = a[2] * b[0] - a[0] * b[2];
            out[2] = a[0] * b[1] - a[1] * b[0];
        }
        inline void Unit(float* a)
        {
            const float length = Length(a);
            if (length > 0.0f) for (int i = 0; i < 3; i++) a[i] /= length;
        }
    }

    // What turns each style's numbers into the frame above. The console
    // reports all three in that frame, so each is the identity; the table is
    // where a style that turns out to differ is written down, with the rows
    // of a signed permutation (a controller turned a quarter, or mirrored).
    struct Frame
    {
        int8_t row[3][3];
    };
    inline constexpr Frame kFrames[4] = {
        { { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } } },     // None
        { { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } } },     // Handheld
        { { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } } },     // JoyConPair, the right Joy-Con
        { { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } } },     // ProController
    };

    inline void ToFrame(Style style, const float* in, float* out)
    {
        const Frame& frame = kFrames[static_cast<size_t>(style) & 3];
        for (int i = 0; i < 3; i++)
            out[i] = float(frame.row[i][0]) * in[0] + float(frame.row[i][1]) * in[1] + float(frame.row[i][2]) * in[2];
    }

    // THE MAPPING. `gyro` is the angular velocity in revolutions a second and
    // `gravity` the direction gravity pulls, as the sensor reports them in
    // this style's own axes; gravity need not be a unit. The turn comes out
    // in degrees a second, to the right and downwards.
    //
    //   right: the part of the angular velocity along the direction gravity
    //          pulls. A turn clockwise seen from above (to the right) has its
    //          angular velocity pointing down, so it is positive; held flat
    //          or upright or between, it is the same turn.
    //   down:  minus the part about the screen's own left-to-right axis, +x,
    //          which tipping the top edge towards the player (looking up)
    //          turns positively. Its horizontal part, so that a console held
    //          a little rolled over does not add the sideways turn to it.
    inline void Rates(Style style, const float gyro[3], const float gravity[3], float& right, float& down)
    {
        float w[3], g[3];
        ToFrame(style, gyro, w);
        ToFrame(style, gravity, g);
        detail::Unit(g);
        right = kDegrees * detail::Dot(w, g);
        // The screen's left-to-right axis with what lies along "up" taken out;
        // a console rolled right over (its x axis nearly vertical) has none,
        // and its own axis is used as it is.
        float across[3] = { 1.0f, 0.0f, 0.0f };
        const float along = -g[0];      // x . up
        const float rest = 1.0f - along * along;
        if (rest > 0.05f)
        {
            across[0] = 1.0f + along * g[0];            // x - (x . up) up, with up = -g
            across[1] = along * g[1];
            across[2] = along * g[2];
            const float scale = 1.0f / std::sqrt(rest);
            for (float& value : across) value *= scale;
        }
        down = -kDegrees * detail::Dot(w, across);
    }

    // ---- the engine -----------------------------------------------------------------
    //
    // Gravity's direction is kept by the gyroscope between the accelerometer's
    // readings (a hand's own acceleration is not gravity, and the readings
    // are not trusted far from one G), the sensor's drift at rest is learned
    // and taken off, and what is left under a degree a second is scaled
    // towards none, as the Android port does: a console lying still does not
    // creep, and a slow deliberate turn is still followed.
    //
    // What counts as rest is held to what the dead band holds already: a rate
    // under a degree a second with the accelerometer not moving. A slow turn
    // about the way gravity pulls is not seen by the accelerometer, so
    // anything more generous than that would learn a player's slow, steady
    // aim along a distant target as drift and stop following it. So a bias
    // over a degree a second is not learned either, and not taken for rest.
    class Engine
    {
    public:
        static constexpr float kTrustLow = 0.75f, kTrustHigh = 1.25f;   // G, for correcting gravity
        static constexpr double kGravitySeconds = 1.0;                  // its time constant
        static constexpr double kSmoothSeconds = 0.25;                  // the gyroscope averaged for rest
        static constexpr float kRestLow = 0.90f, kRestHigh = 1.10f;     // G, for being at rest
        static constexpr float kRestRate = 1.0f;                        // degrees a second
        static constexpr float kRestMove = 0.01f;                       // G the reading may wander
        static constexpr double kRestSeconds = 0.5, kBiasSeconds = 1.5;
        static constexpr float kMostBias = 1.0f;                        // degrees a second
        static constexpr float kGlitch = 3000.0f;                       // degrees a second: not a hand

        void Configure(const Settings& settings) { settings_ = settings; }
        const Settings& Config() const { return settings_; }

        // The sensor is another, or was away: nothing of what was kept is its.
        void Reset(bool keepBias = false)
        {
            haveGravity_ = false;
            rest_ = 0.0;
            haveSmooth_ = false;
            if (!keepBias) std::memset(bias_, 0, sizeof bias_);
        }

        // One sample's turn in degrees: nothing while the setting is off, or
        // while only aiming is asked for and `aiming` is not so. What is kept
        // goes on being kept either way, so a turn does not begin from a
        // gravity or a bias that stood still while it was held back.
        Turn Feed(Style style, const Sample& sample, bool aiming)
        {
            if (!(sample.seconds > 0.0 && sample.seconds <= 0.1)) return {};
            if (!detail::Finite(sample.gyro) || !detail::Finite(sample.accel)) return {};
            samples_++;
            float gyro[3], accel[3];
            ToFrame(style, sample.gyro, gyro);
            ToFrame(style, sample.accel, accel);
            const float length = detail::Length(accel);
            Gravity(gyro, accel, length, sample.seconds);
            if (settings_.learnBias) LearnBias(gyro, accel, length, sample.seconds);
            else std::memset(bias_, 0, sizeof bias_);
            if (!haveGravity_) return {};

            float corrected[3];
            for (int i = 0; i < 3; i++) corrected[i] = gyro[i] - bias_[i];
            // Not a hand's: a sensor starting again, a state nobody wrote.
            if (kDegrees * detail::Length(corrected) > kGlitch) { glitches_++; return {}; }
            float right = 0.0f, down = 0.0f;
            // Already in the frame: the identity's style does not turn it again.
            Rates(Style::None, corrected, gravity_, right, down);
            const float rate = std::hypot(right, down);
            // Under the band: scaled towards none, continuously at its edge.
            if (settings_.deadBand > 0.0f && rate < settings_.deadBand)
            {
                const float keep = rate / settings_.deadBand;
                right *= keep;
                down *= keep;
            }
            if (settings_.mode == Mode::Off || (settings_.mode == Mode::WhileAiming && !aiming)) return {};
            const float scale = settings_.sensitivity * float(sample.seconds);
            Turn turn;
            turn.right = (settings_.invertRight ? -right : right) * scale;
            turn.down = (settings_.invertDown ? -down : down) * scale;
            return turn;
        }

        bool HasGravity() const { return haveGravity_; }
        const float* GravityDirection() const { return gravity_; }
        // The learned drift, in degrees a second on each axis.
        void Bias(float out[3]) const { for (int i = 0; i < 3; i++) out[i] = bias_[i] * kDegrees; }
        bool AtRest() const { return rest_ >= kRestSeconds; }
        uint64_t Samples() const { return samples_; }
        uint64_t Glitches() const { return glitches_; }

    private:
        // The gyroscope carries gravity's direction on, as a vector the world
        // holds still seen from a body that turns, and the accelerometer
        // draws it back when it reads about one G.
        void Gravity(const float gyro[3], const float accel[3], float length, double seconds)
        {
            const bool trusted = length >= kTrustLow && length <= kTrustHigh;
            if (!haveGravity_)
            {
                if (!trusted) return;
                for (int i = 0; i < 3; i++) gravity_[i] = accel[i] / length;
                haveGravity_ = true;
                return;
            }
            // Rotated by minus the body's turn, Rodrigues' formula.
            float axis[3] = { gyro[0] - bias_[0], gyro[1] - bias_[1], gyro[2] - bias_[2] };
            const float turned = detail::Length(axis) * 6.2831853f * float(seconds);
            if (turned > 1e-7f)
            {
                detail::Unit(axis);
                float cross[3];
                detail::Cross(axis, gravity_, cross);
                const float along = detail::Dot(axis, gravity_);
                const float cosine = std::cos(turned), sine = std::sin(turned);
                float turnedGravity[3];
                for (int i = 0; i < 3; i++)
                    turnedGravity[i] = gravity_[i] * cosine - cross[i] * sine + axis[i] * along * (1.0f - cosine);
                std::memcpy(gravity_, turnedGravity, sizeof gravity_);
            }
            if (trusted)
            {
                const float gain = float(1.0 - std::exp(-seconds / kGravitySeconds));
                for (int i = 0; i < 3; i++) gravity_[i] += (accel[i] / length - gravity_[i]) * gain;
            }
            detail::Unit(gravity_);
        }

        void LearnBias(const float gyro[3], const float accel[3], float length, double seconds)
        {
            // Rest is judged on the gyroscope's average over a quarter of a
            // second, not one noisy reading: noise as wide as the bias would
            // otherwise break every rest in two.
            if (!haveSmooth_)
            {
                std::memcpy(smooth_, gyro, sizeof smooth_);
                haveSmooth_ = true;
            }
            const float blend = float(std::min(1.0, seconds / kSmoothSeconds));
            for (int i = 0; i < 3; i++) smooth_[i] += (gyro[i] - smooth_[i]) * blend;
            float corrected[3];
            for (int i = 0; i < 3; i++) corrected[i] = smooth_[i] - bias_[i];
            const bool still = length >= kRestLow && length <= kRestHigh && kDegrees * detail::Length(corrected) < kRestRate;
            if (!still)
            {
                rest_ = 0.0;
                return;
            }
            if (rest_ == 0.0)
                std::memcpy(restAccel_, accel, sizeof restAccel_);
            else
            {
                float moved[3] = { accel[0] - restAccel_[0], accel[1] - restAccel_[1], accel[2] - restAccel_[2] };
                if (detail::Length(moved) > kRestMove)
                {
                    rest_ = 0.0;
                    std::memcpy(restAccel_, accel, sizeof restAccel_);
                    return;
                }
            }
            rest_ += seconds;
            if (rest_ < kRestSeconds) return;
            const float gain = float(std::min(1.0, seconds / kBiasSeconds));
            const float most = kMostBias / kDegrees;
            for (int i = 0; i < 3; i++)
                bias_[i] = std::min(std::max(bias_[i] + (gyro[i] - bias_[i]) * gain, -most), most);
        }

        Settings settings_;
        bool haveGravity_ = false;
        float gravity_[3] = { 0, 0, -1 };
        float bias_[3] = {};            // revolutions a second
        double rest_ = 0.0;             // how long the sensor has been still
        float restAccel_[3] = {};
        float smooth_[3] = {};          // the gyroscope's average over kSmoothSeconds
        bool haveSmooth_ = false;
        uint64_t samples_ = 0, glitches_ = 0;
    };

    // ---- the sensor's ring ----------------------------------------------------------
    // What libnx's hidGetSixAxisSensorStates gives: the newest state first, up
    // to 17 of them, each numbered. `Fresh` hands over the ones not taken
    // before, oldest first, so a turn is counted once whatever the frame rate
    // and a frame that stood still for a moment loses nothing the ring still
    // holds. A first reading, or a ring that restarted from a lower number (the
    // sensor was stopped and started, a controller came back), takes only the
    // newest: what lay in it before was not this turn.
    struct State
    {
        uint64_t number = 0;
        uint64_t nanoseconds = 0;       // since the one before it
        float gyro[3] = {};
        float accel[3] = {};
        bool connected = true;
    };

    // The time a state stands for: the ring's own number when it is a
    // plausible one, else the sensor's usual 5 ms.
    inline double Seconds(const State& state)
    {
        const double seconds = double(state.nanoseconds) * 1e-9;
        return seconds >= 0.0005 && seconds <= 0.05 ? seconds : 0.005;
    }

    template <class Take>
    size_t Fresh(const State* states, size_t count, uint64_t& last, Take&& take)
    {
        if (count == 0) return 0;
        if (last == 0 || states[0].number < last)
        {
            last = states[0].number;
            take(states[0]);
            return 1;
        }
        size_t taken = 0;
        for (size_t i = count; i-- > 0;)
            if (states[i].number > last)
            {
                take(states[i]);
                last = states[i].number;
                taken++;
            }
        return taken;
    }
}
