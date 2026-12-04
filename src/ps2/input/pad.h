// ================================================================================================
// File: pad.h
// Brief: DualShock pad on either controller port over the ROM's PADMAN through libpad, posting the
//        engine's joystick keys.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"
#include <tamtypes.h>

namespace ps2::input::pad
{

// Has the IOP boot start the pad driver and libpad, and opens both controller ports (slot 0 of
// each: no multitap). False, when no port opened, leaves the pad silent for the process; connection
// and the analog mode switch complete over later polls.
PS2_COLD_FUNC bool Init();
PS2_COLD_FUNC void Shutdown();

// Advances the connection state and, once ready, reads the pad. While no pad is in use the ports
// are checked in connector order and the first with a pad takes it, keeping it until it is
// unplugged; then both are checked again. Every changed button posts a key event (cross is K_JOY1,
// as on the PS3 layout the menus use), and each stick past half its range posts the engine's stick
// keys. The reads are copies of padman's buffers, not IOP round trips.
void Poll();

// False stops the pad posting key events (releasing what it holds) while something else reads
// GetStats directly, as the debug free-flight camera does; true resumes them.
void SetKeyEvents(bool enabled);

struct Stats
{
    bool available = false;
    bool ready = false;
    bool analog = false;
    // libpad's button mask (PAD_CROSS and the like), set bits pressed.
    u16 buttons = 0;
    // Each stick's deflection from its centre, -128 to 127 (x rightwards, y downwards); zero
    // unless the pad is in an analog mode.
    s8 leftX = 0;
    s8 leftY = 0;
    s8 rightX = 0;
    s8 rightY = 0;
    u32 events = 0;
};

const Stats & GetStats();

// Stands in for the pad for 'frames' polls (ps2_pad input): the buttons (libpad's mask) and the
// sticks' deflections drive the key events and the joystick as a pad would, then it all releases.
PS2_COLD_FUNC void Script(u16 buttons, s8 leftX, s8 leftY, s8 rightX, s8 rightY, int frames);
int ScriptFramesLeft();

// id's joystick events (sys_public.h's J_ACTION, J_DPAD and J_AXIS actions) for its usercmd generator:
// every button changed since the last read, L2 and R2 as the trigger axes, and the four stick axes
// (-32767 to 32767, y downwards). The usercmd generator's Sys_PollJoystickInputEvents reads it.
struct JoystickEvent
{
    int action;
    int value;
};

static constexpr int kMaxJoystickEvents = 24;

int ReadJoystick(JoystickEvent * events, int capacity);

} // namespace ps2::input::pad
