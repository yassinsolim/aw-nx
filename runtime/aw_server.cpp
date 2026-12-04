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
#include "platform.h"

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

#ifdef T_SV_DropClient
#include <atomic>
#include <chrono>

// Why a player was sent away: the title's message for most reasons is one
// sentence ("Lost connection to host") that does not name the reason, and a
// host that is its own only player gets it too. A line for the host's drop,
// with the reason, who asked and how long ago the server last looked for
// silent players (a stall of this program's shows there), and one for the
// reason as the client received it.
namespace
{
    using Clock = std::chrono::steady_clock;
    std::atomic<int64_t> g_lastCheck{ 0 };     // ms on the steady clock, 0 before the first
    std::atomic<int64_t> g_gapBefore{ 0 };     // ms between the last two checks

    int64_t NowMs()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
    }
}

// (): once a server frame.
GUEST_HOOK(T_SV_CheckTimeouts)
{
    const int64_t now = NowMs();
    const int64_t last = g_lastCheck.exchange(now, std::memory_order_relaxed);
    if (last) g_gapBefore.store(now - last, std::memory_order_relaxed);
    GUEST_ORIG(T_SV_CheckTimeouts)(ctx, base);
}

// (client, reason, tell).
GUEST_HOOK(T_SV_DropClient)
{
    const uint32_t state = ctx.r3.u32 ? uint32_t(*GuestPtr<be32>(ctx.r3.u32)) : 0;
    const int64_t last = g_lastCheck.load(std::memory_order_relaxed);
    LOGW("server: a player (state %u) is sent away: \"%s\", asked from %08X; the server looked for silent players %lld ms "
         "ago and %lld ms before that",
         state, ctx.r4.u32 ? reinterpret_cast<const char*>(base + ctx.r4.u32) : "", uint32_t(ctx.lr),
         static_cast<long long>(last ? NowMs() - last : -1),
         static_cast<long long>(g_gapBefore.load(std::memory_order_relaxed)));
    GUEST_ORIG(T_SV_DropClient)(ctx, base);
}

// (reason, ...).
GUEST_HOOK(T_CL_ServerDisconnected)
{
    LOGW("client: the host sent this player away: \"%s\" (from %08X)",
         ctx.r3.u32 ? reinterpret_cast<const char*>(base + ctx.r3.u32) : "", uint32_t(ctx.lr));
    GUEST_ORIG(T_CL_ServerDisconnected)(ctx, base);
}

// (client number, why, label).
GUEST_HOOK(T_SV_FlagDrop)
{
    LOGW("server: player %d is to be sent away, why %u (\"%s\"), asked from %08X", int(int8_t(ctx.r3.u32)), ctx.r4.u32,
         ctx.r5.u32 ? reinterpret_cast<const char*>(base + ctx.r5.u32) : "", uint32_t(ctx.lr));
    GUEST_ORIG(T_SV_FlagDrop)(ctx, base);
}

// (client number, reason).
GUEST_HOOK(T_SV_KickClient)
{
    LOGW("server: player %d is sent away without a drop: \"%s\", asked from %08X", int(int8_t(ctx.r3.u32)),
         ctx.r4.u32 ? reinterpret_cast<const char*>(base + ctx.r4.u32) : "", uint32_t(ctx.lr));
    GUEST_ORIG(T_SV_KickClient)(ctx, base);
}

// (party, tell the host).
GUEST_HOOK(T_Party_Stop)
{
    LOGW("party: %08X ends on this side (tell the host: %u), asked from %08X", ctx.r3.u32, ctx.r4.u32, uint32_t(ctx.lr));
    GUEST_ORIG(T_Party_Stop)(ctx, base);
}

// (address, ...): "%ipa_dis" goes to a party's host.
GUEST_HOOK(T_Party_SendLeave)
{
    LOGW("party: this side tells a host that it leaves, asked from %08X", uint32_t(ctx.lr));
    platform::PrintBacktrace("who left the party");
    GUEST_ORIG(T_Party_SendLeave)(ctx, base);
}

// (): one turn of the title's main loop. A level's load is inside one.
GUEST_HOOK(T_Com_Frame)
{
    const int64_t before = NowMs();
    GUEST_ORIG(T_Com_Frame)(ctx, base);
    const int64_t took = NowMs() - before;
    if (took >= 2000) LOGW("title: one turn of its main loop took %lld ms", static_cast<long long>(took));
}

