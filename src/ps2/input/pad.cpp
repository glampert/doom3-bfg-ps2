// ================================================================================================
// File: pad.cpp
// Brief: libpad connection state machine over both controller ports, the button and stick to
// engine key translation, and the joystick events id's usercmd generator reads.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/input/pad.h"
#include "ps2/system/iop_boot.h"
#include "ps2/system/log.h"
#include <idlib/precompiled.h>
#include <libpad.h>

namespace ps2::input::pad
{
namespace
{

// Connectors 1 and 2, slot 0 of each: no multitap.
static constexpr int kPortCount = 2;
static constexpr int kSlot = 0;

// A stick past half its range from the center presses the engine's stick key, as the PC does.
static constexpr int kStickCenter = 128;
static constexpr int kStickThreshold = 64;

enum class Status : u8
{
    Unavailable,
    Disconnected,
    SettingMode,
    Ready
};

static Status s_status = Status::Unavailable;
static int s_port = 0; // the port of the pad in use; meaningful past Disconnected
static bool s_portOpen[kPortCount] = {};
static ps2::input::pad::Stats s_stats;
static bool s_keyEvents = true;

// Every key this pad has pressed since the last poll: buttons and the stick directions.
static bool s_pressed[K_JOY_DPAD_RIGHT + 1 - K_JOY1] = {};

// A scripted state (ps2_pad input) stands in for the pad for its frames, through the same keys and
// joystick events; the first poll after it releases everything it held.
struct Script
{
    u16 buttons = 0;
    s8 leftX = 0;
    s8 leftY = 0;
    s8 rightX = 0;
    s8 rightY = 0;
};

static Script s_script;
static int s_scriptFrames = 0;
static bool s_scriptEnded = false;

// The buttons id's usercmd generator last read (ReadJoystick): it receives each change once.
static u16 s_reportedButtons = 0;

// libpad's transfer areas, one per open port, which padman writes the port's state into on every
// poll: 256 bytes each, 64-byte aligned.
alignas(64) static char s_padAreas[kPortCount][256];

struct ButtonKey
{
    u16 button;
    int key;
};

// The PS3 layout the menus report: cross accepts (K_JOY1) and circle backs (K_JOY2). The first ten
// are id's joystick actions J_ACTION1 to J_ACTION10 in the same order, L2 and R2 its trigger axes,
// then the D-pad.
static constexpr ButtonKey kButtonKeys[] = {
    { PAD_CROSS, K_JOY1 },       { PAD_CIRCLE, K_JOY2 },        { PAD_SQUARE, K_JOY3 },
    { PAD_TRIANGLE, K_JOY4 },    { PAD_L1, K_JOY5 },            { PAD_R1, K_JOY6 },
    { PAD_L3, K_JOY7 },          { PAD_R3, K_JOY8 },            { PAD_START, K_JOY9 },
    { PAD_SELECT, K_JOY10 },     { PAD_L2, K_JOY_TRIGGER1 },    { PAD_R2, K_JOY_TRIGGER2 },
    { PAD_UP, K_JOY_DPAD_UP },   { PAD_DOWN, K_JOY_DPAD_DOWN }, { PAD_LEFT, K_JOY_DPAD_LEFT },
    { PAD_RIGHT, K_JOY_DPAD_RIGHT },
};

bool Connected(int state)
{
    return state == PAD_STATE_STABLE || state == PAD_STATE_FINDCTP1;
}

// Posts a key event when the key's state changed, so a held button sends nothing more.
void SetKey(int key, bool down)
{
    bool & pressed = s_pressed[key - K_JOY1];

    // With key events off nothing is held, so turning them on again presses what is down then.
    if (!s_keyEvents)
    {
        return;
    }

    if (pressed == down)
    {
        return;
    }

    pressed = down;
    Sys_QueEvent(SE_KEY, key, down ? 1 : 0, 0, nullptr, 0);
    ++s_stats.events;
}

// The pad's state as the engine sees it: the stats, a key event for each change and the stick
// directions past half their range.
void ApplyState(u16 buttons, bool analog, int leftX, int leftY, int rightX, int rightY)
{
    s_stats.buttons = buttons;
    s_stats.analog = analog;
    s_stats.leftX = static_cast<s8>(leftX);
    s_stats.leftY = static_cast<s8>(leftY);
    s_stats.rightX = static_cast<s8>(rightX);
    s_stats.rightY = static_cast<s8>(rightY);

    for (const ButtonKey & entry : kButtonKeys)
    {
        SetKey(entry.key, (buttons & entry.button) != 0);
    }

    SetKey(K_JOY_STICK1_UP,    leftY  < -kStickThreshold);
    SetKey(K_JOY_STICK1_DOWN,  leftY  >  kStickThreshold);
    SetKey(K_JOY_STICK1_LEFT,  leftX  < -kStickThreshold);
    SetKey(K_JOY_STICK1_RIGHT, leftX  >  kStickThreshold);
    SetKey(K_JOY_STICK2_UP,    rightY < -kStickThreshold);
    SetKey(K_JOY_STICK2_DOWN,  rightY >  kStickThreshold);
    SetKey(K_JOY_STICK2_LEFT,  rightX < -kStickThreshold);
    SetKey(K_JOY_STICK2_RIGHT, rightX >  kStickThreshold);
}

// A stick's deflection as id's joystick axis value: -32767 to 32767, y downwards as on the pad.
int AxisValue(int deflection)
{
    return Max(-32767, Min(32767, deflection * 32767 / 127));
}

void CenterSticks()
{
    s_stats.leftX = 0;
    s_stats.leftY = 0;
    s_stats.rightX = 0;
    s_stats.rightY = 0;
}

void ReleaseAll()
{
    for (int key = K_JOY1; key <= K_JOY_DPAD_RIGHT; ++key)
    {
        SetKey(key, false);
    }
}

} // namespace

PS2_COLD_FUNC bool Init()
{
    if (s_status != Status::Unavailable) [[unlikely]]
    {
        FatalError("pad initialized twice");
    }

    s_stats = Stats();
    memset(static_cast<void *>(s_pressed), 0, sizeof(s_pressed));

    // The IOP boot loads the ROM's pad modules and starts libpad, once per process. A failure only
    // leaves the pad silent.
    if (!system::iop::StartPadDriver())
    {
        return false;
    }

    bool anyOpen = false;

    for (int port = 0; port < kPortCount; ++port)
    {
        // Each open is an RPC to PADMAN: a console's log stops at the one that never returns.
        Log(LogLevel::Info, "[D3BFG] INPUT opening pad port %d\n", port + 1);
        s_portOpen[port] = padPortOpen(port, kSlot, s_padAreas[port]) != 0;
        anyOpen = anyOpen || s_portOpen[port];

        if (!s_portOpen[port])
        {
            Log(LogLevel::Warning, "[D3BFG] INPUT pad port %d did not open", port + 1);
        }
    }

    if (!anyOpen)
    {
        return false;
    }

    s_status = Status::Disconnected;
    s_stats.available = true;
    return true;
}

PS2_COLD_FUNC void Shutdown()
{
    if (s_status == Status::Unavailable)
    {
        return;
    }

    ReleaseAll();

    for (int port = 0; port < kPortCount; ++port)
    {
        if (s_portOpen[port])
        {
            padPortClose(port, kSlot);
            s_portOpen[port] = false;
        }
    }

    s_status = Status::Unavailable;
    s_stats.available = false;
    s_stats.ready = false;
    s_stats.analog = false;
    s_stats.buttons = 0;
    CenterSticks();
}

namespace
{

// The connection state machine and, once a pad is ready, its read.
void PollHardware()
{
    if (s_status == Status::Unavailable)
    {
        return;
    }

    if (s_status == Status::Disconnected)
    {
        // No pad in use: the first port in connector order with one takes it, so with two pads
        // attached connector 1's drives the game. It keeps it until it is unplugged.
        int found = -1;

        for (int port = 0; port < kPortCount && found < 0; ++port)
        {
            if (s_portOpen[port] && Connected(padGetState(port, kSlot)))
            {
                found = port;
            }
        }

        if (found < 0)
        {
            return;
        }

        s_port = found;
    }

    const int state = padGetState(s_port, kSlot);

    switch (s_status)
    {
        case Status::Disconnected:
            if (Connected(state)) // found above, by the same poll
            {
                // Pads start digital; ask a DualShock for its sticks, locked against the MODE button.
                if (padInfoMode(s_port, kSlot, PAD_MODETABLE, -1) > 0)
                {
                    padSetMainMode(s_port, kSlot, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK);
                    s_status = Status::SettingMode;
                }
                else
                {
                    s_status = Status::Ready;
                }
            }

            break;

        case Status::SettingMode:
        {
            // Unplugged mid-switch: watch both ports again, or a pad in the other one would never
            // be picked up.
            if (state == PAD_STATE_DISCONN)
            {
                s_status = Status::Disconnected;
                break;
            }

            const unsigned char request = padGetReqState(s_port, kSlot);

            if ((request == PAD_RSTAT_COMPLETE || request == PAD_RSTAT_FAILED) && Connected(state))
            {
                s_status = Status::Ready;
                Log(LogLevel::Info, "[D3BFG] INPUT pad connected port=%d analog=%d\n", s_port + 1,
                    request == PAD_RSTAT_COMPLETE ? 1 : 0);
            }

            break;
        }

        case Status::Ready:
            if (state == PAD_STATE_DISCONN)
            {
                ReleaseAll();
                s_stats.buttons = 0;
                s_stats.analog = false;
                CenterSticks();
                s_status = Status::Disconnected;
                break;
            }

            {
                padButtonStatus data = {};

                // A failed read keeps the last state: a transient hiccup, not a release.
                if (padRead(s_port, kSlot, &data) == 0)
                {
                    break;
                }

                const u16 buttons = static_cast<u16>(data.btns ^ 0xFFFFU);
                const int type = data.mode >> 4;
                const bool analog = type == PAD_TYPE_ANALOG || type == PAD_TYPE_DUALSHOCK;

                ApplyState(buttons, analog, analog ? data.ljoy_h - kStickCenter : 0, analog ? data.ljoy_v - kStickCenter : 0,
                           analog ? data.rjoy_h - kStickCenter : 0, analog ? data.rjoy_v - kStickCenter : 0);
            }

            break;

        case Status::Unavailable:
            break;
    }
}

} // namespace

void Poll()
{
    if (s_scriptFrames > 0)
    {
        ApplyState(s_script.buttons, true, s_script.leftX, s_script.leftY, s_script.rightX, s_script.rightY);
        --s_scriptFrames;
        s_scriptEnded = s_scriptFrames == 0;
        s_stats.ready = true;
        return;
    }

    if (s_scriptEnded)
    {
        ApplyState(0, false, 0, 0, 0, 0);
        s_scriptEnded = false;
    }

    PollHardware();
    s_stats.ready = s_status == Status::Ready;
}

void SetKeyEvents(bool enabled)
{
    if (enabled == s_keyEvents)
    {
        return;
    }

    if (!enabled)
    {
        ReleaseAll();
    }

    s_keyEvents = enabled;
}

const Stats & GetStats()
{
    return s_stats;
}

PS2_COLD_FUNC void Script(u16 buttons, s8 leftX, s8 leftY, s8 rightX, s8 rightY, int frames)
{
    PS2_AssertMsg(frames > 0, "a scripted pad state needs at least one frame");

    s_script.buttons = buttons;
    s_script.leftX = leftX;
    s_script.leftY = leftY;
    s_script.rightX = rightX;
    s_script.rightY = rightY;
    s_scriptFrames = frames;
    s_scriptEnded = false;
}

int ScriptFramesLeft()
{
    return s_scriptFrames;
}

int ReadJoystick(JoystickEvent * events, int capacity)
{
    // With key events off something else reads the pad (the free-flight camera): the game sees it
    // released.
    const bool live = s_keyEvents && s_stats.ready;
    const u16 buttons = live ? s_stats.buttons : 0;
    int count = 0;

    const auto add = [&](int action, int value)
    {
        PS2_AssertMsg(count < capacity, "joystick event buffer too small");
        events[count].action = action;
        events[count].value = value;
        ++count;
    };

    const u16 changed = static_cast<u16>(buttons ^ s_reportedButtons);

    for (int index = 0; index < static_cast<int>(ArrayLength(kButtonKeys)); ++index)
    {
        const ButtonKey & entry = kButtonKeys[index];

        if ((changed & entry.button) == 0)
        {
            continue;
        }

        const bool down = (buttons & entry.button) != 0;

        if (entry.key == K_JOY_TRIGGER1 || entry.key == K_JOY_TRIGGER2)
        {
            // Digital on the PS2: fully pressed or released.
            add(entry.key == K_JOY_TRIGGER1 ? J_AXIS_LEFT_TRIG : J_AXIS_RIGHT_TRIG, down ? 32767 : 0);
        }
        else if (entry.key >= K_JOY_DPAD_UP)
        {
            add(J_DPAD_UP + (entry.key - K_JOY_DPAD_UP), down ? 1 : 0);
        }
        else
        {
            add(J_ACTION1 + (entry.key - K_JOY1), down ? 1 : 0);
        }
    }

    s_reportedButtons = buttons;

    // The sticks every read: id's generator keeps the last value of each axis.
    add(J_AXIS_LEFT_X, live ? AxisValue(s_stats.leftX) : 0);
    add(J_AXIS_LEFT_Y, live ? AxisValue(s_stats.leftY) : 0);
    add(J_AXIS_RIGHT_X, live ? AxisValue(s_stats.rightX) : 0);
    add(J_AXIS_RIGHT_Y, live ? AxisValue(s_stats.rightY) : 0);
    return count;
}

} // namespace ps2::input::pad
