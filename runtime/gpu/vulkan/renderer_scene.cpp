// MW2_SCENE_DYNAMIC: the scene drawn smaller while the graphics chip is late.
//
// The title makes its surfaces once, so a scene that follows the load cannot
// be the title's: its surfaces keep their size and the renderer draws into a
// part of them, from the first pixel. Every pass on a surface of the scene's
// pitch has its viewport and scissor taken to that part, and a resolve out
// of such a surface stretches the part over the rectangle the title names,
// so every texture the title reads back is the size it expects and nothing
// after the scene knows. The frame, with the HUD and the menus, is another
// surface and keeps its pixels.
//
// The share is stepped once a window of frames by what those frames took of
// the graphics chip, by its own clock (gpu_time.h): down when a frame takes
// more than the display gives it, up again when the step above would fit
// with room to spare. A Retroid Pocket Flip 2 (Adreno 650) in Modern Warfare
// 2's flight to the Gulag draws the 832x480 scene in 17 to 22 ms where the
// display gives 16.7 (46 to 58 frames a second), and a 640x368 one in 15 to
// 18 (55 to 60): the scene's pixels are what is left to give there
// (docs/android.md). It was on for that class of chip alone; under Android it
// is on for every chip now, since what decides it is the chip's time and not
// its name, and a chip with time in hand never leaves the first step. Where
// the sun's shadows are the runtime's to choose they go before the first
// pixel does (adaptive.h).
//
// In a sharper cutscene (load_boost.h, MW2_CUTSCENE_SHARP: an in-engine
// cutscene in the hand, the graphics chip and the memory raised as for a
// movie) a frame is given a cutscene's pace instead, kSharpHz, and the share
// goes up as far as the careful estimate says a frame still fits
// (adaptive::SharpLevel), not a step at a time; at its end the scene goes
// straight back to the step it had, before the clocks are given back.
//
// On the Switch a frame of play is given the frames' own pace instead, where
// that is longer than the display's period (scene_pace.h): the period they
// came at wherever the chip held none of them up, and that period less the
// renderer's wait for the chip where it did. A frame that waits for the
// title's threads or the renderer's anyway leaves the chip that time, and the
// scene is drawn larger in it at no frame's cost. The step above is judged by
// the share of the chip's time that grows with the pixels as measured
// (scene_pace::kPixels), and a step up that has to come down again within
// kHeld windows makes the next try wait twice as long, up to sixteen times.
// In performance mode (the processor at the console's own 1020 MHz),
// Induction's street took 16.3 ms of the chip and 29.6 of the thread a frame,
// and the scene stayed at 58% of its width for a period of 16.7 ms it never
// kept (30 frames a second); at the console's own clocks its garage view
// came every 30 ms with the chip at 22 and stayed at 58% as well.
#include "renderer_state.h"
#include "gpu_time.h"
#include "../../adaptive.h"
#include "../../frame_rate.h"
#include "../../load_boost.h"
#include "../../log.h"
#include "../../render_size.h"
#include "../../report.h"
#include "../../scene_pace.h"
#ifdef MW2_ANDROID
#include "../../android/android.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

#ifdef MW2_HAVE_VULKAN

namespace vk::renderer::detail
{
    namespace
    {
        // A window is long enough for the chip's times to have come back
        // (they are read a frame or two after the frame) and short enough to
        // follow a view that turns towards a city: a sixth of a second at 60.
        constexpr uint32_t kWindow = 10;
        // Frames left out after a step, whose times are still the old size's.
        constexpr uint32_t kSettle = 4;
        // Windows in a row with room for the step above before it is taken:
        // a second and a half, so the size does not pump at a view's edge.
        constexpr uint32_t kCalm = 9;
        // A sharper cutscene's frame is given two of the 60 Hz display's
        // refreshes, a cutscene's pace (load_boost.h): 33.3 ms of the chip
        // instead of 16.7.
        constexpr double kSharpHz = 30.0;
        // Windows in a row with room before a sharper cutscene's step up: a
        // cutscene's shot is seconds of one view, not play's turning. Once a
        // step up has had to come down again in it, kCalm.
        constexpr uint32_t kSharpCalm = 2;
        // A step up that comes down again within this many windows did not
        // hold: the next waits kCalm twice as long, and twice again, up to
        // sixteen times (kMostFails doublings); one that holds this long
        // clears the count.
        constexpr uint32_t kHeld = 12, kMostFails = 4;

