// ================================================================================================
// File: world.h
// Brief: A cooked world (D3WD) drawn by the VU1 world program: the display list REFs every batch
// packet in place, so a frame costs one tag per batch on the EE however many vertices the batch
// holds. A map's world keeps its tables resident and streams each area's packets (world_packets.h);
// a file read whole (the core test's) holds them all.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"
#include "ps2/math/vec_mat.h"
#include "ps2/renderer/gs.h"
#include "ps2/renderer/quad_format.h"
#include "ps2/renderer/skin_format.h"
#include "ps2/renderer/vu.h"
#include "ps2/renderer/world_format.h"
#include "ps2/renderer/world_packets.h"

class idRenderModel;
class idRenderWorld;
struct renderEntity_s;
struct renderView_s;
struct viewDef_t;

namespace ps2::renderer::skin
{
struct BatchRecord;
}

namespace ps2::renderer::world
{

// The file in one 64-byte-aligned TAG_RENDER allocation, validated once: everything before the
// packets for a streamed world (Open), or the whole file (Load, Adopt), written back from the data
// cache since the DMA reads its packets. The EE only reads records.
struct Textures;
struct EntityDraw;
struct Level;

// The game's rigid entities (BindEntity), from its first bind on: which drawn record (kEntityDrawn)
// each game entity number draws, the batches every drawn record holds (which no area draws then),
// and the coming pass's entity draws.
static constexpr u32 kMaxGameEntities = 4096; // the game's MAX_GENTITIES

struct GameEntities
{
    EntityDraw * draws = nullptr; // the coming (or last) pass's, at most drawnCount
    u16 * records = nullptr;      // per game entity number: its drawn record's index + 1, or 0
    u16 * byName = nullptr;       // the drawn records' indices, sorted by name
    u32 * batches = nullptr;      // a bit per batch: a drawn record's
    u32 * plannedAreas = nullptr; // a bit per area: its packets planned this pass
    u32 drawnCount = 0;
    u32 drawCount = 0;
};

// The switchable lights' layers (D3WD v8, RENDERING_ARCHITECTURE.md 8.2), from the game's first
// light bind on: each layer light's light def, each layer's level this view, the layer CLUTs and the
// coming pass's layer batches.
static constexpr u32 kLayerSteps = 32;          // a level in 1/32 steps, 0 (off) to 1 (as baked)
static constexpr u32 kLayerClutQwords = 5U + 64U; // TRXPOS, TRXREG, TRXDIR, the IMAGE tag and 256 entries

struct GameLights
{
    s32 * handles = nullptr;  // per layer light: its light def, or -1
    u16 * byName = nullptr;   // the layer lights' indices, sorted by name
    u8 * levels = nullptr;    // per layer: 0 to kLayerSteps
    qword_t * cluts = nullptr; // kLayerSteps + 1 uploads of a ramp at each level (UploadImage streams)
    u32 * order = nullptr;    // the coming pass's layer batches
    u32 orderCount = 0;
    u32 firstLayerPage = 0;   // the layers' pages follow the static light's
};

// The in-world GUIs (D3WD v9 Guis, R7; RENDERING_ARCHITECTURE 13.3), from the game's first bind on: each bound game
// entity's GUI records, and the coming pass's GUIs. Each GUI redraws into the 2D collector and its
// triangles are packed on the EE into world batch packets of their own (world_gui.cpp), which the
// pass draws after its glows through the world program under the GUI's matrix: a run of draws of
// one material once a pass of it, in the GUI's order, blended as the pass's phase, depth tested and
// not written.
static constexpr u32 kMaxGuiViews = 8;              // GUIs a pass draws at most
static constexpr u16 kNoGuiRecord = 0xFFFF;         // GameGuis::viewRecords: a GUI on a model's surface
static constexpr u32 kMaxGuiDraws = 384;            // their batches
static constexpr u32 kGuiPacketBytes = 64U * 1024U;  // a frame's GUI packets, per drawing context
static constexpr u32 kGuiMaterialCache = 64;        // materials found by their idMaterial, direct mapped

// A game entity with GUI records: 'count' of them from 'first' in GameGuis::byName.
struct GuiBinding
{
    u16 entity;
    u16 first;
    u16 count;
    u16 pad;
};

// A GUI batch: its packet (in GameGuis::packets), the material pass it draws, and its GUI.
struct GuiDraw
{
    const void * packet;
    u16 qwords;
    u16 material;
    u8 view; // its GameGuis::transforms entry
    u8 pass; // kGuiBasePass (world_textures.h): the material's base pass
    bool first; // the first batch of its run in this pass: the pass's state, blend and plan entry
};

struct GameGuis
{
    u16 * byName;          // the GUI records, by entity name
    GuiBinding * bindings; // by entity number
    u16 * materials;       // the world's materials, by name
    u32 bindingCount;
    u8 * packets;          // kGuiPacketBytes per drawing context, 64-byte aligned
    GuiDraw * draws;
    math::Mat4 * transforms; // per GUI: GUI space (640x480) to world, row vectors
    u16 viewRecords[kMaxGuiViews]; // per GUI: its record (Sections::guis), for the GUIS log line; kNoGuiRecord for
                                   // a GUI on a model's surface (a view weapon's display)
    float depthScales[kMaxGuiViews]; // per GUI: its entity's depth squeeze (ModelDepth::scale; 1 for none)
    u32 viewCount;
    u32 drawCount;
    // The renderer frame and drawing context whose packets the buffer holds, and its bytes used.
    u32 packetFrame;
    u32 packetContext;
    u32 packetBytes;
    // The last pass's: GUIs redrawn, the draws the 2D collector or the packets had no room for, and
    // the packet bytes written this frame at most; and the passes since the map loaded that ran out
    // of room for a GUI's batches.
    u32 drawn;
    u32 dropped;
    u32 peakPacketBytes;
    u32 fullPasses;
    // The last pass's font draws left out as too small to read.
    u32 textSkipped;
    // The last pass's GUI candidates left out, by reason (ps2_world guis status): an entity with GUIs
    // outside the view (empty scissor) or bound to no record, and a record facing away, out of reach or
    // off screen.
    u32 skippedScissor;
    u32 skippedUnbound;
    u32 skippedFacing;
    u32 skippedFar;
    u32 skippedOutside;
    // The world material each recently drawn idMaterial is (kGuiMaterialCache entries).
    const void * cachedMaterials[kGuiMaterialCache];
    u16 cachedIndices[kGuiMaterialCache];
};

// The md5 models (R4 E1 and E3, docs/plans/ENTITY_RENDERING.md): the render entities ps2_models placed
// (SetSceneModel). Each pass instantiates their dynamic models and draws them after the areas' batches
// under each entity's matrix, through one of two paths (SetModelSkinning). The CPU path skins them with
// id's code and packs the skinned surfaces into world batch packets on the EE (world_models.cpp), drawn
// by world_lm; the VU path draws each surface's cooked D3SK batches (SceneSkin) through model_skin, the
// EE writing only each batch's joint palette from id's jointsInverted. Untextured, each vertex takes the
// colour of the joint it weights most (ModelJointColor). Surfaces whose material deforms or is
// translucent are left out.
static constexpr u32 kMaxSceneModels = 16;     // the scene's registered entities
static constexpr u32 kMaxModelTransforms = 64; // the entities a pass draws (the scene's and the game's)
static constexpr u32 kMaxModelDraws = 1024;
static constexpr u32 kModelPacketBytes = 256U * 1024U; // the CPU path's packets a frame, per drawing context
// The quads the EE builds for sprite and tube deforms (muzzle flashes) a frame, per drawing context.
static constexpr u32 kSpritePacketBytes = 8U * 1024U;
// The decals' packets a frame, per drawing context (one a decal and pass, about 550 bytes at its 18
// vertices): a full entity's 16 decals take about 9 KB. Wounds keep their own (world_models.cpp).
static constexpr u32 kDecalPacketBytes = 24U * 1024U;
// The particles' and entity quads' packets a frame, per drawing context (id's particle models and the
// game's smoke, quads the EE built, and the map's flares and glass: a list packet per 12 quads and pass,
// about 1.2 KB each): about 640 quads of one pass. mars_city1's Command HQ window alone is 264.
static constexpr u32 kParticlePacketBytes = 64U * 1024U;
// A decal's window depth step toward the eye (GS window units, 16 depth steps each): the GS has no
// polygon offset, and a decal's triangles are not its surface's, so their depths differ by rounding.
static constexpr float kDecalDepthBias = 0.25f;
static constexpr u32 kMaxModelSkippedNames = 512;

// An entity's depth hacks (id's renderEntity_t). weaponDepthHack (the player's view weapon) squeezes its
// window depth into the quarter of the range nearest the eye: z / w becomes kWeaponDepthScale x z / w +
// (1 - kWeaponDepthScale), 1 at the near plane, through the frame constants' gsScale.z and gsOffset.z
// for its batches, so only walls nearer than 4/3 of the near plane cut it. Its clip space stays the
// view's: VU1's CLIP compares z with |w|, and only an unchanged z keeps every vertex behind the eye
// outside (+z); id's scale of clip z let those through, projected through a negative w.
// modelDepthHack (a particle model's) moves it nearer by an offset in clip z, as id offsets it (nearer
// is larger here), which only pushes the near plane out.
static constexpr float kWeaponDepthScale = 0.25f;

struct ModelDepth
{
    float scale;  // z / w's step toward 1 at the window: scale x z / w + (1 - scale)
    float offset; // clip z grows by offset (input w is 1)
    float bias;   // window depth grows by bias (kDecalDepthBias for decals)
};

// An entity's world-space box this pass (its render entity's bounds through its transform), which the
// projector phase culls a light's models by; unbounded for the transforms of decals and particles.
struct ModelBounds
{
    float min[3];
    float max[3];
};

// A model batch: its packet, its entity's transform (ModelTransform), and its world material
// (kNoModelMaterial: none the world names, drawn untextured). A skinned batch (the VU path) also names
// its palette: 'paletteCount' joints, model joint 'palette[i]' of 'joints' (id's jointsInverted, 12
// floats each) unpacked at qword 'paletteAddress' of its half; and its vertices' colours (null: the
// batch colour), unpacked from 'colorAddress'.
static constexpr u16 kNoModelMaterial = 0xFFFFU;

struct ModelDraw
{
    const void * packet;
    u16 qwords;
    u16 transform;
    u16 material;
    u16 paletteAddress;
    const float * joints;
    const u8 * palette;
    const u32 * colors;
    u16 colorAddress;
    u8 paletteCount;
    u8 vertexCount;
    // A translucent material's surface (an eye, hair): it draws its material's passes with the
    // areas', phase by phase, not with the opaque models.
    bool passes;
    // The cooked batch's record (the VU path): its header, which a pass's texture matrix folds into.
    const skin::BatchRecord * record;
    // A sprite or tube deform's quads, built on the EE for pass 'pass' alone (a list packet the world
    // program draws, its UVs through the pass's texture matrix already).
    bool sprite;
    u8 pass;
    // The batch takes its vertices' colours (the unlit page block), not its pass's colour: a decal's,
    // whose fade the EE wrote there.
    bool vertexColors;
    // An opaque batch of a dying entity (its time of death in parm7), drawn blended in the alpha phase
    // with its entity's colour block, whose alpha is how much of the body is left (DeathFade).
    bool fading = false;
    // A bumped batch (docs/plans/BUMP_MAPPING.md): its layer's index texture (D3TX; ~0U for none), its
    // fit and its surface's palette. The bump phase draws it again, multiplied by its relit CLUT.
    u32 bumpTexture = ~0U;
    const skin::BumpFitRecord * bumpFit = nullptr;
    const skin::BumpEntry * bumpPalette = nullptr;
};

// The paths a scene model draws through.
enum class ModelSkinning : u8
{
    Cpu, // id's TransformVertsAndTangents, packed on the EE (the reference)
    Vu   // the cooked D3SK batches, skinned by model_skin
};

// A cooked skinned mesh for the VU path (the scene's, debug): its validated sections, in a 64-byte
// aligned allocation written back from the data cache, and each batch's vertex colours, the joints it
// weights most (kMaxBatchColorWords a batch, zero after the last vertex).
static constexpr u32 kMaxBatchColorWords = skin::kMaxBatchVertices;

struct SceneSkin
{
    skin::Sections sections;
    const u32 * colors;
    u32 meshHash; // FNV-1a of the model's lowercase name, as a D3TX bump record keys it
};

// The last pass's models: the path, entities drawn, surfaces packed and left out (their materials'
// names, comma separated), batches (those drawing a texture), triangles, vertices sent, the packet bytes
// written and the most any pass wrote, and the batches the packets had no room for; and the EE's cost:
// the vertices of the instantiated surfaces and the cycles R_EntityDefDynamicModel took (the CPU path
// skins them there; the VU path only builds jointsInverted), and the cycles the packing took, or the VU
// path's listing of its batches (COP0 Count, 294.912 MHz), and the palette qwords the VU path's batches
// unpack; the entities drawn with a depth hack.
struct ModelStats
{
    ModelSkinning skinning;
    u32 entities;
    u32 surfaces;
    u32 skipped;
    u32 batches;
    u32 textured;
    u32 triangles;
    u32 vertices;
    u32 skinnedVertices;
    u32 skinCycles;
    u32 packCycles;
    u32 packetBytes;
    u32 peakPacketBytes;
    u32 dropped;
    u32 paletteQwords;
    u32 depthHacks;
    // The entities lit by the probes (AmbientLight): those with a probe around them, and those that
    // took their area's fallback or the nearest probe.
    u32 ambientProbed;
    u32 ambientFallbacks;
    // The game's entities among 'entities' (the rest are the scene's), and the skins the map has loaded
    // for them so far.
    u32 gameEntities;
    u32 gameSkins;
    // The surfaces drawn by their translucent passes (eyes among them), of 'surfaces'; the batches of
    // sprite and tube quads built for them this view (a muzzle flash while it shows).
    u32 translucent;
    u32 sprites;
    // The decals drawn (one batch a decal and pass), their vertices, and those left out: no room in
    // the packets or draws, or a material the map's D3TX has no pass for.
    // The blob shadows drawn under characters (CHARACTER_SHADOWS.md, SH1), and those left out (out of
    // range, beyond the nearest kMaxBlobShadows, no room); the planar shadows (SH2).
    u32 blobs;
    u32 blobsLeftOut;
    u32 planarShadows;
    u32 lightShadows;
    u32 lightGlows;
    // Bumped batches listed (the view weapon's, ps2_bump).
    u32 bumpBatches;
    u32 decals;
    u32 decalBatches;
    u32 decalVertices;
    u32 decalsLeftOut;
    // The wounds (id's overlays) drawn, their batches, those left out (no cooked surface or batch holds
    // them, no pass, no room), and the wounds built this view: the EE cycles id's build took (its
    // projection, CreateDeferredOverlays) and the PS2's batches.
    u32 overlays;
    u32 overlayBatches;
    u32 overlaysLeftOut;
    u32 overlayBuilds;
    u32 overlayCreateCycles;
    u32 overlayBuildCycles;
    // The particle systems drawn (id's particle models, the game's smoke), their batches (one a 12 quads
    // and pass), quads and surfaces left out (no pass, a deform, no room), and the EE cycles id's
    // particle build took (R_EntityDefDynamicModel: the quads and the smoke's callback).
    u32 particleSystems;
    u32 particleBatches;
    u32 particleQuads;
    u32 particlesLeftOut;
    u32 particleCycles;
    // Entities fading after their death (their opaque batches drawn blended), and those faded out whole.
    u32 fading;
    u32 fadedOut;
    // Entity quads drawn (flares, sprite flares, lock lights: at least one pass drew), their batches, and
    // those left out (no material, no room, a flare seen from behind).
    u32 entityQuads;
    u32 entityQuadBatches;
    u32 entityQuadsLeftOut;
    char skippedNames[kMaxModelSkippedNames];
};

// The models' store (world_batch.cpp), from the first pass with a model: the pass's draws, transforms,
// depth hacks and colour blocks. The CPU path's part (debug and test builds, from its first pass): per
// drawing context kModelPacketBytes of packets, the packer and its per-vertex stamps (a surface's vertex
// staged in the open batch); null until then.
static constexpr u32 kMaxSharedVertices = 8192;

// The CPU path's packer (world_models.cpp) lives in the store too: only debug and test builds have it.
#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
static constexpr u32 kModelPackerBytes = 2560;
#else
static constexpr u32 kModelPackerBytes = 0;
#endif

// Each entity's colour block (the VU path's batches take it in PageState's place): kModelColorQwords
// qwords per transform (kMaxModelTransforms), per drawing context, so the chain in flight keeps its own.
static constexpr u32 kModelColorQwords = 4;

struct SceneModels
{
    u8 * spritePackets; // kSpritePacketBytes per drawing context
    u32 spriteBytes;    // used of this frame's context
    u8 * decalPackets;  // kDecalPacketBytes per drawing context
    u32 decalBytes;     // used of this frame's context
    u8 * particlePackets; // kParticlePacketBytes per drawing context
    u32 particleBytes;    // used of this frame's context
    u8 * packets;
    qword_t * colors;
    void * packer;
    ModelDraw * draws;
    math::Mat4 * transforms;
    ModelDepth * depths;
    ModelBounds * bounds;
    u32 * stamps;
    u8 * slots;
    u32 drawCount;
    u32 transformCount;
    u32 packetFrame;
    u32 packetContext;
    u32 packetBytes;
    u32 serial;
};

// The registered render entities: 'count' handles.
const int * SceneModelHandles(u32 & count);

// The store, allocated at the first call (null, logged once, when there is no memory for it).
SceneModels * AcquireSceneModels();

// The store if a pass has allocated it, else null.
SceneModels * CurrentSceneModels();

// The CPU path's packets and packer in 'models', allocated at the first call (false, logged once, when
// there is no memory for them). Debug and test builds only.
#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
bool AcquireCpuPacking(SceneModels & models);
#endif

// The colour bytes of a vertex weighting 'joint' most (model_reference.py's joint_color).
void ModelJointColor(u32 joint, u8 (&rgb)[3]);

#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
// Each batch's vertex colours for an untextured view (kMaxBatchColorWords a batch): the joint each
// vertex weights most (ModelJointColor), alpha 0x80; zero after the last vertex.
PS2_COLD_FUNC void WriteSkinJointColors(const skin::Sections & sections, u32 * colors);
#endif

// Adds (or with 'drawn' false removes) the render entity 'entityDefHandle' to the scene's models, with
// its model's cooked skin (null: the VU path leaves it out). The caller keeps 'skin' until FreeModels.
PS2_COLD_FUNC void SetSceneModel(int entityDefHandle, bool drawn, const SceneSkin * skin);

// The scene's registered skins, in SceneModelHandles' order.
const SceneSkin * const * SceneModelSkins();

// The path the scene models draw through (the CPU path until set).
PS2_COLD_FUNC void SetModelSkinning(ModelSkinning skinning);
ModelSkinning GetModelSkinning();

// Removes every scene model and frees the store (no chain may read it: it waits for the DMA).
PS2_COLD_FUNC void FreeModels();

// The cooked skin of a game entity's md5 model (ENTITY_RENDERING.md E6): its mesh's .d3sk (the name
// with the extension replaced), read and validated at its first draw and kept until FreeGameModels;
// null, logged once, when there is none or it does not fit the model.
const SceneSkin * GameSkin(const idRenderModel & model);

// Frees the game entities' skins, and the store when the scene registers none: at a map's unload,
// after the DMA is idle (no chain reads them).
PS2_COLD_FUNC void FreeGameModels();

// Lists the scene models among 'view''s entities for the coming pass, before BeginPass (the CPU path
// packs their skinned surfaces): a surface whose material the world's D3TX textures draws textured in a
// textured pass (its vertices at 0x80), any other in its joints' colours.
void CollectModels(const Level & level, const viewDef_t & view);

const ModelStats & LastModelStats();

// The coming pass's planar shadows (CHARACTER_SHADOWS.md, SH2, ps2_shadows 2): for each of the nearest
// characters whose light leans one way, its transform's skinned draws again under 'shadow', the
// transform flattening them onto the floor at its feet along the light, and the screen rectangle all of
// them may cover. EndPass marks them into the frame's alpha and darkens the frame there once.
static constexpr u32 kMaxPlanarShadows = 4;
static constexpr float kPlanarShadowDarkness = 0.5f;

struct PlanarShadow
{
    u16 source; // the character's transform (its draws)
    u16 shadow; // the flattening one
};

struct PlanarShadows
{
    u32 count;
    PlanarShadow shadows[kMaxPlanarShadows];
    gs::PixelRect rect;
};

const PlanarShadows & ModelPlanarShadows();

// The coming pass's light shadows (CHARACTER_SHADOWS.md, SH2b, ps2_lightShadows 1, off by default): for each of the nearest
// characters a projected light reaches (the flashlight, a swinging lamp, a fireball), its transform's
// skinned draws again under 'shadow', flattening them onto the floor at its feet away from the light.
// EndPass clears the light's alpha under them between its image and its diffuse, so they take away that
// light alone, inside its beam.
static constexpr u32 kMaxLightShadows = 4;

struct LightShadow
{
    u16 source; // the character's transform (its draws)
    u16 shadow; // the flattening one
    u32 slot;   // the projector's (SetProjector)
};

struct LightShadows
{
    u32 count;
    LightShadow shadows[kMaxLightShadows];
};

// Lists them for the view's projectors, after CollectModels and the scene's SetProjector calls.
void CollectLightShadows(const Level & level, const viewDef_t & view);
const LightShadows & ModelLightShadows();
#if PS2_D3BFG_DEBUG || PS2_D3BFG_TESTS
// ps2_models lightglows on|off: whether a mirror's view draws its lights' glows (OFFSCREEN_RENDERING.md).
void SetLightGlows(bool on);
#endif

// Whether projector 'slot' is set and its lit volume reaches the box; 'origin' takes the light's place.
bool ProjectorReaches(u32 slot, const float (&min)[3], const float (&max)[3], float (&origin)[3]);

// The coming pass's model batches and their transforms (row vectors, model to world) with their
// entities' depth hacks, for EndPass.
const ModelDraw * ModelDraws(u32 & count);
const math::Mat4 & ModelTransform(u32 index);
const ModelDepth & ModelTransformDepth(u32 index);
const ModelBounds & ModelTransformBounds(u32 index);

// The colour block of transform 'index''s entity for the coming pass (its ambient light).
const void * ModelColorBlock(u32 index);

// Bump mapping (docs/plans/BUMP_MAPPING.md): transform 'index''s light for the coming pass, a unit
// direction toward it in its entity's axes (xyz) and its strength s (w): an entry facing it at x takes
// shade (1 - s) + s x kBumpGain x max(x, 0).
static constexpr float kBumpGain = 2.0f;
void SetModelBumpLight(u32 index, const float (&light)[4]);

// The relit CLUT upload of bumped batch 'draw' (kLayerClutQwords, as WriteLayerClut lays one out): its
// entity's light turned into its layer's space by its light joint and fit, each entry's alpha its shade
// (0x80 = 1.0), in CSM1's order. Written back from the data cache.
void WriteBumpClut(const ModelDraw & draw, qword_t * out);

// The CLUTs the last pass's bump phase uploaded (its bumped batches drawn).
u32 LastBumpCluts();

// The bump phase's CLUT uploads for drawing context 'context' (0 or 1), kMaxBumpCluts of
// kLayerClutQwords each, which the DMA reads in place: allocated at the first call (null, logged once,
// without memory) and freed with the models' store (FreeModels).
static constexpr u32 kMaxBumpCluts = 64;
qword_t * BumpClutBuffer(u32 context);

// The ambient light an entity takes from the world's probes (D3WD v10, ENTITY_RENDERING.md E6): the
// probes of 'area' around 'point', blended trilinearly over the corners that have one, each with its
// layers' shares at their levels this view. Without a probe around it, the area's nearest probe;
// in an area without probes, its fallback; in a world without probes (or area -1), 1.0. RGB in
// 128 = 1.0, clipped to 255.
struct Ambient
{
    u8 rgb[3];
    // The static lights' dominant direction toward them times its strength (D3WD v11), interpolated as the
    // colour: its length says how much they agree (0: lights all round, or no light; 1: one light).
    float lean[3];
    u8 corners;  // the corners that had a probe (0 to 8)
    bool nearest; // no corner had one: the area's nearest probe
    bool fallback; // the area has none (or the world)
};

Ambient AmbientLight(const Level & level, int area, const float (&point)[3]);

// The map's entity quads (D3EQ, quad_format.h: flares, sprite flares, lock lights), when it has a file:
// the file, each quad's world material (kNoQuadMaterial when the world has none of its name), and per game
// entity its quads (BindEntityQuads), which CollectModels builds each view with the entity's parms.
static constexpr u16 kNoQuadMaterial = 0xFFFF;

struct EntityQuads
{
    void * file = nullptr;
    quads::View view;
    u16 * materials = nullptr;
    u16 first[kMaxGameEntities];
    u16 count[kMaxGameEntities];
};

// A mirror surface of the level (a material id sorts SS_SUBVIEW: its 'mirror' keyword), found as its
// area's model is built from the cooked world's CPU copy (OFFSCREEN_RENDERING.md, OS1): its area, its
// material (the batches drawing it), its plane from its first triangle, its points (up to
// kMaxMirrorPoints, else its bounds' corners) and the middle of its bounds.
static constexpr u32 kMaxMirrors = 4;
static constexpr u32 kMaxMirrorPoints = 8;

struct Mirror
{
    u32 area;
    u32 material;
    float plane[4];
    float center[3];
    float points[kMaxMirrorPoints][3];
    u32 pointCount;
};

struct Level
{
    void * storage = nullptr;
    u32 bytes = 0;
    Sections sections = {};
    // The areas' packets: streamed, or held in 'storage'.
    Packets * packets = nullptr;
    // The map's D3TX (world_textures.h), when it has one; batches draw untextured without it.
    Textures * textures = nullptr;
    // The batches a pass draws, in its order (PlanArea fills it, BeginPass sorts it): one entry a
    // batch of the level.
    u32 * passOrder = nullptr;
    // Null until the game binds an entity: every drawn record then draws at its area's rest pose.
    GameEntities * entities = nullptr;
    // Null until the game binds a layer's light: no layer draws without the game.
    GameLights * lights = nullptr;
    // Null until the game binds an entity with GUI records: no GUI draws without the game.
    GameGuis * guis = nullptr;
    // Null for a map without entity quads.
    EntityQuads * quads = nullptr;
    // A bit a game light def (MarkLightDef, kMaxMarkedLightDefs bits): set for one the cook baked.
    u32 * bakedLightDefs = nullptr;
    // The mirrors of the areas a section plays in (more than kMaxMirrors are logged and left out).
    Mirror mirrors[kMaxMirrors] = {};
    u32 mirrorCount = 0;
};

// Reads and validates 'path' whole (every build); false, with nothing held, if it cannot be used.
PS2_COLD_FUNC bool Load(const char * path, Level & level);

// Opens the world at 'path' (an OS path the loader thread reads; 'name' is logged) for streaming:
// reads and validates everything before its packets (every build), which then arrive an area at a
// time as passes need them (each validated as it lands); false, with nothing held, if it cannot be used.
PS2_COLD_FUNC bool Open(const char * path, const char * name, Level & level);

// Opens the texture package at 'path' (an OS path) for the loaded 'level' (OpenTextures); false, with
// the level untextured, if it cannot be used.
PS2_COLD_FUNC bool LoadTextures(const char * path, Level & level);

// Reads 'path' whole into a 64-byte aligned TAG_RENDER allocation of at most 'limit' bytes; null
// (logged) when it cannot.
PS2_COLD_FUNC void * ReadWhole(const char * path, u32 limit, u32 & bytes);

// Takes a whole file already read into 'storage' (a TAG_RENDER allocation of kPacketAlignment):
// validates it and writes it back from the data cache, or frees it and returns false.
PS2_COLD_FUNC bool Adopt(void * storage, u32 bytes, const char * name, Level & level);

// The caller has ended its frames, or none is in flight.
PS2_COLD_FUNC void Unload(Level & level);

// The frame constants for drawing with 'viewProjection' (row vectors, math::PerspectiveProjection's
// clip space) into 'context': the 4096-unit GS window as the guard band and depth 0xFFFF at the
// near plane. The world programs take their drawing tags from each batch's state.
vu::FrameConstants MakeFrameConstants(const math::Mat4 & viewProjection, gs::DrawContext context);

// The world pass inside the open renderer frame. PlanArea first names each area the pass will draw
// (once each); BeginPass makes their packets resident (waiting for any missing, world_packets.h; an
// area refused is left out), orders their batches by texture and lightmap page and plans them, their
// textures and pages going resident before anything draws (world_textures.h), then sets the frame
// constants, draws the sky box when 'sky' (a planned area shows the sky), then the depth test and the
// level's program once (world_lm.vusl). DrawAreaSky
// writes the depth of one area's sky surfaces, for every such area before EndPass, so whatever lies
// behind a sky surface stays hidden. EndPass sends every planned batch after its texture state
// (uploading textures as they become needed), then each batch's material passes, and starts the last
// batch. 'time' (seconds, the view's) drives the material passes' registers, and
// 'viewArea' (the area the eye is in, -1 for none) names the area whose portal neighbours' textures
// are read ahead (world_textures.h).
bool PlanArea(const Level & level, u32 area); // whether the textured pass draws sky surfaces in it

// A rigid entity's draw in a pass: its record's batches with 'transform' (row vectors: a point of the
// record's rest pose to where the entity holds it now) before the view-projection. One at rest draws
// with the areas' batches.
struct alignas(16) EntityDraw
{
    math::Mat4 transform;
    u32 record;
    u32 firstOrder; // its batches in Level::passOrder
    u32 count;
    bool moved;
};

// The light defs MarkLightDef can mark, by handle.
static constexpr u32 kMaxMarkedLightDefs = 4096;

// Marks the game's light def 'lightDefHandle' (idLight, tagged) as one the cook baked: a map light not
// bound to a mover or joint (the bake's classes A to D: the lightmaps, the layers), which the projector
// lights leave out; 'baked' false when it is bound (class E) or freed (a later def may take its handle).
// Light defs no idLight owns (muzzle flashes, projectiles, fx) are never marked.
PS2_COLD_FUNC void MarkLightDef(idRenderWorld * renderWorld, int lightDefHandle, bool baked);

// Whether MarkLightDef marked 'lightDefHandle' baked.
bool IsBakedLightDef(const Level & level, int lightDefHandle);

// Binds a layer light (by its entity's name; others are ignored) to the game's light def
// 'lightDefHandle', -1 when the light def is freed (idLight, tagged).
PS2_COLD_FUNC void BindLight(idRenderWorld * renderWorld, const char * name, int lightDefHandle);

// Writes the layer CLUT upload for 'level' (0 to kLayerSteps) at 'out' (kLayerClutQwords, 16-byte aligned).
PS2_COLD_FUNC void WriteLayerClut(qword_t * out, u32 level);

// Sets each layer's level for the coming pass from its bound lights' current colours, as id's front
// end evaluates a light's shader for 'view' (its time and global parms), over the colours they were
// baked with; a light the game has not bound, or freed, is dark. Before PlanArea, which takes the
// layer batches of the lit layers in a 32-bit frame with lightmaps on.
void UpdateLayers(const Level & level, const idRenderWorld & renderWorld, const renderView_s & view);

// Plans the game entity's drawn record 'record' (BoundRecord) into the coming pass, like PlanArea
// and before BeginPass, with 'transform' (null at rest): its batches draw after the areas', with
// the view-projection 'transform' x the pass's, each of their material passes too. Once a pass.
void PlanEntity(const Level & level, u32 record, const math::Mat4 * transform);

// The entity draws of the last pass of 'level' (its moved ones and those at rest): 'count' of them.
const EntityDraw * LastPassEntities(const Level & level, u32 & count);
// The next pass's scissor (a mirror's view, OFFSCREEN_RENDERING.md): it draws only inside 'rect', and
// EndPass gives the frame back. Null (the default every pass returns to) draws the whole frame.
void SetPassScissor(const gs::PixelRect * rect);

// The next pass's eye plane (a mirror's view, whose projection's near plane is the mirror's): area
// batches, entities and models wholly behind it are left out. Under the oblique near plane a vertex
// behind the eye can pass VU1's |w| judgement as inside; a subview's guard band is the screen (BeginPass),
// which flags the rest. Null (the default every pass returns to) draws everything. Set with the scissor,
// before the view's models list.
void SetPassEyePlane(const float * plane);

// Whether the coming pass is a subview's (SetPassScissor), and whether a box reaches in front of its eye
// plane (always, without one).
bool PassIsSubview();
bool PassAheadOfEye(const float (&boundsMin)[3], const float (&boundsMax)[3]);

// Whether the next pass draws over a mirror's reflection, drawn into the frame before it: DrawAreaSky
// then writes its mirrors' depth too. EndPass clears it. Without a reflection the mirror's multiply
// draws over whatever lies behind it, as before mirrors drew.
void SetPassMirror(bool reflected);
void BeginPass(const Level & level, const math::Mat4 & viewProjection, float time, bool sky = false, int viewArea = -1);
// The depth of 'area''s sky surfaces (the sky box shows through them) and, after SetPassMirror, of its
// mirrors' (their reflection, drawn before the pass, stays under them), written before the pass's
// other batches. Textured passes only.
void DrawAreaSky(const Level & level, u32 area);
void EndPass();

// One pass over every area of 'level'.
void Draw(const Level & level, const math::Mat4 & viewProjection, float time);

// Whether passes draw the level's textures (on by default); off, every batch draws untextured, as
// the vertex-colour references expect.
void SetTexturesEnabled(bool enabled);
bool TexturesEnabled();

// The lightmap pass of lit batches (on by default; off draws the vertex colour's chroma alone).
void SetLightmapsEnabled(bool enabled);
bool LightmapsEnabled();

// The in-world GUIs (on by default; off, CollectGuis collects none).
void SetGuisEnabled(bool enabled);
bool GuisEnabled();

// The md5 models (on by default; off, CollectModels lists none: the gate's captures held to references
// of the world alone).
void SetModelsEnabled(bool enabled);
bool ModelsEnabled();

// The projected lights the coming passes draw over their area batches in each one's lit volume, a
// phase a light (RENDERING_ARCHITECTURE.md 8.4): at most kMaxProjectors, and past the first only while
// their batches (area and model, each drawn twice) stay within kProjectorBatchBudget a view. A light
// over the whole view (the flashlight) takes about 190 of mars_city1's; a fireball's in a room of
// characters about 160 (DL2, 2026-12-15).
static constexpr u32 kMaxProjectors = 3;
static constexpr u32 kProjectorBatchBudget = 384;

// Sets light 'slot': world_lm's projector rows (vu_memory.vush's Projector), the colour its diffuse
// pass takes (0x80 = 1.0) and its light material's name, a string that outlives the light. A null
// projector ends the list at 'slot' (0: no light). Kept until replaced; the scene sets them every view.
// Drawn only into 32-bit draw buffers, textured or lightmapped.
void SetProjector(u32 slot, const vu::Projector * projector, const u8 (&color)[4], const char * material);

// Light 'slot''s place in the world, which its light shadows point away from (set after SetProjector).
void SetProjectorOrigin(u32 slot, const float (&origin)[3]);

// Whether 'material' (a light's shader name, lowercase) is one of the level's projected lights' (the
// D3TX's projector textures; at most sixteen a level).
bool IsProjectorMaterial(const Level & level, const char * material);

// The last pass's projector phases, their lights' together: whether any drew, the area batches drawn
// twice and those their lit volumes left out, the skinned model batches drawn twice and those left out,
// the lights drawn, those the batch budget left out, and the first light's material.
bool LastProjector(u32 & drawn, u32 & culled, u32 & models, u32 & modelsCulled, u32 & lights, u32 & overBudget, const char *& material);

#if PS2_D3BFG_DEBUG
// The LOD A/B: 0 (the default) takes each material's LOD from its UV density, 1 pins every area and
// model texture to its base level and 2 to its smallest (TEX1.LCM fixed); residency is unchanged.
PS2_COLD_FUNC void SetLodMode(int mode);
#endif // PS2_D3BFG_DEBUG

#if PS2_D3BFG_GPU_SAMPLER
// The GS fill A/B: off, a pass draws everything as usual into a one-pixel scissor (its sky box too),
// so VU1 and the GIF do the pass's work while the GS fills almost nothing (on by default).
void SetFillEnabled(bool enabled);
bool FillEnabled();
#endif // PS2_D3BFG_GPU_SAMPLER

// The texture residency of the last pass's level (zero when it had no textures or they were off).
struct TextureStats;
const TextureStats & LastPassTextureStats();

// The packet residency of the last pass's level, cumulative since it loaded.
const PacketStats & LastPassPacketStats();

// What every world pass sent, cumulative since boot (the frame log's draw columns, counted with
// PS2_D3BFG_FRAME_LOG only): the batches (sky
// depth and material passes included), the lit ones among them (walked a second time for the
// lightmap pass), the material pass batches, and the vertices and packet qwords of all of them.
struct DrawStats
{
    u32 batches;
    u32 litBatches;
    u32 passBatches;
    u32 vertices;
    u32 packetQwords;
    u32 projectorLights;  // the projector phases drawn (a light each)
    u32 projectorBatches; // their area and model batches (each drawn twice: alpha, then diffuse)
};

const DrawStats & GetDrawStats();

// The merged entities of the cooked world 'renderWorld' holds (InitFromCookedMap): none for a world
// without one. Valid while that world keeps its map. Their name and model offsets index 'names'.
struct MergedEntityList
{
    const EntityRecord * records = nullptr;
    const char * names = nullptr;
    u32 count = 0;
};

PS2_COLD_FUNC MergedEntityList MergedEntities(const idRenderWorld & renderWorld);

// The game's entity 'entityNumber' registered as 'name' (null: removed). From the first bind on, the
// cooked world's drawn records draw only through the game entities named like them, each with its
// entity's pose; the rest (removed, hidden, never spawned) draw nothing. 'renderWorld' may be null
// or hold no cooked world.
PS2_COLD_FUNC void BindEntity(idRenderWorld * renderWorld, int entityNumber, const char * name);

// The drawn record a game render entity draws, or -1: its entity is bound to one and draws the
// record's model.
int BoundRecord(const Level & level, const renderEntity_s & entity);

// Binds the game's entity 'entityNumber' registered as 'name' (null: removed) to the GUI records named
// like it (BindEntity's half for the GUIs).
PS2_COLD_FUNC void BindEntityGuis(Level & level, int entityNumber, const char * name);

// Reads the map's entity quads (D3EQ at 'name', a game path) for 'level', validated in every build;
// nothing held (logged) when the file is missing or refused.
PS2_COLD_FUNC void LoadEntityQuads(Level & level, const char * name);

// Collects the GUIs of 'view''s entities for the coming pass (world_gui.cpp), after PlanArea and
// PlanEntity and before BeginPass with 'viewProjection': each GUI record of a bound entity in view
// whose GUI faces the eye within reach (kMaxGuiViews of them) redraws (idUserInterface::Redraw at the
// view's time) into its batches, which plan their textures with the pass. Nothing without the
// game's GUIs or textures.
void CollectGuis(const Level & level, const viewDef_t & view, const math::Mat4 & viewProjection);

// Logs where every bound GUI of 'world''s render entities lies (GUIPLACE: its centre and the normal it
// faces along), for the gate's walk past the screens.
PS2_COLD_FUNC void LogGuiPlaces(const Level & level, const idRenderWorld & world);

} // namespace ps2::renderer::world
