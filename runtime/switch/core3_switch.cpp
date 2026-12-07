// Horizon's side of core3_switch.h: where the game's threads go over the
// process's cores, the meter on core 3 and the failsafe, with MW2_CPU_CORES
// and the keys after it (the header has them, docs/fourth-core.md the reasons).
// Everything here is inert unless the process has a fourth core and one of
// MW2_CPU_CORES, MW2_CPU_CORES_TURN or MW2_CPU_CORES_LOG is set: every call
// then is the svc call platform_switch.cpp asked for, and no thread is wrapped.
#include "core3_switch.h"
#include "../env.h"
#include "../log.h"
#include "../report.h"

#include <switch.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace
{
    using core3::Cores;
    using core3::Placement;

    // A thread the process made, by its handle. The ask is what the platform
    // layer, or libnx for a new thread, wanted for it, which is where the
    // thread goes back to when the placement changes.
    struct Slot
    {
        uint32_t handle = 0;
        uint64_t id = 0;            // the thread's id: a handle's number may come back for another thread
        bool asked = false;
        int32_t ideal = -1;
        uint32_t mask = 0;
        int rule = -1;              // the rule that names it
        int homePriority = 0;       // the priority it was given, for a rule that has one of its own; 0 when not known
        bool pinned = false;        // on core 3 alone now
        bool fixed = false;         // the meter's: never placed
        char name[40] = {};
    };

    std::mutex g_lock;
    std::vector<Slot> g_slots;      // under g_lock

    std::once_flag g_once;
    std::atomic<bool> g_started{ false };
    std::atomic<bool> g_active{ false };
    std::atomic<uint8_t> g_placement{ uint8_t(Placement::Today) };
    std::atomic<bool> g_tripped{ false };
    std::atomic<bool> g_turning{ false };
    std::atomic<int> g_pending{ -1 };    // a placement for the meter to put in force (the turn's)
    core3::Rules g_rules;                // read once, then only read
    core3::Failsafe g_failsafe;          // the meter's alone
    core3::Turn g_turn;                  // the ring consumer's alone
    uint32_t g_logSeconds = 10;
    uint32_t g_spin = 0;
    Thread g_meterThread, g_spinThread;

    Placement Now() { return Placement(g_placement.load(std::memory_order_relaxed)); }

    // A line of the report that is read as a series: written as it comes,
    // not folded as a line that repeats is (log.h).
    void Periodic(const char* format, ...) __attribute__((format(printf, 1, 2)));
    void Periodic(const char* format, ...)
    {
        char text[768];
        va_list arguments;
        va_start(arguments, format);
        std::vsnprintf(text, sizeof text, format, arguments);
        va_end(arguments);
        std::fprintf(stderr, "%s[i] %s\n", mw2log::Stamp(), text);
    }

    uint32_t Real(uint32_t thread) { return thread == CUR_THREAD_HANDLE ? uint32_t(threadGetCurHandle()) : thread; }

    // With g_lock held: the slot of the thread with this handle, made if there
    // is none. A slot whose thread has ended, and whose handle came back for
    // another, is that other's. Null for a handle that is no thread.
    Slot* Obtain(uint32_t handle)
    {
        u64 id = 0;
        if (R_FAILED(svcGetThreadId(&id, Handle(handle)))) return nullptr;
        for (Slot& s : g_slots)
        {
            if (s.handle != handle) continue;
            if (s.id != id) s = Slot{ handle, id };
            return &s;
        }
        g_slots.push_back(Slot{ handle, id });
        return &g_slots.back();
    }

    bool Alive(const Slot& s)
    {
        u64 id = 0;
        return R_SUCCEEDED(svcGetThreadId(&id, Handle(s.handle))) && id == s.id;
    }

    const core3::Rule* RuleOf(const Slot& s) { return s.rule >= 0 ? &g_rules.rule[s.rule] : nullptr; }

    Result SetCores(Handle thread, const Cores& c)
    {
        Result rc = svcSetThreadCoreMask(thread, c.ideal, c.mask);
        if (R_FAILED(rc) && c.ideal != -1) rc = svcSetThreadCoreMask(thread, -1, c.mask);
        return rc;
    }

    // The thread gets what the placement gives it: its cores, and a thread
    // whose rule has a priority of its own has that while the rules are in
    // force and its own after. True if nothing was refused.
    bool Apply(const Slot& s, Placement placement, bool& pinned)
    {
        const core3::Rule* rule = RuleOf(s);
        bool ok = true;
        pinned = false;
        if (s.asked)
        {
            const Cores c = core3::Place(placement, core3::ProcessCores(), { s.ideal, s.mask }, rule);
            ok = R_SUCCEEDED(SetCores(Handle(s.handle), c));
            pinned = ok && c.mask == core3::kCore3;
        }
        if (rule && rule->priority > 0 && s.homePriority > 0)
        {
            const int wanted = placement == Placement::Rules ? rule->priority : s.homePriority;
            ok = R_SUCCEEDED(svcSetThreadPriority(Handle(s.handle), u32(wanted))) && ok;
        }
        return ok;
    }

    // Every thread in the placement, now. The meter's thread, or the first
    // call, before any thread of the meter's is there to be moved.
    void SetPlacement(Placement placement, const char* why, const char* label)
    {
        g_placement.store(uint8_t(placement), std::memory_order_release);
        std::vector<Slot> all;
        {
            std::lock_guard held(g_lock);
            all = g_slots;
        }
        size_t placed = 0, refused = 0;
        for (Slot& s : all)
        {
            if (s.fixed || !Alive(s)) continue;
            if (!s.asked)
            {
                // Made, and not yet running: what it has is what it asked for.
                s32 ideal = -1;
                u64 mask = 0;
                if (R_FAILED(svcGetThreadCoreMask(&ideal, &mask, Handle(s.handle)))) continue;
                s.asked = true;
                s.ideal = ideal;
                s.mask = uint32_t(mask);
            }
            bool pinned = false;
            (Apply(s, placement, pinned) ? placed : refused)++;
            std::lock_guard held(g_lock);
            for (Slot& mine : g_slots)
                if (mine.handle == s.handle && mine.id == s.id)
                {
                    if (!mine.asked)
                    {
                        mine.asked = true;
                        mine.ideal = s.ideal;
                        mine.mask = s.mask;
                    }
                    mine.pinned = pinned;
                }
        }
        Periodic("core3: now %s (%s): %zu threads placed%s", core3::Words(placement), why, placed,
                 refused ? ", some refused by the kernel" : "");
        if (label && g_turning.load(std::memory_order_relaxed)) report::Variant(label);
    }

    u64 IdleHere()
    {
        u64 idle = 0;
        svcGetInfo(&idle, InfoType_IdleTickCount, INVALID_HANDLE, ~0ull);
        return idle;
    }

    bool ThreadTicks(uint32_t handle, u64& ticks)
    {
        return R_SUCCEEDED(svcGetInfo(&ticks, InfoType_ThreadTickCount, Handle(handle), ~0ull)) ||
               R_SUCCEEDED(svcGetInfo(&ticks, InfoType_ThreadTickCountDeprecated, Handle(handle), ~0ull));
    }

    // The meter: a thread alone on core 3, above every thread of ours, that
    // wakes four times a second for as long as it takes to read a clock. A
    // reading a second: core 3's idle time, and the processor time of our
    // threads, which it keeps by each thread's id.
    void MeterMain(void*)
    {
        const u64 second = armGetSystemTickFreq();
        u64 last = armGetSystemTick(), lastIdle = IdleHere();
        std::unordered_map<u64, u64> before;
        core3::Window window;
        std::vector<std::pair<std::string, u64>> pinnedTime;
        Placement windowPlacement = Now();

        struct Probe { uint32_t handle; u64 id; bool pinned; std::string name; };
        const auto read = [&]() {
            const u64 now = armGetSystemTick(), idle = IdleHere();
            core3::Second s;
            s.elapsed = now - last;
            s.idle = idle >= lastIdle ? idle - lastIdle : 0;
            last = now;
            lastIdle = idle;
            std::vector<Probe> probes;
            {
                std::lock_guard held(g_lock);
                for (const Slot& slot : g_slots) probes.push_back({ slot.handle, slot.id, slot.pinned, slot.name });
            }
            std::unordered_map<u64, u64> after;
            for (const Probe& p : probes)
            {
                u64 ticks = 0;
                // The handle is this thread's, not another's that has it now.
                u64 now = 0;
                if (R_FAILED(svcGetThreadId(&now, Handle(p.handle))) || now != p.id) continue;
                if (!ThreadTicks(p.handle, ticks)) continue;
                after[p.id] = ticks;
                const auto was = before.find(p.id);
                if (was == before.end() || ticks < was->second) continue;   // a new thread counts from the next reading
                const u64 spent = ticks - was->second;
                s.ours += spent;
                if (!p.pinned) continue;
                s.pinned += spent;
                const auto at = std::find_if(pinnedTime.begin(), pinnedTime.end(),
                                             [&](const auto& one) { return one.first == p.name; });
                if (at != pinnedTime.end()) at->second += spent;
                else pinnedTime.push_back({ p.name, spent });
            }
            before = std::move(after);
            return s;
        };

        const auto flush = [&]() {
            if (window.seconds && g_logSeconds)
            {
                std::string names;
                for (const auto& [name, ticks] : pinnedTime)
                {
                    char one[96];
                    std::snprintf(one, sizeof one, "%s%s %u %%", names.empty() ? "; pinned there: " : ", ",
                                  name.c_str(), core3::Percent(ticks, window.elapsed));
                    names += one;
                }
                Periodic("core3: last %.0f s, %s: %s%s", double(window.elapsed) / double(second),
                         core3::Words(windowPlacement), core3::Summary(window).c_str(), names.c_str());
            }
            window.Clear();
            pinnedTime.clear();
            windowPlacement = Now();
        };

        for (;;)
        {
            svcSleepThread(250'000'000);
            const int next = g_pending.exchange(-1);
            if (next < 0 && armGetSystemTick() - last < second - second / 8) continue;
            const core3::Second s = read();
            window.Add(s);
            // The failsafe asks for whole seconds: a reading cut short by a
            // turn is not one.
            if (s.elapsed >= second * 3 / 4 && g_failsafe.Step(core3::HeldPercent(s), Now() == Placement::Rules))
            {
                flush();
                g_tripped.store(true, std::memory_order_release);
                Periodic("core3: FAILSAFE: our threads pinned to core 3 held %u %% of it in the last second, over %u %% "
                         "for %u s in a row: every thread is back on cores 0 to 2 and the rules stay off until the next "
                         "start",
                         core3::HeldPercent(s), g_failsafe.percent, g_failsafe.seconds);
                SetPlacement(Placement::Three, "the failsafe", "cores: three, after the failsafe");
                g_turning.store(false, std::memory_order_relaxed);
                windowPlacement = Now();
            }
            else if (next >= 0 && !g_tripped.load(std::memory_order_acquire))
            {
                flush();
                SetPlacement(Placement(next), "the turn", core3::Label(Placement(next)));
                windowPlacement = Now();
            }
            else if (g_logSeconds && window.seconds >= g_logSeconds) flush();
            else if (!g_logSeconds && window.seconds >= 60) window.Clear();
        }
    }

    // MW2_CPU_CORES_SPIN's thread: it works its share of every 100 ms, at the
    // lowest priority a process has, and is named by a rule that pins it to
    // core 3, which is how the failsafe is seen to act.
    void SpinMain(void*)
    {
        svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);
        core3::ThreadNamed(core3::kSpinnerName);
        const u64 cycle = armNsToTicks(100'000'000ull);
        const u64 work = cycle * g_spin / 100;
        for (;;)
        {
            const u64 from = armGetSystemTick();
            while (armGetSystemTick() - from < work) {}
            const u64 spent = armGetSystemTick() - from;
            if (spent < cycle) svcSleepThread(s64(armTicksToNs(cycle - spent)));
        }
    }

    // What a rule says, for the log.
    std::string Describe(const core3::Rule& rule)
    {
        char text[96];
        if (rule.mask) std::snprintf(text, sizeof text, "cores 0x%X", rule.mask);
        else std::snprintf(text, sizeof text, "its own cores and core 3");
        std::string out = text;
        if (rule.priority > 0)
        {
            std::snprintf(text, sizeof text, ", priority 0x%X", unsigned(rule.priority));
            out += text;
        }
        else out += ", its own priority";
        return out;
    }

    // "28 to 59", from the mask of the priorities a process may set.
    std::string PriorityRange(u64 mask)
    {
        if (!mask) return "none";
        char text[32];
        std::snprintf(text, sizeof text, "%d to %d", __builtin_ctzll(mask), 63 - __builtin_clzll(mask));
        return text;
    }

    void Configure()
    {
        const uint32_t process = core3::ProcessCores();
        const bool fourth = (process & ~core3::kApplication) != 0;

        bool known = true;
        const char* asked = env::Text("MW2_CPU_CORES");
        const Placement want = core3::ParsePlacement(asked, &known);
        if (!known)
            LOGW("core3: MW2_CPU_CORES=%s is not 3 or 4: left as if it were not set (every thread may use the fourth core "
                 "where the process has one)", asked);
        if (env::Text("MW2_CORE3"))
            LOGW("core3: MW2_CORE3 is not read any more: MW2_CPU_CORES=3 is what MW2_CORE3=0 was");

        const char* turn = env::Text("MW2_CPU_CORES_TURN");
        const uint32_t every = turn ? uint32_t(std::strtoul(turn, nullptr, 10)) : 0;
        const char* logText = env::Text("MW2_CPU_CORES_LOG");
        const bool logAsked = logText && core3::ParseSeconds(logText, g_logSeconds);
        if (logText && !logAsked)
            LOGW("core3: MW2_CPU_CORES_LOG=%s is not a number of seconds: %u", logText, g_logSeconds);
        if (!core3::ParseFailsafe(env::Text("MW2_CPU_CORES_FAILSAFE"), g_failsafe))
            LOGW("core3: MW2_CPU_CORES_FAILSAFE=%s is not <percent>[,<seconds>] or 0: it stays at %u %% for %u s",
                 env::Text("MW2_CPU_CORES_FAILSAFE"), g_failsafe.percent, g_failsafe.seconds);
        if (!core3::ParseSpin(env::Text("MW2_CPU_CORES_SPIN"), g_spin))
            LOGW("core3: MW2_CPU_CORES_SPIN=%s is not a percent from 0 to 90: no test thread",
                 env::Text("MW2_CPU_CORES_SPIN"));

#ifdef MW2_SWITCH2
        // The Switch 2's application has every core its mask has: there is no
        // system core to keep the game off or to share.
        (void)fourth; (void)want; (void)every; (void)logAsked;
        LOGI("switch: the process may run on cores 0x%X; its threads use 0x%X", process, process);
        LOGI("core3: nothing to do on the Switch 2, whose application has every core its mask has (MW2_CPU_CORES is the "
             "Switch's)");
        g_started.store(true, std::memory_order_release);
#else
        const bool active = fourth && ((asked && known) || every || logAsked);
        char note[96] = "";
        if (!fourth) std::snprintf(note, sizeof note, " (the launch keeps core 3 out: docs/fourth-core.md)");
        else if (want == Placement::Three) std::snprintf(note, sizeof note, " (MW2_CPU_CORES=3)");
        else if (want == Placement::Rules) std::snprintf(note, sizeof note, " (MW2_CPU_CORES=4: core 3 for the named threads)");
        // The line every earlier run has had, first.
        LOGI("switch: the process may run on cores 0x%X; its threads use 0x%X%s", process,
             core3::Allowed(fourth && want != Placement::Today ? Placement::Three : Placement::Today, process, process),
             note);

        if (!fourth)
        {
            if (asked && want == Placement::Rules)
                LOGW("core3: the process has cores 0x%X only: the system keeps the fourth, and this launch cannot give "
                     "it (the Homebrew Menu's has three; a forwarder made in Sphaira with CPU Cores 4, or an hbl.nsp "
                     "patched by switch/dev/hbl_core3.py, has it: docs/fourth-core.md). MW2_CPU_CORES=4 changes nothing",
                     process);
            else
                LOGI("core3: the process has cores 0x%X only, the application's three; the fourth is the system's "
                     "(docs/fourth-core.md says how a launch has it). Nothing here is changed", process);
            g_started.store(true, std::memory_order_release);
            return;
        }

        std::string problems;
        const char* rules = env::Text("MW2_CPU_CORES_RULES");
        core3::ParseRules(rules ? rules : core3::kDefaultRules, g_rules, problems);
        if (!problems.empty()) LOGW("core3: MW2_CPU_CORES_RULES: %s", problems.c_str());
        if (g_spin && g_rules.count < core3::kMaxRules)
        {
            core3::Rule rule{};
            std::snprintf(rule.name, sizeof rule.name, "%s", core3::kSpinnerName);
            rule.mask = core3::kCore3;
            rule.priority = 0x3B;
            g_rules.rule[g_rules.count++] = rule;
        }
        u64 priorities = ~0ull;
        svcGetInfo(&priorities, InfoType_PriorityMask, CUR_PROCESS_HANDLE, 0);
        size_t pinning = 0;
        for (size_t i = 0; i < g_rules.count; i++)
        {
            core3::Rule& rule = g_rules.rule[i];
            if (rule.priority > 0 && !((priorities >> rule.priority) & 1))
            {
                LOGW("core3: rule \"%s\": priority 0x%X is not one this process may set (%s): its own is kept", rule.name,
                     unsigned(rule.priority), PriorityRange(priorities).c_str());
                rule.priority = 0;
            }
            pinning += core3::Pins(rule) ? 1 : 0;
        }
        if (pinning > 1 && !g_spin)
            LOGW("core3: %zu rules pin a thread to core 3 alone: where one is above another there and waits for it, "
                 "polling, the lower is kept from running, and nothing of ours can take it off the core: keep one",
                 pinning);

        char turnText[128] = "none";
        if (every)
            std::snprintf(turnText, sizeof turnText, "%u world frames each: every thread on four, by rule, three, from %s",
                          every, core3::Name(want));
        char meterText[96] = "not running";
        if (active)
        {
            if (g_logSeconds) std::snprintf(meterText, sizeof meterText, "reads core 3 every second, a line every %u s", g_logSeconds);
            else std::snprintf(meterText, sizeof meterText, "reads core 3 every second, no line (MW2_CPU_CORES_LOG=0)");
        }
        LOGI("core3: process cores 0x%X, priorities %s. Placement: %s (MW2_CPU_CORES %s). Turn: %s. Meter: %s", process,
             PriorityRange(priorities).c_str(), core3::Words(want),
             asked ? asked : "unset, which changes nothing: every thread may use the fourth core as it always has",
             turnText, meterText);
        std::string list;
        for (size_t i = 0; i < g_rules.count; i++)
        {
            char one[160];
            std::snprintf(one, sizeof one, "%s\"%s\": %s", i ? "; " : "", g_rules.rule[i].name,
                          Describe(g_rules.rule[i]).c_str());
            list += one;
        }
        char failsafeText[96] = "off (MW2_CPU_CORES_FAILSAFE=0)";
        if (g_failsafe.Armed())
            std::snprintf(failsafeText, sizeof failsafeText, "the rules end when our pinned threads hold over %u %% of core 3 for %u s",
                          g_failsafe.percent, g_failsafe.seconds);
        LOGI("core3: rules, in force with the fourth core asked for by rule: %s. Failsafe: %s",
             list.empty() ? "none" : list.c_str(), failsafeText);
        if (!active)
        {
            g_started.store(true, std::memory_order_release);
            return;
        }

        g_active.store(true, std::memory_order_release);
        g_placement.store(uint8_t(want), std::memory_order_release);
        g_turn.every = every;
        g_turning.store(every != 0, std::memory_order_relaxed);
        g_started.store(true, std::memory_order_release);
        // The threads that came before this have their asks to be put in the placement.
        if (want != Placement::Today) SetPlacement(want, "the start", nullptr);
        if (every) report::Variant(core3::Label(want));

        // The meter: on core 3 alone and above every thread of ours (the sound's are 0x2A).
        if (R_SUCCEEDED(threadCreate(&g_meterThread, MeterMain, nullptr, nullptr, 0x4000, 0x28, 3)) &&
            R_SUCCEEDED(threadStart(&g_meterThread)))
        {
            std::lock_guard held(g_lock);
            for (Slot& s : g_slots)
                if (s.handle == uint32_t(g_meterThread.handle))
                {
                    s.fixed = true;
                    s.pinned = true;
                    std::snprintf(s.name, sizeof s.name, "core3 meter");
                }
        }
        else LOGE("core3: the meter thread could not be started: nothing is watching core 3");
        if (g_spin && R_SUCCEEDED(threadCreate(&g_spinThread, SpinMain, nullptr, nullptr, 0x4000, 0x2C, 0)) &&
            R_SUCCEEDED(threadStart(&g_spinThread)))
            LOGW("core3: MW2_CPU_CORES_SPIN=%u: a test thread works %u %% of every 100 ms at priority 0x3B, and a rule "
                 "of its own pins it to core 3 while the rules are in force", g_spin, g_spin);
#endif
    }

    // Every thread libnx makes starts here, in the thread itself, after
    // libnx has given it the process's whole mask (newlib's thread create
    // does, between making it and starting it): it takes its place before it
    // does anything.
    struct Start
    {
        void (*entry)(void*);
        void* argument;
    };

    void Entry(void* raw)
    {
        const Start start = *static_cast<const Start*>(raw);
        std::free(raw);
        s32 ideal = -1;
        u64 mask = 0;
        if (R_SUCCEEDED(svcGetThreadCoreMask(&ideal, &mask, CUR_THREAD_HANDLE)))
        {
            Slot copy;
            bool have = false;
            {
                std::lock_guard held(g_lock);
                if (Slot* s = Obtain(uint32_t(threadGetCurHandle())))
                {
                    s->asked = true;
                    s->ideal = ideal;
                    s->mask = uint32_t(mask);
                    copy = *s;
                    have = true;
                }
            }
            const Placement placement = Now();
            if (have && g_started.load(std::memory_order_acquire) && placement != Placement::Today)
            {
                bool pinned = false;
                Apply(copy, placement, pinned);
                std::lock_guard held(g_lock);
                if (Slot* s = Obtain(copy.handle)) s->pinned = pinned;
            }
        }
        start.entry(start.argument);
    }
}

