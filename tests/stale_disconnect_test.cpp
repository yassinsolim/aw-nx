// Advanced Warfare's disc multiplayer: which disconnect packets are a dead
// lobby's (runtime/aw_stale_disconnect.h), checked on a PC with addresses made
// of sixteen bytes and a clock made of seconds.
//
//   * Only a packet to the console's own player (address kind 2), still
//     connecting (not state 5), sent while this copy's own client is below
//     state 3, is one nobody reads.
//   * A remembered address answers for one packet and is then forgotten.
//   * It is forgotten a minute after it was remembered, packet or no packet.
//   * Another address's packet is the match's: never taken.

// The checks build as Release by default (tests/CMakeLists.txt), which defines
// NDEBUG: without this every assert below would compile to nothing.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "aw_stale_disconnect.h"

#include <cassert>
#include <cstdio>

using namespace aw::stale_disconnect;

namespace
{
    Address Of(uint32_t kind, uint8_t last)
    {
        Address address{};
        address[3] = uint8_t(kind);      // the kind, big-endian, is the first word
        address[15] = last;
        return address;
    }

    auto SameAs(const Address& from)
    {
        return [from](const Address& remembered) { return remembered == from; };
    }
}

int main()
{
    // ---- which packets nobody reads -----------------------------------------
    assert(Unread(3, kLoopback, 0));          // the fault: a lobby's player still connecting, the client let go
    assert(Unread(2, kLoopback, 2));
    assert(Unread(4, kLoopback, 1));
    assert(!Unread(5, kLoopback, 0));         // in the level: told in its stream, no packet
    assert(!Unread(3, 4, 0));                 // another console's player: its packet is read there
    assert(!Unread(3, 0, 0));
    assert(!Unread(3, kLoopback, 3));         // this copy's client is connecting: it reads the packet now
    assert(!Unread(3, kLoopback, 6));
    assert(!Unread(3, kLoopback, 11));

    const Clock::time_point t0{};
    const auto s = [&](int seconds) { return t0 + std::chrono::seconds(seconds); };
    const Address own = Of(kLoopback, 0), other = Of(4, 9);

    // ---- one packet, then forgotten -----------------------------------------
    {
        Table table;
        assert(!table.Take(SameAs(own), s(0)));           // nothing remembered: every packet is the title's
        table.Remember(own, s(0));
        assert(table.Waiting(s(1)) == 1);
        assert(!table.Take(SameAs(other), s(5)));         // a host's on another console
        assert(table.Waiting(s(5)) == 1);                 // ... and the remembered one stays
        assert(table.Take(SameAs(own), s(12)));           // the dead lobby's, in the match's load
        assert(table.Waiting(s(12)) == 0);
        assert(!table.Take(SameAs(own), s(13)));          // a second one is the match's own: the host ended it
    }

    // ---- a minute ------------------------------------------------------------
    {
        Table table;
        table.Remember(own, s(0));
        assert(table.Take(SameAs(own), s(59)));
        table.Remember(own, s(100));
        assert(table.Waiting(s(159)) == 1);
        assert(table.Waiting(s(160)) == 0);
        assert(!table.Take(SameAs(own), s(160)));         // too old: a packet now is not that lobby's
        assert(!table.Take(SameAs(own), s(161)));
    }

    // ---- two lobbies shut down while they loaded, one packet each -------------
    {
        Table table;
        table.Remember(own, s(0));
        table.Remember(own, s(10));
        assert(table.Waiting(s(11)) == 2);
        assert(table.Take(SameAs(own), s(20)));
        assert(table.Take(SameAs(own), s(21)));
        assert(!table.Take(SameAs(own), s(22)));
    }

    // ---- the table is four long; an old entry's place is taken ---------------
    {
        Table table;
        for (int i = 0; i < 6; ++i) table.Remember(own, s(i));
        assert(table.Waiting(s(6)) == 4);
        for (int i = 0; i < 4; ++i) assert(table.Take(SameAs(own), s(7)));
        assert(!table.Take(SameAs(own), s(7)));
        table.Remember(own, s(0));
        table.Remember(other, s(61));                     // the first has run out: its place
        assert(table.Waiting(s(62)) == 1);
        assert(!table.Take(SameAs(own), s(62)));
        assert(table.Take(SameAs(other), s(62)));
    }

    std::puts("stale disconnect: all checks passed");
    return 0;
}
