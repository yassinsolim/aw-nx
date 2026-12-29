// What the guest's stores do to the Switch's dirty marks, with and without
// AW_NX_SP_UNMARKED (runtime/mmio_hook.h, runtime/kernel/guest_stack.h).
// Built four times: each console (__SWITCH__, __SWITCH2__), the option off
// and on.
#include <cstdio>
#include <cstring>

#include "mmio_hook.h"
#include "kernel/guest_stack.h"

extern "C" __attribute__((visibility("hidden"))) uint8_t mw2_dirty[1u << 20] = {};
extern "C" void mw2_xma_register_store(uint32_t, uint32_t) {}

namespace
{
#if defined(AW_NX_SP_UNMARKED)
    constexpr bool kUnmarked = true;
#else
    constexpr bool kUnmarked = false;
#endif

    uint8_t memory[16 * 4096];
    int failures = 0;

    void Check(bool ok, const char* what)
    {
        if (ok) return;
        std::printf("FAILED: %s\n", what);
        failures++;
    }

    // The bytes of the store at `address` in guest order, and whether its page's
    // mark was cleared; every page starts armed.
    void Expect(uint32_t address, const char* bytes, uint32_t width, bool marked, const char* what)
    {
        Check(std::memcmp(memory + address, bytes, width) == 0, what);
        for (uint32_t page = 0; page < sizeof memory / 4096; page++)
            Check(mw2_dirty[page] == (marked && page == address >> 12 ? 0 : 1), what);
        std::memset(mw2_dirty, 1, sizeof memory / 4096);
    }
}

int main()
{
    uint8_t* const base = memory;
    std::memset(mw2_dirty, 1, sizeof memory / 4096);

    PPC_SP_STORE_U8(0x1004, 0x11);
    Expect(0x1004, "\x11", 1, !kUnmarked, "stack byte");
    PPC_SP_STORE_U16(0x2008, 0x2233);
    Expect(0x2008, "\x22\x33", 2, !kUnmarked, "stack halfword");
    PPC_SP_STORE_U32(0x3010, 0x44556677u);
    Expect(0x3010, "\x44\x55\x66\x77", 4, !kUnmarked, "stack word");
    PPC_SP_STORE_U64(0x4018, 0x8899AABBCCDDEEF0ull);
    Expect(0x4018, "\x88\x99\xAA\xBB\xCC\xDD\xEE\xF0", 8, !kUnmarked, "stack doubleword");

    // Every other store keeps its mark.
    PPC_STORE_U8(0x5004, 0x12);
    Expect(0x5004, "\x12", 1, true, "byte");
    PPC_STORE_U16(0x6008, 0x2345);
    Expect(0x6008, "\x23\x45", 2, true, "halfword");
    PPC_STORE_U32(0x7010, 0x456789ABu);
    Expect(0x7010, "\x45\x67\x89\xAB", 4, true, "word");
    PPC_STORE_U64(0x8018, 0x0102030405060708ull);
    Expect(0x8018, "\x01\x02\x03\x04\x05\x06\x07\x08", 8, true, "doubleword");

    // A conditional store: made and marked; not made; of the value that is
    // there, which needs neither; of a value that has gone.
    auto* const word = reinterpret_cast<uint32_t*>(memory + 0x9000);
    *word = 5;
    Check(PPC_CAS_U32(word, 5, 6), "a conditional store that is made");
    Expect(0x9000, "\x06\x00\x00\x00", 4, true, "a conditional store that is made");
    Check(!PPC_CAS_U32(word, 5, 7), "a conditional store too late");
    Expect(0x9000, "\x06\x00\x00\x00", 4, true, "a conditional store too late");
    Check(PPC_CAS_U32(word, 6, 6), "the value that is there");
    Expect(0x9000, "\x06\x00\x00\x00", 4, false, "the value that is there");
    Check(!PPC_CAS_U32(word, 5, 5), "a value that has gone");
    Expect(0x9000, "\x06\x00\x00\x00", 4, false, "a value that has gone");

    // The guard speaks with the option only, of a stack that reaches the watched
    // memory, and once.
    Check(!kernel::NoteGuestStack(0x90000000u, 0x80000), "a heap stack");
    Check(!kernel::NoteGuestStack(guest::kPhysicalBase - 0x1000, 0x1000), "a stack that ends where the watch begins");
    Check(!kernel::NoteGuestStack(0, 0x1000), "no stack");
    Check(kernel::NoteGuestStack(guest::kPhysicalBase - 0x1000, 0x1001) == kUnmarked, "a stack one byte into it");
    Check(!kernel::NoteGuestStack(0xC0000000u, 0x1000), "a second one");

    return failures ? 1 : 0;
}
