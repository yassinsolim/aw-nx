#pragma once
// The fastfile stream decoder, written for the host: the core of runtime/native_lzx.cpp, with
// nothing of the runtime in it so that a test can run it on memory of its own.
//
// Adapted from Black Ops II's port for the Switch (AlvaroEPena/bo2-360-nx at dd18996,
// GPL-3.0, app/src/bo2zm_native_lzx.cpp: `sub_827E7058`). Advanced Warfare has the same
// decoder, instruction for instruction and offset for offset, because both link the
// XDK's: the title update's multiplayer `sub_82152CC8`, the disc's `sub_82147A48`, the
// campaign's `sub_8264C168` (the recompiled functions of the three trees differ in one
// constant, the address of the vector the copy's tail masks with, and in the library's
// own address). What the function does, read from its PowerPC code:
//
//   r3 = the decoder's state S, r4 = the position in the window, r5 = the bytes wanted;
//   end = r4 + r5. The state, big-endian guest words:
//     S+0 window (guest address), S+8 window mask, S+12/16/20 the repeated offsets R0 R1 R2;
//     S+24 main tree, 1,024 halfwords looked up by the top 10 bits of the bit buffer; S+3644
//       its longer codes (halfword pairs, entered at 2 * -symbol + bit);
//     S+2072 length tree, 256 halfwords by the top 8 bits; S+9020 its longer codes;
//     S+2584 main code lengths (bytes); S+3256 length code lengths;
//     S+3508 aligned tree, 128 bytes by the top 7 bits; S+3636 aligned code lengths;
//     S+11012 input pointer, S+11016 input end; S+11952 bit buffer (most significant bit
//       first), S+11956 bit count (a signed byte: the bits past the top 16); S+11960 the
//       position masked, written at the end;
//     S+12004 extra bits per position slot (bytes); S+12056 position base per slot (words).
//   Per symbol while position < end (a signed 32-bit compare):
//     the main symbol from the fast table, then the tree while it is negative (mask
//     0x200000, halving: next = tree[2 * -symbol + bit]); if the input pointer is at the
//     input end, return -1 having stored nothing but the repeated offsets; consume the
//     symbol's length.
//     Consuming n bits: count -= n (a signed byte), buffer <<= n; when count <= 0 one
//     little-endian 16-bit word w of the input is added: buffer |= w << -count,
//     count += 16, input += 2.
//     Symbol < 256: a literal byte at window + position.
//     Else m = symbol - 256: the length header m & 7 (7: the length tree's symbol + 7, mask
//     0x800000), the slot m >> 3.
//       Slot > 2: extra = extra_bits[slot]; extra >= 3: (extra - 3) verbatim bits when that is
//         more than 0, then the aligned tree (7 top bits) gives the low 3: offset = base[slot]
//         + (verbatim << 3) + aligned; 1 to 2 extra bits: offset = base[slot] + those bits; 0:
//         base[slot]. R2 = R1, R1 = R0, R0 = offset.
//       Slot 0 to 2: offset = R[slot], R[slot] = R0, R0 = offset.
//       Length + 2 bytes from window + ((position - offset) & mask) to window + position. The
//       title copies by bytes when the distance is under the length and under 16, and else by
//       16-byte vectors with a masked last store that writes the bytes past the copy with the
//       values they had: both are a forward byte-by-byte copy.
//   After the loop: the bit count, buffer and input pointer, and mask & position stored;
//   r3 = position - end (64 bits). The last match may run past the end: the window is
//   written up to end + 271.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "guest_memory.h"
#include "native_check.h"

namespace native_lzx
{
    // How much of the state the function writes (S+11960 is its last word) and how far past `end`
    // the window may be written.
    inline constexpr uint32_t kStateWritten = 11964;
    inline constexpr uint32_t kPastEnd = 272;

