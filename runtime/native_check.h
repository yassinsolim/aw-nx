#pragma once
// The checked phase of a title routine made natively (runtime/native_lzx.cpp, and the ones that follow):
// the title's own recompiled function and a rewrite of it for the host, and what lets a console say
// whether the rewrite is the same function and whether it is worth having.
//
//   MW2_NATIVE_<NAME>=off        (unset, 0) the title's own function makes every call. It is counted and
//                                timed all the same, so a run says what a call of it costs.
//   MW2_NATIVE_<NAME>=verify     the title's own makes every call; each is then held against the
//                                rewrite's: the rewrite is run on what the call was given and what it
//                                leaves is compared with what the title's own left -- every byte of the
//                                guest memory the routine may write, the registers a caller reads, and the
//                                routine's state. The game goes on with the title's results whatever the
//                                rewrite did. The run says how many calls were held and how many differed.
//   MW2_NATIVE_<NAME>=on         (1) the rewrite makes the calls; one in 1,024 is held against the title's
//                                own as in verify, and at the first difference the rewrite is off for the
//                                rest of the run (MISMATCH, with what differed).
//   MW2_NATIVE_<NAME>_TURN=<frames>  with `on` (alone, it means `on`): the rewrite and the title's own
//                                take turns every so many of the title's frames, each arm timed around
//                                its calls, so one run says what each costs a call and a MB; the report's
//                                seconds say which arm they were.
//
// A line `<tag>:` every ten seconds, and at the end, says the calls, the bytes they made, the time of each
// arm per call and per MB, and what was held and how it came out. Off, a call costs two readings of the
// clock more than the title's own.
//
// Which memory a routine may write is its own to say (Spec::regions): the phase saves it before, lets the
// first of the two run, saves what it left, puts the memory back, lets the second run, and compares. Which
// runs first alternates, so that neither always finds the input in the cache the other warmed.
#include "env.h"
#include "guest_memory.h"
#include "log_line.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
#include <vector>

namespace native_check
{
    enum class Mode : uint8_t { kOff, kVerify, kOn };

    struct Settings
    {
        Mode mode = Mode::kOff;
        uint32_t turnFrames = 0;       // 0: no turn
        uint32_t sampleEvery = 1024;   // with `on`: one call in this many is held against the title's own
    };

    namespace detail
    {
        // Where the lines go: the log, straight (log_line.h); a test replaces it to read them.
        inline std::function<void(const std::string&)>& Sink()
        {
            static std::function<void(const std::string&)> sink;
            return sink;
        }
        inline void Say(const std::string& line)
        {
            if (Sink()) Sink()(line);
            else mw2log::Periodic(line);
        }
    }

    // The words of a switch's value; false for one that is none of them.
    inline Mode ParseMode(const char* text, bool& known)
    {
        known = true;
        const std::string_view value = text ? text : "";
        if (value.empty() || value == "0" || value == "off" || value == "no") return Mode::kOff;
        if (value == "verify") return Mode::kVerify;
        if (value == "1" || value == "on" || value == "yes") return Mode::kOn;
        known = false;
        return Mode::kOff;
    }

    // MW2_NATIVE_<NAME> and its _TURN (`key` is "MW2_NATIVE_LZX"). A turn without a mode means `on`.
    inline Settings FromEnvironment(const char* key)
    {
        Settings settings;
        bool known = true;
        settings.mode = ParseMode(env::Text(key), known);
        if (!known) detail::Say(std::string("native: ") + key + "=" + env::Text(key) + " is none of off, verify, on: off");
        const std::string turn = std::string(key) + "_TURN";
        settings.turnFrames = uint32_t(std::min<uint64_t>(env::Number(turn.c_str(), 0), 1u << 30));
        if (settings.turnFrames && !env::Text(key) && settings.mode == Mode::kOff) settings.mode = Mode::kOn;
        if (settings.turnFrames && settings.mode == Mode::kVerify)
        {
            detail::Say(turn + " does nothing with " + key + "=verify");
            settings.turnFrames = 0;
        }
        return settings;
    }

