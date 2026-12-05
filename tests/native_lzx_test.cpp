// The checked phase of a title routine made natively (runtime/native_check.h) and the fastfile stream decoder
// written for the host with it (runtime/native_lzx.h, runtime/native_lzx.cpp): the rules alone, on a PC.
//
//   * native_check, on a toy routine whose native twin can be made wrong in a byte or in a register: off, the
//     title's own only, counted; verify holds every call and the game goes on with the title's results
//     whatever the native one did; on holds one call in N and is off for the rest of the run at the first
//     difference; a turn gives each arm its frames; a call that cannot be held runs as the title's own; the
//     switch's words; the lines the log gets; the report of a run's end; four threads at once.
//   * The decoder, on streams made here: a random complete prefix code for the main and length alphabets
//     (some codes longer than the fast table's index, so the tree is walked), an encoder for literals and
//     matches by slot (repeated offsets, verbatim bits, the aligned code), the input as the title reads it
//     (little-endian 16-bit words, the first bit the top bit of the first). The decoder must give back
//     what the encoder was given, in one call and in calls of any size, leave the state as a following
//     call needs it, answer -1 when the input ran out, and decline what it cannot do the title's way.
//   * What a call may write (Contract::WrittenBy) covers every byte the native decoder changes.
//   * Where the recompiled tree is (MW2_LZX_ORACLE, the root CMakeLists cuts the function from its shard),
//     the title's own function against the native one on thousands of random states: random complete codes,
//     random input, random registers, hostile tables, and the whole guest memory compared after.
#include "native_check.h"
#include "native_lzx.h"

