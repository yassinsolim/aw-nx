// The graphics levels' engine (graphics_preset.h has the tables and the rules).
//
// What it does, for a run with MW2_PRESET (or MW2_PRESET_TURN) set, from the
// presenting thread, a pass every half second or so:
//  * The dvars are found as the title registers them (the one routine every
//    registration goes through, hooked at the foot of this file), not looked
//    up by name later: the pointer a registration returns is the dvar, whose
//    layout is the same in all three executables -- name +0, flags +4, type
//    +8, modified +9, the current value +12 (a bool is the byte there, an int
//    or a float the word), the default at +44.
//  * Each dvar is asked for through the title's own console, the way MW2_POST
//    and the shadows hook ask, which runs on the title's main thread, and read
//    back from guest memory a pass or more later. A dvar that took says
//    `asked X, reads X`. One that did not within four passes is asked again
//    with the cheat flag (0x4) lifted on that dvar alone and put back as soon
//    as the write is over; one that still does not is `refused`, with its
//    flags in the line. Nothing is skipped without a line. The four passes
//    count from the console's hand-over of the line to the title
//    (console::Waiting): frames are presented at the start and through a
//    level's load while the title's console does not run. A refused dvar
//    that reads what was asked later on took late, and is held from there.
//  * The title's own value is what the dvar held before the preset's first
//    write, and what it holds whenever the value is not one the preset wrote
//    (a level script set it): High and a withheld row put that back, and a
//    level never asks for a better value than the title's own (Wanted).
//  * A dvar the title sets again at once, three times in a few passes, is
//    written into guest memory every present from then on (the title forces
//    some of its shadow dvars every frame, as the Black Ops II port found);
//    the line says so.
//  * The sun's shadows and the model detail are not dvars: they go through
//    the switches that already own them (live_options.h), and the post
//    effects hook and the shadows hook step aside for a row the preset owns.
//
// Where the Sight rows are held back (a networked multiplayer program) the
// engine leaves them to what the code does without a level, and says so.
#include "graphics_preset.h"
#include "console.h"
#include "dvar_log.h"
#include "env.h"
#include "guest.h"
#include "live_options.h"
#include "log.h"
#include "report.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace
{
    constexpr uint32_t kFlagsAt = 4, kTypeAt = 8, kValueAt = 12;
    constexpr uint32_t kCheat = 0x4;
    constexpr uint8_t kTypeBool = 0, kTypeFloat = 1, kTypeInt = 5;
    // A pass every so many presents; a command the title has not carried out
    // by the fourth pass after it is asked again.
    constexpr uint32_t kPassFrames = 30, kWaitPasses = 4;
    // Three times undone within this many passes holds a dvar.
    constexpr uint32_t kHoldTimes = 3, kHoldPasses = 20;
    // A turn waits this long after a level is loaded before the first level
    // of the turn is held for its seconds: the match's opening is not a level
    // to measure.
    constexpr uint64_t kTurnSettleMs = 15000;
    // Without a word of the title that a level is loaded, a turn starts after
    // this many presents.
    constexpr uint64_t kTurnFallbackFrames = 60 * 150;
    // A dvar not registered by this pass is not in this executable.
    constexpr uint32_t kAbsentPasses = 8;

    uint32_t Load32(uint32_t address) { return *GuestPtr<be32>(address); }
    void Store32(uint32_t address, uint32_t value) { *GuestPtr<be32>(address) = value; }
    uint8_t Load8(uint32_t address) { return *GuestPtr<uint8_t>(address); }
    void Store8(uint32_t address, uint8_t value) { *GuestPtr<uint8_t>(address) = value; }

    graphics_preset::Value Read(graphics_preset::Kind kind, uint32_t dvar)
    {
        graphics_preset::Value value;
        value.kind = kind;
        const uint32_t at = dvar + kValueAt;
        if (kind == graphics_preset::Kind::Bool) value.whole = Load8(at) != 0;
        else if (kind == graphics_preset::Kind::Int) value.whole = int32_t(Load32(at));
        else
        {
            const uint32_t bits = Load32(at);
            std::memcpy(&value.real, &bits, sizeof bits);
        }
        return value;
    }

    void Write(uint32_t dvar, const graphics_preset::Value& value)
    {
        const uint32_t at = dvar + kValueAt;
        if (value.kind == graphics_preset::Kind::Bool) Store8(at, value.whole ? 1 : 0);
        else if (value.kind == graphics_preset::Kind::Int) Store32(at, uint32_t(value.whole));
        else
        {
            uint32_t bits;
            std::memcpy(&bits, &value.real, sizeof bits);
            Store32(at, bits);
        }
    }

    graphics_preset::Value Make(graphics_preset::Kind kind, float number)
    {
        graphics_preset::Value value;
        value.kind = kind;
        if (kind == graphics_preset::Kind::Float) value.real = number;
        else if (kind == graphics_preset::Kind::Bool) value.whole = number != 0.0f;
        else value.whole = int32_t(std::lround(number));
        return value;
    }

    // The text a value is asked for with, as it is typed at the console.
    std::string Text(const graphics_preset::Value& value)
    {
        char text[32];
        if (value.kind == graphics_preset::Kind::Float) std::snprintf(text, sizeof text, "%.7g", double(value.real));
        else std::snprintf(text, sizeof text, "%d", value.whole);
        return text;
    }

    uint8_t TypeOf(graphics_preset::Kind kind)
    {
        return kind == graphics_preset::Kind::Bool ? kTypeBool : kind == graphics_preset::Kind::Int ? kTypeInt : kTypeFloat;
    }

    const char* const kTurnLabel[graphics_preset::kLevels] = {
        "preset: lowest", "preset: very low", "preset: low", "preset: medium", "preset: high" };
    // High first and again at the end, to show the run's own drift.
    constexpr graphics_preset::Level kTurnOrder[] = {
        graphics_preset::Level::High, graphics_preset::Level::Medium, graphics_preset::Level::Low,
        graphics_preset::Level::VeryLow, graphics_preset::Level::Lowest, graphics_preset::Level::High };
    constexpr int kTurnLength = int(sizeof kTurnOrder / sizeof kTurnOrder[0]);

    // A row the plan owns, except the screen effects where MW2_POST is given:
    // that word is the more specific, the post effects hook (gpu/d3d_hooks.cpp)
    // carries it out, and two writers of one dvar is what one place deciding
    // each row rules out.
    bool OwnsRow(const graphics_preset::Plan& plan, graphics_preset::Cut cut)
    {
        return plan.Owns(cut) && !(cut == graphics_preset::Cut::ScreenEffects && env::Text("MW2_POST"));
    }
}

