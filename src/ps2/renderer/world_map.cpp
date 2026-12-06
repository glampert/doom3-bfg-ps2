// ================================================================================================
// File: world_map.cpp
// Brief: Build id's render world from a cooked D3WD in place of its .proc: the areas, portals and
// nodes the portal flow, area queries and traces use, and one _areaN model per area whose surfaces
// borrow the file's s16 position and u16 index mirror instead of holding idDrawVerts. The batch
// packets stay in the file until a pass draws their area (world_packets.h). A sectioned map's
// selected section loads its own D3WD (the areas it plays in keep their surfaces) with the map's D3TX.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/map_section.h"
#include "ps2/renderer/dma.h"
#include "ps2/renderer/render_system.h"
#include "ps2/renderer/texture_format.h"
#include "ps2/renderer/world.h"
#include "ps2/renderer/world_textures.h"
#include "ps2/system/heap.h"
#include "ps2/system/log.h"

#include <idlib/precompiled.h>
#include <renderer/tr_local.h>

// Native world declarations depend on frontend types from tr_local.h.
#include <renderer/Model_local.h>
#include <renderer/RenderWorld_local.h>

#include <algorithm>
#include <cstring>

namespace
{

using ps2::renderer::world::Level;
using ps2::renderer::world::Sections;

// Opens 'worldName' (a D3WD) for streaming, and 'texturesName' (the map's D3TX) when there is one (a
// refused package leaves the world untextured). Both stream from descriptors of their own (the loader
// thread reads them): only their OS paths are taken from the file system, which finds the loose
// files. 'found' tells a missing world from a refused one.
PS2_COLD_FUNC Level * ReadLevel(const char * worldName, const char * texturesName, bool & found)
{
    idFile * file = fileSystem->OpenFileRead(worldName);
    found = file != nullptr;

    if (file == nullptr)
    {
        return nullptr;
    }

    const idStrStatic<MAX_OSPATH> worldPath = file->GetFullPath();
    fileSystem->CloseFile(file);
    auto * level = new (TAG_RENDER) Level;

    if (!ps2::renderer::world::Open(worldPath.c_str(), worldName, *level)) [[unlikely]]
    {
        delete level;
        return nullptr;
    }

    idFile * textures = fileSystem->OpenFileRead(texturesName);

    if (textures != nullptr)
    {
        const idStrStatic<MAX_OSPATH> osPath = textures->GetFullPath();
        fileSystem->CloseFile(textures);
        level->textures = ps2::renderer::world::OpenTextures(osPath.c_str(), texturesName, level->sections);
    }

    return level;
}

PS2_COLD_FUNC idBounds Bounds(const float (&min)[3], const float (&max)[3])
{
    return idBounds(idVec3(min[0], min[1], min[2]), idVec3(max[0], max[1], max[2]));
}

// One area's model: a surface per cooked surface with a mirror (a drawn entity's have none), its
// triangles naming the file's mirror (the indexes are referenced, so freeing the model leaves them),
// and the area's bounds.
PS2_COLD_FUNC idRenderModel * AreaModel(const Sections & sections, u32 area)
{
    const auto & record = sections.areas[area];
    idRenderModel * model = renderModelManager->AllocModel();
    auto * staticModel = ps2::DynCast<idRenderModelStatic *>(model);

    if (staticModel == nullptr) [[unlikely]]
    {
        ps2::FatalError("the model manager did not allocate a static model for a world area");
    }

    model->InitEmpty(va("_area%u", area));

    for (u32 index = record.firstSurface; index < record.firstSurface + record.surfaceCount; ++index)
    {
        const auto & surface = sections.surfaces[index];
        const auto & material = sections.materials[surface.material];

        // A drawn entity's surfaces have no mirror: the game moves them, and its entity draws them.
        if (surface.indexCount == 0)
        {
            continue;
        }

        srfTriangles_t * tri = R_AllocStaticTriSurf();
        tri->bounds = Bounds(surface.boundsMin, surface.boundsMax);
        tri->numVerts = static_cast<int>(surface.vertexCount);
        tri->numIndexes = static_cast<int>(surface.indexCount);
        tri->indexes = const_cast<triIndex_t *>(sections.mirrorIndices + surface.firstIndex);
        tri->referencedIndexes = true;
        tri->ps2Positions = sections.mirrorPositions + 3U * surface.firstVertex;
        tri->ps2PositionOffset = idVec3(record.mirrorOffset[0], record.mirrorOffset[1], record.mirrorOffset[2]);
        tri->ps2PositionScale = record.mirrorScale;

        modelSurface_t entry;
        entry.id = 0;
        entry.shader = declManager->FindMaterial(sections.strings + material.nameOffset);
        entry.geometry = tri;
        model->AddSurface(entry);
    }

    // AddSurface grows the bounds InitEmpty zeroed, which would take in the origin.
    staticModel->bounds = Bounds(record.boundsMin, record.boundsMax);
    return model;
}

} // namespace

