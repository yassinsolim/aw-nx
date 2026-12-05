// Feeds text into IW4's own console command buffer: the shortest path to a
// level, or to any setting, is to queue the command the menu would have
// queued.
//
//   MW2_CONSOLE="30:map af_caves"          one command, at 30 seconds
//   MW2_CONSOLE="30:map af_caves;45:god"   several, separated by ';'
//
// The time is wall-clock seconds since the runtime started, the same clock
// MW2_INPUT_SCRIPT uses, so the two can be interleaved.
//
// Cbuf_AddText copies the text, so the string only has to survive the call. It
// goes just below the guest stack pointer of whichever thread is pumping --
// memory below r1 belongs to nobody -- with the call made at a stack pointer
// pushed past it, so the callee's own frame cannot reach it.
#include <ppc_recomp_shared.h>
#include "title.h"
#include "guest.h"
#include "log.h"
#include "console.h"
#include "achievements.h"
#include "console_queue.h"
#include "bots.h"
#include "diagnostics.h"
#include "dvar_log.h"
#include "match_options.h"

#include <cstring>
#include <string>

void console::Pump(PPCContext& ctx, uint8_t* base)
{
#ifdef T_ClientEndFrame
    match_options::Frame(base);
#endif
    std::string text;
    bool placing = false;
    if (!Take(text, placing)) return;

    // Cbuf_AddText wants a newline-terminated line, the way a .cfg supplies it.
    if (text.back() != '\n') text += '\n';
    if (text.size() > 192) { LOGW("console: \"%s\" is too long", text.c_str()); return; }

    // The runtime's own, which the title has no command for (achievements.h):
    // what the title itself sends when it has earned one, to XAM, in guest
    // memory below the stack as the commands below are.
    if (uint32_t id = 0; achievements::ConsoleLine(text.c_str(), id))
    {
        const uint32_t at = ctx.r1.u32;
        if (!id) { LOGW("console: achievement wants an id (achievement 192)"); return; }
        if (at < 0x1000) { LOGW("console: no guest stack to borrow"); return; }
        const uint32_t block = (at - 0x100) & ~0xFu;
        PPC_STORE_U32(block, 1);             // { count, list }
        PPC_STORE_U32(block + 4, block + 16);
        PPC_STORE_U32(block + 16, 0);        // the list: { player 0, id }
        PPC_STORE_U32(block + 20, id);
        const PPCContext saved = ctx;
        ctx.r1.u64 = (at - 0x200) & ~0xFull;
        ctx.r3.u64 = 0xFB;                   // the XGI app
        ctx.r4.u64 = 0x000B0008;             // XUserWriteAchievements
        ctx.r5.u64 = 0;                      // no overlapped: it is answered here
        ctx.r6.u64 = block;
        ctx.r7.u64 = 8;
        __imp__XMsgStartIORequest(ctx, base);
        LOGI("console: achievement %u sent as the title sends it: XAM answered %u", id, ctx.r3.u32);
        ctx = saved;
        return;
    }

    const uint32_t sp = ctx.r1.u32;
    if (sp < 0x1000) { LOGW("console: no guest stack to borrow"); return; }

    const uint32_t scratch = (sp - 0x100) & ~0xFu;
    std::memcpy(base + scratch, text.c_str(), text.size() + 1);

#ifdef T_Cbuf_AddText
    const PPCContext saved = ctx;
    ctx.r1.u64 = (sp - 0x200) & ~0xFull;
    ctx.r3.u64 = 0;                         // localClientNum
    ctx.r4.u64 = scratch;
    GUEST_FUNC(T_Cbuf_AddText)(ctx, base);
    ctx = saved;
#else
    // The title's Cbuf_AddText is not enabled (title.h), so there is no queue to feed.
    LOGW("console: no command queue for the %s", MW2_TITLE_NAME);
    return;
#endif

    if (placing) return;
    LOGI("console: queued \"%.*s\" at %.2f s", int(text.size()) - 1, text.c_str(), Elapsed());
    dvar_log::ConsoleRan();
}

// Cbuf_AddText(localClientNum, text): what the menus and the title's own code
// queue for the console; MW2_TRACE_CBUF shows the commands a menu runs. The
// `bots` and `match` lines are the runtime's own (bots.cpp, aw_bots.cpp,
// match_options.cpp) and never reach the title, which has no such commands;
// whatever queued one -- MW2_CONSOLE, a key, the app's console entry -- comes
// through here. Only a title that has bots is hooked here: the others'
// Cbuf_AddText is engine_log.cpp's to trace.
#if (defined(T_SV_BotUserMoves) || defined(T_MatchRules_BotDefaults)) && defined(T_Cbuf_AddText)
GUEST_HOOK(T_Cbuf_AddText)
{
    if (ctx.r4.u32) {
        const char* text = reinterpret_cast<const char*>(base + ctx.r4.u32);
        static const bool traced = diag::Flag("MW2_TRACE_CBUF");
        if (traced) LOGI("cbuf(%u): %s", ctx.r3.u32, text);
        if (bots::ConsoleLine(text)) return;
#ifdef T_ClientEndFrame
        if (match_options::ConsoleLine(text)) return;
#endif
    }
    GUEST_ORIG(T_Cbuf_AddText)(ctx, base);
}
#endif

