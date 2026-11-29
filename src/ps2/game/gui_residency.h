// ================================================================================================
// File: gui_residency.h
// Brief: Keeps an entity's window GUI loaded only while the entity is near the player, in portal
// hops through the render world's areas. A far GUI frees its windows and keeps its state dict
// (idUserInterfaceLocal::PageOut); any call that needs the windows loads them back, so game code
// and scripts work on every GUI wherever it is. The windows of mars_city1's 96 GUIs take 4.47 MB.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"

class idEntity;
class idMapFile;

namespace ps2::game::guis
{

// Once per game frame, after the entities think: pages GUIs in and out as the player moves.
void UpdateResidency();

// The map's entities are about to spawn: hops from the player start's area, so that the GUIs of
// entities spawned far from it page out as they spawn and the spawn's peak holds only the near ones.
PS2_COLD_FUNC void BeginSpawn(const idMapFile & map);

// After each map entity spawns: pages its GUIs out if it is far from the player start.
PS2_COLD_FUNC void EntitySpawned(idEntity & entity);

// The map is going away: forgets the player's area and frees the hop table.
PS2_COLD_FUNC void ResetResidency();

struct ResidencyStats
{
    int resident;   // GUIs with windows
    int pagedOut;   // GUIs without
    int imageBytes; // the windows' saved state the paged-out GUIs keep
    int pageIns;    // since the map loaded
    int pageOuts;
};

PS2_COLD_FUNC ResidencyStats GetResidencyStats();

} // namespace ps2::game::guis
