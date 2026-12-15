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

#include <kernel.h>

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

// Records a mirror surface (OFFSCREEN_RENDERING.md, OS1): its plane from its first triangle, its points
// (its corners, or its bounds' when it has more than kMaxMirrorPoints), decoded from the CPU copy.
PS2_COLD_FUNC void AddMirror(ps2::renderer::world::Level & level, u32 area, const srfTriangles_t & tri, u32 material, const char * name)
{
    using ps2::renderer::world::kMaxMirrorPoints;
    using ps2::renderer::world::kMaxMirrors;

    if (level.mirrorCount == kMaxMirrors || tri.numIndexes < 3) [[unlikely]]
    {
        ps2::Log(ps2::LogLevel::Warning, "[D3BFG] WORLD mirror %s in area %u left out: %s\n", name, area,
                 tri.numIndexes < 3 ? "no triangle" : "too many mirrors");
        return;
    }

    ps2::renderer::world::Mirror & mirror = level.mirrors[level.mirrorCount++];
    idPlane plane;
    plane.FromPoints(R_CompactPosition(&tri, tri.indexes[0]), R_CompactPosition(&tri, tri.indexes[1]), R_CompactPosition(&tri, tri.indexes[2]));
    const idVec3 center = tri.bounds.GetCenter();
    mirror.area = area;
    mirror.material = material;

    for (int axis = 0; axis < 4; ++axis)
    {
        mirror.plane[axis] = plane[axis];
    }

    for (int axis = 0; axis < 3; ++axis)
    {
        mirror.center[axis] = center[axis];
    }

    const bool corners = tri.numVerts <= static_cast<int>(kMaxMirrorPoints);
    mirror.pointCount = corners ? static_cast<u32>(tri.numVerts) : kMaxMirrorPoints;

    for (u32 point = 0; point < mirror.pointCount; ++point)
    {
        const idVec3 position = corners ? R_CompactPosition(&tri, static_cast<int>(point))
                                        : idVec3(tri.bounds[(point & 1U) != 0 ? 1 : 0].x, tri.bounds[(point & 2U) != 0 ? 1 : 0].y,
                                                 tri.bounds[(point & 4U) != 0 ? 1 : 0].z);

        for (int axis = 0; axis < 3; ++axis)
        {
            mirror.points[point][axis] = position[axis];
        }
    }

    ps2::Log(ps2::LogLevel::Info, "[D3BFG] WORLD mirror %s area=%u points=%u\n", name, area, mirror.pointCount);
}

// One area's model: a surface per cooked surface with a mirror (a drawn entity's have none), its
// triangles naming the file's mirror (the indexes are referenced, so freeing the model leaves them),
// and the area's bounds. A surface whose material is a mirror's is recorded in 'level' too.
PS2_COLD_FUNC idRenderModel * AreaModel(ps2::renderer::world::Level & level, u32 area)
{
    const Sections & sections = level.sections;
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

        if (entry.shader != nullptr && entry.shader->GetSort() == static_cast<float>(SS_SUBVIEW))
        {
            AddMirror(level, area, *tri, surface.material, sections.strings + material.nameOffset);
        }
    }

    // AddSurface grows the bounds InitEmpty zeroed, which would take in the origin.
    staticModel->bounds = Bounds(record.boundsMin, record.boundsMax);
    return model;
}

