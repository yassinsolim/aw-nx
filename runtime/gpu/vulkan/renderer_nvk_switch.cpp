// Three paths of the Switch's NVK (switch/patches/mesa-mw2nx.patch) that the
// patch leaves off until the program asks, and the program's three switches
// for them. The patch carries them from the Black Ops II port (bo2-360-nx,
// GPL-3.0, patches/mesa-bo2zm.patch; THIRD_PARTY.md), which turns them on.
// All three are off here until a console run has shown each (kOnByDefault).
//
//   MW2_NVK_STATE_COPY (off)  a pipeline bind copies only the fixed-state
//        groups whose fingerprint differs from what the command buffer holds,
//        where vk_dynamic_graphics_state_copy walked every group. Exact, and
//        Mesa checks itself: the first 20,000 binds and then one in 1,024 run
//        both ways from the same state and compare all of it, and a
//        difference keeps the usual result and turns the path off for the
//        session. The renderer's side of it: every change of dynamic state is
//        a vkCmdSet* call (renderer_draw.cpp, renderer.cpp's dispatch, the
//        sharpen, backdrop and toast passes), which Mesa takes through the
//        same macros that forget a fingerprint; nothing here writes a
//        command buffer's state any other way. What is bound is always a
//        complete pipeline (renderer_libraries.cpp links libraries into one,
//        and a library is never bound), and Mesa fingerprints those: the
//        console's profile has vk_bo2_hash_state on the pipeline thread. A
//        pipeline without fingerprints is bound the usual way (counted).
//   MW2_NVK_COPY_ENGINE (off) vkCmdCopyImage on the copy engine instead of a
//        vk_meta draw or dispatch. Our three image copies are the colour
//        resolve's single-sampled copy, a depth aspect's copy (the copy engine
//        already takes depth: vk_meta has no path for it) and the 2D-to-3D copy
//        that fills a resolve's volume. What it costs the graphics chip is a
//        copy engine slower than the shader copy by 1.1 ms a frame (the
//        port's own measure), which pays where the recorder is what a frame
//        waits for and loses where the chip is; Retreat waits for the chip.
//        Off until the console's A/B says otherwise.
//   MW2_NVK_KIND_VIEWS (off)  an image bound to a block of the texture cache's
//        pool (image_memory.h) takes its address from one mapping of the
//        block per memory kind, made at the first such bind, instead of an
//        address range and a map call of its own. Nothing here changes how
//        textures are placed: ranges, retiring and destroying are as they
//        were, and the views go with the block.
//
// Each key has a _TURN (MW2_NVK_STATE_COPY_TURN, MW2_NVK_COPY_ENGINE_TURN,
// MW2_NVK_KIND_VIEWS_TURN = <world frames>) that has the switch and its
// opposite take turns inside one run, as MW2_DRAW_CUTS_TURN does; one at a
// time, since the report's variant label is one.
//
// The symbols are weak: a Mesa without them (the Switch 2's driver) leaves
// them null and the line at the start says so; every other build has no
// symbol to name and this file is empty.
#include "renderer_state.h"
#include "renderer_nvk_switch.h"
#include "../../env.h"
#include "../../log.h"
#include "../../report.h"

#ifdef MW2_HAVE_VULKAN
#ifdef MW2_SWITCH

#include <chrono>
#include <cstdio>

extern "C" {
extern vk::nvk_switch::StateCopy vk_bo2_copy_state __attribute__((weak));
extern vk::nvk_switch::Copies nvk_bo2_copies __attribute__((weak));
extern vk::nvk_switch::KindViews nvk_bo2_kind_views __attribute__((weak));
}

namespace
{
    using namespace vk::nvk_switch;

    struct Switch
    {
        const char* key;
        const char* turnKey;
        bool onByDefault;
        const char* labelOn;
        const char* labelOff;
        bool present = false;   // this Mesa has the structure, at version 1
        Plan plan{};
        bool now = false;       // what Mesa was last asked for
        unsigned frames = 0;
    };

