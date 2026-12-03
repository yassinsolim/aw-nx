// The Switch's zone of large pieces (runtime/switch/heap_zone.h): the rules
// alone, on a PC. The zone touches no memory, so its arena here is a range of
// numbers. What a console showed and these rules are for (3 Dec 2026): seven
// levels into one launch 400 MB of the heap were free in no piece over 2 MB.
//
//   * Pieces come from the arena's end downwards, in whole 64 KB granules, at
//     the alignment asked for.
//   * The hole a piece leaves takes the next piece of its size: a texture
//     cache's 16 MB block goes where the last one was.
//   * The smallest free run that fits is taken, and the highest of those, so
//     the large runs and the low ones are kept.
//   * A run given back is one with its free neighbours, and the zone's lowest
//     free granules are given back to malloc at once: the boundary rises.
//   * The zone grows down only as far as malloc's own end, and a refusal
//     changes nothing.
//   * A session's churn -- blocks, stacks, small blocks, a save's copy, the
//     guest's chunks -- leaves a 16 MB piece to be had whenever 16 MB and a
//     quarter of the zone are free.
#include "switch/heap_zone.h"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace
{
    using heap::Zone;
    constexpr size_t kMB = size_t(1) << 20;
    constexpr size_t kG = Zone::kGranule;
    constexpr uintptr_t kBase = 0x40000000;
    constexpr uintptr_t kEnd = kBase + 1024 * kMB;

    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::printf("FAILED: %s\n", what.c_str());
    }

    uintptr_t At(void* piece) { return uintptr_t(piece); }

    // The runs tile the zone, no two free ones touch, the lowest is in use,
    // and the sums are the zone's own.
    bool Sound(const Zone& zone)
    {
        uintptr_t at = zone.Boundary();
        size_t used = 0, free = 0;
        bool freeBefore = false, first = true, ok = true;
        zone.Runs([&](uintptr_t address, size_t bytes, bool inUse) {
            if (address != at || !bytes || bytes % kG) ok = false;
            if (first && !inUse) ok = false;
            if (!inUse && freeBefore) ok = false;
            first = false;
            freeBefore = !inUse;
            (inUse ? used : free) += bytes;
            at += bytes;
        });
        return ok && at == zone.End() && used == zone.UsedBytes() && free == zone.FreeBytes();
    }

    std::unique_ptr<Zone> Fresh()
    {
        auto zone = std::make_unique<Zone>();
        zone->Start(kBase, kEnd);
        return zone;
    }

    void Places()
    {
        auto zone = Fresh();
        Check(zone->Boundary() == kEnd && !zone->UsedBytes() && !zone->FreeBytes(), "an empty zone holds nothing");
        void* a = zone->Allocate(16 * kMB, 0x10000, kBase);
        Check(At(a) == kEnd - 16 * kMB && zone->Boundary() == At(a), "the first piece is at the arena's end");
        void* b = zone->Allocate(8 * kMB, 0x1000, kBase);
        Check(At(b) == At(a) - 8 * kMB && zone->Boundary() == At(b), "the next one below it");
        void* c = zone->Allocate(kMB + 1, 16, kBase);
        Check(zone->SizeOf(c) == kMB + kG && At(c) % kG == 0, "a piece is whole granules");
        void* d = zone->Allocate(2 * kMB, 2 * kMB, kBase);
        Check(d && At(d) % (2 * kMB) == 0 && zone->SizeOf(d) == 2 * kMB, "at the alignment asked for");
        Check(zone->Owns(a) && zone->Owns(d) && !zone->Owns(reinterpret_cast<void*>(zone->Boundary() - 1)) &&
                  !zone->Owns(reinterpret_cast<void*>(kEnd)),
              "it owns what lies from its boundary to the arena's end");
        Check(zone->SizeOf(reinterpret_cast<void*>(At(a) + kG)) == 0 &&
                  zone->Free(reinterpret_cast<void*>(At(a) + kG)) == 0 &&
                  zone->Free(reinterpret_cast<void*>(At(a) + 5)) == 0,
              "an address inside a piece is not a piece");
        Check(Sound(*zone), "the runs tile the zone");
    }

    void Holes()
    {
        auto zone = Fresh();
        void* blocks[6];
        for (void*& block : blocks) block = zone->Allocate(16 * kMB, 0x10000, kBase);
        const uintptr_t boundary = zone->Boundary();
        const uintptr_t hole = At(blocks[2]);
        Check(zone->Free(blocks[2]) == 16 * kMB && zone->FreeBytes() == 16 * kMB && zone->Boundary() == boundary,
              "a block given back is a hole of its size");
        void* again = zone->Allocate(16 * kMB, 0x10000, kBase);
        Check(At(again) == hole && zone->Boundary() == boundary && !zone->FreeBytes(),
              "the hole a 16 MB block left takes the next 16 MB block");
        zone->Free(again);
        zone->Free(blocks[4]);
        void* small = zone->Allocate(4 * kMB, 0x10000, kBase);
        Check(At(small) + 4 * kMB == hole + 16 * kMB,
              "of two holes of a size the higher is taken, and the piece goes to its high end");
        void* eight = zone->Allocate(8 * kMB, 0x10000, kBase);
        Check(zone->Boundary() == boundary && eight, "and the next one into a hole as well, not below the zone");
        // Two holes of 16 and one of 4 between pieces: the 4 takes the 4.
        auto fits = Fresh();
        void* p[7];
        const size_t sizes[7] = { 16 * kMB, kMB, 4 * kMB, kMB, 16 * kMB, kMB, 16 * kMB };
        for (int i = 0; i < 7; i++) p[i] = fits->Allocate(sizes[i], 0x10000, kBase);
        fits->Free(p[0]);
        fits->Free(p[2]);
        fits->Free(p[4]);
        void* four = fits->Allocate(4 * kMB, 0x10000, kBase);
        Check(At(four) == At(p[2]), "the smallest run that fits is taken, the large ones are kept");
        void* sixteen = fits->Allocate(16 * kMB, 0x10000, kBase);
        Check(At(sixteen) == At(p[0]), "of two runs of a size, the higher");
        Check(Sound(*zone) && Sound(*fits), "the runs tile the zone");
    }

    void GivesBack()
    {
        auto zone = Fresh();
        void* a = zone->Allocate(16 * kMB, 0x10000, kBase);
        void* b = zone->Allocate(16 * kMB, 0x10000, kBase);
        void* c = zone->Allocate(16 * kMB, 0x10000, kBase);
        zone->Free(b);
        Check(zone->Boundary() == At(c) && zone->FreeBytes() == 16 * kMB, "a hole above the lowest piece stays the zone's");
        zone->Free(c);
        Check(zone->Boundary() == At(a) && !zone->FreeBytes(),
              "the lowest piece given back takes the free run above it along: the boundary rises to the next piece");
        zone->Free(a);
        Check(zone->Boundary() == kEnd && !zone->UsedBytes(), "an emptied zone is the arena's end again");
        Check(Sound(*zone), "the runs tile the zone");
    }

    void Floor()
    {
        auto zone = Fresh();
        void* a = zone->Allocate(64 * kMB, 0x10000, kBase);
        const uintptr_t floor = At(a) - 10 * kMB;   // malloc's own end
        const uintptr_t boundary = zone->Boundary();
        Check(!zone->Allocate(16 * kMB, 0x10000, floor) && zone->Boundary() == boundary && Sound(*zone),
              "the zone does not grow below malloc's end, and a refusal changes nothing");
        void* b = zone->Allocate(10 * kMB, 0x10000, floor);
        Check(b && At(b) == floor, "it grows down to it");
        Check(!zone->Allocate(kG, 16, floor), "and no further");
        Check(!zone->Allocate(2048 * kMB, 16, kBase), "nor past the arena's start");
        // malloc(-1): a size whose rounding to granules wraps to none. With a
        // free run inside and without one.
        {
            auto wrapped = Fresh();
            void* first = wrapped->Allocate(16 * kMB, 16, kBase);
            void* hole = wrapped->Allocate(4 * kMB, 16, kBase);
            void* low = wrapped->Allocate(4 * kMB, 16, kBase);
            for (const size_t bytes : { SIZE_MAX, SIZE_MAX - 65534, SIZE_MAX - 65535, size_t(1) << 63 })
                Check(!wrapped->Allocate(bytes, 16, kBase) && Sound(*wrapped) && wrapped->SizeOf(low) == 4 * kMB,
                      "a size past all memory is refused and changes nothing, with no free run inside");
            wrapped->Free(hole);
            for (const size_t bytes : { SIZE_MAX, SIZE_MAX - 65534, SIZE_MAX - 65535, size_t(1) << 63 })
                Check(!wrapped->Allocate(bytes, 16, kBase) && Sound(*wrapped) && wrapped->SizeOf(first) == 16 * kMB &&
                          wrapped->LargestFree() == 4 * kMB,
                      "and with one");
        }
        zone->Free(a);
        void* c = zone->Allocate(48 * kMB, 0x10000, floor);
        Check(c && At(c) > At(b), "what is free inside it is still given");
        // A large alignment while growing: the gap above it is the zone's.
        auto aligned = Fresh();
        aligned->Allocate(kMB, 16, kBase);
        void* chunk = aligned->Allocate(2 * kMB, 2 * kMB, kBase);
        Check(At(chunk) % (2 * kMB) == 0 && aligned->Boundary() == At(chunk) && Sound(*aligned) &&
                  aligned->FreeBytes() == kEnd - kMB - At(chunk) - 2 * kMB,
              "a piece aligned below the zone leaves the gap above it free");
    }

    // An evening on the console, as the census counted it: 16 MB blocks, 4 MB
    // small blocks and 8 MB stacks that come and go, 2 MB chunks and targets
    // that stay, and a save's copy of 150 to 220 MB now and then.
    void Evening()
    {
        auto zone = Fresh();
        std::mt19937 random(20261203);
        struct Piece { void* at; size_t bytes; };
        std::vector<Piece> coming, staying;
        const size_t sizes[] = { 16 * kMB, 16 * kMB, 16 * kMB, 4 * kMB, 4 * kMB, 8 * kMB, kMB, 3 * kMB / 2, 24 * kMB };
        bool sound = true, sixteen = true;
        size_t refused = 0;
        for (int step = 0; step < 60000; step++)
        {
            const uint32_t roll = random() % 100;
            if (roll < 46 && zone->UsedBytes() < 560 * kMB)
            {
                const size_t bytes = sizes[random() % std::size(sizes)];
                if (void* at = zone->Allocate(bytes, 0x10000, kBase)) coming.push_back({ at, bytes });
                else refused++;
            }
            else if (roll < 50 && staying.size() < 120)
            {
                if (void* at = zone->Allocate(2 * kMB, 2 * kMB, kBase)) staying.push_back({ at, 2 * kMB });
            }
            else if (roll < 51)
            {
                const size_t bytes = (150 + random() % 70) * kMB;
                if (void* at = zone->Allocate(bytes, 16, kBase))
                {
                    sound = sound && zone->Free(at) == (bytes + kG - 1) / kG * kG;
                }
            }
            else if (!coming.empty())
            {
                const size_t which = random() % coming.size();
                sound = sound && zone->Free(coming[which].at) == coming[which].bytes;
                coming[which] = coming.back();
                coming.pop_back();
            }
            if (step % 500 == 0) sound = sound && Sound(*zone);
            // 16 MB in one piece whenever that much and a quarter of the zone are free.
            const size_t inside = zone->FreeBytes(), below = zone->Boundary() - kBase;
            if (inside + below >= 16 * kMB && inside + below >= (kEnd - kBase) / 4)
                sixteen = sixteen && (zone->LargestFree() >= 16 * kMB || below >= 16 * kMB);
        }
        Check(sound, "sixty thousand steps of an evening keep the zone's runs and sums sound");
        Check(sixteen, "and a 16 MB piece is there whenever 16 MB and a quarter of the zone are free");
        Check(refused == 0, "nothing of that evening is refused");
        for (const Piece& piece : coming) zone->Free(piece.at);
        for (const Piece& piece : staying) zone->Free(piece.at);
        Check(zone->Boundary() == kEnd && !zone->UsedBytes() && !zone->FreeBytes(),
              "with everything given back the zone is empty");
    }
}

int main()
{
    Places();
    Holes();
    GivesBack();
    Floor();
    Evening();
    std::printf("heap zone: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