    namespace detail
    {
        inline uint32_t Load32(const uint8_t* p)
        {
            uint32_t v;
            std::memcpy(&v, p, 4);
            return __builtin_bswap32(v);
        }
        inline int16_t Load16s(const uint8_t* p)
        {
            uint16_t v;
            std::memcpy(&v, p, 2);
            return int16_t(__builtin_bswap16(v));
        }
        inline void Store32(uint8_t* p, uint32_t v)
        {
            v = __builtin_bswap32(v);
            std::memcpy(p, &v, 4);
        }
        // srw as the generated code writes it: a shift amount with bit 5 set gives zero.
        inline uint32_t Srw(uint32_t value, uint32_t amount) { return (amount & 0x20) ? 0 : value >> (amount & 0x1F); }

        // [guest, guest + bytes) is one range of the host's memory with no fold of the Switch 2's
        // second window in it: it lies inside one 512 MB piece of the guest's space.
        inline bool Contiguous(uint64_t guest, uint64_t bytes)
        {
            return guest + bytes <= 0x1'0000'0000ull && (guest >> 29) == ((guest + (bytes ? bytes - 1 : 0)) >> 29);
        }
        inline uint8_t* Host(uint8_t* base, uint64_t guest) { return base + guest::Fold(uint32_t(guest)); }
    }

