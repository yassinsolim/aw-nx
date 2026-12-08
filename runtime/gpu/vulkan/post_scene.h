#pragma once
// MW2_POST_SCENE: the title's scene draws into its frame, at the scene's size
// (renderer_postscene.cpp; docs/rendering.md has the frame's end as traced).
// The rule alone, with nothing of Vulkan in it, so tests/post_scene_test.cpp
// checks it on a PC.
//
// The scene drawn smaller (renderer_scene.cpp) leaves the frame's surface
// alone, and the title's last scene draws go into that surface: Advanced
// Warfare's post composite and its bloom's add each cover the display's
// 1280x720 where the scene is 594x348 (58% of its width), 6.6 and 2.2 ms of
// the Switch's chip a frame in the hand at Induction's first checkpoint (5
// December 2026). With the key those draws go into an image aside of exactly
// the size the scene was drawn at -- the part -- and one linear stretch takes
// the part over the frame before the first draw that is not one of them.
//
// Which draws, by what the title's own state says of a draw into the frame's
// surface (Draw): the first replaces what is there under a scissor of the
// whole frame and samples the copy of the scene (the composite); those after
// it sample resolves' copies and nothing else (the bloom's add). A draw that
// samples a texture of the title's own -- the interface's, and the scene
// blurred behind a menu, which reads a colour table -- ends the run: the part
// is stretched over the frame first, and that draw and all after it are drawn
// into the frame as before.
#include "../../env.h"

#include <algorithm>
#include <cstdint>

namespace post_scene
{
    // Off unless asked for; the Switch's campaign asks (horizon::ApplyDefaults).
    inline bool Asked() { return env::Flag("MW2_POST_SCENE"); }

    struct Size
    {
        uint32_t width = 0, height = 0;
        bool operator==(const Size&) const = default;
        uint64_t Pixels() const { return uint64_t(width) * height; }
    };

    // A viewport and a scissor as Vulkan has them, in pixels.
    struct Viewport
    {
        float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f;
        bool operator==(const Viewport&) const = default;
    };
    struct Rect
    {
        int32_t x = 0, y = 0;
        uint32_t width = 0, height = 0;
        bool operator==(const Rect&) const = default;
    };

    // What the registers and the bindings say of a draw into the frame's
    // surface.
    struct Draw
    {
        // A colour write mask of some, in a mode that draws colour.
        bool writesColour = false;
        // Neither a depth test nor a stencil test.
        bool flat = false;
        // No blend, every channel written, no alpha test: what was there is gone.
        bool replaces = false;
        // Its scissor is the whole frame.
        bool covers = false;
        // Samples the copy of a scene surface drawn smaller, whose part was
        // kept at the copy's last resolve.
        bool readsScene = false;
        // Samples a texture, and every texture it samples is a resolve's copy.
        bool readsOnlyCopies = false;
    };

    enum class Place : uint8_t
    {
        Frame,  // the frame's surface, as the title says
        Part,   // the image aside, at the scene's size
    };

    struct Answer
    {
        Place place = Place::Frame;
        // The part is to be stretched over the frame before this draw.
        bool stretchFirst = false;
    };

    // A frame's run of scene draws into the frame's surface.
    struct Run
    {
        bool on = false;            // the key, where the scene can be drawn smaller
        // The part holds the frame's picture so far.
        bool open = false;
        // ... and has draws the frame's surface has not been given.
        bool unstretched = false;
        // A draw that is not the scene's has gone into the frame's surface
        // this frame: nothing after it is the scene's.
        bool closed = false;
        // The part's size while the run is open, the size the next opening
        // draw would give it, and the frame's.
        Size part{}, asked{}, frame{};

        bool operator==(const Run&) const = default;

        // The size a draw answered Place::Part is drawn in.
        Size Drawing() const { return open ? part : asked; }