#if defined(MW2_LZX_ORACLE)
#include <cstdint>
#if !defined(__clang__)
// The generated code is written for clang: its two rotate builtins and __builtin_assume, which g++ lacks.
static inline uint32_t Mw2Rotl32(uint32_t v, uint32_t n) { n &= 31; return n ? (v << n) | (v >> (32 - n)) : v; }
static inline uint64_t Mw2Rotl64(uint64_t v, uint64_t n) { n &= 63; return n ? (v << n) | (v >> (64 - n)) : v; }
#define __builtin_rotateleft32(v, n) Mw2Rotl32(v, n)
#define __builtin_rotateleft64(v, n) Mw2Rotl64(v, n)
#define __builtin_assume(x) ((void)0)
#endif
#include <ppc_context.h>
#if defined(__linux__)
#include <sys/mman.h>
#endif
#include "native_lzx_oracle.inc"
#endif

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::printf("FAILED: %s\n", what.c_str());
    }

    // The lines the log would get.
    std::mutex g_linesLock;
    std::vector<std::string> g_lines;
    void Hear(const std::string& line)
    {
        std::lock_guard held(g_linesLock);
        g_lines.push_back(line);
    }
    bool Heard(const std::string& part)
    {
        std::lock_guard held(g_linesLock);
        for (const std::string& line : g_lines)
            if (line.find(part) != std::string::npos) return true;
        return false;
    }
    void Forget()
    {
        std::lock_guard held(g_linesLock);
        g_lines.clear();
    }

    // Guest memory: aligned as the generated code assumes.
    struct Arena
    {
        std::vector<uint8_t> raw;
        uint8_t* base;
        explicit Arena(size_t bytes)
            : raw(bytes + 64), base(reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(raw.data()) + 63) & ~uintptr_t(63)))
        {
        }
    };

    void Put16(uint8_t* base, uint32_t at, int16_t v)
    {
        const uint16_t u = __builtin_bswap16(uint16_t(v));
        std::memcpy(base + at, &u, 2);
    }
    void Put32(uint8_t* base, uint32_t at, uint32_t v)
    {
        v = __builtin_bswap32(v);
        std::memcpy(base + at, &v, 4);
    }
    uint32_t Get32(const uint8_t* base, uint32_t at)
    {
        uint32_t v;
        std::memcpy(&v, base + at, 4);
        return __builtin_bswap32(v);
    }

    // ---- native_check on a toy routine ---------------------------------------------------------------------

    struct ToyCtx
    {
        uint64_t r3 = 0, r4 = 0, r5 = 0;
        uint64_t keep = 0xC0FFEE;
    };
    enum class Flaw { kNone, kByte, kResult };
    Flaw g_flaw = Flaw::kNone;
    uint64_t g_frames = 0;
    std::vector<bool> g_arms;

    // The title's routine: out = in * 3 + 1 for the r5 bytes at r4, written 0x1000 on; r3 is their sum.
    void ToyOriginal(ToyCtx& c, uint8_t* base)
    {
        uint64_t sum = 0;
        for (uint64_t i = 0; i < c.r5; i++)
        {
            const uint8_t v = uint8_t(base[c.r4 + i] * 3 + 1);
            base[c.r4 + 0x1000 + i] = v;
            sum += v;
        }
        c.r3 = sum;
        c.r5 = 0;   // clobbered: a caller does not read it
    }
    void ToyNative(ToyCtx& c, uint8_t* base)
    {
        const uint64_t count = c.r5;
        uint64_t sum = 0;
        for (uint64_t i = 0; i < count; i++)
        {
            const uint8_t v = uint8_t(base[c.r4 + i] * 3 + 1);
            base[c.r4 + 0x1000 + i] = v;
            sum += v;
        }
        if (g_flaw == Flaw::kByte && count > 2) base[c.r4 + 0x1001] ^= 0x10;
        if (g_flaw == Flaw::kResult) sum += 1;
        c.r3 = sum;
    }
    native_check::Regions ToyRegions(const ToyCtx& c, uint8_t*)
    {
        native_check::Regions rg;
        if (c.r5 > 1000) rg.valid = false;   // more than is held
        else rg.Add(c.r4 + 0x1000, c.r5);
        return rg;
    }
    bool ToySame(const ToyCtx& a, const ToyCtx& b) { return a.r3 == b.r3 && a.keep == b.keep; }
    uint64_t ToyAsked(const ToyCtx& c) { return c.r5; }
    uint64_t ToyMade(uint64_t asked, const ToyCtx&) { return asked; }
    std::string ToyGiven(const ToyCtx& c) { return "count " + std::to_string(c.r5); }
    uint64_t Frames() { return g_frames; }
    void Arm(bool native) { g_arms.push_back(native); }

    using ToyRoutine = native_check::Routine<ToyCtx>;
    ToyRoutine::Spec ToySpec()
    {
        ToyRoutine::Spec s;
        s.tag = "toy";
        s.what = "a toy routine";
        s.key = "MW2_NATIVE_TOY";
        s.original = &ToyOriginal;
        s.native = &ToyNative;
        s.regions = &ToyRegions;
        s.same = &ToySame;
        s.asked = &ToyAsked;
        s.produced = &ToyMade;
        s.inputs = &ToyGiven;
        s.frames = &Frames;
        s.arm = &Arm;
        return s;
    }
    native_check::Settings Set(native_check::Mode mode, uint32_t turn = 0, uint32_t every = 1024) { return { mode, turn, every }; }

    // `calls` calls through the routine on one memory and the title's own alone on another: whether they
    // agree in the results and in every byte of the memory after each.
    bool Drive(ToyRoutine& routine, int calls, int first = 0)
    {
        Arena a(0x4000), b(0x4000);
        for (size_t i = 0; i < 0x4000; i++) a.base[i] = b.base[i] = uint8_t(i * 7 + 3);
        bool same = true;
        for (int i = first; i < first + calls; i++)
        {
            ToyCtx ca;
            ca.r4 = 0x100 + uint64_t(i % 16) * 0x40;
            ca.r5 = uint64_t((i * 5) % 40) + (i % 7 == 0 ? 3 : 0);
            ToyCtx cb = ca;
            routine.Run(ca, a.base);
            ToyOriginal(cb, b.base);
            if (ca.r3 != cb.r3 || std::memcmp(a.base, b.base, 0x4000) != 0) same = false;
        }
        return same;
    }

    void ToyOff()
    {
        g_flaw = Flaw::kNone;
        ToyRoutine routine(ToySpec(), Set(native_check::Mode::kOff));
        Check(Drive(routine, 100), "off: the title's own makes the calls, so the results are the title's");
        const native_check::Tally t = routine.Read();
        Check(t.title.calls == 100 && t.native.calls == 0 && t.checked == 0, "off: 100 calls of the title's own, none held");
        Check(t.title.produced > 0, "off: the bytes made are counted");
    }

    void ToyVerify()
    {
        Forget();
        g_flaw = Flaw::kNone;
        {
            ToyRoutine routine(ToySpec(), Set(native_check::Mode::kVerify));
            Check(Drive(routine, 200), "verify: results as the title's");
            const native_check::Tally t = routine.Read();
            Check(t.checked == 200 && t.differed == 0 && t.native.calls == 0, "verify of a native that is right: 200 held, 0 differed");
            const std::string line = native_check::Describe("toy", "the run: ", 1.0, t, native_check::Mode::kVerify);
            Check(line.find("200 calls, 0 differed") != std::string::npos, "the line says '200 calls, 0 differed': " + line);
            Check(line.find("us a call") != std::string::npos && line.find("ms a MB") != std::string::npos, "and the time of a call and of a MB");
            Check(Heard("toy: MW2_NATIVE_TOY=verify: the title's own makes every call"), "the start line says what runs");
            Check(!Heard("MISMATCH"), "and nothing differed");
        }
        g_flaw = Flaw::kByte;
        {
            ToyRoutine routine(ToySpec(), Set(native_check::Mode::kVerify));
            Check(Drive(routine, 200), "verify of a native with a wrong byte: the game still has the title's own results");
            const native_check::Tally t = routine.Read();
            Check(t.checked == 200 && t.differed > 0 && t.differed < 200, "the calls it was wrong in are counted");
            Check(Heard("toy: MISMATCH in region 1 of 1") && Heard("1 bytes in"), "the first says where: " + (g_lines.empty() ? std::string() : g_lines.back()));
            Check(!routine.Disabled(), "verify does not switch the native one off: it is not making the calls");
        }
        g_flaw = Flaw::kResult;
        Forget();
        {
            ToyRoutine routine(ToySpec(), Set(native_check::Mode::kVerify));
            Check(Drive(routine, 50), "verify of a native with a wrong register: the game has the title's");
            Check(routine.Read().differed == 50 && Heard("in the registers a caller reads"), "every call differed in the register, and the line says so");
        }
        g_flaw = Flaw::kNone;
        {
            ToyRoutine routine(ToySpec(), Set(native_check::Mode::kVerify));
            ToyCtx c;
            Arena a(0x4000);
            c.r4 = 0x100;
            c.r5 = 1200;
            routine.Run(c, a.base);
            const native_check::Tally t = routine.Read();
            Check(t.unchecked == 1 && t.checked == 0 && t.title.calls == 1, "a call that writes more than is held is the title's own, counted as such");
        }
    }

    void ToyOn()
    {
        g_flaw = Flaw::kNone;
        {
            ToyRoutine routine(ToySpec(), Set(native_check::Mode::kOn, 0, 8));
            Check(Drive(routine, 100), "on, native right: the results are the title's");
            const native_check::Tally t = routine.Read();
            Check(t.checked == 13 && t.native.calls == 87 && t.title.calls == 13 && t.differed == 0 && !routine.Disabled(),
                  "one call in 8 held (13 of 100), the other 87 native");
        }
        g_flaw = Flaw::kByte;
        Forget();
        {
            ToyRoutine routine(ToySpec(), Set(native_check::Mode::kOn, 0, 8));
            Drive(routine, 100);
            const native_check::Tally t = routine.Read();
            Check(routine.Disabled() && t.differed == 1, "on, native wrong: the first held call catches it and it is off");
            Check(t.native.calls == 0 && t.title.calls == 100, "and every call of the run is the title's own (the first held call was the first)");
            Check(Heard("toy: the native one is off for the rest of the run"), "the line says so");
        }
        g_flaw = Flaw::kNone;
    }

    void ToyTurn()
    {
        g_flaw = Flaw::kNone;
        g_arms.clear();
        ToyRoutine routine(ToySpec(), Set(native_check::Mode::kOn, 10, 0));
        for (g_frames = 0; g_frames < 40; g_frames++) Drive(routine, 1, int(g_frames));
        const native_check::Tally t = routine.Read();
        Check(t.native.calls == 20 && t.title.calls == 20, "a turn of 10 frames: 20 calls of each in 40 frames");
        Check(g_arms == std::vector<bool>({ true, false, true, false }), "each change of arm is told");
        Check(Heard("toy: the title's own makes the calls") && Heard("toy: the native one makes the calls"), "and logged");
        g_frames = 0;
    }

    void SetEnvironment(const char* name, const char* value)
    {
#if defined(_WIN32)
        _putenv_s(name, value ? value : "");
#else
        if (value) setenv(name, value, 1);
        else unsetenv(name);
#endif
    }

    void ToyEnvironment()
    {
        using native_check::Mode;
        auto read = [](const char* mode, const char* turn) {
            SetEnvironment("MW2_NATIVE_TOY", mode);
            SetEnvironment("MW2_NATIVE_TOY_TURN", turn);
            return native_check::FromEnvironment("MW2_NATIVE_TOY");
        };
        Check(read(nullptr, nullptr).mode == Mode::kOff, "unset: off");
        Check(read("verify", nullptr).mode == Mode::kVerify, "verify");
        Check(read("on", nullptr).mode == Mode::kOn && read("1", nullptr).mode == Mode::kOn, "on, and 1");
        Check(read("0", nullptr).mode == Mode::kOff && read("off", nullptr).mode == Mode::kOff, "0 and off");
        Check(read(nullptr, "5").mode == Mode::kOn && read(nullptr, "5").turnFrames == 5, "a turn alone means on, with its frames");
        Check(read("off", "5").mode == Mode::kOff && read("0", "5").mode == Mode::kOff, "a turn does not override an off that was said");
        Forget();
        const native_check::Settings both = read("verify", "5");
        Check(both.mode == Mode::kVerify && both.turnFrames == 0 && Heard("does nothing with MW2_NATIVE_TOY=verify"), "a turn with verify is dropped, and said");
        Forget();
        Check(read("banana", nullptr).mode == Mode::kOff && Heard("is none of off, verify, on"), "a word that is none of them is off, and said");
        SetEnvironment("MW2_NATIVE_TOY", nullptr);
        SetEnvironment("MW2_NATIVE_TOY_TURN", nullptr);
    }

    void ToyReports()
    {
        g_flaw = Flaw::kNone;
        Forget();
        {
            ToyRoutine routine(ToySpec(), Set(native_check::Mode::kVerify));
            Drive(routine, 5);
            routine.Interval();
            Check(Heard("toy: the last ") && Heard("5 calls, "), "a line for the stretch, with its calls");
            Forget();
            native_check::ReportAll();
            Check(Heard("toy: the run: ") && Heard("toy: 5 calls held against the title's own, 0 differed"), "the end of a run reports every routine's totals");
        }
        Forget();
        native_check::ReportAll();
        Check(!Heard("toy:"), "a routine that is gone reports nothing");
    }

    void ToyThreads()
    {
        g_flaw = Flaw::kNone;
        ToyRoutine routine(ToySpec(), Set(native_check::Mode::kVerify));
        std::vector<std::thread> threads;
        std::atomic<int> disagreed{ 0 };
        for (int t = 0; t < 4; t++)
            threads.emplace_back([&] {
                if (!Drive(routine, 500)) disagreed++;
            });
        for (std::thread& thread : threads) thread.join();
        const native_check::Tally t = routine.Read();
        Check(disagreed == 0 && t.title.calls == 2000 && t.checked == 2000 && t.differed == 0, "four threads: 2,000 calls held, 0 differed");
    }

    // ---- the decoder -----------------------------------------------------------------------------------------

    constexpr uint32_t kState = 0x1000, kWindow = 0x10000, kWindowSize = 0x10000, kInput = 0x30000;
    constexpr size_t kArenaBytes = 0x40000;
    constexpr int kSlots = 11;
    constexpr int kMainSymbols = 256 + 8 * kSlots;
    constexpr int kLengthSymbols = 249;
    constexpr uint8_t kExtra[kSlots] = { 0, 0, 0, 0, 1, 2, 3, 5, 8, 12, 14 };
    constexpr uint32_t kBase[kSlots] = { 0, 0, 0, 3, 4, 6, 10, 18, 50, 306, 4402 };

    struct Code
    {
        std::vector<int> length;
        std::vector<uint32_t> bits;
    };

    // A complete prefix code of `symbols` symbols no longer than `most`: the leaves of a binary tree grown by
    // splitting a random leaf, the lengths dealt to the symbols at random, the codes canonical.
    Code RandomCode(std::mt19937& rng, int symbols, int most)
    {
        std::vector<int> depth{ 1, 1 };
        while (int(depth.size()) < symbols)
        {
            const size_t i = rng() % depth.size();
            if (depth[i] >= most) continue;
            depth[i]++;
            depth.push_back(depth[i]);
        }
        std::shuffle(depth.begin(), depth.end(), rng);
        Code code;
        code.length = depth;
        code.bits.assign(size_t(symbols), 0);
        uint32_t next = 0;
        for (int len = 1; len <= most; len++)
        {
            for (int s = 0; s < symbols; s++)
                if (code.length[size_t(s)] == len) code.bits[size_t(s)] = next++;
            next <<= 1;
        }
        return code;
    }

    // The lookup structures the decoder reads for a code: halfwords by the top `fastBits` bits (a symbol, or a
    // tree node as its negative), the tree's nodes in pairs of halfwords entered at 2 * node + bit, and the
    // code lengths in bytes.
    void Install(uint8_t* base, const Code& code, int fastBits, uint32_t fastAt, uint32_t treeAt, uint32_t treeBytes, uint32_t lengthAt)
    {
        constexpr int16_t kUnset = INT16_MIN;
        std::vector<int16_t> fast(size_t(1) << fastBits, kUnset), tree(treeBytes / 2, kUnset);
        int nodes = 0;
        for (size_t s = 0; s < code.length.size(); s++)
        {
            const int len = code.length[s];
            const uint32_t bits = code.bits[s];
            base[kState + lengthAt + s] = uint8_t(len);
            if (len <= fastBits)
            {
                const uint32_t first = bits << (fastBits - len), count = 1u << (fastBits - len);
                for (uint32_t i = 0; i < count; i++) fast[first + i] = int16_t(s);
                continue;
            }
            const uint32_t prefix = bits >> (len - fastBits);
            if (fast[prefix] == kUnset) fast[prefix] = int16_t(-(++nodes));
            int node = -fast[prefix];
            for (int j = fastBits; j < len; j++)
            {
                const int bit = int((bits >> (len - 1 - j)) & 1);
                int16_t& entry = tree[size_t(2 * node + bit)];
                if (j == len - 1) entry = int16_t(s);
                else
                {
                    if (entry == kUnset) entry = int16_t(-(++nodes));
                    node = -entry;
                }
            }
        }
        for (size_t i = 0; i < fast.size(); i++) Put16(base, kState + fastAt + uint32_t(2 * i), fast[i]);
        for (int i = 0; i < 2 * (nodes + 1); i++) Put16(base, kState + treeAt + uint32_t(2 * i), tree[size_t(i)] == kUnset ? 0 : tree[size_t(i)]);
    }

    void InstallCodes(uint8_t* base, const Code& main, const Code& length)
    {
        Install(base, main, 10, 24, 3644, 9020 - 3644, 2584);
        Install(base, length, 8, 2072, 9020, 11012 - 9020, 3256);
    }

    struct Stream
    {
        Code main, length;
        std::vector<uint8_t> input, window;
        std::vector<int> bits;   // the stream a bit at a time, until packed into input
        uint32_t pos = 0;
        uint32_t start[3] = { 1, 2, 3 }, repeated[3] = { 1, 2, 3 };

        void Put(uint32_t value, int count)
        {
            for (int i = count - 1; i >= 0; i--) bits.push_back(int((value >> i) & 1));
        }
        void Literal(uint8_t b)
        {
            Put(main.bits[b], main.length[b]);
            window[pos++] = b;
        }
        // `bytes` of a match (2 to 258) at a slot with the verbatim and aligned values that make the offset.
        void Match(int bytes, int slot, uint32_t verbatim, uint32_t aligned)
        {
            const int len = bytes - 2, header = len < 7 ? len : 7;
            const size_t symbol = size_t(256 + 8 * slot + header);
            Put(main.bits[symbol], main.length[symbol]);
            if (header == 7) Put(length.bits[size_t(len - 7)], length.length[size_t(len - 7)]);
            uint32_t offset;
            if (slot > 2)
            {
                const int extra = kExtra[slot];
                if (extra >= 3)
                {
                    if (extra > 3) Put(verbatim, extra - 3);
                    Put(aligned, 3);
                    offset = kBase[slot] + (verbatim << 3) + aligned;
                }
                else
                {
                    if (extra) Put(verbatim, extra);
                    offset = kBase[slot] + verbatim;
                }
                repeated[2] = repeated[1];
                repeated[1] = repeated[0];
                repeated[0] = offset;
            }
            else
            {
                offset = repeated[slot];
                repeated[slot] = repeated[0];
                repeated[0] = offset;
            }
            const uint32_t from = (pos - offset) & (kWindowSize - 1);
            for (int i = 0; i < bytes; i++) window[pos + uint32_t(i)] = window[from + uint32_t(i)];
            pos += uint32_t(bytes);
        }
        // A random token whose offset lies inside what is written.
        void Token(std::mt19937& rng)
        {
            if (pos < 24 || rng() % 3 == 0)
            {
                Literal(uint8_t(rng()));
                return;
            }
            for (;;)
            {
                const int slot = int(rng() % kSlots);
                uint32_t verbatim = 0, aligned = 0, offset;
                if (slot <= 2) offset = repeated[slot];
                else
                {
                    const int extra = kExtra[slot];
                    if (extra >= 3)
                    {
                        verbatim = extra > 3 ? uint32_t(rng()) & ((1u << (extra - 3)) - 1) : 0;
                        aligned = rng() % 8;
                        offset = kBase[slot] + (verbatim << 3) + aligned;
                    }
                    else
                    {
                        verbatim = extra ? uint32_t(rng()) & ((1u << extra) - 1) : 0;
                        offset = kBase[slot] + verbatim;
                    }
                }
                if (offset == 0 || offset > pos) continue;
                const int bytes = 2 + int(rng() % 4 == 0 ? rng() % 256 : rng() % 7);
                Match(bytes, slot, verbatim, aligned);
                return;
            }
        }
        // The words: little-endian 16-bit, the first bit of the stream the top bit of the first, and four
        // words more so that the title's end-of-input test (input pointer at the end) does not fire.
        void Pack()
        {
            while (bits.size() % 16 != 0) bits.push_back(0);
            for (int i = 0; i < 64; i++) bits.push_back(0);
            input.clear();
            for (size_t i = 0; i < bits.size(); i += 16)
            {
                uint32_t word = 0;
                for (size_t j = 0; j < 16; j++) word = (word << 1) | uint32_t(bits[i + j]);
                input.push_back(uint8_t(word & 0xFF));
                input.push_back(uint8_t(word >> 8));
            }
        }
    };

    Stream MakeStream(std::mt19937& rng, uint32_t target)
    {
        Stream s;
        s.main = RandomCode(rng, kMainSymbols, 12);
        s.length = RandomCode(rng, kLengthSymbols, 10);
        s.window.assign(kWindowSize + 512, 0xAA);
        while (s.pos < target) s.Token(rng);
        s.Pack();
        return s;
    }

    // The state as the library leaves it before the first call: the first two words in the bit buffer.
    void Setup(uint8_t* base, const Stream& s, uint32_t inputBytes)
    {
        std::memset(base, 0, kArenaBytes);
        std::memset(base + kWindow, 0xAA, kWindowSize + 512);
        Put32(base, kState + 0, kWindow);
        Put32(base, kState + 8, kWindowSize - 1);
        for (uint32_t i = 0; i < 3; i++) Put32(base, kState + 12 + 4 * i, s.start[i]);
        InstallCodes(base, s.main, s.length);
        for (uint32_t a = 0; a < 128; a++) base[kState + 3508 + a] = uint8_t(a >> 4);
        for (uint32_t a = 0; a < 8; a++) base[kState + 3636 + a] = 3;
        for (uint32_t k = 0; k < uint32_t(kSlots); k++)
        {
            base[kState + 12004 + k] = kExtra[k];
            Put32(base, kState + 12056 + 4 * k, kBase[k]);
        }
        std::memcpy(base + kInput, s.input.data(), inputBytes);
        const uint32_t w0 = s.input[0] | (uint32_t(s.input[1]) << 8), w1 = s.input[2] | (uint32_t(s.input[3]) << 8);
        Put32(base, kState + 11952, (w0 << 16) | w1);
        base[kState + 11956] = 16;
        Put32(base, kState + 11012, kInput + 4);
        Put32(base, kState + 11016, kInput + inputBytes);
    }

    void RoundTrip()
    {
        int longCodes = 0;
        for (int seed = 1; seed <= 40; seed++)
        {
            std::mt19937 rng{ uint32_t(seed) };
            const uint32_t target = 3000 + uint32_t(rng() % 30000);
            const Stream s = MakeStream(rng, target);
            for (int length : s.main.length) longCodes += length > 10;
            Arena a(kArenaBytes);
            Setup(a.base, s, uint32_t(s.input.size()));
            uint64_t result = 12345;
            const bool ran = native_lzx::Decode(a.base, kState, 0, target, result);
            const std::string at = " (seed " + std::to_string(seed) + ")";
            Check(ran && result == uint64_t(s.pos - target), "one call: r3 is the position reached less the end asked for" + at);
            Check(std::memcmp(a.base + kWindow, s.window.data(), s.pos) == 0, "one call: the window is what the encoder was given" + at);
            bool untouched = true;
            for (uint32_t i = s.pos; i < s.pos + 272; i++) untouched &= a.base[kWindow + i] == 0xAA;
            Check(untouched, "nothing is written past the last match" + at);
            Check(Get32(a.base, kState + 11960) == ((kWindowSize - 1) & s.pos), "the position masked is stored" + at);
            Check(Get32(a.base, kState + 12) == s.repeated[0] && Get32(a.base, kState + 16) == s.repeated[1] &&
                      Get32(a.base, kState + 20) == s.repeated[2],
                  "the repeated offsets are as the encoder has them" + at);
            const uint32_t in = Get32(a.base, kState + 11012);
            Check(in > kInput + 4 && in <= kInput + s.input.size() && (in & 1) == 0, "the input pointer moved by whole words" + at);

            // The same stream in calls of any size, each from where the last reached.
            Arena b(kArenaBytes);
            Setup(b.base, s, uint32_t(s.input.size()));
            uint64_t pos = 0;
            bool chunked = true;
            while (pos < target)
            {
                const uint64_t chunk = std::min<uint64_t>(1 + rng() % 2500, target - pos);
                uint64_t r = 0;
                chunked &= native_lzx::Decode(b.base, kState, pos, chunk, r);
                pos += chunk + r;
            }
            Check(chunked && pos == s.pos && std::memcmp(b.base + kWindow, s.window.data(), s.pos) == 0, "in calls of any size: the same window" + at);
        }
        Check(longCodes > 100, "codes longer than the fast table's index were walked");
    }

    void EdgesOfTheDecoder()
    {
        std::mt19937 rng(99);
        const Stream s = MakeStream(rng, 20000);
        Arena a(kArenaBytes);
        // Input that runs out: -1, the repeated offsets stored, the bit buffer, count and input pointer not.
        const uint32_t half = uint32_t(s.input.size() / 2) & ~1u;
        Setup(a.base, s, half);
        Arena before(kArenaBytes);
        std::memcpy(before.base, a.base, kArenaBytes);
        uint64_t result = 0;
        const bool ran = native_lzx::Decode(a.base, kState, 0, 20000, result);
        Check(ran && result == uint64_t(-1), "input run out: r3 is -1");
        Check(std::memcmp(a.base + kState + 11952, before.base + kState + 11952, 5) == 0 &&
                  std::memcmp(a.base + kState + 11012, before.base + kState + 11012, 4) == 0 &&
                  std::memcmp(a.base + kState + 11960, before.base + kState + 11960, 4) == 0,
              "and the bit buffer, bit count, input pointer and position are as they were");
        Check(std::memcmp(a.base + kWindow, s.window.data(), 1000) == 0, "what was decoded before it ran out is right");

        // Calls it declines leave the memory as it was.
        Setup(a.base, s, uint32_t(s.input.size()));
        std::memcpy(before.base, a.base, kArenaBytes);
        Check(!native_lzx::Decode(a.base, kState, 100, 0, result) && std::memcmp(a.base, before.base, kArenaBytes) == 0, "an empty request is the title's own, nothing changed");
        Check(!native_lzx::Decode(a.base, kState, 0x7FFFFFF0, 0x40, result) && std::memcmp(a.base, before.base, kArenaBytes) == 0,
              "a position that wraps the signed compare is the title's own");
        Put32(a.base, kState + 11016, kInput);
        std::memcpy(before.base, a.base, kArenaBytes);
        Check(!native_lzx::Decode(a.base, kState, 0, 100, result) && std::memcmp(a.base, before.base, kArenaBytes) == 0, "an input end before its start is the title's own");
        Setup(a.base, s, uint32_t(s.input.size()));
        Put32(a.base, kState + 8, 0x1FFFFFFF);
        std::memcpy(before.base, a.base, kArenaBytes);
        Check(!native_lzx::Decode(a.base, kState, 0, 100, result) && std::memcmp(a.base, before.base, kArenaBytes) == 0, "a window that is not one range of memory is the title's own");
    }

    // The test's own context: the registers a call is made with.
    struct Reg
    {
        union { uint64_t u64; int64_t s64; uint32_t u32; int32_t s32; };
        Reg() : u64(0) {}
    };
    struct LzxCtx
    {
        Reg r0, r1, r2, r3, r4, r5, r6, r7, r8, r9, r10, r11, r12, r13, r14, r15, r16, r17, r18, r19, r20, r21, r22, r23, r24, r25,
            r26, r27, r28, r29, r30, r31;
    };
    using LzxContract = native_lzx::Contract<LzxCtx>;

    // Stands for the title's function: the decoder, and the registers a callee clobbers clobbered.
    void StandIn(LzxCtx& c, uint8_t* base)
    {
        uint64_t result = 0;
        native_lzx::Decode(base, c.r3.u32, c.r4.u64, c.r5.u64, result);
        c.r3.u64 = result;
        c.r4.u64 = c.r5.u64 = c.r6.u64 = c.r7.u64 = c.r8.u64 = c.r9.u64 = c.r10.u64 = 0xDEAD;
    }

    void ContractAndVerify()
    {
        std::mt19937 rng(7);
        native_check::Routine<LzxCtx>::Spec spec;
        spec.tag = "lzx";
        spec.what = "the test's decoder";
        spec.key = "MW2_NATIVE_LZX";
        spec.original = &StandIn;
        spec.native = [](LzxCtx& c, uint8_t* b) { LzxContract::Native(c, b, &StandIn, [](uint32_t, uint32_t) {}); };
        spec.regions = &LzxContract::WrittenBy;
        spec.same = &LzxContract::SameRegisters;
        spec.asked = &LzxContract::Asked;
        spec.produced = &LzxContract::Made;
        spec.inputs = &LzxContract::Given;
        Forget();
        native_check::Routine<LzxCtx> routine(spec, Set(native_check::Mode::kVerify));
        int covered = 0;
        for (int seed = 1; seed <= 10; seed++)
        {
            const Stream s = MakeStream(rng, 6000);
            Arena a(kArenaBytes), before(kArenaBytes);
            Setup(a.base, s, uint32_t(s.input.size()));
            std::memcpy(before.base, a.base, kArenaBytes);
            uint64_t pos = 0;
            while (pos < 6000)
            {
                const uint64_t chunk = 1 + rng() % 1500;
                LzxCtx c;
                c.r3.u64 = kState;
                c.r4.u64 = pos;
                c.r5.u64 = chunk;
                for (Reg* r : { &c.r14, &c.r20, &c.r31 }) r->u64 = 0x1234 + pos;
                const native_check::Regions rg = LzxContract::WrittenBy(c, a.base);
                Arena run(kArenaBytes);
                std::memcpy(run.base, a.base, kArenaBytes);
                LzxContract::Native(c, run.base, &StandIn, [](uint32_t, uint32_t) {});
                // Every byte the native decoder changed lies in a region the phase holds.
                bool inside = rg.valid;
                for (size_t i = 0; i < kArenaBytes && inside; i++)
                {
                    if (run.base[i] == a.base[i]) continue;
                    bool in = false;
                    for (int k = 0; k < rg.count; k++) in |= i >= rg.region[k].at && i < size_t(rg.region[k].at) + rg.region[k].bytes;
                    inside &= in;
                }
                covered += inside;
                // The call as the routine makes it, held against the stand-in for the title's.
                LzxCtx d;
                d.r3.u64 = kState;
                d.r4.u64 = pos;
                d.r5.u64 = chunk;
                routine.Run(d, a.base);
                pos += chunk + uint64_t(d.r3.s64);
            }
        }
        Check(covered > 20, "every byte the native decoder changes lies in the regions a call is held over (" + std::to_string(covered) + " calls)");
        const native_check::Tally t = routine.Read();
        Check(t.checked == t.title.calls && t.checked > 20 && t.differed == 0, "verify on the decoder: " + std::to_string(t.checked) + " calls, 0 differed");
        Check(t.title.produced > 40000, "the bytes made are counted from r5 and r3");
    }

