// ================================================================================================
// File: loading_screen.h
// Brief: The screen a map load shows: the map's own loading picture from the game's data, cooked by
// the host's map cook into a paletted GSTX (maps/<map>.loadscreen.gstx), letterboxed whole into the
// 4:3 screen, over a bar of the load's progress. id's loading GUI (a movie with tips and a spinner)
// is not drawn on the PS2.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"

namespace ps2::ui
{

// Opens the map's cooked picture (map as the map command names it, game/mars_city1). A map without
// one draws the bar alone, with a warning; a picture the GSTX checks refuse is fatal. Outside a frame.
PS2_COLD_FUNC void OpenLoadingScreen(const char * map);
PS2_COLD_FUNC void CloseLoadingScreen();
bool IsLoadingScreenOpen();
// The picture is open (not only the bar).
bool HasLoadingPicture();

// Draws the screen inside a frame, over a black clear: the picture and the bar, filled to permille.
void DrawLoadingScreen(int permille);

} // namespace ps2::ui
