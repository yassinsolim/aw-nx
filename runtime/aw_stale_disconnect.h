// Which "disconnect" packets of Advanced Warfare's disc multiplayer are a
// lobby's that was shut down while it loaded, and not the match's host's
// (aw_server.cpp, where the fault is described).
//
// The server's shutdown tells a player that is still connecting to go by a
// packet of its own. When the player is the console's own (its address is
// the loopback) and the console's client is not connecting or connected at
// that moment, nobody reads the packet: it is still in the title's loopback
// queue when the next match loads, and the client takes it for the match's
// server's. Such a packet is remembered by the address it went to, and the
// first disconnect packet that then comes from that address is not the
// match's. An address is forgotten once it has answered for one packet, or a
// minute after it was remembered.
//
// No title's memory is touched here: the rules run on a PC
// (tests/stale_disconnect_test.cpp).
#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace aw::stale_disconnect
{
    constexpr size_t kAddressBytes = 16;        // the title's netadr
    constexpr uint32_t kLoopback = 2;           // its kind (the first word): the console's own player
    constexpr uint32_t kInTheLevel = 5;         // a server's player in the level: told in its stream
    constexpr uint32_t kConnecting = 3;         // the client's state from which it reads such a packet
    constexpr auto kKept = std::chrono::seconds(60);

    using Clock = std::chrono::steady_clock;
    using Address = std::array<uint8_t, kAddressBytes>;

    // A packet the server sends its player (its state, the kind of its
    // address) with this copy's own client in `ownClientState`: is it one
    // nobody will read in time?
    constexpr bool Unread(uint32_t playerState, uint32_t addressKind, uint32_t ownClientState)
    {
        return playerState != kInTheLevel && addressKind == kLoopback && ownClientState < kConnecting;
    }

    class Table
    {
    public:
        void Remember(const Address& address, Clock::time_point now)
        {
            for (Entry& entry : entries_)
            {
                if (entry.waiting && now < entry.until) continue;
                entry.address = address;
                entry.until = now + kKept;
                entry.waiting = true;
                return;
            }
        }

        // A disconnect packet has come from an address the title compares
        // with `same`: is it a remembered one's? That one is then forgotten.
        template<class Same>
        bool Take(Same&& same, Clock::time_point now)
        {
            for (Entry& entry : entries_)
            {
                if (!entry.waiting) continue;
                if (now >= entry.until) { entry.waiting = false; continue; }
                if (!same(entry.address)) continue;
                entry.waiting = false;
                return true;
            }
            return false;
        }

        size_t Waiting(Clock::time_point now) const
        {
            size_t count = 0;
            for (const Entry& entry : entries_) count += entry.waiting && now < entry.until;
            return count;
        }

    private:
        struct Entry
        {
            Address address{};
            Clock::time_point until{};
            bool waiting = false;
        };
        std::array<Entry, 4> entries_{};
    };
}