PS2_COLD_FUNC bool idRenderWorldLocal::InitFromCookedMap(const char * name, bool & found)
{
    PS2_AssertMsg(cookedLevel == nullptr && portalAreas == nullptr && areaNodes == nullptr && localModels.Num() == 0,
                  "cooked map loaded over a live world");

    // maps/<name>.d3wd, or a section's maps/<name>.sectionN.d3wd; the textures are the map's.
    idStrStatic<MAX_OSPATH> worldName = name;
    worldName.StripFileExtension();
    idStrStatic<MAX_OSPATH> texturesName = worldName;
    texturesName += ".d3tx";
    const int section = ps2::SelectedMapSection();

    if (section != ps2::kWholeMap)
    {
        worldName += ".section";
        worldName += section;
    }

    worldName += ".d3wd";
    Level * level = ReadLevel(worldName.c_str(), texturesName.c_str(), found);

    // A section without its world must not fall back to the whole map's .proc.
    if (level == nullptr && !found && section != ps2::kWholeMap) [[unlikely]]
    {
        ps2::Log(ps2::LogLevel::Error, "cooked world %s is missing\n", worldName.c_str());
        found = true;
    }

    if (level == nullptr)
    {
        return false;
    }

    const Sections & sections = level->sections;

    // Areas, each with its portal list and empty reference lists, as ParseInterAreaPortals builds them.
    numPortalAreas = static_cast<int>(sections.areaCount);
    portalAreas = static_cast<portalArea_t *>(R_ClearedStaticAlloc(numPortalAreas * static_cast<int>(sizeof(portalAreas[0]))));
    areaScreenRect = static_cast<idScreenRect *>(R_ClearedStaticAlloc(numPortalAreas * static_cast<int>(sizeof(idScreenRect))));
    SetupAreaRefs();

    numInterAreaPortals = static_cast<int>(sections.portalCount);
    doublePortals = static_cast<doublePortal_t *>(R_ClearedStaticAlloc(numInterAreaPortals * static_cast<int>(sizeof(doublePortals[0]))));

    for (int index = 0; index < numInterAreaPortals; ++index)
    {
        const auto & record = sections.portals[index];
        const int a1 = static_cast<int>(record.areas[0]);
        const int a2 = static_cast<int>(record.areas[1]);
        const int points = static_cast<int>(record.pointCount);

        auto * winding = new (TAG_RENDER_WINDING) idWinding(points);
        winding->SetNumPoints(points);

        for (int point = 0; point < points; ++point)
        {
            const float * xyz = sections.portalPoints + 3U * (record.firstPoint + static_cast<u32>(point));
            (*winding)[point] = idVec5(idVec3(xyz[0], xyz[1], xyz[2]), idVec2(0.0f, 0.0f));
        }

        // The portal into a2 belongs to a1, and its reverse to a2.
        auto * forward = static_cast<portal_t *>(R_ClearedStaticAlloc(static_cast<int>(sizeof(portal_t))));
        forward->intoArea = a2;
        forward->doublePortal = &doublePortals[index];
        forward->w = winding;
        forward->w->GetPlane(forward->plane);
        forward->next = portalAreas[a1].portals;
        portalAreas[a1].portals = forward;
        doublePortals[index].portals[0] = forward;

        auto * reverse = static_cast<portal_t *>(R_ClearedStaticAlloc(static_cast<int>(sizeof(portal_t))));
        reverse->intoArea = a1;
        reverse->doublePortal = &doublePortals[index];
        reverse->w = winding->Reverse();
        reverse->w->GetPlane(reverse->plane);
        reverse->next = portalAreas[a2].portals;
        portalAreas[a2].portals = reverse;
        doublePortals[index].portals[1] = reverse;
    }

    numAreaNodes = static_cast<int>(sections.nodeCount);
    areaNodes = static_cast<areaNode_t *>(R_ClearedStaticAlloc(numAreaNodes * static_cast<int>(sizeof(areaNodes[0]))));

    for (int index = 0; index < numAreaNodes; ++index)
    {
        const auto & record = sections.nodes[index];
        areaNodes[index].plane = idPlane(record.plane[0], record.plane[1], record.plane[2], record.plane[3]);
        areaNodes[index].children[0] = record.children[0];
        areaNodes[index].children[1] = record.children[1];
    }

    for (u32 area = 0; area < sections.areaCount; ++area)
    {
        idRenderModel * model = AreaModel(sections, area);
        renderModelManager->AddModel(model);
        localModels.Append(model);
    }

    cookedLevel = level;
    return true;
}