bool graphics_preset::Value::Same(const Value& other) const
{
    if (kind == Kind::Float || other.kind == Kind::Float)
    {
        const float a = AsFloat(), b = other.AsFloat();
        return std::fabs(a - b) <= 1e-4f * std::max(1.0f, std::fabs(a));
    }
    return whole == other.whole;
}

graphics_preset::Engine::Engine(const Plan& plan, FarMode farMode, double fovDegrees)
    : m_plan(plan), m_farMode(farMode), m_fov(fovDegrees), m_level(plan.level)
{
}

void graphics_preset::Engine::Note(const char* name, uint32_t dvar)
{
    if (!name || !dvar) return;
    for (size_t i = 0; i < kSettingCount; i++)
        if (std::strcmp(name, kSettings[i].dvar) == 0) { m_slots[i].dvar.store(dvar, std::memory_order_release); return; }
    for (size_t i = 0; i < kPerformanceCount; i++)
        if (kPerformance[i].dvar && std::strcmp(name, kPerformance[i].dvar) == 0)
        {
            m_performance[i].dvar.store(dvar, std::memory_order_release);
            return;
        }
    if (std::strcmp(name, kShadowMaster) == 0) m_master.dvar.store(dvar, std::memory_order_release);
    else if (std::strcmp(name, kRunning) == 0) m_running.dvar.store(dvar, std::memory_order_release);
}

// The map's own far plane: 0 where no address for it is known (the caller
// then has nothing to compare the level's distance with), and -1 where there
// is one and the title holds none, as before a level is loaded.
float graphics_preset::Engine::MapFar() const
{
    if (!m_mapFarAt) return 0;
    const uint32_t bits = Load32(m_mapFarAt);
    float distance;
    std::memcpy(&distance, &bits, sizeof distance);
    return distance == distance && distance > 0 && distance < 1.0e9f ? distance : -1;
}

