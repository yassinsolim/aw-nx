// MW2_LOD_BIAS=<1 to 8>: how many times nearer than on the console a model
// changes to its coarser meshes. 1, and unset, is the console's. The Switch
// sets 4 while the frame is adaptive (switch/system_switch.cpp), and a graphics
// level (MW2_PRESET, graphics_preset.h) gives its own: High 1, Medium 1.5,
// Low 2, Very low and Lowest 4.
//
// Advanced Warfare's three executables have the same function (title.h) and
// the same dead settings: R_RegisterDvars (sub_825A3C08 in its campaign)
// registers r_forceLod and r_*LodDist for a XModelSetTestLods (sub_824D71F0)
// that is a `blr`. Its r_clampLodScale (0 to 2) is a floor under both of the
// scales its callers multiply the distance by (sub_825D07A0), the cull's as
// well as the meshes', so raising it would also stop drawing models sooner.
//
// A model carries up to four meshes, each with the distance it is drawn
// within, and XModelGetLodForDist picks one: the first whose distance the
// model's own (scaled for the field of view by its callers) is under. The
// title registers the PC game's settings for this -- r_highLodDist,
// r_mediumLodDist, r_lowLodDist, r_lowestLodDist and r_forceLod, cheats all
// (R_RegisterDvars, sub_823A2F98 in the disc's campaign) -- but what they
// would set, XModelSetTestLods (sub_82300BC8), is a lone `blr` in the
// console's build: forcing the lowest mesh with them draws the same indices
// as before. The PC's r_lodScaleRigid and r_lodBiasRigid are not in the
// executables at all. So the choice is made here, where every caller passes:
// the first of the function's two distances, the one the meshes are compared
// with, is multiplied. The second, which only decides whether a model beyond
// its last mesh's distance is drawn at all, is left alone, so nothing
// disappears sooner than on the console and what a player can see of another
// is the same on every device in a match.
//
// With a graphics level that sets a draw distance (graphics_preset.h), the
// second distance has one more use, for the world's static models alone: a
// model whose distance is well past the draw distance is not sent at all.
// The title's own cull already has a far plane built from `r_zfar`, so what
// lies wholly beyond is not collected; what this takes is the models that were
// collected with a cell that reaches past it and which the graphics chip would
// clip. The distance it is compared with is the model's own from the eye, not
// its depth, and wider than the plane's at the view's corners, so the limit is
// a multiple of the draw distance (graphics_preset.h's FarSlack). Which
// callers are the world's static passes is each executable's own, kept in
// graphics_preset.cpp with the dvars' routine. MW2_PRESET_FAR=0 sends them,
// `count` counts them without leaving any out.
#include <ppc_recomp_shared.h>
#include "title.h"
#include "console_queue.h"
#include "diagnostics.h"
#include "env.h"
#include "graphics_preset.h"
#include "live_options.h"
#include "log.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
// Whether memory is there to read (kernel32), declared here: the system's
// own header brings macros the recompiled code's names meet.
extern "C" __declspec(dllimport) int __stdcall IsBadReadPtr(const void* address, uintptr_t bytes);
#endif

#ifdef T_XModelGetLodForDist

namespace
{
    constexpr double kConsole = 1.0, kMost = 8.0;
    // 0 until the switch has been read.
    std::atomic<double> g_bias{ 0.0 };

    double Given(double asked)
    {
        if (!(asked >= kConsole && asked <= kMost))
        {
            LOGW("detail: MW2_LOD_BIAS is from 1 to 8, not %g", asked);
            return kConsole;
        }
        if (asked != kConsole)
            LOGI("detail: a model changes to its coarser meshes %g times nearer than on the console (MW2_LOD_BIAS)", asked);
        return asked;
    }

    double Bias()
    {
        double bias = g_bias.load(std::memory_order_relaxed);
        if (bias != 0.0) return bias;
        const double given = Given(env::Real("MW2_LOD_BIAS", kConsole));
        // A bias set while this read the switch is the newer of the two.
        return g_bias.compare_exchange_strong(bias, given, std::memory_order_relaxed) ? given : bias;
    }