PS2_COLD_FUNC void idRenderWorldLocal::FreeCookedMap()
{
    if (cookedLevel == nullptr)
    {
        return;
    }

    // The display list REFs the packets in place: no chain may still read them, and no open frame
    // may have queued them.
    PS2_AssertMsg(!ps2::renderer::FrameStarted(), "cooked world freed inside a renderer frame");

    if (ps2::renderer::dma::IsInitialized())
    {
        ps2::renderer::dma::WaitIdle();
    }

    ps2::renderer::world::Unload(*cookedLevel);
    delete cookedLevel;
    cookedLevel = nullptr;
}

PS2_COLD_FUNC ps2::renderer::world::MergedEntityList ps2::renderer::world::MergedEntities(const idRenderWorld & renderWorld)
{
    // idRenderWorldLocal is the only render world.
    const Level * const level = static_cast<const idRenderWorldLocal &>(renderWorld).cookedLevel;
    MergedEntityList list;

    if (level != nullptr)
    {
        list.records = level->sections.entities;
        list.names = level->sections.entityNames;
        list.count = level->sections.entityCount;
    }

    return list;
}

namespace
{

// The game's rigid entities for 'level', at the game's first bind: one TAG_RENDER block holding the
// draws, the entity-number table, the drawn records by name and the batch and area bits.
PS2_COLD_FUNC ps2::renderer::world::GameEntities * CreateGameEntities(const Level & level)
{
    using namespace ps2::renderer::world;
    const Sections & sections = level.sections;
    u32 drawn = 0;

    for (u32 index = 0; index < sections.entityCount; ++index)
    {
        drawn += (sections.entities[index].flags & kEntityDrawn) != 0 ? 1U : 0U;
    }

    const u32 batchWords = (sections.batchCount + 31U) / 32U;
    const u32 areaWords = (sections.areaCount + 31U) / 32U;
    const u32 drawsOffset = (static_cast<u32>(sizeof(GameEntities)) + 15U) & ~15U;
    const u32 recordsOffset = drawsOffset + drawn * static_cast<u32>(sizeof(EntityDraw));
    const u32 byNameOffset = recordsOffset + kMaxGameEntities * 2U;
    const u32 batchesOffset = (byNameOffset + drawn * 2U + 3U) & ~3U;
    const u32 areasOffset = batchesOffset + batchWords * 4U;
    const u32 bytes = areasOffset + areaWords * 4U;

    auto * const block = static_cast<u8 *>(ps2::system::heap::Alloc(bytes, TAG_RENDER, 16U));
    std::memset(block, 0, bytes);
    auto * const entities = new (block) GameEntities;
    entities->draws = static_cast<EntityDraw *>(static_cast<void *>(block + drawsOffset));
    entities->records = static_cast<u16 *>(static_cast<void *>(block + recordsOffset));
    entities->byName = static_cast<u16 *>(static_cast<void *>(block + byNameOffset));
    entities->batches = static_cast<u32 *>(static_cast<void *>(block + batchesOffset));
    entities->plannedAreas = static_cast<u32 *>(static_cast<void *>(block + areasOffset));
    entities->drawnCount = drawn;

    for (u32 index = 0, at = 0; index < sections.entityCount; ++index)
    {
        const EntityRecord & record = sections.entities[index];

        if ((record.flags & kEntityDrawn) == 0)
        {
            continue;
        }

        entities->byName[at++] = static_cast<u16>(index);

        // Validate held a drawn record's surfaces inside its area, so their batches are too.
        const SurfaceRecord & last = sections.surfaces[record.firstSurface + record.surfaceCount - 1U];

        for (u32 batch = sections.surfaces[record.firstSurface].firstBatch; batch < last.firstBatch + last.batchCount; ++batch)
        {
            entities->batches[batch >> 5U] |= 1U << (batch & 31U);
        }
    }

    const char * const names = sections.entityNames;
    std::sort(entities->byName, entities->byName + drawn, [&](u16 a, u16 b)
              {
                  return std::strcmp(names + sections.entities[a].nameOffset, names + sections.entities[b].nameOffset) < 0;
              });

    ps2::Log(ps2::LogLevel::Info, "[D3BFG] world entities: drawn=%u bytes=%u\n", drawn, bytes);
    return entities;
}

} // namespace