graphics_preset::Engine::Counts graphics_preset::Engine::Count() const
{
    Counts counts;
    for (const Slot& slot : m_slots)
    {
        if (!slot.dvar.load(std::memory_order_acquire)) { counts.absent++; continue; }
        counts.asked++;
        if (slot.took) counts.took++;
        if (slot.phase == Phase::Refused) counts.refused++;
        if (slot.hold) counts.held++;
    }
    return counts;
}

graphics_preset::Engine::Counts graphics_preset::Engine::CountPerformance() const
{
    Counts counts;
    for (size_t i = 0; i < kPerformanceCount; i++)
    {
        const Slot& slot = m_performance[i];
        if (!kPerformance[i].dvar) continue;
        if (!slot.dvar.load(std::memory_order_acquire)) { counts.absent++; continue; }
        counts.asked++;
        if (slot.took) counts.took++;
        if (slot.phase == Phase::Refused) counts.refused++;
        if (slot.hold) counts.held++;
    }
    return counts;
}

// The sun's shadows go through the switch the Android menu uses, so the
// governor (adaptive.cpp) knows the shadows are the player's where a level
// says On or Off. An explicit MW2_SHADOWS is more specific than a level and
// decides.
void graphics_preset::Engine::ApplySun()
{
    if (!m_plan.Owns(Cut::SunShadows)) return;
    if (env::Text("MW2_SHADOWS"))
    {
        if (!m_sunStated)
            LOGI("preset: MW2_SHADOWS decides the sun's shadows, not the level's row");
        m_sunStated = true;
        return;
    }
    const Sun sun = SunAt(m_level);
    live::SetSunShadows(sun == Sun::Auto ? -1 : sun == Sun::On ? 1 : 0);
    m_sunAsked = sun;
    m_sunStated = true;
    m_masterPasses = 0;
    m_masterReported = false;
}

const char* graphics_preset::Engine::SunOffReason() const
{
    return m_sunStated && m_sunAsked == Sun::Off && m_plan.Owns(Cut::SunShadows) && !env::Text("MW2_SHADOWS")
               ? kTurnLabel[int(m_level)] : nullptr;
}

// What `sm_enable` reads after the shadows hook has sent what the level said:
// the hook writes it, this only reads, so the first run's log has the dvar's
// line like every other's.
void graphics_preset::Engine::Master()
{
    const uint32_t dvar = m_master.dvar.load(std::memory_order_acquire);
    if (!m_sunStated || m_sunAsked == Sun::Auto || !dvar || m_masterReported || !m_plan.Owns(Cut::SunShadows)) return;
    if (env::Text("MW2_SHADOWS")) return;
    const bool wanted = m_sunAsked == Sun::On;
    const bool reads = Read(Kind::Bool, dvar).whole != 0;
    m_masterPasses++;
    if (reads == wanted)
    {
        LOGI("preset: sm_enable asked %d (the sun's shadows %s, sent by the shadows hook), reads %d", wanted ? 1 : 0,
             wanted ? "on" : "off", reads ? 1 : 0);
        m_masterReported = true;
    }
    else if (m_masterPasses >= kWaitPasses + 2)
    {
        LOGW("preset: sm_enable asked %d (the sun's shadows %s, sent by the shadows hook), reads %d: not taken",
             wanted ? 1 : 0, wanted ? "on" : "off", reads ? 1 : 0);
        m_masterReported = true;
    }
}

