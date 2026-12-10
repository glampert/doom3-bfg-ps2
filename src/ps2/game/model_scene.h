// ================================================================================================
// File: model_scene.h
// Brief: ps2_models, a debug command that places md5 models in the loaded render world with no game
// entity behind them, posed and played by id's own code: R4's reference scene (docs/plans/ENTITY_RENDERING.md, E1-E4).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"

namespace ps2::game
{

#if PS2_D3BFG_DEBUG
// Registers ps2_models with the command system.
PS2_COLD_FUNC void InitModelScene();

// Once per Common frame before the world view draws: the scene clock advances while it runs, and every
// playing entity is posed at its animation's time on it.
void UpdateModelScene();
#else
inline void InitModelScene()
{
}

inline void UpdateModelScene()
{
}
#endif // PS2_D3BFG_DEBUG

} // namespace ps2::game