    // Decodes `count` bytes of the stream into the window from `position` on, as the title's function
    // does it. False when the call is one the title's own must make (an empty request, memory that is
    // not one range, an input end before its start), with nothing changed; otherwise the guest
    // memory is left as the title's function leaves it and `result` is what it leaves in r3.
    inline bool Decode(uint8_t* base, uint32_t state, uint64_t position, uint64_t count, uint64_t& result)
    {
        using namespace detail;
        uint8_t* const s = Host(base, state);
        const uint64_t pos0 = position;
        const uint64_t end = position + count;                       // add r28,r4,r5
        const uint32_t window = Load32(s + 0);
        const uint32_t window_mask = Load32(s + 8);
        const uint32_t in_guest = Load32(s + 11012);
        const uint32_t in_end = Load32(s + 11016);
        // The window is written up to end + 272 and read from anywhere under mask + 1 and a match
        // after it; the input is read a little past its end. Anything else is the title's own.
        const uint64_t window_span = std::max<uint64_t>(uint64_t(uint32_t(end)), uint64_t(window_mask) + 1) + kPastEnd;
        if (int32_t(uint32_t(pos0)) >= int32_t(uint32_t(end)) || !Contiguous(state, 12288) ||
            !Contiguous(window, window_span) || in_end < in_guest || !Contiguous(in_guest, uint64_t(in_end - in_guest) + 64))
            return false;

        uint8_t* const win = Host(base, window);
        const uint8_t* const in_host0 = Host(base, in_guest);
        const uint8_t* const main_fast = s + 24;
        const uint8_t* const main_tree = s + 3644;
        const uint8_t* const length_fast = s + 2072;
        const uint8_t* const length_tree = s + 9020;
        const uint8_t* const main_lengths = s + 2584;
        const uint8_t* const length_lengths = s + 3256;
        const uint8_t* const aligned_fast = s + 3508;
        const uint8_t* const aligned_lengths = s + 3636;
        const uint8_t* const extra_bits = s + 12004;
        const uint8_t* const position_base = s + 12056;
        const uint32_t mask = window_mask;
        uint32_t r[3] = { Load32(s + 12), Load32(s + 16), Load32(s + 20) };
        uint32_t buffer = Load32(s + 11952);
        int8_t count_bits = int8_t(s[11956]);
        uint32_t in = in_guest;                 // as a guest address, for the compare with the input end
        const uint8_t* in_host = in_host0;
        uint64_t pos = pos0;

        auto consume = [&](uint32_t n) {
            count_bits = int8_t(count_bits - int8_t(n));
            buffer = (n & 63) >= 32 ? 0 : buffer << (n & 63);
            if (count_bits <= 0)
            {
                const uint32_t word = uint32_t(in_host[0]) | (uint32_t(in_host[1]) << 8);
                const uint32_t shift = uint32_t(-int32_t(count_bits)) & 63;
                in_host += 2;
                in += 2;
                count_bits = int8_t(count_bits + 16);
                buffer |= shift >= 32 ? 0 : word << shift;
            }
        };

        while (int32_t(uint32_t(pos)) < int32_t(uint32_t(end)))
        {
            // The main symbol.
            int32_t symbol = Load16s(main_fast + (((buffer << 11) | (buffer >> 21)) & 0x7FE));
            if (symbol < 0)
            {
                uint32_t bit_mask = 0x200000;
                do
                {
                    const int32_t bit = (buffer & bit_mask) != 0 ? 1 : 0;
                    symbol = Load16s(main_tree + uint32_t((bit - 2 * symbol) * 2));
                    bit_mask >>= 1;
                } while (symbol < 0);
            }
            if (in >= in_end)
            {
                // The input is used up: the title stores nothing more, but it stored the repeated
                // offsets at every match.
                Store32(s + 12, r[0]);
                Store32(s + 16, r[1]);
                Store32(s + 20, r[2]);
                result = uint64_t(int64_t(-1));
                return true;
            }
            consume(main_lengths[symbol]);
            const int32_t m = symbol - 256;
            if (m < 0)
            {
                win[uint32_t(pos)] = uint8_t(m);
                ++pos;
                continue;
            }
            int32_t length = m & 7;
            if (length == 7)
            {
                int32_t symbol_length = Load16s(length_fast + (((buffer << 9) | (buffer >> 23)) & 0x1FE));
                if (symbol_length < 0)
                {
                    uint32_t bit_mask = 0x800000;
                    do
                    {
                        const int32_t bit = (buffer & bit_mask) != 0 ? 1 : 0;
                        symbol_length = Load16s(length_tree + uint32_t((bit - 2 * symbol_length) * 2));
                        bit_mask >>= 1;
                    } while (symbol_length < 0);
                }
                consume(length_lengths[symbol_length]);
                length = symbol_length + 7;
            }
            const int32_t slot = int8_t(m >> 3);
            uint32_t offset;
            if (slot > 2)
            {
                const uint32_t extra = extra_bits[slot];
                if (extra >= 3)
                {
                    uint32_t verbatim = 0;
                    if (extra != 3)
                    {
                        verbatim = Srw(buffer, 35 - extra);
                        // count = count - extra + 3, buffer <<= extra - 3, then the refill: consume(extra - 3).
                        consume(extra - 3);
                    }
                    const int32_t aligned = int8_t(aligned_fast[buffer >> 25]);
                    const uint32_t sum = Load32(position_base + 4 * uint32_t(slot)) + (verbatim << 3);
                    consume(aligned_lengths[aligned]);
                    offset = sum + uint32_t(aligned);
                }
                else if (extra != 0)
                {
                    const uint32_t verbatim = Srw(buffer, 32 - extra);
                    consume(extra);
                    offset = Load32(position_base + 4 * uint32_t(slot)) + verbatim;
                }
                else
                {
                    offset = Load32(position_base + 4 * uint32_t(slot));
                }
                r[2] = r[1];
                r[1] = r[0];
                r[0] = offset;
            }
            else
            {
                offset = r[slot];
                r[slot] = r[0];
                r[0] = offset;
            }
            // The copy: length + 2 bytes from window + ((position - offset) & mask), forward byte by
            // byte; eight at a time where that reads the same bytes (the source ahead of the
            // destination, or eight or more behind it). Most matches are short, so no library call.
            const uint32_t bytes = uint32_t(length + 2);
            const uint32_t from = uint32_t(pos - offset) & mask;
            uint8_t* const to_p = win + uint32_t(pos);
            const uint8_t* const from_p = win + from;
            uint32_t i = 0;
            if (from_p > to_p || to_p - from_p >= 8)
            {
                for (; i + 8 <= bytes; i += 8)
                {
                    uint64_t v;
                    std::memcpy(&v, from_p + i, 8);
                    std::memcpy(to_p + i, &v, 8);
                }
            }
            for (; i < bytes; ++i) to_p[i] = from_p[i];
            pos += bytes;
        }
        s[11956] = uint8_t(count_bits);
        Store32(s + 11952, buffer);
        Store32(s + 11012, in);
        Store32(s + 11960, mask & uint32_t(pos));
        Store32(s + 12, r[0]);
        Store32(s + 16, r[1]);
        Store32(s + 20, r[2]);
        result = pos - end;
        return true;
    }