        void Draw(uint32_t level)
        {
            State::Scene& scene = g.scene;
            scene.level = level;
            const float share = State::Scene::kShares[level];
            // Even, as the title's own sizes are.
            scene.drawnWidth = level ? uint32_t(std::lround(float(scene.width) * share / 2.0f)) * 2 : scene.width;
            scene.drawnHeight = level ? uint32_t(std::lround(float(scene.height) * share / 2.0f)) * 2 : scene.height;
        }

        // What a frame is given: the display's period, or the limit's where
        // that is longer.
        double FrameNanoseconds()
        {
            const double hz = frame_rate::DisplayHz();
            const double limit = double(frame_rate::Limit());
            double rate = limit > 0 && (hz <= 0 || limit < hz) ? limit : hz;
            return 1e9 / (rate > 0 ? rate : double(frame_rate::kConsole));
        }

        double SharpNanoseconds() { return std::max(FrameNanoseconds(), 1e9 / kSharpHz); }

        // What the renderer's thread has spent of its own so far: its waits
        // for the chip, the display and the recorder left out, as adaptive.cpp
        // counts it. The thread's work is the draws', not the pixels', so the
        // scene's size does not move it.
        uint64_t OwnSoFar()
        {
            const uint64_t executing = report::SpentSoFar(report::kExecuting);
            const uint64_t waits = report::SpentSoFar(report::kGpuWait) + report::SpentSoFar(report::kDisplayWait) +
                                   report::SpentSoFar(report::kRecorderWait);
            return executing > waits ? executing - waits : 0;
        }

        // What a frame of play is given (the file's head).
        double PlayNanoseconds()
        {
#ifdef MW2_SWITCH
            return g.scene.pace.Given(FrameNanoseconds());
#else
            return FrameNanoseconds();
#endif
        }

        // What a frame would take of the chip at the step above `level`,
        // from what it takes at `level` (`atFull`), with the scene's share of
        // it that grows with the pixels (StartScene: on the Switch the one
        // measured there, scene_pace::kPixels; elsewhere at most half of a
        // frame is taken to be its pixels -- the rest is vertices and the
        // frame's own passes -- which is on the careful side).
        double Above(double atFull, uint32_t level)
        {
            return scene_pace::At(atFull, State::Scene::kShares[level], State::Scene::kShares[level - 1],
                                  g.scene.pixels);
        }

        // A step of play's scene, with the window that made it, for a
        // diagnostics build's log (the log folds the repeats).
        void Stepped(uint32_t was, const scene_pace::Window& window, double given)
        {
            if constexpr (!diag::kOn) return;
            const State::Scene& scene = g.scene;
            LOGI("renderer: the scene %.0f%% -> %.0f%%%s: a frame every %.1f ms, the chip %.1f, the renderer's own %.1f,"
                 " its wait for the chip %.1f; given %.1f ms%s",
                 double(State::Scene::kShares[was]) * 100.0, double(State::Scene::kShares[scene.level]) * 100.0,
                 scene.sharp ? " (a sharper cutscene)" : "", window.periodNs / 1e6, window.chipNs / 1e6,
                 window.ownNs / 1e6, window.chipWaitNs / 1e6, given / 1e6,
                 scene.upFails ? " (a step up waits longer: one did not hold)" : "");
        }

