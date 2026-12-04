// ================================================================================================
// File: devices.cpp
// Brief: Bring the pad up with the visible presentation, the debug keyboard when ps2_keyboard asks
//        for it, and poll them per frame; feed both to id's usercmd generator (Sys_Poll*) with id's
//        console bindings.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/input/devices.h"
#include "ps2/input/keyboard.h"
#include "ps2/input/pad.h"
#include "ps2/system/aio.h"
#include "ps2/system/log.h"
#include <idlib/precompiled.h>

namespace ps2::input
{
namespace
{

// The debug USB keyboard costs nothing unless a boot config (d3bfg.cfg) or the console sets this:
// every read is an IOP file call, which waits behind the loader's reads. Its driver starts the
// first frame the cvar is set, once per process; clearing it stops the polls.
static idCVar s_keyboard("ps2_keyboard", "0", CVAR_SYSTEM | CVAR_BOOL,
                         "read the debug USB keyboard; its driver starts the first frame this is set");

// id's console layout (the retail joy_360_0.cfg and joy_righty.cfg: the PS3's, whose JOY keys the pad
// posts) and the PC's movement keys (default.cfg) for the debug keyboard. Queued before d3bfg.cfg,
// which may bind them otherwise.
static constexpr const char * kDefaultBindings =
    "bind JOY_DPAD_RIGHT _impulse0\n"
    "bind JOY_DPAD_LEFT _impulse12\n"
    "bind JOY_DPAD_UP _impulse7\n"
    "bind JOY_DPAD_DOWN _impulse10\n"
    "bind JOY_TRIGGER1 _impulse16\n"
    "bind JOY_TRIGGER2 _attack\n"
    "bind JOY1 _moveup\n"
    "bind JOY3 _impulse13\n"
    "bind JOY4 _use\n"
    "bind JOY5 _impulse15\n"
    "bind JOY6 _impulse14\n"
    "bind JOY7 _speed\n"
    "bind JOY8 _movedown\n"
    "bind JOY10 _impulse19\n"
    "bind JOY_STICK1_UP _forward\n"
    "bind JOY_STICK1_DOWN _back\n"
    "bind JOY_STICK1_LEFT _moveleft\n"
    "bind JOY_STICK1_RIGHT _moveright\n"
    "bind JOY_STICK2_UP _lookup\n"
    "bind JOY_STICK2_DOWN _lookdown\n"
    "bind JOY_STICK2_LEFT _left\n"
    "bind JOY_STICK2_RIGHT _right\n"
    "bind w _forward\n"
    "bind s _back\n"
    "bind a _moveleft\n"
    "bind d _moveright\n"
    "bind UPARROW _forward\n"
    "bind DOWNARROW _back\n"
    "bind LEFTARROW _left\n"
    "bind RIGHTARROW _right\n"
    "bind PGDN _lookup\n"
    "bind DEL _lookdown\n"
    "bind SPACE _moveup\n"
    "bind c _movedown\n"
    "bind e _use\n"
    "bind CTRL _attack\n"
    "bind SHIFT _speed\n"
    "bind r _impulse13\n"
    "bind f _impulse16\n"
    "bind q _impulse12\n"
    "bind TAB _impulse19\n"
    "bind [ _impulse15\n"
    "bind ] _impulse14\n"
    "bind 1 _impulse0\n"
    "bind 2 _impulse2\n"
    "bind 3 _impulse3\n"
    "bind 4 _impulse5\n"
    "bind 5 _impulse6\n"
    "bind 6 _impulse7\n"
    "bind 7 _impulse8\n"
    "bind 8 _impulse9\n"
    "bind 9 _impulse10\n";

// What the usercmd generator's current poll read (Sys_Poll*, then Sys_Return*).
static pad::JoystickEvent s_joystickEvents[pad::kMaxJoystickEvents];
static int s_joystickEventCount = 0;
static keyboard::KeyChange s_keyChanges[keyboard::kMaxKeyChanges];
static int s_keyChangeCount = 0;

static bool s_initialized = false;
static bool s_keyboardTried = false;
static bool s_keyboardUp = false;
static bool s_keyboardPolling = false;
static u32 s_polls = 0;

// Starts usbd and ps2kbd from the package's irx/ and opens the device. The loader is drained first,
// so the module loads never share the IOP with its reads.
PS2_COLD_FUNC void StartKeyboard()
{
    s_keyboardTried = true;
    system::aio::Drain();
    s_keyboardUp = keyboard::Init();
    Log(LogLevel::Info, "[D3BFG] INPUT keyboard started=%d\n", s_keyboardUp ? 1 : 0);
}

// ps2_pad input LX LY RX RY BUTTONS FRAMES | status: a scripted pad state, the sticks -128 to 127 and
// a libpad button mask, for FRAMES polls; status logs the pad's state and what a script has left.
PS2_COLD_FUNC void PadCommand(const idCmdArgs & args)
{
    const char * verb = args.Argc() >= 2 ? args.Argv(1) : "";

    if (strcmp(verb, "status") == 0 && args.Argc() == 2)
    {
        const pad::Stats & stats = pad::GetStats();
        Log(LogLevel::Info, "[D3BFG] PAD ready=%d analog=%d buttons=0x%04x left=%d,%d right=%d,%d script_frames=%d\n",
            stats.ready ? 1 : 0, stats.analog ? 1 : 0, stats.buttons, stats.leftX, stats.leftY, stats.rightX, stats.rightY,
            pad::ScriptFramesLeft());
        return;
    }

    if (strcmp(verb, "input") == 0 && args.Argc() == 8)
    {
        int sticks[4] = {};
        bool valid = true;

        for (int index = 0; index < 4; ++index)
        {
            sticks[index] = atoi(args.Argv(2 + index));
            valid = valid && sticks[index] >= -128 && sticks[index] <= 127;
        }

        const int buttons = atoi(args.Argv(6));
        const int frames = atoi(args.Argv(7));

        if (!valid || buttons < 0 || buttons > 0xFFFF || frames < 1 || frames > 3600) [[unlikely]]
        {
            FatalError("ps2_pad input needs sticks from -128 to 127, a 16-bit button mask and 1 to 3600 frames");
        }

        pad::Script(static_cast<u16>(buttons), static_cast<s8>(sticks[0]), static_cast<s8>(sticks[1]), static_cast<s8>(sticks[2]),
                    static_cast<s8>(sticks[3]), frames);
        return;
    }

    FatalError("ps2_pad takes input LX LY RX RY BUTTONS FRAMES or status");
}

} // namespace

const char * DefaultBindings()
{
    return kDefaultBindings;
}

PS2_COLD_FUNC void InitDevices()
{
    if (s_initialized) [[unlikely]]
    {
        FatalError("input devices initialized twice");
    }

    s_initialized = true;
    s_polls = 0;

    const bool padUp = pad::Init();
    Log(LogLevel::Info, "[D3BFG] INPUT devices pad=%d keyboard=%s\n", padUp ? 1 : 0, s_keyboard.GetBool() ? "on" : "off");
    cmdSystem->AddCommand("ps2_pad", PadCommand, CMD_FL_SYSTEM, CMD_DESC("script the pad's state for some frames, or log its state"));
}

PS2_COLD_FUNC void ShutdownDevices()
{
    if (!s_initialized)
    {
        return;
    }

    cmdSystem->RemoveCommand("ps2_pad");
    keyboard::Shutdown();
    pad::Shutdown();

    s_initialized = false;
    s_keyboardTried = false;
    s_keyboardUp = false;
    s_keyboardPolling = false;
}

PS2_COLD_FUNC void LogDeviceStatus()
{
    if (!s_initialized)
    {
        return;
    }

    const pad::Stats padStats = pad::GetStats();
    const keyboard::Stats keyboardStats = keyboard::GetStats();

    Log(LogLevel::Info,
        "[D3BFG] INPUT frames=%u pad=%d ready=%d analog=%d buttons=0x%04x pad_events=%u keyboard=%d polls=%u keys=%u held=%u keyboard_events=%u\n",
        s_polls, padStats.available ? 1 : 0, padStats.ready ? 1 : 0, padStats.analog ? 1 : 0, padStats.buttons, padStats.events,
        keyboardStats.available ? 1 : 0, keyboardStats.polls, keyboardStats.rawKeys, keyboardStats.held, keyboardStats.events);
}

void PollDevices()
{
    if (!s_initialized)
    {
        return;
    }

    ++s_polls;
    pad::Poll();

    const bool wanted = s_keyboard.GetBool();

    if (wanted && !s_keyboardTried) [[unlikely]]
    {
        StartKeyboard();
    }

    const bool polling = wanted && s_keyboardUp;

    if (polling)
    {
        keyboard::Poll(Sys_Milliseconds());
    }
    else if (s_keyboardPolling)
    {
        keyboard::ReleaseKeys();
    }

    s_keyboardPolling = polling;
}

} // namespace ps2::input