PS2_COLD_FUNC void ps2::renderer::world::BindEntity(idRenderWorld * renderWorld, int entityNumber, const char * name)
{
    Level * const level = renderWorld != nullptr ? static_cast<idRenderWorldLocal *>(renderWorld)->cookedLevel : nullptr;

    if (level == nullptr || entityNumber < 0 || entityNumber >= static_cast<int>(kMaxGameEntities))
    {
        return;
    }

    if (level->entities == nullptr)
    {
        level->entities = CreateGameEntities(*level);
    }

    // A binary search of the drawn records' names.
    GameEntities & entities = *level->entities;
    const Sections & sections = level->sections;
    u32 low = 0;
    u32 high = name != nullptr && name[0] != '\0' ? entities.drawnCount : 0U;
    u16 slot = 0;

    while (low < high)
    {
        const u32 middle = (low + high) / 2U;
        const u16 record = entities.byName[middle];
        const int order = std::strcmp(sections.entityNames + sections.entities[record].nameOffset, name);

        if (order == 0)
        {
            slot = static_cast<u16>(record + 1U);
            break;
        }

        if (order < 0)
        {
            low = middle + 1U;
        }
        else
        {
            high = middle;
        }
    }

    entities.records[entityNumber] = slot;
}

int ps2::renderer::world::BoundRecord(const Level & level, const renderEntity_s & entity)
{
    const GameEntities * const entities = level.entities;

    if (entities == nullptr || entity.hModel == nullptr || entity.entityNum < 0 || entity.entityNum >= static_cast<int>(kMaxGameEntities))
    {
        return -1;
    }

    const u32 slot = entities->records[entity.entityNum];

    if (slot == 0)
    {
        return -1;
    }

    // An entity that changed its model (or a second render entity of the same game entity) draws
    // something else.
    const EntityRecord & record = level.sections.entities[slot - 1U];
    return idStr::Icmp(entity.hModel->Name(), level.sections.entityNames + record.modelOffset) == 0 ? static_cast<int>(slot - 1U) : -1;
}
