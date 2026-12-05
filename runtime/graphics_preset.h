#pragma once
// Graphics levels for Advanced Warfare (MW2_PRESET=high|medium|low|verylow|lowest),
// each a table in this one file: what the title's own dvars are asked for at
// that level, and what a player loses by it. And MW2_PRESET=performance, which
// is no level: the port's default picture and settings with the rows of its
// own table below (kPerformance) taken out, each a thing that costs the
// console much and the picture next to nothing.
//
// The levels and most of their numbers are bo2-360-nx's (AlvaroEPena/bo2-360-nx,
// GPL-3.0; app/src/bo2zm_preset.cpp, docs/features.md): High is the Xbox 360's
// own settings, and each level below it cuts more of what a frame is made of,
// the one preset that lowers the processor's work and the chip's together.
// The names are Advanced Warfare's own, found in its three executables
// (tests/data/aw_preset_dvars.tsv, made by tools/aw_dvar_atlas.py): its
// renderer registers `r_zfar`, `sm_spotEnable`, `r_dlightLimit` and the rest as
// the earlier titles do, with the Xbox 360's values as their defaults.
//
// Four rules hold the tables to what the study of that port asked for:
//  * No level raises a setting above High. High leaves every dvar at the
//    title's own value, a level asks for the same or less, and where the
//    title's own value at the time is lower still (a level script has cut it)
//    it is the title's that is kept (Wanted below).
//  * Every dvar a level names is in the executable's strings, with the type
//    this file says (checked against the executables by the atlas, against
//    the atlas by tests/graphics_preset_test.cpp).
//  * A cut a player can use against another, or that another cannot answer,
//    is a Sight cut: what is seen of an enemy or of the space he is in. In a
//    multiplayer program that may have other people in it (MW2_NETWORK=server
//    or lan) a level's Sight cuts are not the preset's: Plan::Owns says so,
//    and the rows are left to what the code does without a level (Adaptive's
//    shadows, MW2_POST's light effects). MW2_PRESET_ONLINE=1 lifts that where
//    every player of the match has the same level; it is never the default.
//  * One place decides each row. A row the preset owns is written by the
//    preset alone: the dvars by graphics_preset.cpp (asked, then read back),
//    the sun's shadows through the switch the Android menu uses
//    (live::SetSunShadows), the model detail through the version hook's bias
//    (live::SetDetailBias). What a level does not own stays as it was.
//
// This header has no title in it, so the launcher, the Switch's defaults and
// the tests read the same tables the runtime does.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace graphics_preset
{
    // Lowest first, so a greater number is a better picture. High is the
    // Xbox 360's own settings.
    enum class Level : int { Lowest, VeryLow, Low, Medium, High };
    constexpr int kLevels = 5;

    // The seconds MW2_PRESET_TURN may name at least.
    constexpr uint32_t kTurnLeast = 5;

    // A row of the table. FarObjects is not a dvar and neither are the sun's
    // shadows or the model detail; the rest are dvars of the title's.
    enum class Cut : uint8_t
    {
        DrawDistance, FarObjects, SunShadows, SpotShadows, Lights, ScreenEffects,
        Clouds, Decals, TextureDetail, Bodies, ModelDetail, Count
    };
    constexpr int kCuts = int(Cut::Count);

    // Sight: changes what a player can see of an enemy, or of what hides him.
    // Picture: changes how the world looks and nothing a player can use.
    enum class Group : uint8_t { Sight, Picture };

    // Where a dvar is in Advanced Warfare's three executables: the campaign
    // (default.xex), the disc's multiplayer and title update 17's.
    constexpr uint8_t kCampaign = 1, kDisc = 2, kUpdate = 4, kMultiplayer = kDisc | kUpdate, kEverywhere = 7;

    enum class Kind : uint8_t { Bool, Int, Float };

    // How a value compares with the title's own: more is a better picture
    // (a limit, a count, an on), less is (a texture's mip bias), or it is the
    // far plane, where 0 is the map's own and so the farthest there is.
    enum class Quality : uint8_t { MoreIsBetter, LessIsBetter, FarPlane };

    // "the title's own value": the level leaves the dvar alone.
    constexpr float kOwn = -1.0e30f;

    struct Setting
    {
        const char* dvar;
        Kind kind;
        Cut cut;
        Quality quality;
        uint8_t where;      // the executables that register it
        uint8_t cheat;      // the ones where it carries the cheat flag, 0x4
        // What each level asks for, Lowest to Medium; High is the title's own.
        float at[4];
    };

    // Every dvar the levels write. Read against the atlas: the cheat flag is
    // 0x4 in the word at +4 of the dvar, and `r_dof_enable` and `r_distortion`
    // carry it in title update 17's executable alone.
    constexpr Setting kSettings[] = {
        // Draw distance. 0 is the map's own far plane; the engine's cull has
        // a far plane built from this dvar (the frustum's sixth plane), so
        // what lies wholly beyond it is not collected.
        { "r_zfar",                    Kind::Float, Cut::DrawDistance, Quality::FarPlane,      kEverywhere,  kEverywhere, { 900, 1200, 1500, 2500 } },
        // Shadows from the spot lights, and how many lights may cast any.
        { "sm_spotEnable",             Kind::Bool,  Cut::SpotShadows,  Quality::MoreIsBetter,  kEverywhere,  kEverywhere, { 0, 0, 0, kOwn } },
        { "r_dynamicSpotLightShadows", Kind::Bool,  Cut::SpotShadows,  Quality::MoreIsBetter,  kEverywhere,  kEverywhere, { 0, 0, 0, kOwn } },
        { "sm_maxLightsWithShadows",   Kind::Int,   Cut::SpotShadows,  Quality::MoreIsBetter,  kEverywhere,  0,           { 0, 0, 1, 2 } },
        // Lights that are not the sun's or a spot's: a muzzle flash, an explosion.
        { "r_dlightLimit",             Kind::Int,   Cut::Lights,       Quality::MoreIsBetter,  kEverywhere,  0,           { 0, 0, 1, 2 } },
        // The screen effects MW2_POST=light turns off, and `r_postfx_enable`
        // (MW2_POST=off) for the lowest level: the colour grade goes with it.
        { "r_dof_enable",              Kind::Bool,  Cut::ScreenEffects, Quality::MoreIsBetter, kEverywhere,  kUpdate,     { 0, 0, 0, kOwn } },
        { "r_dof_physical_enable",     Kind::Bool,  Cut::ScreenEffects, Quality::MoreIsBetter, kEverywhere,  kMultiplayer, { 0, 0, 0, kOwn } },
        { "r_glow_allowed",            Kind::Bool,  Cut::ScreenEffects, Quality::MoreIsBetter, kEverywhere,  0,           { 0, 0, 0, kOwn } },
        { "r_veil",                    Kind::Bool,  Cut::ScreenEffects, Quality::MoreIsBetter, kEverywhere,  0,           { 0, 0, 0, kOwn } },
        { "r_chromaticAberration",     Kind::Int,   Cut::ScreenEffects, Quality::MoreIsBetter, kEverywhere,  kEverywhere, { 0, 0, 0, kOwn } },
        { "r_distortion",              Kind::Bool,  Cut::ScreenEffects, Quality::MoreIsBetter, kEverywhere,  kUpdate,     { 0, 0, 0, kOwn } },
        { "r_postfx_enable",           Kind::Bool,  Cut::ScreenEffects, Quality::MoreIsBetter, kEverywhere,  kEverywhere, { 0, kOwn, kOwn, kOwn } },
        // The clouds the title's effects draw in the sky.
        { "fx_drawClouds",             Kind::Bool,  Cut::Clouds,       Quality::MoreIsBetter,  kEverywhere,  kEverywhere, { 0, 0, 0, kOwn } },
        // Marks on surfaces: bullet holes, blood.
        { "fx_marks",                  Kind::Bool,  Cut::Decals,       Quality::MoreIsBetter,  kEverywhere,  0,           { 0, 0, kOwn, kOwn } },
        { "fx_marks_ents",             Kind::Bool,  Cut::Decals,       Quality::MoreIsBetter,  kEverywhere,  0,           { 0, 0, 0, kOwn } },
        { "fx_marks_smodels",          Kind::Bool,  Cut::Decals,       Quality::MoreIsBetter,  kEverywhere,  0,           { 0, 0, 0, kOwn } },
        // Mip levels blurrier. The renderer carries the fetch constant's bias
        // into the shader (gpu/vulkan/renderer_draw.cpp), so it does what it
        // does on the console: the sampling changes, the upload does not.
        { "r_texFilterMipBias",        Kind::Float, Cut::TextureDetail, Quality::LessIsBetter, kEverywhere,  kEverywhere, { 3, 2, 1, kOwn } },
        // Bodies: ragdolls and brass in the multiplayer, corpses in the campaign.
        { "ragdoll_max_simulating",    Kind::Int,   Cut::Bodies,       Quality::MoreIsBetter,  kEverywhere,  0,           { 2, 4, 8, kOwn } },
        { "ragdoll_mp_limit",          Kind::Int,   Cut::Bodies,       Quality::MoreIsBetter,  kMultiplayer, 0,           { 2, 4, 8, kOwn } },
        { "cg_brass",                  Kind::Bool,  Cut::Bodies,       Quality::MoreIsBetter,  kEverywhere,  0,           { 0, 0, kOwn, kOwn } },
        { "ai_corpseCount",            Kind::Int,   Cut::Bodies,       Quality::MoreIsBetter,  kCampaign,    0,           { 1, 2, 4, kOwn } },
        { "ai_corpseLimit",            Kind::Int,   Cut::Bodies,       Quality::MoreIsBetter,  kCampaign,    0,           { 1, 2, 4, kOwn } },
    };
    constexpr size_t kSettingCount = sizeof kSettings / sizeof kSettings[0];

    // Dvars the preset reads and never writes: the sun's shadow master, which
    // the shadows hook writes (gpu/d3d_hooks.cpp), and whether a level is
    // loaded, which says when a turn's clock starts.
    constexpr const char* kShadowMaster = "sm_enable";
    constexpr const char* kRunning = "sv_running";

    // The sun's shadows: Auto is the governor's (Adaptive's rule, as the
    // port has had it), On and Off are the level's own word.
    enum class Sun : uint8_t { Off, Auto, On };
    constexpr Sun SunAt(Level level)
    {
        return level <= Level::VeryLow ? Sun::Off : level == Level::Low ? Sun::Auto : Sun::On;
    }

    // How many times nearer than on the console a model changes to its
    // coarser meshes (model_detail.cpp). 1 is the console's. 4 is what the
    // Switch has had with Adaptive on since December.
    constexpr double kDetailBias[kLevels] = { 4.0, 4.0, 2.0, 1.5, 1.0 };
    constexpr double DetailAt(Level level) { return kDetailBias[int(level)]; }

    // Models far past the draw distance are not sent (model_detail.cpp). It
    // goes with a draw distance, so with every level but High.
    constexpr bool FarObjectsAt(Level level) { return level != Level::High; }

    // A row: its place in the docs and what it costs a player at each level.
    struct Row
    {
        Cut cut;
        Group group;
        const char* name;
        const char* how;                // what is written
        const char* lost[kLevels];      // Lowest to High; empty where the level leaves the row alone
    };

    constexpr Row kRows[kCuts] = {
        { Cut::DrawDistance, Group::Sight, "Draw distance",
          "`r_zfar` (0 is the map's own far plane; never set beyond it)",
          { "the world ends at 900 units: far buildings, towers and other players are not drawn, fog or sky shows beyond",
            "the world ends at 1200 units",
            "the world ends at 1500 units",
            "the world ends at 2500 units: only a far skyline goes",
            "" } },
        { Cut::FarObjects, Group::Sight, "Far objects",
          "static models far past the draw distance are not sent to the graphics chip (`MW2_PRESET_FAR=0` sends them)",
          { "nothing a player sees: only models beyond 1.5 to 2.8 times the distance, by the view's width, are left out",
            "nothing a player sees (as at Lowest)",
            "nothing a player sees (as at Lowest)",
            "nothing a player sees (as at Lowest)",
            "" } },
        { Cut::SunShadows, Group::Sight, "Sun shadows",
          "the shadows hook's `sm_enable`, by the switch the Android menu uses: On, Off, or Auto, which is the governor's rule (Adaptive)",
          { "no shadows from the sun, outdoors",
            "no shadows from the sun, outdoors",
            "the sun's shadows only while the frame has room for them, as Adaptive has them",
            "",
            "" } },
        { Cut::SpotShadows, Group::Sight, "Spot shadows",
          "`sm_spotEnable`, `r_dynamicSpotLightShadows`, `sm_maxLightsWithShadows`",
          { "no light casts a shadow: nothing from spot lights indoors",
            "no light casts a shadow: nothing from spot lights indoors",
            "no spot-light shadows; one other light may cast one",
            "two lights may cast shadows, four on the 360",
            "" } },
        { Cut::Lights, Group::Sight, "Dynamic lights",
          "`r_dlightLimit` (0 to 4)",
          { "no dynamic lights: a muzzle flash or an explosion lights nothing around it",
            "no dynamic lights: a muzzle flash or an explosion lights nothing around it",
            "one dynamic light at a time",
            "two dynamic lights at a time, four on the 360",
            "" } },
        { Cut::ScreenEffects, Group::Sight, "Screen effects",
          "`r_dof_enable`, `r_dof_physical_enable`, `r_glow_allowed`, `r_veil`, `r_chromaticAberration`, `r_distortion`; `r_postfx_enable` at Lowest",
          { "no depth of field, glow, lens veil, chromatic aberration or distortion, and no post processing at all: the colour grade goes with it",
            "no depth of field, glow, lens veil, chromatic aberration or distortion (what `MW2_POST=light` does)",
            "no depth of field, glow, lens veil, chromatic aberration or distortion (what `MW2_POST=light` does)",
            "",
            "" } },
        { Cut::Clouds, Group::Picture, "Clouds",
          "`fx_drawClouds`",
          { "no clouds in the sky's effects",
            "no clouds in the sky's effects",
            "no clouds in the sky's effects",
            "",
            "" } },
        { Cut::Decals, Group::Picture, "Marks",
          "`fx_marks`, `fx_marks_ents`, `fx_marks_smodels`",
          { "no bullet holes or blood marks on any surface",
            "no bullet holes or blood marks on any surface",
            "no marks on models and entities; the world's surfaces keep theirs",
            "",
            "" } },
        { Cut::TextureDetail, Group::Picture, "Texture detail",
          "`r_texFilterMipBias` (a positive bias samples a smaller mip level)",
          { "textures three mip levels blurrier, most up close",
            "textures two mip levels blurrier",
            "textures one mip level blurrier",
            "",
            "" } },
        { Cut::Bodies, Group::Picture, "Bodies",
          "multiplayer: `ragdoll_max_simulating`, `ragdoll_mp_limit`, `cg_brass`; campaign: `ai_corpseCount`, `ai_corpseLimit`, `ragdoll_max_simulating`",
          { "two ragdolls at most; one corpse in the campaign; no spent brass",
            "four ragdolls at most; two corpses in the campaign; no spent brass",
            "eight ragdolls at most; four corpses in the campaign",
            "",
            "" } },
        { Cut::ModelDetail, Group::Picture, "Model detail",
          "the version hook's bias (`MW2_LOD_BIAS`'s number)",
          { "models change to their coarser meshes four times nearer than on the 360",
            "models change to their coarser meshes four times nearer than on the 360",
            "models change to their coarser meshes twice as near",
            "models change to their coarser meshes 1.5 times as near",
            "" } },
    };

    constexpr bool IsSight(Cut cut) { return kRows[int(cut)].group == Group::Sight; }

    // ---- Performance ---------------------------------------------------------
    //
    // MW2_PRESET=performance, the launcher's "Performance". Not a rung of the
    // levels above: none of their rows is its, so the picture and every other
    // setting are the port's defaults (what Default is), and to that it adds
    // its own rows, kPerformance. A row is one of two things:
    //   a dvar of the title's held at a value (`dvar`): asked through the
    //     title's console and read back by the engine as a level's dvars are,
    //     the cheat flag lifted for its own write alone, never better than the
    //     title's own; or
    //   a switch of the runtime's (`key`, `word`): set at the start where the
    //     player's own settings do not name it (PerformanceSwitches), so a
    //     line in .env still decides.
    // A Sight row is held back in a networked multiplayer program as a
    // level's is. So a later cut joins by one row here and nothing else: no
    // new word, no new code. The word is the only thing called Performance in
    // this port (the earlier line's "Performance mode", clocks and MSAA from
    // the game's menu, was never brought over; the clocks are MW2_CLOCKS).
    constexpr const char* kPerformanceKey = "performance";
    constexpr const char* kPerformanceLabel = "Performance";

    struct PerformanceRow
    {
        const char* name;
        Group group;
        const char* how;        // what is written
        const char* lost;       // what a player loses by it
        // The dvar, or null: its type, how a value compares with the title's
        // own, the executables that register it, those where it carries the
        // cheat flag, and the value it is held at.
        const char* dvar;
        Kind kind;
        Quality quality;
        uint8_t where, cheat;
        float value;
        // The switch, or null, and the word it is set to.
        const char* key;
        const char* word;
    };

    constexpr PerformanceRow kPerformance[] = {
        // One effect's omni light is a second pass over every surface near
        // it: under Induction's first checkpoint 234 draws and 200,858
        // triangles, 10.0 ms of the Switch's chip in a 30 ms scene (measured
        // on the console; `r_dlightLimit 0` takes the same pass away, and
        // every other dynamic light with it). Effects' spot lights and the
        // limit stay.
        { "Effect lights", Group::Sight, "`fx_draw_omniLight 0`",
          "an effect casts no light of its own on what is around it: a fire's glow or an explosion's flash on the "
          "walls and the ground; the effect itself, spot lights and the level's own lights stay",
          "fx_draw_omniLight", Kind::Bool, Quality::MoreIsBetter, kEverywhere, kEverywhere, 0, nullptr, nullptr },
    };
    constexpr size_t kPerformanceCount = sizeof kPerformance / sizeof kPerformance[0];

    constexpr const char* kPerformanceLoses =
        "Default's picture and settings, with what costs the console most for the least of the picture taken out: "
        "effects cast no light of their own on what is around them (a fire's glow, an explosion's flash on the "
        "walls), which is a third of the graphics chip's time in the heaviest campaign views.";

    // A dvar row as the engine's Setting: the same value whatever the level.
    constexpr Setting AsSetting(const PerformanceRow& row)
    {
        return { row.dvar, row.kind, Cut::Count, row.quality, row.where, row.cheat,
                 { row.value, row.value, row.value, row.value } };
    }

    struct LevelInfo
    {
        Level level;
        const char* key;        // MW2_PRESET's word
        const char* label;      // the launcher's
        const char* loses;      // what a player loses against the level above, for the launcher's help
    };

    constexpr LevelInfo kLevelInfo[kLevels] = {
        { Level::Lowest, "lowest", "Lowest",
          "Very low's cuts, and: the world ends at 900 units; no post processing at all, the colour grade with it; "
          "textures three levels blurrier; two ragdolls." },
        { Level::VeryLow, "verylow", "Very low",
          "Low's cuts, and: the world ends at 1200 units; no sun or spot shadows at all; no dynamic lights; no bullet "
          "or blood marks; textures two levels blurrier; four ragdolls; no brass; models change mesh four times nearer." },
        { Level::Low, "low", "Low",
          "Medium's cuts, and: the world ends at 1500 units; no spot shadows, the sun's only while the frame has room; "
          "one light at a time; no depth of field, glow, veil, distortion or clouds; no marks on models; textures one "
          "level blurrier; eight ragdolls; models change mesh twice as near." },
        { Level::Medium, "medium", "Medium",
          "The world ends at 2500 units; two dynamic lights and two shadowing lights at a time instead of four; models "
          "change to their coarser meshes 1.5 times nearer. The sun's shadows and every effect stay." },
        { Level::High, "high", "High: the Xbox 360's own",
          "Nothing: the Xbox 360's own settings, with the sun's shadows on, every effect on and the meshes where the "
          "console changes them. The slowest of the five." },
    };

    // ---- the words ---------------------------------------------------------

    // Letters only and the case ignored, so verylow, very_low, Very-Low and
    // "very low" are one word.
    inline bool SameWord(const char* typed, const char* key)
    {
        for (;; typed++)
        {
            while (*typed == '_' || *typed == '-' || *typed == ' ') typed++;
            const char a = *typed >= 'A' && *typed <= 'Z' ? char(*typed - 'A' + 'a') : *typed;
            if (a != *key) return false;
            if (!a) return true;
            key++;
        }
    }

    inline bool IsPerformance(const char* text) { return text && SameWord(text, kPerformanceKey); }

    // False for a word that is none of the five; `default`, empty or null say
    // no preset (the port as it is) and are not wrong, and neither is
    // `performance`, which names no level (IsPerformance).
    inline bool Parse(const char* text, Level& level, bool& named)
    {
        named = false;
        if (!text || !*text || SameWord(text, "default") || SameWord(text, "0") || IsPerformance(text)) return true;
        for (const LevelInfo& info : kLevelInfo)
            if (SameWord(text, info.key))
            {
                level = info.level;
                named = true;
                return true;
            }
        return false;
    }

    inline const LevelInfo& Info(Level level) { return kLevelInfo[int(level)]; }

    // MW2_PRESET_TURN's seconds: 0 for none, and for a word that is not a
    // whole number of at least kTurnLeast.
    inline uint32_t ParseTurn(const char* text, bool& wrong)
    {
        wrong = false;
        if (!text || !*text) return 0;
        char* end = nullptr;
        const unsigned long long seconds = std::strtoull(text, &end, 10);
        if (end == text || *end || seconds < kTurnLeast || seconds > 3600) { wrong = true; return 0; }
        return uint32_t(seconds);
    }

    // ---- what a run asks for ------------------------------------------------

    // The run's word, once: from MW2_PRESET, MW2_PRESET_TURN, MW2_NETWORK and
    // MW2_PRESET_ONLINE, read by Resolve and by nothing else.
    struct Plan
    {
        bool active = false;        // a level is in force: MW2_PRESET names one, or a turn is asked for
        Level level = Level::High;  // the level at the start (a turn alone starts at High)
        uint32_t turn = 0;          // MW2_PRESET_TURN: seconds each level is held, 0 for none
        bool wrongLevel = false;    // MW2_PRESET named nothing known
        bool wrongTurn = false;
        bool networked = false;     // a multiplayer program that people may join
        bool sightHeld = false;     // networked, and MW2_PRESET_ONLINE is not given
        bool performance = false;   // MW2_PRESET=performance: kPerformance's rows, and no level's

        // Whether the preset decides a row. A Sight row is not its in a
        // networked match, where it is left to what the code does without it.
        constexpr bool Owns(Cut cut) const { return active && !(sightHeld && IsSight(cut)); }
        // The same for a row of Performance.
        constexpr bool Performs(const PerformanceRow& row) const
        {
            return performance && !(sightHeld && row.group == Group::Sight);
        }
    };

    // `multiplayer`: the program is one of the two multiplayer ones; the
    // campaign has no network and never holds a cut back.
    inline Plan Resolve(const char* level, const char* turn, const char* network, bool online, bool multiplayer)
    {
        Plan plan;
        bool named = false;
        plan.wrongLevel = !Parse(level, plan.level, named);
        bool wrong = false;
        plan.turn = ParseTurn(turn, wrong);
        plan.wrongTurn = wrong;
        plan.active = named || plan.turn != 0;
        if (!named) plan.level = Level::High;
        plan.performance = IsPerformance(level);
        plan.networked = multiplayer && network && (SameWord(network, "server") || SameWord(network, "lan"));
        plan.sightHeld = plan.networked && !online;
        return plan;
    }

    // ---- what to hold a dvar at ---------------------------------------------

    constexpr float Asked(const Setting& setting, Level level)
    {
        return level == Level::High ? kOwn : setting.at[int(level)];
    }

    // The value to hold `setting` at where `asked` is asked for, the title's
    // own is `own` and the map's own far plane is `mapFar` (0: it has none).
    // Never a better picture than `own`: a level script that has cut a dvar
    // further than is asked keeps its cut, and a far plane the map has nearer
    // than the one asked is left to the map (0, which is the map's).
    constexpr float Held(const Setting& setting, float asked, float own, float mapFar)
    {
        if (asked == kOwn) return own;
        switch (setting.quality)
        {
        case Quality::MoreIsBetter: return asked < own ? asked : own;
        case Quality::LessIsBetter: return asked > own ? asked : own;
        case Quality::FarPlane:
            if (own > 0 && own <= asked) return own;
            if (own <= 0 && mapFar > 0 && mapFar <= asked) return own;
            return asked;
        }
        return own;
    }

    // The same for what `level` asks.
    constexpr float Wanted(const Setting& setting, Level level, float own, float mapFar)
    {
        return Held(setting, Asked(setting, level), own, mapFar);
    }

    // Performance's switches, for a run's start: `set(key, word)` for each
    // row that is a switch and is the plan's. The caller sets it only where
    // the player's settings have not (setenv without overwrite).
    template<class Set> void PerformanceSwitches(const Plan& plan, const PerformanceRow* rows, size_t count, Set&& set)
    {
        for (size_t i = 0; i < count; i++)
            if (rows[i].key && plan.Performs(rows[i])) set(rows[i].key, rows[i].word);
    }

    // The distance a far plane value is: 0 is the map's own, so the map's far
    // plane, or none (infinite) where the map has none.
    constexpr float FarPlaneReach(float value, float mapFar)
    {
        return value > 0 ? value : mapFar > 0 ? mapFar : 3.4e38f;
    }

    // How many times the draw distance a static model's distance is left out
    // at (model_detail.cpp): the view is wider at its corners than its middle,
    // where a model's distance from the eye is further than its depth, so a
    // model well beyond the plane's distance can still be inside its plane.
    // `degrees`: the field of view as the title counts it, the width of a 4:3
    // picture (65 is the console's); the picture is 16:9.
    double FarSlack(double degrees);

    // ---- the runtime's side (graphics_preset.cpp) ----------------------------

    // The run's start, after the settings are loaded and before any switch is
    // read (main.cpp): Performance's rows that are switches of the runtime's,
    // each set where the player's settings do not name it.
    void SetSwitches();
    // The title presented a frame (gpu/d3d_hooks.cpp, on the presenting
    // thread): the preset's dvars are asked for, read back and kept.
    void Present();
    // The title registered a dvar: the routine's name argument and the dvar it
    // returned (the register hook, in graphics_preset.cpp).
    void Registered(uint32_t name, uint32_t dvar);
    // The post effects hook leaves the screen effects to the preset.
    bool OwnsScreenEffects();
    // The reason the sun casts none, where the preset said so; null otherwise.
    const char* SunOffReason();
    // A static model's distance (the version hook's second argument) is far
    // enough past the draw distance for the model not to be sent; `caller` is
    // the return address of the call, which says whether it is a static
    // model pass.
    bool SkipFarObject(uint32_t caller, double distance);

    // ---- the engine ---------------------------------------------------------

    // Kept in the header so that a test can drive it with a guest of its own
    // and a console that records what it is asked.
    struct Value
    {
        Kind kind = Kind::Bool;
        int32_t whole = 0;
        float real = 0;
        bool Same(const Value& other) const;
        float AsFloat() const { return kind == Kind::Float ? real : float(whole); }
    };

    // MW2_PRESET_FAR: 0 leaves the models alone (and counts nothing), count
    // only counts them, anything else sends none that is beyond the limit.
    enum class FarMode : uint8_t { Off, Count, Skip };

    class Engine
    {
    public:
        // `fovDegrees`: MW2_FOV, or 65.
        Engine(const Plan& plan, FarMode farMode, double fovDegrees);

        // A dvar the title registered, by its name. Any thread.
        void Note(const char* name, uint32_t dvar);
        // One present of the title, at `milliseconds` on a clock of the
        // caller's. The presenting thread.
        void Tick(uint64_t milliseconds);

        const Plan& Planned() const { return m_plan; }
        Level Current() const { return m_level; }
        bool Owns(Cut cut) const { return m_plan.Owns(cut); }
        // How many of the table's dvars are in this executable, took, were
        // refused, are held by writing, and are not here.
        struct Counts { int asked = 0, took = 0, refused = 0, absent = 0, held = 0; };
        Counts Count() const;
        // The same of Performance's dvars.
        Counts CountPerformance() const;
        // Where the map's own far plane is: the float the title's far-plane
        // routine reads when `r_zfar` is 0. None, where it is not listed.
        void SetMapFar(uint32_t address) { m_mapFarAt = address; }
        // The distance a static model must be past to be left out, 0 for none
        // (the version hook asks for it on every model it is handed).
        float FarLimit() const { return m_farLimit.load(std::memory_order_relaxed); }
        // One static model's distance; true when it is not to be sent.
        bool FarObject(double distance);
        // The reason the sun casts none, where this said so.
        const char* SunOffReason() const;

    private:
        enum class Phase : uint8_t { Idle, Asked, AskedLifted, Refused };
        struct Slot
        {
            std::atomic<uint32_t> dvar{ 0 };
            bool ownKnown = false;
            Value own;
            bool writtenKnown = false;      // a value of the preset's is in force
            Value written;
            Phase phase = Phase::Idle;
            Value pending;
            uint32_t pendingSince = 0;      // the pass that asked
            uint32_t savedFlags = 0;        // the cheat bit the title had, put back when the write is over
            bool lifted = false;
            bool reportedAbsent = false;
            bool wrongType = false;
            bool waitSaid = false;
            bool took = false;              // reported at the current level
            bool hold = false;              // written at every present
            uint32_t undone = 0, undoneFrom = 0;
        };

        Plan m_plan;
        FarMode m_farMode;
        double m_fov;
        Level m_level;
        Slot m_slots[kSettingCount];
        Slot m_performance[kPerformanceCount];
        Slot m_master, m_running;
        uint64_t m_frame = 0;
        uint64_t m_turnStartMs = 0, m_nextFarLog = 0;
        uint32_t m_pass = 0;
        uint32_t m_mapFarAt = 0;
        std::atomic<float> m_farLimit{ 0 };
        std::atomic<uint64_t> m_farSeen{ 0 }, m_farBeyond{ 0 };
        int m_turnIndex = -1;
        bool m_started = false, m_dirty = false, m_summarised = false, m_heldSaid = false;
        bool m_turning = false, m_turnStarted = false;
        bool m_sunStated = false, m_masterReported = false;
        Sun m_sunAsked = Sun::Auto;
        uint32_t m_masterPasses = 0, m_levelChanges = 0;

        void Apply(Level level, const char* why);
        void Pass(uint64_t milliseconds);
        void Turn(uint64_t milliseconds);
        void Hold();
        void ApplySun();
        void Master();
        float MapFar() const;
        void Summary();
    };
}