    // MW2_TRACE_LOD=<s>[,<s>...] (a diagnostic): at each of those seconds
    // on MW2_CONSOLE's clock, every call of the next second is counted by
    // caller and model, and the table is logged: the model's name, the
    // distances its meshes are drawn within, the two distances the callers
    // passed (the first as the title gave it, before the bias), which mesh
    // was chosen and which the console's own rule (bias 1) chooses. Which
    // callers the effects' models come through, and whether the bias
    // reaches them, is read from it. The first time a model is seen its
    // mesh records are logged raw, with what their words point at, so a
    // draw's index buffer can be put to a model's mesh.
    struct LodTrace
    {
        struct Row
        {
            uint64_t calls = 0;
            double least = 1e30, most = 0.0, cullLeast = 1e30, cullMost = 0.0;
            uint32_t chosen[6]{}, console[6]{};     // -1, 0, 1, 2, 3, more
        };
        std::vector<double> at;
        size_t next = 0;
        double until = 0.0;
        bool open = false;
        std::mutex lock;
        std::map<std::pair<uint32_t, uint32_t>, Row> rows;
        std::set<uint32_t> described;
    };

    LodTrace* Tracing()
    {
        static LodTrace* const trace = []() -> LodTrace* {
            const char* text = diag::Text("MW2_TRACE_LOD");
            if (!text) return nullptr;
            LodTrace* t = new LodTrace;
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

    // The title's rule (T_XModelGetLodForDist), for a model's own distances.
    int32_t MeshFor(const uint8_t* base, uint32_t model, double distance, double cull)
    {
        const int32_t last = int8_t(base[model + 268]) - 1;
        for (int32_t i = 0; i < last; i++)
            if (distance < double(std::bit_cast<float>(Word(base, model + 76 + uint32_t(i) * 48)))) return i;
        if (last >= 0 && cull < double(std::bit_cast<float>(Word(base, model + 76 + uint32_t(last) * 48)))) return last;
        return -1;
    }

    std::string NameOf(const uint8_t* base, uint32_t model)
    {
        const uint32_t name = Word(base, model);
        if (name < 0x82000000u || name >= 0xC0000000u) return "?";
        std::string out;
        for (uint32_t i = 0; i < 63; i++)
        {
            const char c = char(base[name + i]);
            if (c < 32 || c > 126) break;
            out += c;
        }
        return out;
    }

    void LogTrace(LodTrace& t, const uint8_t* base, double bias)
    {
        LOGI("lod: %zu callers and models in one second from %.2f s on the console's clock, bias %g:", t.rows.size(),
             t.until - 1.0, bias);
        for (const auto& [key, row] : t.rows)
        {
            const uint32_t model = key.second;
            const int32_t lods = int8_t(base[model + 268]);
            char within[96] = "", chosen[96] = "", console[96] = "";
            int n = 0;
            for (int32_t i = 0; i < lods && i < 4; i++)
                n += std::snprintf(within + n, sizeof within - size_t(n), "%s%.0f", i ? " " : "",
                                   double(std::bit_cast<float>(Word(base, model + 76 + uint32_t(i) * 48))));
            n = 0;
            for (int i = 0; i < 6; i++)
                if (row.chosen[i]) n += std::snprintf(chosen + n, sizeof chosen - size_t(n), " %d:%u", i - 1, row.chosen[i]);
            n = 0;
            for (int i = 0; i < 6; i++)
                if (row.console[i]) n += std::snprintf(console + n, sizeof console - size_t(n), " %d:%u", i - 1, row.console[i]);
            LOGK("lod: caller %08X model %08X %-44s %6llu calls, distance %.0f to %.0f (cull %.0f to %.0f), meshes within [%s];"
                 " chosen%s; the console's%s", key.first, model, NameOf(base, model).c_str(),
                 (unsigned long long)row.calls, row.least, row.most, row.cullLeast, row.cullMost, within, chosen, console);
        }
    }

    void Describe(const uint8_t* base, uint32_t model)
    {
        const int32_t lods = int8_t(base[model + 268]);
        for (int32_t i = 0; i < lods && i < 4; i++)
        {
            char line[400];
            int n = std::snprintf(line, sizeof line, "lod: model %08X %s mesh %d:", model, NameOf(base, model).c_str(), i);
            uint32_t words[12];
            for (uint32_t w = 0; w < 12; w++)
            {
                words[w] = Word(base, model + 76 + uint32_t(i) * 48 + w * 4);
                n += std::snprintf(line + n, sizeof line - size_t(n), " %08X", words[w]);
            }
            LOGK("%s", line);
            // What a word that reads as an address of the title's points at:
            // where the system can say the memory is there to read.
#ifdef _WIN32
            for (uint32_t w = 1; w < 12; w++)
            {
                const uint32_t p = words[w];
                if (p < 0x82000000u || p >= 0xBFFFF000u || (p & 3)) continue;
                if (IsBadReadPtr(base + p, 28 * 4)) continue;
                char target[420];
                n = std::snprintf(target, sizeof target, "lod: model %08X mesh %d word %u -> %08X:", model, i, w, p);
                for (uint32_t k = 0; k < 28; k++)
                    n += std::snprintf(target + n, sizeof target - size_t(n), " %08X", Word(base, p + k * 4));
                LOGK("%s", target);
            }
#endif
        }
    }

    void NoteTrace(LodTrace& t, const uint8_t* base, uint32_t lr, uint32_t model, double distance, double cull,
                   double bias, int32_t chosen)
    {
        std::lock_guard<std::mutex> guard(t.lock);
        const double now = console::Elapsed();
        if (!t.open)
        {
            if (t.next >= t.at.size() || now < t.at[t.next]) return;
            t.open = true;
            t.until = now + 1.0;
            t.rows.clear();
        }
        else if (now >= t.until)
        {
            LogTrace(t, base, bias);
            t.open = false;
            t.next++;
            return;
        }
        LodTrace::Row& row = t.rows[{ lr, model }];
        row.calls++;
        row.least = std::min(row.least, distance);
        row.most = std::max(row.most, distance);
        row.cullLeast = std::min(row.cullLeast, cull);
        row.cullMost = std::max(row.cullMost, cull);
        row.chosen[std::clamp(chosen, -1, 4) + 1]++;
        row.console[std::clamp(MeshFor(base, model, distance, cull), -1, 4) + 1]++;
        if (t.described.insert(model).second) Describe(base, model);
    }
}

// (model, the distance its meshes are compared with, the distance its last
// mesh is culled by) -> the mesh, or -1 for none
GUEST_HOOK(T_XModelGetLodForDist)
{
    if (graphics_preset::SkipFarObject(uint32_t(ctx.lr), ctx.f2.f64))
    {
        ctx.r3.s64 = -1;
        return;
    }
    const double bias = Bias();
    if constexpr (diag::kOn)
        if (LodTrace* const trace = Tracing())
        {
            const uint32_t model = ctx.r3.u32, lr = uint32_t(ctx.lr);
            const double distance = ctx.f1.f64, cull = ctx.f2.f64;
            ctx.f1.f64 *= bias;
            GUEST_ORIG(T_XModelGetLodForDist)(ctx, base);
            NoteTrace(*trace, base, lr, model, distance, cull, bias, ctx.r3.s32);
            return;
        }
    ctx.f1.f64 *= bias;
    GUEST_ORIG(T_XModelGetLodForDist)(ctx, base);
}

bool live::SetDetailBias(double bias)
{
    g_bias.store(Given(bias), std::memory_order_relaxed);
    return true;
}

#else

bool live::SetDetailBias(double) { return false; }

#endif