// Black Ops III has no bots of the runtime's and is built as Modern Warfare 3
// is, whose Cbuf_AddText engine_log.cpp leaves alone: its menus' commands
// are traced here.
#if defined(BO3_TITLE) && defined(T_Cbuf_AddText)
GUEST_HOOK(T_Cbuf_AddText)
{
    static const bool traced = diag::Flag("MW2_TRACE_CBUF");
    if (traced && ctx.r4.u32) LOGI("cbuf(%u): %s", ctx.r3.u32, reinterpret_cast<const char*>(base + ctx.r4.u32));
    GUEST_ORIG(T_Cbuf_AddText)(ctx, base);
}
#endif

// The Switch 2's Switch button layout (the launcher's Button layout, its
// default): the gamepad layout the player picked in the title's options, with
// A and B, and X and Y, swapped -- in play only. The menus answer the buttons
// by their letters whatever the bindings are, so the swap is of the bindings:
// each time the title puts a layout into effect (title.h's
// T_Gamepad_ApplyConfig, at the profile's load and at each change), its own
// bind_swap exchanges the two buttons' bindings, run as the layout itself was.
// MW2_BUTTONS=letters (the launcher's Default) leaves the layout as it is.
#if defined(MW2_SWITCH2) && defined(T_Gamepad_ApplyConfig) && defined(T_Cmd_ExecuteSingleCommand)
#include <algorithm>
#include <cstdlib>
#include <ppc_config.h>
namespace
{
    bool SwitchLayout()
    {
        static const bool on = [] {
            const char* layout = std::getenv("MW2_BUTTONS");
            return !layout || std::strcmp(layout, "letters") != 0;
        }();
        return on;
    }
}

GUEST_HOOK(T_Gamepad_ApplyConfig)
{
    const uint32_t controller = ctx.r3.u32, sp = ctx.r1.u32;
    GUEST_ORIG(T_Gamepad_ApplyConfig)(ctx, base);
    if (!SwitchLayout() || sp < 0x1000) return;
    const PPCContext saved = ctx;
    for (const char* line : { "bind_swap BUTTON_A BUTTON_B", "bind_swap BUTTON_X BUTTON_Y" })
    {
        const uint32_t scratch = (sp - 0x100) & ~0xFu;
        std::memcpy(base + scratch, line, std::strlen(line) + 1);
        ctx = saved;
        ctx.r1.u64 = (sp - 0x200) & ~0xFull;
        ctx.r3.u64 = 0;              // localClientNum
        ctx.r4.u64 = controller;
        ctx.r5.u64 = scratch;
        GUEST_FUNC(T_Cmd_ExecuteSingleCommand)(ctx, base);
    }
    ctx = saved;
    LOGI("buttons: the Switch layout: A and B, X and Y swapped in play (controller %u)", controller);
}

// And the prompts. A button is named by the title's Key_KeynumToString (key,
// translate): its shown name (translate: KEY_BUTTON_A, drawn as its glyph) or
// its name (0: BUTTON_A). The prompts drawn from the shown name -- picking up a
// weapon, vaulting -- name the key the command is bound to, so with the
// bindings swapped they already name the Switch button pressed. The ones drawn
// from the name -- the reload on the weapon, the exo suit's descent in the
// campaign's first mission -- name the key of the game's layout, so they ask
// here for the other button of each pair (keys 1 to 4 are BUTTON_A, _B, _X and
// _Y) and name the Switch button pressed too. Bindings and configurations are
// read through Key_StringToKeynum, which is not touched. Only the campaign's
// is hooked: the multiplayer's (title update 17's sub_825B4338, the disc's
// sub_82604370) gives shown names alone.
#if defined(T_Key_KeynumToString)
GUEST_HOOK(T_Key_KeynumToString)
{
    if (SwitchLayout())
    {
        static constexpr uint32_t kOther[5] = { 0, 2, 1, 4, 3 };
        if (ctx.r4.u32 == 0 && ctx.r3.u32 >= 1 && ctx.r3.u32 <= 4) ctx.r3.u64 = kOther[ctx.r3.u32];
    }
    GUEST_ORIG(T_Key_KeynumToString)(ctx, base);
}
#endif
#endif
