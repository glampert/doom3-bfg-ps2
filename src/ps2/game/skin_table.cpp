// ================================================================================================
// File: skin_table.cpp
// Brief: Loads the map's cooked skin table through id's file system and keeps it for the map.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/game/skin_table.h"

#include "ps2/system/log.h"

#include <tamtypes.h>

#include <idlib/precompiled.h>

namespace ps2::game::skins
{
namespace
{

static void * s_file = nullptr;
static View s_view = {};

} // namespace

PS2_COLD_FUNC void LoadMapSkins(const char * mapName)
{
    UnloadMapSkins();

    idStr path = mapName;
    path.SetFileExtension(".d3ks");
    void * buffer = nullptr;
    const int length = fileSystem->ReadFile(path.c_str(), &buffer, nullptr);

    if (length < 0 || buffer == nullptr)
    {
        Log(LogLevel::Warning, "[D3BFG] SKINS no cooked skins %s: skins parse as id parses them\n", path.c_str());
        return;
    }

    const char * error = nullptr;

    if (!Validate(buffer, static_cast<std::size_t>(length), s_view, error)) [[unlikely]]
    {
        Log(LogLevel::Error, "[D3BFG] SKINS %s refused: %s\n", path.c_str(), error);
        fileSystem->FreeFile(buffer);
        s_view = {};
        return;
    }

    s_file = buffer;
    Log(LogLevel::Info, "[D3BFG] SKINS loaded %s skins=%u remaps=%u bytes=%d\n", path.c_str(), static_cast<u32>(s_view.header->skinCount),
        static_cast<u32>(s_view.header->remapCount), length);
}

PS2_COLD_FUNC void UnloadMapSkins()
{
    if (s_file != nullptr)
    {
        fileSystem->FreeFile(s_file);
    }

    s_file = nullptr;
    s_view = {};
}

const View * MapSkins()
{
    return s_file != nullptr ? &s_view : nullptr;
}

} // namespace ps2::game::skins
