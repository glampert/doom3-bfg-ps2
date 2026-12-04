// ================================================================================================
// File: no_input_devices.cpp
// Brief: id's device polling for the game test images, which drive the game from fixtures and open
// no pad or keyboard: the usercmd generator polls nothing and builds empty commands.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include <idlib/precompiled.h>

int Sys_PollKeyboardInputEvents()
{
    return 0;
}

int Sys_ReturnKeyboardInputEvent(const int, int &, bool &)
{
    return 0;
}

void Sys_EndKeyboardInputEvents()
{
}

int Sys_PollMouseInputEvents(int[MAX_MOUSE_EVENTS][2])
{
    return 0;
}

int Sys_PollJoystickInputEvents(int)
{
    return 0;
}

int Sys_ReturnJoystickInputEvent(const int, int &, int &)
{
    return 0;
}

void Sys_EndJoystickInputEvents()
{
}