    enum { kState, kEngine, kViews, kCount };
    Switch g_switch[kCount] = {
        { "MW2_NVK_STATE_COPY", "MW2_NVK_STATE_COPY_TURN", kOnByDefault, "NVK state copy by fingerprints on",
          "NVK state copy by fingerprints off" },
        { "MW2_NVK_COPY_ENGINE", "MW2_NVK_COPY_ENGINE_TURN", kOnByDefault, "NVK image copies on the copy engine",
          "NVK image copies through vk_meta" },
        { "MW2_NVK_KIND_VIEWS", "MW2_NVK_KIND_VIEWS_TURN", kOnByDefault, "NVK kind views on", "NVK kind views off" },
    };

    // What is asked of Mesa. Relaxed stores to int32 fields Mesa reads with
    // p_atomic_read_relaxed: the next bind or copy sees it.
    void Apply(int which, bool on)
    {
        switch (which)
        {
        case kState:
            if (&vk_bo2_copy_state && vk_bo2_copy_state.version == 1)
                __atomic_store_n(&vk_bo2_copy_state.requested, on ? 1 : 0, __ATOMIC_RELAXED);
            break;
        case kEngine:
            if (&nvk_bo2_copies && nvk_bo2_copies.version == 1)
                __atomic_store_n(&nvk_bo2_copies.engine, on ? kImageCopies : 0, __ATOMIC_RELAXED);
            break;
        case kViews:
            if (&nvk_bo2_kind_views && nvk_bo2_kind_views.version == 1)
                __atomic_store_n(&nvk_bo2_kind_views.enabled, on ? 1 : 0, __ATOMIC_RELAXED);
            break;
        }
    }

    bool Present(int which)
    {
        switch (which)
        {
        case kState: return &vk_bo2_copy_state && vk_bo2_copy_state.version == 1;
        case kEngine: return &nvk_bo2_copies && nvk_bo2_copies.version == 1;
        default: return &nvk_bo2_kind_views && nvk_bo2_kind_views.version == 1;
        }
    }

    uint64_t Load(const uint64_t& field) { return __atomic_load_n(&field, __ATOMIC_RELAXED); }

    // Mesa's guard turned the fingerprint path off: said once, whether or not
    // the report is on (a frame's cost is one load). The driver's own line
    // ("[vk] bo2-zm-nx: state copy by hashes: MISMATCH ...", with the first
    // differing byte) is on stderr, which is the log when MW2_LOG_FILE is set.
    void GuardCheck()
    {
        static bool warned = false;
        if (warned || !g_switch[kState].present || __atomic_load_n(&vk_bo2_copy_state.off, __ATOMIC_RELAXED) == 0)
            return;
        warned = true;
        LOGE("nvk: state copy by fingerprints: Mesa's guard saw %llu binds that differ from the usual copy (the "
             "usual one is what was kept); it is off for the rest of the run, and the log has the driver's own "
             "'[vk] bo2-zm-nx: state copy by hashes: MISMATCH' line",
             (unsigned long long)Load(vk_bo2_copy_state.mismatches));
    }