void graphics_preset::Engine::Apply(Level level, const char* why)
{
    m_level = level;
    m_levelChanges++;
    // Every dvar is asked again, and a refusal is tried again at the new
    // level: its answer may not be the same for another value.
    for (Slot* slots : { m_slots, m_performance })
        for (size_t i = 0; i < (slots == m_slots ? kSettingCount : kPerformanceCount); i++)
        {
            slots[i].took = false;
            if (slots[i].phase == Phase::Refused) slots[i].phase = Phase::Idle;
        }
    m_summarised = false;
    m_dirty = true;

    // What this level owns, in a line; Performance's rows after the level's.
    std::string owned, held;
    for (int cut = 0; cut < kCuts; cut++)
    {
        const std::string name(kRows[cut].name);
        if (OwnsRow(m_plan, Cut(cut))) owned += (owned.empty() ? "" : ", ") + name;
        else if (m_plan.active) held += (held.empty() ? "" : ", ") + name;
    }
    for (const PerformanceRow& row : kPerformance)
    {
        if (!m_plan.performance) break;
        std::string& list = m_plan.Performs(row) ? owned : held;
        list += (list.empty() ? "" : ", ") + std::string(row.name);
    }
    LOGI("preset: %s%s (%s): %s%s%s", m_plan.active ? Info(level).label : kPerformanceLabel,
         m_plan.active && m_plan.performance ? " with Performance" : "", why,
         owned.empty() ? "no rows" : owned.c_str(), held.empty() ? "" : "; held back, not the preset's: ", held.c_str());
    if (m_plan.sightHeld && !m_heldSaid)
    {
        m_heldSaid = true;
        LOGW("preset: this multiplayer program may have other people in it (MW2_NETWORK=%s): the cuts that change what "
             "a player sees of another (draw distance, far objects, sun and spot shadows, dynamic lights, effects' "
             "lights, screen effects) are left to what the port does without a level; MW2_PRESET_ONLINE=1 applies "
             "them where every player of the match has the same level",
             env::Text("MW2_NETWORK") ? env::Text("MW2_NETWORK") : "");
    }
    ApplySun();
    if (m_plan.Owns(Cut::ModelDetail) && (m_turning || !env::Text("MW2_LOD_BIAS")))
        live::SetDetailBias(DetailAt(level));
    else if (m_plan.Owns(Cut::ModelDetail))
        LOGI("preset: MW2_LOD_BIAS=%s decides the model detail, not the level's row", env::Text("MW2_LOD_BIAS"));
    if (m_turning) report::Variant(kTurnLabel[int(level)]);
}

// A turn: the levels in order, each held for MW2_PRESET_TURN seconds once a
// level is loaded, counted on the clock the caller gives.
void graphics_preset::Engine::Turn(uint64_t milliseconds)
{
    if (!m_plan.turn) return;
    if (!m_turnStarted)
    {
        const uint32_t dvar = m_running.dvar.load(std::memory_order_acquire);
        const bool running = dvar && Read(Kind::Bool, dvar).whole != 0;
        if (!running && m_frame < kTurnFallbackFrames) return;
        m_turnStarted = true;
        m_turnStartMs = milliseconds + (running ? kTurnSettleMs : 0);
        m_turning = true;
        LOGI("preset: the turn begins %s: each level for %u s, high, medium, low, very low, lowest, high again",
             running ? "15 s after the level loaded" : "(the title never said a level loaded)", m_plan.turn);
    }
    if (milliseconds < m_turnStartMs) return;
    const int index = int(((milliseconds - m_turnStartMs) / (uint64_t(m_plan.turn) * 1000u)) % kTurnLength);
    if (index == m_turnIndex) return;
    m_turnIndex = index;
    Apply(kTurnOrder[index], "turn");
}

