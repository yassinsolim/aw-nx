// horizon::input: the Joy-Con and Pro Controllers, as the title's XInput pads.
//
// The face buttons go by their letters, so the button a prompt names is the one
// with that letter: A confirms and B goes back, as in the system's menus and the
// launcher. MW2_BUTTONS=positions has them go by where they are instead, the
// Switch's B where the 360's A is. User 0 is the console in handheld and the
// first player's controller together, and always connected: a title told its
// first pad is gone stops on a "reconnect your controller" screen and waits there.
#include "horizon.h"

#include <switch.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace
{
    std::once_flag g_once;
    std::mutex g_lock;
    PadState g_pads[4];

    // What was last sent to each user's motors, so an unchanged speed is not
    // sent again every frame.
    uint32_t g_rumbleSent[4] = { ~0u, ~0u, ~0u, ~0u };

    bool g_byPosition = false;

    void Start()
    {
        const char* layout = std::getenv("MW2_BUTTONS");
        // The Switch 2's Switch layout (its default) is not made here: the
        // menus keep the letters, and the title's gameplay bindings are
        // swapped instead (console.cpp's ButtonLayout).
        g_byPosition = layout && std::strcmp(layout, "positions") == 0;
        padConfigureInput(4, HidNpadStyleSet_NpadStandard);
        padInitialize(&g_pads[0], HidNpadIdType_No1, HidNpadIdType_Handheld);
        padInitialize(&g_pads[1], HidNpadIdType_No2);
        padInitialize(&g_pads[2], HidNpadIdType_No3);
        padInitialize(&g_pads[3], HidNpadIdType_No4);
        horizon::input::StartGyro();
    }

    uint16_t Buttons(u64 held)
    {
        struct Map { u64 from; uint16_t to; };
        static constexpr Map kMap[] = {
            { HidNpadButton_Up,     0x0001 }, { HidNpadButton_Down,   0x0002 },
            { HidNpadButton_Left,   0x0004 }, { HidNpadButton_Right,  0x0008 },
            { HidNpadButton_Plus,   0x0010 }, { HidNpadButton_Minus,  0x0020 },
            { HidNpadButton_StickL, 0x0040 }, { HidNpadButton_StickR, 0x0080 },
            { HidNpadButton_L,      0x0100 }, { HidNpadButton_R,      0x0200 },
        };
        static constexpr Map kByLetter[] = {
            { HidNpadButton_A, 0x1000 }, { HidNpadButton_B, 0x2000 },
            { HidNpadButton_X, 0x4000 }, { HidNpadButton_Y, 0x8000 },
        };
        static constexpr Map kByPosition[] = {
            { HidNpadButton_B, 0x1000 }, { HidNpadButton_A, 0x2000 },
            { HidNpadButton_Y, 0x4000 }, { HidNpadButton_X, 0x8000 },
        };
        uint16_t buttons = 0;
        for (const Map& m : kMap)
            if (held & m.from) buttons |= m.to;
        for (const Map& m : g_byPosition ? kByPosition : kByLetter)
            if (held & m.from) buttons |= m.to;
        return buttons;
    }

    int16_t Axis(s32 value) { return int16_t(std::clamp<s32>(value, -32767, 32767)); }

    // The id of the controller a user's motors are on, and how many it has.
    bool Motors(uint32_t user, HidNpadIdType& id, u32& style)
    {
        if (user == 0)
        {
            const u32 handheld = hidGetNpadStyleSet(HidNpadIdType_Handheld);
            if (handheld & HidNpadStyleTag_NpadHandheld) { id = HidNpadIdType_Handheld; style = HidNpadStyleTag_NpadHandheld; return true; }
        }
        id = HidNpadIdType(HidNpadIdType_No1 + user);
        const u32 styles = hidGetNpadStyleSet(id);
        for (u32 tag : { u32(HidNpadStyleTag_NpadFullKey), u32(HidNpadStyleTag_NpadJoyDual),
                         u32(HidNpadStyleTag_NpadJoyLeft), u32(HidNpadStyleTag_NpadJoyRight) })
            if (styles & tag) { style = tag; return true; }
        return false;
    }
}

bool horizon::input::Poll(uint32_t user, Pad& out)
{
    if (user >= 4) return false;
    std::call_once(g_once, Start);
    std::lock_guard g(g_lock);
    PadState& pad = g_pads[user];
    padUpdate(&pad);
    if (user != 0 && !padIsConnected(&pad)) return false;
    const u64 held = padGetButtons(&pad);
    const HidAnalogStickState left = padGetStickPos(&pad, 0), right = padGetStickPos(&pad, 1);
    out = Pad{};
    out.buttons = Buttons(held);
    out.leftTrigger = (held & HidNpadButton_ZL) ? 255 : 0;
    out.rightTrigger = (held & HidNpadButton_ZR) ? 255 : 0;
    out.leftX = Axis(left.x);
    out.leftY = Axis(left.y);
    out.rightX = Axis(right.x);
    out.rightY = Axis(right.y);
    return true;
}

bool horizon::input::Connected(uint32_t user)
{
    if (user >= 4) return false;
    if (user == 0) return true;
    std::call_once(g_once, Start);
    std::lock_guard g(g_lock);
    padUpdate(&g_pads[user]);
    return padIsConnected(&g_pads[user]);
}

void horizon::input::Rumble(uint32_t user, uint16_t low, uint16_t high)
{
    if (user >= 4) return;
    std::call_once(g_once, Start);
    std::lock_guard g(g_lock);
    const uint32_t speeds = (uint32_t(low) << 16) | high;
    if (g_rumbleSent[user] == speeds) return;
    HidNpadIdType id;
    u32 style;
    if (!Motors(user, id, style)) return;
    HidVibrationDeviceHandle handles[2];
    const s32 count = (style == HidNpadStyleTag_NpadJoyLeft || style == HidNpadStyleTag_NpadJoyRight) ? 1 : 2;
    if (R_FAILED(hidInitializeVibrationDevices(handles, count, id, HidNpadStyleTag(style)))) return;
    // The heavy motor is the low band, the light one the high: a Joy-Con's
    // actuator plays both at once, at the frequencies it rings best at.
    HidVibrationValue value{};
    value.amp_low = float(low) / 65535.0f;
    value.freq_low = 160.0f;
    value.amp_high = float(high) / 65535.0f;
    value.freq_high = 320.0f;
    HidVibrationValue values[2] = { value, value };
    if (R_SUCCEEDED(hidSendVibrationValues(handles, values, count))) g_rumbleSent[user] = speeds;
}