// Who asks for the server's end, and what the test of sub_82402880 saw.
namespace
{
    bool KillAsked() { return *GuestPtr<uint8_t>(T_DATA_SvKillAsked) != 0; }

    void KillTold(const char* setter, uint32_t from, bool was, PPCContext& ctx, uint8_t* base)
    {
        if (was || !KillAsked()) return;
        const uint32_t word = *GuestPtr<be32>(T_DATA_SvStartState + 748);
        const uint32_t flag = *GuestPtr<uint8_t>(T_DATA_SvStartState + 740);
        PPCContext copy = ctx;
        GUEST_FUNC(T_SV_StartCount)(copy, base);
        LOGW("server: its end was asked for in sub_%s, called from %08X; the word at +748 is %u, the byte at +740 %u, "
             "sub_8240EB80 answers %d", setter, from, word, flag, int(copy.r3.s32));
        platform::PrintBacktrace("who asked for the server's end");
    }
}

#define KILL_SETTER(name)                                    \
    GUEST_HOOK(name)                                         \
    {                                                        \
        const bool was = KillAsked();                        \
        const uint32_t from = uint32_t(ctx.lr);              \
        GUEST_ORIG(name)(ctx, base);                         \
        KillTold(MW2_STR(name), from, was, ctx, base);       \
    }
KILL_SETTER(T_SV_KillSetter1)
KILL_SETTER(T_SV_KillSetter2)
KILL_SETTER(T_SV_KillSetter3)
KILL_SETTER(T_SV_KillSetter4)
KILL_SETTER(T_SV_KillSetter5)
KILL_SETTER(T_SV_KillSetter6)
KILL_SETTER(T_SV_KillSetter7)
KILL_SETTER(T_SV_KillSetter8)
KILL_SETTER(T_SV_KillSetter9)
KILL_SETTER(T_SV_KillSetter10)
KILL_SETTER(T_SV_KillSetter11)
#undef KILL_SETTER

// (): the server's frame; it acts on the request first.
GUEST_HOOK(T_SV_FrameTop)
{
    if (KillAsked())
    {
        const uint32_t reason = *GuestPtr<be32>(T_DATA_SvKillReason);
        LOGW("server: it ends this frame, as asked (reason \"%s\")",
             reason ? reinterpret_cast<const char*>(base + reason) : "");
    }
    GUEST_ORIG(T_SV_FrameTop)(ctx, base);
}

// (reason).
GUEST_HOOK(T_SV_Shutdown)
{
    char states[80] = "";
    const uint32_t count = *GuestPtr<be32>(T_DATA_Svs + 0x207E8C);
    const uint32_t clients = *GuestPtr<be32>(T_DATA_Svs + 0x207E90);
    for (uint32_t i = 0, used = 0; clients && i < count && i < 18 && used + 4 < sizeof states; ++i)
        used += std::snprintf(states + used, sizeof states - used, "%u ", uint32_t(*GuestPtr<be32>(clients + i * 0x77A80)));
    LOGW("server: it shuts down (\"%s\"), asked from %08X; its players' states: %s; this player's own state %u",
         ctx.r3.u32 > 0x82000000u ? reinterpret_cast<const char*>(base + ctx.r3.u32) : "", uint32_t(ctx.lr), states,
         uint32_t(*GuestPtr<be32>(T_DATA_ClientState)));
    platform::PrintBacktrace("who shut the server down");
    GUEST_ORIG(T_SV_Shutdown)(ctx, base);
}

// (client, state, reason).
GUEST_HOOK(T_SV_TellDisconnect)
{
    LOGW("server: a player in state %u is told \"disconnect %s\" (%s); this player's own state %u", ctx.r4.u32,
         ctx.r5.u32 ? reinterpret_cast<const char*>(base + ctx.r5.u32) : "",
         ctx.r4.u32 == 5 ? "in its stream" : "by a packet of its own",
         uint32_t(*GuestPtr<be32>(T_DATA_ClientState)));
    GUEST_ORIG(T_SV_TellDisconnect)(ctx, base);
}

// (local client, from, reason).
GUEST_HOOK(T_CL_DisconnectPacket)
{
    LOGW("client: a disconnect packet arrives (\"%s\") with this player in state %u",
         ctx.r6.u32 ? reinterpret_cast<const char*>(base + ctx.r6.u32) : "",
         uint32_t(*GuestPtr<be32>(T_DATA_ClientState + ctx.r3.u32 * 568)));
    GUEST_ORIG(T_CL_DisconnectPacket)(ctx, base);
}

#endif
