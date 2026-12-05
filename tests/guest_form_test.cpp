// How the recompiled code reaches guest memory, in every form runtime/mmio_hook.h
// gives it (docs/guest-memory.md). tests/guest_form/tree is code in the form
// the recompiler writes, as switch/mark_stores.sh leaves it (hand-written:
// none of it is a game's; tests/guest_form_passes_test.py keeps it in step
// with the script). CMake compiles it once for each form, under a name of its
// own, and this runs every function of every form on the same registers and
// the same memory:
//
//   * Whatever the form, a function leaves the registers and the memory the
//     form the recompiler wrote leaves: the frame, the widths a struct is read
//     and written in, an overlapping copy, a float through the stack, the
//     reservations, the ordering instructions, a hardware register's store,
//     the vector stores and dcbz, setjmp and longjmp, a jump table, alloca.
//   * On the Switch every store clears its page's byte of the memory watch
//     (mw2_dirty), the stack's too. With MW2_STACK_UNMARKED the stores through
//     r1 and the frame's chain clear none, and every other store clears what
//     it cleared: the one through a frame pointer, through a pointer to a
//     local, r1's value stored into the bank, an index r1 is the second term
//     of.
//   * On the Switch 2 an address in the bank's second window is folded onto
//     the first, in every form, and the stack's are not.
//   * A spin on a flag another thread sets ends, in every form.
//   * The library says which form it was built in (mw2_ppc_stores_marked).
//   * With MW2_PLAIN_MEMORY, in each of those builds, all of the above holds:
//     what a function leaves, the watch's bytes, the spin's end. Two of the
//     functions are large on purpose: clang keeps the context's registers
//     over a barrier only where it can follow every use of the context, it
//     stops after 100 unless the build raises that
//     (switch/ppc/CMakeLists.txt, and tests/CMakeLists.txt for these forms),
//     and the checks' other functions are all under it. One loops, calls and
//     reads back what the call left in the context; the other comes back
//     from a longjmp with sixteen registers to be what they were at setjmp.
#include "ppc_context.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <sys/mman.h>

// The forms tests/CMakeLists.txt compiles the tree in, each with the bits of
// what it was given: the two lists are kept in step by hand.
namespace
{
    enum : unsigned
    {
        kMarks = 1,           // __SWITCH__: the stores keep the memory watch
        kFolds = 2,           // __SWITCH2__: the bank's second window is folded
        kStackUnmarked = 4,   // MW2_STACK_UNMARKED
        kPlain = 8,           // MW2_PLAIN_MEMORY
    };
}
#define GUEST_FORMS(F) \
    F(written, 0) \
    F(marked, kMarks) \
    F(stack, kMarks | kStackUnmarked) \
    F(folded, kMarks | kFolds) \
    F(folded_stack, kMarks | kFolds | kStackUnmarked) \
    F(plain, kPlain) \
    F(marked_plain, kMarks | kPlain) \
    F(stack_plain, kMarks | kStackUnmarked | kPlain) \
    F(folded_stack_plain, kMarks | kFolds | kStackUnmarked | kPlain)

// The tree's functions that are entered from here (82000100 and 82000A00 are
// called by others of it).
#define GUEST_FUNCTIONS(F, form) \
    F(form, 82000000) F(form, 82000200) F(form, 82000300) F(form, 82000400) F(form, 82000500) \
    F(form, 82000600) F(form, 82000700) F(form, 82000800) F(form, 82000900) F(form, 82000B00) \
    F(form, 82000C00) F(form, 82000D00) F(form, 82000E00) F(form, 82000F00) F(form, 82001100)

extern "C" {
#define DECLARE_FUNCTION(form, address) PPC_FUNC(form##_sub_##address);
#define DECLARE_FORM(form, bits) GUEST_FUNCTIONS(DECLARE_FUNCTION, form) extern const int form##_ppc_stores_marked;
GUEST_FORMS(DECLARE_FORM)

// What the Switch's stores clear (runtime/gpu/memory_watch.cpp has the game's).
uint8_t mw2_dirty[1u << 20];
}