// One look at every dvar. The dvars are asked for here, read back here, and
// the title's own value is kept here: a level's by what the level asks, a
// row of Performance's by the row's value.
void graphics_preset::Engine::Pass(uint64_t milliseconds)
{
    m_pass++;
    m_dirty = false;
    const float mapFar = MapFar();
    bool busy = false;
    // A line is the title's once the console's pump has handed it over, and
    // the pump runs with the title's own frame: at the start and through a
    // level's load frames are presented and it does not. The wait for an
    // answer counts from the hand-over.
    const bool unsent = console::Waiting() != 0;
    int farAt = -1;
    const auto look = [&](const Setting& setting, Slot& slot, bool owned, float asked)
    {
        const uint32_t dvar = slot.dvar.load(std::memory_order_acquire);
        if (!dvar)
        {
            // Some of the title's dvars are registered with the level and not at start, so this is no proof that
            // the executable lacks one; a line follows if it turns up.
            if (m_pass == kAbsentPasses && !slot.reportedAbsent)
            {
                slot.reportedAbsent = true;
                LOGI("preset: %s: not registered by the title yet (not in this executable, or registered with the level)",
                     setting.dvar);
            }
            return;
        }
        if (slot.reportedAbsent)
        {
            slot.reportedAbsent = false;
            LOGI("preset: %s was registered after all (with the level)", setting.dvar);
        }
        if (slot.wrongType) return;
        if (Load8(dvar + kTypeAt) != TypeOf(setting.kind))
        {
            slot.wrongType = true;
            LOGW("preset: %s is type %u here and the table says %u: left alone", setting.dvar, unsigned(Load8(dvar + kTypeAt)),
                 unsigned(TypeOf(setting.kind)));
            return;
        }
        const Value current = Read(setting.kind, dvar);

        if (slot.phase == Phase::Asked || slot.phase == Phase::AskedLifted)
        {
            busy = true;
            if (current.Same(slot.pending))
            {
                // Taken. The write is over: the cheat bit goes back as it was.
                if (slot.lifted)
                {
                    Store32(dvar + kFlagsAt, (Load32(dvar + kFlagsAt) & ~kCheat) | slot.savedFlags);
                    slot.lifted = false;
                }
                const bool toOwn = slot.ownKnown && slot.pending.Same(slot.own);
                LOGI("preset: %s asked %s%s, reads %s%s", setting.dvar, Text(slot.pending).c_str(),
                     toOwn ? " (the title's own)" : "", Text(current).c_str(),
                     slot.phase == Phase::AskedLifted ? "; it took only with the cheat flag lifted" : "");
                slot.writtenKnown = !toOwn;
                slot.written = slot.pending;
                slot.took = true;
                slot.phase = Phase::Idle;
                return;
            }
            if (unsent) { slot.pendingSince = m_pass; return; }
            if (m_pass - slot.pendingSince < kWaitPasses) return;
            const uint32_t flags = Load32(dvar + kFlagsAt);
            if (slot.phase == Phase::Asked && (flags & kCheat))
            {
                // The title did not take it. Lifted on this dvar alone, and
                // asked again.
                slot.savedFlags = flags & kCheat;
                Store32(dvar + kFlagsAt, flags & ~kCheat);
                slot.lifted = true;
                slot.phase = Phase::AskedLifted;
                slot.pendingSince = m_pass;
                const std::string command = std::string(setting.dvar) + " " + Text(slot.pending);
                console::RunNow(command.c_str());
                return;
            }
            if (slot.lifted)
            {
                Store32(dvar + kFlagsAt, (Load32(dvar + kFlagsAt) & ~kCheat) | slot.savedFlags);
                slot.lifted = false;
            }
            // The flags as the title made them, not as they stood with the cheat bit lifted for the second ask.
            LOGW("preset: %s asked %s, reads %s: REFUSED (flags 0x%X%s)", setting.dvar, Text(slot.pending).c_str(),
                 Text(current).c_str(), unsigned(flags | (slot.phase == Phase::AskedLifted ? slot.savedFlags : 0u)),
                 slot.phase == Phase::AskedLifted ? "; asked twice, the second time with the cheat flag lifted" : "");
            slot.phase = Phase::Refused;
            slot.writtenKnown = false;
            return;
        }
        if (slot.phase == Phase::Refused)
        {
            // Taken after all, later than the wait allows for: it is held
            // from here as one that took at once is.
            if (!current.Same(slot.pending)) return;
            LOGI("preset: %s reads %s now: the title took it late", setting.dvar, Text(current).c_str());
            slot.writtenKnown = !(slot.ownKnown && slot.pending.Same(slot.own));
            slot.written = slot.pending;
            slot.took = true;
            slot.phase = Phase::Idle;
            return;
        }

        // Idle. The title's own value: what it holds when nothing of ours is
        // in force, or when it is not what was written (a script set it). A
        // held dvar is rewritten at every present, so what a pass reads of it
        // between the title's write and ours is not a new own value.
        if (!slot.ownKnown || !slot.writtenKnown) { slot.own = current; slot.ownKnown = true; }
        else if (!slot.hold && !current.Same(slot.written))
        {
            slot.own = current;
            slot.writtenKnown = false;
            if (m_pass - slot.undoneFrom > kHoldPasses) { slot.undone = 0; slot.undoneFrom = m_pass; }
            slot.undone++;
            if (slot.undone <= 2)
                LOGI("preset: %s was %s and the title or a script made it %s: it is the title's own now%s",
                     setting.dvar, Text(slot.written).c_str(), Text(current).c_str(),
                     slot.hold ? "" : "; asked again");
            if (slot.undone >= kHoldTimes && !slot.hold)
            {
                slot.hold = true;
                LOGW("preset: %s is set again by the title %u times within %u passes: from now it is written into "
                     "guest memory at every present", setting.dvar, slot.undone, kHoldPasses);
            }
        }

        // `owned`: the row is the preset's in this run.
        const float own = slot.own.AsFloat();
        // The draw distance waits for a level: with no map far plane held there is nothing to hold the level's
        // distance against, and one beyond the map's own would be a raise above High.
        const bool waiting = owned && setting.quality == Quality::FarPlane && mapFar < 0;
        if (waiting && !slot.waitSaid && m_pass >= kAbsentPasses)
        {
            slot.waitSaid = true;
            LOGI("preset: %s waits for a level's far plane (the title holds none yet, as in the menus)", setting.dvar);
        }
        const float wanted = owned && !waiting ? Held(setting, asked, own, mapFar > 0 ? mapFar : 0) : own;
        const Value goal = Make(setting.kind, wanted);
        if (current.Same(goal))
        {
            if (!slot.took && !waiting)
            {
                slot.took = true;
                if (owned && asked != kOwn)
                {
                    // What was asked for, and why the dvar is not at it where it is not.
                    const Value want = Make(setting.kind, asked);
                    LOGI("preset: %s asked %s, reads %s (%s)", setting.dvar, Text(want).c_str(), Text(current).c_str(),
                         goal.Same(want)                          ? "it was so already"
                         : setting.quality == Quality::FarPlane ? "the map's own far plane is no farther: kept"
                                                                  : "the title's own is already cut further: kept");
                }
            }
            if (slot.hold && goal.Same(slot.own)) { slot.hold = false; slot.writtenKnown = false; }
            return;
        }
        if (slot.hold && slot.writtenKnown)
        {
            // Held: the write is made at every present; this pass only moves
            // what is wanted on.
            slot.written = goal;
            return;
        }
        const std::string command = std::string(setting.dvar) + " " + Text(goal);
        console::RunNow(command.c_str());
        slot.pending = goal;
        slot.pendingSince = m_pass;
        slot.phase = Phase::Asked;
        busy = true;
    };
    // A level's dvars where a level is in force, Performance's where it is:
    // the other table's are not looked at, as with neither there is no engine.
    for (size_t i = 0; i < kSettingCount && m_plan.active; i++)
    {
        if (kSettings[i].cut == Cut::DrawDistance) farAt = int(i);
        look(kSettings[i], m_slots[i], OwnsRow(m_plan, kSettings[i].cut), Asked(kSettings[i], m_level));
    }
    for (size_t i = 0; i < kPerformanceCount && m_plan.performance; i++)
        if (kPerformance[i].dvar)
            look(AsSetting(kPerformance[i]), m_performance[i], m_plan.Performs(kPerformance[i]), kPerformance[i].value);

    // The draw distance in force, for the version hook: what a far plane the
    // preset set (not the title's own, not the map's) allows.
    float limit = 0;
    if (farAt >= 0 && m_farMode != FarMode::Off && m_plan.Owns(Cut::FarObjects) && FarObjectsAt(m_level))
    {
        const Slot& slot = m_slots[farAt];
        if (slot.writtenKnown && slot.written.real > 0) limit = slot.written.real * float(FarSlack(m_fov));
    }
    m_farLimit.store(limit, std::memory_order_relaxed);

    Master();
    if (!busy && !m_summarised && m_pass >= 2)
    {
        m_summarised = true;
        Summary();
    }
    (void)milliseconds;
}