// A bounds-only model for the entity 'name' carrying in-world GUIs: the box around its GUIs' quads (in its
// model's space, from the cooked records), a unit thick. Null when it has a model already.
PS2_COLD_FUNC idRenderModel * GuiBoundsModel(const Sections & sections, const char * name)
{
    if (renderModelManager->CheckModel(name) != nullptr)
    {
        return nullptr;
    }

    idBounds bounds;
    bounds.Clear();

    for (u32 index = 0; index < sections.guiCount; ++index)
    {
        const ps2::renderer::world::GuiRecord & record = sections.guis[index];

        if (idStr::Icmp(sections.guiNames + record.nameOffset, name) != 0)
        {
            continue;
        }

        for (u32 corner = 0; corner < 4; ++corner)
        {
            const float u = (corner & 1U) != 0 ? 640.0f : 0.0f;
            const float v = (corner & 2U) != 0 ? 480.0f : 0.0f;
            bounds.AddPoint(idVec3(record.rows[3][0] + record.rows[0][0] * u + record.rows[1][0] * v,
                                   record.rows[3][1] + record.rows[0][1] * u + record.rows[1][1] * v,
                                   record.rows[3][2] + record.rows[0][2] * u + record.rows[1][2] * v));
        }
    }

    idRenderModel * model = renderModelManager->AllocModel();
    auto * staticModel = ps2::DynCast<idRenderModelStatic *>(model);

    if (staticModel == nullptr) [[unlikely]]
    {
        ps2::FatalError("the model manager did not allocate a static model for an in-world GUI's entity");
    }

    model->InitEmpty(name);
    staticModel->bounds = bounds.Expand(1.0f);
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
        idRenderModel * model = AreaModel(*level, area);
        renderModelManager->AddModel(model);
        localModels.Append(model);
    }

    // An entity carrying in-world GUIs on an inline model the cook kept whole (its GUI surface stays
    // with it) has no model the game can load: FindModel's default has no bounds, so the entity joins no
    // area and no view reaches its GUIs. Each GUI record's entity gets a bounds-only model under its name
    // (an inline model is named for its entity), covering its GUIs; nothing draws it.
    for (u32 index = 0; index < sections.guiCount; ++index)
    {
        idRenderModel * model = GuiBoundsModel(sections, sections.guiNames + sections.guis[index].nameOffset);

        if (model != nullptr)
        {
            renderModelManager->AddModel(model);
            localModels.Append(model);
        }
    }

    // The map's entity quads (flares, lock lights), and for an entity whose inline model the cook kept
    // only for them a bounds-only model under its name, as for the GUIs: covering its quads and their
    // flares' spread.
    idStrStatic<MAX_OSPATH> quadsName = name;
    quadsName.SetFileExtension(".d3eq");
    ps2::renderer::world::LoadEntityQuads(*level, quadsName.c_str());

    for (u32 index = 0; level->quads != nullptr && index < level->quads->view.header->quadCount;)
    {
        const ps2::renderer::quads::View & view = level->quads->view;
        const char * const entity = view.strings + view.quads[index].entity;
        idBounds bounds;
        bounds.Clear();
        u32 end = index;

        for (; end < view.header->quadCount && std::strcmp(view.strings + view.quads[end].entity, entity) == 0; ++end)
        {
            for (u32 corner = 0; corner < 4; ++corner)
            {
                const float * const at = view.quads[end].corners[corner];
                bounds.AddPoint(idVec3(at[0], at[1], at[2]));
            }

            bounds.ExpandSelf(view.quads[end].spread);
        }

        index = end;

        if (renderModelManager->CheckModel(entity) != nullptr)
        {
            continue;
        }

        idRenderModel * model = renderModelManager->AllocModel();
        auto * staticModel = ps2::DynCast<idRenderModelStatic *>(model);

        if (staticModel == nullptr) [[unlikely]]
        {
            ps2::FatalError("the model manager did not allocate a static model for an entity's quads");
        }

        model->InitEmpty(entity);
        staticModel->bounds = bounds.Expand(1.0f);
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

    // The game entities' skins and the models' store go with the map.
    ps2::renderer::world::FreeGameModels();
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

// The switchable lights' layers for 'level', at the game's first light bind: one TAG_RENDER block
// holding the CLUTs, the light defs, the lights by name, the pass's layer batches and the levels.
// Null (logged) when the level has no layers, or its layer pages are not the last ones.
PS2_COLD_FUNC ps2::renderer::world::GameLights * CreateGameLights(const Level & level)
{
    using namespace ps2::renderer::world;
    const Sections & sections = level.sections;

    if (sections.layerCount == 0)
    {
        return nullptr;
    }

    // The layers' pages follow the static light's: no surface batch may name one.
    u32 layerBatches = 0;
    u32 firstLayerPage = kNoLightmap;

    for (u32 area = 0; area < sections.areaCount; ++area)
    {
        const AreaRecord & record = sections.areas[area];
        layerBatches += record.layerBatchCount;

        for (u32 batch = record.firstBatch + record.batchCount - record.layerBatchCount; batch < record.firstBatch + record.batchCount; ++batch)
        {
            const u32 page = sections.batches[batch].lightmapPage;
            firstLayerPage = page != kNoLightmap && page < firstLayerPage ? page : firstLayerPage;
        }
    }

    for (u32 area = 0; area < sections.areaCount; ++area)
    {
        const AreaRecord & record = sections.areas[area];

        for (u32 batch = record.firstBatch; batch < record.firstBatch + record.batchCount - record.layerBatchCount; ++batch)
        {
            const u32 page = sections.batches[batch].lightmapPage;

            if (page != kNoLightmap && page >= firstLayerPage) [[unlikely]]
            {
                ps2::Log(ps2::LogLevel::Warning, "[D3BFG] world layers refused: a surface batch draws layer page %u\n", page);
                return nullptr;
            }
        }
    }

    const u32 lights = sections.layerLightCount;
    const u32 clutsOffset = (static_cast<u32>(sizeof(GameLights)) + 63U) & ~63U;
    const u32 handlesOffset = clutsOffset + (kLayerSteps + 1U) * kLayerClutQwords * 16U;
    const u32 byNameOffset = handlesOffset + lights * 4U;
    const u32 orderOffset = (byNameOffset + lights * 2U + 3U) & ~3U;
    const u32 levelsOffset = orderOffset + layerBatches * 4U;
    const u32 bytes = levelsOffset + sections.layerCount;

    auto * const block = static_cast<u8 *>(ps2::system::heap::Alloc(bytes, TAG_RENDER, 64U));
    std::memset(block, 0, bytes);
    auto * const output = new (block) GameLights;
    output->cluts = static_cast<qword_t *>(static_cast<void *>(block + clutsOffset));
    output->handles = static_cast<s32 *>(static_cast<void *>(block + handlesOffset));
    output->byName = static_cast<u16 *>(static_cast<void *>(block + byNameOffset));
    output->order = static_cast<u32 *>(static_cast<void *>(block + orderOffset));
    output->levels = block + levelsOffset;
    output->firstLayerPage = firstLayerPage;

    for (u32 step = 0; step <= kLayerSteps; ++step)
    {
        WriteLayerClut(output->cluts + step * kLayerClutQwords, step);
    }

    SyncDCache(output->cluts, output->cluts + (kLayerSteps + 1U) * kLayerClutQwords);

    for (u32 light = 0; light < lights; ++light)
    {
        output->handles[light] = -1;
        output->byName[light] = static_cast<u16>(light);
    }

    const char * const names = sections.layerNames;
    std::sort(output->byName, output->byName + lights, [&](u16 a, u16 b)
              {
                  return std::strcmp(names + sections.layerLights[a].nameOffset, names + sections.layerLights[b].nameOffset) < 0;
              });

    ps2::Log(ps2::LogLevel::Info, "[D3BFG] world layers: layers=%u lights=%u batches=%u first_page=%u bytes=%u\n", static_cast<u32>(sections.layerCount), lights,
             layerBatches, firstLayerPage, bytes);
    return output;
}

// The sum of a light's colour channels as id's front end evaluates its shader for a view
// (R_AddSingleLight): every stage whose condition holds, each channel under 0.001 dropped.
float LightColorSum(const idRenderLightLocal & light, const renderView_t & view)
{
    const idMaterial * const shader = light.lightShader != nullptr ? light.lightShader : light.parms.shader;

    if (shader == nullptr || shader->GetNumRegisters() <= 0)
    {
        return 0.0f;
    }

    float * const registers = static_cast<float *>(R_FrameAlloc(shader->GetNumRegisters() * static_cast<int>(sizeof(float)), FRAME_ALLOC_SHADER_REGISTER));
    shader->EvaluateRegisters(registers, light.parms.shaderParms, view.shaderParms, static_cast<float>(view.time[0]) * 0.001f, light.parms.referenceSound);
    float sum = 0.0f;

    for (int stage = 0; stage < shader->GetNumStages(); ++stage)
    {
        const shaderStage_t * const lightStage = shader->GetStage(stage);

        if (registers[lightStage->conditionRegister] == 0.0f)
        {
            continue;
        }

        for (int channel = 0; channel < 3; ++channel)
        {
            const float value = registers[lightStage->color.registers[channel]];
            sum += value >= 0.001f ? value : 0.0f;
        }
    }

    return sum;
}

} // namespace