namespace
{
    enum Function
    {
#define NAME_FUNCTION(form, address) f##address,
        GUEST_FUNCTIONS(NAME_FUNCTION, )
        kFunctions
    };

    struct Form
    {
        const char* name;
        unsigned bits;
        PPCFunc* functions[kFunctions];
        const int* marked;
    };
    const Form kForms[] = {
#define ADDRESS_OF(form, address) form##_sub_##address,
#define DESCRIBE_FORM(form, bits) { #form, bits, { GUEST_FUNCTIONS(ADDRESS_OF, form) }, &form##_ppc_stores_marked },
        GUEST_FORMS(DESCRIBE_FORM)
    };

    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        if (g_failures <= 40) std::printf("FAILED: %s\n", what.c_str());
    }

    // The guest's space, and the parts of it the functions are given: a stack
    // and a heap below the bank, a piece of the bank at the same offset in
    // each of its two windows, and the XMA decoder's registers.
    uint8_t* g_base = nullptr;
    constexpr uint32_t kPiece = 0x10000;
    constexpr uint32_t kStack = 0x86010000, kStackTop = kStack + 0x8000;
    constexpr uint32_t kHeap = 0x86100000;
    constexpr uint32_t kBank = 0xA0010000, kAperture = 0xC0010000;
    constexpr uint32_t kXma = 0x7FEA0000;

    std::vector<std::pair<uint32_t, uint32_t>> g_xmaStores;

    uint32_t Mix(uint32_t value)
    {
        value ^= value >> 16; value *= 0x7FEB352Du;
        value ^= value >> 15; value *= 0x846CA68Bu;
        return value ^ (value >> 16);
    }

    // The same bytes before every form's run of a case: the bank's two windows
    // alike, so that what a folded form leaves in the first can be held
    // against what the others leave in the second.
    void Fill(uint32_t seed)
    {
        for (uint32_t i = 0; i < kPiece; i += 4)
        {
            const uint32_t stack = Mix(seed ^ (0x51000000u + i)), bank = Mix(seed ^ (0xBA000000u + i));
            std::memcpy(g_base + kStack + i, &stack, 4);
            std::memcpy(g_base + kBank + i, &bank, 4);
            std::memcpy(g_base + kAperture + i, &bank, 4);
        }
        std::memset(g_base + kHeap, 0, kPiece);
        std::memset(g_base + kXma, 0, kPiece);
        std::memset(mw2_dirty, 1, sizeof(mw2_dirty));
        g_xmaStores.clear();
    }

    struct Left
    {
        std::vector<uint64_t> registers;
        std::vector<uint8_t> stack, bank, aperture, xma;
        std::vector<uint32_t> cleared;      // the pages whose byte of mw2_dirty is clear
        std::vector<std::pair<uint32_t, uint32_t>> xmaStores;
    };

    std::vector<uint8_t> Piece(uint32_t at) { return std::vector<uint8_t>(g_base + at, g_base + at + kPiece); }

    Left Leave(const PPCContext& ctx)
    {
        Left left;
        const PPCRegister* general = &ctx.r0;
        for (int i = 0; i < 32; i++) left.registers.push_back(general[i].u64);
        left.registers.push_back(ctx.f1.u64);
        left.registers.push_back(ctx.lr);
        uint64_t vector[2];
        std::memcpy(vector, ctx.v2.u8, 16);
        left.registers.push_back(vector[0]);
        left.registers.push_back(vector[1]);
        left.stack = Piece(kStack);
        left.bank = Piece(kBank);
        left.aperture = Piece(kAperture);
        left.xma = Piece(kXma);
        for (uint32_t page = 0; page < sizeof(mw2_dirty); page++)
            if (!mw2_dirty[page]) left.cleared.push_back(page);
        left.xmaStores = g_xmaStores;
        return left;
    }

    bool OfTheStack(uint32_t page) { return page >= kStack >> 12 && page < (kStack + kPiece) >> 12; }

    // What a case is entered with. `data` is in the bank, through its first
    // window or its second.
    struct Case
    {
        const char* name;
        Function function;
        void (*enter)(PPCContext& ctx, uint32_t data, uint32_t turn);
        // Whether it stores to the stack at all, and whether, with
        // MW2_STACK_UNMARKED, one of its stores still clears a byte of the
        // stack's: one that is not through r1.
        bool writesStack, stackStillMarked;
    };

    uint32_t Bits(float value)
    {
        uint32_t bits;
        std::memcpy(&bits, &value, 4);
        return bits;
    }

    const Case kCases[] = {
        { "a frame, its locals and a call", f82000000, [](PPCContext& ctx, uint32_t data, uint32_t turn) {
              ctx.r3.u64 = data + 0x40; ctx.r4.u64 = Mix(turn + 1); ctx.r5.u64 = Mix(turn + 2); ctx.lr = 0x82001234;
          }, true, false },
        { "one struct in four widths", f82000200, [](PPCContext& ctx, uint32_t data, uint32_t turn) {
              ctx.r3.u64 = data + 0x100; ctx.r4.u64 = 40 + 4 * (turn % 3);
          }, false, false },
        { "a copy over itself", f82000300, [](PPCContext& ctx, uint32_t data, uint32_t turn) {
              ctx.r3.u64 = data + 0x204; ctx.r4.u64 = data + 0x200; ctx.r5.u64 = 8 + turn;
              ctx.r6.u64 = turn % 2 ? 0 : 6; ctx.r7.u64 = data + 0x300; ctx.r8.u64 = data + 0x304;
          }, false, false },
        { "a float through the stack", f82000400, [](PPCContext& ctx, uint32_t data, uint32_t turn) {
              ctx.f1.f64 = double(int32_t(Mix(turn + 7))) / 8.0; ctx.r4.u64 = Bits(float(turn) * 1.5f + 0.25f);
              ctx.r6.u64 = data + 0x400;
          }, true, false },
        { "two reservations", f82000500, [](PPCContext& ctx, uint32_t data, uint32_t) {
              ctx.r3.u64 = data + 0x500; ctx.r4.u64 = 8;
          }, false, false },
        { "the ordering instructions and a hardware register", f82000700, [](PPCContext& ctx, uint32_t data, uint32_t turn) {
              ctx.r3.u64 = data + 0x600; ctx.r4.u64 = Mix(turn + 3); ctx.r5.u64 = Mix(turn + 4);
              ctx.r6.u64 = Mix(turn + 5); ctx.r7.u64 = Mix(turn + 6);
          }, false, false },
        { "the vector stores and dcbz", f82000800, [](PPCContext& ctx, uint32_t data, uint32_t turn) {
              ctx.r3.u64 = data + 0x700; ctx.r4.u64 = 48 + turn; ctx.r5.u64 = data + 0x800 + turn;
              ctx.r6.u64 = data + 0x900 + turn * 3; ctx.r7.u64 = turn * 5; ctx.r8.u64 = 96;
              for (int i = 0; i < 16; i++) ctx.v1.u8[i] = uint8_t(Mix(turn * 16 + i));
          }, true, true },
        { "setjmp and longjmp", f82000900, [](PPCContext& ctx, uint32_t data, uint32_t turn) {
              ctx.r3.u64 = kHeap + 0x100; ctx.r4.u64 = data + 0xA00; ctx.r5.u64 = Mix(turn + 8); ctx.lr = 0x82004321;
          }, true, false },
        { "one address read twice and written twice", f82000B00, [](PPCContext& ctx, uint32_t data, uint32_t turn) {
              ctx.r3.u64 = data + 0xB00 + (turn % 2 ? 0 : 0x100);
          }, false, false },
        { "a jump table", f82000C00, [](PPCContext& ctx, uint32_t data, uint32_t turn) {
              ctx.r3.u64 = data + 0xD00; ctx.r4.u64 = turn % 4;
          }, false, false },
        { "alloca and a frame pointer", f82000D00, [](PPCContext& ctx, uint32_t, uint32_t turn) {
              ctx.r3.u64 = Mix(turn + 9); ctx.r4.u64 = 64 + 16 * (turn % 3); ctx.r5.u64 = Mix(turn + 10); ctx.lr = 0x82005678;
          }, true, true },
        { "r1's value into the bank, r1 as an index", f82000E00, [](PPCContext& ctx, uint32_t data, uint32_t turn) {
              ctx.r3.u64 = data + 0xE00; ctx.r4.u64 = Mix(turn + 11); ctx.r6.u64 = 32 + 4 * turn;
              ctx.r7.u64 = data + 0xE40 - kStackTop;
          }, true, false },
        { "a large function: a loop, a call and what it leaves in the context", f82000F00,
          [](PPCContext& ctx, uint32_t data, uint32_t turn) {
              ctx.r3.u64 = data + 0x1100; ctx.r4.u64 = 5 + turn; ctx.r5.u64 = Mix(turn + 12); ctx.lr = 0x82006789;
          }, true, false },
        { "setjmp and longjmp in a large function", f82001100, [](PPCContext& ctx, uint32_t data, uint32_t turn) {
              ctx.r3.u64 = kHeap + 0x400; ctx.r4.u64 = data + 0x1400; ctx.r5.u64 = Mix(turn + 13); ctx.lr = 0x82007654;
          }, true, false },
    };
    constexpr uint32_t kTurns = 6;

    Left Run(const Form& form, const Case& one, uint32_t turn, uint32_t index)
    {
        Fill(Mix(index * 64 + turn));
        PPCContext ctx;
        std::memset(&ctx, 0, sizeof(ctx));
        ctx.r1.u64 = kStackTop;
        one.enter(ctx, turn % 2 ? kAperture : kBank, turn);
        form.functions[one.function](ctx, g_base);
        return Leave(ctx);
    }

    std::string Pages(const std::vector<uint32_t>& pages)
    {
        std::string text;
        for (uint32_t page : pages)
        {
            char one[16];
            std::snprintf(one, sizeof(one), "%s%05X", text.empty() ? "" : " ", page);
            text += one;
        }
        return text.empty() ? "none" : text;
    }

    void Functions()
    {
        const Form& written = kForms[0];
        const Form* marked = nullptr;
        for (const Form& form : kForms)
            if (form.bits == kMarks) marked = &form;
        for (uint32_t index = 0; index < sizeof(kCases) / sizeof(kCases[0]); index++)
        {
            const Case& one = kCases[index];
            for (uint32_t turn = 0; turn < kTurns; turn++)
            {
                const bool second = turn % 2;   // the data through the bank's second window
                const Left wanted = Run(written, one, turn, index);
                const Left onSwitch = Run(*marked, one, turn, index);
                Fill(Mix(index * 64 + turn));
                const std::vector<uint8_t> untouched = Piece(kBank);
                for (const Form& form : kForms)
                {
                    const Left left = Run(form, one, turn, index);
                    const std::string where = std::string(one.name) + ", turn " + std::to_string(turn) + ", " + form.name;
                    Check(left.registers == wanted.registers, where + ": the registers are not the written form's");
                    Check(left.stack == wanted.stack, where + ": the stack is not the written form's");
                    Check(left.xma == wanted.xma && left.xmaStores == wanted.xmaStores,
                          where + ": the hardware registers are not the written form's");
                    if ((form.bits & kFolds) && second)
                    {
                        // Folded: what the others leave in the second window is in the first.
                        Check(left.bank == wanted.aperture, where + ": the first window does not hold what the second would");
                        Check(left.aperture == untouched, where + ": the second window was written");
                    }
                    else
                    {
                        Check(left.bank == wanted.bank, where + ": the bank's first window is not the written form's");
                        Check(left.aperture == wanted.aperture, where + ": the bank's second window is not the written form's");
                    }

                    if (!(form.bits & kMarks))
                    {
                        Check(left.cleared.empty(), where + ": a form that is not the Switch's cleared " + Pages(left.cleared));
                        continue;
                    }
                    // The Switch's marks: those of today's form, the second
                    // window's on the first when folded, and with
                    // MW2_STACK_UNMARKED the stack's only where a store is
                    // not through r1.
                    std::vector<uint32_t> expected;
                    bool stackWasMarked = false;
                    for (uint32_t page : onSwitch.cleared)
                    {
                        if (OfTheStack(page))
                        {
                            stackWasMarked = true;
                            if ((form.bits & kStackUnmarked) && !one.stackStillMarked) continue;
                        }
                        else if ((form.bits & kFolds) && page >= kAperture >> 12 && page < (kAperture + kPiece) >> 12)
                            page -= (kAperture - kBank) >> 12;
                        expected.push_back(page);
                    }
                    Check(left.cleared == expected,
                          where + ": cleared " + Pages(left.cleared) + ", expected " + Pages(expected));
                    if (form.bits == kMarks)
                        Check(stackWasMarked == one.writesStack,
                              where + ": the case does not store to the stack as its row says");
                }
            }
        }
    }

    // A flag another thread sets: the waiter reads it again each time round
    // (the label's barrier in the plain form), or never ends.
    void Spins()
    {
        using namespace std::chrono;
        for (const Form& form : kForms)
        {
            Fill(77);
            const uint32_t flag = kBank + 0x1000;
            std::memset(g_base + flag, 0, 8);
            PPCContext ctx;
            std::memset(&ctx, 0, sizeof(ctx));
            ctx.r1.u64 = kStackTop;
            ctx.r3.u64 = flag;
            std::atomic<bool> ended{ false };
            std::thread waiter([&] {
                form.functions[f82000600](ctx, g_base);
                ended.store(true);
            });
            std::this_thread::sleep_for(milliseconds(30));
            const uint32_t answer = __builtin_bswap32(0xC0DE0000u + unsigned(&form - kForms)), set = __builtin_bswap32(1);
            __atomic_store_n(reinterpret_cast<uint32_t*>(g_base + flag + 4), answer, __ATOMIC_SEQ_CST);
            __atomic_store_n(reinterpret_cast<uint32_t*>(g_base + flag), set, __ATOMIC_SEQ_CST);
            const auto until = steady_clock::now() + seconds(20);
            while (!ended.load() && steady_clock::now() < until) std::this_thread::sleep_for(milliseconds(1));
            if (!ended.load())
            {
                // The thread cannot be ended from here, and it holds this frame.
                std::printf("FAILED: %s: the spin never saw the flag another thread set\n", form.name);
                std::fflush(stdout);
                std::_Exit(1);
            }
            waiter.join();
            Check(ctx.r3.u32 == 0xC0DE0000u + unsigned(&form - kForms), std::string(form.name) + ": the spin returned another value");
        }
    }

    void Says()
    {
        for (const Form& form : kForms)
        {
            const int wanted = 1 | (form.bits & kMarks && form.bits & kStackUnmarked ? 2 : 0) | (form.bits & kPlain ? 4 : 0);
            Check(*form.marked == wanted, std::string(form.name) + ": the library says form " + std::to_string(*form.marked) +
                                              ", not " + std::to_string(wanted));
        }
    }
}

extern "C" void mw2_xma_register_store(uint32_t address, uint32_t value) { g_xmaStores.emplace_back(address, value); }

int main()
{
    // All of the guest's space, as the runtime reserves it; only what is
    // touched is ever there.
    void* space = mmap(nullptr, (1ull << 32) + kPiece, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (space == MAP_FAILED)
    {
        std::printf("guest form: no address space for a guest\n");
        return 1;
    }
    g_base = static_cast<uint8_t*>(space);
    Functions();
    Spins();
    Says();
    std::printf("guest form: %zu forms, %d checks, %d failed\n", sizeof(kForms) / sizeof(kForms[0]), g_checks, g_failures);
    return g_failures ? 1 : 0;
}
