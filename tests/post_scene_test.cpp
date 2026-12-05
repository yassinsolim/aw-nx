// MW2_POST_SCENE's rule (runtime/gpu/vulkan/post_scene.h), checked on a PC:
// rectangles in, rectangles out, and which draws of a frame go where.
//
// The frames are Advanced Warfare's as they were traced at Induction's first
// checkpoint (docs/rendering.md): into the frame's surface go 24 one-point
// draws that write nothing, the post composite, the bloom's add, under a menu
// the scene blurred behind it, and the interface's draws; then the surface is
// resolved and the frame presented.
//
//   * Unset, the key is off; "0" is off; "1" is on.
//   * Off, every draw is answered "the frame's surface", nothing is to be
//     stretched, and the run is as it was: the renderer rewrites no rectangle.
//   * On, the composite and the bloom's add are drawn in the part; the first
//     draw that samples a texture of the title's own is drawn in the frame
//     after one stretch, and nothing after it is drawn in the part -- under a
//     menu that first draw is the blurred scene, which reads a colour table.
//   * A run opens when its first draw is recorded, not when it is answered: a
//     composite left out leaves the bloom's add in the frame.
//   * What opens no run: a first draw that blends, tests depth or stencil, has
//     a scissor of a part of the frame, samples no kept part of the scene, or
//     whose part has no size or is larger than the frame; none opens before a
//     frame was presented, nor while one is open, nor once a draw that is not
//     the scene's has ended one.
//   * With no interface the stretch comes before the frame's resolve; a scene
//     draw after a resolve goes on in the part and is stretched again; a clear
//     of the frame's surface drops the run; a new frame starts with nothing.
//   * The rectangles: the frame's viewport and scissor are the part's, a
//     scissor inside the frame goes outwards to whole pixels and stays inside
//     the part, a flipped viewport stays flipped, at every share the scene is
//     drawn at; the stretch is the whole part over the whole frame; at 58% the
//     two draws cover 206,712 pixels each where they covered 921,600.
#include "gpu/vulkan/post_scene.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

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

    void Set(const char* name, const char* value)
    {
#ifdef _WIN32
        _putenv_s(name, value ? value : "");
#else
        if (value) setenv(name, value, 1); else unsetenv(name);
#endif
    }

    using post_scene::Answer;
    using post_scene::Draw;
    using post_scene::Place;
    using post_scene::Rect;
    using post_scene::Run;
    using post_scene::Size;
    using post_scene::Viewport;

    constexpr Size kFrame{ 1280, 720 }, kScene{ 1024, 600 };
    // renderer_scene.cpp's shares of the scene's width and height.
    constexpr float kShares[] = { 0.92f, 0.84f, 0.76f, 0.70f, 0.64f, 0.58f, 0.52f, 0.46f, 0.40f };

    // The part of the scene a share draws, as renderer_scene.cpp makes it: even.
    Size PartAt(float share)
    {
        return { uint32_t(std::lround(float(kScene.width) * share / 2.0f)) * 2,
                 uint32_t(std::lround(float(kScene.height) * share / 2.0f)) * 2 };
    }
    const Size kPart = PartAt(0.58f);

    // The frame's draws, as the title's state says them: each under a scissor
    // of the whole frame.
    constexpr Draw kPoints{};                                               // no colour written
    constexpr Draw kComposite{ true, true, true, true, true, false };       // no blend; the scene's copy and a table
    constexpr Draw kBloom{ true, true, false, true, false, true };          // blended; a 256x150 copy alone
    constexpr Draw kBackdrop{ true, true, false, true, false, false };      // blended; a copy and a table
    constexpr Draw kInterface{ true, true, false, true, false, false };     // blended; the title's textures

    Run On()
    {
        Run run;
        run.on = true;
        run.frame = kFrame;
        return run;
    }

    // A draw in the part: answered, then recorded.
    bool InPart(Run& run, const Draw& draw, Size scenePart = kPart)
    {
        const Answer answer = run.Before(draw, scenePart);
        if (answer.place != Place::Part || answer.stretchFirst) return false;
        run.Drew();
        return true;
    }

    std::string Text(const Rect& r)
    {
        return std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.width) + "x" + std::to_string(r.height);
    }
}