uint32_t core3::ProcessCores()
{
    static const uint32_t mask = [] {
        u64 process = 0;
        if (R_FAILED(svcGetInfo(&process, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)) || !(process & 0b111))
            process = 0b111;
#ifdef MW2_SWITCH2
        // The Switch 2 gives an application more cores: every one its mask has.
        return u32(process & 0xFF);
#else
        // An application has cores 0 to 2; the fourth is the system's, and a
        // process whose NPDM allows it (an hbl.nsp patched for it, a forwarder
        // made with CPU Cores 4) may use it as well.
        return u32(process & 0b1111);
#endif
    }();
    return mask;
}

namespace
{
    // The settings are read at the first call that needs them, after .env is
    // (the thread of the main thread's own affinity, mw2::Run).
    void Begin() { std::call_once(g_once, &Configure); }
}

uint32_t core3::Allowed(uint32_t mask)
{
    Begin();
    return core3::Allowed(Now(), ProcessCores(), mask);
}

uint32_t core3::SetMask(uint32_t thread, int32_t ideal, uint32_t mask)
{
    Begin();
    if (!g_active.load(std::memory_order_acquire)) return svcSetThreadCoreMask(Handle(thread), ideal, mask);
    const core3::Rule* rule = nullptr;
    {
        std::lock_guard held(g_lock);
        Slot* s = Obtain(Real(thread));
        if (!s) return svcSetThreadCoreMask(Handle(thread), ideal, mask);
        s->asked = true;
        s->ideal = ideal;
        s->mask = mask;
        rule = RuleOf(*s);
    }
    const Cores c = core3::Place(Now(), ProcessCores(), { ideal, mask }, rule);
    const Result rc = SetCores(Handle(thread), c);
    std::lock_guard held(g_lock);
    if (Slot* s = Obtain(Real(thread))) s->pinned = R_SUCCEEDED(rc) && c.mask == core3::kCore3 && !s->fixed;
    return rc;
}

