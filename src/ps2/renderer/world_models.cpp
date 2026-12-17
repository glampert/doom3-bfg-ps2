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

#include "ps2/fnv.h"
#include "ps2/math/math.h"
#include "ps2/renderer/dma.h"
#include "ps2/renderer/pipeline_wait.h"
#include "ps2/renderer/render_system.h"
#include "ps2/renderer/vif.h"
#include "ps2/renderer/world.h"
#include "ps2/renderer/world_batch.h"
#include "ps2/renderer/world_overlays.h"
#include "ps2/renderer/world_textures.h"
#include "ps2/system/heap.h"
#include "ps2/system/log.h"

#include <kernel.h>

#include <idlib/precompiled.h>
#include <renderer/tr_local.h>
#include <renderer/Model_local.h>
#include <renderer/RenderWorld_local.h>

#include <algorithm>
#include <cstring>

namespace ps2::renderer::world
{
namespace
{

// The world materials of recently drawn idMaterials, direct mapped by pointer.
static constexpr u32 kMaterialCache = 32;

// The box of a transform no light culls (decals, particles: never drawn in a projector phase).
static constexpr ModelBounds kUnbounded = { { -1.0e30f, -1.0e30f, -1.0e30f }, { 1.0e30f, 1.0e30f, 1.0e30f } };

// The vertex and colour block alpha: 0x80 is 1.0.
static constexpr u8 kAlpha = 0x80;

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


// The batch the packer is filling.
struct Packer
{
    u32 vertexCount;
    u32 entryCount;
    u16 transform;
    u16 material;
    bool textured; // the open surface draws its texture: its vertices take its entity's ambient light
    bool full;
    u8 ambient[3];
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

// The game entities' cooked skins (GameSkin), one per md5 model, from its first draw to the map's
// unload: the file (64-byte aligned, written back from the data cache since the DMA reads it) and in
// debug and test builds the batches' joint colours; a refused model is remembered, so it is read once.
static constexpr u32 kMaxGameSkins = 128;

struct GameSkinEntry
{
    const idRenderModel * model;
    void * file;
    u32 * colors;
    bool refused;
    u32 retryFrame; // refused for want of memory: read again from this renderer frame (0: never)
    SceneSkin skin;
};

// Frames before a skin refused for want of memory is read again.
static constexpr u32 kSkinRetryFrames = 60;

static GameSkinEntry * s_gameSkins = nullptr;
static u32 s_gameSkinCount = 0;
static u32 s_gameSkinsLoaded = 0;
// Mesh models known to have no cooked skin (the map's merged and placed models): probed once each, so a
// view never opens their files again.
static constexpr u32 kMaxUncookedRigid = 512;
static const idRenderModel * s_uncookedRigid[kMaxUncookedRigid] = {};
static u32 s_uncookedRigidCount = 0;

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
    models.draws[models.drawCount++] = { start, static_cast<u16>(qwords), packer.transform, packer.material, 0, nullptr, nullptr, nullptr, 0, 0, 0, false, nullptr, false, 0, false };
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
                u8 rgb[3] = { packer.ambient[0], packer.ambient[1], packer.ambient[2] };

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
bool AddSkinnedSurface(SceneModels & models, const SceneSkin & skin, int mesh, const float * joints, u16 transform, u16 material, bool textured,
                       bool passes, bool eyeball, const Textures * bumpTextures = nullptr)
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

    // An eyeball deform draws only as the cook baked it.
    if (surface == nullptr || (eyeball && (surface->flags & skin::kSurfaceEyeball) == 0))
    {
        return false;
    }

    // A bumped surface whose index textures the map's D3TX holds: its record, its fits and palette.
    const skin::BumpSurfaceRecord * bump = nullptr;
    const skin::BumpEntry * bumpPalette = nullptr;
    u32 bumpFirst = ~0U;
    u32 bumpLayers = 0;

    if (bumpTextures != nullptr && (surface->flags & skin::kSurfaceBumped) != 0)
    {
        for (u32 index = 0; index < sections.bumpSurfaceCount; ++index)
        {
            if (sections.surfaces + sections.bumpSurfaces[index].surface == surface)
            {
                bump = &sections.bumpSurfaces[index];
                bumpPalette = sections.bumpPalettes + skin::kBumpPaletteEntries * index;
                break;
            }
        }

        bumpFirst = bump != nullptr ? BumpTextures(bumpTextures, skin.meshHash, static_cast<u32>(mesh), bumpLayers) : ~0U;
        bump = bumpFirst != ~0U && bumpLayers == bump->layers ? bump : nullptr;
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
                                             textured || skin.colors == nullptr ? nullptr : skin.colors + index * kMaxBatchColorWords,
                                             static_cast<u16>(skin::kHeaderQwords + entryQwords + vu::kSkinColorQword),
                                             batch.paletteCount,
                                             batch.vertexCount,
                                             passes,
                                             &batch,
                                             false,
                                             0,
                                             false };

        if (bump != nullptr)
        {
            ModelDraw & draw = models.draws[models.drawCount - 1U];
            draw.bumpFit = &sections.bumpFits[bump->firstFit + (index - surface->firstBatch)];
            draw.bumpTexture = bumpFirst + draw.bumpFit->layer;
            draw.bumpPalette = bumpPalette;
            ++s_stats.bumpBatches;
        }

        ++s_stats.batches;
        s_stats.textured += textured ? 1U : 0U;
        s_stats.triangles += batch.entryCount / 3U;
        s_stats.vertices += batch.vertexCount;
        s_stats.paletteQwords += vu::kSkinPaletteJointQwords * batch.paletteCount;
    }