PS2_COLD_FUNC void ps2::renderer::world::MarkLightDef(idRenderWorld * renderWorld, int lightDefHandle, bool baked)
{
    Level * const level = renderWorld != nullptr ? static_cast<idRenderWorldLocal *>(renderWorld)->cookedLevel : nullptr;

    if (level == nullptr || lightDefHandle < 0 || static_cast<u32>(lightDefHandle) >= kMaxMarkedLightDefs)
    {
        return;
    }

    if (level->bakedLightDefs == nullptr)
    {
        if (!baked)
        {
            return;
        }

        level->bakedLightDefs = static_cast<u32 *>(system::heap::Alloc(kMaxMarkedLightDefs / 8U, TAG_RENDER));
        std::memset(level->bakedLightDefs, 0, kMaxMarkedLightDefs / 8U);
    }

    const u32 handle = static_cast<u32>(lightDefHandle);
    const u32 bit = 1U << (handle & 31U);
    u32 & bits = level->bakedLightDefs[handle >> 5];
    bits = baked ? (bits | bit) : (bits & ~bit);
}

bool ps2::renderer::world::IsBakedLightDef(const Level & level, int lightDefHandle)
{
    return level.bakedLightDefs != nullptr && lightDefHandle >= 0 && static_cast<u32>(lightDefHandle) < kMaxMarkedLightDefs &&
           (level.bakedLightDefs[static_cast<u32>(lightDefHandle) >> 5] & (1U << (static_cast<u32>(lightDefHandle) & 31U))) != 0;
}