uint32_t core3::SetPriority(uint32_t thread, int32_t priority)
{
    Begin();
    if (!g_active.load(std::memory_order_acquire)) return svcSetThreadPriority(Handle(thread), u32(priority));
    int32_t actual = priority;
    {
        std::lock_guard held(g_lock);
        if (Slot* s = Obtain(Real(thread)))
        {
            s->homePriority = priority;
            const core3::Rule* rule = RuleOf(*s);
            if (rule && rule->priority > 0 && Now() == Placement::Rules) actual = rule->priority;
        }
    }
    return svcSetThreadPriority(Handle(thread), u32(actual));
}

void core3::WrapEntry(void (*entry)(void*), void* argument, void (**wrapped)(void*), void** wrappedArgument)
{
    *wrapped = entry;
    *wrappedArgument = argument;
#ifndef MW2_SWITCH2
    // The meter places itself; once the settings say nothing is to be done,
    // no thread is wrapped.
    if (entry == &MeterMain) return;
    if (g_started.load(std::memory_order_acquire) && !g_active.load(std::memory_order_acquire)) return;
    auto* start = static_cast<Start*>(std::malloc(sizeof(Start)));
    if (!start) return;
    *start = { entry, argument };
    *wrapped = &Entry;
    *wrappedArgument = start;
#endif
}