    return true;
}

// A sprite or tube deform's surface: at most this many vertices (eight quads), whose list packet fits
// one batch, its positions in 1/256 units around their centre.
static constexpr u32 kMaxSpriteVertices = 32;
static constexpr u32 kMaxSpriteEntries = kMaxSpriteVertices / 4U * 6U;
static constexpr float kSpritePositionUnits = 256.0f;
static_assert(4U * ListPacketWords(kMaxSpriteVertices, kMaxSpriteEntries) <= kSpritePacketBytes, "a sprite batch outgrows the sprite packets");

// The view as an entity's space sees it: the view's left and up axes and its origin.
struct LocalView
{
    idVec3 left;
    idVec3 up;
    idVec3 origin;
};

// id's R_AutospriteDeform (sprite) or R_TubeDeform (tube) of an entity's surface, in model space, then a
// list packet per pass that shows for the entity's parms (DeformPassAt) at 'time', its UVs through the
// pass's matrix, drawn by DrawModelPasses. False when the surface is not quads or too large.
bool AddDeformedSurface(SceneModels & models, u32 context, const Level & level, const srfTriangles_t & tri, const renderEntity_t & parms,
                        u16 transform, u16 material, bool sprite, const LocalView & local, float time)
{
    const int count = tri.numVerts;

    if (count <= 0 || (count & 3) != 0 || tri.numIndexes != (count >> 2) * 6 || static_cast<u32>(count) > kMaxSpriteVertices)
    {
        return false;
    }

    const idJointMat * const joints = tri.staticModelWithJoints != nullptr ? tri.staticModelWithJoints->jointsInverted : nullptr;
    idDrawVert skinned[kMaxSpriteVertices];
    float positions[kMaxSpriteVertices][3] = {};
    float base[kMaxSpriteVertices][2] = {};
    float uvs[kMaxSpriteVertices][2];
    u8 colors[kMaxSpriteVertices][4];
    u16 entries[kMaxSpriteEntries];

    for (int index = 0; index < count; ++index)
    {
        skinned[index] = idDrawVert::GetSkinnedDrawVert(tri.verts[index], joints);
        colors[index][0] = colors[index][1] = colors[index][2] = colors[index][3] = kAlpha;
    }

    const auto Set = [&](int index, const idVec3 & at, float s, float t)
    {
        positions[index][0] = at.x;
        positions[index][1] = at.y;
        positions[index][2] = at.z;
        base[index][0] = s;
        base[index][1] = t;
    };

    for (int first = 0; first < count; first += 4)
    {
        if (sprite)
        {
            // Each quad faces the view, as wide as its first corner is from its centre.
            const idVec3 mid = (skinned[first].xyz + skinned[first + 1].xyz + skinned[first + 2].xyz + skinned[first + 3].xyz) * 0.25f;
            const float radius = (skinned[first].xyz - mid).Length() * idMath::SQRT_1OVER2;
            const idVec3 left = local.left * radius;
            const idVec3 up = local.up * radius;
            Set(first + 0, mid + left + up, 0.0f, 0.0f);
            Set(first + 1, mid - left + up, 1.0f, 0.0f);
            Set(first + 2, mid - left - up, 1.0f, 1.0f);
            Set(first + 3, mid + left - up, 0.0f, 1.0f);
            continue;
        }

        // The tube: its two shortest edges' midpoints give the major axis, and each short edge turns
        // across it and the view (id's edges, indexed from the quad's first vertex as id does).
        static constexpr int kEdges[6][2] = { { 0, 1 }, { 1, 2 }, { 2, 0 }, { 3, 4 }, { 4, 5 }, { 5, 3 } };
        int nums[2] = { 0, 0 };
        float lengths[2] = { 999999.0f, 999999.0f };

        for (int edge = 0; edge < 6; ++edge)
        {
            const float length = (skinned[tri.indexes[first + kEdges[edge][0]]].xyz - skinned[tri.indexes[first + kEdges[edge][1]]].xyz).Length();

            if (length < lengths[0])
            {
                nums[1] = nums[0];
                lengths[1] = lengths[0];
                nums[0] = edge;
                lengths[0] = length;
            }
            else if (length < lengths[1])
            {
                nums[1] = edge;
                lengths[1] = length;
            }
        }

        idVec3 mid[2];

        for (int end = 0; end < 2; ++end)
        {
            mid[end] = (skinned[tri.indexes[first + kEdges[nums[end]][0]]].xyz + skinned[tri.indexes[first + kEdges[nums[end]][1]]].xyz) * 0.5f;
        }

        const idVec3 major = mid[1] - mid[0];

        for (int end = 0; end < 2; ++end)
        {
            const int i1 = tri.indexes[first + kEdges[nums[end]][0]];
            const int i2 = tri.indexes[first + kEdges[nums[end]][1]];
            const float half = 0.5f * lengths[end];
            idVec3 minor;
            minor.Cross(major, mid[end] - local.origin);
            minor.Normalize();
            const idVec2 st1 = skinned[i1].GetTexCoord();
            const idVec2 st2 = skinned[i2].GetTexCoord();
            Set(i1, end != 0 ? mid[end] - half * minor : mid[end] + half * minor, st1.x, st1.y);
            Set(i2, end != 0 ? mid[end] + half * minor : mid[end] - half * minor, st2.x, st2.y);
        }
    }

    u32 entryCount = 0;

    for (int index = 0; index < tri.numIndexes; ++index)
    {
        const int vertex = sprite ? (index / 6) * 4 + (index % 6 < 3 ? index % 6 : (index % 6 == 3 ? 0 : index % 6 - 2)) : tri.indexes[index];
        entries[entryCount++] = static_cast<u16>(static_cast<u32>(vertex) | (index % 3 < 2 ? kEntryAdc : 0U));
    }

    // Positions about their centre.
    float low[3] = { positions[0][0], positions[0][1], positions[0][2] };
    float high[3] = { low[0], low[1], low[2] };

    for (int vertex = 1; vertex < count; ++vertex)
    {
        for (u32 axis = 0; axis < 3; ++axis)
        {
            low[axis] = math::Minf(low[axis], positions[vertex][axis]);
            high[axis] = math::Maxf(high[axis], positions[vertex][axis]);
        }
    }

    const float extent = math::Maxf(math::Maxf(high[0] - low[0], high[1] - low[1]), high[2] - low[2]) * 0.5f;
    const float units = extent * kSpritePositionUnits > 32000.0f ? 32000.0f / extent : kSpritePositionUnits;
    const u32 room = (4U * ListPacketWords(static_cast<u32>(count), entryCount) + 15U) & ~15U;

    for (u32 pass = 0; pass < PassCount(level.textures, material); ++pass)
    {
        bool transformed = false;
        float matrix[6];

        if (PassDeform(level.textures, material, pass) == 0 || !DeformPassAt(level.textures, material, pass, time, parms.shaderParms, transformed, matrix))
        {
            continue;
        }

        if (models.drawCount == kMaxModelDraws || models.spriteBytes + room > kSpritePacketBytes)
        {
            ++s_stats.dropped;
            continue;
        }

        for (int vertex = 0; vertex < count; ++vertex)
        {
            const float s = base[vertex][0];
            const float t = base[vertex][1];
            uvs[vertex][0] = transformed ? matrix[0] * s + matrix[1] * t + matrix[2] : s;
            uvs[vertex][1] = transformed ? matrix[3] * s + matrix[4] * t + matrix[5] : t;
        }

        const ListBatch batch = { static_cast<u32>(count),
                                  entryCount,
                                  positions,
                                  uvs,
                                  colors,
                                  entries,
                                  { (low[0] + high[0]) * 0.5f, (low[1] + high[1]) * 0.5f, (low[2] + high[2]) * 0.5f },
                                  units };
        u32 * const start = static_cast<u32 *>(static_cast<void *>(models.spritePackets + context * kSpritePacketBytes + models.spriteBytes));
        const u32 qwords = WriteListPacket(start, batch);
        models.spriteBytes += qwords * 16U;
        models.draws[models.drawCount++] = { start, static_cast<u16>(qwords), transform, material, 0, nullptr, nullptr, nullptr, 0, 0, 0, true, nullptr, true,
                                             static_cast<u8>(pass), false };
        ++s_stats.sprites;
        ++s_stats.batches;
        ++s_stats.textured;
        s_stats.triangles += entryCount / 3U;
        s_stats.vertices += static_cast<u32>(count);
    }

    return true;
}

// A decal's batch: its vertices (MAX_DECAL_VERTS, 18) and entries, whose list packet fits the decals'.
static constexpr float kDecalPositionUnits = 256.0f;

// ------------------------------------------------------------------------------------------------
// Blob shadows (CHARACTER_SHADOWS.md, SH1): a soft dark disc on the floor under each character a view
// draws, the nearest kMaxBlobShadows within kBlobRange of the eye, as a decal-like quad with the cook's
// _ps2/blobshadow material (a darken by its image's alpha, faded by the vertex alpha) under the decals'
// depth nudge. It lies flat at the entity's origin, which is an actor's feet: a trace of the cooked
// world's triangles cost 4.8 ms of debug EE time (the BSP's alone misses grate floors), too much for
// characters that move. An entity counts as a character when its bounds stand kBlobMinHeight tall from
// within kBlobFootReach of its origin: a body, not its head (an entity of its own, its origin at the
// neck) or a prop in its hands.
// ------------------------------------------------------------------------------------------------

static idCVar s_shadows("ps2_shadows", "1", CVAR_SYSTEM | CVAR_INTEGER, "character shadows: 0 none, 1 blob (2 planar, 3 stencil: not built yet)",
                        0.0f, 3.0f);
static constexpr const char * kBlobShadowMaterial = "_ps2/blobshadow";

// A projected light's glow in a mirror's view (OFFSCREEN_RENDERING.md): the cook's _ps2/lightglow (an additive
// radial image times the vertex colour), a square kGlowRadius to each side facing the camera, kGlowLift toward it,
// its colour the light's times the cosine between the light's direction and the camera's to the fourth power
// (none under kGlowMinWeight), at most kMaxLightGlows a view. A mirror's view draws no lights: this is where the
// player sees their flashlight pointed at it.
static constexpr const char * kLightGlowMaterial = "_ps2/lightglow";
static constexpr float kGlowRadius = 12.0f;
static constexpr float kGlowLift = 6.0f;
static constexpr float kGlowMinWeight = 0.05f;
static constexpr u32 kMaxLightGlows = 4;
static const Level * s_glowLevel = nullptr;
static u16 s_glowMaterial = 0;
static u32 s_glowFrame = ~0U;
#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
static bool s_lightGlowsEnabled = true;
#endif
static constexpr u32 kMaxBlobShadows = 16;
static constexpr u32 kMaxBlobCandidates = 64;
static constexpr float kBlobRange = 1536.0f;
static constexpr float kBlobSizeScale = 1.2f;
static constexpr float kBlobLift = 0.5f;
static constexpr float kBlobMinHeight = 32.0f;
static constexpr float kBlobFootReach = 16.0f;

struct BlobCandidate
{
    float distanceSquared;
    idVec3 origin;
    float radius;
    float fade;
    u32 transform;
    idVec3 lean;
    idBounds box;
};

// Planar shadows (CHARACTER_SHADOWS.md, SH2): the nearest kMaxPlanarShadows candidates whose light leans
// kMinPlanarLean or more one way get one instead of a blob. The direction is tilted up to kMinPlanarRise
// (a shadow at most about twice its caster's height long).
static constexpr float kMinPlanarLean = 0.2f;
static constexpr float kMinPlanarRise = 0.5f;
static PlanarShadows s_planar = {};

// Light shadows (SH2b): the direction from the light to the caster's middle, tilted up to kMinLightRise
// (a shadow at most about six and a half times its caster's height long; a light level with or below
// the middle casts none onto the floor).
static constexpr float kMinLightRise = 0.15f;
static LightShadows s_lightShadows = {};
// Off by default: the flashlight's, the light seen most, fall almost behind their casters from the eye, too little
// to see for a second draw of each caster.
static idCVar s_lightShadowsCvar("ps2_lightShadows", "0", CVAR_SYSTEM | CVAR_BOOL,
                                 "characters cast shadows from projected lights (the flashlight, lamps, fireballs) where ps2_shadows draws any");

// ------------------------------------------------------------------------------------------------
// Bump mapping (docs/plans/BUMP_MAPPING.md, BM2): the view weapon's bumped batches draw again, the frame
// multiplied by the alpha of a CLUT relit per batch: each palette entry's normal against the entity's
// light turned into its layer's space (WriteBumpClut, world_batch.cpp). The light is the probes' lean, or from
// straight above without one; s grows with how much the probes' lights agree.
// ------------------------------------------------------------------------------------------------

#if PS2_D3BFG_DEBUG
static constexpr const char * kBumpDefault = "1";
#else
static constexpr const char * kBumpDefault = "0";
#endif
static idCVar s_bump("ps2_bump", kBumpDefault, CVAR_SYSTEM | CVAR_INTEGER, "bump mapping: 0 off, 1 the view weapon (2 the nearest characters: not built yet)",
                     0.0f, 2.0f);
static constexpr float kBumpMinLean = 0.05f;
static constexpr float kBumpBaseStrength = 0.35f;
static constexpr float kBumpLeanStrength = 0.5f;

// The last pass that listed bumped batches, and how many: the MODELS line keeps them for a frame after, since
// a redraw between frames (a console command's) lists the models again without the player's view weapon.
static u32 s_bumpListedFrame = ~0U;
static u32 s_bumpListed = 0;

// The bump light of transform 'transform': the probes' lean in the entity's axes (id's R_GlobalVectorToLocal).
static void SetBumpLight(u32 transform, const float (&lean)[3], const idMat3 & axis)
{
    const idVec3 world(lean[0], lean[1], lean[2]);
    const float length = world.Length();
    const idVec3 direction = length > kBumpMinLean ? world / length : idVec3(0.0f, 0.0f, 1.0f);
    const float light[4] = { direction * axis[0], direction * axis[1], direction * axis[2],
                             kBumpBaseStrength + kBumpLeanStrength * math::Minf(length, 1.0f) };
    SetModelBumpLight(transform, light);
}

// FNV-1a of a model's name, lowercase, as the cook keys a D3TX bump record (BumpMeshHash).
static u32 MeshHash(const char * name)
{
    u32 hash = kFnv1a32Basis;

    for (const char * c = name; *c != '\0'; ++c)
    {
        const char lower = *c >= 'A' && *c <= 'Z' ? static_cast<char>(*c - 'A' + 'a') : *c;
        hash = Fnv1a32Byte(hash, static_cast<u8>(lower));
    }

    return hash;
}

static BlobCandidate s_blobCandidates[kMaxBlobCandidates];
static u32 s_blobCandidateCount = 0;
static const Level * s_blobLevel = nullptr;
static u16 s_blobMaterial = kNoModelMaterial;
static bool s_blobRungLogged = false;

// The level's blob material (kNoModelMaterial when its cook has none), found once a level.
static u16 BlobMaterial(const Level & level)
{
    if (s_blobLevel != &level)
    {
        s_blobLevel = &level;
        s_blobMaterial = kNoModelMaterial;

        for (u32 index = 0; index < level.sections.materialCount && level.textures != nullptr; ++index)
        {
            if (strcmp(level.sections.strings + level.sections.materials[index].nameOffset, kBlobShadowMaterial) == 0 &&
                PassCount(level.textures, index) != 0)
            {
                s_blobMaterial = static_cast<u16>(index);
                break;
            }
        }
    }

    return s_blobMaterial;
}

// The level's light glow material (kNoModelMaterial when its cook has none), found once a level.
static u16 GlowMaterial(const Level & level)
{
    if (s_glowLevel != &level)
    {
        s_glowLevel = &level;
        s_glowMaterial = kNoModelMaterial;

        for (u32 index = 0; index < level.sections.materialCount && level.textures != nullptr; ++index)
        {
            if (strcmp(level.sections.strings + level.sections.materials[index].nameOffset, kLightGlowMaterial) == 0 &&
                PassCount(level.textures, index) != 0)
            {
                s_glowMaterial = static_cast<u16>(index);
                break;
            }
        }
    }

    return s_glowMaterial;
}

// Whether the view draws blob shadows: ps2_shadows 1 or 2 (planar, which falls back to blobs) or a rung not
// built yet (logged once), in a textured player view of a level cooked with the material.
static bool BlobsEnabled(const Level & level)
{
    const int rung = s_shadows.GetInteger();

    if (rung > 2 && !s_blobRungLogged)
    {
        s_blobRungLogged = true;
        Log(LogLevel::Warning, "[D3BFG] MODELS ps2_shadows %d is not built yet: drawing planar and blob shadows\n", rung);
    }

    return rung >= 1 && TexturesEnabled() && level.textures != nullptr && BlobMaterial(level) != kNoModelMaterial;
}

// The row matrix flattening world points onto the plane z = 'height' along 'toward' (the direction toward
// the light, its z at least kMinPlanarRise): p - toward x (p.z - height) / toward.z.
static math::Mat4 FlattenMatrix(const idVec3 & toward, float height)
{
    const float x = toward.x / toward.z;
    const float y = toward.y / toward.z;
    return {{ { 1.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f, 0.0f }, { -x, -y, 0.0f, 0.0f }, { x * height, y * height, height, 1.0f } }};
}

// The direction toward a light: 'lean' normalized, tilted up to 'minRise'.
static idVec3 PlanarDirection(const idVec3 & lean, float minRise = kMinPlanarRise)
{
    idVec3 toward = lean;
    toward.Normalize();

    if (toward.z < minRise)
    {
        const float across = idMath::Sqrt(toward.x * toward.x + toward.y * toward.y);
        const float keep = idMath::Sqrt(1.0f - minRise * minRise);
        toward = across > 1.0e-4f ? idVec3(toward.x / across * keep, toward.y / across * keep, minRise) : idVec3(0.0f, 0.0f, 1.0f);
    }

    return toward;
}

// Grows 'rect' (GS pixels) by the screen rectangle of the flattened corners of 'box' (all of the frame when one
// lies behind the eye).
static void AddShadowRect(const viewDef_t & view, const idBounds & box, const math::Mat4 & flatten, gs::PixelRect & rect, bool & any)
{
    const int width = gs::Width();
    const int height = gs::Height();
    const renderView_t & camera = view.renderView;

    for (u32 corner = 0; corner < 8; ++corner)
    {
        const idVec3 point(box[(corner & 1U) != 0 ? 1 : 0].x, box[(corner & 2U) != 0 ? 1 : 0].y, box[(corner & 4U) != 0 ? 1 : 0].z);
        const idVec3 flat(point.x + point.z * flatten.m[2][0] + flatten.m[3][0], point.y + point.z * flatten.m[2][1] + flatten.m[3][1], flatten.m[3][2]);

        if ((flat - camera.vieworg) * camera.viewaxis[0] < 1.0f)
        {
            rect = { 0, 0, width - 1, height - 1 };
            any = true;
            return;
        }

        idVec3 ndc;
        R_GlobalToNormalizedDeviceCoordinates(flat, ndc);
        // A corner off the screen (a gib thrown past its edge) clamps onto it first: its box could not be
        // inverted then, and a projection near the eye's plane cannot overflow the conversion.
        const float sx = Min(Max((ndc.x * 0.5f + 0.5f) * static_cast<float>(width), 0.0f), static_cast<float>(width - 1));
        const float sy = Min(Max((0.5f - ndc.y * 0.5f) * static_cast<float>(height), 0.0f), static_cast<float>(height - 1));
        const int x = static_cast<int>(sx);
        const int y = static_cast<int>(sy);
        const gs::PixelRect point2 = { Max(0, x - 2), Max(0, y - 2), Min(width - 1, x + 2), Min(height - 1, y + 2) };

        if (!any)
        {
            rect = point2;
            any = true;
            continue;
        }

        rect = { Min(rect.x0, point2.x0), Min(rect.y0, point2.y0), Max(rect.x1, point2.x1), Max(rect.y1, point2.y1) };
    }
}

// Writes a square of 'material' into the decals' buffer: 'centre', 'radius' along 'across' and 'along' to each
// side, under 'transform' (the world's: identity), a list packet a pass. Each vertex takes the pass's colour
// times 'tint' (its RGB the identity 0x80 unless 'tintColor': a darken reads only the alpha).
static bool AddDecalQuad(SceneModels & models, u32 context, const Level & level, u16 material, u16 transform, const idVec3 & centre,
                         const idVec3 & across, const idVec3 & along, float radius, const float (&tint)[4], bool tintColor)
{
    const u32 passes = PassCount(level.textures, material);
    float positions[4][3];
    float uvs[4][2];
    u8 colors[4][4];
    static constexpr u16 kEntries[6] = { 0, 1, 2, 0, 2, 3 };
    u16 entries[6];

    for (u32 corner = 0; corner < 4; ++corner)
    {
        const float s = (corner == 1 || corner == 2) ? 1.0f : 0.0f;
        const float t = corner >= 2 ? 1.0f : 0.0f;
        const idVec3 at = centre + across * ((s * 2.0f - 1.0f) * radius) + along * ((t * 2.0f - 1.0f) * radius);
        positions[corner][0] = at.x;
        positions[corner][1] = at.y;
        positions[corner][2] = at.z;
        uvs[corner][0] = s;
        uvs[corner][1] = t;
    }

    for (u32 entry = 0; entry < 6; ++entry)
    {
        entries[entry] = static_cast<u16>(kEntries[entry] | (entry % 3U < 2U ? kEntryAdc : 0U));
    }

    const float units = radius * kDecalPositionUnits > 32000.0f ? 32000.0f / radius : kDecalPositionUnits;
    const u32 room = (4U * ListPacketWords(4, 6) + 15U) & ~15U;
    bool drawn = false;

    for (u32 pass = 0; pass < passes; ++pass)
    {
        u32 color[4];

        if (!PassColorAt(level.textures, material, pass, 0.0f, color))
        {
            continue;
        }

        if (models.drawCount == kMaxModelDraws || models.decalBytes + room > kDecalPacketBytes)
        {
            return drawn;
        }

        for (u32 corner = 0; corner < 4; ++corner)
        {
            for (u32 channel = 0; channel < 4; ++channel)
            {
                const float value = channel == 3 || tintColor ? static_cast<float>(color[channel]) * tint[channel] : static_cast<float>(kAlpha);
                colors[corner][channel] = static_cast<u8>(math::Minf(value + 0.5f, 255.0f));
            }
        }

        const ListBatch batch = { 4, 6, positions, uvs, colors, entries, { centre.x, centre.y, centre.z }, units };
        u32 * const start = static_cast<u32 *>(static_cast<void *>(models.decalPackets + context * kDecalPacketBytes + models.decalBytes));
        const u32 qwords = WriteListPacket(start, batch);
        models.decalBytes += qwords * 16U;
        models.draws[models.drawCount++] = { start, static_cast<u16>(qwords), transform, material, 0, nullptr, nullptr, nullptr, 0, 0, 0, true, nullptr, true,
                                             static_cast<u8>(pass), true };
        drawn = true;
        ++s_stats.batches;
        ++s_stats.textured;
        s_stats.triangles += 2U;
        s_stats.vertices += 4U;
    }

    return drawn;
}

// Writes one blob: a flat quad at 'feet' (lifted kBlobLift), 'radius' to each side, its darkness scaled by
// 'fade' (the darken pass's colour is its alpha alone: the blend reads As), under 'transform'.
static bool AddBlobShadow(SceneModels & models, u32 context, const Level & level, u16 transform, const idVec3 & feet, float radius, float fade)
{
    const float tint[4] = { 1.0f, 1.0f, 1.0f, fade };
    return AddDecalQuad(models, context, level, BlobMaterial(level), transform, feet + idVec3(0.0f, 0.0f, kBlobLift), idVec3(1.0f, 0.0f, 0.0f),
                        idVec3(0.0f, 1.0f, 0.0f), radius, tint, false);
}
static_assert(4U * ListPacketWords(MAX_DECAL_VERTS, MAX_DECAL_INDEXES) <= kDecalPacketBytes, "a decal batch outgrows the decal packets");

// An entity's decals (idRenderModelDecal, built when a view last saw it; RENDERING_ARCHITECTURE.md 13.2),
// each a list packet a pass of its material, under 'transform' (the entity's matrix, its depth nudged
// toward the eye): its vertices in the entity's space, their colours id's fade at 'time' (milliseconds,
// R_CopyDecalSurface's: decalInfo's start colour to its end over its fade time, times each vertex's depth
// fade). A darken pass takes the fade through the vertex alpha (the colour's luminance, as id's
// src_color, its channel for a pass a channel, or its alpha for kPackPassFadeAlpha); another pass takes
// its own colour, as id draws a stage without vertexColor.
void SkipSurface(const idMaterial & material);

void AddDecals(SceneModels & models, u32 context, const Level & level, const idRenderModelDecal & decals, u16 transform, int time)
{
    const float seconds = static_cast<float>(time) * 0.001f;

    for (unsigned int slot = decals.FirstDecal(); slot < decals.NextDecal(); ++slot)
    {
        const decal_t & decal = decals.Decal(slot);

        if (decal.material == nullptr || decal.numVerts < 3 || decal.numIndexes < 3)
        {
            continue;
        }

        const decalInfo_t info = decal.material->GetDecalInfo();
        const int delta = time - decal.startTime;

        if (delta > info.stayTime + info.fadeTime)
        {
            continue;
        }

        const float f = delta > info.stayTime && info.fadeTime > 0 ? static_cast<float>(delta - info.stayTime) / static_cast<float>(info.fadeTime) : 0.0f;
        float fade[4];

        for (int channel = 0; channel < 4; ++channel)
        {
            fade[channel] = idMath::ClampFloat(0.0f, 1.0f, info.start[channel] + (info.end[channel] - info.start[channel]) * f);
        }

        const u16 material = FindMaterial(level, decal.material);
        const u32 passes = material != kNoModelMaterial ? PassCount(level.textures, material) : 0U;

        if (passes == 0)
        {
            ++s_stats.decalsLeftOut;
            SkipSurface(*decal.material);
            continue;
        }

        const u32 count = static_cast<u32>(decal.numVerts);
        const u32 entryCount = static_cast<u32>(decal.numIndexes);
        float positions[MAX_DECAL_VERTS][3];
        float base[MAX_DECAL_VERTS][2];
        float uvs[MAX_DECAL_VERTS][2];
        u8 colors[MAX_DECAL_VERTS][4];
        u16 entries[MAX_DECAL_INDEXES];
        float low[3] = { decal.verts[0].xyz.x, decal.verts[0].xyz.y, decal.verts[0].xyz.z };
        float high[3] = { low[0], low[1], low[2] };

        for (u32 vertex = 0; vertex < count; ++vertex)
        {
            const idVec3 & at = decal.verts[vertex].xyz;
            const idVec2 st = decal.verts[vertex].GetTexCoord();
            positions[vertex][0] = at.x;
            positions[vertex][1] = at.y;
            positions[vertex][2] = at.z;
            base[vertex][0] = st.x;
            base[vertex][1] = st.y;

            for (u32 axis = 0; axis < 3; ++axis)
            {
                low[axis] = math::Minf(low[axis], positions[vertex][axis]);
                high[axis] = math::Maxf(high[axis], positions[vertex][axis]);
            }
        }

        for (u32 entry = 0; entry < entryCount; ++entry)
        {
            entries[entry] = static_cast<u16>(static_cast<u32>(decal.indexes[entry]) | (entry % 3U < 2U ? kEntryAdc : 0U));
        }

        const float extent = math::Maxf(math::Maxf(high[0] - low[0], high[1] - low[1]), high[2] - low[2]) * 0.5f;
        const float units = extent * kDecalPositionUnits > 32000.0f ? 32000.0f / extent : kDecalPositionUnits;
        const u32 room = (4U * ListPacketWords(count, entryCount) + 15U) & ~15U;
        bool drawn = false;

        for (u32 pass = 0; pass < passes; ++pass)
        {
            u32 color[4];

            if (!PassColorAt(level.textures, material, pass, seconds, color))
            {
                continue;
            }

            if (models.drawCount == kMaxModelDraws || models.decalBytes + room > kDecalPacketBytes)
            {
                ++s_stats.decalsLeftOut;
                break;
            }

            // A darken pass's fade: its colour channel's (a coloured darken drawn a channel a pass), the
            // alpha (kPackPassFadeAlpha), else the colour's luminance.
            const PassPhase phase = PassPhaseOf(level.textures, material, pass);
            const bool darken = phase >= PassPhase::Darken && phase <= PassPhase::DarkenBlue;
            const u32 darkened = darken ? PassChannel(level.textures, material, pass) : 0U;
            const float strength = !darken                                         ? 1.0f
                                   : darkened != 0                                 ? fade[darkened - 1U]
                                   : PassFadeAlpha(level.textures, material, pass) ? fade[3]
                                                                                   : 0.299f * fade[0] + 0.587f * fade[1] + 0.114f * fade[2];

            for (u32 vertex = 0; vertex < count; ++vertex)
            {
                const float depthFade = decal.vertDepthFade[vertex];

                for (u32 channel = 0; channel < 4; ++channel)
                {
                    // A darken pass's colour is its alpha alone (the blend reads As).
                    const float value = darken ? (channel == 3 ? static_cast<float>(color[3]) * strength * depthFade : static_cast<float>(kAlpha))
                                               : static_cast<float>(color[channel]);
                    colors[vertex][channel] = static_cast<u8>(math::Minf(value + 0.5f, 255.0f));
                }
            }

            float matrix[6];
            const bool transformed = PassMatrixAt(level.textures, material, pass, seconds, matrix);

            for (u32 vertex = 0; vertex < count; ++vertex)
            {
                const float s = base[vertex][0];
                const float t = base[vertex][1];
                uvs[vertex][0] = transformed ? matrix[0] * s + matrix[1] * t + matrix[2] : s;
                uvs[vertex][1] = transformed ? matrix[3] * s + matrix[4] * t + matrix[5] : t;
            }

            const ListBatch batch = { count,
                                      entryCount,
                                      positions,
                                      uvs,
                                      colors,
                                      entries,
                                      { (low[0] + high[0]) * 0.5f, (low[1] + high[1]) * 0.5f, (low[2] + high[2]) * 0.5f },
                                      units };
            u32 * const start = static_cast<u32 *>(static_cast<void *>(models.decalPackets + context * kDecalPacketBytes + models.decalBytes));
            const u32 qwords = WriteListPacket(start, batch);
            models.decalBytes += qwords * 16U;
            models.draws[models.drawCount++] = { start, static_cast<u16>(qwords), transform, material, 0, nullptr, nullptr, nullptr, 0, 0, 0, true, nullptr, true,
                                                 static_cast<u8>(pass), true };
            drawn = true;
            ++s_stats.decalBatches;
            ++s_stats.batches;
            ++s_stats.textured;
            s_stats.triangles += entryCount / 3U;
            s_stats.vertices += count;
            s_stats.decalVertices += count;
        }

        s_stats.decals += drawn ? 1U : 0U;
    }
}

// ------------------------------------------------------------------------------------------------
// Particles (RENDERING_ARCHITECTURE.md 13.1)
// ------------------------------------------------------------------------------------------------

// A particle batch: 12 of id's quads (four vertices and six indexes each), whose list packet fits the
// input half.
static constexpr u32 kParticleBatchVertices = 48;
static constexpr u32 kParticleBatchEntries = 72;
static constexpr float kParticlePositionUnits = 256.0f;
static_assert(4U * ListPacketWords(kParticleBatchVertices, kParticleBatchEntries) <= kParticlePacketBytes,
              "a particle batch outgrows the particle packets");

// The smoke the game emits (idSmokeParticles: muzzle smoke, impact smoke, blood puffs) is one render
// entity whose callback builds every live puff into this model.
static constexpr const char * kSmokeSnapshotName = "_SmokeParticle_Snapshot_";

bool IsParticleModel(const idRenderModel & model)
{
    return ps2::DynCast<const idRenderModelPrt *>(&model) != nullptr || idStr::Cmp(model.Name(), kSmokeSnapshotName) == 0;
}

// A particle surface (id's quads, built on the EE by idRenderModelPrt or the smoke's callback, in the
// entity's space) as list packets of 12 quads, each drawn once a pass of its material under 'transform'.
// The quads' colours are id's (the stage's colour, fades and the entity's), which the materials take
// through vertexColor: an add or alpha pass multiplies its colour by them; a darken pass (blood's
// gl_zero, gl_one_minus_src_color) takes them as its strength in the vertex alpha, as AddDecals does.
// False when a batch found no room.
bool AddParticleSurface(SceneModels & models, u32 context, const Level & level, const srfTriangles_t & tri, u16 transform, u16 material, float seconds)
{
    const u32 passes = PassCount(level.textures, material);
    const u32 triangles = static_cast<u32>(tri.numIndexes) / 3U;
    u32 triangle = 0;

    while (triangle < triangles)
    {
        // The batch's vertex range starts at its first triangle's lowest index: id's quads are
        // consecutive, so the next triangles' corners stay within the batch's 48 vertices.
        const triIndex_t * const first = tri.indexes + triangle * 3U;
        const u32 base = std::min(std::min(static_cast<u32>(first[0]), static_cast<u32>(first[1])), static_cast<u32>(first[2]));
        u32 top = base;
        u16 entries[kParticleBatchEntries];
        u32 entryCount = 0;

        while (triangle < triangles && entryCount + 3U <= kParticleBatchEntries)
        {
            const triIndex_t * const corners = tri.indexes + triangle * 3U;
            bool inside = true;

            for (u32 corner = 0; corner < 3; ++corner)
            {
                const u32 index = static_cast<u32>(corners[corner]);
                inside = inside && index >= base && index < base + kParticleBatchVertices;
            }

            if (!inside)
            {
                break;
            }

            for (u32 corner = 0; corner < 3; ++corner)
            {
                const u32 index = static_cast<u32>(corners[corner]);
                top = std::max(top, index);
                entries[entryCount] = static_cast<u16>((index - base) | (corner < 2U ? kEntryAdc : 0U));
                ++entryCount;
            }

            ++triangle;
        }

        if (entryCount == 0)
        {
            // A triangle wider than a batch: id's quads never are.
            ++triangle;
            continue;
        }

        const u32 count = top - base + 1U;
        float positions[kParticleBatchVertices][3];
        float st[kParticleBatchVertices][2];
        float uvs[kParticleBatchVertices][2];
        u8 colors[kParticleBatchVertices][4];
        const idDrawVert * const verts = tri.verts + base;
        float low[3] = { verts[0].xyz.x, verts[0].xyz.y, verts[0].xyz.z };
        float high[3] = { low[0], low[1], low[2] };

        for (u32 vertex = 0; vertex < count; ++vertex)
        {
            const idVec2 texCoord = verts[vertex].GetTexCoord();
            positions[vertex][0] = verts[vertex].xyz.x;
            positions[vertex][1] = verts[vertex].xyz.y;
            positions[vertex][2] = verts[vertex].xyz.z;
            st[vertex][0] = texCoord.x;
            st[vertex][1] = texCoord.y;

            for (u32 axis = 0; axis < 3; ++axis)
            {
                low[axis] = math::Minf(low[axis], positions[vertex][axis]);
                high[axis] = math::Maxf(high[axis], positions[vertex][axis]);
            }
        }

        const float extent = math::Maxf(math::Maxf(high[0] - low[0], high[1] - low[1]), high[2] - low[2]) * 0.5f;
        const float units = extent * kParticlePositionUnits > 32000.0f ? 32000.0f / extent : kParticlePositionUnits;
        const u32 room = (4U * ListPacketWords(count, entryCount) + 15U) & ~15U;

        for (u32 pass = 0; pass < passes; ++pass)
        {
            u32 color[4];

            if (!PassColorAt(level.textures, material, pass, seconds, color))
            {
                continue;
            }

            if (models.drawCount == kMaxModelDraws || models.particleBytes + room > kParticlePacketBytes)
            {
                return false;
            }

            const PassPhase phase = PassPhaseOf(level.textures, material, pass);
            const bool darken = phase >= PassPhase::Darken && phase <= PassPhase::DarkenBlue;
            const u32 darkened = darken ? PassChannel(level.textures, material, pass) : 0U;
            const bool fadeAlpha = darken && PassFadeAlpha(level.textures, material, pass);

            for (u32 vertex = 0; vertex < count; ++vertex)
            {
                const u8 * const rgba = verts[vertex].color;

                for (u32 channel = 0; channel < 4; ++channel)
                {
                    float value = static_cast<float>(color[channel]) * static_cast<float>(rgba[channel]) * (1.0f / 255.0f);

                    if (darken)
                    {
                        const float strength = darkened != 0 ? static_cast<float>(rgba[darkened - 1U])
                                               : fadeAlpha   ? static_cast<float>(rgba[3])
                                                             : 0.299f * static_cast<float>(rgba[0]) + 0.587f * static_cast<float>(rgba[1]) +
                                                                 0.114f * static_cast<float>(rgba[2]);
                        // A darken pass's colour is its alpha alone (the blend reads As).
                        value = channel == 3 ? static_cast<float>(color[3]) * strength * (1.0f / 255.0f) : static_cast<float>(kAlpha);
                    }

                    colors[vertex][channel] = static_cast<u8>(math::Minf(value + 0.5f, 255.0f));
                }
            }

            float matrix[6];
            const bool transformed = PassMatrixAt(level.textures, material, pass, seconds, matrix);

            for (u32 vertex = 0; vertex < count; ++vertex)
            {
                const float s = st[vertex][0];
                const float t = st[vertex][1];
                uvs[vertex][0] = transformed ? matrix[0] * s + matrix[1] * t + matrix[2] : s;
                uvs[vertex][1] = transformed ? matrix[3] * s + matrix[4] * t + matrix[5] : t;
            }

            const ListBatch batch = { count,
                                      entryCount,
                                      positions,
                                      uvs,
                                      colors,
                                      entries,
                                      { (low[0] + high[0]) * 0.5f, (low[1] + high[1]) * 0.5f, (low[2] + high[2]) * 0.5f },
                                      units };
            u32 * const start = static_cast<u32 *>(static_cast<void *>(models.particlePackets + context * kParticlePacketBytes + models.particleBytes));
            const u32 qwords = WriteListPacket(start, batch);
            models.particleBytes += qwords * 16U;
            models.draws[models.drawCount++] = { start, static_cast<u16>(qwords), transform, material, 0, nullptr, nullptr, nullptr, 0, 0, 0, true, nullptr, true,
                                                 static_cast<u8>(pass), true };
            ++s_stats.particleBatches;
            ++s_stats.batches;
            ++s_stats.textured;
            s_stats.triangles += entryCount / 3U;
            s_stats.vertices += count;
            s_stats.particleQuads += pass == 0 ? entryCount / 6U : 0U;
        }
    }

    return true;
}

// ------------------------------------------------------------------------------------------------
// Entity quads: flares, sprite flares, lock lights (the map's D3EQ)
// ------------------------------------------------------------------------------------------------

// id's flare (R_FlareDeform): 16 vertices and 18 triangles around the quad, fanned out by the spread.
static constexpr u32 kFlareVertices = 16;
static constexpr u32 kFlareEntries = 54;
static constexpr u16 kFlareTriangles[kFlareEntries] = { 0,  4, 5,  0, 5,  6,  0, 6, 7,  0, 7,  1,  1, 7, 8,  1, 8,  9,  15, 4, 0, 15, 0,  3, 3, 0, 1,
                                                        3,  1, 2,  2, 1,  9,  2, 9, 10, 14, 15, 3, 14, 3, 13, 13, 3, 2, 13, 2, 12, 12, 2, 11, 11, 2, 10 };
static constexpr float kQuadPositionUnits = 256.0f;

// Plain quads of one entity and material share a list packet, up to this many (a pane of glass is hundreds).
static constexpr u32 kPlainQuadsPerBatch = 12;
static constexpr u32 kQuadBatchVertices = 4U * kPlainQuadsPerBatch > kFlareVertices ? 4U * kPlainQuadsPerBatch : kFlareVertices;
static constexpr u32 kQuadBatchEntries = 6U * kPlainQuadsPerBatch > kFlareEntries ? 6U * kPlainQuadsPerBatch : kFlareEntries;
static_assert(4U * ListPacketWords(kQuadBatchVertices, kQuadBatchEntries) <= kParticlePacketBytes, "an entity quad batch outgrows the particle packets");

// Draws entity quads 'index' to 'index + run' (one quad, or a run of plain quads of one material) under
// 'transform' for the entity whose render parms are 'parms': each pass of their material that its entity's
// parms let draw, its colour from them (and a flare's fade by the angle to the eye, its vertex colours) in
// the vertices, as list packets in the particles' buffer.
bool AddEntityQuad(SceneModels & models, u32 context, const Level & level, u32 index, u32 run, const renderEntity_t & parms, u16 transform,
                   const idVec3 & eye, const LocalView & local, float seconds)
{
    const quads::QuadRecord & quad = level.quads->view.quads[index];
    const u16 material = level.quads->materials[index];
    PS2_AssertMsg(run >= 1 && run <= kPlainQuadsPerBatch && (run == 1 || quad.kind == quads::kPlain), "entity quad run");

    if (material == kNoQuadMaterial || PassCount(level.textures, material) == 0)
    {
        return false;
    }

    float positions[kQuadBatchVertices][3];
    float uvs[kQuadBatchVertices][2];
    u8 shade[kQuadBatchVertices];
    u16 entries[kQuadBatchEntries];
    u32 count = 4;
    u32 entryCount = 6;
    const idVec3 corner[4] = { idVec3(quad.corners[0][0], quad.corners[0][1], quad.corners[0][2]),
                               idVec3(quad.corners[1][0], quad.corners[1][1], quad.corners[1][2]),
                               idVec3(quad.corners[2][0], quad.corners[2][1], quad.corners[2][2]),
                               idVec3(quad.corners[3][0], quad.corners[3][1], quad.corners[3][2]) };

    const auto Set = [&](u32 vertex, const idVec3 & at, float s, float t, u8 value)
    {
        positions[vertex][0] = at.x;
        positions[vertex][1] = at.y;
        positions[vertex][2] = at.z;
        uvs[vertex][0] = s;
        uvs[vertex][1] = t;
        shade[vertex] = value;
    };

    if (quad.kind == quads::kFlare)
    {
        // The quad's plane faces the eye, or the flare draws nothing.
        idPlane plane;
        plane.FromPoints(corner[0], corner[1], corner[2]);
        const float distance = eye * plane.Normal() + plane[3];

        if (distance <= 0.0f)
        {
            return false;
        }

        const idVec3 centre = (corner[0] + corner[1] + corner[2] + corner[3]) * 0.25f;
        idVec3 toCentre = eye - centre;
        toCentre.Normalize();
        const int angle = idMath::Ftoi(toCentre * plane.Normal() * 8.0f * 256.0f);
        const u8 value = static_cast<u8>(angle > 255 ? 255 : angle < 0 ? 0 : angle);
        idVec3 edges[4][3];

        for (u32 vertex = 0; vertex < 4; ++vertex)
        {
            Set(vertex, corner[vertex], 0.5f, 0.5f, value);
            idVec3 toEye = corner[vertex] - eye;
            toEye.Normalize();
            idVec3 next = corner[(vertex + 1U) % 4U] - eye;
            next.Normalize();
            edges[vertex][2].Cross(toEye, next);
            edges[vertex][2].Normalize();
            edges[vertex][2] = vec3_origin - edges[vertex][2];
            idVec3 previous = corner[(vertex + 3U) % 4U] - eye;
            previous.Normalize();
            edges[vertex][0].Cross(toEye, previous);
            edges[vertex][0].Normalize();
            edges[vertex][1] = edges[vertex][0] + edges[vertex][2];
            edges[vertex][1].Normalize();
        }

        for (u32 vertex = 4; vertex < kFlareVertices; ++vertex)
        {
            const u32 from = (vertex - 4U) / 3U;
            idVec3 at = corner[from] + quad.spread * edges[from][(vertex - 4U) % 3U];
            idVec3 direction = at - eye;
            const float length = direction.Normalize();
            const float along = direction * plane.Normal();
            const float reach = along != 0.0f ? -(distance / along) : -1.0f;

            // Kept on the eye's side of the plane.
            if (reach > 0.0f && reach < length)
            {
                at = eye + direction * reach;
            }

            Set(vertex, at, 0.0f, 0.5f, value);
        }

        count = kFlareVertices;
        entryCount = kFlareEntries;

        for (u32 entry = 0; entry < entryCount; ++entry)
        {
            entries[entry] = static_cast<u16>(kFlareTriangles[entry] | (entry % 3U < 2U ? kEntryAdc : 0U));
        }
    }
    else
    {
        if (quad.kind == quads::kSprite)
        {
            // Turned to the view, as wide as its first corner is from its centre.
            const idVec3 mid = (corner[0] + corner[1] + corner[2] + corner[3]) * 0.25f;
            const float radius = (corner[0] - mid).Length() * idMath::SQRT_1OVER2;
            const idVec3 left = local.left * radius;
            const idVec3 up = local.up * radius;
            Set(0, mid + left + up, 0.0f, 0.0f, 255);
            Set(1, mid - left + up, 1.0f, 0.0f, 255);
            Set(2, mid - left - up, 1.0f, 1.0f, 255);
            Set(3, mid + left - up, 0.0f, 1.0f, 255);
        }
        else
        {
            for (u32 member = 0; member < run; ++member)
            {
                const quads::QuadRecord & plain = level.quads->view.quads[index + member];

                for (u32 vertex = 0; vertex < 4; ++vertex)
                {
                    Set(4U * member + vertex, idVec3(plain.corners[vertex][0], plain.corners[vertex][1], plain.corners[vertex][2]),
                        plain.uvs[vertex][0], plain.uvs[vertex][1], 255);
                }
            }

            count = 4U * run;
            entryCount = 6U * run;
        }

        static constexpr u16 kQuad[6] = { 0, 1, 2, 0, 2, 3 };

        for (u32 entry = 0; entry < entryCount; ++entry)
        {
            entries[entry] = static_cast<u16>((kQuad[entry % 6U] + 4U * (entry / 6U)) | (entry % 3U < 2U ? kEntryAdc : 0U));
        }
    }

    float low[3] = { positions[0][0], positions[0][1], positions[0][2] };
    float high[3] = { low[0], low[1], low[2] };

    for (u32 vertex = 1; vertex < count; ++vertex)
    {
        for (u32 axis = 0; axis < 3; ++axis)
        {
            low[axis] = math::Minf(low[axis], positions[vertex][axis]);
            high[axis] = math::Maxf(high[axis], positions[vertex][axis]);
        }
    }

    const float extent = math::Maxf(math::Maxf(high[0] - low[0], high[1] - low[1]), high[2] - low[2]) * 0.5f;
    const float units = extent * kQuadPositionUnits > 32000.0f ? 32000.0f / extent : kQuadPositionUnits;
    const u32 room = (4U * ListPacketWords(count, entryCount) + 15U) & ~15U;
    bool drawn = false;

    for (u32 pass = 0; pass < PassCount(level.textures, material); ++pass)
    {
        u32 color[4];

        if (!PassColorAt(level.textures, material, pass, seconds, color, parms.shaderParms))
        {
            continue;
        }

        if (models.drawCount == kMaxModelDraws || models.particleBytes + room > kParticlePacketBytes)
        {
            return drawn;
        }

        u8 colors[kQuadBatchVertices][4];

        for (u32 vertex = 0; vertex < count; ++vertex)
        {
            for (u32 channel = 0; channel < 3; ++channel)
            {
                colors[vertex][channel] = static_cast<u8>((color[channel] * shade[vertex] + 127U) / 255U);
            }

            colors[vertex][3] = static_cast<u8>(color[3]);
        }

        const ListBatch batch = { count,
                                  entryCount,
                                  positions,
                                  uvs,
                                  colors,
                                  entries,
                                  { (low[0] + high[0]) * 0.5f, (low[1] + high[1]) * 0.5f, (low[2] + high[2]) * 0.5f },
                                  units };
        u32 * const start = static_cast<u32 *>(static_cast<void *>(models.particlePackets + context * kParticlePacketBytes + models.particleBytes));
        const u32 qwords = WriteListPacket(start, batch);
        models.particleBytes += qwords * 16U;
        models.draws[models.drawCount++] = { start, static_cast<u16>(qwords), transform, material, 0, nullptr, nullptr, nullptr, 0, 0, 0, true, nullptr, true,
                                             static_cast<u8>(pass), true };
        drawn = true;
        ++s_stats.entityQuadBatches;
        ++s_stats.batches;
        ++s_stats.textured;
        s_stats.triangles += entryCount / 3U;
        s_stats.vertices += count;
    }

    return drawn;
}

// ------------------------------------------------------------------------------------------------
// Overlays: wounds on characters (docs/reference/decals.md)
// ------------------------------------------------------------------------------------------------

// A wound's batches (id's overlay_t::ps2Batches): one heap block, built at the wound's first draw from
// its triangles grouped by the cooked batch that holds each, written back from the data cache, and
// REF'd in place by the chains that draw it (a 20-unit wound takes 6 to 10 KB, too many to copy each
// frame). id frees it through RetireOverlayBatches, which waits for the last of those chains. The
// block: OverlayBlock, 'count' OverlayBatch records, then the packets.
struct OverlayBatch
{
    skin::BatchRecord record; // the packet's counts and dequantisation (its UVs the wound's)
    const u8 * palette;       // the source batch's palette: the model joints of its slots
    u32 packetOffset;         // into the block, 16-byte aligned
    u32 pad[2];
};

struct OverlayBlock
{
    u32 count; // 0: the wound cannot draw (no cooked surface or batch, or no room)
    u32 bytes;
    u32 chain; // the last chain that drew it (dma::OpenChain when listed); 0 none
    u32 pad;
};

static_assert(sizeof(OverlayBlock) % 16U == 0 && sizeof(OverlayBatch) % 16U == 0, "overlay block records keep the packets aligned");

// A source batch's packet words (skin.cpp's layout): its positions, its UVs and weights, its joints.
constexpr u32 PositionWords(const skin::BatchRecord & batch)
{
    return 13U + 2U * ((static_cast<u32>(batch.entryCount) + 3U) / 4U);
}

// A wound's packet: STCYCL, the header's unpack and 8 words, the entries' unpack and words, STCYCL, the
// positions' unpack and 2 words a vertex, the UVs' and 2, the joints' and 1, ITOP, padded to a qword.
constexpr u32 PacketWords(u32 vertices, u32 entries)
{
    return (16U + 2U * ((entries + 3U) / 4U) + 5U * vertices + 3U) & ~3U;
}

// skin.cpp's Range and Quantize: the centre and one step spreading [low, high] over s16.
void UvRange(const float (&low)[2], const float (&high)[2], float (&offset)[2], float & scale)
{
    float extent = 0.0f;

    for (u32 axis = 0; axis < 2; ++axis)
    {
        offset[axis] = (low[axis] + high[axis]) * 0.5f;
        extent = math::Maxf(extent, (high[axis] - low[axis]) * 0.5f);
    }

    scale = extent > 0.0f ? extent / 32767.0f : 1.0f / 4096.0f;
}

u32 QuantizeUv(float value, float offset, float scale)
{
    const float steps = math::Minf(math::Maxf((value - offset) / scale, -32767.0f), 32767.0f);
    return static_cast<u32>(static_cast<s32>(idMath::Rint(steps))) & 0xFFFFU;
}

// The wound's triangles grouped by the cooked batch of its surface that holds all three of their
// corners (the D3SK's vertex numbers name id's), each group a packet in the source batch's layout: its
// vertices whole (positions, weights and joints copied, so its depth is the surface's bit for bit), the
// wound's entries, its UVs over the wound's own range. A group outgrowing the input half splits.
void * BuildOverlay(const skin::Sections & sections, const overlay_t & overlay)
{
    const auto Unusable = []() -> void *
    {
        void * block = system::heap::TryAlloc(sizeof(OverlayBlock), TAG_MODEL, 16);

        if (block != nullptr)
        {
            std::memset(block, 0, sizeof(OverlayBlock));
        }

        return block;
    };

    const skin::SurfaceRecord * surface = nullptr;

    for (u32 index = 0; index < sections.surfaceCount && surface == nullptr; ++index)
    {
        surface = sections.surfaces[index].mesh == static_cast<u32>(overlay.surfaceId) ? &sections.surfaces[index] : nullptr;
    }

    const u32 triangles = static_cast<u32>(overlay.numIndexes) / 3U;
    const u32 range = static_cast<u32>(overlay.maxReferencedVertex) + 1U;

    if (surface == nullptr || triangles == 0 || overlay.verts == nullptr)
    {
        return Unusable();
    }

    // Scratch: each id vertex's slot in the batch being tried (0xFF none), each triangle's batch.
    u8 * const slots = static_cast<u8 *>(system::heap::TryAlloc(range + 2U * triangles, TAG_MODEL, 16));

    if (slots == nullptr)
    {
        return nullptr;
    }

    u16 * const owners = static_cast<u16 *>(static_cast<void *>(slots + ((range + 1U) & ~1U)));
    std::memset(slots, 0xFF, range);
    u32 unassigned = 0;

    for (u32 triangle = 0; triangle < triangles; ++triangle)
    {
        const triIndex_t * const corners = overlay.indexes + 3U * triangle;
        // id pads the list with degenerate triangles (0, 0, 0).
        owners[triangle] = corners[0] == corners[1] && corners[1] == corners[2] ? 0xFFFEU : 0xFFFFU;
        unassigned += owners[triangle] == 0xFFFFU ? 1U : 0U;
    }

    for (u32 batch = 0; batch < surface->batchCount && unassigned != 0; ++batch)
    {
        const skin::BatchRecord & record = sections.batches[surface->firstBatch + batch];
        const u16 * const numbers = sections.vertexNumbers + record.firstVertex;

        for (u32 vertex = 0; vertex < record.vertexCount; ++vertex)
        {
            if (numbers[vertex] < range)
            {
                slots[numbers[vertex]] = static_cast<u8>(vertex);
            }
        }

        for (u32 triangle = 0; triangle < triangles; ++triangle)
        {
            const triIndex_t * const corners = overlay.indexes + 3U * triangle;

            if (owners[triangle] == 0xFFFFU && slots[overlay.verts[corners[0]].vertexNum] != 0xFFU && slots[overlay.verts[corners[1]].vertexNum] != 0xFFU &&
                slots[overlay.verts[corners[2]].vertexNum] != 0xFFU)
            {
                owners[triangle] = static_cast<u16>(batch);
                --unassigned;
            }
        }

        for (u32 vertex = 0; vertex < record.vertexCount; ++vertex)
        {
            if (numbers[vertex] < range)
            {
                slots[numbers[vertex]] = 0xFFU;
            }
        }
    }

    // The packets: each batch's triangles in chunks the input half holds beside its vertices and palette.
    u32 chunks = 0;
    u32 packetBytes = 0;

    for (u32 batch = 0; batch < surface->batchCount; ++batch)
    {
        const skin::BatchRecord & record = sections.batches[surface->firstBatch + batch];
        u32 count = 0;

        for (u32 triangle = 0; triangle < triangles; ++triangle)
        {
            count += owners[triangle] == batch ? 1U : 0U;
        }

        const u32 fixed = skin::kHeaderQwords + skin::kVertexQwords * record.vertexCount + skin::kPaletteJointQwords * record.paletteCount;
        const u32 most = fixed < skin::kBatchQwords ? (skin::kBatchQwords - fixed) * 4U / 3U : 0U;

        for (u32 left = most != 0 ? count : 0U; left != 0;)
        {
            const u32 take = left < most ? left : most;
            ++chunks;
            packetBytes += 4U * PacketWords(record.vertexCount, 3U * take);
            left -= take;
        }
    }

    const u32 headBytes = static_cast<u32>(sizeof(OverlayBlock) + chunks * sizeof(OverlayBatch));
    u8 * const block = chunks != 0 ? static_cast<u8 *>(system::heap::TryAlloc(headBytes + packetBytes, TAG_MODEL, 16)) : nullptr;

    if (block == nullptr)
    {
        system::heap::Free(slots);
        return chunks != 0 ? nullptr : Unusable();
    }

    auto * const head = static_cast<OverlayBlock *>(static_cast<void *>(block));
    auto * const batches = static_cast<OverlayBatch *>(static_cast<void *>(block + sizeof(OverlayBlock)));
    *head = { chunks, headBytes + packetBytes, 0, 0 };
    u32 written = 0;
    u32 offset = headBytes;

    for (u32 batch = 0; batch < surface->batchCount; ++batch)
    {
        const skin::BatchRecord & source = sections.batches[surface->firstBatch + batch];
        const u16 * const numbers = sections.vertexNumbers + source.firstVertex;
        const u32 * const sourceWords = static_cast<const u32 *>(static_cast<const void *>(sections.packets + source.packetOffset));
        const u32 count = source.vertexCount;
        const u32 fixed = skin::kHeaderQwords + skin::kVertexQwords * count + skin::kPaletteJointQwords * source.paletteCount;
        const u32 most = fixed < skin::kBatchQwords ? (skin::kBatchQwords - fixed) * 4U / 3U : 0U;
        u32 next = 0;

        for (u32 vertex = 0; vertex < count; ++vertex)
        {
            if (numbers[vertex] < range)
            {
                slots[numbers[vertex]] = static_cast<u8>(vertex);
            }
        }

        while (most != 0)
        {
            // This chunk's triangles: the next 'most' the batch holds.
            u32 picked[skin::kBatchQwords * 4U / 3U];
            u32 taken = 0;

            for (; next < triangles && taken < most; ++next)
            {
                if (owners[next] == batch)
                {
                    picked[taken++] = next;
                }
            }

            if (taken == 0)
            {
                break;
            }

            // Each corner's slot (the table holds this batch's), and the wound's UV range over the chunk.
            const auto SlotOf = [&](u32 local) -> u32
            {
                return slots[overlay.verts[local].vertexNum];
            };

            float uvs[skin::kMaxBatchVertices][2] = {};
            bool used[skin::kMaxBatchVertices] = {};
            float low[2] = { 1e30f, 1e30f };
            float high[2] = { -1e30f, -1e30f };
            u32 entries[skin::kBatchQwords * 4U];

            for (u32 index = 0; index < taken; ++index)
            {
                for (u32 corner = 0; corner < 3; ++corner)
                {
                    const u32 local = overlay.indexes[3U * picked[index] + corner];
                    const u32 slot = SlotOf(local);
                    PS2_AssertMsg(slot < count, "an overlay corner outside the batch found for it");
                    const float s = F16toF32(overlay.verts[local].st[0]);
                    const float t = F16toF32(overlay.verts[local].st[1]);
                    uvs[slot][0] = s;
                    uvs[slot][1] = t;
                    used[slot] = true;
                    low[0] = math::Minf(low[0], s);
                    low[1] = math::Minf(low[1], t);
                    high[0] = math::Maxf(high[0], s);
                    high[1] = math::Maxf(high[1], t);
                    entries[3U * index + corner] = slot;
                }
            }

            OverlayBatch & out = batches[written++];
            out.record = source;
            out.record.entryCount = static_cast<u16>(3U * taken);
            out.record.packetOffset = 0;
            UvRange(low, high, out.record.uvOffset, out.record.uvScale);
            out.palette = sections.palette + source.firstPalette;
            out.packetOffset = offset;
            out.pad[0] = 0;
            out.pad[1] = 0;

            const u32 entryQwords = (3U * taken + 3U) / 4U;
            const u32 base = skin::kHeaderQwords + entryQwords;
            u32 * words = static_cast<u32 *>(static_cast<void *>(block + offset));
            u32 * const start = words;
            *words++ = dma::VifStcycl(1U, 1U);
            *words++ = dma::VifUnpack(dma::UnpackFormat::V4_32, 2U, 0U, true, false);
            *words++ = sourceWords[2];
            *words++ = sourceWords[3];
            *words++ = sourceWords[4];
            *words++ = entryQwords;
            *words++ = sourceWords[6];
            std::memcpy(words++, &out.record.uvScale, 4);
            std::memcpy(words++, &out.record.uvOffset[0], 4);
            std::memcpy(words++, &out.record.uvOffset[1], 4);
            *words++ = dma::VifUnpack(dma::UnpackFormat::V4_16, entryQwords, skin::kHeaderQwords, true, true);

            for (u32 entry = 0; entry < 4U * entryQwords; entry += 2U)
            {
                u32 pair = 0;

                for (u32 lane = 0; lane < 2U; ++lane)
                {
                    const u32 corner = entry + lane;
                    const u32 value = corner < 3U * taken ? (base + skin::kVertexQwords * entries[corner]) | (corner % 3U != 2U ? skin::kEntryAdc : 0U)
                                                          : (skin::kEntryAdc | base);
                    pair |= value << (16U * lane);
                }

                *words++ = pair;
            }

            // The vertices: positions and weights as cooked, the UVs the wound's, the joints as cooked.
            const u32 positions = PositionWords(source);
            *words++ = dma::VifStcycl(skin::kVertexQwords, 1U);
            *words++ = dma::VifUnpack(dma::UnpackFormat::V4_16, count, base, true, false);
            std::memcpy(words, sourceWords + positions, 8U * count);
            words += 2U * count;
            *words++ = dma::VifUnpack(dma::UnpackFormat::V4_16, count, base + 1U, true, false);

            for (u32 vertex = 0; vertex < count; ++vertex)
            {
                const u32 s = used[vertex] ? QuantizeUv(uvs[vertex][0], out.record.uvOffset[0], out.record.uvScale) : 0U;
                const u32 t = used[vertex] ? QuantizeUv(uvs[vertex][1], out.record.uvOffset[1], out.record.uvScale) : 0U;
                *words++ = s | (t << 16);
                *words++ = sourceWords[positions + 2U * count + 1U + 2U * vertex + 1U];
            }

            *words++ = dma::VifUnpack(dma::UnpackFormat::V4_8, count, base + 2U, true, true);
            std::memcpy(words, sourceWords + skin::PacketJointWords(source), 4U * count);
            words += count;
            *words++ = dma::VifItop(count);

            while (((words - start) & 3) != 0)
            {
                *words++ = dma::kVifNop;
            }

            const u32 qwords = static_cast<u32>(words - start) / 4U;
#if PS2_D3BFG_ASSERTS
            if (4U * qwords != PacketWords(count, 3U * taken))
            {
                Log(LogLevel::Error, "[D3BFG] overlay packet words=%u plan=%u vertices=%u triangles=%u\n", 4U * qwords, PacketWords(count, 3U * taken), count, taken);
            }
#endif
            PS2_AssertMsg(4U * qwords == PacketWords(count, 3U * taken), "an overlay packet's size disagrees with its plan");
            out.record.packetQwords = static_cast<u16>(qwords);
            offset += 16U * qwords;
        }

        for (u32 vertex = 0; vertex < count; ++vertex)
        {
            if (numbers[vertex] < range)
            {
                slots[numbers[vertex]] = 0xFFU;
            }
        }
    }

    system::heap::Free(slots);
    SyncDCache(block, block + head->bytes);
    return block;
}

} // namespace

