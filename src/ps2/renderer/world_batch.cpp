// ================================================================================================
// File: world_batch.cpp
// Brief: World batch packets built on the EE each frame, in the cooked format (see world_batch.h).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/renderer/world_batch.h"

#include "ps2/math/math.h"
#include "ps2/renderer/dma.h"
#include "ps2/renderer/vif.h"
#include "ps2/renderer/world.h"
#include "ps2/system/heap.h"
#include "ps2/system/log.h"

#include <idlib/precompiled.h> // memTag_t for the store
#include <gs_gp.h>
#include <kernel.h>

#include <algorithm>
#include <cstring>

namespace ps2::renderer::world
{
namespace
{

// UVs in 1/2048 (s16: they reach +-16); a batch whose UVs reach further takes coarser units.
static constexpr float kUvUnits = 2048.0f;
static constexpr float kMaxUnitsValue = 32767.0f;

// The scene models (world.h): the registered render entities and the store.
static int s_handles[kMaxSceneModels];
static const SceneSkin * s_skins[kMaxSceneModels];
static u32 s_handleCount = 0;
static ModelSkinning s_skinning = ModelSkinning::Cpu;
static SceneModels * s_models = nullptr;
static bool s_allocationFailed = false;
// Each transform's bump light (SetModelBumpLight): a direction in its entity's axes and a strength.
static float s_bumpLights[kMaxModelTransforms][4] = {};
// The bump phase's CLUT uploads, kMaxBumpCluts a drawing context (BumpClutBuffer).
static qword_t * s_bumpCluts = nullptr;
static bool s_bumpClutsFailed = false;
#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
static bool s_packingFailed = false;
#endif

PS2_COLD_FUNC SceneModels * CreateSceneModels()
{
    const u32 headBytes = (static_cast<u32>(sizeof(SceneModels)) + 63U) & ~63U;
    const u32 colorsBytes = 2U * kMaxModelTransforms * kModelColorQwords * 16U;
    const u32 transformsBytes = static_cast<u32>(sizeof(math::Mat4)) * kMaxModelTransforms;
    const u32 depthsBytes = (static_cast<u32>(sizeof(ModelDepth)) * kMaxModelTransforms + 15U) & ~15U;
    const u32 boundsBytes = (static_cast<u32>(sizeof(ModelBounds)) * kMaxModelTransforms + 15U) & ~15U;
    const u32 drawsBytes = (static_cast<u32>(sizeof(ModelDraw)) * kMaxModelDraws + 63U) & ~63U;
    const u32 spriteBytes = 2U * kSpritePacketBytes;
    const u32 decalBytes = 2U * kDecalPacketBytes;
    const u32 particleBytes = 2U * kParticlePacketBytes;
    const u32 bytes = headBytes + colorsBytes + transformsBytes + depthsBytes + boundsBytes + drawsBytes + spriteBytes + decalBytes + particleBytes;
    u8 * const block = static_cast<u8 *>(system::heap::TryAlloc(bytes, TAG_RENDER, 64));

    if (block == nullptr) [[unlikely]]
    {
        return nullptr;
    }

    auto * const models = static_cast<SceneModels *>(static_cast<void *>(block));
    std::memset(static_cast<void *>(models), 0, sizeof(SceneModels));
    u8 * cursor = block + headBytes;
    models->colors = static_cast<qword_t *>(static_cast<void *>(cursor));
    cursor += colorsBytes;
    models->transforms = static_cast<math::Mat4 *>(static_cast<void *>(cursor));
    cursor += transformsBytes;
    models->depths = static_cast<ModelDepth *>(static_cast<void *>(cursor));
    cursor += depthsBytes;
    models->bounds = static_cast<ModelBounds *>(static_cast<void *>(cursor));
    cursor += boundsBytes;
    models->draws = static_cast<ModelDraw *>(static_cast<void *>(cursor));
    cursor += drawsBytes;
    models->spritePackets = cursor;
    cursor += spriteBytes;
    models->decalPackets = cursor;
    cursor += decalBytes;
    models->particlePackets = cursor;
    models->packetFrame = ~0U;
    models->serial = 1;
    Log(LogLevel::Info, "[D3BFG] world models: store=%u\n", bytes);
    return models;
}

u32 FloatBits(float value)
{
    u32 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

} // namespace

s16 ToS16(float value)
{
    const float rounded = value + (value >= 0.0f ? 0.5f : -0.5f);
    return static_cast<s16>(rounded >= 32767.0f ? 32767.0f : rounded <= -32767.0f ? -32767.0f : rounded);
}

// The packet is the cooked one's (assets/world.cpp): the header (position offset, entry qwords,
// position scale, UV scale and offset), the entries (each its vertex's qword offset in the input half),
// then the vertices' positions, UVs and colours, and ITOP their count.
u32 WriteListPacket(u32 * out, const ListBatch & batch)
{
    const u32 count = batch.vertexCount;
    const u32 indexQwords = (batch.entryCount + 3U) / 4U;
    const u32 vertexBase = 2U + indexQwords;
    PS2_AssertMsg(batch.entryCount != 0 && vertexBase + kVertexQwords * count <= kBatchQwords, "a list batch overflows the input half");

    float uvReach = 0.0f;

    for (u32 vertex = 0; vertex < count; ++vertex)
    {
        uvReach = math::Maxf(uvReach, math::Maxf(math::Fabsf(batch.uvs[vertex][0]), math::Fabsf(batch.uvs[vertex][1])));
    }

    const float uvUnits = uvReach * kUvUnits > kMaxUnitsValue ? kMaxUnitsValue / uvReach : kUvUnits;
    u32 * words = out;

    *words++ = dma::VifStcycl(1U, 1U);
    *words++ = dma::VifUnpack(dma::UnpackFormat::V4_32, 2U, 0U, true, false);
    *words++ = FloatBits(batch.offset[0]);
    *words++ = FloatBits(batch.offset[1]);
    *words++ = FloatBits(batch.offset[2]);
    *words++ = indexQwords;
    *words++ = FloatBits(1.0f / batch.positionUnits);
    *words++ = FloatBits(1.0f / uvUnits);
    *words++ = 0;
    *words++ = 0;

    // Padding repeats the first vertex with ADC, which draws nothing.
    *words++ = dma::VifUnpack(dma::UnpackFormat::V4_16, indexQwords, 2U, true, true);

    for (u32 entry = 0; entry < indexQwords * 4U; entry += 2U)
    {
        u32 pair = 0;

        for (u32 lane = 0; lane < 2U; ++lane)
        {
            const u32 value = entry + lane < batch.entryCount ? batch.entries[entry + lane] : kEntryAdc;
            const u32 offset = vertexBase + kVertexQwords * (value & ~kEntryAdc);
            pair |= ((offset | (value & kEntryAdc)) & 0xFFFFU) << (16U * lane);
        }

        *words++ = pair;
    }

    *words++ = dma::VifStcycl(kVertexQwords, 1U);
    *words++ = dma::VifUnpack(dma::UnpackFormat::V4_16, count, vertexBase, true, false);

    for (u32 vertex = 0; vertex < count; ++vertex)
    {
        const float * const position = batch.positions[vertex];
        const s16 x = ToS16((position[0] - batch.offset[0]) * batch.positionUnits);
        const s16 y = ToS16((position[1] - batch.offset[1]) * batch.positionUnits);
        const s16 z = ToS16((position[2] - batch.offset[2]) * batch.positionUnits);
        *words++ = static_cast<u16>(x) | (static_cast<u32>(static_cast<u16>(y)) << 16);
        *words++ = static_cast<u16>(z);
    }

    *words++ = dma::VifUnpack(dma::UnpackFormat::V4_16, count, vertexBase + 1U, true, false);

    for (u32 vertex = 0; vertex < count; ++vertex)
    {
        const s16 s = ToS16(batch.uvs[vertex][0] * uvUnits);
        const s16 t = ToS16(batch.uvs[vertex][1] * uvUnits);
        *words++ = static_cast<u16>(s) | (static_cast<u32>(static_cast<u16>(t)) << 16);
        *words++ = 0;
    }

    *words++ = dma::VifUnpack(dma::UnpackFormat::V4_8, count, vertexBase + 2U, true, true);

    for (u32 vertex = 0; vertex < count; ++vertex)
    {
        const u8 * const color = batch.colors[vertex];
        *words++ = color[0] | (static_cast<u32>(color[1]) << 8) | (static_cast<u32>(color[2]) << 16) | (static_cast<u32>(color[3]) << 24);
    }

    *words++ = dma::VifItop(count);

    while (((words - out) & 3) != 0)
    {
        *words++ = dma::kVifNop;
    }

    return static_cast<u32>(words - out) / 4U;
}

// ------------------------------------------------------------------------------------------------
// The scene models' store
// ------------------------------------------------------------------------------------------------

PS2_COLD_FUNC void SetSceneModel(int entityDefHandle, bool drawn, const SceneSkin * skin)
{
    for (u32 index = 0; index < s_handleCount; ++index)
    {
        if (s_handles[index] == entityDefHandle)
        {
            if (!drawn)
            {
                --s_handleCount;
                s_handles[index] = s_handles[s_handleCount];
                s_skins[index] = s_skins[s_handleCount];
            }
            else
            {
                s_skins[index] = skin;
            }

            return;
        }
    }

    if (drawn && s_handleCount < kMaxSceneModels)
    {
        s_handles[s_handleCount] = entityDefHandle;
        s_skins[s_handleCount] = skin;
        ++s_handleCount;
    }
}

const SceneSkin * const * SceneModelSkins()
{
    return s_skins;
}

PS2_COLD_FUNC void SetModelSkinning(ModelSkinning skinning)
{
    s_skinning = skinning;
}

ModelSkinning GetModelSkinning()
{
    return s_skinning;
}

const int * SceneModelHandles(u32 & count)
{
    count = s_handleCount;
    return s_handles;
}

SceneModels * AcquireSceneModels()
{
    if (s_models == nullptr && !s_allocationFailed)
    {
        s_models = CreateSceneModels();

        if (s_models == nullptr) [[unlikely]]
        {
            s_allocationFailed = true;
            Log(LogLevel::Error, "scene models left out: no memory for their packets\n");
        }
    }

    return s_models;
}

SceneModels * CurrentSceneModels()
{
    return s_models;
}

#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS

bool AcquireCpuPacking(SceneModels & models)
{
    if (models.packets != nullptr)
    {
        return true;
    }

    if (s_packingFailed)
    {
        return false;
    }

    const u32 packetsBytes = 2U * kModelPacketBytes;
    const u32 stampsBytes = static_cast<u32>(sizeof(u32)) * kMaxSharedVertices;
    const u32 slotsBytes = kMaxSharedVertices;
    u8 * const block = static_cast<u8 *>(system::heap::TryAlloc(packetsBytes + stampsBytes + slotsBytes + kModelPackerBytes, TAG_RENDER, 64));

    if (block == nullptr) [[unlikely]]
    {
        s_packingFailed = true;
        Log(LogLevel::Error, "scene models' CPU path left out: no memory for its packets\n");
        return false;
    }

    models.packets = block;
    models.stamps = static_cast<u32 *>(static_cast<void *>(block + packetsBytes));
    models.slots = block + packetsBytes + stampsBytes;
    models.packer = block + packetsBytes + stampsBytes + slotsBytes;
    std::fill_n(models.stamps, kMaxSharedVertices, 0U);
    Log(LogLevel::Info, "[D3BFG] world models: packets=%u\n", packetsBytes);
    return true;
}

#endif // PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS

PS2_COLD_FUNC void FreeModels()
{
    s_handleCount = 0;
    s_skinning = ModelSkinning::Cpu;
    s_allocationFailed = false;
#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
    s_packingFailed = false;
#endif

    if (s_models == nullptr && s_bumpCluts == nullptr)
    {
        return;
    }

    // A chain in flight may still read the packets, colour blocks and bump CLUTs.
    if (dma::IsInitialized())
    {
        dma::WaitIdle();
    }

    system::heap::Free(s_bumpCluts);
    s_bumpCluts = nullptr;
    s_bumpClutsFailed = false;

    if (s_models == nullptr)
    {
        return;
    }

    if (s_models->packets != nullptr)
    {
        system::heap::Free(s_models->packets);
    }

    system::heap::Free(s_models);
    s_models = nullptr;
}

const ModelDraw * ModelDraws(u32 & count)
{
    count = s_models != nullptr ? s_models->drawCount : 0U;
    return s_models != nullptr ? s_models->draws : nullptr;
}

const math::Mat4 & ModelTransform(u32 index)
{
    PS2_AssertMsg(s_models != nullptr && index < s_models->transformCount, "a model transform outside the pass's");
    return s_models->transforms[index];
}

const ModelDepth & ModelTransformDepth(u32 index)
{
    PS2_AssertMsg(s_models != nullptr && index < s_models->transformCount, "a model transform outside the pass's");
    return s_models->depths[index];
}

const ModelBounds & ModelTransformBounds(u32 index)
{
    PS2_AssertMsg(s_models != nullptr && index < s_models->transformCount, "a model transform outside the pass's");
    return s_models->bounds[index];
}

const void * ModelColorBlock(u32 index)
{
    PS2_AssertMsg(s_models != nullptr && index < s_models->transformCount, "a model transform outside the pass's");
    return s_models->colors + (s_models->packetContext * kMaxModelTransforms + index) * kModelColorQwords;
}

qword_t * BumpClutBuffer(u32 context)
{
    PS2_AssertMsg(context < 2U, "a bump CLUT buffer outside the drawing contexts");

    if (s_bumpCluts == nullptr && !s_bumpClutsFailed)
    {
        s_bumpCluts = static_cast<qword_t *>(system::heap::TryAlloc(sizeof(qword_t) * kLayerClutQwords * kMaxBumpCluts * 2U, TAG_RENDER, 64));

        if (s_bumpCluts == nullptr) [[unlikely]]
        {
            s_bumpClutsFailed = true;
            Log(LogLevel::Warning, "[D3BFG] no memory for the bump CLUTs: bumped batches draw flat\n");
        }
    }

    return s_bumpCluts != nullptr ? s_bumpCluts + kLayerClutQwords * kMaxBumpCluts * context : nullptr;
}

void SetModelBumpLight(u32 index, const float (&light)[4])
{
    PS2_AssertMsg(index < kMaxModelTransforms, "a bump light outside the transforms");
    std::copy(light, light + 4, s_bumpLights[index]);
}

void WriteBumpClut(const ModelDraw & draw, qword_t * out)
{
    PS2_AssertMsg(draw.bumpFit != nullptr && draw.bumpPalette != nullptr && draw.record != nullptr && draw.joints != nullptr,
                  "a bump CLUT for a batch without a relit palette");

    // The light in the batch's bind pose (its light joint's rotation, rows of jointsInverted, transposed),
    // then in its layer's space through its fit (row-major), over the entries' scale of 127.
    const float * const light = s_bumpLights[draw.transform];
    const float * const joint = draw.joints + 12U * draw.palette[draw.record->pad & skin::kBatchLightSlotMask];
    float bind[3];

    for (u32 column = 0; column < 3; ++column)
    {
        bind[column] = joint[column] * light[0] + joint[4U + column] * light[1] + joint[8U + column] * light[2];
    }

    const float * const m = draw.bumpFit->matrix;
    const float scale = 1.0f / 127.0f;
    const float lx = (m[0] * bind[0] + m[1] * bind[1] + m[2] * bind[2]) * scale;
    const float ly = (m[3] * bind[0] + m[4] * bind[1] + m[5] * bind[2]) * scale;
    const float lz = (m[6] * bind[0] + m[7] * bind[1] + m[8] * bind[2]) * scale;
    const float flat = (1.0f - light[3]) * 128.0f;
    const float lit = light[3] * kBumpGain * 128.0f;

    // TRXPOS, TRXREG and TRXDIR for the 16x16 PSMCT32 CLUT at its blocks, then the entries (WriteLayerClut).
    out[0].dw[0] = GIF_SET_TAG(3, 0, 0, 0, GIF_FLG_PACKED, 1);
    out[0].dw[1] = GIF_REG_AD;
    out[1].dw[0] = GS_SET_TRXPOS(0, 0, 0, 0, 0);
    out[1].dw[1] = GS_REG_TRXPOS;
    out[2].dw[0] = GS_SET_TRXREG(16, 16);
    out[2].dw[1] = GS_REG_TRXREG;
    out[3].dw[0] = GS_SET_TRXDIR(0);
    out[3].dw[1] = GS_REG_TRXDIR;
    out[4].dw[0] = GIF_SET_TAG(64, 1, 0, 0, GIF_FLG_IMAGE, 0);
    out[4].dw[1] = 0;
    u32 * const entries = static_cast<u32 *>(static_cast<void *>(out + 5));

    // Each position's entry in CSM1's order: each 32-entry group's middle runs of 8 swapped.
    for (u32 position = 0; position < skin::kBumpPaletteEntries; ++position)
    {
        const u32 index = (position & ~0x18U) | ((position & 0x08U) << 1) | ((position & 0x10U) >> 1);
        const s8 * const normal = draw.bumpPalette[index].normal;
        const float facing = math::Maxf(static_cast<float>(normal[0]) * lx + static_cast<float>(normal[1]) * ly + static_cast<float>(normal[2]) * lz, 0.0f);
        const float alpha = flat + lit * facing + 0.5f;
        const u32 value = alpha >= 255.0f ? 255U : static_cast<u32>(alpha);
        entries[position] = 0x00808080U | (value << 24);
    }

    SyncDCache(out, out + kLayerClutQwords);
}

} // namespace ps2::renderer::world