PS2_COLD_FUNC void ps2::renderer::world::BindLight(idRenderWorld * renderWorld, const char * name, int lightDefHandle)
{
    Level * const level = renderWorld != nullptr ? static_cast<idRenderWorldLocal *>(renderWorld)->cookedLevel : nullptr;

    if (level == nullptr || name == nullptr || name[0] == '\0' || level->sections.layerCount == 0)
    {
        return;
    }

    if (level->lights == nullptr)
    {
        level->lights = CreateGameLights(*level);

        if (level->lights == nullptr)
        {
            return;
        }
    }

    // A binary search of the layer lights' names.
    GameLights & lights = *level->lights;
    const Sections & sections = level->sections;
    u32 low = 0;
    u32 high = sections.layerLightCount;

    while (low < high)
    {
        const u32 middle = (low + high) / 2U;
        const u16 light = lights.byName[middle];
        const int order = std::strcmp(sections.layerNames + sections.layerLights[light].nameOffset, name);

        if (order == 0)
        {
            lights.handles[light] = lightDefHandle;
            return;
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
}

void ps2::renderer::world::UpdateLayers(const Level & level, const idRenderWorld & renderWorld, const renderView_s & view)
{
    GameLights * const lights = level.lights;

    if (lights == nullptr)
    {
        return;
    }

    const idRenderWorldLocal & world = static_cast<const idRenderWorldLocal &>(renderWorld);
    const Sections & sections = level.sections;

    for (u32 layer = 0; layer < sections.layerCount; ++layer)
    {
        const LayerRecord & record = sections.layers[layer];
        float baked = 0.0f;
        float current = 0.0f;

        for (u32 light = record.firstLight; light < record.firstLight + record.lightCount; ++light)
        {
            const LayerLightRecord & source = sections.layerLights[light];
            baked += source.color[0] + source.color[1] + source.color[2];
            const s32 handle = lights->handles[light];

            if (handle >= 0 && handle < world.lightDefs.Num() && world.lightDefs[handle] != nullptr)
            {
                current += LightColorSum(*world.lightDefs[handle], view);
            }
        }

        // The level in 1/32 steps, at most the baked light.
        const float ratio = baked > 0.0f ? current / baked : 0.0f;
        const float steps = ratio * static_cast<float>(kLayerSteps) + 0.5f;
        lights->levels[layer] = static_cast<u8>(steps >= static_cast<float>(kLayerSteps) ? kLayerSteps : steps >= 1.0f ? static_cast<u32>(steps) : 0U);
    }
}

PS2_COLD_FUNC void ps2::renderer::world::LoadEntityQuads(Level & level, const char * name)
{
    idFile * const file = fileSystem->OpenFileRead(name);

    if (file == nullptr)
    {
        return;
    }

    const int length = file->Length();
    void * const storage = length > 0 && static_cast<u32>(length) <= quads::kMaxFileBytes ? system::heap::TryAlloc(static_cast<size_t>(length), TAG_RENDER, 16)
                                                                                          : nullptr;
    const bool read = storage != nullptr && file->Read(storage, length) == length;
    fileSystem->CloseFile(file);
    auto * const entityQuads = read ? static_cast<EntityQuads *>(system::heap::TryAlloc(sizeof(EntityQuads), TAG_RENDER)) : nullptr;
    const char * refused = nullptr;

    if (entityQuads == nullptr || !quads::Validate(storage, static_cast<size_t>(length), entityQuads->view, refused)) [[unlikely]]
    {
        Log(LogLevel::Error, "[D3BFG] entity quads %s refused: %s\n", name, refused != nullptr ? refused : read ? "no memory" : "unreadable");
        system::heap::Free(entityQuads);
        system::heap::Free(storage);
        return;
    }

    // Each quad's world material, by name (the D3WD's are lowercase, like the file's).
    const quads::View & view = entityQuads->view;
    const u32 count = view.header->quadCount;
    entityQuads->file = storage;
    entityQuads->materials = static_cast<u16 *>(system::heap::Alloc(sizeof(u16) * (count != 0 ? count : 1U), TAG_RENDER));
    u32 resolved = 0;

    for (u32 index = 0; index < count; ++index)
    {
        const char * const material = view.strings + view.quads[index].material;
        entityQuads->materials[index] = kNoQuadMaterial;

        for (u32 candidate = 0; candidate < level.sections.materialCount; ++candidate)
        {
            if (std::strcmp(level.sections.strings + level.sections.materials[candidate].nameOffset, material) == 0)
            {
                entityQuads->materials[index] = static_cast<u16>(candidate);
                ++resolved;
                break;
            }
        }
    }

    std::memset(static_cast<void *>(entityQuads->first), 0, sizeof(entityQuads->first));
    std::memset(static_cast<void *>(entityQuads->count), 0, sizeof(entityQuads->count));
    level.quads = entityQuads;
    Log(LogLevel::Info, "[D3BFG] entity quads %s: quads=%u materials=%u bytes=%d\n", name, count, resolved, length);
}

PS2_COLD_FUNC void ps2::renderer::world::BindEntity(
idRenderWorld * renderWorld, int entityNumber, const char * name)
{
    Level * const level = renderWorld != nullptr ? static_cast<idRenderWorldLocal *>(renderWorld)->cookedLevel : nullptr;

    if (level == nullptr || entityNumber < 0 || entityNumber >= static_cast<int>(kMaxGameEntities))
    {
        return;
    }

    BindEntityGuis(*level, entityNumber, name);

    // The entity's quads (flares, lock lights), by its lowercased name.
    if (level->quads != nullptr)
    {
        EntityQuads & quads = *level->quads;
        char lower[MAX_STRING_CHARS];
        idStr::Copynz(lower, name != nullptr ? name : "", sizeof(lower));
        idStr::ToLower(lower);
        std::uint32_t first = 0;
        const std::uint32_t count = lower[0] != '\0' ? quads::FindEntity(quads.view, lower, first) : 0U;
        quads.first[entityNumber] = static_cast<u16>(first);
        quads.count[entityNumber] = static_cast<u16>(count);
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