    // A range of guest memory a routine may write.
    struct Region { uint32_t at = 0, bytes = 0; };
    struct Regions
    {
        static constexpr int kMost = 8;
        static constexpr uint64_t kMostBytes = 4u << 20;     // all that one call is asked to save
        Region region[kMost];
        int count = 0;
        uint64_t total = 0;
        bool valid = true;     // false: not to be checked (too much, or not one range of the host's memory)
        void Add(uint64_t at, uint64_t bytes)
        {
            if (!bytes) return;
            // Inside one 512 MB piece of the guest's space: one range of the host's, with no fold of the
            // Switch 2's second window in it.
            if (count == kMost || at + bytes > 0x1'0000'0000ull || (at >> 29) != ((at + bytes - 1) >> 29) ||
                total + bytes > kMostBytes)
            {
                valid = false;
                return;
            }
            region[count++] = { uint32_t(at), uint32_t(bytes) };
            total += bytes;
        }
    };

    // What the calls of one arm came to.
    struct Arm
    {
        uint64_t calls = 0, nanoseconds = 0, produced = 0;
    };
    struct Tally
    {
        Arm title, native;                              // by which function made the call, timed around it
        uint64_t checked = 0, differed = 0, unchecked = 0;
        uint64_t checkedTitleNs = 0, checkedNativeNs = 0;   // both on the same calls
        uint64_t checkedProduced = 0;
        Tally Since(const Tally& earlier) const
        {
            Tally d;
            d.title = { title.calls - earlier.title.calls, title.nanoseconds - earlier.title.nanoseconds,
                        title.produced - earlier.title.produced };
            d.native = { native.calls - earlier.native.calls, native.nanoseconds - earlier.native.nanoseconds,
                         native.produced - earlier.native.produced };
            d.checked = checked - earlier.checked;
            d.differed = differed - earlier.differed;
            d.unchecked = unchecked - earlier.unchecked;
            d.checkedTitleNs = checkedTitleNs - earlier.checkedTitleNs;
            d.checkedNativeNs = checkedNativeNs - earlier.checkedNativeNs;
            d.checkedProduced = checkedProduced - earlier.checkedProduced;
            return d;
        }
    };

    namespace detail
    {
        inline std::string Text(const char* format, ...) __attribute__((format(printf, 1, 2)));
        inline std::string Text(const char* format, ...)
        {
            va_list arguments;
            va_start(arguments, format);
            va_list again;
            va_copy(again, arguments);
            const int needed = std::vsnprintf(nullptr, 0, format, arguments);
            va_end(arguments);
            std::string text;
            if (needed > 0)
            {
                text.resize(size_t(needed) + 1);
                std::vsnprintf(text.data(), text.size(), format, again);
                text.resize(size_t(needed));
            }
            va_end(again);
            return text;
        }
        inline double Micro(uint64_t nanoseconds, uint64_t calls) { return calls ? double(nanoseconds) / 1e3 / double(calls) : 0.0; }
        inline double PerMB(uint64_t nanoseconds, uint64_t bytes) { return bytes ? double(nanoseconds) / 1e6 / (double(bytes) / 1048576.0) : 0.0; }

