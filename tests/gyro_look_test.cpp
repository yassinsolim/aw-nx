// Gyro aiming's arithmetic (runtime/gyro_look.h), checked on a PC against a
// console made of the frame that header writes down.
//
// The console is built here from the frame, not from what the code does, as
// the Android port's LookDirectionTest builds a phone from what the system
// says of it: a controller is three axes in the world (x to the right of
// its face, y to its top edge, z out of its face), held as each style is
// held, and the sensor reads what that frame says a sensor reads -- gravity's
// direction (the opposite sign of an Android accelerometer) along the axes,
// and the angular velocity of the world's rotation along them, in revolutions
// a second. A rotation to the right is then made with the world's rotation
// (clockwise seen from above), the controller is turned by it sample by
// sample, and what the engine says is checked against what the player did:
//
//   * a turn to the right, in each of the three styles, held upright, leaned
//     back as a player reclines, lying flat and a little rolled, comes out
//     as a turn to the right of the same size and none up or down; to the
//     left, to the left;
//   * tipping the top edge towards the player (looking up), and away, comes
//     out up and down by the same angle and none sideways;
//   * Off turns nothing; Always everything; only-while-aiming nothing until
//     the sights are up; the sensitivity scales; each inversion turns its own
//     axis round and leaves the other;
//   * what a console lying still reads -- a bias of 0.4 degrees a second, 0.1
//     of noise -- does not turn the view: measured over a minute with and
//     without the dead band and the learned bias, a slow turn and a slow tilt
//     are not taken for rest, and a 2 degrees a second bias is learned away;
//   * the ring of states libnx gives is taken once, in order, whatever the
//     frame rate; and the style is chosen from the console's own words.
//
// The signs are those of the sources the header names, not of a console.
#include "gyro_look.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }

    bool Near(double a, double b, double tolerance) { return std::fabs(a - b) <= tolerance; }

    std::string Say(const char* format, double a = 0, double b = 0, double c = 0, double d = 0)
    {
        char text[256];
        std::snprintf(text, sizeof text, format, a, b, c, d);
        return text;
    }

    using namespace gyro_look;

    // ---- a physical console -----------------------------------------------
    // The world: right, forward (away from the player), up.
    struct V
    {
        double r = 0, f = 0, u = 0;
    };
    V operator+(V a, V b) { return { a.r + b.r, a.f + b.f, a.u + b.u }; }
    V operator*(double k, V a) { return { k * a.r, k * a.f, k * a.u }; }
    double Dot(V a, V b) { return a.r * b.r + a.f * b.f + a.u * b.u; }
    V Cross(V a, V b) { return { a.f * b.u - a.u * b.f, a.u * b.r - a.r * b.u, a.r * b.f - a.f * b.r }; }
    double Length(V a) { return std::sqrt(Dot(a, a)); }
    V Unit(V a) { return (1.0 / Length(a)) * a; }

    constexpr double kPi = 3.14159265358979323846;
    constexpr V kRight{ 1, 0, 0 }, kForward{ 0, 1, 0 }, kUp{ 0, 0, 1 };

    // A vector turned about a unit axis by `degrees`, the right-hand rule.
    V Rotate(V v, V axis, double degrees)
    {
        const double a = degrees * kPi / 180.0;
        return std::cos(a) * v + std::sin(a) * Cross(axis, v) + (Dot(axis, v) * (1.0 - std::cos(a))) * axis;
    }

    struct Body
    {
        V axis[3];  // x, y, z of the controller's frame, in the world
    };

    // Held upright in front of the player, the face towards them, the top
    // edge up: x to the right, y up, z towards the player (back). Then leaned
    // back by `lean` degrees (the top edge going away from the player: 90 is
    // lying flat, face up, the top edge forward), then rolled by `roll` (the
    // right side down).
    Body Hold(double lean, double roll)
    {
        Body body{ { kRight, kUp, -1.0 * kForward } };
        for (V& axis : body.axis)
        {
            axis = Rotate(axis, kRight, -lean);
            axis = Rotate(axis, kForward, roll);
        }
        return body;
    }

    void Advance(Body& body, V omegaRevolutions, double seconds)
    {
        const double rate = Length(omegaRevolutions);
        if (rate == 0) return;
        for (V& axis : body.axis) axis = Rotate(axis, Unit(omegaRevolutions), 360.0 * rate * seconds);
    }

    // What the console's sensor says for this body turning at `omega` (the
    // world's, in revolutions a second): the direction gravity pulls and the
    // angular velocity, along the controller's axes.
    Sample Sense(const Body& body, V omega, double seconds)
    {
        Sample sample;
        sample.seconds = seconds;
        for (int i = 0; i < 3; i++)
        {
            sample.accel[i] = float(Dot(-1.0 * kUp, body.axis[i]));
            sample.gyro[i] = float(Dot(omega, body.axis[i]));
        }
        return sample;
    }

    Settings Always()
    {
        Settings s;
        s.mode = Mode::Always;
        s.deadBand = 0.0f;
        s.learnBias = false;
        return s;
    }

    struct Total
    {
        double right = 0, down = 0;
    };

    // The body turned at `omega` for `seconds`, 200 samples a second, as the
    // engine sees it.
    Total Run(Engine& engine, Style style, Body body, V omega, double seconds, bool aiming = true)
    {
        Total total;
        constexpr double kStep = 0.005;
        for (double t = 0; t < seconds - 1e-9; t += kStep)
        {
            const Turn turn = engine.Feed(style, Sense(body, omega, kStep), aiming);
            total.right += turn.right;
            total.down += turn.down;
            Advance(body, omega, kStep);
        }
        return total;
    }

    const Style kStyles[] = { Style::Handheld, Style::JoyConPair, Style::ProController };

    // ---- the checks ---------------------------------------------------------------

    void TheFrameIsWhatTheHeaderSays()
    {
        // The documented rest readings: flat face up (0, 0, -1), upright in
        // front of the player (0, -1, 0), and a console on its right edge.
        const float flat[3] = { 0, 0, -1 }, upright[3] = { 0, -1, 0 };
        const Body flatBody = Hold(90, 0), uprightBody = Hold(0, 0);
        const Sample a = Sense(flatBody, {}, 0.005), b = Sense(uprightBody, {}, 0.005);
        for (int i = 0; i < 3; i++)
        {
            Check(Near(a.accel[i], flat[i], 1e-6), Say("flat face up reads (0, 0, -1): axis %.0f is %.4f", i, a.accel[i]));
            Check(Near(b.accel[i], upright[i], 1e-6), Say("upright reads (0, -1, 0): axis %.0f is %.4f", i, b.accel[i]));
        }
        // Their axes are a right-handed frame.
        for (double lean : { 0.0, 33.0, 90.0 })
        {
            const Body body = Hold(lean, 12);
            Check(Near(Dot(Cross(body.axis[0], body.axis[1]), body.axis[2]), 1.0, 1e-9), "x cross y is z");
        }
    }

    void GoldenReadings()
    {
        // Readings written out by hand from the frame, one a line: a turn to the
        // right, held upright, is a rotation about the way gravity pulls
        // ((0, -1, 0): minus y) of 90 degrees a second, so y reads -0.25.
        struct Golden
        {
            const char* what;
            float gyro[3], accel[3];
            double right, down;
        };
        const Golden golden[] = {
            { "turn right 90/s, upright", { 0, -0.25f, 0 }, { 0, -1, 0 }, 90, 0 },
            { "turn left 90/s, upright", { 0, 0.25f, 0 }, { 0, -1, 0 }, -90, 0 },
            { "turn right 90/s, flat face up", { 0, 0, -0.25f }, { 0, 0, -1 }, 90, 0 },
            { "turn right 90/s, leaned back 45", { 0, -0.25f * 0.70710678f, -0.25f * 0.70710678f },
              { 0, -0.70710678f, -0.70710678f }, 90, 0 },
            { "top edge towards the player (look up) 45/s", { 0.125f, 0, 0 }, { 0, -1, 0 }, 0, -45 },
            { "top edge away (look down) 45/s", { -0.125f, 0, 0 }, { 0, -1, 0 }, 0, 45 },
            { "look up 45/s, flat", { 0.125f, 0, 0 }, { 0, 0, -1 }, 0, -45 },
        };
        for (Style style : kStyles)
            for (const Golden& g : golden)
            {
                float right = 0, down = 0;
                Rates(style, g.gyro, g.accel, right, down);
                Check(Near(right, g.right, 1e-3) && Near(down, g.down, 1e-3),
                      std::string(Name(style)) + ": " + g.what + Say(" -> right %.3f, down %.3f", right, down));
            }
    }

    void ARotationToTheRightIsATurnToTheRight()
    {
        std::printf("a turn of 60 degrees a second for a second, 200 samples a second (degrees to the right, down):\n");
        struct Hold1 { Style style; const char* hold; double lean, roll; };
        const Hold1 holds[] = {
            { Style::Handheld, "upright", 0, 0 },
            { Style::Handheld, "leaned back 25", 25, 0 },
            { Style::Handheld, "leaned back 25, rolled 15", 25, 15 },
            { Style::Handheld, "flat on the knees", 90, 0 },
            { Style::ProController, "leaned back 60", 60, 0 },
            { Style::ProController, "flat", 90, 0 },
            { Style::ProController, "upright", 0, 0 },
            { Style::ProController, "leaned back 40, rolled -12", 40, -12 },
            { Style::JoyConPair, "upright", 0, 0 },
            { Style::JoyConPair, "leaned back 30", 30, 0 },
            { Style::JoyConPair, "flat", 90, 0 },
        };
        for (const Hold1& h : holds)
        {
            Engine engine;
            engine.Configure(Always());
            const Body body = Hold(h.lean, h.roll);
            // Clockwise seen from above: the world's angular velocity points down.
            const Total right = Run(engine, h.style, body, (-60.0 / 360.0) * kUp, 1.0);
            engine.Reset();
            const Total left = Run(engine, h.style, body, (60.0 / 360.0) * kUp, 1.0);
            // Looking up is the top edge coming towards the player: about the
            // controller's horizontal x axis, the right-hand rule.
            V across = body.axis[0] + (-Dot(body.axis[0], kUp)) * kUp;
            across = Unit(across);
            engine.Reset();
            const Total up = Run(engine, h.style, body, (30.0 / 360.0) * across, 1.0);
            engine.Reset();
            const Total down = Run(engine, h.style, body, (-30.0 / 360.0) * across, 1.0);
            std::printf("  %-14s %-26s right %7.2f %5.2f | left %7.2f %5.2f | up %5.2f %7.2f | down %5.2f %7.2f\n",
                        Name(h.style) + 4, h.hold, right.right, right.down, left.right, left.down, up.right, up.down,
                        down.right, down.down);
            const std::string label = std::string(Name(h.style)) + ", " + h.hold;
            Check(Near(right.right, 60.0, 0.6), label + ": a turn to the right is a turn to the right of 60 degrees" + Say(" (got %.2f)", right.right));
            Check(Near(left.right, -60.0, 0.6), label + ": a turn to the left is to the left" + Say(" (got %.2f)", left.right));
            Check(Near(right.down, 0.0, 0.7) && Near(left.down, 0.0, 0.7), label + ": a turn sideways is none up or down" + Say(" (%.2f)", right.down));
            Check(Near(up.down, -30.0, 0.5), label + ": the top edge towards the player looks up by 30" + Say(" (got %.2f)", up.down));
            Check(Near(down.down, 30.0, 0.5), label + ": the top edge away looks down by 30" + Say(" (got %.2f)", down.down));
            Check(Near(up.right, 0.0, 0.7) && Near(down.right, 0.0, 0.7), label + ": a tilt is none sideways" + Say(" (%.2f)", up.right));
        }
    }

    void TheSettings()
    {
        auto none = [](const char*) -> const char* { return nullptr; };
        const Settings off = Read(none);
        Check(off.mode == Mode::Off && off.sensitivity == 1.0f && !off.invertRight && !off.invertDown, "off to begin with, 1x, nothing turned round");
        Check(off.deadBand == 1.0f && off.learnBias && off.recognised, "a degree a second of dead band, the bias learned");

        auto with = [](const char* key, const char* value) {
            return [key, value](const char* name) -> const char* { return std::strcmp(name, key) == 0 ? value : nullptr; };
        };
        for (const char* text : { "", "0", "off", "OFF", "no", "false" })
            Check(Read(with("MW2_GYRO", text)).mode == Mode::Off, std::string("MW2_GYRO=") + text + " is off");
        for (const char* text : { "1", "always", "Always", "on", "yes", "true" })
            Check(Read(with("MW2_GYRO", text)).mode == Mode::Always, std::string("MW2_GYRO=") + text + " is always");
        for (const char* text : { "2", "aim", "aiming", "AIM", "ads", "sights" })
            Check(Read(with("MW2_GYRO", text)).mode == Mode::WhileAiming, std::string("MW2_GYRO=") + text + " is while aiming");
        const Settings odd = Read(with("MW2_GYRO", "sometimes"));
        Check(odd.mode == Mode::Off && !odd.recognised, "a mode there is not leaves gyro off and says so");
        Check(Read(with("MW2_GYRO_SENSITIVITY", "2")).sensitivity == 2.0f, "sensitivity 2");
        Check(Read(with("MW2_GYRO_SENSITIVITY", "0.01")).sensitivity == kLeastSensitivity, "sensitivity has a floor");
        Check(Read(with("MW2_GYRO_SENSITIVITY", "99")).sensitivity == kMostSensitivity, "sensitivity has a ceiling");
        Check(Read(with("MW2_GYRO_SENSITIVITY", "fast")).sensitivity == 1.0f, "a sensitivity that is no number is 1");
        Check(Read(with("MW2_GYRO_SENSITIVITY", "nan")).sensitivity == 1.0f, "nan is no number");
        Check(Read(with("MW2_GYRO_INVERT_X", "1")).invertRight && !Read(with("MW2_GYRO_INVERT_X", "0")).invertRight, "left and right turned round");
        Check(Read(with("MW2_GYRO_INVERT_Y", "1")).invertDown && !Read(with("MW2_GYRO_INVERT_Y", "")).invertDown, "up and down turned round");
        Check(!Read(with("MW2_GYRO_INVERT_X", "1")).invertDown && !Read(with("MW2_GYRO_INVERT_Y", "1")).invertRight, "each is its own");
        Check(Read(with("MW2_GYRO_DEADBAND", "9")).deadBand == kMostDeadBand, "the dead band has a ceiling");
        Check(Read(with("MW2_GYRO_DEADBAND", "0")).deadBand == 0.0f, "and can be none");
        Check(!Read(with("MW2_GYRO_BIAS", "0")).learnBias && Read(with("MW2_GYRO_BIAS", "1")).learnBias, "the bias can be left unlearned");
    }

    void TheModes()
    {
        const Body body = Hold(30, 0);
        const V right = (-90.0 / 360.0) * kUp;
        const V looksUp = (45.0 / 360.0) * Unit(body.axis[0]);
        struct Case { const char* what; Mode mode; bool aiming; float sensitivity; bool invertRight, invertDown; double right, down; };
        const Case cases[] = {
            { "off", Mode::Off, true, 1, false, false, 0, 0 },
            { "always", Mode::Always, false, 1, false, false, 90, 0 },
            { "always, aiming", Mode::Always, true, 1, false, false, 90, 0 },
            { "only while aiming, hip", Mode::WhileAiming, false, 1, false, false, 0, 0 },
            { "only while aiming, sights up", Mode::WhileAiming, true, 1, false, false, 90, 0 },
            { "sensitivity 2", Mode::Always, false, 2, false, false, 180, 0 },
            { "sensitivity 0.5", Mode::Always, false, 0.5f, false, false, 45, 0 },
            { "left and right turned round", Mode::Always, false, 1, true, false, -90, 0 },
            { "up and down turned round (sideways stays)", Mode::Always, false, 1, false, true, 90, 0 },
            { "both turned round", Mode::Always, false, 1, true, true, -90, 0 },
        };
        for (const Case& c : cases)
        {
            Settings s = Always();
            s.mode = c.mode;
            s.sensitivity = c.sensitivity;
            s.invertRight = c.invertRight;
            s.invertDown = c.invertDown;
            Engine engine;
            engine.Configure(s);
            const Total total = Run(engine, Style::Handheld, body, right, 1.0, c.aiming);
            Check(Near(total.right, c.right, 0.5) && Near(total.down, c.down, 0.3),
                  std::string("a turn to the right for a second, ") + c.what + Say(" -> right %.2f, down %.2f", total.right, total.down));
        }
        // Up and down, each inversion on its own axis.
        for (bool invertDown : { false, true })
            for (bool invertRight : { false, true })
            {
                Settings s = Always();
                s.invertDown = invertDown;
                s.invertRight = invertRight;
                Engine engine;
                engine.Configure(s);
                const Total total = Run(engine, Style::ProController, body, looksUp, 1.0);
                Check(Near(total.down, invertDown ? 45.0 : -45.0, 0.5) && Near(total.right, 0.0, 0.5),
                      Say("looking up 45, inverted up and down %.0f, left and right %.0f", invertDown, invertRight) +
                          Say(" -> down %.2f, right %.2f", total.down, total.right));
            }
        // Held back, then let go: what is kept goes on being kept, so the turn that
        // follows begins from the gravity it should.
        Settings s = Always();
        s.mode = Mode::WhileAiming;
        Engine engine;
        engine.Configure(s);
        Run(engine, Style::Handheld, body, right, 1.0, false);
        const Total after = Run(engine, Style::Handheld, Hold(30, 0), right, 1.0, true);
        Check(Near(after.right, 90.0, 0.5), "a turn made while aiming right after one made while not is whole" + Say(" (got %.2f)", after.right));
    }

    void TheDeadBand()
    {
        // Under a degree a second: scaled towards none, rate times rate over band.
        const Body flat = Hold(90, 0);
        struct Case { double rate, expect; };
        for (const Case& c : { Case{ 0.5, 0.5 * 0.5 }, Case{ 0.25, 0.25 * 0.25 }, Case{ 1.0, 1.0 }, Case{ 2.0, 2.0 }, Case{ 30.0, 30.0 } })
        {
            Settings s = Always();
            s.deadBand = 1.0f;
            Engine engine;
            engine.Configure(s);
            const Total total = Run(engine, Style::Handheld, flat, (-c.rate / 360.0) * kUp, 1.0);
            Check(Near(total.right, c.expect, 0.02 + c.expect * 0.01), Say("a turn of %.2f degrees a second with a band of one: %.3f expected", c.rate, c.expect) + Say(", got %.3f", total.right));
        }
        Settings none = Always();
        none.deadBand = 0.0f;
        Engine engine;
        engine.Configure(none);
        Check(Near(Run(engine, Style::Handheld, flat, (-0.5 / 360.0) * kUp, 1.0).right, 0.5, 0.01), "no band, no scaling");
    }

    // ---- a console lying still ------------------------------------------------------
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
            return std::sqrt(-2.0 * std::log(a)) * std::cos(2.0 * kPi * b);
        }
    };

    // The console flat on a table for `seconds`: the gyroscope at `bias`
    // degrees a second on each axis and `sigma` of noise, the accelerometer at
    // (0, 0, -1) and a thousandth of noise. How far the view turned, and how far
    // it turned in the last ten seconds (what a player would be left with).
    struct Still
    {
        double right = 0, down = 0, lastRight = 0, lastDown = 0, biasX = 0, biasY = 0, biasZ = 0;
    };
    Still LieStill(const Settings& settings, double seconds, const double bias[3], double sigma, uint64_t seed = 1)
    {
        Engine engine;
        engine.Configure(settings);
        Noise noise;
        noise.state ^= seed * 0x2545F4914F6CDD1Dull;
        Still still;
        constexpr double kStep = 0.005;
        for (double t = 0; t < seconds - 1e-9; t += kStep)
        {
            Sample sample;
            sample.seconds = kStep;
            sample.gyro[0] = float((bias[0] + sigma * noise.Gauss()) / 360.0);
            sample.gyro[1] = float((bias[1] + sigma * noise.Gauss()) / 360.0);
            sample.gyro[2] = float((bias[2] + sigma * noise.Gauss()) / 360.0);
            sample.accel[0] = float(0.001 * noise.Gauss());
            sample.accel[1] = float(0.001 * noise.Gauss());
            sample.accel[2] = float(-1.0 + 0.001 * noise.Gauss());
            const Turn turn = engine.Feed(Style::Handheld, sample, true);
            still.right += turn.right;
            still.down += turn.down;
            if (t >= seconds - 10.0)
            {
                still.lastRight += turn.right;
                still.lastDown += turn.down;
            }
        }
        float learned[3];
        engine.Bias(learned);
        still.biasX = learned[0];
        still.biasY = learned[1];
        still.biasZ = learned[2];
        return still;
    }

    void AConsoleLyingStill()
    {
        std::printf("a console flat on a table for 60 s (degrees the view turned: right, down; the last 10 s; the bias learned):\n");
        const double small[3] = { 0.4, -0.3, 0.2 }, moderate[3] = { 0.6, -0.5, 0.3 }, large[3] = { 1.2, 0.9, 2.0 };
        const double none[3] = { 0, 0, 0 };
        struct Case { const char* what; double deadBand; bool learn; const double* bias; double sigma; };
        const Case cases[] = {
            { "bias 0.4/-0.3/0.2, noise 0.1, nothing done", 0.0, false, small, 0.1 },
            { "same, dead band 1", 1.0, false, small, 0.1 },
            { "same, dead band 1, bias learned", 1.0, true, small, 0.1 },
            { "same, bias learned, no band", 0.0, true, small, 0.1 },
            { "bias 0.6/-0.5/0.3, noise 0.1, nothing done", 0.0, false, moderate, 0.1 },
            { "same, dead band 1", 1.0, false, moderate, 0.1 },
            { "same, dead band 1, bias learned", 1.0, true, moderate, 0.1 },
            { "no bias, noise 0.5 (a poor sensor), dead band 1", 1.0, false, none, 0.5 },
            { "no bias, noise 0.5, dead band 1, bias learned", 1.0, true, none, 0.5 },
            { "bias 1.2/0.9/2.0 (over the band: not rest), learned", 1.0, true, large, 0.1 },
        };
        Still results[10];
        int n = 0;
        for (const Case& c : cases)
        {
            Settings s = Always();
            s.deadBand = float(c.deadBand);
            s.learnBias = c.learn;
            results[n] = LieStill(s, 60.0, c.bias, c.sigma);
            std::printf("  %-52s %7.2f %7.2f | %6.2f %6.2f | bias %5.2f %5.2f %5.2f\n", c.what, results[n].right, results[n].down,
                        results[n].lastRight, results[n].lastDown, results[n].biasX, results[n].biasY, results[n].biasZ);
            n++;
        }
        // Flat: the way gravity pulls is -z, so a turn to the right is -gyro z (here +0.2 of bias gives -0.2 a second).
        Check(std::fabs(results[0].right) > 8.0, "uncorrected, the small bias turns the view a dozen degrees a minute");
        Check(std::fabs(results[1].right) < std::fabs(results[0].right) * 0.6, "the dead band, scaling it towards none, takes about half of it");
        Check(std::fabs(results[2].right) < 0.8 && std::fabs(results[2].down) < 0.8, "with the bias learned too, a minute turns the view under a degree");
        Check(std::fabs(results[3].lastRight) < 0.1 && std::fabs(results[3].lastDown) < 0.1, "learned, the last ten seconds turn it under a tenth of a degree even with no band");
        Check(std::hypot(results[4].right, results[4].down) > 30.0, "uncorrected, the moderate bias turns the view some forty degrees a minute");
        Check(std::hypot(results[5].right, results[5].down) > 15.0, "and the dead band alone does not stop it");
        Check(std::fabs(results[6].lastRight) < 0.3 && std::fabs(results[6].lastDown) < 0.3, "the bias learned takes it away within the minute");
        Check(Near(results[3].biasX, small[0], 0.08) && Near(results[3].biasY, small[1], 0.08) && Near(results[3].biasZ, small[2], 0.08),
              "the learned bias is the bias");
        Check(Near(results[6].biasX, moderate[0], 0.08) && Near(results[6].biasY, moderate[1], 0.08) && Near(results[6].biasZ, moderate[2], 0.08),
              "the moderate one too");
        Check(std::fabs(results[7].right) < 2.0 && std::fabs(results[7].down) < 2.0, "a poor sensor's noise is mostly held by the band");
        Check(results[9].biasX == 0.0 && results[9].biasY == 0.0 && results[9].biasZ == 0.0,
              "a drift of two degrees a second is more than rest: nothing is learned, so that no slow turn is");
        // Bias off in the settings: nothing learned.
        Settings off = Always();
        off.learnBias = false;
        Check(LieStill(off, 20.0, small, 0.1).biasX == 0.0, "MW2_GYRO_BIAS=0 learns nothing");
    }

    void ASlowTurnIsNotRest()
    {
        // A turn of 3 degrees a second for 20 s is not still: the bias stays out of it.
        Settings s = Always();
        s.deadBand = 1.0f;
        s.learnBias = true;
        Engine engine;
        engine.Configure(s);
        const Body body = Hold(70, 0);
        const Total slow = Run(engine, Style::ProController, body, (-3.0 / 360.0) * kUp, 20.0);
        Check(Near(slow.right, 60.0, 1.0), "a turn of 3 degrees a second is followed, whole" + Say(" (got %.2f of 60)", slow.right));
        float bias[3];
        engine.Bias(bias);
        Check(std::fabs(bias[0]) + std::fabs(bias[1]) + std::fabs(bias[2]) < 0.05, "and learns nothing from it");
        // A slow tilt of 1.5 degrees a second: the accelerometer moves, so it is not rest either.
        Engine tilting;
        tilting.Configure(s);
        const V across = Unit(body.axis[0] + (-Dot(body.axis[0], kUp)) * kUp);
        const Total tilt = Run(tilting, Style::ProController, body, (1.5 / 360.0) * across, 20.0);
        Check(Near(tilt.down, -30.0, 1.0), "a tilt of 1.5 degrees a second is followed" + Say(" (got %.2f of -30)", tilt.down));
        tilting.Bias(bias);
        Check(std::fabs(bias[0]) + std::fabs(bias[1]) + std::fabs(bias[2]) < 0.1, "and is not taken for drift");
        // Rest, then a turn: the learned bias leaves the turn whole.
        Engine engine2;
        engine2.Configure(s);
        const double drift[3] = { 0.3, 0.3, 0.3 };
        engine2.Reset();
        Noise noise;
        for (double t = 0; t < 10.0; t += 0.005)
        {
            Sample sample;
            sample.seconds = 0.005;
            for (int i = 0; i < 3; i++) sample.gyro[i] = float((drift[i] + 0.1 * noise.Gauss()) / 360.0);
            sample.accel[2] = -1.0f;
            engine2.Feed(Style::Handheld, sample, true);
        }
        Check(engine2.AtRest(), "ten seconds of nothing is rest");
        const Total after = Run(engine2, Style::Handheld, Hold(90, 0), (-90.0 / 360.0) * kUp, 1.0);
        Check(Near(after.right, 90.0, 0.8), "a turn after the rest is the turn" + Say(" (got %.2f)", after.right));
    }

    void GravityIsKeptThroughAHandsMovement()
    {
        // The console tumbled about a changing axis for ten seconds, with the
        // accelerometer thrown by the hand (up to 1.5 G of its own on top of
        // gravity, some of the time): gravity's direction stays within
        // two degrees of the truth, kept by the gyroscope between the readings
        // it is trusted to correct by.
        Settings s = Always();
        Engine engine;
        engine.Configure(s);
        Body body = Hold(40, 10);
        Noise noise;
        double worst = 0;
        constexpr double kStep = 0.005;
        double t = 0;
        for (; t < 10.0; t += kStep)
        {
            const V omega = (1.0 / 360.0) * V{ 80.0 * std::sin(t * 1.3), 70.0 * std::cos(t * 0.9), 90.0 * std::sin(t * 0.7 + 1.0) };
            Sample sample = Sense(body, omega, kStep);
            // A shake: 40 ms in every 300 the hand adds its own acceleration.
            if (std::fmod(t, 0.3) < 0.04)
            {
                sample.accel[0] += float(1.2 * noise.Uniform() - 0.6);
                sample.accel[1] += float(1.2 * noise.Uniform() - 0.6);
                sample.accel[2] += float(1.2 * noise.Uniform() - 0.6);
            }
            engine.Feed(Style::Handheld, sample, true);
            Advance(body, omega, kStep);
            if (t > 2.0 && engine.HasGravity())
            {
                const V truth{ Dot(-1.0 * kUp, body.axis[0]), Dot(-1.0 * kUp, body.axis[1]), Dot(-1.0 * kUp, body.axis[2]) };
                const float* mine = engine.GravityDirection();
                const double cosine = truth.r * mine[0] + truth.f * mine[1] + truth.u * mine[2];
                worst = std::max(worst, std::acos(std::min(1.0, cosine)) * 180.0 / kPi);
            }
        }
        std::printf("gravity's direction through a ten second tumble with a shaking hand: worst error %.2f degrees\n", worst);
        Check(worst < 2.0, Say("gravity stays within two degrees (worst %.2f)", worst));
    }

    void NonsenseIsNotATurn()
    {
        Engine engine;
        engine.Configure(Always());
        Sample sample;
        sample.seconds = 0.005;
        sample.accel[2] = -1.0f;
        sample.gyro[1] = std::nanf("");
        Check(engine.Feed(Style::Handheld, sample, true).right == 0.0f, "a nan is no turn");
        sample.gyro[1] = 1.0f / 0.0f;
        Check(engine.Feed(Style::Handheld, sample, true).right == 0.0f, "nor is an infinity");
        sample.gyro[1] = 0.0f;
        sample.seconds = 0.0;
        sample.gyro[2] = -0.25f;
        Check(engine.Feed(Style::Handheld, sample, true).right == 0.0f, "nor a sample of no time");
        sample.seconds = 5.0;
        Check(engine.Feed(Style::Handheld, sample, true).right == 0.0f, "nor one that is five seconds long");
        sample.seconds = 0.005;
        sample.gyro[2] = -20.0f;  // 7200 degrees a second
        Check(engine.Feed(Style::Handheld, sample, true).right == 0.0f && engine.Glitches() == 1, "a spin no hand makes is a glitch, counted");
        sample.gyro[2] = -0.25f;
        sample.accel[2] = 0.0f;
        sample.accel[1] = 0.0f;
        Engine fresh;
        fresh.Configure(Always());
        Check(fresh.Feed(Style::Handheld, sample, true).right == 0.0f && !fresh.HasGravity(), "with no gravity to read yet there is no turn to make");
    }

    // ---- the ring ---------------------------------------------------------------------
    State Make(uint64_t number) { State s; s.number = number; s.nanoseconds = 5000000; return s; }

    std::vector<uint64_t> Taken(std::vector<State> newestFirst, uint64_t& last)
    {
        std::vector<uint64_t> numbers;
        Fresh(newestFirst.data(), newestFirst.size(), last, [&](const State& s) { numbers.push_back(s.number); });
        return numbers;
    }

    void TheRingIsTakenOnce()
    {
        uint64_t last = 0;
        // The first reading takes the newest only.
        auto first = Taken({ Make(105), Make(104), Make(103), Make(102) }, last);
        Check(first == std::vector<uint64_t>{ 105 } && last == 105, "a first reading takes the newest state alone");
        // Three frames later: the three new ones, oldest first.
        auto next = Taken({ Make(108), Make(107), Make(106), Make(105), Make(104) }, last);
        Check((next == std::vector<uint64_t>{ 106, 107, 108 }) && last == 108, "the states not taken yet, oldest first");
        Check(Taken({ Make(108), Make(107), Make(106) }, last).empty(), "a reading with nothing new takes nothing");
        // A frame that stood still: the ring held all 17 of the 20 that passed.
        std::vector<State> long_;
        for (uint64_t n = 128; n >= 112; n--) long_.push_back(Make(n));
        auto gap = Taken(long_, last);
        Check(gap.size() == 17 && gap.front() == 112 && gap.back() == 128 && last == 128, "what a long frame lost the ring no longer has; the rest is taken");
        // Restarted from a lower number: only the newest, and from there on in order.
        auto restarted = Taken({ Make(7), Make(6), Make(5) }, last);
        Check(restarted == std::vector<uint64_t>{ 7 } && last == 7, "a sensor that started again takes its newest state alone");
        Check(Taken({ Make(9), Make(8), Make(7) }, last) == (std::vector<uint64_t>{ 8, 9 }), "and goes on in order");
        Check(Taken({}, last).empty(), "an empty ring takes nothing");
        // The state's time: the ring's own when it is plausible, else 5 ms.
        State s;
        s.nanoseconds = 4900000;
        Check(Near(Seconds(s), 0.0049, 1e-9), "the sample's own time");
        s.nanoseconds = 0;
        Check(Near(Seconds(s), 0.005, 1e-9), "none is 5 ms");
        s.nanoseconds = 900000000;
        Check(Near(Seconds(s), 0.005, 1e-9), "nor is nine tenths of a second");
        // Whatever the frame rate, the turn is the same: the same samples in frames of 3 and of 7.
        for (int perFrame : { 1, 3, 7, 17 })
        {
            Engine engine;
            engine.Configure(Always());
            const Body body = Hold(30, 0);
            double total = 0;
            uint64_t seen = 0;
            Body moving = body;
            std::vector<State> ring;
            for (uint64_t n = 1; n <= 200; n++)
            {
                const Sample sample = Sense(moving, (-90.0 / 360.0) * kUp, 0.005);
                State state = Make(n);
                for (int i = 0; i < 3; i++) { state.gyro[i] = sample.gyro[i]; state.accel[i] = sample.accel[i]; }
                ring.insert(ring.begin(), state);
                if (ring.size() > 17) ring.pop_back();
                Advance(moving, (-90.0 / 360.0) * kUp, 0.005);
                if (n % perFrame == 0 || n == 200)
                    Fresh(ring.data(), ring.size(), seen, [&](const State& st) {
                        Sample s2;
                        s2.seconds = Seconds(st);
                        for (int i = 0; i < 3; i++) { s2.gyro[i] = st.gyro[i]; s2.accel[i] = st.accel[i]; }
                        total += engine.Feed(Style::Handheld, s2, true).right;
                    });
            }
            // The first reading takes only the newest state (n = perFrame), so the
            // turn before it is not counted; the rest is.
            const double expect = 90.0 * (200 - perFrame + 1) * 0.005;
            Check(Near(total, expect, 0.6), Say("frames of %.0f samples: ", perFrame) + Say("%.2f of %.2f degrees", total, expect));
        }
    }

    void TheSourceIsChosenFromTheConsolesWords()
    {
        Check(Choose(kTagHandheld, 0, false) == Style::Handheld, "the console in handheld");
        Check(Choose(kTagHandheld, kTagFullKey, false) == Style::ProController, "handheld and a Pro Controller, neither used: the Pro Controller");
        Check(Choose(kTagHandheld, kTagFullKey, false, Style::None, 2.0, 30.0) == Style::Handheld, "the console's buttons used last: the console");
        Check(Choose(kTagHandheld, kTagFullKey, false, Style::Handheld, 30.0, 2.0) == Style::ProController, "the Pro Controller used last: the Pro Controller");
        Check(Choose(kTagHandheld, kTagFullKey, false, Style::Handheld) == Style::Handheld, "neither used: what was read stays");
        Check(Choose(kTagHandheld, kTagJoyDual, true, Style::None, 30.0, 2.0) == Style::JoyConPair, "handheld and a pair used last: the pair");
        Check(Choose(kTagHandheld, kTagJoyDual, false, Style::None, 30.0, 2.0) == Style::Handheld, "a pair without its right Joy-Con is not in the choice");
        Check(Choose(0, kTagFullKey, false) == Style::ProController, "a Pro Controller");
        Check(Choose(0, kTagJoyDual, true) == Style::JoyConPair, "a pair with its right Joy-Con");
        Check(Choose(0, kTagJoyDual, false) == Style::None, "a pair with only its left one is not read");
        Check(Choose(0, kTagJoyLeft, true) == Style::None && Choose(0, kTagJoyRight, true) == Style::None, "a single Joy-Con, held sideways, is not read");
        Check(Choose(0, 0, false) == Style::None, "nothing");
        Check(Choose(0, kTagFullKey | kTagJoyDual, true) == Style::ProController, "a Pro Controller beats a pair");
        Check(kFrames[size_t(Style::Handheld)].row[0][0] == 1, "the handheld's frame is the unified one");
    }
}

int main()
{
    TheFrameIsWhatTheHeaderSays();
    GoldenReadings();
    ARotationToTheRightIsATurnToTheRight();
    TheSettings();
    TheModes();
    TheDeadBand();
    AConsoleLyingStill();
    ASlowTurnIsNotRest();
    GravityIsKeptThroughAHandsMovement();
    NonsenseIsNotATurn();
    TheRingIsTakenOnce();
    TheSourceIsChosenFromTheConsolesWords();
    std::printf("gyro look: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