// ------------------------------------------------------------------------------------------------
// id's device polling for its usercmd generator (sys_public.h): the pad's joystick events and the
// debug keyboard's key changes since the generator's last poll. There is no mouse.
// ------------------------------------------------------------------------------------------------

int Sys_PollKeyboardInputEvents()
{
    ps2::input::s_keyChangeCount = ps2::input::keyboard::ReadKeys(ps2::input::s_keyChanges, ps2::input::keyboard::kMaxKeyChanges);
    return ps2::input::s_keyChangeCount;
}

int Sys_ReturnKeyboardInputEvent(const int n, int & ch, bool & state)
{
    if (n < 0 || n >= ps2::input::s_keyChangeCount) [[unlikely]]
    {
        return 0;
    }

    ch = ps2::input::s_keyChanges[n].key;
    state = ps2::input::s_keyChanges[n].down;
    return 1;
}

void Sys_EndKeyboardInputEvents()
{
    ps2::input::s_keyChangeCount = 0;
}

int Sys_PollMouseInputEvents(int[MAX_MOUSE_EVENTS][2])
{
    return 0;
}

int Sys_PollJoystickInputEvents(int)
{
    ps2::input::s_joystickEventCount = ps2::input::pad::ReadJoystick(ps2::input::s_joystickEvents, ps2::input::pad::kMaxJoystickEvents);
    return ps2::input::s_joystickEventCount;
}

int Sys_ReturnJoystickInputEvent(const int n, int & action, int & value)
{
    if (n < 0 || n >= ps2::input::s_joystickEventCount) [[unlikely]]
    {
        return 0;
    }

    action = ps2::input::s_joystickEvents[n].action;
    value = ps2::input::s_joystickEvents[n].value;
    return 1;
}

void Sys_EndJoystickInputEvents()
{
    ps2::input::s_joystickEventCount = 0;
}
