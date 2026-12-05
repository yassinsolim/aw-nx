#pragma once
// The three driver paths of switch/patches/mesa-mw2nx.patch that are off until
// the renderer asks for them (renderer_nvk_switch.cpp), and the rule that
// turns a key and its _TURN into what a run does with each.
//
// The structures mirror the patch's: the renderer reads and writes them
// through weak symbols, so field order and types are a contract with Mesa
// (each carries a `version`, and a Mesa whose version is not 1 is left alone).
// tests/nvk_switch_test.cpp reads the patch and fails when a field here and
// there differ.
#include <cstdint>
#include <cstdlib>

namespace vk::nvk_switch
{
    // struct vk_bo2_copy_state, src/vulkan/runtime/vk_graphics_state.h.
    struct StateCopy
    {
        int32_t version;
        int32_t requested;      // ours: 1 = a pipeline bind copies the state groups whose fingerprint differs
        int32_t off;            // Mesa's guard saw a difference from the usual copy: off for the session
        int32_t padding;
        uint64_t copies;        // binds through the fingerprint path
        uint64_t no_hashes;     // binds of pipelines without fingerprints (the usual copy)
        uint64_t bits_copied;
        uint64_t bits_skipped;
        uint64_t checked;       // binds compared with the usual copy
        uint64_t mismatches;
        uint64_t pipelines;     // pipelines fingerprinted
    };

    // struct nvk_bo2_copies, src/nouveau/vulkan/nvk_cmd_buffer.h.
    struct Copies
    {
        int32_t version;
        int32_t engine;         // ours: bit 0 texture uploads, bit 1 image-to-image copies
        uint64_t uploads_engine;
        uint64_t regions_engine;
        uint64_t uploads_meta;
        uint64_t regions_meta;
        uint64_t copies_engine;
        uint64_t copies_meta;
    };

    // struct nvk_bo2_kind_views, src/nouveau/vulkan/nvk_device_memory.h.
    struct KindViews
    {
        int32_t version;
        int32_t enabled;        // ours: nonzero = a texture's image bound to pooled memory takes a shared mapping
        uint64_t views_created;
        uint64_t views_freed;
        uint64_t view_bytes;
        uint64_t binds_view;
        uint64_t binds_own;
        uint64_t failures;
    };

    static_assert(sizeof(StateCopy) == 16 + 7 * 8, "StateCopy: the same size as in Mesa");
    static_assert(sizeof(Copies) == 8 + 6 * 8, "Copies: the same size as in NVK");
    static_assert(sizeof(KindViews) == 8 + 6 * 8, "KindViews: the same size as in NVK");

    // The value Copies::engine takes for the image-to-image copies (bit 1).
    // Bit 0, the texture uploads, is not offered: the driver's own note is
    // that on a slow graphics chip it drops shapes out for single frames, and
    // the console's own clocks are the slowest there is.
    constexpr int32_t kImageCopies = 2;

    // Whether each of the three paths is on when its key is unset: none is,
    // until a console run has shown it (the fingerprint copy checks itself
    // against the usual copy, which is an argument for turning it on after
    // its run, not before).
    constexpr bool kOnByDefault = false;

    // What a switch's key and its _TURN make of a run.
    struct Plan
    {
        bool on;            // the state the run starts in
        unsigned turn;      // world frames each state is held, 0 = never changes
        bool ignored;       // a _TURN was given with the key at 0: the key wins
    };

    // `key` and `turn` are the texts of the two variables, null when unset or
    // empty (env::Text). The key is a flag as everywhere (env.h: on unless
    // "0"); unset it is `onByDefault`. A _TURN alternates the switch with its
    // opposite, starting with the new behaviour on (the way MW2_CHIP_CUTS_TURN
    // does) even where the default is off; `key=0` keeps it off and the _TURN
    // is ignored.
    inline Plan Decide(const char* key, const char* turn, bool onByDefault)
    {
        Plan plan{ onByDefault, 0, false };
        const bool keyed = key != nullptr;
        if (keyed) plan.on = !(key[0] == '0' && key[1] == 0);
        const unsigned every = turn ? unsigned(std::strtoul(turn, nullptr, 10)) : 0u;
        if (!every) return plan;
        if (keyed && !plan.on) { plan.ignored = true; return plan; }
        plan.on = true;
        plan.turn = every;
        return plan;
    }
}
