#pragma once
// Which clocks the Switch runs the game at, and how the game gives them back:
// the rules runtime/switch/system_switch.cpp applies with clkrst, Horizon-OC's
// hoc-clk and the system's apm, kept apart from libnx so
// tests/clock_choice_test.cpp checks them on a PC.
//
// MW2_CLOCKS, the launcher's Clocks setting:
//   unset, "", "0" or "console" -- the console's own, the default. The game
//       sets no clock and opens no clock tool's service: the CPU stays at
//       1020 MHz, the GPU and memory at the console's own rates in the hand or
//       docked, and sys-clk, Horizon-OC or any other tool keeps what it sets.
//       Anything else not below is the same.
//   "gpu384" and "gpu460" -- the two handheld boosts. The game sets no clock
//       here either: it asks the system (apm) for the system's own
//       configuration that runs the GPU at 384 or 460.8 MHz in the hand
//       instead of 307.2, the CPU and the memory as they are
//       (HandheldAsked). Docked nothing changes.
//   "max" -- Nintendo's highest rates: CPU 1785, GPU 921.6, memory 1600 MHz.
//   "oc"  -- the overclock: CPU 1963.5, GPU 1075.2, memory 1600 MHz, asked of
//       Horizon-OC's hoc-clk; without its loader they land on "max"'s.
// Versions 0.1.0 to 0.3.0 overclocked with the setting unset.
//
// MW2_CPU_MHZ, MW2_GPU_MHZ, MW2_EMC_MHZ: one clock at a rate of one's own
// instead of the choice's, with "max" or "oc" only.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace clocks
{
    enum class Choice
    {
        Console,
        Max,
        Overclock,
    };

    enum Module
    {
        kCpu,
        kGpu,
        kMemory,
        kModules,
    };

    struct Row
    {
        const char* name;
        const char* setting;   // its own rate in MHz
        uint32_t maxHz, overclockHz;
    };

    // The memory stays at 1600 MHz in both: Horizon-OC's memory overclock
    // made the graphics chip fault mid-match (system_switch.cpp).
    inline constexpr Row kRows[kModules] = {
        { "CPU", "MW2_CPU_MHZ", 1785000000u, 1963500000u },
        { "GPU", "MW2_GPU_MHZ", 921600000u, 1075200000u },
        { "memory", "MW2_EMC_MHZ", 1600000000u, 1600000000u },
    };

    inline bool Is(const char* setting, const char* value) { return std::strcmp(setting, value) == 0; }

    inline Choice Parse(const char* setting)
    {
        if (!setting) return Choice::Console;
        if (Is(setting, "max")) return Choice::Max;
        if (Is(setting, "oc")) return Choice::Overclock;
        return Choice::Console;
    }

    // The handheld boosts: the GPU at 384 or 460.8 MHz, the CPU and the
    // memory at the hand's own 1020 and 1331.2. 384 is among the
    // configurations every game could ask for from the start (0x0002....);
    // 460.8 is one of those Nintendo added for games that need more. Its twin
    // 0x92220007 takes the memory to 1600 MHz as well, for battery and warmth
    // and nothing this game waits for, and is never asked: where a system has
    // no 0x92220008 the hand keeps its own. Which of the two it is, and that
    // the clocks arrive some tenths of a second after apm takes the request,
    // are bo2-360-nx's findings (its sdk/src/ui/switch_apm.cpp, AlvaroEPena,
    // GPL-3.0).
    inline constexpr uint32_t kHandheld384 = 0x00020004u;
    inline constexpr uint32_t kHandheld460 = 0x92220008u;

    // The configuration asked of apm for the hand; 0, none. Neither setting is
    // a Choice: nothing is set through clkrst or asked of hoc-clk with them,
    // so for those it is the console's own.
    inline uint32_t HandheldAsked(const char* setting)
    {
        if (!setting) return 0;
        return Is(setting, "gpu384") ? kHandheld384 : Is(setting, "gpu460") ? kHandheld460 : 0;
    }

    // A value Parse reads as something written on purpose; the rest is
    // logged as not a choice (0.3.0's "stock", say).
    inline bool Known(const char* setting)
    {
        return !setting || !*setting || Is(setting, "0") || Is(setting, "console") || HandheldAsked(setting) ||
               Is(setting, "max") || Is(setting, "oc");
    }

    inline const char* Name(Choice choice)
    {
        switch (choice)
        {
            case Choice::Max: return "Nintendo's highest";
            case Choice::Overclock: return "the overclock";
            default: return "the console's own";
        }
    }

    // The rate to ask for, in Hz; 0, none (the console's own).
    inline uint32_t WantedHz(Choice choice, Module module, const char* ownMhz)
    {
        if (choice == Choice::Console) return 0;
        const long mhz = ownMhz ? std::strtol(ownMhz, nullptr, 10) : 0;
        if (mhz > 0 && mhz < 4000) return uint32_t(mhz) * 1000000u;
        return choice == Choice::Overclock ? kRows[module].overclockHz : kRows[module].maxHz;
    }

    // A clock the game set through clkrst. The system puts its own rate back
    // after sleep and when the console is docked or taken out, and its rates
    // differ between the two modes (the memory 1331.2 MHz in the hand and
    // 1600 docked, say): the rate given back at exit is the system's latest
    // for the mode the console is in then, not the one found at the start.
    struct Held
    {
        uint32_t system[2]{};   // the system's own, in the hand and docked; 0, never seen
        uint32_t wanted = 0;    // the game's, as it landed
    };

    // A rate read back while the game holds the clock. True: the system has
    // put its own back, and the game's is to be set again.
    inline bool Observe(Held& held, bool docked, uint32_t hz)
    {
        const uint32_t apart = hz > held.wanted ? hz - held.wanted : held.wanted - hz;
        if (!hz || apart <= 1000000u) return false;
        held.system[docked] = hz;
        return hz < held.wanted;
    }

    // The rate to set at exit; 0, none. A mode whose own rate was never seen
    // differing from the game's -- the memory docked, at 1600 -- has the
    // game's rate as its own, and nothing is set.
    inline uint32_t GiveBack(const Held& held, bool docked)
    {
        const uint32_t system = held.system[docked];
        return system && system != held.wanted ? system : 0;
    }

    // Horizon-OC's hoc-clk keeps one manual override per clock, the one its
    // overlay's sliders set (and the game asks with): the player's, an
    // earlier run's, or none (0). It answers GetCurrentContext (command 2)
    // into a buffer of at least its structure's size, where the override
    // lies at a place that depends on its GetApiVersion (command 0), u32 Hz,
    // CPU, GPU and memory first: API 1 (0.41, ef65b4d) after the title (u64),
    // its profile (u32) and two rows of five clocks; API 2 (2.x) after its
    // "stable" block's first 40 bytes. 0: a layout not known.
    inline constexpr size_t kHocContextBytes = 0x1000;
    inline uint32_t HocOverrideAt(uint32_t api)
    {
        return api == 1 ? 52 : api == 2 ? 40 : 0;
    }

    // The overrides in place, from the context's bytes; false when the layout
    // is not known or the bytes are not clocks (a fork that moved them).
    inline bool HocOverrides(uint32_t api, const uint8_t* bytes, size_t size, uint32_t out[kModules])
    {
        const uint32_t at = HocOverrideAt(api);
        if (!at || size < at + 4 * kModules) return false;
        for (int m = 0; m < kModules; m++)
        {
            uint32_t hz;
            std::memcpy(&hz, bytes + at + 4 * m, sizeof hz);
            if (hz && (hz < 50000000u || hz > 4000000000u)) return false;
            out[m] = hz;
        }
        return true;
    }

    // sdmc:/aw-nx/clocks.txt: written while the game holds changed clocks,
    // and kept after a give-back until hoc-clk is seen to have taken it (the
    // look a tick later, HocGiveBack); removed then. Found at the next start,
    // it says the last run ended before that (the system ended the process).
    struct Left
    {
        bool hoc = false;      // overrides asked of hoc-clk; else rates set through clkrst
        bool docked = false;   // clkrst: the mode the system rates are for
        uint32_t system[kModules]{};   // what to give back: hoc-clk's override before the game's (0, none), or the system's rate
        uint32_t set[kModules]{};      // the game's
        // The handheld boost, asked of apm: neither of the above. Two
        // configurations by number, the session's for the hand before the
        // game's and the one asked; of no mode, as it is the hand's in both.
        bool apm = false;
        uint32_t before = 0, asked = 0;
    };

    // The file's one line, its end included, is never longer than this.
    inline constexpr size_t kLeftBytes = 160;

    // The line into `line` (kLeftBytes for all of it), ended; its length.
    // No heap: the way out after a fault writes and compares it.
    inline size_t Write(const Left& left, char* line, size_t size)
    {
        if (!size) return 0;
        const int length =
            left.apm ? std::snprintf(line, size, "apm handheld %u %u\n", unsigned(left.before), unsigned(left.asked))
                     : std::snprintf(line, size, "%s %s %u %u %u %u %u %u\n", left.hoc ? "hoc" : "clkrst",
                                     left.docked ? "docked" : "handheld", unsigned(left.system[kCpu]),
                                     unsigned(left.system[kGpu]), unsigned(left.system[kMemory]),
                                     unsigned(left.set[kCpu]), unsigned(left.set[kGpu]), unsigned(left.set[kMemory]));
        if (length < 0) line[0] = 0;
        return length < 0 ? 0 : size_t(length) < size ? size_t(length) : size - 1;
    }

    inline std::string Write(const Left& left)
    {
        char line[kLeftBytes];
        return std::string(line, Write(left, line, sizeof line));
    }

    inline bool Read(const char* text, Left& left)
    {
        left = Left{};
        char kind[16]{}, mode[16]{};
        unsigned v[6]{};
        const int fields =
            std::sscanf(text, "%15s %15s %u %u %u %u %u %u", kind, mode, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]);
        if (Is(kind, "apm"))
        {
            if (fields != 4 || !Is(mode, "handheld") || !v[0] || !v[1]) return false;
            left.apm = true;
            left.before = v[0];
            left.asked = v[1];
            return true;
        }
        if (fields != 8) return false;
        if (!Is(kind, "hoc") && !Is(kind, "clkrst")) return false;
        if (!Is(mode, "docked") && !Is(mode, "handheld")) return false;
        left.hoc = Is(kind, "hoc");
        left.docked = Is(mode, "docked");
        for (int m = 0; m < kModules; m++)
        {
            left.system[m] = v[m];
            left.set[m] = v[kModules + m];
        }
        return true;
    }

    // The file names one mode, the one its system rates are for, and Undo
    // puts a run back only in that mode. So the file is written again when a
    // mode's own rate is news to the game, and when the console is in
    // another mode than the file names: docked and taken out again, neither
    // mode's rate is news, and a file that went on naming the dock left a run
    // the system then ended with the game's clocks at its next start in the
    // hand. hoc-clk's override is of no mode, and neither is what was asked
    // of apm.
    inline bool Stale(const Left& written, bool dockedNow, bool rateIsNews)
    {
        return !written.hoc && !written.apm && (rateIsNews || written.docked != dockedNow);
    }

    // What an earlier run left set through clkrst is put back -- to the
    // system's own rate -- only where nothing has moved it since: the clock is
    // still at that run's rate, in the mode its system rate is for. 0: leave it.
    inline uint32_t Undo(const Left& left, Module module, bool dockedNow, uint32_t hzNow)
    {
        if (left.hoc || left.apm || left.docked != dockedNow) return 0;
        const uint32_t set = left.set[module], system = left.system[module];
        if (!set || !system || set == system) return 0;
        const uint32_t apart = hzNow > set ? hzNow - set : set - hzNow;
        return apart <= 1000000u ? system : 0;
    }

    // The override an earlier run left asked of hoc-clk is put back to the
    // one in place before it -- 0 clearing it -- only where it is still that
    // run's: one the player set since stays. False: leave it.
    inline bool UndoHoc(const Left& left, Module module, uint32_t overrideNow, uint32_t& value)
    {
        if (!left.hoc || !left.set[module] || overrideNow != left.set[module]) return false;
        value = left.system[module];
        return true;
    }

    // hoc-clk takes an override into what it applies and shows at its next
    // tick: within a tick of a request it still shows what was there before.
    // The tick is hoc-clk's poll interval, 300 ms unless the player changed
    // that setting, which the game does not read (of hoc-clk it reads the
    // overrides alone): this is the usual tick and a margin, so a look this
    // long after a request has what hoc-clk made of it. No request depends
    // on it, as hoc-clk keeps the last one asked whatever its tick. With a
    // longer tick only the look comes early: it still finds the game's rate
    // and asks again, and from about two seconds up it uses all of
    // kHocAsksMost, warns, and leaves clocks.txt, which the next start finds
    // with nothing left to undo and removes.
    inline constexpr int64_t kHocSettledMs = 350;
    // A give-back hoc-clk still does not show is asked this often, and then
    // left to the next start (clocks.txt).
    inline constexpr int kHocAsksMost = 3;

    // The way out (system_switch.cpp's RestoreClocks) runs on the thread
    // that faulted or asked for the end and waits for no lock, so a raise
    // may be on its way on the presenter's thread: the clocks marked held,
    // clocks.txt written, hoc-clk not yet asked. The way out stores `ending`,
    // then takes what is held and asks for it back; where that went out
    // before the raise's request, the raise stayed, with nothing left to
    // take it back and clocks.txt removed. So the raising thread asks this
    // once its requests are out: the clocks of `taken` it has to give back
    // itself, now, marked held again for that (a give-back takes only what
    // is held), or 0 while no end has begun. `ending` is stored before the
    // way out gives back and read here after the raise is asked, so in
    // whichever order the two threads ran, a give-back follows the raise.
    inline uint32_t RaisedIntoTheEnd(const std::atomic<bool>& ending, std::atomic<uint32_t>& held, uint32_t taken)
    {
        if (!taken || !ending.load()) return 0;
        held.fetch_or(taken);
        return taken;
    }

    // At a give-back, with the override hoc-clk shows of the clock now:
    // whether the one from before the game's is asked for again. The game's
    // own shown is the plain case. The earlier one still shown is a give-back
    // within a tick of the raise, which hoc-clk has yet to show: left unasked,
    // that raise landed a moment later with nothing to take it back and the
    // game behind the HOME menu, and the console kept the game's rates until
    // it was restarted (HOME 146 ms after a film began: CPU 1785, GPU 921.6,
    // memory 1600 MHz from then on, and taken for the player's own by every
    // later start). Asked for while it is in place anyway, the earlier
    // override changes nothing. Any other override is one the player set
    // while the game held the clock, and stays his.
    inline bool GiveBackHoc(uint32_t set, uint32_t before, uint32_t overrideNow)
    {
        return set && (overrideNow == set || overrideNow == before);
    }

    // One clock's give-back asked of hoc-clk, kept until a look a tick later
    // has shown nothing of the game's left. Until then clocks.txt names it
    // (Name), so that a game the system ends meanwhile is finished by the
    // next start (UndoHoc).
    class HocGiveBack
    {
    public:
        enum class Seen
        {
            Gone,       // hoc-clk shows another override than the game's, or none: done
            AskAgain,   // the game's is still there: `value` is asked for once more
            Left,       // still there after kHocAsksMost requests: the next start's
        };
        // hoc-clk was asked for `before` in place of the game's `set`, at
        // `nowMs` of a steady clock.
        void Asked(uint32_t set, uint32_t before, int64_t nowMs)
        {
            set_ = set == before ? 0 : set;
            before_ = before;
            at_ = nowMs;
            asks_ = 1;
            left_ = false;
        }
        // The game asked for its own rate again: nothing to look for.
        void Raised() { set_ = 0; }
        // Not yet seen gone: clocks.txt names it.
        bool Open() const { return set_ != 0; }
        // Milliseconds until the look (0: due); -1 with none to come.
        int64_t DueIn(int64_t nowMs) const
        {
            if (!set_ || left_) return -1;
            return nowMs - at_ >= kHocSettledMs ? 0 : kHocSettledMs - (nowMs - at_);
        }
        // The look, once due, with the override hoc-clk shows.
        Seen Look(uint32_t overrideNow, int64_t nowMs, uint32_t& value)
        {
            if (!set_ || overrideNow != set_)
            {
                set_ = 0;
                return Seen::Gone;
            }
            if (asks_ >= kHocAsksMost)
            {
                left_ = true;
                return Seen::Left;
            }
            ++asks_;
            at_ = nowMs;
            value = before_;
            return Seen::AskAgain;
        }
        // In clocks.txt while open, as the clock the game held.
        void Name(Left& left, Module module) const
        {
            if (!set_) return;
            left.system[module] = before_;
            left.set[module] = set_;
        }
        int Asks() const { return asks_; }

    private:
        uint32_t set_ = 0, before_ = 0;
        int64_t at_ = 0;
        int asks_ = 0;
        bool left_ = false;
    };

    // The system's performance configurations by number
    // (nn::apm::PerformanceConfiguration, as switchbrew's PTM services page
    // lists them; sys-clk and hoc-clk put "stock" back by the same table).
    // A game gets 0x00020003 in the hand unasked. From 0x92220007 on they
    // are the ones Nintendo added for games that need more: the GPU at 460.8
    // MHz in the hand (Zelda: Breath of the Wild, Super Mario Odyssey and
    // Mortal Kombat 11 by 2019), then the loading boosts.
    struct Configuration
    {
        uint32_t id, cpuHz, gpuHz, memoryHz;
    };
    inline constexpr Configuration kConfigurations[] = {
        { 0x00010000u, 1020000000u, 384000000u, 1600000000u },
        { 0x00010001u, 1020000000u, 768000000u, 1600000000u },   // docked
        { 0x00010002u, 1224000000u, 691200000u, 1600000000u },
        { 0x00020000u, 1020000000u, 230400000u, 1600000000u },
        { 0x00020001u, 1020000000u, 307200000u, 1600000000u },
        { 0x00020002u, 1224000000u, 230400000u, 1600000000u },
        { 0x00020003u, 1020000000u, 307200000u, 1331200000u },   // in the hand
        { 0x00020004u, 1020000000u, 384000000u, 1331200000u },
        { 0x00020005u, 1020000000u, 307200000u, 1065600000u },
        { 0x00020006u, 1020000000u, 384000000u, 1065600000u },
        { 0x92220007u, 1020000000u, 460800000u, 1600000000u },
        { 0x92220008u, 1020000000u, 460800000u, 1331200000u },
        { 0x92220009u, 1785000000u, 76800000u, 1600000000u },
        { 0x9222000Au, 1785000000u, 76800000u, 1331200000u },
        { 0x9222000Bu, 1020000000u, 76800000u, 1600000000u },
        { 0x9222000Cu, 1020000000u, 76800000u, 1331200000u },
    };

    inline const Configuration* Find(uint32_t id)
    {
        for (const Configuration& c : kConfigurations)
            if (c.id == id) return &c;
        return nullptr;
    }

    // What an earlier run left asked of apm, undone at the next start: the
    // configuration that run asked for is asked once more, then the one in
    // place before it, in that order. A new process's session begins with
    // the system's default as its own while the chip may still run at the
    // ended run's rate: the port's earlier line asked for the same
    // configuration and never gave it back, and 78 of its 146 console starts
    // found the GPU at 460.8 MHz under a session whose configuration read
    // 0x00020003. Whether a request for what a session already holds changes
    // anything is not known, so the first makes the second one a change.
    // False, nothing to undo: no such file, or the chip shows that the
    // system has put its own in place since (a restart, say): in the hand,
    // with no clock tool running, the GPU is at the rate of the
    // configuration before, and the run's is not asked for again. Docked the
    // chip runs at the dock's rate, and under a clock tool (hoc-clk,
    // sys-clk) at whatever the tool holds, the hand's own rate among them:
    // neither shows what the hand's configuration is, and both are asked.
    inline bool UndoApm(const Left& left, bool dockedNow, bool toolNow, uint32_t gpuHzNow, uint32_t ask[2])
    {
        if (!left.apm || !left.asked || !left.before || left.asked == left.before) return false;
        const Configuration* before = Find(left.before);
        if (before && !dockedNow && !toolNow)
        {
            const uint32_t apart = gpuHzNow > before->gpuHz ? gpuHzNow - before->gpuHz : before->gpuHz - gpuHzNow;
            if (apart <= 1000000u) return false;
        }
        ask[0] = left.asked;
        ask[1] = left.before;
        return true;
    }
}