#if defined(MW2_LZX_ORACLE) && defined(__linux__)
    // Guest memory with the title's image in it: the function loads a vector constant from its own image
    // (0x8200....), so the arena reaches there; the pages that are never touched cost nothing.
    struct HighArena
    {
        static constexpr size_t kBytes = 0x82300000;
        uint8_t* base;
        HighArena() : base(static_cast<uint8_t*>(mmap(nullptr, kBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0))) {}
        ~HighArena() { munmap(base, kBytes); }
        HighArena(const HighArena&) = delete;
        HighArena& operator=(const HighArena&) = delete;
    };

    // The 16 bytes the title's function loads into v11 at its start (the lis/addi pair at its head gives the address), read from the
    // executables' images -- tools/xexdump.py's output of default_mp.xex of title update 17, of the disc's default_mp.xex and of its
    // default.xex, in memory layout (file offset = guest address - 0x82000000, which the first words of the function in each image
    // confirm) -- at 0x82001F60, 0x82001F70 and 0x8204F550: 0x11 in every byte of all three. The last store of a copy uses it to turn
    // the `lvsr` of the bytes left less one into the mask of the first of them (17 > 16 - s + i); any other value makes the title's own
    // function mis-store, which is how the test first found it. With an image given the test reads them again and asserts them.
    constexpr uint8_t kRealConstant[16] = { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11 };