void graphics_preset::Engine::Summary()
{
    if (m_plan.active)
    {
        const Counts counts = Count();
        LOGI("preset: %s: %d of %zu dvars here; %d took, %d refused, %d held by writing, %d not in this executable",
             Info(m_level).label, counts.asked, kSettingCount, counts.took, counts.refused, counts.held, counts.absent);
    }
    if (m_plan.performance)
    {
        const Counts counts = CountPerformance();
        LOGI("preset: %s: %d of its dvars here; %d took, %d refused, %d held by writing, %d not in this executable",
             kPerformanceLabel, counts.asked, counts.took, counts.refused, counts.held, counts.absent);
    }
}

// Held dvars: written into guest memory at every present.
void graphics_preset::Engine::Hold()
{
    const auto hold = [](const Setting& setting, Slot& slot)
    {
        const uint32_t dvar = slot.dvar.load(std::memory_order_acquire);
        if (!slot.hold || !slot.writtenKnown || !dvar || slot.wrongType) return;
        if (!Read(setting.kind, dvar).Same(slot.written)) Write(dvar, slot.written);
    };
    for (size_t i = 0; i < kSettingCount; i++) hold(kSettings[i], m_slots[i]);
    for (size_t i = 0; i < kPerformanceCount; i++)
        if (kPerformance[i].dvar) hold(AsSetting(kPerformance[i]), m_performance[i]);
}

