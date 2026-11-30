// ================================================================================================
// File: folded_statics.cpp
// Brief: Folds the cooked world's folded func_statics into the world entity: instead of spawning
// one, its clip model is made, placed and given the contents idStaticEntity's spawn would give it,
// and linked to the world entity with id 0. A trace hits it as world geometry (ENTITYNUM_WORLD),
// which a static entity's hit differs from only by the entity: neither moves, takes damage or
// pushes. The cook folds an entity only when nothing in the map or its script names it and its keys
// only place and draw its model (assets::MarkFoldedEntities); the spawn args idStaticEntity would
// read are checked again here, and an entity they would spawn differently spawns as usual.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/game/folded_statics.h"

#include "ps2/renderer/world.h"

#include <idlib/precompiled.h>

// Kept after precompiled.h, which declares the game's types.
#include <d3xp/Game_local.h>

namespace
{

using ps2::renderer::world::EntityRecord;
using ps2::renderer::world::MergedEntityList;

#if PS2_D3BFG_DEBUG
// Off, every entity spawns: the A/B for the ledgers and ps2_mapspawn's cliphash.
static idCVar s_foldStatics("ps2_foldStatics", "1", CVAR_GAME | CVAR_BOOL,
                            "leave unspawned the func_statics the cooked world draws and nothing names, keeping their collision");
#endif

// The current spawn's folded records, by name (idStr::Hash, unmasked).
static MergedEntityList s_list;
static idHashIndex s_names;

// The clip models of the map's folded entities, linked to the world entity.
static idList<idClipModel *> s_clipModels;
static int s_folded = 0;

PS2_COLD_FUNC const EntityRecord * FindFolded(const char * name)
{
    for (int index = s_names.First(idStr::Hash(name)); index != -1; index = s_names.Next(index))
    {
        const EntityRecord & record = s_list.records[index];

        if (idStr::Cmp(s_list.names + record.nameOffset, name) == 0)
        {
            return &record;
        }
    }

    return nullptr;
}

} // namespace

namespace ps2::game::statics
{

PS2_COLD_FUNC void BeginSpawn(const idRenderWorld * renderWorld)
{
    EndSpawn();

#if PS2_D3BFG_DEBUG
    if (!s_foldStatics.GetBool())
    {
        return;
    }
#endif

    if (renderWorld == nullptr)
    {
        return;
    }

    const MergedEntityList list = ps2::renderer::world::MergedEntities(*renderWorld);
    int folded = 0;

    for (u32 index = 0; index < list.count; ++index)
    {
        folded += (list.records[index].flags & ps2::renderer::world::kEntityFolded) != 0 ? 1 : 0;
    }

    if (folded == 0)
    {
        return;
    }

    s_list = list;
    s_names.Clear(idMath::CeilPowerOfTwo(folded), folded);

    for (u32 index = 0; index < list.count; ++index)
    {
        const EntityRecord & record = list.records[index];

        if ((record.flags & ps2::renderer::world::kEntityFolded) != 0)
        {
            s_names.Add(idStr::Hash(list.names + record.nameOffset), static_cast<int>(index));
        }
    }
}

PS2_COLD_FUNC bool Fold(const idDict & args)
{
    if (s_list.count == 0)
    {
        return false;
    }

    const char * const name = args.GetString("name");

    if (name[0] == '\0' || FindFolded(name) == nullptr)
    {
        return false;
    }

    // The spawn args the entity would get (SpawnEntityDef): the map's pairs over its class's.
    const idDeclEntityDef * const def = gameLocal.FindEntityDef(args.GetString("classname"), false);

    if (def == nullptr) [[unlikely]]
    {
        gameLocal.Warning("folded entity '%s' has no class; it spawns", name);
        return false;
    }

    idDict spawnArgs = args;
    spawnArgs.SetDefaults(&def->dict);
    const char * unused = nullptr;

    // Only what idStaticEntity spawns as a placed collision model: not an inline static (it hides and
    // keeps its model's contents), a hidden one, one skill or game type leaves out, or one whose clip
    // model comes from a key of its own (InitDefaultPhysics).
    const bool plain = idStr::Cmp(spawnArgs.GetString("spawnclass"), "idStaticEntity") == 0 && !spawnArgs.GetBool("inline") &&
                       !gameLocal.world->spawnArgs.GetBool("inlineAllStatics") && !spawnArgs.GetBool("hide") &&
                       spawnArgs.MatchPrefix("not_") == nullptr && !spawnArgs.GetString("clipmodel", "", &unused) &&
                       spawnArgs.FindKey("mins") == nullptr && spawnArgs.FindKey("maxs") == nullptr && spawnArgs.FindKey("size") == nullptr;

    if (!plain) [[unlikely]]
    {
        gameLocal.Warning("folded entity '%s' does not spawn as a plain static model; it spawns", name);
        return false;
    }

    ++s_folded;

    // idStaticEntity::Spawn: solid unless 'solid' is 0. A model without contents is linked but no
    // query ever returns it, so none is made.
    if (spawnArgs.GetBool("noclipmodel", "0") || !spawnArgs.GetBool("solid"))
    {
        return true;
    }

    const char * const model = spawnArgs.GetString("model");

    if (model[0] == '\0' || !idClipModel::CheckModel(model))
    {
        return true;
    }

    // Placed as idGameEdit::ParseSpawnArgsToRenderEntity places the entity.
    idVec3 origin;
    idMat3 axis;
    spawnArgs.GetVector("origin", "0 0 0", origin);

    if (!spawnArgs.GetMatrix("rotation", "1 0 0 0 1 0 0 0 1", axis))
    {
        const float angle = spawnArgs.GetFloat("angle");

        if (angle != 0.0f)
        {
            axis = idAngles(0.0f, angle, 0.0f).ToMat3();
        }
        else
        {
            axis.Identity();
        }
    }

    idClipModel * const clipModel = new (TAG_PHYSICS_CLIP_ENTITY) idClipModel(model);
    clipModel->Link(gameLocal.clip, gameLocal.world, 0, origin, axis);
    clipModel->SetContents(CONTENTS_SOLID);
    s_clipModels.Append(clipModel);
    return true;
}

PS2_COLD_FUNC void EndSpawn()
{
    s_list = MergedEntityList();
    s_names.Free();
}

PS2_COLD_FUNC void FoldMapEntities(const idMapFile & map, const idRenderWorld * renderWorld)
{
    BeginSpawn(renderWorld);

    for (int index = 1; index < map.GetNumEntities(); ++index)
    {
        (void)Fold(map.GetEntity(index)->epairs);
    }

    EndSpawn();
}

PS2_COLD_FUNC void Clear()
{
    EndSpawn();
    s_clipModels.DeleteContents(true);
    s_folded = 0;
}

PS2_COLD_FUNC FoldStats GetFoldStats()
{
    return FoldStats{ s_folded, s_clipModels.Num() };
}

} // namespace ps2::game::statics