#if defined(MW2_LZX_ORACLE_IMAGE)
    // 16 bytes at guest `address` of a memory-layout image, after checking that `function` begins as the recompiled function does.
    bool ReadImage(const char* path, uint32_t function, uint32_t address, uint8_t* out, std::string& why)
    {
        std::FILE* file = std::fopen(path, "rb");
        if (!file)
        {
            why = std::string("cannot open ") + path;
            return false;
        }
        auto read = [&](uint32_t guest, void* into, size_t bytes) {
            return std::fseek(file, long(guest - 0x82000000u), SEEK_SET) == 0 && std::fread(into, 1, bytes, file) == bytes;
        };
        // mflr r12; bl (the helper that saves the registers); add r28,r4,r5; lwz r14,11016(r3); lwz r29,0(r3); mr r11,r3
        static const uint8_t expected[24] = { 0x7D, 0x88, 0x02, 0xA6, 0, 0, 0, 0, 0x7F, 0x84, 0x2A, 0x14,
                                              0x81, 0xC3, 0x2B, 0x08, 0x83, 0xA3, 0x00, 0x00, 0x7C, 0x6B, 0x1B, 0x78 };
        uint8_t code[24];
        bool ok = read(function, code, sizeof code);
        if (!ok) why = "a short read at the function";
        else if (std::memcmp(code, expected, 4) != 0 || std::memcmp(code + 8, expected + 8, 16) != 0)
        {
            why = "the function does not begin as the recompiled one does: another executable";
            ok = false;
        }
        ok = ok && read(address, out, 16);
        std::fclose(file);
        if (ok) why = "yes";
        return ok;
    }
