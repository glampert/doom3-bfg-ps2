// ================================================================================================
// File: folded_statics.h
// Brief: Leaves unspawned the func_statics a cooked world drew into its areas and nothing names
// (the D3WD's folded entities), keeping only their collision: each one's clip model is placed as
// idStaticEntity would place it and linked to the world entity, so traces hit it as world geometry.
// The entity object, its spawn args, render entity and render model are never made; mars_city1
// folds 328 of its 2,111 entities, and the 73 mesh models only they used are never loaded.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"

class idDict;
class idMapFile;
class idRenderWorld;

namespace ps2::game::statics
{

// The map's entities are about to spawn, the world entity first: names the folded entities of
// 'renderWorld''s cooked world (none without one, or with ps2_foldStatics 0 in debug builds).
PS2_COLD_FUNC void BeginSpawn(const idRenderWorld * renderWorld);

// For a map entity the spawn would create ('args', the map file's pairs): true when it folds, its
// clip model linked to the world entity, and then the caller must not spawn it. An entity whose
// class or keys idStaticEntity would spawn differently spawns as usual.
PS2_COLD_FUNC bool Fold(const idDict & args);

// The spawn is done: frees the name table.
PS2_COLD_FUNC void EndSpawn();

// A save's entities were restored, which hold no folded one: links their clip models again from the
// map file.
PS2_COLD_FUNC void FoldMapEntities(const idMapFile & map, const idRenderWorld * renderWorld);

// Frees the folded clip models; MapClear calls it, before the clip sectors go.
PS2_COLD_FUNC void Clear();

struct FoldStats
{
    int folded;     // entities left unspawned since the map loaded
    int clipModels; // their clip models (solid ones with a collision model)
};

PS2_COLD_FUNC FoldStats GetFoldStats();

} // namespace ps2::game::statics
