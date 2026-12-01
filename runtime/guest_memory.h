#pragma once
#include <cstdint>
#include <cstddef>

// The recompiled code addresses memory as a 32-bit offset from a single host
// base pointer, so the whole guest address space is one reservation.
//
// Layout (guest addresses):
//   0x82000000 .. 0x83F00000   XEX image            (PPC_IMAGE_BASE + PPC_IMAGE_SIZE)
//   0x83F00000 .. +CODE_SIZE*2 function lookup table (see PPC_LOOKUP_FUNC)
//   0x84600000 .. 0xA0000000   general heap         (NtAllocateVirtualMemory)
//   0xA0000000 .. 0xC0000000   "physical" heap      (MmAllocatePhysicalMemoryEx)
//   0xC0000000 .. 0xE0000000   the same memory again, through the second aperture
//
// The physical range is exactly 512 MB -- the console's whole RAM -- because
// the title turns a virtual address into a physical one by masking off the top
// three bits, which only round-trips if the arena does not run past 0xC0000000.
//
// The console reaches that one bank through several address windows, differing
// only in page size and caching: 0xA0000000 and 0xC0000000 are the same bytes
// at the same offset, and the title uses both -- D3D9 hands the command
// processor addresses formed as (address & 0x1FFFFFFF) - 0x40000000 and then
// reads its own structures back through them. So the second window has to be
// the same memory here, aliased rather than translated on access: the
// recompiled code dereferences a guest pointer directly, with nothing to hook.
namespace guest
{
#if defined(COD4_TITLE_MP) || defined(AW_TITLE) || defined(BO3_TITLE)
    // Call of Duty 4's multiplayer image ends at 0x853D0000 and its lookup
    // table 0x5AC988 after that. Advanced Warfare's images end at 0x84D90000
    // (the campaign) and 0x84CB0000 (the multiplayer), with tables of
    // 0xCD2C12 and 0xF0CAB0 bytes after them, the higher ending at 0x85BBCAB0.
    // Black Ops III's multiplayer image ends at 0x84970000 and its table
    // 0x1307D80 after that; the zombies' is smaller.
    inline constexpr uint32_t kHeapBase      = 0x86000000u;
#elif defined(MW3_TITLE)
    // MW3's larger image and lookup table extend past MW2's heap start.
    inline constexpr uint32_t kHeapBase      = 0x85000000u;
#else
    inline constexpr uint32_t kHeapBase      = 0x84600000u;
#endif
    inline constexpr uint32_t kHeapEnd       = 0xA0000000u;
    inline constexpr uint32_t kPhysicalBase  = 0xA0000000u;
    inline constexpr uint32_t kPhysicalEnd   = 0xC0000000u;
    inline constexpr uint32_t kApertureBase  = 0xC0000000u;   // the same memory again

    // Reserves the 4 GiB space and commits the regions above.
    uint8_t* Initialise();
    uint8_t* Base();

    // Used for stacks and late allocations.
    bool Commit(uint32_t address, uint32_t size);
    // From the fault handler: backs a page of the space that is reserved and
    // not yet committed, as Linux does on first touch. Windows only.
    bool CommitOnTouch(const void* hostAddress);

    // The Switch 2 has no second view of the bank. Homebrew there runs under
    // kaiHEN, which ends the process on the calls that would map one
    // (svcMapProcessCodeMemory, svcSetProcessMemoryPermission,
    // svcMapProcessMemory), and no call it does allow maps one memory twice.
    // So the 0xC0000000 window is folded onto 0xA0000000 at every access
    // instead: in the recompiled code (mmio_hook.h, switch/mark_stores.sh)
    // and here, for the runtime's own reads and writes of guest pointers.
#if defined(__SWITCH2__)
    inline constexpr bool kApertureFolded = true;
#else
    inline constexpr bool kApertureFolded = false;
#endif
    inline constexpr uint32_t Fold(uint32_t address)
    {
        if constexpr (!kApertureFolded) return address;
        return address - (uint32_t((address >> 29) == 6u) << 29);
    }

    inline void* Translate(uint32_t address) { return Base() + Fold(address); }
}
