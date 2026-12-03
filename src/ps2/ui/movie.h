// ================================================================================================
// File: movie.h
// Brief: Own English resource screens, checked retail timelines and the natively driven shell menu.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"

namespace ps2::ui
{

// Presentation owns this command after fonts initialize and releases it before fonts shut down.
PS2_COLD_FUNC void InitScreen();
PS2_COLD_FUNC void ShutdownScreen();
bool IsScreenLoaded();
bool IsMenuOpen();

// A map load releases the loaded screen (the menu, its dialog and their images do not fit beside a
// map); the fonts stay registered. Leaving the map reopens the menu, keeping the session's sign-in.
PS2_COLD_FUNC void UnloadScreen();
PS2_COLD_FUNC void ReopenMenu();

// The package's startup policy opens the native menu before the first frame, on real time.
PS2_COLD_FUNC void OpenBootMenu();

// Advance native retail timelines once per Common frame before drawing; redraws never execute them.
void AdvanceScreen(bool advance);
void RenderScreen(bool advance);

} // namespace ps2::ui
