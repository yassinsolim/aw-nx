// MW2_SMALL_MODELS (runtime/small_models.h): how tall a map's fixed model is on
// the screen, worked out here from the view itself and compared with what the
// rule makes of the distance the engine hands over.
#include "small_models.h"

#include <cmath>
#include <cstdio>
#include <initializer_list>

static int g_failures = 0;

static void Expect(bool good, const char* what)
{
    if (good) return;
    std::printf("FAIL: %s\n", what);
    ++g_failures;
}

int main()
{
    using small_models::Below;
    // The engine's cull scale for a view of this height, and the lines a
    // sphere covers in it.
    const auto scale = [](double tangent) { return std::fmin(tangent * 2.1187, 1.0); };
    const auto lines = [](double radius, double away, double tangent) { return 720.0 * radius / (away * tangent); };

    // 65 degrees wide at 16:9, and a scope's narrow view: a model just above
    // the line asked for is kept in both, one just below is not.
    for (const double tangent : { 0.3584, 0.05 })
        for (const double radius : { 4.0, 60.0 })
            for (const double least : { 8.0, 24.0 })
            {
                const double edge = 720.0 * radius / (least * tangent);
                Expect(lines(radius, edge * 0.99, tangent) > least, "the edge is where the lines say");
                Expect(!Below(radius, edge * 0.99 * scale(tangent), least), "a model above the line is drawn");
                Expect(Below(radius, edge * 1.01 * scale(tangent), least), "a model below the line is not");
            }

    // Wider than the engine's bound the distance is not scaled up: the rule
    // then keeps models it could leave out, never the reverse.
    const double wide = 0.8, away = 720.0 * 10.0 / (16.0 * wide);
    Expect(!Below(10.0, away * 1.01 * scale(wide), 16.0), "a wide view keeps more, not fewer");

    Expect(!Below(0.0, 1e6, 16.0), "a model without a radius is drawn");
    Expect(!Below(10.0, 0.0, 16.0), "a model at the eye is drawn");
    Expect(!Below(10.0, 1e6, 0.0), "nothing is left out when nothing is asked");

    if (!g_failures) std::printf("small models: ok\n");
    return g_failures ? 1 : 0;
}