void core3::DropEntry(void* wrappedArgument) { std::free(wrappedArgument); }

void core3::Created(uint32_t handle)
{
    if (g_started.load(std::memory_order_acquire) && !g_active.load(std::memory_order_acquire)) return;
    std::lock_guard held(g_lock);
    Obtain(handle);
}

void core3::ThreadNamed(const char* name)
{
    if (!name || !*name) return;
    Begin();
    if (!g_active.load(std::memory_order_acquire)) return;
    const Rule* rule = core3::Match(g_rules, name);
    if (!rule) return;
    s32 priority = 0;
    svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);
    s32 ideal = -1;
    u64 mask = 0;
    const bool read = R_SUCCEEDED(svcGetThreadCoreMask(&ideal, &mask, CUR_THREAD_HANDLE));
    Slot copy;
    {
        std::lock_guard held(g_lock);
        Slot* s = Obtain(uint32_t(threadGetCurHandle()));
        if (!s) return;
        s->rule = int(rule - g_rules.rule);
        if (!s->homePriority) s->homePriority = priority;
        if (!s->asked && read)
        {
            s->asked = true;
            s->ideal = ideal;
            s->mask = uint32_t(mask);
        }
        std::snprintf(s->name, sizeof s->name, "%s", name);
        copy = *s;
    }
    bool pinned = false;
    const bool ruled = Now() == Placement::Rules;
    const bool ok = ruled ? Apply(copy, Placement::Rules, pinned) : true;
    if (ruled)
    {
        std::lock_guard held(g_lock);
        if (Slot* s = Obtain(copy.handle)) s->pinned = pinned;
    }
    LOGI("core3: the thread \"%s\" (handle %08X) is named by the rule \"%s\" (%s): %s", name,
         unsigned(threadGetCurHandle()), rule->name, Describe(*rule).c_str(),
         !ruled ? "it keeps the cores it has until the rules are in force" : ok ? "placed" : "REFUSED by the kernel");
}

void core3::Frame(bool world)
{
    if (!g_turning.load(std::memory_order_relaxed)) return;
    static bool said = false;
    if (!said)
    {
        said = true;
        report::Variant(core3::Label(Now()));
    }
    if (!g_turn.Frame(world)) return;
    const int from = g_pending.load(std::memory_order_acquire);
    g_pending.store(int(core3::Next(from >= 0 ? Placement(from) : Now())), std::memory_order_release);
}