    // What a caller of the title's function sees of a call, over the context type of the generated code
    // (a test's may be another): which guest memory a call writes, which registers it leaves, what it
    // made, and the native one as native_check calls it. The hook (native_lzx.cpp) and the test of it
    // share this, so the test runs what the title runs.
    template <class Ctx>
    struct Contract
    {
        // The window from the position to the end of a match that begins before the end asked for, and the state.
        static native_check::Regions WrittenBy(const Ctx& ctx, uint8_t* base)
        {
            native_check::Regions rg;
            const uint32_t state = ctx.r3.u32;
            const uint64_t position = ctx.r4.u64, end = ctx.r4.u64 + ctx.r5.u64;
            const uint32_t window = detail::Load32(detail::Host(base, state));
            if (int32_t(uint32_t(position)) < int32_t(uint32_t(end)))
                rg.Add(uint64_t(window) + uint32_t(position), uint64_t(uint32_t(end) - uint32_t(position)) + kPastEnd);
            rg.Add(state, kStateWritten);
            return rg;
        }

        // The registers a caller reads after a call: the result, and what the ABI says a callee keeps (the
        // title's function keeps them in locals). lr is not one: the function leaves the return address it
        // gave its register-saving helper in it, which nothing reads, a return being a C return; r4 to r12
        // and the vector registers are the callee's to clobber.
        static bool SameRegisters(const Ctx& a, const Ctx& b)
        {
#define MW2_LZX_SAME(n) (a.r##n.u64 == b.r##n.u64)
            return MW2_LZX_SAME(3) && MW2_LZX_SAME(1) && MW2_LZX_SAME(13) && MW2_LZX_SAME(14) && MW2_LZX_SAME(15) &&
                   MW2_LZX_SAME(16) && MW2_LZX_SAME(17) && MW2_LZX_SAME(18) && MW2_LZX_SAME(19) && MW2_LZX_SAME(20) &&
                   MW2_LZX_SAME(21) && MW2_LZX_SAME(22) && MW2_LZX_SAME(23) && MW2_LZX_SAME(24) && MW2_LZX_SAME(25) &&
                   MW2_LZX_SAME(26) && MW2_LZX_SAME(27) && MW2_LZX_SAME(28) && MW2_LZX_SAME(29) && MW2_LZX_SAME(30) &&
                   MW2_LZX_SAME(31);
#undef MW2_LZX_SAME
        }

        static uint64_t Asked(const Ctx& ctx) { return uint64_t(ctx.r5.u32); }
        // r3 = position - end, which is the bytes made less the bytes asked for; -1 is the input run out.
        static uint64_t Made(uint64_t asked, const Ctx& out)
        {
            const int64_t r3 = out.r3.s64;
            return r3 >= 0 ? asked + uint64_t(r3) : 0;
        }

        static std::string Given(const Ctx& ctx)
        {
            char text[96];
            std::snprintf(text, sizeof text, "state %08X, position %08X, asked %08X", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
            return text;
        }

        // The native decoder for one call, the title's own for one it declines. `wrote(guest, bytes)` is told
        // what was written: the title's stores each mark their page for the readers that keep a copy of guest
        // memory (mmio_hook.h), so a decoder that stores without them has to mark the window and the state.
        template <class Original, class Wrote>
        static void Native(Ctx& ctx, uint8_t* base, Original&& original, Wrote&& wrote)
        {
            const uint32_t state = ctx.r3.u32;
            const uint64_t position = ctx.r4.u64, end = ctx.r4.u64 + ctx.r5.u64;
            uint64_t result = 0;
            if (!Decode(base, state, position, ctx.r5.u64, result))
            {
                original(ctx, base);
                return;
            }
            ctx.r3.u64 = result;
            const uint32_t window = detail::Load32(detail::Host(base, state));
            wrote(window + uint32_t(position), uint32_t(uint32_t(end) - uint32_t(position)) + kPastEnd);
            wrote(state, kStateWritten);
        }
    };
}