int main()
{
    // ---- the key ----------------------------------------------------------------
    Set("MW2_POST_SCENE", nullptr);
    Check(!post_scene::Asked(), "unset, the key is off");
    Set("MW2_POST_SCENE", "0");
    Check(!post_scene::Asked(), "\"0\" is off");
    Set("MW2_POST_SCENE", "1");
    Check(post_scene::Asked(), "\"1\" is on");
    Set("MW2_POST_SCENE", nullptr);

    // ---- off: the frame as it was -------------------------------------------------
    {
        Run run;
        run.frame = kFrame;
        const Run before = run;
        bool untouched = true;
        for (const Draw& draw : { kPoints, kComposite, kBloom, kBackdrop, kInterface, kInterface })
        {
            const Answer answer = run.Before(draw, kPart);
            untouched &= answer.place == Place::Frame && !answer.stretchFirst && run == before;
        }
        Check(untouched, "off: every draw goes into the frame's surface, nothing is stretched, the run is as it was");
        Check(!run.BeforeRead() && !run.AtFrameEnd() && run == before, "off: nothing is stretched at the resolve or the frame's end");
    }

    // ---- on: the frame in play ----------------------------------------------------
    {
        Run run = On();
        const Run fresh = run;
        Answer answer = run.Before(kPoints, {});
        Check(answer.place == Place::Frame && !answer.stretchFirst && run == fresh,
              "the one-point draws that write no colour are drawn as they are and change nothing");
        Check(InPart(run, kComposite), "the composite is drawn in the part");
        Check(run.open && run.unstretched && run.part == kPart && run.Drawing() == kPart, "and opens the run at the scene's size");
        Check(InPart(run, kBloom, {}), "the bloom's add is drawn in the part");
        answer = run.Before(kInterface, {});
        Check(answer.place == Place::Frame && answer.stretchFirst, "the interface's first draw is drawn in the frame, after one stretch");
        Check(!run.open && !run.unstretched && run.closed, "and ends the run");
        answer = run.Before(kInterface, {});
        Check(answer.place == Place::Frame && !answer.stretchFirst, "the interface's next draw: the frame, no second stretch");
        answer = run.Before(kBloom, {});
        Check(answer.place == Place::Frame && !answer.stretchFirst, "a draw that samples a copy after the interface began is the frame's");
        answer = run.Before(kComposite, kPart);
        Check(answer.place == Place::Frame && !answer.stretchFirst, "and so is one that would have opened a run");
        Check(!run.BeforeRead(), "nothing is owed at the frame's resolve");
        Check(!run.AtFrameEnd() && run == fresh, "nor at the frame's end, and the next frame starts with nothing");
    }

    // ---- on: under a menu -----------------------------------------------------------
    {
        Run run = On();
        Check(InPart(run, kComposite) && InPart(run, kBloom, {}), "under a menu: the composite and the bloom's add in the part");
        Answer answer = run.Before(kBackdrop, {});
        Check(answer.place == Place::Frame && answer.stretchFirst,
              "the scene blurred behind the menu reads a colour table: the stretch first, then it in the frame");
        answer = run.Before(kInterface, {});
        Check(answer.place == Place::Frame && !answer.stretchFirst, "and the menu's draws in the frame");
    }

    // ---- a run opens when its draw is recorded ---------------------------------------
    {
        Run run = On();
        Answer answer = run.Before(kComposite, kPart);
        Check(answer.place == Place::Part && !run.open && run.Drawing() == kPart,
              "the composite is answered the part, and the run is not open until it is recorded");
        // Left out (its pipeline still compiling): no Drew().
        answer = run.Before(kBloom, {});
        Check(answer.place == Place::Frame && !answer.stretchFirst && run.closed,
              "with the composite left out the bloom's add goes into the frame, as without the key");
    }

    // ---- what does not open a run -----------------------------------------------------
    {
        Draw draw = kComposite;
        draw.replaces = false;
        Run run = On();
        Check(run.Before(draw, kPart).place == Place::Frame, "a first draw that blends does not open a run");
        draw = kComposite;
        draw.flat = false;
        run = On();
        Check(run.Before(draw, kPart).place == Place::Frame, "nor one that tests depth or stencil");
        draw = kComposite;
        draw.covers = false;
        run = On();
        Check(!run.Opens(draw, kPart) && run.Before(draw, kPart).place == Place::Frame,
              "nor one under a scissor of a part of the frame");
        draw = kComposite;
        draw.readsScene = false;
        run = On();
        Check(run.Before(draw, kPart).place == Place::Frame, "nor one that samples no kept part of the scene");
        run = On();
        Check(run.Before(kComposite, {}).place == Place::Frame, "nor one whose part has no size");
        run = On();
        Check(run.Before(kComposite, { 1296, 720 }).place == Place::Frame, "nor one whose part is larger than the frame");
        run = On();
        run.frame = {};
        Check(run.Before(kComposite, kPart).place == Place::Frame, "nor any before a frame was presented");
        run = On();
        Check(run.Opens(kComposite, kPart), "the composite would open a run");
        Check(InPart(run, kComposite), "a run is open");
        Check(!run.Opens(kComposite, kPart), "and a second composite would not open another");
        draw = kBloom;
        draw.flat = false;
        const Answer answer = run.Before(draw, {});
        Check(answer.place == Place::Frame && answer.stretchFirst, "a draw in it that tests depth ends it, after the stretch");
    }

    // ---- the frame's resolve, a clear, the frame's end ----------------------------------
    {
        Run run = On();
        Check(InPart(run, kComposite) && InPart(run, kBloom, {}), "no interface: the two draws in the part");
        Check(run.BeforeRead(), "the stretch comes before the frame's resolve");
        Check(!run.BeforeRead(), "once");
        Check(run.open && InPart(run, kBloom, {}), "a scene draw after the resolve goes on in the part");
        Check(run.BeforeRead(), "and is stretched again before the next read");
        Check(!run.AtFrameEnd(), "nothing is owed at the frame's end");

        run = On();
        Check(InPart(run, kComposite), "a run is open");
        run.Cleared();
        Check(!run.open && !run.unstretched && !run.BeforeRead(), "a clear of the frame's surface drops it: nothing is stretched");
        Check(InPart(run, kComposite), "and a composite after the clear opens a run again");
        Check(run.AtFrameEnd(), "a run still unstretched at the frame's end is stretched then");
        Check(!run.open && !run.unstretched && !run.closed, "and the next frame starts with nothing");
    }

    // ---- the rectangles ------------------------------------------------------------------
    Check(kPart == Size{ 594, 348 }, "58% of the 1024x600 scene is 594x348");
    Check(kPart.Pixels() == 206712 && kFrame.Pixels() == 921600, "the two draws cover 206,712 pixels each where they covered 921,600");
    {
        // The frame's viewport as the title's registers give it: scale 640 / -360, offset 640 / 360.
        Viewport viewport{ 0.0f, 720.0f, 1280.0f, -720.0f };
        Rect scissor{ 0, 0, 1280, 720 };
        post_scene::ToPart(viewport, scissor, kPart, kFrame);
        Check(viewport == Viewport{ 0.0f, 348.0f, 594.0f, -348.0f }, "the frame's viewport is the part's, to the bit, and stays flipped");
        Check(scissor == Rect{ 0, 0, 594, 348 }, "the frame's scissor is the part's: " + Text(scissor));

        // The right half and the lower half.
        viewport = { 640.0f, 360.0f, 640.0f, 360.0f };
        scissor = { 640, 360, 640, 360 };
        post_scene::ToPart(viewport, scissor, kPart, kFrame);
        Check(viewport == Viewport{ 297.0f, 174.0f, 297.0f, 174.0f }, "a quarter of the frame is a quarter of the part");
        Check(scissor == Rect{ 297, 174, 297, 174 }, "and its scissor with it: " + Text(scissor));

        // Whole pixels, outwards: 101 * 594 / 1280 = 46.87, (101 + 333) * 594 / 1280 = 201.4.
        scissor = { 101, 57, 333, 211 };
        viewport = {};
        post_scene::ToPart(viewport, scissor, kPart, kFrame);
        Check(scissor == Rect{ 46, 27, 156, 103 }, "a scissor inside the frame goes outwards to whole pixels: " + Text(scissor));

        // An empty scissor stays empty; one past the frame's edge is the renderer's to cut, and is not wrapped.
        scissor = { 640, 360, 0, 0 };
        post_scene::ToPart(viewport, scissor, kPart, kFrame);
        Check(scissor.width == 0 && scissor.height == 0, "an empty scissor stays empty");
        scissor = { -8, -8, 16, 16 };
        post_scene::ToPart(viewport, scissor, kPart, kFrame);
        Check(scissor == Rect{ -4, -4, 8, 8 }, "a scissor that starts before the frame keeps its sign: " + Text(scissor));

        // No frame: nothing is divided by nothing.
        viewport = { 1.0f, 2.0f, 3.0f, 4.0f };
        scissor = { 5, 6, 7, 8 };
        post_scene::ToPart(viewport, scissor, kPart, {});
        Check(viewport == Viewport{ 1.0f, 2.0f, 3.0f, 4.0f } && scissor == Rect{ 5, 6, 7, 8 }, "with no frame the rectangles are as they were");
    }
    for (const float share : kShares)
    {
        const Size part = PartAt(share);
        const std::string at = std::to_string(part.width) + "x" + std::to_string(part.height);
        Viewport viewport{ 0.0f, 720.0f, 1280.0f, -720.0f };
        Rect scissor{ 0, 0, 1280, 720 };
        post_scene::ToPart(viewport, scissor, part, kFrame);
        Check(viewport == Viewport{ 0.0f, float(part.height), float(part.width), -float(part.height) } &&
                  scissor == Rect{ 0, 0, part.width, part.height },
              "at " + at + " the frame's viewport and scissor are the part's");
        // Every scissor inside the frame stays inside the part, and covers what it covered.
        bool inside = true, covers = true;
        for (int32_t x = 0; x < 1280; x += 37)
            for (uint32_t width = 1; x + int32_t(width) <= 1280; width += 113)
            {
                Rect cut{ x, x * 720 / 1280, width, std::min(width, uint32_t(720 - x * 720 / 1280)) };
                const Rect asked = cut;
                Viewport none{};
                post_scene::ToPart(none, cut, part, kFrame);
                inside &= cut.x >= 0 && cut.y >= 0 && cut.x + int32_t(cut.width) <= int32_t(part.width) &&
                          cut.y + int32_t(cut.height) <= int32_t(part.height);
                covers &= int64_t(cut.x) * 1280 <= int64_t(asked.x) * part.width &&
                          int64_t(cut.x + int32_t(cut.width)) * 1280 >= int64_t(asked.x + int32_t(asked.width)) * part.width &&
                          int64_t(cut.y) * 720 <= int64_t(asked.y) * part.height &&
                          int64_t(cut.y + int32_t(cut.height)) * 720 >= int64_t(asked.y + int32_t(asked.height)) * part.height;
            }
        Check(inside, "at " + at + " a scissor inside the frame stays inside the part");
        Check(covers, "at " + at + " and cuts no pixel the draw would have covered");
        const post_scene::Stretch over = post_scene::Over(part, kFrame);
        Check(over.from == Rect{ 0, 0, part.width, part.height } && over.to == Rect{ 0, 0, 1280, 720 },
              "at " + at + " the stretch is the whole part over the whole frame");
    }

    std::fprintf(stdout, "post-scene: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