void graphics_preset::Engine::Tick(uint64_t milliseconds)
{
    m_frame++;
    if (!m_started)
    {
        m_started = true;
        Apply(m_level, m_plan.turn ? "MW2_PRESET_TURN" : "MW2_PRESET");
        m_nextFarLog = milliseconds + 10000;
    }
    Turn(milliseconds);
    if (m_dirty || m_frame % kPassFrames == 0) Pass(milliseconds);
    Hold();
    if (milliseconds >= m_nextFarLog)
    {
        m_nextFarLog = milliseconds + 10000;
        if (const uint64_t seen = m_farSeen.exchange(0, std::memory_order_relaxed))
        {
            const uint64_t beyond = m_farBeyond.exchange(0, std::memory_order_relaxed);
            LOGI("preset: far objects: %llu static models asked in 10 s, %llu beyond %.0f units (%s)",
                 (unsigned long long)seen, (unsigned long long)beyond, double(m_farLimit.load(std::memory_order_relaxed)),
                 m_farMode == FarMode::Skip ? "not sent" : "counted only, sent");
        }
    }
}

bool graphics_preset::Engine::FarObject(double distance)
{
    const float limit = m_farLimit.load(std::memory_order_relaxed);
    if (limit <= 0) return false;
    m_farSeen.fetch_add(1, std::memory_order_relaxed);
    if (distance <= double(limit)) return false;
    m_farBeyond.fetch_add(1, std::memory_order_relaxed);
    return m_farMode == FarMode::Skip;
}

double graphics_preset::FarSlack(double degrees)
{
    // The picture is 16:9 and `degrees` is the width of a 4:3 one, as the
    // title's cg_fov counts it, so the width of the 16:9 picture is wider.
    const double half = std::tan(std::clamp(degrees, 30.0, 140.0) * 0.5 * 3.14159265358979323846 / 180.0);
    // The corner's angle off the view's axis: its depth is the distance times
    // the cosine of it. A quarter in hand for a model's own size.
    const double corner = std::sqrt(1.0 + half * half * (1.0 + (9.0 / 16.0) * (9.0 / 16.0)));
    return std::max(1.5, 1.25 * corner);
}

// ---- the runtime: one engine for the run --------------------------------------

#if !defined(GRAPHICS_PRESET_TEST)
#if defined(AW_TITLE)
#include <ppc_recomp_shared.h>
#include "title.h"

// ---- the title's three executables ------------------------------------------
// The one routine every dvar's registration goes through, (name r3, type r4,
// flags r5, ...) -> the dvar, found in each executable by the call it makes
// (find by name, then make or merge) and checked against the registrations
// the atlas decodes (tools/aw_dvar_atlas.py). The campaign's typed routines
// call the generic one, so it is the one hook. The map's own far plane is the
// float the title's far-plane routine reads when r_zfar is 0 (that routine is
// sub_822B23B8 in title update 17, sub_822B8D00 in the disc's multiplayer and
// sub_82591AB8 in the campaign), and the static model passes are the
// functions that call the version hook for the world's models: their return
// addresses lie in these ranges (the callers of T_XModelGetLodForDist that
// walk the static instances; the entities' and the characters' callers are
// elsewhere and are never asked).
#if defined(AW_TITLE_TU17)
#define PRESET_Dvar_Register 82366E48
constexpr uint32_t kMapFarAt = 0x845DE148u;
constexpr uint32_t kStaticFrom = 0x822C2080u, kStaticTo = 0x822C3000u;
#elif defined(AW_TITLE_MP)
#define PRESET_Dvar_Register 823846C8
constexpr uint32_t kMapFarAt = 0x843E6938u;
constexpr uint32_t kStaticFrom = 0x822C9928u, kStaticTo = 0x822CB000u;
#else
#define PRESET_Dvar_Register 8249FA18
constexpr uint32_t kMapFarAt = 0x8493C4F8u;
constexpr uint32_t kStaticFrom = 0x82587C40u, kStaticTo = 0x82589000u;
#endif
#endif

