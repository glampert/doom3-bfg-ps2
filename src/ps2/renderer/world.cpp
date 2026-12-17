// ================================================================================================
// File: world.cpp
// Brief: Load a cooked world (its tables, its packets streamed by area, or the whole file) and draw its
// batches through world_lm.vusl: frame constants, the depth pass state, one
// program bind, then one REF'd batch per cooked packet.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/renderer/world.h"
#include "ps2/qwords.h"
#include "ps2/renderer/dma.h"
#include "ps2/renderer/dma_list.h"
#include "ps2/renderer/render_system.h"
#include "ps2/renderer/skin_format.h"
#include "ps2/renderer/texture_format.h"
#include "ps2/renderer/world_textures.h"
#include "ps2/system/aio.h"
#include "ps2/system/heap.h"
#include "ps2/system/log.h"

#include <gs_gp.h>
#include <idlib/precompiled.h> // memTag_t for the world allocation
#include <kernel.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace ps2::renderer::world
{

namespace
{

static bool s_texturesEnabled = true;
static bool s_lightmapsEnabled = true;
static bool s_guisEnabled = true;
static bool s_modelsEnabled = true;
#if PS2_D3BFG_GPU_SAMPLER
static bool s_fillEnabled = true;
#endif // PS2_D3BFG_GPU_SAMPLER
static Textures * s_passTextures = nullptr;
static TextureStats s_lastStats = {};
static PacketStats s_lastPacketStats = {};
static DrawStats s_drawStats = {};

static const Level * s_passLevel = nullptr;

// The batches of the coming pass (Level::passOrder holds them), planned by PlanArea.
static u32 s_passCount = 0;
// The pass's time (BeginPass), for the models' texture matrices.
static float s_passTime = 0.0f;

// PlanArea has begun the next pass's plan.
static bool s_planning = false;

// Where the coming pass's moved entities' batches start in Level::passOrder: they fill it from its
// end down, the areas' from its start up.
static u32 s_entityOrder = 0;

// The pass's view-projection, and the entity draw whose transform the frame constants hold (none:
// the view-projection itself; from kGuiMatrix on, a GUI's; from kModelMatrix on, a scene model's).
alignas(16) static math::Mat4 s_viewProjection = {};
// The frame constants' projection to the GS window (vu::kWindowQwordCount qwords), which every matrix
// change unpacks again: a view weapon's narrows its depth range (ModelDepth).
alignas(16) static math::Vec4 s_window[vu::kWindowQwordCount] = {};
static constexpr u32 kViewMatrix = ~0U;
// The view-projection, or a moved entity's draw (kBiasedDraw | n), with the window depth nudged toward the
// eye: a translucent surface (no base pass) is other triangles than the surface it lies on, and in 16 bits of
// depth the two trade places by rounding (the mess hall's vending machine fronts).
static constexpr u32 kViewMatrixBiased = ~1U;
static constexpr u32 kBiasedDraw = 0x40000000U;
static constexpr u32 kGuiMatrix = 0x10000U;
static constexpr u32 kModelMatrix = 0x20000U;
static u32 s_matrixDraw = kViewMatrix;

// Whether a pass plans (PlanBatch) and steps over (AdvanceBatch) this batch: all but a textured
// pass's sky batches, which write depth alone.
static bool Planned(const Level & level, const BatchRecord & batch)
{
    return !(s_texturesEnabled && IsSky(level.textures, batch.material));
}

// Whether a batch belongs to a drawn record that the game's entities draw (no area draws it then).
static bool EntityBatch(const Level & level, u32 batch)
{
    return level.entities != nullptr && (level.entities->batches[batch >> 5U] & (1U << (batch & 31U))) != 0;
}

// The batches of a drawn record: its surfaces', contiguous in its area.
static void RecordBatches(const Sections & sections, const EntityRecord & record, u32 & first, u32 & end)
{
    const SurfaceRecord & last = sections.surfaces[record.firstSurface + record.surfaceCount - 1U];
    first = sections.surfaces[record.firstSurface].firstBatch;
    end = last.firstBatch + last.batchCount;
}

// Plans an area's packets once a pass: a drawn area's, and a moved entity's area's.
static void PlanPackets(const Level & level, u32 area)
{
    if (level.entities != nullptr)
    {
        u32 & word = level.entities->plannedAreas[area >> 5U];
        const u32 bit = 1U << (area & 31U);

        if ((word & bit) != 0)
        {
            return;
        }

        word |= bit;
    }

    PlanAreaPackets(level.packets, area);
}

// Starts the coming pass's plan at its first PlanArea or PlanEntity.
static void BeginPlanning(const Level & level)
{
    if (s_planning)
    {
        return;
    }

    BeginPlan(level.textures);
    BeginPlanPackets(level.packets);
    s_planning = true;
    s_passCount = 0;
    s_entityOrder = level.sections.batchCount;

    if (level.entities != nullptr)
    {
        level.entities->drawCount = 0;
        std::fill_n(level.entities->plannedAreas, (level.sections.areaCount + 31U) / 32U, 0U);
    }

    if (level.lights != nullptr)
    {
        level.lights->orderCount = 0;
    }

    if (level.guis != nullptr)
    {
        level.guis->viewCount = 0;
        level.guis->drawCount = 0;
    }
}

// Whether a pass draws the switchable lights' layers: the game bound their lights, the lightmap pass
// is on, and the draw buffer has the 8-bit alpha the layers weight their diffuse by.
static bool LayersDrawn(const Level & level)
{
    return level.lights != nullptr && s_lightmapsEnabled && gs::FrameFormatBits(gs::GetFrameFormat()) == 32;
}

// A projected light (SetProjector): its rows, the six planes bounding its lit volume (S, Q - S, T, Q - T
// and the falloff's two ends, each kept >= 0), the colour its diffuse pass takes, and its light material
// by name, found in each level once.
struct ProjectorLight
{
    alignas(16) vu::Projector projector;
    float planes[6][4];
    u32 words[4];
    const char * name;
    const Level * level;
    u32 material;
    bool overBudget; // left out of this pass by the plan (kProjectorBatchBudget)
    float origin[3]; // the light's place (SetProjectorOrigin), where its shadows point away from
};

alignas(16) static ProjectorLight s_projectors[kMaxProjectors] = {};
// Each light's colour block, one a drawing context.
alignas(64) static qword_t s_projectorColor[kMaxProjectors][2][4];
static u32 s_projectorCount = 0;
// The last pass's projector phases (LastProjector), its lights' together.
static u32 s_projectorDrawn = 0;
static u32 s_projectorCulled = 0;
static u32 s_projectorModels = 0;
static u32 s_projectorModelsCulled = 0;
// The coming pass's scissor (SetPassScissor), applied from BeginPass to EndPass.
static gs::PixelRect s_passScissor = {};
static bool s_passScissored = false;
// Whether the coming pass draws over a mirror's reflection (SetPassMirror): its mirrors' depth then
// keeps the pass's other batches off it.
static bool s_passMirror = false;
// The coming pass's eye plane (SetPassEyePlane): normal and offset, distance n.p + d in front.
static float s_passEyePlane[4] = {};
static bool s_passEyeCulled = false;
static u32 s_projectorOverBudget = 0;
static u32 s_projectorLights = 0;
static const char * s_projectorFirst = nullptr;

// The level's projected lights' materials (IsProjectorMaterial), found once a level: mars_city1 has 12.
static constexpr u32 kMaxProjectorMaterials = 32;
static const Level * s_projectorsLevel = nullptr;
static u32 s_projectorMaterials[kMaxProjectorMaterials] = {};
static u32 s_projectorMaterialCount = 0;

// Whether 'material' is one of the level's mirrors'.
static bool IsMirrorMaterial(const Level & level, u32 material)
{
    for (u32 index = 0; index < level.mirrorCount; ++index)
    {
        if (level.mirrors[index].material == material)
        {
            return true;
        }
    }

    return false;
}

// PassAheadOfEye for the pass's own code (the namespace's helpers come before its definition).
static bool AheadOfEye(const float (&boundsMin)[3], const float (&boundsMax)[3])
{
    if (!s_passEyeCulled)
    {
        return true;
    }

    // The box's corner furthest in front of the plane.
    float distance = s_passEyePlane[3];

    for (u32 axis = 0; axis < 3; ++axis)
    {
        distance += s_passEyePlane[axis] * (s_passEyePlane[axis] > 0.0f ? boundsMax[axis] : boundsMin[axis]);
    }

    return distance > 0.0f;
}

// Whether a pass leaves out 'material''s batches: a subview's (a scissored pass) its mirrors', which it
// sees from behind their plane, where their depth would cover the whole reflection (in its depth, its
// plan and its passes alike).
static bool SubviewHides(const Level & level, u32 material)
{
    return s_passScissored && IsMirrorMaterial(level, material);
}

// Whether the projector phase draws a scene model's batch: an opaque one of the VU path with a world
// material.
static bool ProjectorModel(const ModelDraw & draw)
{
    return !draw.passes && !draw.fading && draw.joints != nullptr && draw.material != kNoModelMaterial;
}

// Whether a box reaches a projector's lit volume: none of the six planes has it wholly behind it (its
// corner furthest along the plane's normal below 0).
static bool InProjector(const float (&boundsMin)[3], const float (&boundsMax)[3], const ProjectorLight & light)
{
    for (const float (&plane)[4] : light.planes)
    {
        float distance = plane[3];

        for (u32 axis = 0; axis < 3; ++axis)
        {
            distance += plane[axis] * (plane[axis] > 0.0f ? boundsMax[axis] : boundsMin[axis]);
        }

        if (distance < 0.0f)
        {
            return false;
        }
    }

    return true;
}

static bool InProjector(const BatchRecord & batch, const ProjectorLight & light)
{
    return InProjector(batch.boundsMin, batch.boundsMax, light);
}

// Whether a projector phase draws a model batch: an opaque skinned one whose entity's box reaches the
// light (DL2: before, every model drew in every light's phase).
static bool InProjector(const ModelDraw & draw, const ProjectorLight & light)
{
    if (!ProjectorModel(draw))
    {
        return false;
    }

    const ModelBounds & bounds = ModelTransformBounds(draw.transform);
    return InProjector(bounds.min, bounds.max, light);
}

// Whether projector 'slot' has light shadows this pass (CHARACTER_SHADOWS.md, SH2b): its phase then draws
// its image for every batch first, clears it under the shadows, then adds every batch's diffuse.
static bool HasLightShadows(u32 slot)
{
    const LightShadows & shadows = ModelLightShadows();

    for (u32 index = 0; index < shadows.count; ++index)
    {
        if (shadows.shadows[index].slot == slot)
        {
            return true;
        }
    }

    return false;
}

// The walks of a light's projector phase. With light shadows: 0 draws the image of every batch without an alpha
// test, the shadows then clear it, 1 adds their diffuse, and 2 draws the alpha-tested ones' image and diffuse a batch
// at a time (an alpha-tested surface's image covers its holes, and would light the surface seen through them).
// Without: 3, every batch so. Whether 'walk' takes a batch of 'material'.
static constexpr u32 kWalkEveryBatch = 3;

static bool WalkTakes(const Textures * textures, u32 walk, u32 material)
{
    if (walk == kWalkEveryBatch)
    {
        return true;
    }

    const bool tested = s_texturesEnabled && textures != nullptr && AlphaTested(textures, material);
    return tested == (walk == 2);
}

// The projector phase draws when a light is set, its material is a projected light's in this level,
// the pass draws textured or lightmapped (the light's image streams with either; lightmapped alone,
// its second draw adds the untextured colour, which the retail gate's reference models), and the
// frame has a destination alpha (32-bit draw buffers, as the layers).
static u32 ProjectorMaterial(const Level & level, ProjectorLight & light)
{
    if (level.textures == nullptr || !(s_texturesEnabled || s_lightmapsEnabled) || gs::FrameFormatBits(gs::GetFrameFormat()) != 32)
    {
        return ~0U;
    }

    if (light.level != &level)
    {
        light.level = &level;
        light.material = ~0U;

        for (u32 index = 0; index < level.sections.materialCount; ++index)
        {
            if (strcmp(level.sections.strings + level.sections.materials[index].nameOffset, light.name) == 0)
            {
                light.material = ProjectorTexture(level.textures, index) != ~0U ? index : ~0U;
                break;
            }
        }
    }

    return light.material;
}

// The layer phase's order: lit through a page, then per vertex; by layer (a CLUT and a level a run),
// page, then material.
static u64 LayerOrderKey(const BatchRecord & batch)
{
    const u64 perVertex = batch.lightmapPage == kNoLightmap ? 1U : 0U;
    return (perVertex << 48) | (static_cast<u64>(batch.flags >> kLayerShift) << 32) | (static_cast<u64>(batch.lightmapPage) << 16) | batch.material;
}


// Has the frame constants hold draw 'draw''s transform x the view-projection (kViewMatrix: the
// view-projection alone; kGuiMatrix + n: GUI n's; kModelMatrix + n: scene model transform n's) before
// the next batch.
static void UseMatrix(dma::DisplayList & list, const Level & level, u32 draw)
{
    if (s_matrixDraw == draw)
    {
        return;
    }

    s_matrixDraw = draw;

    if (draw == kViewMatrix)
    {
        list.SetViewProjection(s_viewProjection, s_window);
        return;
    }

    if (draw == kViewMatrixBiased)
    {
        alignas(16) math::Vec4 biased[vu::kWindowQwordCount] = { s_window[0], s_window[1] };
        biased[1].z += kDecalDepthBias;
        list.SetViewProjection(s_viewProjection, biased);
        return;
    }

    const bool biased = (draw & kBiasedDraw) != 0 && (draw & ~kBiasedDraw) < kGuiMatrix;
    draw &= ~(biased ? kBiasedDraw : 0U);
    const math::Mat4 & transform = draw >= kModelMatrix ? ModelTransform(draw - kModelMatrix)
                                   : draw >= kGuiMatrix ? level.guis->transforms[draw - kGuiMatrix]
                                                        : level.entities->draws[draw].transform;
    alignas(16) math::Mat4 mvp = transform * s_viewProjection;
    alignas(16) math::Vec4 window[vu::kWindowQwordCount] = { s_window[0], s_window[1] };

    // A translucent surface of a moved entity: the same nudge as the area's (kViewMatrixBiased).
    if (biased)
    {
        window[1].z += kDecalDepthBias;
    }

    // A GUI on a view weapon takes its depth squeeze (CollectGuis).
    if (draw >= kGuiMatrix && draw < kModelMatrix && level.guis->depthScales[draw - kGuiMatrix] != 1.0f)
    {
        const float scale = level.guis->depthScales[draw - kGuiMatrix];
        window[1].z += window[0].z * (1.0f - scale);
        window[0].z *= scale;
    }

    // A scene model's depth hacks (ModelDepth): its window depth squeezed toward the near plane's,
    // its clip z offset.
    if (draw >= kModelMatrix)
    {
        const ModelDepth & depth = ModelTransformDepth(draw - kModelMatrix);
        window[1].z += window[0].z * (1.0f - depth.scale) + depth.bias;
        window[0].z *= depth.scale;
        mvp.m[3][2] += depth.offset;
    }

    list.SetViewProjection(mvp, window);
}

// The GUIs' batches (CollectGuis), in their order: each run's once a pass of its material, under its
// GUI's matrix, the blend its pass's phase takes (an opaque base pass draws through its unblended
// tags), depth tested and no longer written. A run's pass whose state cannot be had leaves its
// batches out.
static void DrawGuis(dma::DisplayList & list, const Level & level, gs::DrawContext context, const void * unlit)
{
    const GameGuis * const guis = level.guis;

    if (guis == nullptr || guis->drawCount == 0)
    {
        return;
    }

    const void * state = nullptr;
    bool blended = false;
    gs::PassBlend current = gs::PassBlend::Add;

    for (u32 index = 0; index < guis->drawCount; ++index)
    {
        const GuiDraw & draw = guis->draws[index];

        if (draw.first)
        {
            AdvanceBatch(s_passTextures);
            state = GuiState(s_passTextures, list, draw.material, draw.pass);

            if (state == nullptr)
            {
                continue;
            }

            const gs::PassBlend blend = draw.pass == kGuiBasePass ? gs::PassBlend::Alpha : PhaseBlend(PassPhaseOf(s_passTextures, draw.material, draw.pass));

            if (!blended || blend != current)
            {
                gs::SetPassBlend(list, context, blend, false);
                blended = true;
                current = blend;
            }
        }

        if (state == nullptr)
        {
            continue;
        }

        UseMatrix(list, level, kGuiMatrix + draw.view);
        list.DrawBatch(draw.packet, draw.qwords, state, kBatchStateBlockQwords, unlit, kPageStateBlockQwords);

#if PS2_D3BFG_FRAME_LOG
        ++s_drawStats.batches;
        ++s_drawStats.passBatches;
        s_drawStats.packetQwords += draw.qwords;
#endif // PS2_D3BFG_FRAME_LOG
    }
}

// The scene models' batches (CollectModels), opaque, each under its entity's matrix: the CPU path's
// packets through the world program, the VU path's cooked batches through model_skin, each with its
// palette copied from id's jointsInverted into the list.
static void DrawModels(dma::DisplayList & list, const Level & level, const void * unlit)
{
    u32 count = 0;
    const ModelDraw * const draws = ModelDraws(count);

    if (count == 0)
    {
        return;
    }

    // A pass lists one path's opaque batches (the passes' draw later, DrawModelPasses).
    u32 first = 0;

    while (first < count && (draws[first].passes || draws[first].fading))
    {
        ++first;
    }

    if (first == count)
    {
        return;
    }

    const bool skinned = draws[first].joints != nullptr;

    if (skinned)
    {
        list.SetProgram(vu::Program::ModelSkin);
    }

    for (u32 index = 0; index < count; ++index)
    {
        const ModelDraw & draw = draws[index];
        const bool material = draw.material != kNoModelMaterial;

        // A translucent surface draws with the passes, a fading body's after them (DrawModelPasses).
        if (draw.passes || draw.fading)
        {
            continue;
        }

        PS2_AssertMsg((draw.joints != nullptr) == skinned, "a pass mixes the model paths");

        // A batch with a world material is in the pass's plan (BeginPass): its texture's next use.
        if (material)
        {
            AdvanceBatch(s_passTextures);
        }

        const void * const state = BatchState(material ? s_passTextures : nullptr, list, draw.material);

        if (state == nullptr)
        {
            continue;
        }

        UseMatrix(list, level, kModelMatrix + draw.transform);

        if (skinned)
        {
            // The batch colour unless the vertices bring theirs. Each joint is three qwords of
            // jointsInverted, copied whole.
            const void * const color = draw.colors != nullptr ? unlit : ModelColorBlock(draw.transform);
            const u32 paletteQwords = vu::kSkinPaletteJointQwords * draw.paletteCount;
            qword_t * palette = list.DrawSkinnedBatch(draw.packet, draw.qwords, state, kBatchStateBlockQwords, color, kPageStateBlockQwords, draw.colors,
                                                      draw.colorAddress, draw.vertexCount, draw.paletteAddress, paletteQwords);

            for (u32 slot = 0; slot < draw.paletteCount; ++slot)
            {
                CopyQwords<vu::kSkinPaletteJointQwords>(palette, draw.joints + 12U * draw.palette[slot]);
                palette += vu::kSkinPaletteJointQwords;
            }
        }
        else
        {
            list.DrawBatch(draw.packet, draw.qwords, state, kBatchStateBlockQwords, unlit, kPageStateBlockQwords);
        }

#if PS2_D3BFG_FRAME_LOG
        ++s_drawStats.batches;
        s_drawStats.packetQwords += draw.qwords;
#endif // PS2_D3BFG_FRAME_LOG
    }

    if (skinned)
    {
        list.SetProgram(vu::Program::WorldLightmapped);
    }
}

// The bump phase's CLUT count for LastBumpCluts, and its colour block: every vertex 0x80, so the
// texture's alpha (the relit CLUT's) reaches the blend unscaled.
static u32 s_bumpClutsDrawn = 0;
// LastBumpCluts: the last pass that drew bumped batches, kept for a frame after (a redraw between frames lists
// no view weapon).
static u32 s_bumpClutsKept = 0;
static u32 s_bumpClutsFrame = ~0U;
alignas(64) static qword_t s_bumpColor[4];
static bool s_bumpColorWritten = false;

// Whether a model batch draws in the bump phase (BeginPass plans exactly these, in order).
static bool BumpDraw(const ModelDraw & draw)
{
    return draw.bumpTexture != ~0U && !draw.passes && !draw.fading && draw.joints != nullptr && draw.material != kNoModelMaterial;
}

// The bumped batches (docs/plans/BUMP_MAPPING.md, BM2), after the opaque models: each draws again through
// model_skin under its entity's matrix, its relit CLUT (WriteBumpClut) uploaded over its layer's index
// texture's own first, the frame's colour multiplied by the texture's alpha (Cd x As) and its alpha kept (a
// GUI drawn after reads it; PCSX2's hardware renderer darkened the whole frame when it was written), depth
// tested GEQUAL on the same vertices and unwritten. A batch past kMaxBumpCluts, or whose index texture is not resident, keeps
// its flat light.
static void DrawBumps(dma::DisplayList & list, const Level & level, gs::DrawContext context)
{
    s_bumpClutsDrawn = 0;
    u32 count = 0;
    const ModelDraw * const draws = ModelDraws(count);
    qword_t * cluts = nullptr;
    bool started = false;

    for (u32 index = 0; index < count; ++index)
    {
        const ModelDraw & draw = draws[index];

        if (!BumpDraw(draw))
        {
            continue;
        }

        AdvanceBatch(s_passTextures);
        const void * const state = BumpState(s_passTextures, list, draw.bumpTexture, draw.material);
        u32 block = 0;

        if (state == nullptr || !BumpClut(s_passTextures, draw.bumpTexture, block) || s_bumpClutsDrawn == kMaxBumpCluts)
        {
            continue;
        }

        if (cluts == nullptr)
        {
            cluts = BumpClutBuffer(context == gs::DrawContext::Ctx1 ? 1U : 0U);

            if (cluts == nullptr)
            {
                continue;
            }
        }

        if (!started)
        {
            if (!s_bumpColorWritten)
            {
                const u32 white[4] = { 0x80, 0x80, 0x80, 0x80 };
                WriteColorBlock(s_bumpColor, white);
                SyncDCache(s_bumpColor, s_bumpColor + 4);
                s_bumpColorWritten = true;
            }

            gs::SetPassBlend(list, context, gs::PassBlend::MultiplyColor, false);
            list.SetProgram(vu::Program::ModelSkin);
            started = true;
        }

        qword_t * const clut = cluts + kLayerClutQwords * s_bumpClutsDrawn++;
        WriteBumpClut(draw, clut);
        list.UploadImage(clut, kLayerClutQwords, block);
        UseMatrix(list, level, kModelMatrix + draw.transform);
        const u32 paletteQwords = vu::kSkinPaletteJointQwords * draw.paletteCount;
        qword_t * palette = list.DrawSkinnedBatch(draw.packet, draw.qwords, state, kBatchStateBlockQwords, s_bumpColor, kPageStateBlockQwords, nullptr,
                                                  draw.colorAddress, draw.vertexCount, draw.paletteAddress, paletteQwords);

        for (u32 slot = 0; slot < draw.paletteCount; ++slot)
        {
            CopyQwords<vu::kSkinPaletteJointQwords>(palette, draw.joints + 12U * draw.palette[slot]);
            palette += vu::kSkinPaletteJointQwords;
        }

#if PS2_D3BFG_FRAME_LOG
        ++s_drawStats.batches;
        ++s_drawStats.passBatches;
        s_drawStats.packetQwords += draw.qwords;
#endif // PS2_D3BFG_FRAME_LOG
    }

    if (started)
    {
        list.SetProgram(vu::Program::WorldLightmapped);
        gs::SetPassBlend(list, context, gs::PassBlend::Add, true);
    }

    if (s_bumpClutsDrawn != 0)
    {
        s_bumpClutsKept = s_bumpClutsDrawn;
        s_bumpClutsFrame = renderer::FrameCount();
    }
}

// The models' translucent surfaces (eyes, hair, lenses) in 'phase': each batch again per pass of its
// material in the phase, in the plan's order (BeginPass), under its entity's matrix through model_skin;
// a lit diffuse takes the entity's ambient block. Depth tested, unwritten, as the areas' passes. A
// pass's texture matrix folds into the batch's UV dequantisation (a header qword sent per draw), so it
// must scale both axes alike without turning (an eye's centerScale and translate); another is left out.
// The EE's list batches (sprite and tube quads, decals) draw through the world program; a decal's take
// its vertices' colours through 'unlit', the page block without a lightmap pass.
static void DrawModelPasses(dma::DisplayList & list, const Level & level, gs::DrawContext context, PassPhase phase, bool & blending,
                            const void * unlit)
{
    u32 count = 0;
    const ModelDraw * const draws = ModelDraws(count);
    // The world program is bound between the phases; model_skin while skinned batches draw.
    bool program = false;

    for (u32 index = 0; index < count; ++index)
    {
        const ModelDraw & draw = draws[index];
        const u32 passes = draw.passes ? PassCount(s_passTextures, draw.material) : 0U;

        for (u32 pass = 0; pass < passes; ++pass)
        {
            if (PassPhaseOf(s_passTextures, draw.material, pass) != phase || (draw.sprite && pass != draw.pass))
            {
                continue;
            }

            AdvanceBatch(s_passTextures);

            // A sprite's quads or a decal: built for this pass, their UVs through its matrix already.
            if (draw.sprite)
            {
                const void * color = nullptr;
                const void * const state = GuiState(s_passTextures, list, draw.material, pass, &color);

                if (state == nullptr)
                {
                    continue;
                }

                if (!blending)
                {
                    gs::SetPassBlend(list, context, PhaseBlend(phase), false);
                    blending = true;
                }

                if (program)
                {
                    list.SetProgram(vu::Program::WorldLightmapped);
                    program = false;
                }

                UseMatrix(list, level, kModelMatrix + draw.transform);
                const void * const block = draw.vertexColors ? unlit : color != nullptr ? color : ModelColorBlock(draw.transform);
                list.DrawBatch(draw.packet, draw.qwords, state, kBatchStateBlockQwords, block, kPageStateBlockQwords);
#if PS2_D3BFG_FRAME_LOG
                ++s_drawStats.batches;
                ++s_drawStats.passBatches;
                s_drawStats.packetQwords += draw.qwords;
#endif // PS2_D3BFG_FRAME_LOG
                continue;
            }

            float matrix[6];
            const bool transformed = PassMatrixAt(s_passTextures, draw.material, pass, s_passTime, matrix);

            if (transformed && (matrix[1] != 0.0f || matrix[3] != 0.0f || matrix[0] != matrix[4]))
            {
                continue;
            }

            const void * color = nullptr;
            const void * const state = GuiState(s_passTextures, list, draw.material, pass, &color);

            if (state == nullptr)
            {
                continue;
            }

            // s' = a (raw x scale + offset) + translation, as one dequantisation.
            alignas(16) qword_t header;

            if (transformed)
            {
                const skin::BatchRecord & record = *draw.record;
                const float values[4] = { record.positionScale, matrix[0] * record.uvScale, matrix[0] * record.uvOffset[0] + matrix[2],
                                          matrix[4] * record.uvOffset[1] + matrix[5] };
                memcpy(&header, values, sizeof(values));
            }

            if (!blending)
            {
                gs::SetPassBlend(list, context, PhaseBlend(phase), false);
                blending = true;
            }

            if (!program)
            {
                list.SetProgram(vu::Program::ModelSkin);
                program = true;
            }

            UseMatrix(list, level, kModelMatrix + draw.transform);
            const u32 paletteQwords = vu::kSkinPaletteJointQwords * draw.paletteCount;
            qword_t * palette = list.DrawSkinnedBatch(draw.packet, draw.qwords, state, kBatchStateBlockQwords,
                                                      color != nullptr ? color : ModelColorBlock(draw.transform), kPageStateBlockQwords, nullptr,
                                                      draw.colorAddress, draw.vertexCount, draw.paletteAddress, paletteQwords,
                                                      transformed ? &header : nullptr);

            for (u32 slot = 0; slot < draw.paletteCount; ++slot)
            {
                CopyQwords<vu::kSkinPaletteJointQwords>(palette, draw.joints + 12U * draw.palette[slot]);
                palette += vu::kSkinPaletteJointQwords;
            }

#if PS2_D3BFG_FRAME_LOG
            ++s_drawStats.batches;
            ++s_drawStats.passBatches;
            s_drawStats.packetQwords += draw.qwords;
#endif // PS2_D3BFG_FRAME_LOG
        }
    }

    // A dying body's opaque batches, after the alpha phase's passes: its material's state with blended
    // tags, its entity's colour block carrying the fade in its alpha, (Cs - Cd) x As + Cd.
    for (u32 index = 0; phase == PassPhase::Alpha && index < count; ++index)
    {
        const ModelDraw & draw = draws[index];

        if (!draw.fading)
        {
            continue;
        }

        AdvanceBatch(s_passTextures);
        const void * const state = BatchState(s_passTextures, list, draw.material);

        if (state == nullptr)
        {
            continue;
        }

        if (!blending)
        {
            gs::SetPassBlend(list, context, PhaseBlend(phase), false);
            blending = true;
        }

        if (!program)
        {
            list.SetProgram(vu::Program::ModelSkin);
            program = true;
        }

        UseMatrix(list, level, kModelMatrix + draw.transform);
        const u32 paletteQwords = vu::kSkinPaletteJointQwords * draw.paletteCount;
        qword_t * palette = list.DrawSkinnedBatch(draw.packet, draw.qwords, state, kBatchStateBlockQwords, ModelColorBlock(draw.transform),
                                                  kPageStateBlockQwords, nullptr, draw.colorAddress, draw.vertexCount, draw.paletteAddress,
                                                  paletteQwords, nullptr, BlendedTags(state), kTagBlockQwords);

        for (u32 slot = 0; slot < draw.paletteCount; ++slot)
        {
            CopyQwords<vu::kSkinPaletteJointQwords>(palette, draw.joints + 12U * draw.palette[slot]);
            palette += vu::kSkinPaletteJointQwords;
        }

#if PS2_D3BFG_FRAME_LOG
        ++s_drawStats.batches;
        ++s_drawStats.passBatches;
        s_drawStats.packetQwords += draw.qwords;
#endif // PS2_D3BFG_FRAME_LOG
    }

    if (program)
    {
        list.SetProgram(vu::Program::WorldLightmapped);
    }
}

// Counts a batch the display list sent: 'lit' walks its stream again for the lightmap pass, 'pass'
// draws a material pass.
static void CountBatch(const BatchRecord & batch, bool lit, bool pass)
{
#if PS2_D3BFG_FRAME_LOG
    ++s_drawStats.batches;
    s_drawStats.vertices += batch.vertexCount;
    s_drawStats.packetQwords += batch.packetQwords;
    s_drawStats.litBatches += lit ? 1U : 0U;
    s_drawStats.passBatches += pass ? 1U : 0U;
#else // PS2_D3BFG_FRAME_LOG
    (void)batch;
    (void)lit;
    (void)pass;
#endif // PS2_D3BFG_FRAME_LOG
}

} // namespace

// The ramp CLUT upload at 'level' for a layer page (kLayerClutQwords): TRXPOS, TRXREG and TRXDIR for a
// 16x16 PSMCT32 rectangle at the CLUT's blocks, then its 256 entries in CSM1's order (each 32-entry
// group's middle two runs of 8 swapped), entry i's alpha i x level / kLayerSteps.
PS2_COLD_FUNC void WriteLayerClut(qword_t * out, u32 level)
{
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

    for (u32 position = 0; position < 256U; ++position)
    {
        const u32 index = (position & ~0x18U) | ((position & 0x08U) << 1) | ((position & 0x10U) >> 1);
        const u32 ramp = (index * level + kLayerSteps / 2U) / kLayerSteps;
        const u32 alpha = ramp < 255U ? ramp : 255U;
        entries[position] = alpha << 24;
    }
}


static_assert(kInputHalfQwords == vu::kInputHalfQwords, "world_format.h and the world programs disagree on the input half");
static_assert(kBatchQwords == vu::kBatchLightmapOffset && kBatchStateQwords == vu::kBatchLightmapQwords + vu::kBatchStateQwords,
              "world_format.h and the world programs disagree on where the batch state starts");
static_assert(kBatchStateBlockQwords == 1U + vu::kBatchStateQwords && kPageStateBlockQwords == 1U + vu::kBatchLightmapQwords,
              "a state block is its VIFcode and the qwords it unpacks");

PS2_COLD_FUNC void * ReadWhole(const char * path, u32 limit, u32 & bytes)
{
    bytes = 0;
    std::FILE * file = std::fopen(path, "rb");

    if (file == nullptr) [[unlikely]]
    {
        Log(LogLevel::Error, "cannot open %s\n", path);
        return nullptr;
    }

    const bool seeked = std::fseek(file, 0, SEEK_END) == 0;
    const long length = seeked ? std::ftell(file) : -1;
    const bool rewound = std::fseek(file, 0, SEEK_SET) == 0;

    if (!seeked || !rewound || length <= 0 || static_cast<unsigned long>(length) > limit) [[unlikely]]
    {
        std::fclose(file);
        Log(LogLevel::Error, "unusable file size in %s\n", path);
        return nullptr;
    }

    const u32 size = static_cast<u32>(length);
    void * storage = system::heap::TryAlloc(size, TAG_RENDER, kPacketAlignment);

    if (storage == nullptr) [[unlikely]]
    {
        std::fclose(file);
        Log(LogLevel::Error, "no memory for %s (%u bytes)\n", path, size);
        return nullptr;
    }

    const bool read = std::fread(storage, 1, size, file) == size;
    const bool closed = std::fclose(file) == 0;

    if (!read || !closed) [[unlikely]]
    {
        system::heap::Free(storage);
        Log(LogLevel::Error, "%s refused: read failed\n", path);
        return nullptr;
    }

    bytes = size;
    return storage;
}

PS2_COLD_FUNC bool Load(const char * path, Level & level)
{
    level = {};
    u32 bytes = 0;
    void * storage = ReadWhole(path, kMaxFileBytes, bytes);
    return storage != nullptr && Adopt(storage, bytes, path, level);
}

// The header and directory, read before the resident part's size is known: a SIF DMA target of whole
// cache lines.
alignas(64) static u8 s_directory[system::aio::RoundUp64(kDirectoryBytes)];

PS2_COLD_FUNC bool Open(const char * path, const char * name, Level & level)
{
    level = {};
    const int fd = open(path, O_RDONLY);
    const char * error = fd < 0 ? "cannot open it" : nullptr;
    const off_t end = error == nullptr ? lseek(fd, 0, SEEK_END) : -1;

    if (error == nullptr && (end < static_cast<off_t>(kDirectoryBytes) || end > static_cast<off_t>(kMaxFileBytes)))
    {
        error = "unusable file size";
    }

    // No request of an earlier world is pending: its Unload cancelled them.
    const u32 fileBytes = error == nullptr ? static_cast<u32>(end) : 0U;
    system::aio::Request request;
    request.fd = fd;
    request.dest = s_directory;
    request.destBytes = sizeof(s_directory);
    request.bytes = kDirectoryBytes;
    u32 resident = 0;

    if (error == nullptr)
    {
        resident = system::aio::ReadNow(request) == static_cast<int>(kDirectoryBytes) ? ResidentBytes(s_directory, fileBytes) : 0U;
        error = resident == 0 ? "not a D3WD file of this converter" : nullptr;
    }

    // Everything before the packets, in one allocation.
    if (error == nullptr)
    {
        level.storage = system::heap::TryAlloc(system::aio::RoundUp64(resident), TAG_RENDER, kPacketAlignment);
        request.dest = level.storage;
        request.destBytes = system::aio::RoundUp64(resident);
        request.bytes = resident;
        error = level.storage == nullptr ? "no memory for its tables"
                : system::aio::ReadNow(request) != static_cast<int>(resident) ? "read failed"
                                                                               : ValidateResident(static_cast<const u8 *>(level.storage), resident,
                                                                                                  fileBytes, level.sections);
    }

    if (error == nullptr)
    {
        level.bytes = resident;
        level.passOrder = static_cast<u32 *>(system::heap::TryAlloc(sizeof(u32) * (level.sections.batchCount + 1U), TAG_RENDER));
        error = level.passOrder == nullptr ? "no memory for its pass order" : nullptr;
    }

    if (error != nullptr) [[unlikely]]
    {
        Log(LogLevel::Error, "world %s refused: %s\n", name, error);
        system::heap::Free(level.passOrder);
        system::heap::Free(level.storage);

        if (fd >= 0)
        {
            close(fd);
        }

        level = {};
        return false;
    }

    // The packets take the descriptor; their reads land as passes need them.
    level.packets = OpenPackets(fd, level.sections, name);

    if (level.packets == nullptr) [[unlikely]]
    {
        system::heap::Free(level.passOrder);
        system::heap::Free(level.storage);
        level = {};
        return false;
    }

    const Sections & sections = level.sections;
    Log(LogLevel::Info, "[D3BFG] world %s: areas=%u surfaces=%u batches=%u portals=%u nodes=%u packets=%u bytes=%u resident=%u merged_entities=%u\n",
        name, static_cast<u32>(sections.areaCount), static_cast<u32>(sections.surfaceCount), static_cast<u32>(sections.batchCount),
        static_cast<u32>(sections.portalCount), static_cast<u32>(sections.nodeCount), static_cast<u32>(sections.packetBytes), fileBytes, resident,
        static_cast<u32>(sections.entityCount));

    return true;
}

PS2_COLD_FUNC bool LoadTextures(const char * path, Level & level)
{
    PS2_AssertMsg(level.storage != nullptr && level.textures == nullptr, "textures for no level, or twice");
    level.textures = OpenTextures(path, path, level.sections);
    return level.textures != nullptr;
}

PS2_COLD_FUNC bool Adopt(void * storage, u32 bytes, const char * name, Level & level)
{
    level = {};
    const char * error = Validate(static_cast<const u8 *>(storage), bytes, level.sections);

    if (error != nullptr) [[unlikely]]
    {
        system::heap::Free(storage);
        level = {};
        Log(LogLevel::Error, "world %s refused: %s\n", name, error);
        return false;
    }

    // The packets are read by the DMA from here on: nothing the cache holds may land on them later.
    SyncDCache(storage, static_cast<u8 *>(storage) + bytes);

    level.storage = storage;
    level.bytes = bytes;
    level.passOrder = static_cast<u32 *>(system::heap::TryAlloc(sizeof(u32) * (level.sections.batchCount + 1U), TAG_RENDER));
    level.packets = level.passOrder != nullptr ? HoldPackets(level.sections, level.sections.packets, name) : nullptr;

    if (level.passOrder == nullptr || level.packets == nullptr) [[unlikely]]
    {
        system::heap::Free(level.passOrder);
        system::heap::Free(storage);
        level = {};
        Log(LogLevel::Error, "world %s refused: no memory for its pass order or areas\n", name);
        return false;
    }

    const Sections & sections = level.sections;
    Log(LogLevel::Info, "[D3BFG] world %s: areas=%u surfaces=%u batches=%u portals=%u nodes=%u packets=%u bytes=%u resident=%u merged_entities=%u\n",
        name, static_cast<u32>(sections.areaCount), static_cast<u32>(sections.surfaceCount), static_cast<u32>(sections.batchCount),
        static_cast<u32>(sections.portalCount), static_cast<u32>(sections.nodeCount), static_cast<u32>(sections.packetBytes), bytes, bytes,
        static_cast<u32>(sections.entityCount));

    return true;
}

PS2_COLD_FUNC void Unload(Level & level)
{
    // A frame still in flight may read the packets: the caller has ended its frames.
    PS2_AssertMsg(!dma::IsInitialized() || !dma::InFlight(), "world unloaded while its packets may be in flight");

    if (s_passTextures == level.textures)
    {
        s_passTextures = nullptr;
    }

    // The scene's models were entities of this world.
    FreeModels();
    FreeTextures(level.textures);
    FreePackets(level.packets);
    system::heap::Free(level.passOrder);
    system::heap::Free(level.entities);
    system::heap::Free(level.lights);
    system::heap::Free(level.guis);
    system::heap::Free(level.bakedLightDefs);

    if (level.quads != nullptr)
    {
        system::heap::Free(level.quads->file);
        system::heap::Free(level.quads->materials);
        system::heap::Free(level.quads);
    }

    if (level.storage != nullptr)
    {
        system::heap::Free(level.storage);
    }

    level = {};
}

vu::FrameConstants MakeFrameConstants(const math::Mat4 & viewProjection, gs::DrawContext context)
{
    const math::Vec4 scale  = gs::WindowScale();
    const math::Vec4 offset = gs::WindowOffset();

    // The window state and the null tag are DisplayList::SetFrameConstants's.
    vu::FrameConstants constants = {};
    CopyQwords<sizeof(math::Mat4) / 16>(&constants.mvp, &viewProjection);
    constants.gsScale          = { scale.x, scale.y, scale.z };
    constants.clipShrink       = 1.0f - vu::kClipShrink;
    constants.gsOffset         = { offset.x, offset.y, offset.z };
    constants.clipDistance     = vu::kClipDistanceScale;
    constants.clipScale        = { vu::kGuardBandScale, vu::kGuardBandScale, 1.0f };
    constants.stripTag         = gs::DrawingTag(gs::Primitive::TriangleStrip, gs::VertexFormat::StColorPosition, context);
    constants.listTag          = gs::DrawingTag(gs::Primitive::Triangle, gs::VertexFormat::StColorPosition, context);
    constants.lightmapStripTag = gs::LightmapTag(gs::Primitive::TriangleStrip, gs::VertexFormat::StColorPosition, context);
    constants.lightmapListTag  = gs::LightmapTag(gs::Primitive::Triangle, gs::VertexFormat::StColorPosition, context);
    return constants;
}

void SetTexturesEnabled(bool enabled)
{
    s_texturesEnabled = enabled;
}

bool TexturesEnabled()
{
    return s_texturesEnabled;
}

void SetLightmapsEnabled(bool enabled)
{
    s_lightmapsEnabled = enabled;
}

bool LightmapsEnabled()
{
    return s_lightmapsEnabled;
}

void SetGuisEnabled(bool enabled)
{
    s_guisEnabled = enabled;
}

void SetModelsEnabled(bool enabled)
{
    s_modelsEnabled = enabled;
}

bool ModelsEnabled()
{
    return s_modelsEnabled;
}

bool GuisEnabled()
{
    return s_guisEnabled;
}

#if PS2_D3BFG_GPU_SAMPLER
void SetFillEnabled(bool enabled)
{
    s_fillEnabled = enabled;
}

bool FillEnabled()
{
    return s_fillEnabled;
}
#endif // PS2_D3BFG_GPU_SAMPLER

const TextureStats & LastPassTextureStats()
{
    return s_lastStats;
}

const PacketStats & LastPassPacketStats()
{
    return s_lastPacketStats;
}

void BeginPass(const Level & level, const math::Mat4 & viewProjection, float time, bool sky, int viewArea)
{
    s_passTextures = level.textures;
    s_passLevel = &level;
    s_passTime = time;
    s_planning = false;

    // The planned areas' packets resident first (a wait for any missing); an area refused draws
    // nothing, so its batches leave the plan before anything plans their textures.
    const Sections & sections = level.sections;

    if (!StreamPackets(level.packets, sections, viewArea))
    {
        u32 kept = 0;

        for (u32 index = 0; index < s_passCount; ++index)
        {
            if (BatchPacket(level.packets, sections.batches[level.passOrder[index]]) != nullptr)
            {
                level.passOrder[kept++] = level.passOrder[index];
            }
        }

        s_passCount = kept;
        kept = 0;

        for (u32 index = 0; level.lights != nullptr && index < level.lights->orderCount; ++index)
        {
            if (BatchPacket(level.packets, sections.batches[level.lights->order[index]]) != nullptr)
            {
                level.lights->order[kept++] = level.lights->order[index];
            }
        }

        if (level.lights != nullptr)
        {
            level.lights->orderCount = kept;
        }

        // A moved entity's batches all lie in its area: it draws whole or not at all.
        for (u32 draw = 0; level.entities != nullptr && draw < level.entities->drawCount; ++draw)
        {
            EntityDraw & entry = level.entities->draws[draw];

            if (entry.count != 0 && BatchPacket(level.packets, sections.batches[level.passOrder[entry.firstOrder]]) == nullptr)
            {
                entry.count = 0;
            }
        }
    }

    s_lastPacketStats = GetPacketStats(level.packets);

    // The pass draws its batches grouped by texture, then lightmap page, rather than area by area:
    // each texture then has one run of uses, which a mid-pass eviction needs least (the depth test
    // makes the order free for opaque surfaces). The order is the same every frame, so surfaces in
    // one plane never trade places. The plan lists the batches, then their material passes, in the
    // order EndPass draws them.
    std::sort(level.passOrder, level.passOrder + s_passCount, [&](u32 a, u32 b)
              {
                  const u32 keyA = BatchOrderKey(level.textures, sections.batches[a].material, sections.batches[a].lightmapPage);
                  const u32 keyB = BatchOrderKey(level.textures, sections.batches[b].material, sections.batches[b].lightmapPage);
                  return keyA != keyB ? keyA < keyB : a < b;
              });

    // The plan follows EndPass: the areas' batches, then each moved entity's, and the same for each
    // phase of material passes.
    const GameEntities * const entities = level.entities;
    const u32 drawCount = entities != nullptr ? entities->drawCount : 0U;

    for (u32 index = 0; index < s_passCount; ++index)
    {
        const BatchRecord & batch = sections.batches[level.passOrder[index]];
        PlanBatch(level.textures, batch.material, batch.lightmapPage, s_texturesEnabled, s_lightmapsEnabled);
    }

    for (u32 draw = 0; draw < drawCount; ++draw)
    {
        const EntityDraw & entry = entities->draws[draw];

        for (u32 index = entry.firstOrder; index < entry.firstOrder + entry.count; ++index)
        {
            const BatchRecord & batch = sections.batches[level.passOrder[index]];
            PlanBatch(level.textures, batch.material, batch.lightmapPage, s_texturesEnabled, s_lightmapsEnabled);
        }
    }

    // Then the scene models' batches that name a world material.
    u32 modelCount = 0;
    const ModelDraw * const models = ModelDraws(modelCount);

    for (u32 index = 0; index < modelCount; ++index)
    {
        if (models[index].material != kNoModelMaterial && !models[index].passes && !models[index].fading)
        {
            PlanModelBatch(level.textures, models[index].material, s_texturesEnabled);
        }
    }

    // Then the bump phase's index textures (DrawBumps).
    for (u32 index = 0; index < modelCount; ++index)
    {
        if (BumpDraw(models[index]))
        {
            PlanBumpBatch(level.textures, models[index].bumpTexture);
        }
    }

    // Then the layer phase's batches, in their order.
    const u32 layerCount = LayersDrawn(level) ? level.lights->orderCount : 0U;

    if (layerCount != 0)
    {
        std::sort(level.lights->order, level.lights->order + layerCount, [&](u32 a, u32 b)
                  {
                      const u64 keyA = LayerOrderKey(sections.batches[a]);
                      const u64 keyB = LayerOrderKey(sections.batches[b]);
                      return keyA != keyB ? keyA < keyB : a < b;
                  });
    }

    for (u32 index = 0; index < layerCount; ++index)
    {
        const BatchRecord & batch = sections.batches[level.lights->order[index]];
        PlanBatch(level.textures, batch.material, batch.lightmapPage, s_texturesEnabled, s_lightmapsEnabled);
    }

    // Then the projector phases', a light at a time: every area batch in its volume again with the
    // light's image, then its skinned models' (ProjectorModel). The first light always draws; a later
    // one whose batches would take the view's past kProjectorBatchBudget is left out of the plan and
    // the draw alike (the scene gives them best first).
    u32 projectorBatches = 0;
    s_projectorOverBudget = 0;

    for (u32 slot = 0; slot < s_projectorCount; ++slot)
    {
        ProjectorLight & light = s_projectors[slot];
        const u32 projector = ProjectorMaterial(level, light);
        light.overBudget = false;

        if (projector == ~0U)
        {
            continue;
        }

        u32 batches = 0;

        for (u32 index = 0; index < s_passCount; ++index)
        {
            batches += InProjector(sections.batches[level.passOrder[index]], light) ? 1U : 0U;
        }

        for (u32 index = 0; index < modelCount; ++index)
        {
            batches += InProjector(models[index], light) ? 1U : 0U;
        }

        if (projectorBatches != 0 && projectorBatches + batches > kProjectorBatchBudget)
        {
            light.overBudget = true;
            ++s_projectorOverBudget;
            continue;
        }

        projectorBatches += batches;

        // A light with shadows walks its batches three times (WalkTakes): the first plans its image alone.
        const bool shadowed = HasLightShadows(slot);

        for (u32 walk = shadowed ? 0U : kWalkEveryBatch; walk < (shadowed ? kWalkEveryBatch : kWalkEveryBatch + 1U); ++walk)
        {
            const bool textured = walk != 0 && s_texturesEnabled;

            for (u32 index = 0; index < s_passCount; ++index)
            {
                const BatchRecord & batch = sections.batches[level.passOrder[index]];

                if (InProjector(batch, light) && WalkTakes(level.textures, walk, batch.material))
                {
                    PlanProjectorBatch(level.textures, batch.material, projector, textured);
                }
            }

            for (u32 index = 0; index < modelCount; ++index)
            {
                if (InProjector(models[index], light) && WalkTakes(level.textures, walk, models[index].material))
                {
                    PlanProjectorBatch(level.textures, models[index].material, projector, textured);
                }
            }
        }
    }

    for (u32 phase = 0; phase < static_cast<u32>(PassPhase::Count) && s_texturesEnabled; ++phase)
    {
        for (u32 index = 0; index < s_passCount; ++index)
        {
            const u32 material = sections.batches[level.passOrder[index]].material;

            if (!SubviewHides(level, material))
            {
                PlanMaterialPasses(level.textures, material, static_cast<PassPhase>(phase));
            }
        }

        for (u32 draw = 0; draw < drawCount; ++draw)
        {
            const EntityDraw & entry = entities->draws[draw];

            for (u32 index = entry.firstOrder; index < entry.firstOrder + entry.count; ++index)
            {
                PlanMaterialPasses(level.textures, sections.batches[level.passOrder[index]].material, static_cast<PassPhase>(phase));
            }
        }

        // The GUIs draw after the glows, before the translucent phases.
        for (u32 index = 0; level.guis != nullptr && static_cast<PassPhase>(phase) == PassPhase::Glow && index < level.guis->drawCount; ++index)
        {
            const GuiDraw & draw = level.guis->draws[index];

            if (draw.first)
            {
                PlanGuiPass(level.textures, draw.material, draw.pass);
            }
        }

        // Then the models' translucent surfaces' passes of the phase (DrawModelPasses).
        for (u32 index = 0; index < modelCount; ++index)
        {
            const u32 material = models[index].material;

            for (u32 pass = 0; models[index].passes && pass < PassCount(level.textures, material); ++pass)
            {
                if (PassPhaseOf(level.textures, material, pass) == static_cast<PassPhase>(phase) && (!models[index].sprite || pass == models[index].pass))
                {
                    PlanGuiPass(level.textures, material, pass);
                }
            }
        }

        // Then the fading bodies' batches, after the alpha phase's passes (DrawModelPasses).
        for (u32 index = 0; static_cast<PassPhase>(phase) == PassPhase::Alpha && index < modelCount; ++index)
        {
            if (models[index].fading)
            {
                PlanModelBatch(level.textures, models[index].material, true);
            }
        }
    }

    const gs::DrawContext context = renderer::DrawingContext();
    dma::DisplayList & list = dma::List();

    // GS pixels per world unit at depth 1, for the mip LOD: clip x per view x (the length of the
    // matrix's first column, the view rotation being orthonormal) times the window scale.
    const float columnX = viewProjection.m[0][0] * viewProjection.m[0][0] + viewProjection.m[1][0] * viewProjection.m[1][0] +
                          viewProjection.m[2][0] * viewProjection.m[2][0];
    BeginTextures(s_passTextures, list, context, gs::WindowScale().x * math::Sqrtf(columnX), s_texturesEnabled, s_lightmapsEnabled, time,
                  viewArea);

    vu::FrameConstants constants = MakeFrameConstants(viewProjection, context);

    // A subview's guard band is the screen and a tenth (OFFSCREEN_RENDERING.md, OS1): under a mirror's
    // oblique near plane a vertex behind the eye can pass VU1's |w| judgement, and only one inside the
    // band does; the room a mirror shows never lies in the eye's backward cone, so the vertices behind
    // it are flagged and their triangles reach the clipper, which keeps w's sign. Visible x / w ends at
    // the frame's width over 4096 (math::PerspectiveProjection), y / w at its height over it.
    if (s_passScissored)
    {
        constants.clipScale = { 4096.0f / (1.1f * static_cast<float>(gs::Width())), 4096.0f / (1.1f * static_cast<float>(gs::Height())), 1.0f };
    }

    list.SetFrameConstants(constants);
    CopyQwords<sizeof(math::Mat4) / 16>(&s_viewProjection, &viewProjection);
    CopyQwords<vu::kWindowQwordCount>(s_window, &constants.gsScale);
    s_matrixDraw = kViewMatrix;

#if PS2_D3BFG_GPU_SAMPLER
    if (!s_fillEnabled)
    {
        gs::LimitFill(list, true);
    }
#endif // PS2_D3BFG_GPU_SAMPLER

    if (s_passScissored)
    {
        gs::SetScissor(list, &s_passScissor);
    }

    // Under everything the pass draws, in the 2D environment's masked depth.
    if (sky)
    {
        DrawSkyBox(s_passTextures, list, context, viewProjection);
    }

    gs::BeginDepthPass(list, context);
    list.SetProgram(vu::Program::WorldLightmapped);
}

bool PlanArea(const Level & level, u32 area)
{
    PS2_AssertMsg(level.storage != nullptr && area < level.sections.areaCount, "planning an area of no loaded world");

    BeginPlanning(level);
    PlanAreaTextures(level.textures, area);
    PlanPackets(level, area);
    const AreaRecord & record = level.sections.areas[area];
    bool sky = false;

    // The layer batches that end the range draw in the layer phase.
    for (u32 index = record.firstBatch; index < record.firstBatch + record.batchCount - record.layerBatchCount; ++index)
    {
        const BatchRecord & batch = level.sections.batches[index];

        // A textured pass draws a sky batch untextured and unlit, into depth.
        if (!Planned(level, batch))
        {
            sky = true;
            continue;
        }

        // The game's entities draw their records' batches (PlanEntity); a mirror's view leaves out what
        // lies wholly behind its eye (SetPassEyePlane).
        if (EntityBatch(level, index) || !AheadOfEye(batch.boundsMin, batch.boundsMax))
        {
            continue;
        }

        PS2_AssertMsg(s_passCount < s_entityOrder, "an area planned twice in one pass");
        level.passOrder[s_passCount++] = index;
    }

    // The area's layer batches whose layer is lit.
    if (LayersDrawn(level))
    {
        GameLights & lights = *level.lights;

        for (u32 index = record.firstBatch + record.batchCount - record.layerBatchCount; index < record.firstBatch + record.batchCount; ++index)
        {
            const BatchRecord & batch = level.sections.batches[index];

            if (lights.levels[batch.flags >> kLayerShift] != 0 && AheadOfEye(batch.boundsMin, batch.boundsMax))
            {
                lights.order[lights.orderCount++] = index;
            }
        }
    }

    return sky;
}

void PlanEntity(const Level & level, u32 record, const math::Mat4 * transform)
{
    PS2_AssertMsg(level.entities != nullptr && record < level.sections.entityCount &&
                      (level.sections.entities[record].flags & kEntityDrawn) != 0,
                  "planning an entity that is no drawn record of the game's");

    BeginPlanning(level);
    GameEntities & entities = *level.entities;

    // A mirror's view leaves a moved entity out: its batches' boxes are at rest (SetPassEyePlane).
    if (transform != nullptr && s_passEyeCulled)
    {
        return;
    }

    for (u32 draw = 0; draw < entities.drawCount; ++draw)
    {
        if (entities.draws[draw].record == record)
        {
            return;
        }
    }

    PS2_AssertMsg(entities.drawCount < entities.drawnCount, "more entity draws than drawn records");
    const Sections & sections = level.sections;
    const EntityRecord & entity = sections.entities[record];
    PlanPackets(level, entity.area);

    u32 first = 0;
    u32 end = 0;
    RecordBatches(sections, entity, first, end);
    u32 count = 0;

    for (u32 index = first; index < end; ++index)
    {
        count += Planned(level, sections.batches[index]) && AheadOfEye(sections.batches[index].boundsMin, sections.batches[index].boundsMax) ? 1U : 0U;
    }

    // At rest it draws with the areas' batches, in their texture order and without a matrix of its
    // own; moved, its batches fill the order from the end down.
    EntityDraw & draw = entities.draws[entities.drawCount++];
    draw.record = record;
    draw.moved = transform != nullptr;
    draw.count = 0;
    draw.firstOrder = 0;

    if (transform == nullptr)
    {
        for (u32 index = first; index < end; ++index)
        {
            if (Planned(level, sections.batches[index]) && AheadOfEye(sections.batches[index].boundsMin, sections.batches[index].boundsMax))
            {
                PS2_AssertMsg(s_passCount < s_entityOrder, "an entity's batches planned twice in one pass");
                level.passOrder[s_passCount++] = index;
            }
        }

        return;
    }

    PS2_AssertMsg(s_passCount + count <= s_entityOrder, "an entity's batches planned twice in one pass");
    CopyQwords<sizeof(math::Mat4) / 16>(&draw.transform, transform);
    s_entityOrder -= count;
    draw.firstOrder = s_entityOrder;
    draw.count = count;
    u32 order = s_entityOrder;

    for (u32 index = first; index < end; ++index)
    {
        if (Planned(level, sections.batches[index]))
        {
            level.passOrder[order++] = index;
        }
    }
}

const EntityDraw * LastPassEntities(const Level & level, u32 & count)
{
    count = level.entities != nullptr ? level.entities->drawCount : 0U;
    return level.entities != nullptr ? level.entities->draws : nullptr;
}

void DrawAreaSky(const Level & level, u32 area)
{
    PS2_AssertMsg(level.storage != nullptr && area < level.sections.areaCount, "drawing an area of no loaded world");

    if (!s_texturesEnabled)
    {
        return;
    }

    dma::DisplayList & list = dma::List();
    const Sections & sections = level.sections;
    const AreaRecord & record = sections.areas[area];

    for (u32 index = record.firstBatch; index < record.firstBatch + record.batchCount - record.layerBatchCount; ++index)
    {
        const BatchRecord & batch = sections.batches[index];

        // Depth alone, and never a lightmap pass over the sky behind; nothing for an area refused.
        const u8 * const packet = BatchPacket(level.packets, batch);

        if (packet != nullptr && (IsSky(s_passTextures, batch.material) || (s_passMirror && IsMirrorMaterial(level, batch.material))) &&
            AheadOfEye(batch.boundsMin, batch.boundsMax))
        {
            list.DrawBatch(packet, batch.packetQwords, SkyDepthState(), kBatchStateBlockQwords,
                           PageState(nullptr, list, kNoLightmap), kPageStateBlockQwords);
            CountBatch(batch, false, false);
        }
    }
}

void EndPass()
{
    dma::DisplayList & list = dma::List();
    const Level & level = *s_passLevel;
    const Sections & sections = level.sections;

    // Every planned batch after its texture state (uploading textures as they become needed), in the
    // plan's order. A batch whose page state is the unlit one draws no lightmap pass.
    const void * const unlit = PageState(nullptr, list, kNoLightmap);
    const GameEntities * const entities = level.entities;
    const u32 drawCount = entities != nullptr ? entities->drawCount : 0U;

    // The areas' batches (kViewMatrix), then each moved entity's with its transform.
    for (u32 draw = kViewMatrix, next = 0; next <= drawCount; draw = next++)
    {
        const bool area = draw == kViewMatrix;
        const u32 first = area ? 0U : entities->draws[draw].firstOrder;
        const u32 end = area ? s_passCount : first + entities->draws[draw].count;

        for (u32 index = first; index < end; ++index)
        {
            const BatchRecord & batch = sections.batches[level.passOrder[index]];
            AdvanceBatch(s_passTextures);
            const void * state = BatchState(s_passTextures, list, batch.material);

            if (state == nullptr)
            {
                continue;
            }

            UseMatrix(list, level, draw);
            const void * page = PageState(s_passTextures, list, batch.lightmapPage);
            list.DrawBatch(BatchPacket(level.packets, batch), batch.packetQwords, state, kBatchStateBlockQwords, page, kPageStateBlockQwords);
            CountBatch(batch, page != unlit, false);
        }
    }

    // Then the scene's models, and the bumped ones again relit.
    DrawModels(list, level, unlit);
    DrawBumps(list, level, renderer::DrawingContext());

    // Then the switchable lights' layers. A layer batch lit through a page draws twice: its lightmap
    // pass writes the page's intensity, through the layer's ramp at its level (uploaded over the page's
    // CLUT, which only layers read), into the frame's alpha (the base pass writes nothing), then its
    // diffuse times the layer's chroma adds weighted by that alpha. One lit per vertex adds its colours
    // at the layer's level.
    const gs::DrawContext context = renderer::DrawingContext();
    const u32 layerCount = LayersDrawn(level) ? level.lights->orderCount : 0U;

    if (layerCount != 0)
    {
        const GameLights & lights = *level.lights;
        UseMatrix(list, level, kViewMatrix);
        gs::BeginLayerPhase(list, context);
        u32 clutBlock = ~0U;
        u32 clutGeneration = 0;
        u32 clutLevel = ~0U;
        u32 fixLevel = ~0U;

        for (u32 index = 0; index < layerCount; ++index)
        {
            const BatchRecord & batch = sections.batches[lights.order[index]];
            const u32 levelSteps = lights.levels[batch.flags >> kLayerShift];
            AdvanceBatch(s_passTextures);
            const void * state = BatchState(s_passTextures, list, batch.material);

            if (state == nullptr)
            {
                continue;
            }

            const u8 * const packet = BatchPacket(level.packets, batch);

            if (batch.lightmapPage == kNoLightmap)
            {
                if (levelSteps != fixLevel)
                {
                    gs::SetLayerFix(list, context, levelSteps * 128U / kLayerSteps);
                    fixLevel = levelSteps;
                }

                list.DrawBatch(packet, batch.packetQwords, state, kBatchStateBlockQwords, unlit, kPageStateBlockQwords, BlendedTags(state),
                               kTagBlockQwords);
                CountBatch(batch, false, true);
                continue;
            }

            const void * page = PageState(s_passTextures, list, batch.lightmapPage);
            u32 block = 0;
            u32 generation = 0;

            if (page == unlit || !PageClut(s_passTextures, batch.lightmapPage, block, generation))
            {
                continue;
            }

            // The ramp goes over the page's CLUT when the page, its upload or the level changed.
            if (block != clutBlock || generation != clutGeneration || levelSteps != clutLevel)
            {
                list.UploadImage(lights.cluts + levelSteps * kLayerClutQwords, kLayerClutQwords, block);
                clutBlock = block;
                clutGeneration = generation;
                clutLevel = levelSteps;
            }

            list.DrawBatch(packet, batch.packetQwords, SkyDepthState(), kBatchStateBlockQwords, page, kPageStateBlockQwords);
            list.DrawBatch(packet, batch.packetQwords, state, kBatchStateBlockQwords, unlit, kPageStateBlockQwords, BlendedTags(state),
                           kTagBlockQwords);
            CountBatch(batch, true, true);
        }

        gs::EndLayerPhase(list, context);
    }

    // Then the projected lights (RENDERING_ARCHITECTURE.md 8.4 and 8.5), each as a layer: each area batch
    // in its volume writes the light's image times its falloff into the frame's alpha, then its diffuse
    // times the light's colour adds weighted by it. A phase a light.
    s_projectorDrawn = 0;
    s_projectorCulled = 0;
    s_projectorModels = 0;
    s_projectorModelsCulled = 0;
    s_projectorLights = 0;
    s_projectorFirst = nullptr;

    for (u32 slot = 0; slot < s_projectorCount; ++slot)
    {
        ProjectorLight & projected = s_projectors[slot];
        const u32 projector = ProjectorMaterial(level, projected);

        if (projector == ~0U || projected.overBudget)
        {
            continue;
        }

        ++s_projectorLights;
#if PS2_D3BFG_FRAME_LOG
        ++s_drawStats.projectorLights;
#endif
        s_projectorFirst = s_projectorFirst != nullptr ? s_projectorFirst : projected.name;
        gs::BeginLayerPhase(list, context);

        // Only this context's block: the chain in flight may read the other's.
        qword_t * const color = s_projectorColor[slot][context == gs::DrawContext::Ctx1 ? 1 : 0];
        WriteColorBlock(color, projected.words);
        SyncDCache(color, color + 4);

        // A light with shadows (SH2b) walks its batches three times, as planned (WalkTakes): the image into the
        // frame's alpha, then (after the shadows clear it) the diffuse, then the alpha-tested batches; any other
        // light draws both a batch at a time.
        const bool shadowed = HasLightShadows(slot);
        const u32 lastWalk = shadowed ? 2U : kWalkEveryBatch;

        for (u32 walk = shadowed ? 0U : kWalkEveryBatch; walk <= lastWalk; ++walk)
        {
            const bool image = walk != 1;
            const bool diffuse = walk != 0;
            UseMatrix(list, level, kViewMatrix);
            list.SetProjector(projected.projector);

            for (u32 index = 0; index < s_passCount; ++index)
            {
                const BatchRecord & batch = sections.batches[level.passOrder[index]];

                // Planned alike: a batch outside the light takes no step of the plan.
                if (!InProjector(batch, projected))
                {
                    s_projectorCulled += walk == lastWalk ? 1U : 0U;
                    continue;
                }

                if (!WalkTakes(s_passTextures, walk, batch.material))
                {
                    continue;
                }

                AdvanceBatch(s_passTextures);

                if (IsSky(s_passTextures, batch.material))
                {
                    continue;
                }

                // The image walk plans no diffuse: it asks for none, and draws only batches with a base pass (a
                // translucent surface's image would land over the surface behind it).
                if (!diffuse && s_texturesEnabled && s_passTextures != nullptr && !HasBasePass(s_passTextures, batch.material))
                {
                    continue;
                }

                const void * const state = diffuse ? BatchState(s_passTextures, list, batch.material) : nullptr;
                const void * const light = state != nullptr || !diffuse ? ProjectorState(s_passTextures, list, projector) : nullptr;
                const u8 * const packet = BatchPacket(level.packets, batch);

                if (light == nullptr || packet == nullptr)
                {
                    continue;
                }

                if (image)
                {
                    list.DrawBatch(packet, batch.packetQwords, SkyDepthState(), kBatchStateBlockQwords, light, kPageStateBlockQwords);
                }

                if (!diffuse)
                {
                    continue;
                }

                list.DrawBatch(packet, batch.packetQwords, state, kBatchStateBlockQwords, color, kPageStateBlockQwords, BlendedTags(state),
                               kTagBlockQwords);
                CountBatch(batch, false, true);
                ++s_projectorDrawn;
#if PS2_D3BFG_FRAME_LOG
                ++s_drawStats.projectorBatches;
#endif
            }

            // Then the skinned models, as model_skin's projector mode draws them: under each entity's
            // matrix, with the light's rows times the entity's transform.
            u32 modelCount = 0;
            const ModelDraw * const models = ModelDraws(modelCount);
            bool program = false;
            u32 transform = ~0U;

            for (u32 index = 0; index < modelCount; ++index)
            {
                const ModelDraw & draw = models[index];

                if (!InProjector(draw, projected))
                {
                    s_projectorModelsCulled += walk == lastWalk && ProjectorModel(draw) ? 1U : 0U;
                    continue;
                }

                if (!WalkTakes(s_passTextures, walk, draw.material))
                {
                    continue;
                }

                AdvanceBatch(s_passTextures);

                if (!diffuse && s_texturesEnabled && s_passTextures != nullptr && !HasBasePass(s_passTextures, draw.material))
                {
                    continue;
                }

                const void * const state = diffuse ? BatchState(s_passTextures, list, draw.material) : nullptr;
                const void * const light = state != nullptr || !diffuse ? ProjectorState(s_passTextures, list, projector) : nullptr;

                if (light == nullptr)
                {
                    continue;
                }

                if (!program)
                {
                    list.SetProgram(vu::Program::ModelSkin);
                    program = true;
                }

                UseMatrix(list, level, kModelMatrix + draw.transform);

                if (image && draw.transform != transform)
                {
                    transform = draw.transform;
                    alignas(16) math::Mat4 rows;
                    CopyQwords<4>(&rows, &projected.projector.rows);
                    alignas(16) const math::Mat4 entityRows = ModelTransform(draw.transform) * rows;
                    alignas(16) vu::Projector entity = projected.projector;
                    CopyQwords<4>(&entity.rows, &entityRows);
                    list.SetProjector(entity);
                }

                const u32 paletteQwords = vu::kSkinPaletteJointQwords * draw.paletteCount;

                for (u32 pass = image ? 0U : 1U; pass < (diffuse ? 2U : 1U); ++pass)
                {
                    qword_t * palette =
                        pass == 0 ? list.DrawSkinnedBatch(draw.packet, draw.qwords, SkyDepthState(), kBatchStateBlockQwords, light, kPageStateBlockQwords, nullptr,
                                                          draw.colorAddress, draw.vertexCount, draw.paletteAddress, paletteQwords, nullptr, ProjectorTags(),
                                                          kTagBlockQwords)
                                  : list.DrawSkinnedBatch(draw.packet, draw.qwords, state, kBatchStateBlockQwords, color, kPageStateBlockQwords, nullptr,
                                                          draw.colorAddress, draw.vertexCount, draw.paletteAddress, paletteQwords, nullptr, BlendedTags(state),
                                                          kTagBlockQwords);

                    for (u32 jointSlot = 0; jointSlot < draw.paletteCount; ++jointSlot)
                    {
                        CopyQwords<vu::kSkinPaletteJointQwords>(palette, draw.joints + 12U * draw.palette[jointSlot]);
                        palette += vu::kSkinPaletteJointQwords;
                    }
                }

                if (diffuse)
                {
                    ++s_projectorModels;
#if PS2_D3BFG_FRAME_LOG
                    ++s_drawStats.projectorBatches;
#endif
                }
            }

            // After the image walk: each shadowed character's batches again under its flattening transform,
            // writing alpha 0 (its colour block's) where they land on the floor, depth tested and nudged.
            if (walk == 0)
            {
                const LightShadows & shadows = ModelLightShadows();
                gs::BeginLightShadow(list, context);

                if (!program)
                {
                    list.SetProgram(vu::Program::ModelSkin);
                    program = true;
                }

                for (u32 shadow = 0; shadow < shadows.count; ++shadow)
                {
                    const LightShadow & entry = shadows.shadows[shadow];

                    if (entry.slot != slot)
                    {
                        continue;
                    }

                    UseMatrix(list, level, kModelMatrix + entry.shadow);

                    for (u32 index = 0; index < modelCount; ++index)
                    {
                        const ModelDraw & draw = models[index];

                        if (draw.transform != entry.source || !ProjectorModel(draw))
                        {
                            continue;
                        }

                        const u32 paletteQwords = vu::kSkinPaletteJointQwords * draw.paletteCount;
                        qword_t * palette = list.DrawSkinnedBatch(draw.packet, draw.qwords, ShadowState(), kBatchStateBlockQwords,
                                                                  ModelColorBlock(entry.shadow), kPageStateBlockQwords, nullptr, draw.colorAddress,
                                                                  draw.vertexCount, draw.paletteAddress, paletteQwords, nullptr);

                        for (u32 jointSlot = 0; jointSlot < draw.paletteCount; ++jointSlot)
                        {
                            CopyQwords<vu::kSkinPaletteJointQwords>(palette, draw.joints + 12U * draw.palette[jointSlot]);
                            palette += vu::kSkinPaletteJointQwords;
                        }

#if PS2_D3BFG_FRAME_LOG
                        ++s_drawStats.batches;
                        s_drawStats.packetQwords += draw.qwords;
#endif // PS2_D3BFG_FRAME_LOG
                    }
                }

                gs::EndLightShadow(list, context);
            }

            if (program)
            {
                list.SetProgram(vu::Program::WorldLightmapped);
            }
        }

        gs::EndLayerPhase(list, context);
    }

    // Then the planar shadows (CHARACTER_SHADOWS.md, SH2): each shadowed character's opaque skinned
    // batches again under its flattening transform, writing the frame's alpha alone (the colour block's
    // 0x80 sets its top bit) where they land on the floor, depth tested and nudged toward the eye; then
    // the frame darkens once where any did. Textured passes only; no texture is planned for them.
    const PlanarShadows & planar = ModelPlanarShadows();

    if (planar.count != 0 && s_texturesEnabled)
    {
        u32 modelCount = 0;
        const ModelDraw * const models = ModelDraws(modelCount);
        gs::BeginShadowMask(list, context, planar.rect);
        list.SetProgram(vu::Program::ModelSkin);

        for (u32 shadow = 0; shadow < planar.count; ++shadow)
        {
            const PlanarShadow & entry = planar.shadows[shadow];
            UseMatrix(list, level, kModelMatrix + entry.shadow);

            for (u32 index = 0; index < modelCount; ++index)
            {
                const ModelDraw & draw = models[index];

                if (draw.transform != entry.source || !ProjectorModel(draw))
                {
                    continue;
                }

                const u32 paletteQwords = vu::kSkinPaletteJointQwords * draw.paletteCount;
                qword_t * palette = list.DrawSkinnedBatch(draw.packet, draw.qwords, ShadowState(), kBatchStateBlockQwords, ModelColorBlock(entry.shadow),
                                                          kPageStateBlockQwords, nullptr, draw.colorAddress, draw.vertexCount, draw.paletteAddress,
                                                          paletteQwords, nullptr);

                for (u32 slot = 0; slot < draw.paletteCount; ++slot)
                {
                    CopyQwords<vu::kSkinPaletteJointQwords>(palette, draw.joints + 12U * draw.palette[slot]);
                    palette += vu::kSkinPaletteJointQwords;
                }

#if PS2_D3BFG_FRAME_LOG
                ++s_drawStats.batches;
                s_drawStats.packetQwords += draw.qwords;
#endif // PS2_D3BFG_FRAME_LOG
            }
        }

        list.SetProgram(vu::Program::WorldLightmapped);
        UseMatrix(list, level, kViewMatrix);
        gs::EndShadowMask(list, context, planar.rect, kPlanarShadowDarkness);
    }

    // Then the material passes, once every diffuse texture drew: each batch again with the pass's
    // texture, its colour (or its vertex colours) and blending tags, phase by phase. Depth GEQUAL makes
    // the order within a phase safe: a pass lands only where its own surface is the nearest. The
    // blend changes before a phase's first pass, and from the translucent phases on depth is no
    // longer written (the opaque passes' phase keeps BeginDepthPass's additive blend).

    for (u32 phase = 0; phase < static_cast<u32>(PassPhase::Count); ++phase)
    {
        const PassPhase current = static_cast<PassPhase>(phase);
        bool blending = current == PassPhase::Glow;

        for (u32 draw = kViewMatrix, next = 0; next <= drawCount; draw = next++)
        {
            const bool area = draw == kViewMatrix;
            const u32 first = area ? 0U : entities->draws[draw].firstOrder;
            const u32 end = area ? s_passCount : first + entities->draws[draw].count;

            for (u32 index = first; index < end; ++index)
            {
                const BatchRecord & batch = sections.batches[level.passOrder[index]];
                const u32 passes = area && SubviewHides(level, batch.material) ? 0U : PassCount(s_passTextures, batch.material);

                for (u32 pass = 0; pass < passes; ++pass)
                {
                    if (PassPhaseOf(s_passTextures, batch.material, pass) != current || !AreaPass(s_passTextures, batch.material, pass))
                    {
                        continue;
                    }

                    const void * state = nullptr;
                    const void * color = nullptr;
                    AdvanceBatch(s_passTextures);

                    if (!PassBlocks(s_passTextures, list, batch.material, pass, state, color))
                    {
                        continue;
                    }

                    if (!blending)
                    {
                        gs::SetPassBlend(list, context, PhaseBlend(current), false);
                        blending = true;
                    }

                    // A translucent material's surface is its own triangles over another surface: nudged toward the eye.
                    const bool translucent = !HasBasePass(s_passTextures, batch.material);
                    UseMatrix(list, level, !translucent ? draw : area ? kViewMatrixBiased : (draw | kBiasedDraw));
                    list.DrawBatch(BatchPacket(level.packets, batch), batch.packetQwords, state, kBatchStateBlockQwords, color, kPageStateBlockQwords);
                    CountBatch(batch, false, true);
                }
            }
        }

        if (current == PassPhase::Glow && s_texturesEnabled)
        {
            DrawGuis(list, level, context, unlit);
        }

        if (s_texturesEnabled)
        {
            DrawModelPasses(list, level, context, current, blending, unlit);
        }
    }

    list.EndBatches();
    gs::EndDepthPass(list, context);

    if (s_passScissored)
    {
        gs::SetScissor(list, nullptr);
        s_passScissored = false;
    }

    s_passMirror = false;
    s_passEyeCulled = false;

#if PS2_D3BFG_GPU_SAMPLER
    if (!s_fillEnabled)
    {
        gs::LimitFill(list, false);
    }
#endif // PS2_D3BFG_GPU_SAMPLER

    EndTextures(s_passTextures);
    s_lastStats = GetTextureStats(s_passTextures);
}

u32 LastBumpCluts()
{
    return s_bumpClutsFrame != ~0U && renderer::FrameCount() - s_bumpClutsFrame <= 1U ? s_bumpClutsKept : 0U;
}

const DrawStats & GetDrawStats()
{
    return s_drawStats;
}

bool PassIsSubview()
{
    return s_passScissored;
}

bool PassAheadOfEye(const float (&boundsMin)[3], const float (&boundsMax)[3])
{
    return AheadOfEye(boundsMin, boundsMax);
}

void SetPassEyePlane(const float * plane)
{
    s_passEyeCulled = plane != nullptr;

    for (u32 index = 0; index < 4; ++index)
    {
        s_passEyePlane[index] = plane != nullptr ? plane[index] : 0.0f;
    }
}

void SetPassMirror(bool reflected)
{
    s_passMirror = reflected;
}

void SetPassScissor(const gs::PixelRect * rect)
{
    s_passScissored = rect != nullptr;
    s_passScissor = rect != nullptr ? *rect : gs::PixelRect{};
}

bool LastProjector(u32 & drawn, u32 & culled, u32 & models, u32 & modelsCulled, u32 & lights, u32 & overBudget, const char *& material)
{
    overBudget = s_projectorOverBudget;
    drawn = s_projectorDrawn;
    culled = s_projectorCulled;
    models = s_projectorModels;
    modelsCulled = s_projectorModelsCulled;
    lights = s_projectorLights;
    material = s_projectorFirst;
    return s_projectorLights != 0;
}

bool IsProjectorMaterial(const Level & level, const char * material)
{
    if (level.textures == nullptr || material == nullptr)
    {
        return false;
    }

    if (s_projectorsLevel != &level)
    {
        s_projectorsLevel = &level;
        s_projectorMaterialCount = 0;

        for (u32 index = 0; index < level.sections.materialCount && s_projectorMaterialCount < kMaxProjectorMaterials; ++index)
        {
            if (ProjectorTexture(level.textures, index) != ~0U)
            {
                s_projectorMaterials[s_projectorMaterialCount++] = index;
            }
        }
    }

    for (u32 entry = 0; entry < s_projectorMaterialCount; ++entry)
    {
        if (strcmp(level.sections.strings + level.sections.materials[s_projectorMaterials[entry]].nameOffset, material) == 0)
        {
            return true;
        }
    }

    return false;
}

void SetProjector(u32 slot, const vu::Projector * projector, const u8 (&color)[4], const char * material)
{
    PS2_AssertMsg(slot < kMaxProjectors, "projector slot out of range");

    if (projector == nullptr || material == nullptr)
    {
        s_projectorCount = slot;
        return;
    }

    ProjectorLight & light = s_projectors[slot];
    s_projectorCount = slot + 1U;
    CopyQwords<vu::kProjectorQwords>(&light.projector, projector);

    // The rows' columns are the planes S, T, Q and F (a position times the rows); the lit volume is
    // S and T between 0 and Q, and F between 0 and the falloff's end.
    alignas(16) math::Mat4 rows;
    CopyQwords<4>(&rows, &light.projector.rows);

    for (u32 axis = 0; axis < 4; ++axis)
    {
        const float s = rows.m[axis][0];
        const float t = rows.m[axis][1];
        const float q = rows.m[axis][2];
        const float f = rows.m[axis][3];
        const float end = axis == 3 ? light.projector.falloffEnd : 0.0f;
        light.planes[0][axis] = s;
        light.planes[1][axis] = q - s;
        light.planes[2][axis] = t;
        light.planes[3][axis] = q - t;
        light.planes[4][axis] = f;
        light.planes[5][axis] = end - f;
    }

    if (material != light.name)
    {
        light.name = material;
        light.level = nullptr;
    }

    for (u32 channel = 0; channel < 4; ++channel)
    {
        light.words[channel] = color[channel];
    }
}

void SetProjectorOrigin(u32 slot, const float (&origin)[3])
{
    PS2_AssertMsg(slot < kMaxProjectors, "projector slot out of range");

    for (u32 axis = 0; axis < 3; ++axis)
    {
        s_projectors[slot].origin[axis] = origin[axis];
    }
}

bool ProjectorReaches(u32 slot, const float (&min)[3], const float (&max)[3], float (&origin)[3])
{
    if (slot >= s_projectorCount || !InProjector(min, max, s_projectors[slot]))
    {
        return false;
    }

    for (u32 axis = 0; axis < 3; ++axis)
    {
        origin[axis] = s_projectors[slot].origin[axis];
    }

    return true;
}

void Draw(const Level & level, const math::Mat4 & viewProjection, float time)
{
    PS2_AssertMsg(level.storage != nullptr, "drawing an unloaded world");

    bool sky = false;

    for (u32 area = 0; area < level.sections.areaCount; ++area)
    {
        sky = PlanArea(level, area) || sky;
    }

    BeginPass(level, viewProjection, time, sky, -1);

    for (u32 area = 0; area < level.sections.areaCount && sky; ++area)
    {
        DrawAreaSky(level, area);
    }

    EndPass();
}

} // namespace ps2::renderer::world