        // The sharper cutscene begins or ends (loadboost::SharpScene). At its
        // end the scene goes straight back to the step it had when it began
        // (or stays smaller): the clocks are given back half a second on, and
        // play after a cutscene does not begin with the console's own clock
        // drawing the larger scene for the windows a step at a time takes.
        void Sharpen(bool on)
        {
            State::Scene& scene = g.scene;
            if (on == scene.sharp) return;
            scene.sharp = on;
            scene.backedOff = false;
            scene.calm = 0;
            scene.settle = kSettle;
            const uint32_t was = scene.level;
            if (on)
            {
                scene.before = was;
                LOGI("renderer: a sharper cutscene: the scene, at %.0f%% of its width, may be drawn up to its whole"
                     " %ux%u while a frame of the chip fits %.1f ms",
                     double(State::Scene::kShares[was]) * 100.0, scene.width, scene.height, SharpNanoseconds() / 1e6);
                return;
            }
            Draw(std::max(was, scene.before));
            LOGI("renderer: the sharper cutscene is over at %.0f%% of the scene's width: %.0f%% again",
                 double(State::Scene::kShares[was]) * 100.0, double(State::Scene::kShares[scene.level]) * 100.0);
        }
    }

    bool Stretches(VkFormat format, bool depth)
    {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(g.physical, format, &properties);
        VkFormatFeatureFlags wanted = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
        // Depth goes through as it is; colour is filtered.
        if (!depth) wanted |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        return (properties.optimalTilingFeatures & wanted) == wanted;
    }

    bool StartScene()
    {
        State::Scene& scene = g.scene;
        const char* const asked = env::Text("MW2_SCENE_DYNAMIC");
        bool on = asked ? env::Flag("MW2_SCENE_DYNAMIC") : false;
        // Wherever the run follows what the device sustains: under Android.
        if (!asked) on = adaptive::On();
        // Diagnostic, MW2_SCENE_SHARE=<percent>[,<frames>]: that share for the
        // whole run, or it and the whole scene in turn, so many frames each
        // -- two pictures of one view, to compare.
        unsigned fixed = 0, turn = 0;
        if (const char* const share = env::Text("MW2_SCENE_SHARE")) std::sscanf(share, "%u,%u", &fixed, &turn);
        if (!on && !fixed) return false;
        const render::Size size = render::SceneAsked(), frame = render::Frame();
        // A surface is a whole number of EDRAM tiles wide, and the scene's
        // are told from the frame's by that width.
        const uint32_t pitch = (size.width + 79) / 80 * 80;
        if (pitch == (frame.width + 79) / 80 * 80 || g.scale != 1)
        {
            LOGI("renderer: the scene keeps its size: %s", g.scale != 1 ? "MW2_SCALE draws it larger"
                                                                         : "its surfaces are as wide as the frame's");
            return false;
        }
        scene.on = true;
        scene.pitch = pitch;
        scene.width = size.width;
        scene.height = size.height;
#ifdef MW2_SWITCH
        scene.pixels = scene_pace::kPixels;
        scene.room = scene_pace::kRoom;
#endif
        // Diagnostic: another share of the chip's time for the pixels, and
        // another share of a frame's time for the step above, in percent.
        if (const uint64_t pixels = diag::Number("MW2_SCENE_PIXELS"); pixels && pixels <= 100)
            scene.pixels = double(pixels) / 100.0;
        if (const uint64_t room = diag::Number("MW2_SCENE_ROOM"); room && room <= 100)
            scene.room = double(room) / 100.0;
        Draw(0);
        if (fixed)
        {
            uint32_t level = State::Scene::kLevels - 1;
            while (level && State::Scene::kShares[level] * 100.0f < float(fixed)) level--;
            scene.fixed = level;
            scene.turn = turn;
            scene.stepping = false;
            Draw(level);
        }
        LOGI("renderer: the %ux%u scene is drawn smaller while the graphics chip is late, down to %ux%u%s;"
             " MW2_SCENE_DYNAMIC=0 keeps its size",
             scene.width, scene.height,
             uint32_t(std::lround(float(scene.width) * State::Scene::kShares[State::Scene::kLevels - 1] / 2.0f)) * 2,
             uint32_t(std::lround(float(scene.height) * State::Scene::kShares[State::Scene::kLevels - 1] / 2.0f)) * 2,
             scene.stepping ? "" : " (MW2_SCENE_SHARE says when instead)");
        // MW2_SCENE_TEXTURE_LOD=<percent>: the scene's textures sampled that
        // share of the way from the mip the drawn part takes to the one the
        // whole scene would (renderer_draw.cpp): 100 at 58% of the width is
        // 0.79 of a level finer. Where pixel shaders read their record's
        // texels, which carry each texture's bias (the Switch's NVK).
        if (const uint64_t lod = std::min<uint64_t>(env::Number("MW2_SCENE_TEXTURE_LOD"), 100))
        {
            if (vk::pipeline::PixelTexels())
            {
                g.sceneLodShare = float(lod) / 100.0f;
                LOGI("renderer: the scene's textures are sampled %llu%% of the way to the whole scene's mip while it"
                     " is drawn smaller (MW2_SCENE_TEXTURE_LOD): %.2f of a level finer at %.0f%% of its width",
                     (unsigned long long)lod, -double(g.sceneLodShare) * std::log2(double(
                                                   State::Scene::kShares[State::Scene::kLevels - 1])),
                     double(State::Scene::kShares[State::Scene::kLevels - 1]) * 100.0);
            }
            else
                LOGW("renderer: MW2_SCENE_TEXTURE_LOD does nothing here: the pixel shaders do not read their"
                     " textures' bias from the draw's record (MW2_PIXEL_TEXELS)");
        }
        return true;
    }

