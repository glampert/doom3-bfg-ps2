// ================================================================================================
// File: world_textures.h
// Brief: A cooked world's textures (the map's D3TX): streamed into EE memory a texture at a time by
// the background loader (the areas a pass draws first, then the view's portal neighbours), residency
// in one VRAM arena with LRU eviction and in-chain uploads, and each batch's state, the VIF blocks the display list unpacks into the
// batch's input half for the world program to kick: the material's texture registers and drawing
// tags, and the lightmap page's TEX0 for the other context, or for a material pass the pass's
// texture with blending tags and its colour.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"
#include "ps2/math/vec_mat.h"
#include "ps2/renderer/dma_list.h"
#include "ps2/renderer/gs.h"
#include "ps2/renderer/world_format.h"

namespace ps2::renderer::world
{

// One VIFcode qword (STCYCL 1,1; UNPACK V4-32 9 at XTOP + vu::kBatchStateOffset) and the 9 qwords it
// writes: the A+D packet (TEX0, TEX1, MIPTBP1, MIPTBP2, CLAMP, TEST) and the strip and list tags.
static constexpr u32 kBatchStateBlockQwords = 10;

// One VIFcode qword (STCYCL 1,1; UNPACK V4-32 2 at XTOP + vu::kBatchLightmapOffset) and the 2 qwords
// it writes: an A+D GIF tag and the page's TEX0 for the other context, whose word 3 is 1 when the
// batch draws a lightmap pass and 0 when it does not; or for a material pass its colour, which every
// vertex takes, and a second qword whose word 3 is negative.
static constexpr u32 kPageStateBlockQwords = 3;

// One VIFcode qword (STCYCL 1,1; UNPACK V4-32 2 over the material state's strip and list tags) and
// the 2 blending tags a layer's diffuse draw takes (BlendedTags).
static constexpr u32 kTagBlockQwords = 3;

struct Textures;

// Opens the D3TX at 'path' (an OS path the loader thread reads; 'name' is logged), reads and
// validates its header and tables against the world's material names, and keeps the descriptor for
// streaming the textures; null (logged) on refusal. Each texture is validated as it arrives.
PS2_COLD_FUNC Textures * OpenTextures(const char * path, const char * name, const Sections & sections);

// Closes the package once its reads are cancelled. No chain may still read the textures' blocks or
// streams.
PS2_COLD_FUNC void FreeTextures(Textures * textures);

// Plans the next pass (optional, before BeginTextures): BeginPlan, then for every area the pass will
// draw, in its order, PlanAreaTextures and PlanBatch for each of its batches, with the pass's
// textured and lightmapped switches. The area's textures are read first, and the pass never evicts
// a planned texture from VRAM: BeginTextures makes them resident first.
void BeginPlan(Textures * textures);
void PlanAreaTextures(Textures * textures, u32 area);
void PlanBatch(Textures * textures, u32 material, u32 page, bool textured, bool lightmapped);

// A scene model's batch of 'material' (world_models.cpp): planned as a batch without a lightmap page,
// its texture read with the drawn areas' though no area names it (as a GUI pass's).
void PlanModelBatch(Textures * textures, u32 material, bool textured);

// The phases a world pass draws its material passes in, after its batches. First an opaque
// material's additive passes over its base pass, depth still written. Then a translucent material's
// stages over the frame, depth no longer written: its lit diffuse (added, as id lights translucent
// surfaces before its other stages), then its multiply and darken stages (decals, wounds; a coloured one's
// a phase a channel, the frame's other channels masked), add stages and alpha blends.
enum class PassPhase : u8
{
    Glow,
    Lit,
    Multiply,
    MultiplyRed,
    MultiplyGreen,
    MultiplyBlue,
    Darken,
    DarkenRed,
    DarkenGreen,
    DarkenBlue,
    Add,
    Alpha,
    Count
};

// The blend a phase's passes draw with (gs::SetPassBlend).
gs::PassBlend PhaseBlend(PassPhase phase);

// Plans the material passes in 'phase' of a batch of 'material' (a textured pass, after every
// PlanBatch, phase by phase), in the order they draw: one AdvanceBatch each, before its PassBlocks.
void PlanMaterialPasses(Textures * textures, u32 material, PassPhase phase);

// The order a pass draws its batches in: by diffuse texture, then lightmap page (null textures: by
// page alone).
u32 BatchOrderKey(const Textures * textures, u32 material, u32 page);

// Starts a world pass in 'context': the states are written for its registers and LOD, where
// 'focal' is GS pixels per world unit at depth 1, and the material passes time drives are evaluated
// at 'time' (seconds). 'textures' may be null (every batch untextured and unlit); 'textured' and
// 'lightmapped' switch the diffuse textures (with the material passes) and the lightmap pass.
//
// Streaming: reads that landed are validated and kept; the planned areas' textures are requested
// first, then those of the portal neighbours of 'viewArea' (the area the eye is in, -1 for none),
// in the background. A texture whose read has not landed draws as one the arena cannot hold. After
// a jump (the package's first pass, a view area that is not the last one or its neighbour, or a
// switch turned on) the pass waits for its planned areas' textures instead. Copies beyond a budget
// leave, least recently wanted first, once no chain reads them.
//
// A planned pass's textures are then made resident, in the list: when a view brings in new ones,
// the textures it does not need leave, and if the rest cannot be placed around the ones staying,
// the arena empties and takes the planned set in draw order (a repack).
void BeginTextures(Textures * textures, dma::DisplayList & list, gs::DrawContext context, float focal, bool textured, bool lightmapped,
                   float time, int viewArea);

// Steps to the next planned batch, before its BatchState (or a planned material pass, before its
// PassBlocks): once per PlanBatch entry, then per PlanMaterialPasses entry, in the same order. Its
// textures are pinned, and what lies ahead in the plan decides what a mid-pass eviction gives up.
void AdvanceBatch(Textures * textures);

// Ends the pass BeginTextures began: the arena may give pages back to the UI's textures again.
void EndTextures(Textures * textures);

// The state for a batch of 'material': the material's texture made resident first (an upload in
// the list, evicting the least recently used textures this frame has not drawn), or untextured
// when it has none or the arena cannot hold it; null when the textured pass does not draw it (a
// translucent material, which only its passes draw, or a sky, which SkyDepthState draws). When no other
// texture can go, the one the pass's plan needs again furthest ahead gives way, drawn or not: the
// chain uploads in order, so its earlier batches drew before its blocks change, and a texture that
// moved within the pass takes a moved state block.
const void * BatchState(Textures * textures, dma::DisplayList & list, u32 material);

// Whether a textured pass draws 'material' as a sky: its surfaces write depth alone, before the
// rest of the pass, and the sky box (DrawSkyBox, drawn under the whole pass) shows through them.
// An untextured pass draws a sky as any untextured surface (BatchState).
bool IsSky(const Textures * textures, u32 material);

// The state of a sky batch in the pass's context: untextured, every pixel failing an alpha test
// that keeps depth (AFAIL ZB_ONLY), so it writes depth GEQUAL and no colour.
const void * SkyDepthState();

// The planar shadows' state in the pass's context (CHARACTER_SHADOWS.md, SH2): untextured, depth tested
// GEQUAL, no alpha test.
const void * ShadowState();

// The drawing tags with blending for a batch drawn with 'state' (a BatchState block): textured
// unless 'state' is the untextured one. A layer's diffuse draw sends them after its material state.
const void * BlendedTags(const void * state);

// The drawing tags (kTagBlockQwords) that have model_skin's projector mode draw its base pass's code
// in the other context, as the lightmap pass does (into the frame's alpha alone in the layers' phase).
const void * ProjectorTags();

// A resident lightmap page's CLUT (after its PageState): its GS block and the generation of its
// upload, which a re-upload changes. A layer page's CLUT is the layer's ramp at its level, uploaded
// over the page's own before the layer draws (world.cpp).
bool PageClut(const Textures * textures, u32 page, u32 & block, u32 & generation);

// The page state for a batch of lightmap 'page' (kNoLightmap for none): the page made resident
// first, or the state without a lightmap pass when it cannot be.
const void * PageState(Textures * textures, dma::DisplayList & list, u32 page);

// A projected light's image: the texture of light material 'material' (D3TX kPackFlagProjector), or
// ~0U when it is none.
u32 ProjectorTexture(const Textures * textures, u32 material);

// Plans a batch of 'material' drawn twice for light material 'projector' (the projector phase): its
// diffuse when 'textured' and the light's image, one AdvanceBatch each. The image is read with the
// drawn areas'.
void PlanProjectorBatch(Textures * textures, u32 material, u32 projector, bool textured);

// The page state that has world_lm draw a batch for the projector (word 3 of its register qword 2):
// the light's image, made resident first, with TFX MODULATE in the other context; null when it
// cannot be (not loaded yet, textures and lightmaps both off).
const void * ProjectorState(Textures * textures, dma::DisplayList & list, u32 projector);

// Bumped surfaces (docs/plans/BUMP_MAPPING.md, BM2): the first of the index textures of D3SK surface
// 'surface' (its md5 mesh index) of the mesh whose lowercase name hashes to 'meshHash', and their count
// ('layers'); ~0U when the package bumps none.
u32 BumpTextures(const Textures * textures, u32 meshHash, u32 surface, u32 & layers);

// Plans a bump pass's batch drawing index texture 'texture' (one AdvanceBatch, before its BumpState),
// after the models' batches. The texture is read with the drawn areas'.
void PlanBumpBatch(Textures * textures, u32 texture);

// The state of a bumped batch's relit draw: index texture 'texture' made resident first, at the LOD of
// 'material' (the diffuse it shares UVs and size with), TCC RGBA and MODULATE, its own CLUT (CLD 1), the
// tags blending. Null when it cannot be drawn (not loaded, the arena cannot hold it, textures off).
const void * BumpState(Textures * textures, dma::DisplayList & list, u32 texture, u32 material);

// A resident index texture's CLUT block (after its BumpState), which each batch's relit CLUT is
// uploaded over before it draws.
bool BumpClut(const Textures * textures, u32 texture, u32 & block);

// Writes a colour block (kPageStateBlockQwords, in PageState's place) whose colour every vertex of its
// batch takes: a skinned model batch's ambient light (model_skin.vusl). The caller writes it back from
// the data cache before the DMA reads it.
void WriteColorBlock(qword_t * block, const u32 (&color)[4]);

// The passes a batch of 'material' draws after the batches: 0 untextured.
u32 PassCount(const Textures * textures, u32 material);

// The phase pass 'pass' of 'material' (below PassCount) draws in.
PassPhase PassPhaseOf(const Textures * textures, u32 material, u32 pass);

// Whether area batches draw pass 'pass' of 'material' (below PassCount): not one with a texture
// matrix, which only the in-world GUIs apply (their UVs are the EE's; an area's are in its packets).
bool AreaPass(const Textures * textures, u32 material, u32 pass);

// Pass 'pass' of 'material' (below PassCount): its state, in BatchState's form, and its colour
// block, in PageState's place (the unlit page block for a pass that takes the batch's vertex
// colours), with its texture made resident first. False when it does not draw this frame (its
// condition, or a texture the arena cannot hold, counted in passFallbacks).
bool PassBlocks(Textures * textures, dma::DisplayList & list, u32 material, u32 pass, const void *& state, const void *& color);

// In-world GUIs (world_gui.cpp packs their batches, world.cpp draws them after the glows): a GUI
// batch draws its material's base pass or one of its passes over the vertex colours the EE wrote.
static constexpr u32 kGuiBasePass = 0xFF;

// The pool of pass state blocks for passes no area batch draws (GUIs, models' translucent surfaces,
// entity quads), one a pass while it draws: a frame's passes past it are left out (a corridor of
// mars_city1's Marine HQ needed 83, and 64 lost a pane of glass until the eye was at it).
static constexpr u32 kGuiPassSlots = 128;

// Whether 'material' has a base pass a GUI batch draws (an opaque material's texture, or none).
bool HasBasePass(const Textures * textures, u32 material);

// Whether 'material''s base pass alpha-tests its texture.
bool AlphaTested(const Textures * textures, u32 material);

// Whether 'material''s base pass draws a texture (not none, hidden or the sky).
bool BaseTextured(const Textures * textures, u32 material);

// The colour pass 'pass' of 'material' draws with at 'time' (0x80 = 1.0, as BeginTextures evaluates
// it), and whether it draws then; 'parms' an entity's shaderParms for a pass that reads them
// (tex::kPackPassEntity, an entity quad's).
bool PassColorAt(const Textures * textures, u32 material, u32 pass, float time, u32 (&color)[4], const float * parms = nullptr);

// The texture matrix pass 'pass' of 'material' draws with at 'time' (s' = m0 s + m1 t + m2,
// t' = m3 s + m4 t + m5); false for a pass without one.
bool PassMatrixAt(const Textures * textures, u32 material, u32 pass, float time, float (&matrix)[6]);

// Whether darken pass 'pass' of 'material' darkens by its image's own alpha (tex::kPackPassFadeAlpha):
// a decal's fade then reaches it through its vertices' alpha, else through their colour's luminance.
bool PassFadeAlpha(const Textures * textures, u32 material, u32 pass);

// The colour channel a darken or multiply pass 'pass' of 'material' draws (1 red, 2 green, 3 blue; 0 all
// three, tex::kPackPassChannelMask): a decal's fade reaches a darken one through that channel of its colour.
u32 PassChannel(const Textures * textures, u32 material, u32 pass);

// A sprite or tube deform pass of 'material' (tex::kPackPassSprite or kPackPassTube), else 0.
u8 PassDeform(const Textures * textures, u32 material, u32 pass);

// Whether a deform pass draws for an entity whose shaderParms are 'parms' at 'time' (its condition),
// and its texture matrix then ('transformed' false without one).
bool DeformPassAt(const Textures * textures, u32 material, u32 pass, float time, const float * parms, bool & transformed, float (&matrix)[6]);

// Plans a GUI batch run's pass 'pass' (kGuiBasePass: the base pass) of 'material', after the glow
// passes' plan: one AdvanceBatch each, before its GuiState. Its texture is read with the drawn areas'.
void PlanGuiPass(Textures * textures, u32 material, u32 pass);

// The state of a GUI batch drawing pass 'pass' of 'material' (kGuiBasePass: BatchState's), its
// texture made resident first; a pass from the GUIs' pool samples its base level (a GUI's UV density
// varies by draw). Null when it does not draw this frame (a deform pass's condition is its caller's:
// DeformPassAt). With 'color', also the pass's colour block
// as PassBlocks gives it (a model's translucent pass; null for a lit diffuse, which takes the
// vertices' colours).
const void * GuiState(Textures * textures, dma::DisplayList & list, u32 material, u32 pass, const void ** color = nullptr);

// The sky box of the textured pass in 'context' through the clip space of 'viewProjection' (its
// translation ignored: the box is the directions around the eye), drawn in the list before
// BeginDepthPass with depth neither tested nor written, its faces made resident first; a face the
// arena cannot hold is left out (skyFallbacks). Nothing without a sky or textures.
void DrawSkyBox(Textures * textures, dma::DisplayList & list, gs::DrawContext context, const math::Mat4 & viewProjection);

struct TextureStats
{
    u32 arenaBytes;
    u32 residentBytes;
    u32 resident;
    u32 uploads;
    u32 evictions;
    u32 untexturedFallbacks;
    u32 unlitFallbacks;
    u32 pagesResident;
    // Material passes drawn, and those left out because the arena could not hold their texture (or,
    // for a GUI's, the GUIs' pool had no block left).
    u32 passes;
    u32 passFallbacks;
    // Sky box faces drawn (clipped to the guard band, any part on screen), and those left out.
    u32 skyFaces;
    u32 skyFallbacks;
    // Passes whose planned textures did not fit around the ones resident: the arena emptied first.
    u32 repacks;
    // Passes whose planned textures exceed the arena even empty (they load as their batches draw),
    // textures given up mid-pass for one a batch needed (FurthestUse), the state blocks re-placed
    // textures took, and the batches left out because none was left; and the bytes uploaded.
    u32 overflows;
    u32 passEvictions;
    // The arena's share of the texture range: times it gave pages back to UI textures, the bytes it
    // gave, and times it grew back over pages they freed.
    u32 vramYields;
    u32 yieldedBytes;
    u32 regrows;
    u32 movedStates;
    u32 movedFallbacks;
    u32 uploadBytes;
    // Streaming: textures read in and their bytes; copies in EE memory now, their bytes and the most
    // they held; reads refused (a read error or a file that failed validation: never read again);
    // draws left out because a texture's read had not landed (counted in the fallbacks above too);
    // the passes that waited for their textures after a jump, with the time they waited; and the
    // loader requests the loads took (neighbouring files gather into one).
    u32 streamLoads;
    u32 streamBytes;
    u32 copies;
    u32 copyBytes;
    u32 copyPeakBytes;
    u32 streamFailures;
    u32 streamMisses;
    u32 streamWaits;
    u32 streamWaitMs;
    u32 streamReads;
};

TextureStats GetTextureStats(const Textures * textures);

} // namespace ps2::renderer::world
