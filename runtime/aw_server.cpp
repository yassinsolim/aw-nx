// How long a match this copy hosts waits for a player it has stopped hearing
// from, in Advanced Warfare's multiplayer.
//
// The title's server drops a player in a match after sv_timeout seconds of
// silence, 10 by default, and one that is still connecting after
// sv_connectTimeout, 40 (SV_CheckTimeouts, title.h). On the console a player's
// main thread goes on sending while a level loads. Here the first frames of a
// level translate and compile every shader the level draws with, on the thread
// that consumes the title's command stream, and the title's main thread waits
// for that thread: a copy joining a match was silent for 6 to 15 seconds on
// Windows, and past the tenth the host sent it away ("Server Disconnected"
// on the loading screen). Whether a join held was a matter of that one stall,
// on the local network as through a relay.
//
// So a host built from this source is as patient with a player in the match
// as the title already is with one connecting. What it costs is that a
// player whose copy died stands in the match that much longer.
#include <ppc_recomp_shared.h>
#include "title.h"
#include "guest.h"
#include "log.h"

#ifdef T_SV_RegisterDvars

// (): registers the server's dvars, once, as the title starts.
GUEST_HOOK(T_SV_RegisterDvars)
{
    GUEST_ORIG(T_SV_RegisterDvars)(ctx, base);
    const uint32_t timeout = *GuestPtr<be32>(T_DATA_SvTimeoutDvar);
    const uint32_t connecting = *GuestPtr<be32>(T_DATA_SvConnectTimeoutDvar);
    if (!timeout || !connecting) return;
    be32& seconds = *GuestPtr<be32>(timeout + T_DVAR_INTEGER);
    const uint32_t patient = *GuestPtr<be32>(connecting + T_DVAR_INTEGER);
    if (seconds >= patient) return;
    LOGI("server: a player in a match this copy hosts may be silent for %u seconds, not %u", patient,
         uint32_t(seconds));
    seconds = patient;
}

#endif

#ifdef T_SV_TellDisconnect
#include <chrono>
#include <cstring>

// "Lost connection to host" as a match loads, on the console that hosts it.
//
// Back from a match the lobby's menu is up before the lobby's own level is:
// its server starts some seconds later and the player connects to it. Start
// Game in those seconds shuts that server down while its one player is still
// connecting, after the player's own client has let go of it, and the server
// tells such a player to go by a packet (title.h). Nobody reads the packet
// then: the client takes one only while it is connecting or connected. It
// waits in the title's loopback queue until the client next reads, which is
// in the match's load, connecting to the match's server at the same address,
// and the client takes it for that server's: Com_Error, "Lost connection to
// host", and the menus again. On the Switch the lobby's level is up 8 to 20
// seconds after a match ends, and Start Game inside that did it every time
// (3 Dec, eight launches of the disc's multiplayer).
//
// So a packet this copy's server sent to the console's own player while
// this copy's own client was not connecting or connected is remembered by
// the address it went to, and the first disconnect packet that then arrives
// from that address is dropped. It is forgotten once it has dropped one, or
// after a minute: a packet the loopback queue still holds is read at the
// next load. Another console's host never has that address, so no packet of
// a host this copy has joined is dropped.
namespace
{
    using StaleClock = std::chrono::steady_clock;
    constexpr size_t kAddressBytes = 16;
    constexpr auto kStaleFor = std::chrono::seconds(60);

    // The title's main thread runs its server and its client: no lock.
    struct Stale
    {
        uint8_t address[kAddressBytes];
        StaleClock::time_point until;
        bool waiting = false;
    };
    Stale g_stale[4];

    uint32_t OwnClientState(uint32_t localClient)
    {
        return *GuestPtr<be32>(T_DATA_ClientState + localClient * T_CLIENT_STATE_STRIDE);
    }
}

// (client, its state, reason).
GUEST_HOOK(T_SV_TellDisconnect)
{
    if (ctx.r3.u32 && ctx.r4.u32 != 5 && OwnClientState(0) < 3 &&
        *GuestPtr<be32>(ctx.r3.u32 + T_SV_CLIENT_ADDRESS) == T_NETADR_LOOPBACK)
    {
        const auto now = StaleClock::now();
        for (Stale& stale : g_stale)
        {
            if (stale.waiting && now < stale.until) continue;
            std::memcpy(stale.address, GuestPtr<uint8_t>(ctx.r3.u32 + T_SV_CLIENT_ADDRESS), kAddressBytes);
            stale.until = now + kStaleFor;
            stale.waiting = true;
            break;
        }
    }
    GUEST_ORIG(T_SV_TellDisconnect)(ctx, base);
}

// (local client, from, reason).
GUEST_HOOK(T_CL_DisconnectPacket)
{
    const auto now = StaleClock::now();
    const uint32_t sp = ctx.r1.u32;
    for (Stale& stale : g_stale)
    {
        if (!stale.waiting) continue;
        if (now >= stale.until) { stale.waiting = false; continue; }
        if (sp < 0x1000) break;
        // The two addresses below the stack, for the title's own comparison.
        const uint32_t from = (sp - 0x100) & ~0xFu;
        const uint32_t sent = from + kAddressBytes;
        *GuestPtr<be64>(from) = ctx.r4.u64;
        *GuestPtr<be64>(from + 8) = ctx.r5.u64;
        std::memcpy(GuestPtr<uint8_t>(sent), stale.address, kAddressBytes);
        PPCContext compare = ctx;
        compare.r1.u64 = (sp - 0x200) & ~0xFull;
        compare.r3.u64 = from;
        compare.r4.u64 = sent;
        GUEST_FUNC(T_NET_CompareAdr)(compare, base);
        if (compare.r3.u32 != 0) continue;
        stale.waiting = false;
        LOGI("client: a lobby that was shut down while it loaded told its player to go; the packet came now (\"%s\", "
             "this player in state %u) and is not the match's: dropped",
             ctx.r6.u32 ? reinterpret_cast<const char*>(base + ctx.r6.u32) : "", OwnClientState(ctx.r3.u32));
        return;
    }
    GUEST_ORIG(T_CL_DisconnectPacket)(ctx, base);
}

#endif
