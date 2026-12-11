// ================================================================================================
// File: world_models.cpp
// Brief: The md5 models of R4's reference scene (docs/plans/ENTITY_RENDERING.md, E1 and E3): the render
// entities ps2_models placed, drawn under each entity's matrix. The CPU path skins them with id's code
// and packs the skinned surfaces on the EE each pass into world batch packets (world_batch.h) that the
// world program draws; the VU path lists each surface's cooked D3SK batches with the entity's
// jointsInverted, which model_skin draws. Untextured, each vertex is coloured by the joint it weights
// most. The store the packets and draws live in is world_batch.cpp's, which the core images link
// without id's renderer.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/math/math.h"
#include "ps2/renderer/pipeline_wait.h"
#include "ps2/renderer/render_system.h"
#include "ps2/renderer/world.h"
#include "ps2/renderer/world_batch.h"
#include "ps2/renderer/world_textures.h"
#include "ps2/system/log.h"

#include <kernel.h>

#include <idlib/precompiled.h>
#include <renderer/tr_local.h>
#include <renderer/Model_local.h>
#include <renderer/RenderWorld_local.h>

#include <cstring>

namespace ps2::renderer::world
{
namespace
{

// The world materials of recently drawn idMaterials, direct mapped by pointer.
static constexpr u32 kMaterialCache = 32;

// The CPU path (id's skinning, packed here) is the debug and test builds' reference; release builds
// skin on VU1 alone (ENTITY_RENDERING.md's decisions).
#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS

// A model batch: at most this many vertices and stream entries (2 header qwords, the entries four a
// qword and kVertexQwords a vertex fit the input half's kBatchQwords).
static constexpr u32 kBatchVertices = 48;
static constexpr u32 kBatchEntries = 400;
static_assert(2U + kBatchEntries / 4U + kVertexQwords * kBatchVertices <= kBatchQwords, "a model batch overflows the input half");
static constexpr u32 kMaxPacketBytes = 4U * ListPacketWords(kBatchVertices, kBatchEntries);

// The largest s16 step count a batch's positions take per unit: a batch spanning under 8 units keeps
// 1/4096 steps.
static constexpr float kMaxPositionUnits = 4096.0f;

// The vertex alpha, and a textured vertex's colour: 0x80 is 1.0.
static constexpr u8 kAlpha = 0x80;
static constexpr u8 kTexturedColor = 0x80;

// The batch the packer is filling.
struct Packer
{
    u32 vertexCount;
    u32 entryCount;
    u16 transform;
    u16 material;
    bool textured; // the open surface draws its texture: its vertices take kTexturedColor
    bool full;
    float positions[kBatchVertices][3];
    float uvs[kBatchVertices][2];
    u8 colors[kBatchVertices][4];
    u16 entries[kBatchEntries];
};

static_assert(sizeof(Packer) <= kModelPackerBytes && alignof(Packer) <= 16, "the packer outgrows the store's room for it");

#endif // PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS

static ModelStats s_stats = {};
static const idMaterial * s_cachedMaterials[kMaterialCache] = {};
static u16 s_cachedIndices[kMaterialCache] = {};
static const Level * s_cachedLevel = nullptr;

// The world material named like 'material' (the D3WD's names are lowercase), or kNoModelMaterial.
u16 FindMaterial(const Level & level, const idMaterial * material)
{
    if (s_cachedLevel != &level)
    {
        std::fill_n(s_cachedMaterials, kMaterialCache, nullptr);
        s_cachedLevel = &level;
    }

    const u32 slot = (static_cast<u32>(reinterpret_cast<uiptr>(material)) >> 4) % kMaterialCache;

    if (s_cachedMaterials[slot] == material)
    {
        return s_cachedIndices[slot];
    }

    const Sections & sections = level.sections;
    u16 found = kNoModelMaterial;

    for (u32 index = 0; index < sections.materialCount; ++index)
    {
        if (idStr::Icmp(sections.strings + sections.materials[index].nameOffset, material->GetName()) == 0)
        {
            found = static_cast<u16>(index);
            break;
        }
    }

    s_cachedMaterials[slot] = material;
    s_cachedIndices[slot] = found;
    return found;
}

// The scene's index of the render entity 'handle', or -1.
int SceneModel(int handle)
{
    u32 count = 0;
    const int * const handles = SceneModelHandles(count);

    for (u32 index = 0; index < count; ++index)
    {
        if (handles[index] == handle)
        {
            return static_cast<int>(index);
        }
    }

    return -1;
}

#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS

// Writes the open batch's packet and lists it in the pass's draws, or counts it dropped when the
// packets or the draws are full.
void CloseBatch(Packer & packer, SceneModels & models)
{
    if (packer.entryCount == 0)
    {
        packer.vertexCount = 0;
        return;
    }

    if (models.drawCount == kMaxModelDraws || models.packetBytes + kMaxPacketBytes > kModelPacketBytes)
    {
        ++s_stats.dropped;
        packer.full = true;
        packer.vertexCount = packer.entryCount = 0;
        return;
    }

    // Positions relative to the batch's centre, in as fine a step as its extent allows.
    float low[3] = { packer.positions[0][0], packer.positions[0][1], packer.positions[0][2] };
    float high[3] = { low[0], low[1], low[2] };

    for (u32 vertex = 1; vertex < packer.vertexCount; ++vertex)
    {
        for (u32 axis = 0; axis < 3; ++axis)
        {
            low[axis] = math::Minf(low[axis], packer.positions[vertex][axis]);
            high[axis] = math::Maxf(high[axis], packer.positions[vertex][axis]);
        }
    }

    const float extent = math::Maxf(math::Maxf(high[0] - low[0], high[1] - low[1]), high[2] - low[2]) * 0.5f;
    const float units = extent * kMaxPositionUnits > 32000.0f ? 32000.0f / extent : kMaxPositionUnits;
    const ListBatch batch = { packer.vertexCount,
                              packer.entryCount,
                              packer.positions,
                              packer.uvs,
                              packer.colors,
                              packer.entries,
                              { (low[0] + high[0]) * 0.5f, (low[1] + high[1]) * 0.5f, (low[2] + high[2]) * 0.5f },
                              units };
    u32 * const start = static_cast<u32 *>(static_cast<void *>(models.packets + models.packetContext * kModelPacketBytes + models.packetBytes));
    const u32 qwords = WriteListPacket(start, batch);
    models.draws[models.drawCount++] = { start, static_cast<u16>(qwords), packer.transform, packer.material, 0, nullptr, nullptr, nullptr, 0, 0, 0 };
    models.packetBytes += qwords * 16U;
    ++s_stats.batches;
    s_stats.textured += packer.textured ? 1U : 0U;
    s_stats.vertices += packer.vertexCount;
    packer.vertexCount = packer.entryCount = 0;
    ++models.serial;
}

// Adds a surface's triangles to the open batch, sharing its vertices within a batch (a vertex's stamp
// is the serial of the batch it was staged in, and every batch closes with a new serial).
void AddSurface(Packer & packer, SceneModels & models, const srfTriangles_t & tri)
{
    const bool share = static_cast<u32>(tri.numVerts) <= kMaxSharedVertices;

    for (int first = 0; first + 2 < tri.numIndexes && !packer.full; first += 3)
    {
        u32 needed = 0;

        for (int corner = 0; corner < 3; ++corner)
        {
            const u32 index = tri.indexes[first + corner];
            needed += !share || models.stamps[index] != models.serial ? 1U : 0U;
        }

        if (packer.vertexCount + needed > kBatchVertices || packer.entryCount + 3U > kBatchEntries)
        {
            CloseBatch(packer, models);

            if (packer.full)
            {
                return;
            }
        }

        for (int corner = 0; corner < 3; ++corner)
        {
            const u32 index = tri.indexes[first + corner];
            u32 local = 0;

            if (share && models.stamps[index] == models.serial)
            {
                local = models.slots[index];
            }
            else
            {
                local = packer.vertexCount++;
                const idDrawVert & vertex = tri.verts[index];
                const idVec2 st = vertex.GetTexCoord();
                packer.positions[local][0] = vertex.xyz.x;
                packer.positions[local][1] = vertex.xyz.y;
                packer.positions[local][2] = vertex.xyz.z;
                packer.uvs[local][0] = st.x;
                packer.uvs[local][1] = st.y;
                u8 rgb[3] = { kTexturedColor, kTexturedColor, kTexturedColor };

                if (!packer.textured)
                {
                    ModelJointColor(vertex.color[0], rgb);
                }

                packer.colors[local][0] = rgb[0];
                packer.colors[local][1] = rgb[1];
                packer.colors[local][2] = rgb[2];
                packer.colors[local][3] = kAlpha;

                if (share)
                {
                    models.stamps[index] = models.serial;
                    models.slots[index] = static_cast<u8>(local);
                }
            }

            packer.entries[packer.entryCount++] = static_cast<u16>(local | (corner < 2 ? kEntryAdc : 0U));
        }

        ++s_stats.triangles;
    }
}

#endif // PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS

// Lists the cooked batches of the D3SK surface that cooks mesh 'mesh' for the VU path, with the
// entity's skinning matrices; false when the skin has no such surface.
bool AddSkinnedSurface(SceneModels & models, const SceneSkin & skin, int mesh, const float * joints, u16 transform, u16 material, bool textured)
{
    const skin::Sections & sections = skin.sections;
    const skin::SurfaceRecord * surface = nullptr;

    for (u32 index = 0; index < sections.surfaceCount; ++index)
    {
        if (sections.surfaces[index].mesh == static_cast<u32>(mesh))
        {
            surface = &sections.surfaces[index];
            break;
        }
    }

    if (surface == nullptr)
    {
        return false;
    }

    for (u32 index = surface->firstBatch; index < surface->firstBatch + surface->batchCount; ++index)
    {
        const skin::BatchRecord & batch = sections.batches[index];

        if (models.drawCount == kMaxModelDraws)
        {
            ++s_stats.dropped;
            continue;
        }

        const u32 entryQwords = (static_cast<u32>(batch.entryCount) + 3U) / 4U;
        models.draws[models.drawCount++] = { sections.packets + batch.packetOffset,
                                             batch.packetQwords,
                                             transform,
                                             material,
                                             static_cast<u16>(skin::PaletteBase(batch)),
                                             joints,
                                             sections.palette + batch.firstPalette,
                                             textured ? nullptr : skin.colors + index * kMaxBatchColorWords,
                                             static_cast<u16>(skin::kHeaderQwords + entryQwords + vu::kSkinColorQword),
                                             batch.paletteCount,
                                             batch.vertexCount };
        ++s_stats.batches;
        s_stats.textured += textured ? 1U : 0U;
        s_stats.triangles += batch.entryCount / 3U;
        s_stats.vertices += batch.vertexCount;
        s_stats.paletteQwords += vu::kSkinPaletteJointQwords * batch.paletteCount;
    }

    return true;
}

// Records a left-out surface's material once in the stats' names.
void SkipSurface(const idMaterial & material)
{
    ++s_stats.skipped;
    const char * const name = material.GetName();
    const size_t used = strlen(s_stats.skippedNames);

    // Whole names between commas: one name may begin another (gob, gob2).
    const size_t length = strlen(name);

    for (const char * found = strstr(s_stats.skippedNames, name); found != nullptr; found = strstr(found + 1, name))
    {
        if ((found == s_stats.skippedNames || found[-1] == ',') && (found[length] == ',' || found[length] == '\0'))
        {
            return;
        }
    }

    idStr::snPrintf(s_stats.skippedNames + used, static_cast<int>(kMaxModelSkippedNames - used), "%s%s", used != 0 ? "," : "", name);
}

} // namespace

void ModelJointColor(u32 joint, u8 (&rgb)[3])
{
    const u32 h = joint * 2654435761U + 0x9E3779B9U;
    rgb[0] = static_cast<u8>(64U + (h >> 8) % 160U);
    rgb[1] = static_cast<u8>(64U + (h >> 16) % 160U);
    rgb[2] = static_cast<u8>(64U + (h >> 24) % 160U);
}

void CollectModels(const Level & level, const viewDef_t & view)
{
    const u32 peak = s_stats.peakPacketBytes;
    std::memset(static_cast<void *>(&s_stats), 0, sizeof(s_stats));
    s_stats.peakPacketBytes = peak;
#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
    const ModelSkinning skinning = GetModelSkinning();
#else
    const ModelSkinning skinning = ModelSkinning::Vu;
#endif
    s_stats.skinning = skinning;

    u32 handleCount = 0;
    SceneModelHandles(handleCount);
    SceneModels * const store = handleCount != 0 ? AcquireSceneModels() : nullptr;

    if (store == nullptr)
    {
        return;
    }

    SceneModels & models = *store;
    models.drawCount = 0;
    models.transformCount = 0;

    // A frame's packets fill the buffer of its drawing context: the chain in flight reads the other's.
    const u32 frame = renderer::FrameCount();
    const u32 context = renderer::DrawingContext() == gs::DrawContext::Ctx1 ? 1U : 0U;

    if (models.packetFrame != frame || models.packetContext != context)
    {
        models.packetFrame = frame;
        models.packetContext = context;
        models.packetBytes = 0;
    }

    const u32 start = models.packetBytes;
    const SceneSkin * const * const skins = SceneModelSkins();
    bool full = false;

#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
    // The packer is the store's (only debug and test builds have it), after arrays of whole qwords.
    Packer & packer = *static_cast<Packer *>(models.packer);
    packer.full = false;
    packer.vertexCount = packer.entryCount = 0;
#endif

    for (const viewEntity_t * entity = view.viewEntitys; entity != nullptr && !full; entity = entity->next)
    {
        idRenderEntityLocal * const def = entity->entityDef;
        const int scene = SceneModel(def->index);

        if (entity->scissorRect.IsEmpty() || scene < 0 || models.transformCount == kMaxSceneModels)
        {
            continue;
        }

        const SceneSkin * const skin = skins[scene];

        if (skinning == ModelSkinning::Vu && skin == nullptr)
        {
            continue;
        }

        // The CPU path: InstantiateDynamicModel's joints and id's TransformVertsAndTangents. The VU
        // path: the joints alone (r_useGPUSkinning), the surfaces left in the bind pose. id keeps a
        // snapshot until its entity changes; the scene instantiates every pass, as an animating entity
        // would, so the cost is a playing animation's.
        R_ClearEntityDefDynamicModel(def);
        const u32 skinStart = gs::ReadCycles();
        const idRenderModel * const model = R_EntityDefDynamicModel(def);
        const u32 packStart = gs::ReadCycles();
        s_stats.skinCycles += packStart - skinStart;

        if (model == nullptr)
        {
            continue;
        }

        // The VU path draws from the snapshot's jointsInverted (16-byte aligned, three qwords a joint).
        const idRenderModelStatic * const snapshot = skinning == ModelSkinning::Vu ? ps2::DynCast<const idRenderModelStatic *>(model) : nullptr;

        if (skinning == ModelSkinning::Vu && (snapshot == nullptr || snapshot->jointsInverted == nullptr))
        {
            continue;
        }

        const renderEntity_t & parms = def->parms;
        const u32 transform = models.transformCount++;
        const idMat3 & axis = parms.axis;
        models.transforms[transform] = {{ { axis[0].x, axis[0].y, axis[0].z, 0.0f },
                                          { axis[1].x, axis[1].y, axis[1].z, 0.0f },
                                          { axis[2].x, axis[2].y, axis[2].z, 0.0f },
                                          { parms.origin.x, parms.origin.y, parms.origin.z, 1.0f } }};
        models.depths[transform] = { parms.weaponDepthHack ? kWeaponDepthScale : 1.0f, parms.modelDepthHack };
        s_stats.depthHacks += parms.weaponDepthHack || parms.modelDepthHack != 0.0f ? 1U : 0U;
        ++s_stats.entities;

        for (int index = 0; index < model->NumSurfaces() && !full; ++index)
        {
            const modelSurface_t * const surface = model->Surface(index);
            const idMaterial * const material = surface->shader;

            if (surface->geometry != nullptr)
            {
                s_stats.skinnedVertices += static_cast<u32>(surface->geometry->numVerts);
            }

            if (material == nullptr || surface->geometry == nullptr || surface->geometry->verts == nullptr || !material->IsDrawn())
            {
                continue;
            }

            // Deforms and translucent stages draw with R7's passes.
            if (material->Deform() != DFRM_NONE || material->Coverage() == MC_TRANSLUCENT)
            {
                SkipSurface(*material);
                continue;
            }

            ++s_stats.surfaces;
            const u16 drawMaterial = level.textures != nullptr ? FindMaterial(level, material) : kNoModelMaterial;
            const bool textured = drawMaterial != kNoModelMaterial && TexturesEnabled() && BaseTextured(level.textures, drawMaterial);

            if (snapshot != nullptr)
            {
                PS2_AssertMsg((reinterpret_cast<uiptr>(snapshot->jointsInverted) & 15U) == 0, "jointsInverted is not qword aligned");

                if (!AddSkinnedSurface(models, *skin, surface->id, snapshot->jointsInverted->ToFloatPtr(), static_cast<u16>(transform), drawMaterial,
                                       textured))
                {
                    SkipSurface(*material);
                }

                continue;
            }

#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
            packer.transform = static_cast<u16>(transform);
            packer.material = drawMaterial;
            packer.textured = textured;
            AddSurface(packer, models, *surface->geometry);
            CloseBatch(packer, models);
            full = packer.full;
#endif
        }

        s_stats.packCycles += gs::ReadCycles() - packStart;
    }

    // The DMA reads the packets: written back from the data cache.
    if (models.packetBytes != start)
    {
        u8 * const buffer = models.packets + context * kModelPacketBytes;
        SyncDCache(buffer + start, buffer + models.packetBytes);
    }

    s_stats.packetBytes = models.packetBytes - start;
    s_stats.peakPacketBytes = s_stats.packetBytes > s_stats.peakPacketBytes ? s_stats.packetBytes : s_stats.peakPacketBytes;
}

const ModelStats & LastModelStats()
{
    return s_stats;
}

} // namespace ps2::renderer::world
