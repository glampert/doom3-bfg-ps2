// ================================================================================================
// File: player_path.h
// Brief: ps2_playerPath, a debug command that walks the player along keyframed eye poses, one step a
// game tick, optionally capturing every Nth frame: a scripted showcase video rendered frame by frame.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"

namespace ps2::game
{

#if PS2_D3BFG_DEBUG
// Registers ps2_playerPath with the command system.
PS2_COLD_FUNC void InitPlayerPath();

// Before each game tick of a spawned map: the player stands at the path's next pose, and a frame
// the path captures queues its capture.
void StepPlayerPath();

// After a Common frame's game ticks: the player's view takes the path's exact pose.
void PlacePlayerPathView();
#else
inline void InitPlayerPath()
{
}

inline void StepPlayerPath()
{
}

inline void PlacePlayerPathView()
{
}
#endif // PS2_D3BFG_DEBUG

} // namespace ps2::game