    void SceneFrame(bool world)
    {
        State::Scene& scene = g.scene;
        if (!scene.on) return;
        if (!world)
        {
            // A menu or a loading screen says nothing of the scene, nor of
            // play's pace.
            scene.frames = 0;
            scene.settle = kSettle;
            scene.ownNs = 0;
            scene.pace.Clear();
            return;
        }
        if (scene.stepping) Sharpen(loadboost::SharpScene());
        scene.framesAt[scene.level]++;
        if (scene.sharp) scene.sharpAt[scene.level]++;
        report::Scene(uint32_t(std::lround(State::Scene::kShares[scene.level] * 100.0f)));
        if (!scene.stepping)
        {
            if (scene.turn && ++scene.frames >= scene.turn)
            {
                scene.frames = 0;
                Draw(scene.level ? 0 : scene.fixed);
            }
            return;
        }
        if (scene.settle)
        {
            if (!--scene.settle)
            {
                scene.busyAt = vk::gpu_time::Busy();
                scene.ownAt = OwnSoFar();
                scene.waitAt = report::SpentSoFar(report::kGpuWait);
                scene.windowAt = std::chrono::steady_clock::now();
                scene.frames = 0;
            }
            return;
        }
        if (++scene.frames < kWindow) return;
        const auto now = std::chrono::steady_clock::now();
        const uint64_t busy = vk::gpu_time::Busy();
        const double taken = double(busy - scene.busyAt) / double(kWindow);
        const uint64_t own = OwnSoFar();
        const double ownTaken = own > scene.ownAt ? double(own - scene.ownAt) / double(kWindow) : 0.0;
        const uint64_t wait = report::SpentSoFar(report::kGpuWait);
        scene_pace::Window window;
        window.periodNs = double(std::chrono::duration_cast<std::chrono::nanoseconds>(now - scene.windowAt).count()) /
                          double(kWindow);
        window.chipNs = taken;
        window.chipWaitNs = wait > scene.waitAt ? double(wait - scene.waitAt) / double(kWindow) : 0.0;
        scene.busyAt = busy;
        scene.ownAt = own;
        scene.waitAt = wait;
        scene.windowAt = now;
        scene.frames = 0;
        scene.windows++;
        // Over windows: one window of a texture's upload or a view's first
        // draws is not the thread's pace.
        scene.ownNs = scene.ownNs > 0 ? 0.75 * scene.ownNs + 0.25 * ownTaken : ownTaken;
        window.ownNs = scene.ownNs;
        scene.pace.Feed(window);
        // Room on the chip for the scene's sharpening (renderer_postscene.cpp):
        // the gap between nine tenths and ChipHeld's busy share keeps the
        // sharpening's own half a millisecond from turning it off again.
        if (scene_pace::ChipHeld(window)) scene.sharpenRoom = false;
        else if (window.chipNs < 0.9 * window.periodNs) scene.sharpenRoom = true;
        // A step up that has held kHeld windows was right: the next is tried
        // after kCalm again.
        if (scene.upAt && scene.windows - scene.upAt >= kHeld)
        {
            scene.upAt = 0;
            scene.upFails = 0;
        }

        const double given = scene.sharp ? SharpNanoseconds() : PlayNanoseconds();
        // What the frame would take with the chip's clock at its fastest: the
        // governor holds the clock down while there is time in hand, and a
        // frame that only looks long for that is not a reason to draw less.
        double atFull = taken;
#ifdef MW2_ANDROID
        atFull *= android::perf::AdrenoClockShare();
#endif
        const uint32_t last = State::Scene::kLevels - 1;
        if ((taken > 0.97 * given || atFull > 0.90 * given) && scene.level < last)
        {
            // The sun's shadows before the scene's pixels, where they are the
            // runtime's choice and on: the title takes a few frames to stop
            // drawing them, and the windows after that say what is left. Not
            // in a sharper cutscene: they are play's to give up.
            if (!scene.sharp && adaptive::GiveUpShadows())
            {
                scene.settle = 3 * kSettle;
                scene.calm = 0;
                return;
            }
            // Two steps where one would still leave it late.
            const uint32_t was = scene.level;
            Draw(std::min(last, scene.level + (atFull > 1.12 * given ? 2u : 1u)));
            scene.settle = kSettle;
            scene.calm = 0;
            if (scene.sharp) scene.backedOff = true;
            // Down again soon after a step up: that step did not hold.
            else if (scene.upAt && scene.windows - scene.upAt < kHeld)
                scene.upFails = std::min(scene.upFails + 1, kMostFails);
            scene.upAt = 0;
            Stepped(was, window, given);
            return;
        }
        if (!scene.level) return;
        if (scene.sharp)
        {
            // As far up as the careful estimate allows, after kSharpCalm
            // windows with room for it.
            const uint32_t up = adaptive::SharpLevel(State::Scene::kShares, scene.level, atFull, 0.82 * given);
            scene.calm = up < scene.level ? scene.calm + 1 : 0;
            if (scene.calm >= (scene.backedOff ? kCalm : kSharpCalm))
            {
                Draw(up);
                scene.settle = kSettle;
                scene.calm = 0;
            }
            return;
        }
        // The step above, by what its pixels would add to the chip's time.
        scene.calm = Above(atFull, scene.level) < scene.room * given ? scene.calm + 1 : 0;
        if (scene.calm >= kCalm << scene.upFails)
        {
            const uint32_t was = scene.level;
            Draw(scene.level - 1);
            scene.settle = kSettle;
            scene.calm = 0;
            scene.upAt = scene.windows;
            Stepped(was, window, given);
        }
    }