namespace
{
#if defined(AW_TITLE)
    // The run's plan, from the environment.
    graphics_preset::Plan RunPlan()
    {
#if defined(AW_TITLE_MP)
        constexpr bool kMultiplayer = true;
#else
        constexpr bool kMultiplayer = false;
#endif
        return graphics_preset::Resolve(std::getenv("MW2_PRESET"), std::getenv("MW2_PRESET_TURN"),
                                        std::getenv("MW2_NETWORK"), env::Flag("MW2_PRESET_ONLINE"), kMultiplayer);
    }
#endif

    graphics_preset::Engine* Make()
    {
#if defined(AW_TITLE)
        const graphics_preset::Plan plan = RunPlan();
        if (plan.wrongLevel)
            LOGW("preset: MW2_PRESET=%s is none of high, medium, low, verylow, lowest or performance: no preset",
                 std::getenv("MW2_PRESET"));
        if (plan.wrongTurn)
            LOGW("preset: MW2_PRESET_TURN=%s is not a whole number of seconds from %u to 3600: no turn",
                 std::getenv("MW2_PRESET_TURN"), unsigned(graphics_preset::kTurnLeast));
        if (!plan.active && !plan.performance) return nullptr;
        graphics_preset::FarMode far = graphics_preset::FarMode::Skip;
        if (const char* text = env::Text("MW2_PRESET_FAR"))
            far = std::strcmp(text, "0") == 0 ? graphics_preset::FarMode::Off
                  : std::strcmp(text, "count") == 0 ? graphics_preset::FarMode::Count : graphics_preset::FarMode::Skip;
        static graphics_preset::Engine engine(plan, far, env::Real("MW2_FOV", 65.0));
        engine.SetMapFar(kMapFarAt);
        return &engine;
#else
        return nullptr;   // the other titles' dvars are not the table's
#endif
    }

    graphics_preset::Engine* Instance()
    {
        static graphics_preset::Engine* const engine = Make();
        return engine;
    }

    uint64_t Milliseconds()
    {
        return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    }
}

void graphics_preset::SetSwitches()
{
#if defined(AW_TITLE)
    PerformanceSwitches(RunPlan(), kPerformance, kPerformanceCount, [](const char* key, const char* word) {
        // The player's own line decides (settings::Load has set it by now).
        if (std::getenv(key)) return;
#ifdef _WIN32
        _putenv_s(key, word);
#else
        setenv(key, word, 0);
#endif
        LOGI("preset: %s sets %s=%s", kPerformanceLabel, key, word);
    });
#endif
}

void graphics_preset::Present()
{
    if (Engine* const engine = Instance()) engine->Tick(Milliseconds());
}

bool graphics_preset::OwnsScreenEffects()
{
    Engine* const engine = Instance();
    // MW2_POST is the more specific word and decides where it is given; the
    // Switch's defaults give none where the preset owns the row, so the one
    // that is there is the player's.
    return engine && engine->Owns(Cut::ScreenEffects) && !env::Text("MW2_POST");
}

const char* graphics_preset::SunOffReason()
{
    Engine* const engine = Instance();
    return engine ? engine->SunOffReason() : nullptr;
}

#if defined(AW_TITLE)
GUEST_HOOK(PRESET_Dvar_Register)
{
    const uint32_t name = ctx.r3.u32;
    GUEST_ORIG(PRESET_Dvar_Register)(ctx, base);
    graphics_preset::Registered(name, ctx.r3.u32);
    dvar_log::Registered(name, ctx.r3.u32);
}

void graphics_preset::Registered(uint32_t name, uint32_t dvar)
{
    Engine* const engine = Instance();
    if (engine && name && dvar) engine->Note(GuestPtr<const char>(name), dvar);
}

bool graphics_preset::SkipFarObject(uint32_t caller, double distance)
{
    Engine* const engine = Instance();
    if (!engine || caller < kStaticFrom || caller >= kStaticTo) return false;
    return engine->FarObject(distance);
}
#else
void graphics_preset::Registered(uint32_t, uint32_t) {}
bool graphics_preset::SkipFarObject(uint32_t, double) { return false; }
#endif
#endif
