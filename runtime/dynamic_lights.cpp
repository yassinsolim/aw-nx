// The lights a frame's effects add (Advanced Warfare's campaign: title.h,
// "dynamic lights"), and what the title draws again for each.
//
// MW2_TRACE_LIGHTS=<s>[,<s>...] (a diagnostic): at each of those seconds on
// MW2_CONSOLE's clock, the next view's lights are logged once the title has
// its list of what each lights: the limit the frame was given
// (r_dlightLimit), the lights the effects added with their origin, radius
// and colour and whether the view kept them, the ones drawn with, and for
// each of those how many draws its list of scene objects holds and how the
// objects in view lie to it -- how many have their box within its radius
// (lit: all their surfaces are drawn again) and how many do not, the
// nearest and the farthest of each. The objects in view are listed with
// their boxes, nearest the first light first.
#include <ppc_recomp_shared.h>
#include "title.h"
#include "console_queue.h"
#include "diagnostics.h"
#include "log.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#if MW2_DIAGNOSTICS && defined(T_R_ViewDynamicLights)

namespace
{
    struct LightTrace
    {
        std::vector<double> at;
        size_t next = 0;
    };

    LightTrace* Tracing()
    {
        static LightTrace* const trace = []() -> LightTrace* {
            const char* text = diag::Text("MW2_TRACE_LIGHTS");
            if (!text) return nullptr;
            LightTrace* t = new LightTrace;
            for (const char* at = text; *at; )
            {
                char* end = nullptr;
                const double seconds = std::strtod(at, &end);
                if (end == at) break;
                t->at.push_back(seconds);
                at = *end == ',' ? end + 1 : end;
            }
            return t;
        }();
        return trace;
    }

    uint32_t Word(const uint8_t* base, uint32_t address)
    {
        uint32_t value;
        std::memcpy(&value, base + address, 4);
        return __builtin_bswap32(value);
    }
    float Real(const uint8_t* base, uint32_t address) { return std::bit_cast<float>(Word(base, address)); }

    struct Light
    {
        uint32_t kind;
        float colour[3], origin[3], radius;
    };
    Light LightAt(const uint8_t* base, uint32_t at)
    {
        Light light{ base[at], {}, {}, Real(base, at + 0x38) };
        for (uint32_t i = 0; i < 3; i++)
        {
            light.colour[i] = Real(base, at + 8 + i * 4);
            light.origin[i] = Real(base, at + 0x2C + i * 4);
        }
        return light;
    }
    const char* KindOf(uint32_t kind) { return kind == 3 ? "omni" : kind == 2 ? "spot" : "light"; }

    // From a point to a box, as the title's test of an object against an
    // omni light takes it: 0 inside.
    float ToBox(const float* point, const float* low, const float* high)
    {
        float sum = 0.0f;
        for (uint32_t i = 0; i < 3; i++)
        {
            const float d = point[i] < low[i] ? low[i] - point[i] : point[i] > high[i] ? point[i] - high[i] : 0.0f;
            sum += d * d;
        }
        return std::sqrt(sum);
    }