    adaptive::Scene SceneNow()
    {
        const State::Scene& scene = g.scene;
        adaptive::Scene now;
        // A fixed share (MW2_SCENE_SHARE) follows nothing.
        now.dynamic = scene.on && scene.stepping;
        now.level = scene.level;
        now.levels = State::Scene::kLevels;
        now.percent = scene.on ? uint32_t(std::lround(State::Scene::kShares[scene.level] * 100.0f)) : 100;
        return now;
    }

    void SceneReport()
    {
        const State::Scene& scene = g.scene;
        uint64_t frames = 0;
        for (const uint64_t at : scene.framesAt) frames += at;
        if (!scene.on || !frames) return;
        char line[State::Scene::kLevels * 32];
        int length = 0;
        for (uint32_t level = 0; level < State::Scene::kLevels; level++)
            length += std::snprintf(line + length, sizeof line - size_t(length), "%s%.0f%% of its width in %.1f%%",
                                    level ? ", " : "", double(State::Scene::kShares[level]) * 100.0,
                                    100.0 * double(scene.framesAt[level]) / double(frames));
        LOGI("renderer: the %ux%u scene was drawn at %s of the world's %llu frames", scene.width, scene.height,
             line, (unsigned long long)frames);
        uint64_t sharp = 0;
        for (const uint64_t at : scene.sharpAt) sharp += at;
        if (!sharp) return;
        length = 0;
        for (uint32_t level = 0; level < State::Scene::kLevels; level++)
            length += std::snprintf(line + length, sizeof line - size_t(length), "%s%.0f%% of its width in %.1f%%",
                                    level ? ", " : "", double(State::Scene::kShares[level]) * 100.0,
                                    100.0 * double(scene.sharpAt[level]) / double(sharp));
        LOGI("renderer: in sharper cutscenes it was drawn at %s of their %llu frames", line, (unsigned long long)sharp);
    }