        // Whether a draw would open a run: the first of a frame's that
        // writes colour into the frame's surface, where it replaces the whole
        // frame and samples a kept part of the scene no larger than the frame.
        bool Opens(const Draw& draw, Size scenePart) const
        {
            return on && !open && !closed && draw.writesColour && draw.flat && draw.replaces && draw.covers &&
                   draw.readsScene && scenePart.width && scenePart.height && scenePart.width <= frame.width &&
                   scenePart.height <= frame.height;
        }

        // A draw into the frame's surface is about to be made. `scenePart` is
        // the size of the kept part it samples, where it samples one.
        Answer Before(const Draw& draw, Size scenePart)
        {
            Answer answer;
            // A draw that writes no colour is neither: it is drawn as it is,
            // and what the part and the frame hold is what they held.
            if (!on || !draw.writesColour) return answer;
            const bool scenes = open ? draw.flat && draw.readsOnlyCopies : Opens(draw, scenePart);
            if (scenes)
            {
                if (!open) asked = scenePart;
                answer.place = Place::Part;
                return answer;
            }
            answer.stretchFirst = unstretched;
            open = unstretched = false;
            closed = true;
            return answer;
        }

        // A draw answered Place::Part was recorded. A run opens here and not
        // at the answer: a draw can be left out after its target was chosen
        // (a pipeline still compiling), and the draws after it would then
        // blend onto a part that holds an older frame.
        void Drew()
        {
            if (!open)
            {
                open = true;
                part = asked;
            }
            unstretched = true;
        }

        // The frame's surface is about to be read (a resolve out of it):
        // whether the part is to be stretched over it first. The run stays
        // open: the part still holds the picture, and a scene draw after
        // this goes on in it.
        bool BeforeRead()
        {
            const bool stretch = unstretched;
            unstretched = false;
            return stretch;
        }

        // The frame's surface was cleared: what the part holds is no longer
        // the frame's.
        void Cleared() { open = unstretched = false; }

        // The frame was presented: whether a stretch is still owed, and the
        // next frame starts with nothing.
        bool AtFrameEnd()
        {
            const bool stretch = unstretched;
            open = unstretched = closed = false;
            part = asked = Size{};
            return stretch;
        }
    };

    // The title's viewport and scissor, in the frame's pixels, taken to the
    // part's: the viewport by the part's size over the frame's, the scissor
    // outwards in whole pixels, so a scissor of the whole frame is the whole
    // part and no pixel a draw would have covered is cut.
    inline void ToPart(Viewport& viewport, Rect& scissor, Size part, Size frame)
    {
        if (!frame.width || !frame.height) return;
        // Multiplied first: 1280 x 594 / 1280 is 594 to the bit, where 594 /
        // 1280 is no binary fraction.
        viewport.x = viewport.x * float(part.width) / float(frame.width);
        viewport.width = viewport.width * float(part.width) / float(frame.width);
        viewport.y = viewport.y * float(part.height) / float(frame.height);
        viewport.height = viewport.height * float(part.height) / float(frame.height);
        const auto down = [](int64_t value, int64_t by) { return value >= 0 ? value / by : -((-value + by - 1) / by); };
        const auto up = [](int64_t value, int64_t by) { return value >= 0 ? (value + by - 1) / by : -(-value / by); };
        const int64_t left = down(int64_t(scissor.x) * part.width, frame.width);
        const int64_t top = down(int64_t(scissor.y) * part.height, frame.height);
        const int64_t right = up((int64_t(scissor.x) + scissor.width) * part.width, frame.width);
        const int64_t bottom = up((int64_t(scissor.y) + scissor.height) * part.height, frame.height);
        scissor.x = int32_t(left);
        scissor.y = int32_t(top);
        scissor.width = uint32_t(std::max<int64_t>(0, right - left));
        scissor.height = uint32_t(std::max<int64_t>(0, bottom - top));
    }

    // The one stretch: the whole part over the whole frame. The image aside
    // is exactly the part's size, so the filter clamps at the picture's own
    // edge and no texel past the part is read.
    struct Stretch
    {
        Rect from, to;
    };
    inline Stretch Over(Size part, Size frame)
    {
        return { { 0, 0, part.width, part.height }, { 0, 0, frame.width, frame.height } };
    }
}