void RetireOverlayBatches(void * batches)
{
    if (batches == nullptr)
    {
        return;
    }

    // A chain in flight may still REF its packets: wait for it (a wound replaced while drawn, rare).
    const auto * const head = static_cast<const OverlayBlock *>(batches);

    if (head->chain != 0 && !dma::ChainDone(head->chain))
    {
        dma::WaitIdle();
    }

    system::heap::Free(batches);
}

namespace
{

// An entity's wounds (id's overlays), each built at its first draw (BuildOverlay), copied into this
// frame's packets and listed as translucent skinned batches of its material under 'transform' and the
// entity's joints: they draw in their passes' phases (DrawModelPasses) over the surface they cover.
void AddOverlays(SceneModels & models, const Level & level, idRenderModelOverlay & overlays, const skin::Sections & sections, const float * joints,
                 u16 transform)
{
    for (unsigned int slot = overlays.FirstOverlay(); slot < overlays.NextOverlay(); ++slot)
    {
        overlay_t & overlay = overlays.Overlay(slot);

        if (overlay.numIndexes == 0 || overlay.material == nullptr)
        {
            continue;
        }

        const u16 material = FindMaterial(level, overlay.material);

        if (material == kNoModelMaterial || PassCount(level.textures, material) == 0)
        {
            ++s_stats.overlaysLeftOut;
            SkipSurface(*overlay.material);
            continue;
        }

        if (overlay.ps2Batches == nullptr)
        {
            const u32 start = gs::ReadCycles();
            overlay.ps2Batches = BuildOverlay(sections, overlay);
            const u32 cycles = gs::ReadCycles() - start;
            s_stats.overlayBuildCycles += cycles;
            ++s_stats.overlayBuilds;
#if PS2_D3BFG_DEBUG
            const auto * const built = static_cast<const OverlayBlock *>(overlay.ps2Batches);
            Log(LogLevel::Info, "[D3BFG] MODELS overlay built surface=%d triangles=%d vertices=%d batches=%u bytes=%u us=%u\n", overlay.surfaceId,
                overlay.numIndexes / 3, overlay.numVerts, built != nullptr ? built->count : 0U, built != nullptr ? built->bytes : 0U, cycles / 295U);
#endif
        }

        const auto * const head = static_cast<const OverlayBlock *>(overlay.ps2Batches);

        if (head == nullptr || head->count == 0)
        {
            ++s_stats.overlaysLeftOut;
            continue;
        }

        u8 * const block = static_cast<u8 *>(overlay.ps2Batches);
        const auto * const batches = static_cast<const OverlayBatch *>(static_cast<const void *>(block + sizeof(OverlayBlock)));
        bool drawn = false;

        // The chain being built REFs it now: id's free waits for it (RetireOverlayBatches).
        static_cast<OverlayBlock *>(overlay.ps2Batches)->chain = dma::OpenChain();

        for (u32 index = 0; index < head->count; ++index)
        {
            const OverlayBatch & batch = batches[index];

            if (models.drawCount == kMaxModelDraws)
            {
                ++s_stats.overlaysLeftOut;
                break;
            }

            const u8 * const packet = block + batch.packetOffset;
            const u32 entryQwords = (static_cast<u32>(batch.record.entryCount) + 3U) / 4U;
            models.draws[models.drawCount++] = { packet,
                                                 batch.record.packetQwords,
                                                 transform,
                                                 material,
                                                 static_cast<u16>(skin::PaletteBase(batch.record)),
                                                 joints,
                                                 batch.palette,
                                                 nullptr,
                                                 static_cast<u16>(skin::kHeaderQwords + entryQwords + vu::kSkinColorQword),
                                                 batch.record.paletteCount,
                                                 batch.record.vertexCount,
                                                 true,
                                                 &batch.record,
                                                 false,
                                                 0,
                                                 false };
            drawn = true;
            ++s_stats.overlayBatches;
            ++s_stats.batches;
            ++s_stats.textured;
            s_stats.triangles += batch.record.entryCount / 3U;
            s_stats.vertices += batch.record.vertexCount;
            s_stats.paletteQwords += vu::kSkinPaletteJointQwords * batch.record.paletteCount;
        }

        s_stats.overlays += drawn ? 1U : 0U;
    }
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

// The probe of 'grid' at cell key 'key', or null: its probes are sorted by key.
const ProbeRecord * FindProbe(const Sections & sections, const ProbeGridRecord & grid, u32 key)
{
    const ProbeRecord * low = sections.probes + grid.firstProbe;
    const ProbeRecord * high = low + grid.probeCount;

    while (low < high)
    {
        const ProbeRecord * const middle = low + (high - low) / 2;

        if (middle->cell < key)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }

    return low != sections.probes + grid.firstProbe + grid.probeCount && low->cell == key ? low : nullptr;
}

// Adds 'weight' of a probe's light, its layers' shares at their levels this view, to 'sum' (128 = 1.0).
void AddProbe(const Level & level, const ProbeRecord & probe, float weight, float (&sum)[3], float (&lean)[3])
{
    // The direction toward the static lights, times its strength (1/127 and 1/255 of the record's).
    static constexpr float kLeanScale = 1.0f / (127.0f * 255.0f);

    for (u32 axis = 0; axis < 3; ++axis)
    {
        lean[axis] += weight * static_cast<float>(probe.direction[axis]) * static_cast<float>(probe.strength) * kLeanScale;
    }

    float rgb[3] = { static_cast<float>(probe.color[0]), static_cast<float>(probe.color[1]), static_cast<float>(probe.color[2]) };
    const u8 * const levels = level.lights != nullptr ? level.lights->levels : nullptr;

    for (u32 index = 0; levels != nullptr && index < probe.shareCount; ++index)
    {
        const ProbeShareRecord & share = level.sections.probeShares[probe.firstShare + index];
        const float scale = static_cast<float>(levels[share.layer]) * (1.0f / static_cast<float>(kLayerSteps));

        for (u32 channel = 0; channel < 3; ++channel)
        {
            rgb[channel] += scale * static_cast<float>(share.color[channel]);
        }
    }

    for (u32 channel = 0; channel < 3; ++channel)
    {
        sum[channel] += weight * rgb[channel];
    }
}

} // namespace

#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS

PS2_COLD_FUNC void WriteSkinJointColors(const skin::Sections & sections, u32 * colors)
{
    std::memset(colors, 0, sections.batchCount * kMaxBatchColorWords * sizeof(u32));

    for (u32 index = 0; index < sections.batchCount; ++index)
    {
        const skin::BatchRecord & batch = sections.batches[index];
        const u8 * const joints = sections.packets + batch.packetOffset + 4U * skin::PacketJointWords(batch);

        for (u32 vertex = 0; vertex < batch.vertexCount; ++vertex)
        {
            const u32 slot = joints[4U * vertex] / skin::kPaletteJointQwords;
            u8 rgb[3] = {};
            ModelJointColor(sections.palette[batch.firstPalette + slot], rgb);
            colors[index * kMaxBatchColorWords + vertex] = rgb[0] | (static_cast<u32>(rgb[1]) << 8) | (static_cast<u32>(rgb[2]) << 16) | (0x80U << 24);
        }
    }
}

#endif // PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS

const SceneSkin * GameSkin(const idRenderModel & model)
{
    GameSkinEntry * retry = nullptr;

    for (u32 index = 0; index < s_gameSkinCount; ++index)
    {
        GameSkinEntry & known = s_gameSkins[index];

        if (known.model == &model)
        {
            if (!known.refused)
            {
                return &known.skin;
            }

            if (known.retryFrame == 0 || renderer::FrameCount() < known.retryFrame)
            {
                return nullptr;
            }

            retry = &known;
            break;
        }
    }

    if (s_gameSkins == nullptr)
    {
        s_gameSkins = static_cast<GameSkinEntry *>(system::heap::TryAlloc(sizeof(GameSkinEntry) * kMaxGameSkins, TAG_RENDER));

        if (s_gameSkins == nullptr) [[unlikely]]
        {
            return nullptr;
        }
    }

    if (retry == nullptr && s_gameSkinCount == kMaxGameSkins) [[unlikely]]
    {
        return nullptr;
    }

    GameSkinEntry & entry = retry != nullptr ? *retry : s_gameSkins[s_gameSkinCount++];
    std::memset(static_cast<void *>(&entry), 0, sizeof(entry));
    entry.model = &model;
    entry.refused = true;

    // The mesh's cooked skin beside its name (the map cook's skins/ tree, staged under base/).
    idStrStatic<MAX_OSPATH> path = model.Name();
    path.SetFileExtension(".d3sk");
    idFile * const file = fileSystem->OpenFileRead(path.c_str());

    if (file == nullptr)
    {
        Log(LogLevel::Warning, "[D3BFG] MODELS no cooked skin %s: %s draws nothing\n", path.c_str(), model.Name());
        return nullptr;
    }

    const int length = file->Length();
    void * const storage =
        length > 0 && static_cast<u32>(length) <= skin::kMaxFileBytes ? system::heap::TryAlloc(static_cast<size_t>(length), TAG_RENDER, skin::kPacketAlignment) : nullptr;
    const bool read = storage != nullptr && file->Read(storage, length) == length;
    delete file;
    const char * const refused = read              ? skin::Validate(static_cast<const u8 *>(storage), static_cast<u32>(length), entry.skin.sections)
                                 : storage == nullptr && length > 0 && static_cast<u32>(length) <= skin::kMaxFileBytes ? "no memory for it"
                                                                                                                       : "unreadable";

    // A mesh model the game spawns in play (a gib piece) is cooked with one joint its vertices all weight.
    const u32 joints = model.NumJoints() == 0 ? 1U : static_cast<u32>(model.NumJoints());

    if (refused != nullptr || entry.skin.sections.jointCount != joints) [[unlikely]]
    {
        Log(LogLevel::Error, "[D3BFG] MODELS skin %s refused: %s\n", path.c_str(), refused != nullptr ? refused : "not the mesh's joints");

        if (storage != nullptr)
        {
            system::heap::Free(storage);
        }

        // Memory may come back (streamed copies leave); a bad file stays refused.
        entry.retryFrame = storage == nullptr && !read && length > 0 && static_cast<u32>(length) <= skin::kMaxFileBytes
                               ? renderer::FrameCount() + kSkinRetryFrames
                               : 0U;
        entry.skin = {};
        return nullptr;
    }

#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
    // The joint colours an untextured view draws (release draws the ambient colour there).
    const u32 colorBytes = entry.skin.sections.batchCount * kMaxBatchColorWords * static_cast<u32>(sizeof(u32));
    entry.colors = static_cast<u32 *>(system::heap::TryAlloc(colorBytes, TAG_RENDER, 64));

    if (entry.colors != nullptr)
    {
        WriteSkinJointColors(entry.skin.sections, entry.colors);
        SyncDCache(entry.colors, reinterpret_cast<u8 *>(entry.colors) + colorBytes);
    }
#endif

    SyncDCache(storage, static_cast<u8 *>(storage) + length);
    entry.file = storage;
    entry.skin.colors = entry.colors;
    entry.skin.meshHash = MeshHash(model.Name());
    entry.refused = false;
    ++s_gameSkinsLoaded;
    Log(LogLevel::Info, "[D3BFG] MODELS skin %s surfaces=%u batches=%u bytes=%d\n", path.c_str(), static_cast<u32>(entry.skin.sections.surfaceCount),
        static_cast<u32>(entry.skin.sections.batchCount), length);
    return &entry.skin;
}

PS2_COLD_FUNC void FreeGameModels()
{
    // A chain in flight may still read the skins' packets.
    if (s_gameSkinCount != 0 && dma::IsInitialized())
    {
        dma::WaitIdle();
    }

    for (u32 index = 0; index < s_gameSkinCount; ++index)
    {
        if (s_gameSkins[index].file != nullptr)
        {
            system::heap::Free(s_gameSkins[index].file);
        }

        if (s_gameSkins[index].colors != nullptr)
        {
            system::heap::Free(s_gameSkins[index].colors);
        }
    }

    if (s_gameSkins != nullptr)
    {
        system::heap::Free(s_gameSkins);
    }

    s_gameSkins = nullptr;
    s_gameSkinCount = 0;
    s_gameSkinsLoaded = 0;
    s_uncookedRigidCount = 0;
    s_cachedLevel = nullptr;

    u32 handleCount = 0;
    SceneModelHandles(handleCount);

    if (handleCount == 0)
    {
        FreeModels();
    }
}

void ModelJointColor(u32 joint, u8 (&rgb)[3])
{
    const u32 h = joint * 2654435761U + 0x9E3779B9U;
    rgb[0] = static_cast<u8>(64U + (h >> 8) % 160U);
    rgb[1] = static_cast<u8>(64U + (h >> 16) % 160U);
    rgb[2] = static_cast<u8>(64U + (h >> 24) % 160U);
}

Ambient AmbientLight(const Level & level, int area, const float (&point)[3])
{
    Ambient result = { { 128, 128, 128 }, { 0.0f, 0.0f, 0.0f }, 0, false, true };
    const Sections & sections = level.sections;

    if (sections.probeGrids == nullptr || area < 0 || static_cast<u32>(area) >= sections.areaCount)
    {
        return result;
    }

    const ProbeGridRecord & grid = sections.probeGrids[area];

    if (grid.probeCount == 0)
    {
        result.rgb[0] = grid.fallback[0];
        result.rgb[1] = grid.fallback[1];
        result.rgb[2] = grid.fallback[2];
        return result;
    }

    result.fallback = false;

    // The cell the point lies in and where in it: the corners' weights.
    const float inverse = 1.0f / grid.spacing;
    s32 base[3] = {};
    float fraction[3] = {};

    for (u32 axis = 0; axis < 3; ++axis)
    {
        const float cell = (point[axis] - grid.origin[axis]) * inverse;
        const float floor = math::Floorf(cell);
        base[axis] = static_cast<s32>(floor);
        fraction[axis] = cell - floor;
    }

    float sum[3] = {};
    float lean[3] = {};
    float weights = 0.0f;

    for (u32 corner = 0; corner < 8; ++corner)
    {
        const s32 x = base[0] + static_cast<s32>(corner & 1U);
        const s32 y = base[1] + static_cast<s32>((corner >> 1) & 1U);
        const s32 z = base[2] + static_cast<s32>(corner >> 2);

        if (x < 0 || y < 0 || z < 0 || x >= static_cast<s32>(kProbeCellXYLimit) || y >= static_cast<s32>(kProbeCellXYLimit) ||
            z >= static_cast<s32>(kProbeCellZLimit))
        {
            continue;
        }

        const u32 key = static_cast<u32>(x) | static_cast<u32>(y) << kProbeCellXBits | static_cast<u32>(z) << (kProbeCellXBits + kProbeCellYBits);
        const ProbeRecord * const probe = FindProbe(sections, grid, key);

        if (probe == nullptr)
        {
            continue;
        }

        const float weight = ((corner & 1U) != 0 ? fraction[0] : 1.0f - fraction[0]) * ((corner & 2U) != 0 ? fraction[1] : 1.0f - fraction[1]) *
                             ((corner & 4U) != 0 ? fraction[2] : 1.0f - fraction[2]);

        // A corner the point sits on still counts, however little it weighs.
        AddProbe(level, *probe, weight, sum, lean);
        weights += weight;
        ++result.corners;
    }

    if (result.corners == 0 || weights <= 0.0f)
    {
        // The area's nearest probe, in cells.
        const ProbeRecord * nearest = nullptr;
        float best = 0.0f;

        for (u32 index = 0; index < grid.probeCount; ++index)
        {
            const ProbeRecord & probe = sections.probes[grid.firstProbe + index];
            const float dx = static_cast<float>(probe.cell & (kProbeCellXYLimit - 1U)) - (static_cast<float>(base[0]) + fraction[0]);
            const float dy = static_cast<float>((probe.cell >> kProbeCellXBits) & (kProbeCellXYLimit - 1U)) - (static_cast<float>(base[1]) + fraction[1]);
            const float dz = static_cast<float>(probe.cell >> (kProbeCellXBits + kProbeCellYBits)) - (static_cast<float>(base[2]) + fraction[2]);
            const float distance = dx * dx + dy * dy + dz * dz;

            if (nearest == nullptr || distance < best)
            {
                nearest = &probe;
                best = distance;
            }
        }

        sum[0] = sum[1] = sum[2] = 0.0f;
        lean[0] = lean[1] = lean[2] = 0.0f;
        AddProbe(level, *nearest, 1.0f, sum, lean);
        weights = 1.0f;
        result.nearest = true;
    }

    const float scale = 1.0f / weights;

    for (u32 channel = 0; channel < 3; ++channel)
    {
        const float value = sum[channel] * scale + 0.5f;
        result.rgb[channel] = static_cast<u8>(value >= 255.0f ? 255U : static_cast<u32>(value));
        result.lean[channel] = lean[channel] * scale;
    }

    return result;
}

// How much of a dead entity's surface is left: id burns a body and its gib pieces away once the game
// sets their time of death (parm7), through a stage that writes nothing and alpha-tests a dissolve
// image against a rising reference (gl_zero, gl_one; "alphaTest 0.05 + 1.7 * (time - parm7)"). The GS
// cannot cut one texture's pixels by another's alpha, so the PS2 fades the surface by one minus the
// largest such reference, from id's own registers. 1 for a living entity or a material without one.
static constexpr int kMaxFadeRegisters = 256;

float DeathFade(const idMaterial & material, const renderEntity_t & parms, const viewDef_t & view)
{
    if (parms.shaderParms[SHADERPARM_TIME_OF_DEATH] == 0.0f || material.GetNumStages() == 0)
    {
        return 1.0f;
    }

    const int count = material.GetNumRegisters();

    if (count <= 0 || count > kMaxFadeRegisters)
    {
        return 1.0f;
    }

    float registers[kMaxFadeRegisters];
    const int group = parms.timeGroup >= 0 && parms.timeGroup < 2 ? parms.timeGroup : 0;
    material.EvaluateRegisters(registers, parms.shaderParms, view.renderView.shaderParms, static_cast<float>(view.renderView.time[group]) * 0.001f,
                               nullptr);
    float fade = 1.0f;

    for (int index = 0; index < material.GetNumStages(); ++index)
    {
        const shaderStage_t * const stage = material.GetStage(index);
        const u64 blend = stage->drawStateBits & (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS);

        if (!stage->hasAlphaTest || registers[stage->conditionRegister] == 0.0f || blend != (GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE))
        {
            continue;
        }

        fade = math::Minf(fade, 1.0f - idMath::ClampFloat(0.0f, 1.0f, registers[stage->alphaTestRegister]));
    }

    return fade;
}

// The rigid models the game spawns in play (gib pieces, dropped items, debris, brass, projectiles: mesh
// models no cooked record draws) are cooked as one-joint skins (the world cook's rigid meshes); the
// joint's matrix is the identity, the entity's pose doing the rest.
alignas(16) static const float kIdentityJoint[12] = { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };

bool RigidModelCooked(const idRenderModel & model)
{
    for (u32 index = 0; index < s_uncookedRigidCount; ++index)
    {
        if (s_uncookedRigid[index] == &model)
        {
            return false;
        }
    }

    for (u32 index = 0; index < s_gameSkinCount; ++index)
    {
        if (s_gameSkins[index].model == &model)
        {
            return true;
        }
    }

    idStrStatic<MAX_OSPATH> path = model.Name();
    idStrStatic<16> type;
    path.ExtractFileExtension(type);
    bool cooked = false;

    if (type.Icmp("lwo") == 0 || type.Icmp("ase") == 0)
    {
        path.SetFileExtension(".d3sk");
        cooked = fileSystem->ReadFile(path.c_str(), nullptr, nullptr) > 0;
    }

    if (!cooked && s_uncookedRigidCount < kMaxUncookedRigid)
    {
        s_uncookedRigid[s_uncookedRigidCount++] = &model;
    }

    return cooked;
}

void CollectModels(const Level & level, const viewDef_t & view)
{
    const u32 peak = s_stats.peakPacketBytes;
    const u32 glowsDrawn = s_stats.lightGlows;
    std::memset(static_cast<void *>(&s_stats), 0, sizeof(s_stats));
    s_stats.peakPacketBytes = peak;
    // A frame's mirror view draws before its player's: the glows its pass drew stay counted through the frame.
    s_stats.lightGlows = s_glowFrame == renderer::FrameCount() ? glowsDrawn : 0U;
    s_stats.bumpBatches = s_bumpListedFrame != ~0U && renderer::FrameCount() - s_bumpListedFrame <= 1U ? s_bumpListed : 0U;
    const u32 bumpStart = s_stats.bumpBatches;
#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
    const ModelSkinning skinning = GetModelSkinning();
#else
    const ModelSkinning skinning = ModelSkinning::Vu;
#endif
    u32 handleCount = 0;
    SceneModelHandles(handleCount);
    const SceneSkin * const * const skins = SceneModelSkins();

    // Without the scene's models every entity draws through the VU path.
    s_stats.skinning = handleCount != 0 ? skinning : ModelSkinning::Vu;

    // The store exists from the first pass with a model; a pass without one lists nothing.
    SceneModels * models = CurrentSceneModels();
    u32 context = 0;
    u32 start = 0;
    u32 spriteStart = 0;
    u32 decalStart = 0;
    u32 particleStart = 0;
    bool full = false;
    // Material time, as id's views take it (a muzzle flash's parm4 is the game time it fired).
    const float time = static_cast<float>(view.renderView.time[0]) * 0.001f;

    // The blob shadows' candidates, placed after the entities (the nearest first), and the planar shadows.
    s_blobCandidateCount = 0;
    s_planar.count = 0;
    const bool blobs = level.textures != nullptr && BlobsEnabled(level);

    // A mirror's view (OFFSCREEN_RENDERING.md, OS1) lists only opaque models reaching in front of its eye:
    // no decals, entity quads, particles or translucent surfaces, whose quads have no box to test.
    const bool subview = PassIsSubview();

    // A pass lists its own draws; its transforms (and their colour blocks, which the chain REFs) follow
    // those of the frame's earlier passes (a mirror's view, OFFSCREEN_RENDERING.md), so none is rewritten
    // before the chain draws it.
    bool begun = false;

    if (models != nullptr)
    {
        models->drawCount = 0;
    }

#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
    Packer * packer = nullptr;
#endif

    // Readies the store for this pass at its first model: a frame's packets and colour blocks fill
    // its drawing context's buffers, since the chain in flight reads the other's.
    const auto Begin = [&]() -> bool
    {
        if (models == nullptr)
        {
            models = AcquireSceneModels();

            if (models == nullptr)
            {
                return false;
            }
        }

        if (begun)
        {
            return true;
        }

        begun = true;
        const u32 frame = renderer::FrameCount();
        context = renderer::DrawingContext() == gs::DrawContext::Ctx1 ? 1U : 0U;

        if (models->packetFrame != frame || models->packetContext != context)
        {
            models->packetFrame = frame;
            models->packetContext = context;
            models->packetBytes = 0;
            models->spriteBytes = 0;
            models->decalBytes = 0;
            models->particleBytes = 0;
            models->transformCount = 0;
        }

        start = models->packetBytes;
        spriteStart = models->spriteBytes;
        decalStart = models->decalBytes;
        particleStart = models->particleBytes;
        return true;
    };

    for (const viewEntity_t * entity = view.viewEntitys; entity != nullptr && !full && ModelsEnabled(); entity = entity->next)
    {
        idRenderEntityLocal * const def = entity->entityDef;

        if (entity->scissorRect.IsEmpty())
        {
            continue;
        }

        // The entity's decals (an area's too, the world's being area entities), under its matrix with
        // their depth nudged toward the eye. Only a textured pass draws them (their materials' passes).
        if (!subview && def->decals != nullptr && def->decals->FirstDecal() != def->decals->NextDecal() && level.textures != nullptr &&
            TexturesEnabled())
        {
            if (!Begin())
            {
                break;
            }

            if (models->transformCount == kMaxModelTransforms)
            {
                ++s_stats.decalsLeftOut;
            }
            else
            {
                const u32 transform = models->transformCount++;
                const renderEntity_t & parms = def->parms;
                const idMat3 & axis = parms.axis;
                models->transforms[transform] = {{ { axis[0].x, axis[0].y, axis[0].z, 0.0f },
                                                   { axis[1].x, axis[1].y, axis[1].z, 0.0f },
                                                   { axis[2].x, axis[2].y, axis[2].z, 0.0f },
                                                   { parms.origin.x, parms.origin.y, parms.origin.z, 1.0f } }};
                models->depths[transform] = { 1.0f, 0.0f, kDecalDepthBias };
                models->bounds[transform] = kUnbounded;
                AddDecals(*models, context, level, *def->decals, static_cast<u16>(transform), view.renderView.time[0]);
            }
        }

        // The entity's quads (flares, lock lights), under its matrix, the eye in its space.
        const int entityNumber = def->parms.entityNum;
        const u32 quadCount = level.quads != nullptr && entityNumber >= 0 && entityNumber < static_cast<int>(kMaxGameEntities)
                                  ? level.quads->count[entityNumber]
                                  : 0U;

        if (!subview && quadCount != 0 && level.textures != nullptr && TexturesEnabled())
        {
            if (!Begin())
            {
                break;
            }

            if (models->transformCount == kMaxModelTransforms)
            {
                s_stats.entityQuadsLeftOut += quadCount;
            }
            else
            {
                const u32 transform = models->transformCount++;
                const renderEntity_t & parms = def->parms;
                const idMat3 & axis = parms.axis;
                models->transforms[transform] = {{ { axis[0].x, axis[0].y, axis[0].z, 0.0f },
                                                   { axis[1].x, axis[1].y, axis[1].z, 0.0f },
                                                   { axis[2].x, axis[2].y, axis[2].z, 0.0f },
                                                   { parms.origin.x, parms.origin.y, parms.origin.z, 1.0f } }};
                models->depths[transform] = { 1.0f, parms.modelDepthHack, 0.0f };
                models->bounds[transform] = kUnbounded;
                const idVec3 & left = view.renderView.viewaxis[1];
                const idVec3 & up = view.renderView.viewaxis[2];
                const idVec3 eye = view.renderView.vieworg - parms.origin;
                const LocalView local = { idVec3(left * axis[0], left * axis[1], left * axis[2]), idVec3(up * axis[0], up * axis[1], up * axis[2]),
                                          idVec3(eye * axis[0], eye * axis[1], eye * axis[2]) };
                const u32 first = level.quads->first[entityNumber];
                const quads::QuadRecord * const records = level.quads->view.quads;

                // Plain quads of one material go in runs (a pane of glass is hundreds); flares and sprites alone.
                for (u32 quad = first; quad < first + quadCount;)
                {
                    u32 run = 1;

                    while (records[quad].kind == quads::kPlain && run < kPlainQuadsPerBatch && quad + run < first + quadCount &&
                           records[quad + run].kind == quads::kPlain && level.quads->materials[quad + run] == level.quads->materials[quad])
                    {
                        ++run;
                    }

                    const bool drawn = AddEntityQuad(*models, context, level, quad, run, parms, static_cast<u16>(transform), local.origin, local, time);
                    s_stats.entityQuads += drawn ? run : 0U;
                    s_stats.entityQuadsLeftOut += drawn ? 0U : run;
                    quad += run;
                }
            }
        }

        // A particle system (id's particle model, the game's smoke): the quads id builds on the EE this
        // view, under the entity's matrix, drawn by their materials' passes (a textured pass only).
        if (def->parms.hModel != nullptr && SceneModel(def->index) < 0 && IsParticleModel(*def->parms.hModel))
        {
            if (subview || level.textures == nullptr || !TexturesEnabled())
            {
                continue;
            }

            if (!Begin())
            {
                break;
            }

            if (models->transformCount == kMaxModelTransforms)
            {
                ++s_stats.particlesLeftOut;
                continue;
            }

            const u32 buildStart = gs::ReadCycles();
            const idRenderModel * const model = R_EntityDefDynamicModel(def);
            s_stats.particleCycles += gs::ReadCycles() - buildStart;

            if (model == nullptr || model->NumSurfaces() == 0)
            {
                continue;
            }

            const renderEntity_t & parms = def->parms;
            const u32 transform = models->transformCount++;
            const idMat3 & axis = parms.axis;
            models->transforms[transform] = {{ { axis[0].x, axis[0].y, axis[0].z, 0.0f },
                                               { axis[1].x, axis[1].y, axis[1].z, 0.0f },
                                               { axis[2].x, axis[2].y, axis[2].z, 0.0f },
                                               { parms.origin.x, parms.origin.y, parms.origin.z, 1.0f } }};
            models->depths[transform] = { 1.0f, parms.modelDepthHack, 0.0f };
            models->bounds[transform] = kUnbounded;
            bool drawn = false;

            for (int index = 0; index < model->NumSurfaces(); ++index)
            {
                const modelSurface_t * const surface = model->Surface(index);
                const idMaterial * const material = R_RemapShaderBySkin(surface->shader, parms.customSkin, parms.customShader);

                if (material == nullptr || surface->geometry == nullptr || surface->geometry->verts == nullptr || surface->geometry->numIndexes < 3 ||
                    !material->IsDrawn())
                {
                    continue;
                }

                // A deform rebuilds geometry the PS2 does not; a stage of the frame's own pixels (heat
                // haze, _currentRender) cooks no pass.
                const u16 drawMaterial = FindMaterial(level, material);

                if (material->Deform() != DFRM_NONE || drawMaterial == kNoModelMaterial || PassCount(level.textures, drawMaterial) == 0)
                {
                    ++s_stats.particlesLeftOut;
                    SkipSurface(*material);
                    continue;
                }

                if (!AddParticleSurface(*models, context, level, *surface->geometry, static_cast<u16>(transform), drawMaterial, time))
                {
                    ++s_stats.particlesLeftOut;
                }

                drawn = true;
            }

            s_stats.particleSystems += drawn ? 1U : 0U;
            continue;
        }

        // A scene entity draws through the scene's path with its registered skin; a game entity's md5
        // model through the VU path with its cooked skin (a pass on the scene's CPU path leaves those out:
        // id's skinning then leaves no jointsInverted).
        const int scene = SceneModel(def->index);
        const idRenderModel * const hModel = def->parms.hModel;
        const SceneSkin * skin = nullptr;
        // A mesh model the game spawned (a gib piece) that no cooked record draws: its one-joint skin.
        bool rigid = false;

        if (scene >= 0)
        {
            skin = skins[scene];

            if (skinning == ModelSkinning::Vu && skin == nullptr)
            {
                continue;
            }
        }
        else
        {
            if (hModel == nullptr || (skinning == ModelSkinning::Cpu && handleCount != 0))
            {
                continue;
            }

            rigid = hModel->IsDynamicModel() == DM_STATIC && hModel->NumJoints() == 0 && BoundRecord(level, def->parms) < 0 && RigidModelCooked(*hModel);

            if (!rigid && (hModel->IsDynamicModel() != DM_CACHED || hModel->NumJoints() == 0))
            {
                continue;
            }

            skin = GameSkin(*hModel);

            if (skin == nullptr)
            {
                continue;
            }

            ++s_stats.gameEntities;
        }

        const bool vu = scene < 0 || skinning == ModelSkinning::Vu;

        if (!Begin())
        {
            break;
        }

        if (models->transformCount == kMaxModelTransforms)
        {
            ++s_stats.dropped;
            continue;
        }

#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
        if (!vu && packer == nullptr)
        {
            // The packer is the CPU path's (only debug and test builds have it).
            if (!AcquireCpuPacking(*models))
            {
                continue;
            }

            packer = static_cast<Packer *>(models->packer);
            packer->full = false;
            packer->vertexCount = packer->entryCount = 0;
        }
#endif

        // The CPU path: InstantiateDynamicModel's joints and id's TransformVertsAndTangents. The VU
        // path: the joints alone (r_useGPUSkinning), the surfaces left in the bind pose. id keeps a
        // snapshot until its entity changes (the game's update clears it); the scene instantiates every
        // pass, as an animating entity would, so the cost is a playing animation's.
        if (scene >= 0)
        {
            R_ClearEntityDefDynamicModel(def);
        }

        const u32 skinStart = gs::ReadCycles();
        const idRenderModel * const model = R_EntityDefDynamicModel(def);
        const u32 packStart = gs::ReadCycles();
        s_stats.skinCycles += packStart - skinStart;

        if (model == nullptr)
        {
            continue;
        }

        // The VU path draws from the snapshot's jointsInverted (16-byte aligned, three qwords a joint), a
        // rigid model from the identity joint.
        const idRenderModelStatic * const snapshot = vu && !rigid ? ps2::DynCast<const idRenderModelStatic *>(model) : nullptr;

        if (vu && !rigid && (snapshot == nullptr || snapshot->jointsInverted == nullptr))
        {
            continue;
        }

        const float * const joints = rigid ? kIdentityJoint : snapshot != nullptr ? snapshot->jointsInverted->ToFloatPtr() : nullptr;

        const renderEntity_t & parms = def->parms;
        const u32 transform = models->transformCount++;
        const idMat3 & axis = parms.axis;
        models->transforms[transform] = {{ { axis[0].x, axis[0].y, axis[0].z, 0.0f },
                                           { axis[1].x, axis[1].y, axis[1].z, 0.0f },
                                           { axis[2].x, axis[2].y, axis[2].z, 0.0f },
                                           { parms.origin.x, parms.origin.y, parms.origin.z, 1.0f } }};
        models->depths[transform] = { parms.weaponDepthHack ? kWeaponDepthScale : 1.0f, parms.modelDepthHack, 0.0f };
        idBounds box;
        box.FromTransformedBounds(parms.bounds, parms.origin, parms.axis);
        models->bounds[transform] = { { box[0].x, box[0].y, box[0].z }, { box[1].x, box[1].y, box[1].z } };

        if (!PassAheadOfEye(models->bounds[transform].min, models->bounds[transform].max))
        {
            --models->transformCount;
            continue;
        }

        s_stats.depthHacks += parms.weaponDepthHack || parms.modelDepthHack != 0.0f ? 1U : 0U;
        ++s_stats.entities;

        // The ambient light at the centre of its bounds, in the area there (or the first it is in).
        const idVec3 centre = parms.origin + parms.bounds.GetCenter() * parms.axis;
        int area = def->world != nullptr ? def->world->PointInArea(centre) : -1;

        if (area < 0 && def->entityRefs != nullptr && def->entityRefs->area != nullptr)
        {
            area = def->entityRefs->area->areaNum;
        }

        // A dead entity fades by its surfaces' least remaining (they burn away together in id's).
        float fade = 1.0f;

        for (int index = 0; parms.shaderParms[SHADERPARM_TIME_OF_DEATH] != 0.0f && index < model->NumSurfaces(); ++index)
        {
            const idMaterial * const material = R_RemapShaderBySkin(model->Surface(index)->shader, parms.customSkin, parms.customShader);

            if (material != nullptr && material->IsDrawn())
            {
                fade = math::Minf(fade, DeathFade(*material, parms, view));
            }
        }

        if (fade <= 0.0f)
        {
            ++s_stats.fadedOut;
            --models->transformCount;
            continue;
        }

        const bool fading = fade < 1.0f;
        s_stats.fading += fading ? 1U : 0U;
        const float point[3] = { centre.x, centre.y, centre.z };
        const Ambient ambient = AmbientLight(level, area, point);
        const u32 color[4] = { ambient.rgb[0], ambient.rgb[1], ambient.rgb[2], fading ? static_cast<u32>(fade * static_cast<float>(kAlpha) + 0.5f) : kAlpha };
        WriteColorBlock(models->colors + (context * kMaxModelTransforms + transform) * kModelColorQwords, color);
        SetBumpLight(transform, ambient.lean, parms.axis);
        s_stats.ambientProbed += ambient.corners != 0 ? 1U : 0U;

        // A character's blob shadow: a game entity's skinned model standing on its origin (not a head or a
        // prop), not the view weapon, not in a subview.
        if (blobs && !subview && scene < 0 && !rigid && snapshot != nullptr && !parms.weaponDepthHack && fade > 0.0f &&
            parms.bounds[1].z - parms.bounds[0].z >= kBlobMinHeight && idMath::Fabs(parms.bounds[0].z) <= kBlobFootReach)
        {
            const float distanceSquared = (parms.origin - view.renderView.vieworg).LengthSqr();

            if (distanceSquared > kBlobRange * kBlobRange || s_blobCandidateCount == kMaxBlobCandidates)
            {
                ++s_stats.blobsLeftOut;
            }
            else
            {
                const idBounds & bounds = parms.bounds;
                const float radius = math::Maxf(math::Maxf(-bounds[0].x, bounds[1].x), math::Maxf(-bounds[0].y, bounds[1].y)) * kBlobSizeScale;
                s_blobCandidates[s_blobCandidateCount++] = { distanceSquared, parms.origin, radius, fade, transform,
                                                             idVec3(ambient.lean[0], ambient.lean[1], ambient.lean[2]), box };
            }
        }

        s_stats.ambientFallbacks += ambient.nearest || (ambient.fallback && level.sections.probeGrids != nullptr) ? 1U : 0U;
        // The entity's wounds (id's overlays), built from the instantiated model as id's model pass did,
        // then drawn over the surfaces they cover: the game's entities on the VU path.
        if (def->overlays != nullptr && scene < 0 && snapshot != nullptr && level.textures != nullptr && TexturesEnabled())
        {
            const u32 createStart = gs::ReadCycles();
            const unsigned int before = def->overlays->NextOverlay();
            def->overlays->CreateDeferredOverlays(model);
            const u32 created = gs::ReadCycles() - createStart;
            s_stats.overlayCreateCycles += created;
#if PS2_D3BFG_DEBUG
            if (def->overlays->NextOverlay() != before)
            {
                Log(LogLevel::Info, "[D3BFG] MODELS overlays created model=%s surfaces=%u us=%u\n", hModel->Name(), def->overlays->NextOverlay() - before,
                    created / 295U);
            }
#else
            (void)before;
#endif
            AddOverlays(*models, level, *def->overlays, skin->sections, snapshot->jointsInverted->ToFloatPtr(), static_cast<u16>(transform));
        }

#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
        if (packer != nullptr)
        {
            packer->ambient[0] = ambient.rgb[0];
            packer->ambient[1] = ambient.rgb[1];
            packer->ambient[2] = ambient.rgb[2];
        }
#endif

        for (int index = 0; index < model->NumSurfaces() && !full; ++index)
        {
            const modelSurface_t * const surface = model->Surface(index);

            // The entity's skin (customSkin, customShader) replaces the model's materials, as id draws it.
            const idMaterial * const material = R_RemapShaderBySkin(surface->shader, parms.customSkin, parms.customShader);

            if (surface->geometry != nullptr)
            {
                s_stats.skinnedVertices += static_cast<u32>(surface->geometry->numVerts);
            }

            if (material == nullptr || surface->geometry == nullptr || surface->geometry->verts == nullptr || !material->IsDrawn())
            {
                continue;
            }

            // A translucent material draws its cooked passes over the frame, the VU path's game entities only:
            // an eye too, its deform baked into its cooked UVs (BakeEyeballDeform), and a sprite's or a
            // tube's quads, which the EE turns to the view (AddDeformedSurface). Other deforms rebuild
            // geometry the PS2 does not.
            const deform_t deform = material->Deform();
            const bool eyeball = deform == DFRM_EYEBALL;
            const bool quads = deform == DFRM_SPRITE || deform == DFRM_TUBE;
            const bool translucent = material->Coverage() == MC_TRANSLUCENT;

            if (translucent && subview)
            {
                continue;
            }

            // A fading body's translucent surfaces (eyes, hair) go at once: their passes cannot fade with it.
            if (fading && translucent)
            {
                continue;
            }

            if ((deform != DFRM_NONE && !eyeball && !quads) || ((eyeball || quads) && !translucent))
            {
                SkipSurface(*material);
                continue;
            }

            const u16 drawMaterial = level.textures != nullptr ? FindMaterial(level, material) : kNoModelMaterial;

            if (translucent && (joints == nullptr || scene >= 0 || drawMaterial == kNoModelMaterial || !TexturesEnabled() ||
                                PassCount(level.textures, drawMaterial) == 0))
            {
                SkipSurface(*material);
                continue;
            }

            const bool textured = drawMaterial != kNoModelMaterial && TexturesEnabled() && (translucent || BaseTextured(level.textures, drawMaterial));

            if (quads)
            {
                // The view in the entity's space (R_GlobalVectorToLocal, R_GlobalPointToLocal).
                const idMat3 & rows = parms.axis;
                const idVec3 & left = view.renderView.viewaxis[1];
                const idVec3 & up = view.renderView.viewaxis[2];
                const idVec3 eye = view.renderView.vieworg - parms.origin;
                const LocalView local = { idVec3(left * rows[0], left * rows[1], left * rows[2]), idVec3(up * rows[0], up * rows[1], up * rows[2]),
                                          idVec3(eye * rows[0], eye * rows[1], eye * rows[2]) };
                ++s_stats.surfaces;

                if (!AddDeformedSurface(*models, context, level, *surface->geometry, parms, static_cast<u16>(transform), drawMaterial, deform == DFRM_SPRITE,
                                        local, time))
                {
                    SkipSurface(*material);
                }
                else
                {
                    ++s_stats.translucent;
                }

                continue;
            }

            // A game entity's surface the map's D3TX has no texture for draws nothing in a textured pass.
            if (scene < 0 && !textured && level.textures != nullptr && TexturesEnabled())
            {
                SkipSurface(*material);
                continue;
            }

            ++s_stats.surfaces;

            if (joints != nullptr)
            {
                PS2_AssertMsg((reinterpret_cast<uiptr>(joints) & 15U) == 0, "jointsInverted is not qword aligned");

                // A rigid model's cooked meshes are its surfaces in order.
                const u32 firstDraw = models->drawCount;

                // The view weapon's bumped surfaces (ps2_bump), in the player's own view: their relit palettes.
                const bool bumped = s_bump.GetInteger() >= 1 && parms.weaponDepthHack && !subview && scene < 0 && textured && !translucent &&
                                    TexturesEnabled();

                if (!AddSkinnedSurface(*models, *skin, rigid ? index : surface->id, joints, static_cast<u16>(transform), drawMaterial, textured,
                                       translucent, eyeball, bumped ? level.textures : nullptr))
                {
                    SkipSurface(*material);
                }
                else
                {
                    s_stats.translucent += translucent ? 1U : 0U;
                }

                // A fading body's opaque batches draw blended in the alpha phase, textured only.
                for (u32 draw = firstDraw; fading && draw < models->drawCount; ++draw)
                {
                    models->draws[draw].fading = textured && drawMaterial != kNoModelMaterial;
                }

                continue;
            }

#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
            packer->transform = static_cast<u16>(transform);
            packer->material = drawMaterial;
            packer->textured = textured;
            AddSurface(*packer, *models, *surface->geometry);
            CloseBatch(*packer, *models);
            full = packer->full;
#endif
        }

        s_stats.packCycles += gs::ReadCycles() - packStart;
    }

    s_stats.gameSkins = s_gameSkinsLoaded;

    // The nearest candidates' blob shadows, under one world transform (identity, the decals' nudge).
    if (s_blobCandidateCount != 0)
    {
        std::sort(s_blobCandidates, s_blobCandidates + s_blobCandidateCount,
                  [](const BlobCandidate & a, const BlobCandidate & b) { return a.distanceSquared < b.distanceSquared; });
        u32 transform = kMaxModelTransforms;

        for (u32 index = 0; index < s_blobCandidateCount; ++index)
        {
            const BlobCandidate & candidate = s_blobCandidates[index];

            if (index >= kMaxBlobShadows || !Begin())
            {
                ++s_stats.blobsLeftOut;
                continue;
            }

            // A planar shadow in its place, for the nearest whose light leans one way (ps2_shadows 2).
            if (s_shadows.GetInteger() >= 2 && s_planar.count < kMaxPlanarShadows && candidate.lean.LengthSqr() >= kMinPlanarLean * kMinPlanarLean &&
                models->transformCount < kMaxModelTransforms)
            {
                const u32 shadow = models->transformCount++;
                const math::Mat4 flatten = FlattenMatrix(PlanarDirection(candidate.lean), candidate.origin.z + kBlobLift);
                models->transforms[shadow] = models->transforms[candidate.transform] * flatten;
                models->depths[shadow] = { 1.0f, 0.0f, kDecalDepthBias };
                models->bounds[shadow] = kUnbounded;
                // Its draws write the colour block's alpha (0x80: the mask's bit) into the frame's.
                static constexpr u32 kMask[4] = { 0, 0, 0, kAlpha };
                WriteColorBlock(models->colors + (context * kMaxModelTransforms + shadow) * kModelColorQwords, kMask);
                bool any = s_planar.count != 0;
                AddShadowRect(view, candidate.box, flatten, s_planar.rect, any);
                s_planar.shadows[s_planar.count++] = { static_cast<u16>(candidate.transform), static_cast<u16>(shadow) };
                ++s_stats.planarShadows;
                continue;
            }

            if (transform == kMaxModelTransforms)
            {
                if (models->transformCount == kMaxModelTransforms)
                {
                    s_stats.blobsLeftOut += s_blobCandidateCount - index;
                    break;
                }

                transform = models->transformCount++;
                models->transforms[transform] = {{ { 1.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 0.0f, 1.0f } }};
                models->depths[transform] = { 1.0f, 0.0f, kDecalDepthBias };
                models->bounds[transform] = kUnbounded;
            }

            if (AddBlobShadow(*models, context, level, static_cast<u16>(transform), candidate.origin, candidate.radius, candidate.fade))
            {
                ++s_stats.blobs;
            }
            else
            {
                ++s_stats.blobsLeftOut;
            }
        }
    }

    // A mirror's view: a glow on each projected light the player's view would draw (as the scene picks them:
    // not baked, a projector material, shown in this view) that points back at its camera.
    bool glows = subview && level.textures != nullptr && TexturesEnabled() && GlowMaterial(level) != kNoModelMaterial;
#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
    glows = glows && s_lightGlowsEnabled;
#endif

    for (const viewLight_t * viewLight = glows ? view.viewLights : nullptr; viewLight != nullptr && s_stats.lightGlows < kMaxLightGlows;
         viewLight = viewLight->next)
    {
        const idRenderLightLocal * const light = viewLight->lightDef;
        const renderView_t & camera = view.renderView;

        if (light == nullptr || light->parms.pointLight || light->parms.parallel || light->lightShader == nullptr ||
            (light->parms.allowLightInViewID != 0 && light->parms.allowLightInViewID != camera.viewID) ||
            (light->parms.suppressLightInViewID != 0 && light->parms.suppressLightInViewID == camera.viewID) ||
            IsBakedLightDef(level, light->index) || !IsProjectorMaterial(level, light->lightShader->GetName()))
        {
            continue;
        }

        idVec3 toward = light->parms.target * light->parms.axis;
        idVec3 toCamera = camera.vieworg - light->parms.origin;

        if (toward.Normalize() <= 0.0f || toCamera.Normalize() <= 0.0f)
        {
            continue;
        }

        const float facing = Max(toward * toCamera, 0.0f);
        const float weight = facing * facing * facing * facing;
        const float * const parms = light->parms.shaderParms;
        const float tint[4] = { parms[SHADERPARM_RED] * weight, parms[SHADERPARM_GREEN] * weight, parms[SHADERPARM_BLUE] * weight, 1.0f };

        if (weight < kGlowMinWeight || Max(tint[0], Max(tint[1], tint[2])) <= 0.0f || !Begin() || models->transformCount == kMaxModelTransforms)
        {
            continue;
        }

        const u32 transform = models->transformCount++;
        models->transforms[transform] = {{ { 1.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 0.0f, 1.0f } }};
        models->depths[transform] = { 1.0f, 0.0f, kDecalDepthBias };
        models->bounds[transform] = kUnbounded;

        if (AddDecalQuad(*models, context, level, GlowMaterial(level), static_cast<u16>(transform), light->parms.origin + toCamera * kGlowLift,
                         camera.viewaxis[1], camera.viewaxis[2], kGlowRadius, tint, true))
        {
            ++s_stats.lightGlows;
            s_glowFrame = renderer::FrameCount();
        }
    }

    if (models == nullptr)
    {
        return;
    }

    // The DMA reads the packets and the colour blocks: written back from the data cache.
    if (models->packetBytes != start)
    {
        u8 * const buffer = models->packets + context * kModelPacketBytes;
        SyncDCache(buffer + start, buffer + models->packetBytes);
    }

    if (models->spriteBytes != spriteStart)
    {
        u8 * const buffer = models->spritePackets + context * kSpritePacketBytes;
        SyncDCache(buffer + spriteStart, buffer + models->spriteBytes);
    }

    if (models->decalBytes != decalStart)
    {
        u8 * const buffer = models->decalPackets + context * kDecalPacketBytes;
        SyncDCache(buffer + decalStart, buffer + models->decalBytes);
    }

    if (models->particleBytes != particleStart)
    {
        u8 * const buffer = models->particlePackets + context * kParticlePacketBytes;
        SyncDCache(buffer + particleStart, buffer + models->particleBytes);
    }

    if (models->transformCount != 0)
    {
        qword_t * const colors = models->colors + context * kMaxModelTransforms * kModelColorQwords;
        SyncDCache(colors, colors + models->transformCount * kModelColorQwords);
    }

    s_stats.packetBytes = models->packetBytes - start;
    s_stats.peakPacketBytes = s_stats.packetBytes > s_stats.peakPacketBytes ? s_stats.packetBytes : s_stats.peakPacketBytes;

    if (s_stats.bumpBatches != bumpStart)
    {
        s_stats.bumpBatches -= bumpStart;
        s_bumpListed = s_stats.bumpBatches;
        s_bumpListedFrame = renderer::FrameCount();
    }
}

const ModelStats & LastModelStats()
{
    return s_stats;
}

const PlanarShadows & ModelPlanarShadows()
{
    return s_planar;
}

void CollectLightShadows(const Level & level, const viewDef_t & view)
{
    s_lightShadows.count = 0;
    s_stats.lightShadows = 0;
    SceneModels * const models = CurrentSceneModels();
    const u32 context = renderer::DrawingContext() == gs::DrawContext::Ctx1 ? 1U : 0U;

    // The candidates are this pass's (CollectModels listed them, nearest first, into this frame's store).
    if (!s_lightShadowsCvar.GetBool() || s_shadows.GetInteger() < 1 || s_blobCandidateCount == 0 || models == nullptr || level.textures == nullptr || view.isSubview ||
        models->packetFrame != renderer::FrameCount() || models->packetContext != context)
    {
        return;
    }

    const u32 firstTransform = models->transformCount;

    for (u32 slot = 0; slot < kMaxProjectors && s_lightShadows.count < kMaxLightShadows; ++slot)
    {
        for (u32 index = 0; index < s_blobCandidateCount && index < kMaxBlobShadows && s_lightShadows.count < kMaxLightShadows; ++index)
        {
            const BlobCandidate & candidate = s_blobCandidates[index];
            const float min[3] = { candidate.box[0].x, candidate.box[0].y, candidate.box[0].z };
            const float max[3] = { candidate.box[1].x, candidate.box[1].y, candidate.box[1].z };
            float origin[3] = {};

            if (!ProjectorReaches(slot, min, max, origin) || models->transformCount == kMaxModelTransforms)
            {
                continue;
            }

            const idVec3 toward = idVec3(origin[0], origin[1], origin[2]) - candidate.box.GetCenter();

            if (toward.z <= 0.0f)
            {
                continue;
            }

            const u32 shadow = models->transformCount++;
            const math::Mat4 flatten = FlattenMatrix(PlanarDirection(toward, kMinLightRise), candidate.origin.z + kBlobLift);
            models->transforms[shadow] = models->transforms[candidate.transform] * flatten;
            models->depths[shadow] = { 1.0f, 0.0f, kDecalDepthBias };
            models->bounds[shadow] = kUnbounded;
            // Its draws write the colour block's alpha (0: no light) into the frame's.
            static constexpr u32 kClear[4] = { 0, 0, 0, 0 };
            WriteColorBlock(models->colors + (context * kMaxModelTransforms + shadow) * kModelColorQwords, kClear);
            s_lightShadows.shadows[s_lightShadows.count++] = { static_cast<u16>(candidate.transform), static_cast<u16>(shadow), slot };
            ++s_stats.lightShadows;
        }
    }

    if (models->transformCount != firstTransform)
    {
        qword_t * const colors = models->colors + context * kMaxModelTransforms * kModelColorQwords;
        SyncDCache(colors + firstTransform * kModelColorQwords, colors + models->transformCount * kModelColorQwords);
    }
}

const LightShadows & ModelLightShadows()
{
    return s_lightShadows;
}

#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
void SetLightGlows(bool on)
{
    s_lightGlowsEnabled = on;
}
#endif

} // namespace ps2::renderer::world
