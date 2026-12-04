// The title's memcpy made by the host's (runtime/native_copy.h): which copies
// the host may make, and which pages it then marks written on Horizon
// (runtime/gpu/memory_watch.h). A console is not needed to say so.
//
//   * Ranges that share no byte lie apart; ranges that share one do not, in
//     either order, and a copy of nothing lies apart from anything.
//   * The console's memory seen through its second window (0xC0000000) is the
//     first window's (0xA0000000): the same bytes, so a range in one overlaps
//     the range at the same offset in the other.
//   * A write's pages are those its first and last bytes lie in, and no more:
//     one that ends on a page's last byte does not reach the next, and one at
//     the top of the address space stops there.

// The checks build as Release by default (tests/CMakeLists.txt), which defines
// NDEBUG: without this every assert below would compile to nothing.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "native_copy.h"
#include "gpu/memory_watch.h"

#include <cassert>
#include <cstdio>

using native_copy::Apart;
using native_copy::FirstWindow;
using gpu::watch::PagesOf;

int main()
{
    // ---- ranges apart ---------------------------------------------------------
    assert(Apart(0x90000000u, 0x90000100u, 0x100));       // end to end
    assert(Apart(0x90000100u, 0x90000000u, 0x100));
    assert(!Apart(0x90000000u, 0x900000FFu, 0x100));      // one byte shared
    assert(!Apart(0x900000FFu, 0x90000000u, 0x100));
    assert(!Apart(0x90000000u, 0x90000000u, 1));          // onto itself
    assert(Apart(0x90000000u, 0x90000000u, 0));           // nothing copied
    assert(Apart(0x86000000u, 0x9FFFFFFFu, 0x19FFFFFFu)); // as far apart as the size
    assert(!Apart(0x86000000u, 0x9FFFFFFFu, 0x1A000000u));

    // ---- the bank's two windows ------------------------------------------------
    assert(FirstWindow(0xC0001000u) == 0xA0001000u);
    assert(FirstWindow(0xDFFFFFFFu) == 0xBFFFFFFFu);
    assert(FirstWindow(0xA0001000u) == 0xA0001000u);
    assert(FirstWindow(0xBFFFFFFFu) == 0xBFFFFFFFu);
    assert(FirstWindow(0xE0000000u) == 0xE0000000u);
    assert(FirstWindow(0x82000000u) == 0x82000000u);
    assert(!Apart(0xA0001000u, 0xC0001000u, 16));         // the same bytes
    assert(!Apart(0xC0001008u, 0xA0001000u, 16));         // eight of them shared
    assert(Apart(0xC0001010u, 0xA0001000u, 16));
    assert(Apart(0xC0001000u, 0x90001000u, 16));          // the heap is not the bank

    // ---- the pages a write lies in ----------------------------------------------
    assert(PagesOf(0xA0001000u, 1).first == 0xA0001u && PagesOf(0xA0001000u, 1).last == 0xA0001u);
    assert(PagesOf(0xA0001000u, 4096).last == 0xA0001u);  // to the page's last byte
    assert(PagesOf(0xA0001000u, 4097).last == 0xA0002u);
    assert(PagesOf(0xA0001FFFu, 2).first == 0xA0001u && PagesOf(0xA0001FFFu, 2).last == 0xA0002u);
    assert(PagesOf(0xA0001234u, 0x10000).first == 0xA0001u && PagesOf(0xA0001234u, 0x10000).last == 0xA0011u);
    assert(PagesOf(0xFFFFF000u, 0x2000).last == 0xFFFFFu); // the top of the address space

    std::puts("native copy: all checks passed");
    return 0;
}