#endif
    void FromTheTitle()
    {
        using C = native_lzx::Contract<PPCContext>;
        uint8_t constant[16];
        std::memcpy(constant, kRealConstant, sizeof constant);
#if defined(MW2_LZX_ORACLE_IMAGE)
        {
            uint8_t fromImage[16];
            std::string why;
            const bool read = ReadImage(MW2_LZX_ORACLE_IMAGE, MW2_LZX_ORACLE_FUNCTION_AT, MW2_LZX_ORACLE_CONSTANT, fromImage, why);
            Check(read, std::string("the executable's image ") + MW2_LZX_ORACLE_IMAGE + " begins the function as the recompiled one does and has its constant: " + why);
            if (read)
            {
                Check(std::memcmp(fromImage, kRealConstant, sizeof constant) == 0,
                      "the 16 bytes the function loads from the executable's own image are the ones the test records (0x11 in each)");
                std::memcpy(constant, fromImage, sizeof constant);
            }
        }
#else
        std::printf("oracle: no image given (cmake -DMW2_AW_IMAGE_DIR=...): the constant is the one recorded from the executables' images\n");
#endif
        auto original = [](PPCContext& c, uint8_t* b) { MW2_LZX_ORACLE_IMPL(c, b); };
        int declined = 0, errors = 0, differed = 0;
        const int kIterations = 4000;
        // Streams made here, which a real one resembles (offsets inside what is written): the title's own must
        // give back what the encoder was given, and the native one must leave all of guest memory the same.
        int wrong = 0, validDiffered = 0;
        for (int seed = 1; seed <= 60; seed++)
        {
            std::mt19937 rng{ uint32_t(seed) };
            const uint32_t target = 2000 + uint32_t(rng() % 30000);
            const Stream s = MakeStream(rng, target);
            HighArena a, b;
            Setup(a.base, s, uint32_t(s.input.size()));
            std::memcpy(b.base, a.base, kArenaBytes);
            for (uint32_t i = 0; i < 16; i++) a.base[MW2_LZX_ORACLE_CONSTANT + i] = b.base[MW2_LZX_ORACLE_CONSTANT + i] = constant[i];
            PPCContext ca{}, cb{};
            ca.r3.u64 = kState;
            ca.r5.u64 = target;
            cb = ca;
            original(ca, a.base);
            C::Native(cb, b.base, original, [](uint32_t, uint32_t) {});
            const bool right = ca.r3.u64 == uint64_t(s.pos - target) && std::memcmp(a.base + kWindow, s.window.data(), s.pos) == 0;
            const bool same = std::memcmp(a.base, b.base, kArenaBytes) == 0 && C::SameRegisters(ca, cb);
            wrong += !right;
            validDiffered += !same;
            if (!right && wrong <= 3)
            {
                uint32_t at = 0;
                while (at < s.pos && a.base[kWindow + at] == s.window[at]) at++;
                std::printf("  the title's own gives other than the encoder's in seed %d: r3 %llx (expected %x), first byte at window+%u: %02X, expected %02X\n",
                            seed, (unsigned long long)ca.r3.u64, s.pos - target, at, a.base[kWindow + at], s.window[at]);
            }
        }
        Check(wrong == 0, "the title's own decoder gives back what the encoder was given on 60 streams (" + std::to_string(wrong) + " did not)");
        Check(validDiffered == 0, "and the native one leaves all of guest memory and the registers the same on them (" + std::to_string(validDiffered) + " differed)");
        for (int iteration = 0; iteration < kIterations; iteration++)
        {
            std::mt19937 rng(7000u + uint32_t(iteration));
            HighArena a, b;
            uint8_t* base = a.base;
            std::memset(base, 0, kArenaBytes);
            for (uint32_t i = 0; i < kWindowSize + 512; i++) base[kWindow + i] = uint8_t(rng());
            Put32(base, kState + 0, kWindow);
            Put32(base, kState + 8, kWindowSize - 1);
            for (uint32_t i = 0; i < 3; i++) Put32(base, kState + 12 + 4 * i, rng() % 3 == 0 ? uint32_t(rng()) : 1 + rng() % 30000);
            InstallCodes(base, RandomCode(rng, kMainSymbols, 12), RandomCode(rng, kLengthSymbols, 10));
            const bool hostile = rng() % 4 == 0;
            for (uint32_t a2 = 0; a2 < 128; a2++) base[kState + 3508 + a2] = uint8_t(hostile ? rng() : rng() % 8);
            for (uint32_t a2 = 0; a2 < 8; a2++) base[kState + 3636 + a2] = uint8_t(hostile ? rng() % 24 : 1 + rng() % 7);
            for (uint32_t k = 0; k < 64; k++)
            {
                base[kState + 12004 + k] = uint8_t(hostile ? rng() % 41 : (k < uint32_t(kSlots) ? kExtra[k] : rng() % 18));
                Put32(base, kState + 12056 + 4 * k, hostile ? uint32_t(rng()) : (k < uint32_t(kSlots) ? kBase[k] : uint32_t(rng() % 60000)));
            }
            const uint32_t words = 1 + rng() % 3000;
            for (uint32_t i = 0; i < words * 2; i++) base[kInput + i] = uint8_t(rng());
            Put32(base, kState + 11952, uint32_t(rng()));
            base[kState + 11956] = uint8_t(1 + rng() % 16);
            Put32(base, kState + 11012, kInput + 2 * (rng() % (words + 1)));
            Put32(base, kState + 11016, kInput + words * 2);
            std::memcpy(b.base, a.base, kArenaBytes);
            // The 16 bytes the title loads into v11 at its start (see kRealConstant).
            for (uint32_t i = 0; i < 16; i++) a.base[MW2_LZX_ORACLE_CONSTANT + i] = b.base[MW2_LZX_ORACLE_CONSTANT + i] = constant[i];

            PPCContext ca{}, cb{};
            ca.r3.u64 = kState;
            ca.r4.u64 = rng() % 30000;
            ca.r5.u64 = 1 + rng() % 4000;
            PPCRegister* keep[] = { &ca.r13, &ca.r14, &ca.r15, &ca.r16, &ca.r17, &ca.r18, &ca.r19, &ca.r20, &ca.r21, &ca.r22,
                                    &ca.r23, &ca.r24, &ca.r25, &ca.r26, &ca.r27, &ca.r28, &ca.r29, &ca.r30, &ca.r31 };
            for (PPCRegister* r : keep) r->u64 = (uint64_t(rng()) << 32) | rng();
            ca.r1.u64 = 0x7000 + rng() % 0x100;
            cb = ca;
            const uint64_t pos0 = ca.r4.u64, count0 = ca.r5.u64;
            original(ca, a.base);
            C::Native(cb, b.base, [&](PPCContext& c2, uint8_t* b2) { declined++; original(c2, b2); }, [](uint32_t, uint32_t) {});
            errors += ca.r3.s64 == -1;
            const bool same = std::memcmp(a.base, b.base, kArenaBytes) == 0 && C::SameRegisters(ca, cb);
            if (!same)
            {
                differed++;
                if (differed <= 5)
                {
                    uint32_t at = 0;
                    while (at < kArenaBytes && a.base[at] == b.base[at]) at++;
                    std::printf("  title's own and native differ in iteration %d (position %llu, count %llu): r3 %llx vs %llx, first byte at %X: %02X vs %02X\n",
                                iteration, (unsigned long long)pos0, (unsigned long long)count0, (unsigned long long)ca.r3.u64,
                                (unsigned long long)cb.r3.u64, at, a.base[at], b.base[at]);
                }
            }
        }
        Check(differed == 0, "the title's recompiled decoder and the native one agree on " + std::to_string(kIterations) + " random states (" + std::to_string(differed) + " differed)");
        Check(declined < kIterations / 20, "the native decoder ran on all but " + std::to_string(declined) + " of them");
        Check(errors > 100, "and the input ran out in " + std::to_string(errors));
        std::printf("oracle: %d states, %d declined by the native decoder, %d ended on the input, %d differed\n", kIterations, declined, errors, differed);
    }
#endif
#if defined(MW2_LZX_ORACLE) && !defined(__linux__)
    void FromTheTitle() { std::printf("oracle: skipped (its guest memory is mapped with mmap)\n"); }
#endif
}

int main()
{
    native_check::detail::Sink() = Hear;
    ToyOff();
    ToyVerify();
    ToyOn();
    ToyTurn();
    ToyEnvironment();
    ToyReports();
    ToyThreads();
    RoundTrip();
    EdgesOfTheDecoder();
    ContractAndVerify();
#if defined(MW2_LZX_ORACLE)
    FromTheTitle();
#endif
    std::printf("native lzx: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
