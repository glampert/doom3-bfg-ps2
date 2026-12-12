// ================================================================================================
// File: skin_table.h
// Brief: The loaded map's cooked skins (D3KS, skin_table_format.h): idDeclSkin fills a skin the table
// names from it (tagged in DeclSkin.cpp), since production registers no .skin file's declarations.
// A skin the table lacks parses as id parses it: from its text when a file declares it, else id's
// default (every material to _default).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"
#include "ps2/game/skin_table_format.h"

namespace ps2::game::skins
{

// Reads and validates 'mapName' with the extension .d3ks (idGameLocal::LoadMap, before the spawn); without one, or one
// refused (logged), no skin comes from a table.
PS2_COLD_FUNC void LoadMapSkins(const char * mapName);

// Frees the table (idGameLocal::MapShutdown and Shutdown).
PS2_COLD_FUNC void UnloadMapSkins();

// The loaded table, or null.
const View * MapSkins();

} // namespace ps2::game::skins