    void LogLights(const uint8_t* base, double now)
    {
        constexpr uint32_t scene = T_DATA_Scene;
        const uint32_t frame = Word(base, T_DATA_FrameDataPtr), world = Word(base, T_DATA_WorldPtr);
        const uint32_t omnis = std::min(Word(base, scene + 0x74104), 32u), spots = std::min(Word(base, scene + 0x74088), 1u);
        const uint32_t drawn = frame ? Word(base, frame + 0x20C0) : 0;
        const uint32_t own = world ? Word(base, world + 0x28) : 0;
        LOGI("lights: at %.2f s: the frame's limit %u (r_dlightLimit); the effects added %u omni and %u spot; %u drawn with,"
             " after the level's own %u", now, Word(base, scene + 0x7408C), omnis, spots, drawn, own);
        for (uint32_t i = 0; i < spots + omnis; i++)
        {
            const bool spot = i < spots;
            const uint32_t at = spot ? scene + 0x74090 : scene + 0x74108 + (i - spots) * 0x70;
            const Light light = LightAt(base, at);
            const bool culled = spot ? Word(base, scene + 0x74100) != 0 : base[scene + 0x74F08 + (i - spots)] != 0;
            LOGK("lights:   added %s: at (%.0f, %.0f, %.0f), radius %.0f, colour (%.2f, %.2f, %.2f)%s", KindOf(light.kind),
                 light.origin[0], light.origin[1], light.origin[2], light.radius, light.colour[0], light.colour[1],
                 light.colour[2], culled ? ": outside the view, not drawn with" : "");
        }
        if (!frame || !drawn) return;

        // The scene objects the view kept, each with its box: the middle
        // and half the size (the second three are small and positive in
        // every object of a frame).
        struct Object { uint32_t index; float low[3], high[3], away; bool bones; };
        std::vector<Object> objects;
        const uint32_t count = std::min(Word(base, scene + 0x80D6C), 512u);
        uint32_t inView = 0;
        for (uint32_t i = 0; i < count; i++)
        {
            if (base[scene + 0x90574 + i] != 1) continue;
            inView++;
            Object object{ i, {}, {}, 0.0f, true };
            const uint32_t at = scene + 0x80D74 + i * 0x7C;
            for (uint32_t k = 0; k < 3; k++)
            {
                const float middle = Real(base, at + 0x2C + k * 4), half = Real(base, at + 0x38 + k * 4);
                object.low[k] = middle - half;
                object.high[k] = middle + half;
            }
            objects.push_back(object);
        }
        // The models without bones: a sphere, kept here as its box.
        const uint32_t models = std::min(Word(base, scene + 0x91380), 1024u);
        uint32_t modelsInView = 0;
        for (uint32_t i = 0; i < models; i++)
        {
            if (base[scene + 0xA438C + i] != 1) continue;
            modelsInView++;
            Object object{ i, {}, {}, 0.0f, false };
            const uint32_t at = scene + 0x9138C + i * 0x4C;
            const float radius = Real(base, at + 0x34);
            for (uint32_t k = 0; k < 3; k++)
            {
                const float centre = Real(base, at + 0x1C + k * 4);
                object.low[k] = centre - radius;
                object.high[k] = centre + radius;
            }
            objects.push_back(object);
        }
        LOGK("lights:   scene objects: %u with bones, %u of them in view; %u without, %u in view", count, inView, models,
             modelsInView);

        for (uint32_t i = 0; i < drawn && i < 4; i++)
        {
            const Light light = LightAt(base, frame + 0xD0C80 + (own + i) * 0x70);
            const uint32_t listed = Word(base, scene + 0x74F28 + i * 0x2008);
            uint32_t lit = 0, beyond = 0;
            float nearest = 1e30f, farthestLit = 0.0f, nearestBeyond = 1e30f;
            for (Object& object : objects)
            {
                const float away = ToBox(light.origin, object.low, object.high);
                if (i == 0) object.away = away;
                nearest = std::min(nearest, away);
                if (away <= light.radius) { lit++; farthestLit = std::max(farthestLit, away); }
                else { beyond++; nearestBeyond = std::min(nearestBeyond, away); }
            }
            LOGK("lights:   drawn with %u: %s at (%.0f, %.0f, %.0f), radius %.0f, colour (%.2f, %.2f, %.2f): %u draws of scene"
                 " objects on its list; of the objects in view %u have their box within its radius (the nearest %.0f away,"
                 " the farthest %.0f) and %u do not (the nearest of those %.0f away)", i, KindOf(light.kind),
                 light.origin[0], light.origin[1], light.origin[2], light.radius, light.colour[0], light.colour[1],
                 light.colour[2], listed, lit, objects.empty() ? 0.0 : double(nearest), double(farthestLit), beyond,
                 beyond ? double(nearestBeyond) : 0.0);
        }
        std::sort(objects.begin(), objects.end(), [](const Object& a, const Object& b) { return a.away < b.away; });
        for (size_t i = 0; i < objects.size() && i < 48; i++)
        {
            const Object& o = objects[i];
            LOGK("lights:     object %u%s: box (%.0f, %.0f, %.0f) to (%.0f, %.0f, %.0f), %.0f x %.0f x %.0f, %.0f from the first"
                 " light", o.index, o.bones ? "" : " (no bones)", o.low[0], o.low[1], o.low[2], o.high[0], o.high[1],
                 o.high[2], o.high[0] - o.low[0], o.high[1] - o.low[1], o.high[2] - o.low[2], o.away);
        }
    }
}

// (view, 1 for the frame's first view): the view's dynamic lights and what
// each lights.
GUEST_HOOK(T_R_ViewDynamicLights)
{
    GUEST_ORIG(T_R_ViewDynamicLights)(ctx, base);
    LightTrace* const trace = Tracing();
    if (!trace || trace->next >= trace->at.size()) return;
    const double now = console::Elapsed();
    if (now < trace->at[trace->next]) return;
    trace->next++;
    LogLights(base, now);
}

#endif