    // Every 10 s, with MW2_REPORT, what the three did since the last line.
    // Not named Report: the frame's hook below is inside vk::renderer::detail,
    // where that name is vk::renderer::Report, the whole report of a run's
    // end, and the call took it once a frame (tests/nvk_frame_test.cpp).
    void NvkTenSecondLine()
    {
        static auto last = std::chrono::steady_clock::time_point{};
        static uint64_t before[7 + 6 + 6] = {};
        const auto at = std::chrono::steady_clock::now();
        if (at - last < std::chrono::seconds(10)) return;
        const bool first = last == std::chrono::steady_clock::time_point{};
        last = at;

        uint64_t now[7 + 6 + 6] = {};
        if (g_switch[kState].present)
        {
            const uint64_t* v = &vk_bo2_copy_state.copies;
            for (int i = 0; i < 7; i++) now[i] = Load(v[i]);
        }
        if (g_switch[kEngine].present)
        {
            const uint64_t* v = &nvk_bo2_copies.uploads_engine;
            for (int i = 0; i < 6; i++) now[7 + i] = Load(v[i]);
        }
        if (g_switch[kViews].present)
        {
            const uint64_t* v = &nvk_bo2_kind_views.views_created;
            for (int i = 0; i < 6; i++) now[13 + i] = Load(v[i]);
        }
        uint64_t d[19];
        for (int i = 0; i < 19; i++) { d[i] = now[i] - before[i]; before[i] = now[i]; }

        if (first) return;
        const uint64_t bits = d[2] + d[3];
        LOGI("nvk: last 10 s | state copy %s: %llu binds, %.2f state bits copied and %.2f skipped a bind (%.1f %% "
             "skipped), %llu without fingerprints, guard %llu checked and %llu different, %llu pipelines "
             "fingerprinted | image copies: %llu on the copy engine, %llu through vk_meta (uploads %llu / %llu) | "
             "kind views: %llu planes through a shared mapping, %llu with a mapping of their own, %llu without a "
             "view, %llu made and %llu freed",
             !g_switch[kState].present ? "absent"
             : __atomic_load_n(&vk_bo2_copy_state.off, __ATOMIC_RELAXED) ? "OFF by the guard"
             : __atomic_load_n(&vk_bo2_copy_state.requested, __ATOMIC_RELAXED) ? "on" : "off",
             (unsigned long long)d[0], d[0] ? double(d[2]) / double(d[0]) : 0.0,
             d[0] ? double(d[3]) / double(d[0]) : 0.0, bits ? 100.0 * double(d[3]) / double(bits) : 0.0,
             (unsigned long long)d[1], (unsigned long long)d[4], (unsigned long long)d[5],
             (unsigned long long)d[6], (unsigned long long)d[11], (unsigned long long)d[12],
             (unsigned long long)d[7], (unsigned long long)d[9], (unsigned long long)d[16],
             (unsigned long long)d[17], (unsigned long long)d[18], (unsigned long long)d[13],
             (unsigned long long)d[14]);
    }
}

namespace vk::renderer::detail
{
    // Once, with the device made and before the recorder starts: what each
    // switch says goes to Mesa, and one line names the three.
    void NvkSwitchStart()
    {
        char said[3][160];
        for (int i = 0; i < kCount; i++)
        {
            Switch& s = g_switch[i];
            s.present = Present(i);
            s.plan = Decide(env::Text(s.key), env::Text(s.turnKey), s.onByDefault);
            s.now = s.plan.on;
            Apply(i, s.now);
            const char* why = env::Text(s.key) ? " (set)" : " (default)";
            std::snprintf(said[i], sizeof(said[i]), "%s%s%s%s", s.now ? "on" : "off", why,
                          s.plan.turn ? " and off in turn" : "", s.present ? "" : ", this Mesa does not have it");
            if (s.plan.ignored)
                LOGW("nvk: %s is ignored: %s=0", s.turnKey, s.key);
        }
        LOGI("nvk: driver paths: state copy by fingerprints %s (%s); image-to-image copies on the copy engine %s (%s); "
             "texture kind views %s (%s)", said[kState], g_switch[kState].key, said[kEngine], g_switch[kEngine].key,
             said[kViews], g_switch[kViews].key);
    }

    // A frame finished. A _TURN's switch changes state every so many world
    // frames, through the recorder so that it lands between the commands of
    // two frames and not in the middle of one; the report's label says which.
    void NvkSwitchFrame(bool world)
    {
        for (int i = 0; i < kCount; i++)
        {
            Switch& s = g_switch[i];
            if (!s.plan.turn || !world || !s.present) continue;
            if (!s.frames) report::Variant(s.now ? s.labelOn : s.labelOff);
            if (++s.frames < s.plan.turn) continue;
            s.frames = 0;
            s.now = !s.now;
            vk::record::Host([i, on = s.now] { Apply(i, on); });
            report::Variant(s.now ? s.labelOn : s.labelOff);
        }
        if (report::On()) NvkTenSecondLine();
        GuardCheck();
    }
}

#else   // not the Switch: nothing to name

namespace vk::renderer::detail
{
    void NvkSwitchStart() {}
    void NvkSwitchFrame(bool) {}
}

#endif  // MW2_SWITCH
#endif  // MW2_HAVE_VULKAN