        inline uint64_t NowNanoseconds()
        {
            return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now().time_since_epoch()).count());
        }

        // The reports of the routines at the end of a run, in the order they were made.
        inline std::mutex& RegistryLock() { static std::mutex lock; return lock; }
        inline std::vector<std::pair<const void*, std::function<void()>>>& Registry()
        {
            static std::vector<std::pair<const void*, std::function<void()>>> all;
            return all;
        }

        // Inside a held call's first function: hooked routines it calls run as the title's own, uncounted.
        inline thread_local int g_inside = 0;
    }

    // The end of the run, from main.cpp's ReportAll beside the other reports: every routine's totals.
    inline void ReportAll()
    {
        std::vector<std::function<void()>> all;
        {
            std::lock_guard held(detail::RegistryLock());
            for (const auto& entry : detail::Registry()) all.push_back(entry.second);
        }
        for (const auto& report : all) report();
    }

    // The line for a stretch of `seconds`: what was done and how it was timed.
    inline std::string Describe(const char* tag, const char* heading, double seconds, const Tally& t, Mode mode)
    {
        using detail::Text;
        const uint64_t calls = t.title.calls + t.native.calls;
        std::string line = Text("%s: %s%.1f s: %llu calls, %.1f MB made", tag, heading, seconds, (unsigned long long)calls,
                                double(t.title.produced + t.native.produced) / 1048576.0);
        if (t.title.calls)
            line += Text("; the title's own: %llu calls, %.1f us a call, %.2f ms a MB", (unsigned long long)t.title.calls,
                         detail::Micro(t.title.nanoseconds, t.title.calls), detail::PerMB(t.title.nanoseconds, t.title.produced));
        if (t.native.calls)
            line += Text("; native: %llu calls, %.1f us a call, %.2f ms a MB", (unsigned long long)t.native.calls,
                         detail::Micro(t.native.nanoseconds, t.native.calls), detail::PerMB(t.native.nanoseconds, t.native.produced));
        if (t.title.calls && t.native.calls && t.native.nanoseconds && t.title.produced && t.native.produced)
            line += Text(" (%.2fx the title's own to the MB)",
                         detail::PerMB(t.title.nanoseconds, t.title.produced) / detail::PerMB(t.native.nanoseconds, t.native.produced));
        if (t.checked || mode == Mode::kVerify)
        {
            line += Text("; held against each other: %llu calls, %llu differed", (unsigned long long)t.checked,
                         (unsigned long long)t.differed);
            if (t.checkedTitleNs && t.checkedNativeNs)
                line += Text("; on those calls the title's own took %.1f us and native %.1f us a call (%.2fx)",
                             detail::Micro(t.checkedTitleNs, t.checked), detail::Micro(t.checkedNativeNs, t.checked),
                             double(t.checkedTitleNs) / double(t.checkedNativeNs));
        }
        if (t.unchecked)
            line += Text("; %llu calls could not be held (more memory than is saved)", (unsigned long long)t.unchecked);
        return line;
    }

    template <class Ctx>
    class Routine
    {
    public:
        using Function = void (*)(Ctx&, uint8_t*);

        struct Spec
        {
            const char* tag = "";            // the log's lines begin with it: "lzx"
            const char* what = "";           // "the fastfile stream decoder, sub_82152CC8"
            const char* key = "";            // "MW2_NATIVE_LZX", for the lines that name the switch
            Function original = nullptr;     // the title's own
            Function native = nullptr;       // the rewrite
            // The guest memory a call may write, from what it is given.
            Regions (*regions)(const Ctx&, uint8_t* base) = nullptr;
            // Whether the registers a caller reads are the same after the two.
            bool (*same)(const Ctx& original, const Ctx& native) = nullptr;
            // What a call asks for, read before it (a count of bytes), and what it made, from that and what
            // it left: the work the times are per MB of. Both null for none.
            uint64_t (*asked)(const Ctx&) = nullptr;
            uint64_t (*produced)(uint64_t asked, const Ctx& out) = nullptr;
            // The registers a caller gave, for the line that says what differed.
            std::string (*inputs)(const Ctx&) = nullptr;
            // The title's frames, which a turn counts in; and where an arm's change is told.
            uint64_t (*frames)() = nullptr;
            void (*arm)(bool native) = nullptr;
        };

        Routine(const Spec& spec, const Settings& settings) : spec_(spec), settings_(settings)
        {
            started_ = detail::NowNanoseconds();
            lastLine_ = started_;
            next_.store(started_ + kIntervalNanoseconds, std::memory_order_relaxed);
            detail::Say(Begin());
            std::lock_guard held(detail::RegistryLock());
            detail::Registry().push_back({ this, [this] { Finish(); } });
        }
        ~Routine()
        {
            std::lock_guard held(detail::RegistryLock());
            auto& all = detail::Registry();
            for (auto it = all.begin(); it != all.end(); ++it)
                if (it->first == this)
                {
                    all.erase(it);
                    break;
                }
        }

        // One call of the title's function.
        void Run(Ctx& ctx, uint8_t* base)
        {
            if (detail::g_inside)
            {
                spec_.original(ctx, base);
                return;
            }
            const uint64_t call = calls_.fetch_add(1, std::memory_order_relaxed);
            if (settings_.mode == Mode::kVerify && !disabled_.load(std::memory_order_relaxed))
                Checked(ctx, base, call);
            else if (settings_.mode == Mode::kOn && !disabled_.load(std::memory_order_relaxed) && NativeArm())
            {
                if (settings_.sampleEvery && call % settings_.sampleEvery == 0) Checked(ctx, base, call);
                else Timed(ctx, base, true);
            }
            else
                Timed(ctx, base, false);
            Tick();
        }

        Tally Read() const
        {
            Tally t;
            t.title = { c_[kTitleCalls].load(), c_[kTitleNs].load(), c_[kTitleOut].load() };
            t.native = { c_[kNativeCalls].load(), c_[kNativeNs].load(), c_[kNativeOut].load() };
            t.checked = c_[kChecked].load();
            t.differed = c_[kDiffered].load();
            t.unchecked = c_[kUnchecked].load();
            t.checkedTitleNs = c_[kCheckedTitleNs].load();
            t.checkedNativeNs = c_[kCheckedNativeNs].load();
            t.checkedProduced = c_[kCheckedOut].load();
            return t;
        }
        bool Disabled() const { return disabled_.load(); }
        // The line for what was done since the last, now (the end of a run's, and a test's).
        void Interval() { Tick(true); }
        void Finish()
        {
            Tick(true);
            const Tally total = Read();
            if (!total.title.calls && !total.native.calls && !total.checked) return;
            detail::Say(Describe(spec_.tag, "the run: ", double(detail::NowNanoseconds() - started_) / 1e9, total, settings_.mode));
            if (settings_.mode == Mode::kVerify || total.checked)
                detail::Say(detail::Text("%s: %llu calls held against the title's own, %llu differed%s", spec_.tag,
                                              (unsigned long long)total.checked, (unsigned long long)total.differed,
                                              disabled_.load() ? "; the native one was switched off at the first difference" : ""));
        }

    private:
        enum Field { kTitleCalls, kTitleNs, kTitleOut, kNativeCalls, kNativeNs, kNativeOut, kChecked, kDiffered,
                     kUnchecked, kCheckedTitleNs, kCheckedNativeNs, kCheckedOut, kFields };
        static constexpr uint64_t kIntervalNanoseconds = 10ull * 1000 * 1000 * 1000;

        std::string Begin() const
        {
            using detail::Text;
            const std::string turn = settings_.turnFrames
                ? Text("; %s_TURN=%u: the native one and the title's own take turns every %u of the title's frames", spec_.key,
                       settings_.turnFrames, settings_.turnFrames)
                : std::string();
            switch (settings_.mode)
            {
                case Mode::kVerify:
                    return Text("%s: %s=verify: the title's own makes every call of %s, and each is then held against what the "
                                "native one leaves: every byte it may write, the registers a caller reads, the routine's state",
                                spec_.tag, spec_.key, spec_.what);
                case Mode::kOn:
                    return Text("%s: %s=on: the native one makes the calls of %s, one in %u held against the title's own, and is "
                                "switched off at the first difference%s", spec_.tag, spec_.key, spec_.what, settings_.sampleEvery,
                                turn.c_str());
                default:
                    return Text("%s: %s: the title's own, counted and timed (%s=verify holds the native one against it, =on makes "
                                "the calls)", spec_.tag, spec_.what, spec_.key);
            }
        }

        // Whether this call is the native one's: always, but in a turn's other half.
        bool NativeArm()
        {
            if (!settings_.turnFrames) return true;
            const uint64_t frames = spec_.frames ? spec_.frames() : 0;
            const bool native = (frames / settings_.turnFrames) % 2 == 0;
            if (armKnown_.exchange(true) && native == arm_.load()) return native;
            arm_.store(native);
            if (spec_.arm) spec_.arm(native);
            detail::Say(detail::Text("%s: the %s makes the calls", spec_.tag, native ? "native one" : "title's own"));
            return native;
        }

        void Add(Field calls, Field nanoseconds, Field produced, uint64_t took, uint64_t made)
        {
            c_[calls].fetch_add(1, std::memory_order_relaxed);
            c_[nanoseconds].fetch_add(took, std::memory_order_relaxed);
            c_[produced].fetch_add(made, std::memory_order_relaxed);
        }

        void Timed(Ctx& ctx, uint8_t* base, bool native)
        {
            const uint64_t asked = spec_.asked ? spec_.asked(ctx) : 0;
            const uint64_t began = detail::NowNanoseconds();
            (native ? spec_.native : spec_.original)(ctx, base);
            const uint64_t took = detail::NowNanoseconds() - began;
            const uint64_t made = spec_.produced ? spec_.produced(asked, ctx) : 0;
            if (native) Add(kNativeCalls, kNativeNs, kNativeOut, took, made);
            else Add(kTitleCalls, kTitleNs, kTitleOut, took, made);
        }

        static uint8_t* Host(uint8_t* base, uint32_t at) { return base + guest::Fold(at); }

        // Both buffers are sized before anything runs: a call that cannot be held is a call of the title's own,
        // and one that has run cannot be left half held for want of memory.
        static bool Size(const Regions& rg, std::vector<uint8_t>& before, std::vector<uint8_t>& first)
        {
            try
            {
                before.resize(size_t(rg.total));
                first.resize(size_t(rg.total));
            }
            catch (const std::bad_alloc&)
            {
                return false;
            }
            return true;
        }
        static void Save(uint8_t* base, const Regions& rg, std::vector<uint8_t>& into)
        {
            size_t at = 0;
            for (int i = 0; i < rg.count; i++)
            {
                std::memcpy(into.data() + at, Host(base, rg.region[i].at), rg.region[i].bytes);
                at += rg.region[i].bytes;
            }
        }
        static void Restore(uint8_t* base, const Regions& rg, const std::vector<uint8_t>& from)
        {
            size_t at = 0;
            for (int i = 0; i < rg.count; i++)
            {
                std::memcpy(Host(base, rg.region[i].at), from.data() + at, rg.region[i].bytes);
                at += rg.region[i].bytes;
            }
        }

        // The call made by both, one after the other, each timed, and compared.
        void Checked(Ctx& ctx, uint8_t* base, uint64_t call)
        {
            const Regions rg = spec_.regions ? spec_.regions(ctx, base) : Regions{};
            // The buffers are a thread's own and never freed: a thread of the title lives as long as the process,
            // and a destructor to run at a thread's end is one more thing Horizon's runtime has to get right.
            struct Scratch { std::vector<uint8_t> before, first; };
            static thread_local Scratch* scratch = nullptr;
            if (!scratch) scratch = new (std::nothrow) Scratch;
            if (!rg.valid || !scratch || !Size(rg, scratch->before, scratch->first))
            {
                c_[kUnchecked].fetch_add(1, std::memory_order_relaxed);
                Timed(ctx, base, false);
                return;
            }
            std::vector<uint8_t>& before = scratch->before;
            std::vector<uint8_t>& first = scratch->first;
            Save(base, rg, before);
            const Ctx input = ctx;
            const uint64_t asked = spec_.asked ? spec_.asked(input) : 0;
            const bool nativeFirst = (call & 1) != 0;
            Ctx firstCtx = ctx;
            uint64_t firstNs, secondNs;
            detail::g_inside++;
            {
                const uint64_t t0 = detail::NowNanoseconds();
                (nativeFirst ? spec_.native : spec_.original)(ctx, base);
                const uint64_t t1 = detail::NowNanoseconds();
                firstCtx = ctx;
                Save(base, rg, first);
                Restore(base, rg, before);
                ctx = input;
                const uint64_t t2 = detail::NowNanoseconds();
                (nativeFirst ? spec_.original : spec_.native)(ctx, base);
                const uint64_t t3 = detail::NowNanoseconds();
                firstNs = t1 - t0;
                secondNs = t3 - t2;
            }
            detail::g_inside--;
            // The guest holds the second's results and ctx its registers.
            const Ctx& originalCtx = nativeFirst ? ctx : firstCtx;
            const Ctx& nativeCtx = nativeFirst ? firstCtx : ctx;
            const std::string why = Differences(base, rg, first, nativeFirst, originalCtx, nativeCtx, input);
            // The game goes on with the title's own results.
            if (!nativeFirst)
            {
                Restore(base, rg, first);
                ctx = firstCtx;
            }
            const uint64_t titleNs = nativeFirst ? secondNs : firstNs, nativeNs = nativeFirst ? firstNs : secondNs;
            const uint64_t made = spec_.produced ? spec_.produced(asked, ctx) : 0;
            Add(kTitleCalls, kTitleNs, kTitleOut, titleNs, made);
            c_[kChecked].fetch_add(1, std::memory_order_relaxed);
            c_[kCheckedTitleNs].fetch_add(titleNs, std::memory_order_relaxed);
            c_[kCheckedNativeNs].fetch_add(nativeNs, std::memory_order_relaxed);
            c_[kCheckedOut].fetch_add(made, std::memory_order_relaxed);
            if (why.empty()) return;
            const uint64_t differed = c_[kDiffered].fetch_add(1, std::memory_order_relaxed) + 1;
            if (differed <= kMostSaid) detail::Say(spec_.tag + std::string(": MISMATCH ") + why);
            if (settings_.mode == Mode::kOn && !disabled_.exchange(true))
            {
                if (spec_.arm) spec_.arm(false);
                detail::Say(std::string(spec_.tag) + ": the native one is off for the rest of the run");
            }
        }

        // Empty when the two left the same; else what differed.
        std::string Differences(uint8_t* base, const Regions& rg, const std::vector<uint8_t>& first, bool nativeFirst,
                                const Ctx& originalCtx, const Ctx& nativeCtx, const Ctx& input) const
        {
            using detail::Text;
            const std::string given = spec_.inputs ? spec_.inputs(input) : std::string();
            size_t at = 0;
            for (int i = 0; i < rg.count; i++)
            {
                const uint8_t* now = Host(base, rg.region[i].at);
                const uint8_t* was = first.data() + at;
                if (std::memcmp(now, was, rg.region[i].bytes) != 0)
                {
                    uint32_t j = 0;
                    while (now[j] == was[j]) j++;
                    const uint8_t title = nativeFirst ? now[j] : was[j], native = nativeFirst ? was[j] : now[j];
                    return Text("in region %d of %d (%u bytes at %08X), %u bytes in, at %08X: the title's own %02X, native %02X; %s",
                                i + 1, rg.count, rg.region[i].bytes, rg.region[i].at, j, rg.region[i].at + j, title, native,
                                given.c_str());
                }
                at += rg.region[i].bytes;
            }
            if (spec_.same && !spec_.same(originalCtx, nativeCtx))
                return Text("in the registers a caller reads; %s", given.c_str());
            return {};
        }

        // The line every ten seconds: by whichever call finds it due.
        void Tick(bool force = false)
        {
            const uint64_t now = detail::NowNanoseconds();
            uint64_t due = next_.load(std::memory_order_relaxed);
            if (!force && now < due) return;
            if (!force && !next_.compare_exchange_strong(due, now + kIntervalNanoseconds)) return;
            std::string line;
            {
                std::lock_guard held(lineLock_);
                const Tally total = Read();
                const Tally delta = total.Since(lastTally_);
                if (delta.title.calls || delta.native.calls || delta.checked)
                    line = Describe(spec_.tag, force ? "the last " : "", double(now - lastLine_) / 1e9, delta, settings_.mode);
                lastTally_ = total;
                lastLine_ = now;
            }
            if (!line.empty()) detail::Say(line);
        }

        static constexpr uint64_t kMostSaid = 8;
        Spec spec_;
        Settings settings_;
        std::atomic<uint64_t> calls_{ 0 };
        std::atomic<uint64_t> c_[kFields] = {};
        std::atomic<bool> disabled_{ false };
        std::atomic<bool> armKnown_{ false }, arm_{ true };
        std::atomic<uint64_t> next_{ 0 };
        std::mutex lineLock_;
        Tally lastTally_;
        uint64_t started_ = 0, lastLine_ = 0;
    };
}