    void ToDrawnScene(VkViewport& viewport, VkRect2D& scissor)
    {
        const float across = float(g.scene.drawnWidth) / float(g.scene.width);
        const float down = float(g.scene.drawnHeight) / float(g.scene.height);
        viewport.x *= across;
        viewport.width *= across;
        viewport.y *= down;
        viewport.height *= down;
        // Outwards: a scissor of the whole scene is the whole part.
        const int32_t right = int32_t(std::ceil(float(scissor.offset.x + int64_t(scissor.extent.width)) * across));
        const int32_t bottom = int32_t(std::ceil(float(scissor.offset.y + int64_t(scissor.extent.height)) * down));
        scissor.offset.x = int32_t(std::floor(float(scissor.offset.x) * across));
        scissor.offset.y = int32_t(std::floor(float(scissor.offset.y) * down));
        scissor.extent.width = uint32_t(std::max(0, right - scissor.offset.x));
        scissor.extent.height = uint32_t(std::max(0, bottom - scissor.offset.y));
    }

    VkImageBlit SceneBlit(const Target& from, VkImageAspectFlags aspect, VkOffset2D at, VkOffset2D into,
                          uint32_t width, uint32_t height)
    {
        const float across = float(from.drawnWidth) / float(g.scene.width);
        const float down = float(from.drawnHeight) / float(g.scene.height);
        // A rectangle that reaches the scene's edge stops a pixel short of
        // the part's: the filter reads a pixel past where it is told to, and
        // what lies past the part is an older frame's.
        const auto end = [](uint32_t titles, uint32_t scenes, uint32_t drawn, float share) {
            return titles >= scenes ? int32_t(drawn) - 1 : int32_t(std::ceil(float(titles) * share));
        };
        VkImageBlit blit{};
        blit.srcSubresource = { aspect, 0, 0, 1 };
        blit.srcOffsets[0] = { int32_t(std::floor(float(at.x) * across)), int32_t(std::floor(float(at.y) * down)), 0 };
        blit.srcOffsets[1] = { end(uint32_t(at.x) + width, g.scene.width, from.drawnWidth, across),
                               end(uint32_t(at.y) + height, g.scene.height, from.drawnHeight, down), 1 };
        blit.srcOffsets[1].x = std::max(blit.srcOffsets[1].x, blit.srcOffsets[0].x + 1);
        blit.srcOffsets[1].y = std::max(blit.srcOffsets[1].y, blit.srcOffsets[0].y + 1);
        blit.dstSubresource = blit.srcSubresource;
        blit.dstOffsets[0] = { into.x, into.y, 0 };
        blit.dstOffsets[1] = { into.x + int32_t(width), into.y + int32_t(height), 1 };
        return blit;
    }
}

#endif  // MW2_HAVE_VULKAN
