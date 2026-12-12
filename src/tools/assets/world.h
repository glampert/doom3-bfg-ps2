// ================================================================================================
// File: world.h
// Brief: Cook a level's render geometry into D3WD, the PS2 world file: areas, portals and nodes
// copied for id's portal code, VU1 batch packets REF'd straight from the display list, and the
// compact CPU mirror traces and decals read.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "assets/proc.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace assets
{

// Little-endian. A 32-byte header, a directory of one 16-byte record per section, then the
// sections in directory order, each starting 16-byte aligned (Packets 64-byte aligned, the DMA
// arena's alignment) with zero padding between them. The layout is canonical: one world has one
// valid encoding. Packets come last, so the PS2 reads everything before them as one block and
// streams each area's packets on its own.
//
// Header:    u32 magic 'D3WD', u16 version 10, u16 header bytes 32, u16 section count 15, u16 flags 0,
//            u32 file bytes, u32 FNV-1a of header and directory with this field read as zero,
//            u32 converter version, u32 lightmap pages (the map's D3TX holds them), 4 zero bytes.
// Directory: per section u32 offset, u32 bytes, u32 record count, u32 FNV-1a of its bytes.
//
// Sections and records:
//   Strings         NUL-terminated material names; the count is the number of names.
//   Materials   8   u32 name offset (into Strings), u32 name bytes (without the NUL).
//   Areas      64   f32 bounds min[3], u32 first surface, f32 bounds max[3], u32 surface count,
//                   f32 mirror offset[3], f32 mirror scale, u32 first batch, u32 batch count, u32
//                   FNV-1a of the area's packets (its batches' packets, contiguous in batch order;
//                   the basis for an area without batches), u32 layer batches (the last ones of its
//                   range: its surfaces' batches come first).
//   Surfaces   64   f32 bounds min[3], u32 material, f32 bounds max[3], u32 area, u32 first batch,
//                   u32 batch count, u32 first mirror vertex, u32 mirror vertex count, u32 first
//                   mirror index, u32 mirror index count, 8 zero.
//   Portals    16   u32 first point, u32 point count, u32 area seen from, u32 area seen into.
//   PortalPoints 12 f32 xyz. A portal's winding faces its first area (.proc order).
//   Nodes      24   f32 plane[4] (n.p + d), s32 children[2] (.proc semantics).
//   Batches    64   BatchHeader, below.
//   MirrorPositions 6  s16 xyz; position = q * area mirror scale + area mirror offset.
//   MirrorIndices   2  u16, per surface relative to its first mirror vertex, id's winding.
//   Entities        The entities whose models the areas draw (ProcMergedEntity), so the game's spawn
//                   of one never draws its model again: the count's 80-byte records, then their
//                   names. A record: u32 name offset, u32 model offset (bytes into the section, each
//                   NUL-terminated, packed after the records in record order, the name before the
//                   model), u32 flags (bit 0: partial, the entity's model keeps the surfaces the mask
//                   leaves out; bit 1: drawn, a rigid entity placed whole at its rest pose, which the
//                   game may move; bit 2: folded, merged whole and named by nothing, so the game links
//                   its collision model to the world entity and spawns no entity), u32 surface mask (bit i: the areas draw the model's surface i; all
//                   set for a whole merge), f32 origin[3], f32 axis rows[3][3], then for a drawn
//                   entity u32 its area, u32 its first surface, u32 its surface count (contiguous,
//                   in that area; zeros for a merged one), 4 zero bytes.
//   Layers          The switchable lights' layers (RENDERING_ARCHITECTURE.md 8.2): the count's 16-byte
//                   layer records (u32 first light, u32 light count, u32 class: 1 animated, 2
//                   switched, 3 sound, 4 zero), then 16-byte light records (u32 name offset into the
//                   section, f32 the colour it was baked with, rgb), then the names, NUL-terminated
//                   and packed in record order. A layer's lights are contiguous and in layer order.
//   Guis            The entity GUIs' surfaces (ProcGuiSurface): the count's 64-byte records (u32 name
//                   offset into the section, u32 the entity's GUI 1-3, f32 rows[4][3] from the GUI's
//                   640x480 to the entity's model, 8 zero bytes), then the entities' names,
//                   NUL-terminated and packed in record order.
//   Probes          The ambient probes (WorldProbeGrid, ENTITY_RENDERING.md E6); the count is the
//                   probes'. A 16-byte head (u32 grids: the area count, or 0 for a world without
//                   probes; u32 probes; u32 layer shares; 4 zero), then per area a 32-byte grid (f32
//                   origin[3], f32 spacing, u32 first probe, u32 probe count, u8 fallback rgb, 5
//                   zero), then 12-byte probes (u32 cell: x in bits 0-10, y 11-21, z 22-31, cells of
//                   'spacing' from the origin, strictly ascending within a grid; u8 rgb, 128 = 1.0;
//                   u8 layer share count; u32 first layer share), then 8-byte layer shares (u16
//                   layer, u8 rgb, 3 zero), contiguous per probe in probe order.
//   Packets         VIF packets; the count is the qword total.
//
// An area's surfaces and batches, and a surface's batches, are contiguous; surfaces are ordered by
// area, batches by surface. An area's surfaces cover its batches but its layer batches, which follow
// them, unless it keeps none: a section's world (assets/sections.h) keeps the surfaces and mirror of
// the areas it plays in only, and every area's batches.
static constexpr std::uint32_t kD3wdMagic = 0x44573344;
static constexpr std::uint16_t kD3wdVersion = 10;
static constexpr std::uint32_t kD3wdConverterVersion = 10;
static constexpr std::uint32_t kD3wdMaxLightmapPages = 256;
static constexpr std::size_t kD3wdHeaderBytes = 32;
static constexpr std::size_t kD3wdDirectoryRecordBytes = 16;
static constexpr std::size_t kD3wdPacketAlignment = 64;

enum class D3wdSection : std::uint8_t
{
    Strings,
    Materials,
    Areas,
    Surfaces,
    Portals,
    PortalPoints,
    Nodes,
    Batches,
    MirrorPositions,
    MirrorIndices,
    Entities,
    Layers,
    Guis,
    Probes,
    Packets,
    Count
};

static constexpr std::size_t kD3wdGuiRecordBytes = 64;

static constexpr std::size_t kD3wdProbeHeadBytes = 16;
static constexpr std::size_t kD3wdProbeGridBytes = 32;
static constexpr std::size_t kD3wdProbeBytes = 12;
static constexpr std::size_t kD3wdProbeShareBytes = 8;
// A probe's cell: x and y below 2048, z below 1024.
static constexpr std::uint32_t kD3wdProbeCellXY = 2048;
static constexpr std::uint32_t kD3wdProbeCellZ = 1024;

static constexpr std::size_t kD3wdLayerRecordBytes = 16;
static constexpr std::size_t kD3wdLayerLightRecordBytes = 16;

static constexpr std::size_t kD3wdEntityRecordBytes = 80;
static constexpr std::uint32_t kD3wdEntityPartial = 1U;
static constexpr std::uint32_t kD3wdEntityDrawn = 2U;
static constexpr std::uint32_t kD3wdEntityFolded = 4U;

static constexpr int kD3wdSectionCount = static_cast<int>(D3wdSection::Count);

// Batch header (64 bytes, plan section 6.2):
//   f32 bounds min[3], u32 flags, f32 bounds max[3], u32 vertex count, f32 position offset[3],
//   f32 position scale, u32 packet offset (bytes into Packets, qword aligned), u32 packet qwords,
//   u16 material, u16 lightmap page (0xFFFF none, else below the header's page count), u16 index
//   count, u16 area (the area whose batch range holds it).
//
// Flags: bits 0-3 vertex layout (0: WA), bit 4 indexed strips, bit 5 a layer batch, bits 16-31 its
// layer. A layer batch draws some of one base batch's triangles (in its area): the same positions
// under that batch's position offset and scale, so the GS finds the same depths, with the layer's
// lightmap UVs and colours. Every packet is, in order:
//   STCYCL 1,1
//   UNPACK V4-32 2 qwords at +0 (TOPS):  qw0 position offset xyz (f32), w index qwords Q (u32);
//                                        qw1 position scale, UV scale, UV offset s, t (f32)
//   UNPACK V4-16 unsigned Q at +2        strip index stream, four u16 entries per qword (indexed only)
//   STCYCL 4,1 (the fourth qword of each vertex is the program's: the projected STQ)
//   UNPACK V4-16 N at +2+Q    position s16 xyz, w the ADC flag 0x8000 (plain strips) or 0
//   UNPACK V4-16 N at +3+Q    UV s16 s, t (UV = q * UV scale + offset) and lightmap s, t (4.12
//                             fixed point of the page, 0 without a lightmap)
//   UNPACK V4-8 unsigned N at +4+Q  RGBA, 0x80 = 1.0 (lit batches: the light's chroma times the
//                                   chart's exposure, which the lightmap's intensity divides out)
//   ITOP N; NOPs to the qword
// with Q = ceil(I/4). The packet starts no program: the display list sends MSCAL with the next tag,
// so the packet stays valid wherever vu::Init places the program. A strip index entry is the
// vertex's qword offset in the input half (2 + Q + 4 * vertex) in bits 0-14 and the GS ADC flag in
// bit 15, set on the first two entries of each strip, which close no triangle: VU1 has no integer
// multiply or shift, so the program adds the entry to XTOP and writes the flag into XYZ2 as they
// stand. Entries past I repeat the first vertex with ADC set, so a program may walk whole qwords.
// Strip triangle k is (k, k+1, k+2) in id's winding for even k and (k+1, k, k+2) for odd k. Plain
// strips have no index stream: the N vertices are emitted in strip order with the same ADC rule
// in position w.
static constexpr std::uint32_t kBatchLayoutWorldLightmapped = 0;
static constexpr std::uint32_t kBatchLayoutMask = 0xF;
static constexpr std::uint32_t kBatchFlagIndexedStrips = 1U << 4;
static constexpr std::uint32_t kBatchFlagLayer = 1U << 5;
static constexpr std::uint32_t kBatchLayerShift = 16;
static constexpr std::uint16_t kBatchNoLightmap = 0xFFFF;
// BuildStrips and WalkStrips number vertices 0..127 with the ADC flag in bit 7; packets use bit 15.
static constexpr std::uint8_t kStripIndexAdc = 0x80;
static constexpr std::uint32_t kStripEntryAdc = 0x8000;
static constexpr std::int16_t kStripVertexAdc = -32768;

// VU1 data memory (ps2/renderer/vu1progs/vu_memory.vush, plan section 7.2): each input half is 306
// qwords, of which the last 11 receive the batch's state from the display list (the lightmap
// page's A+D packet, the material's, and the drawing tags), so a batch, its last write included,
// fits 295; WA vertices take 4 qwords and the indexed layout stops at 72 unique vertices.
static constexpr int kWorldInputHalfQwords = 306;
static constexpr int kWorldHeaderQwords = 2;
static constexpr int kWorldVertexQwords = 4;
static constexpr int kWorldBatchStateQwords = 11;
static constexpr int kWorldBatchQwords = kWorldInputHalfQwords - kWorldBatchStateQwords;
static constexpr int kWorldMaxIndexedVertices = 72;
static constexpr int kWorldMaxStripIndices = 255;

struct WorldBounds
{
    std::array<float, 3> min = {};
    std::array<float, 3> max = {};
};

struct WorldArea
{
    WorldBounds bounds;
    std::uint32_t firstSurface = 0;
    std::uint32_t surfaceCount = 0;
    std::array<float, 3> mirrorOffset = {};
    float mirrorScale = 1.0f;
    std::uint32_t firstBatch = 0;
    std::uint32_t batchCount = 0;
    // The last batches of the range: the layers' (kBatchFlagLayer).
    std::uint32_t layerBatchCount = 0;
};

struct WorldSurface
{
    WorldBounds bounds;
    std::uint32_t material = 0;
    std::uint32_t area = 0;
    std::uint32_t firstBatch = 0;
    std::uint32_t batchCount = 0;
    std::uint32_t firstVertex = 0;
    std::uint32_t vertexCount = 0;
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
};

struct WorldPortal
{
    std::uint32_t firstPoint = 0;
    std::uint32_t pointCount = 0;
    std::uint32_t areas[2] = {};
};

struct WorldNode
{
    std::array<float, 4> plane = {};
    std::int32_t children[2] = {};
};

struct WorldBatch
{
    WorldBounds bounds;
    std::uint32_t flags = 0;
    std::uint32_t vertexCount = 0;
    std::array<float, 3> positionOffset = {};
    float positionScale = 1.0f;
    std::uint32_t packetOffset = 0;
    std::uint32_t packetQwords = 0;
    std::uint16_t material = 0;
    std::uint16_t lightmapPage = kBatchNoLightmap;
    std::uint16_t indexCount = 0;
};

// A layer as the D3WD names it: its lights' names, the colour each was baked with, and its class
// (assets::LightClass: 1 animated, 2 switched, 3 sound).
struct WorldLightLayer
{
    std::uint32_t lightClass = 2;
    std::vector<std::string> lights;
    std::vector<std::array<float, 3>> colors;
};

// A switch group's share of a probe's light (its layer's level scales it).
struct WorldProbeShare
{
    std::uint16_t layer = 0;
    std::array<std::uint8_t, 3> color = {};
};

// An ambient probe: the light a body receives at its cell's corner, 128 = 1.0 (as an entity's
// vertex colour multiplies its diffuse), from the static lights, and its switch groups' shares.
struct WorldProbe
{
    std::array<std::uint16_t, 3> cell = {};
    std::array<std::uint8_t, 3> color = {};
    std::vector<WorldProbeShare> layers;
};

// An area's probes: cell (x, y, z) stands at origin + spacing x (x, y, z); probes sorted by cell
// (z, then y, then x), only where an entity can be. 'fallback' lights an entity in an area without
// probes.
struct WorldProbeGrid
{
    std::array<float, 3> origin = {};
    float spacing = 64.0f;
    std::array<std::uint8_t, 3> fallback = { 128, 128, 128 };
    std::vector<WorldProbe> probes;
};

// The key a probe's cell sorts and is found by.
inline std::uint32_t ProbeCellKey(const std::array<std::uint16_t, 3> & cell)
{
    return static_cast<std::uint32_t>(cell[0]) | static_cast<std::uint32_t>(cell[1]) << 11 | static_cast<std::uint32_t>(cell[2]) << 22;
}

struct World
{
    // A name may appear more than once, once per parm set its surfaces draw with.
    std::vector<std::string> materials;
    // Each material's parms (the cook's; not in the file, which ReadD3wd leaves empty).
    std::vector<ShaderParms> materialParms;
    std::vector<WorldArea> areas;
    std::vector<WorldSurface> surfaces;
    std::vector<WorldPortal> portals;
    std::vector<std::array<float, 3>> portalPoints;
    std::vector<WorldNode> nodes;
    std::vector<WorldBatch> batches;
    std::vector<std::array<std::int16_t, 3>> mirrorPositions;
    std::vector<std::uint16_t> mirrorIndices;
    std::vector<std::uint8_t> packets;
    std::uint32_t lightmapPages = 0;
    std::vector<ProcMergedEntity> entities;
    std::vector<WorldLightLayer> layers;
    std::vector<ProcGuiSurface> guiSurfaces;
    // One grid per area, or none (a world baked without probes).
    std::vector<WorldProbeGrid> probes;
};

enum class WorldTopology : std::uint8_t
{
    // Unique vertices plus a strip index stream (the plan's default).
    IndexedStrips,
    // Vertices repeated in strip order, for the VU1 cost comparison of gate R1.
    Strips
};

struct WorldMaterialColor
{
    std::string material;
    std::array<float, 3> color = {};
};

// A lit area surface (assets/lightmap.h bakes them): vertices split where charts meet, with the
// lightmap UV in [0, 1] of its page and the vertex colour (1.0 is 0x80), and each triangle's page.
struct WorldLitVertex
{
    std::array<float, 3> position = {};
    std::array<float, 2> uv = {};
    std::array<float, 3> normal = {};
    std::array<float, 2> lightmapUv = {};
    std::array<float, 3> color = { 1.0f, 1.0f, 1.0f };
};

// A layer's light on a lit surface, beside its vertices: each vertex's UV on the layer's page and
// its colour (the layer's chroma times its chart's exposure, or the whole light for a surface lit per
// vertex), and per triangle the layer's page, kBatchNoLightmap (lit per vertex) or
// kLayerUntouched (the layer does not reach it).
struct WorldLitLayer
{
    std::uint16_t layer = 0;
    std::vector<std::array<float, 2>> lightmapUv;
    std::vector<std::array<float, 3>> color;
    std::vector<std::uint16_t> pages;
};

static constexpr std::uint16_t kLayerUntouched = 0xFFFE;

struct WorldLitSurface
{
    std::vector<WorldLitVertex> vertices;
    std::vector<std::uint32_t> indices;
    // Per triangle (indices / 3): the page, or kBatchNoLightmap for a surface lights do not reach.
    std::vector<std::uint16_t> pages;
    std::vector<WorldLitLayer> layers;
};


// Per area model, per surface in .proc order.
struct WorldLighting
{
    std::vector<std::vector<WorldLitSurface> > areas;
    std::uint32_t pages = 0;
    std::vector<WorldLightLayer> layers;
    // The areas' ambient probes (BakeProbes), empty when not baked.
    std::vector<WorldProbeGrid> probes;
};

// Without lighting the vertex colour is the material's base colour shaded by one fixed direction:
// base * (ambient + (1 - ambient) * max(0, N.L)).
struct WorldPolicy
{
    WorldTopology topology = WorldTopology::IndexedStrips;
    std::array<float, 3> light = { 0.0f, 0.0f, 1.0f };
    float ambient = 0.5f;
    std::array<float, 3> defaultColor = { 0.5f, 0.5f, 0.5f };
    std::vector<WorldMaterialColor> colors;
    // Materials without a colour vary around the default by up to this fraction per channel, from a
    // hash of their name (0 keeps every one at the default).
    float tint = 0.0f;
    // Materials the world names though no surface draws them (its in-world GUIs' images and
    // materials), so the map's D3TX cooks them, at the world's parms (numbered among the rest by name).
    std::vector<std::string> extraMaterials;
    // The colour a material's diffuse stage multiplies its texture by under 'parms' (its colour
    // registers), folded into the vertex colours; unset is white.
    std::function<std::array<float, 3>(const std::string & material, const ShaderParms & parms)> stageColor;
};

struct WorldCookStats
{
    std::size_t triangles = 0;
    std::size_t batches = 0;
    // Vertices the VU transforms (unique per batch) and emits (strip order).
    std::size_t transformedVertices = 0;
    std::size_t emittedVertices = 0;
    std::size_t strips = 0;
    std::size_t packetBytes = 0;
    std::size_t skippedModels = 0;
    float maxPositionError = 0.0f;
    float maxUvError = 0.0f;
    std::size_t litBatches = 0;
    // The layers' batches, their packets' bytes and per layer the batches.
    std::size_t layerBatches = 0;
    std::size_t layerPacketBytes = 0;
    std::vector<std::size_t> batchesPerLayer;
};

// Cooks every area model of 'proc'. Other models (entity brush models) are counted and skipped.
// With 'lighting' (one surface list per area, matching the proc's), the area surfaces come from it:
// batches never mix lightmap pages, and carry their page.
bool CookWorld(const ProcFile & proc, const WorldPolicy & policy, World & output, WorldCookStats & stats, std::string & error,
               const WorldLighting * lighting = nullptr);

bool WriteD3wd(const World & world, std::vector<std::uint8_t> & file, std::string & error);

// Validates the header, directory, checksums, record ranges and every cross reference, including
// each batch packet's VIFcodes against its header.
bool ReadD3wd(std::span<const std::uint8_t> file, World & world, std::string & error);

// Greedy strips over triangles of local vertex indices (< 128), wound as id's. Returns the index
// stream (ADC on each strip's first two entries) and the strip count.
std::vector<std::uint8_t> BuildStrips(std::span<const std::array<std::uint8_t, 3>> triangles, std::size_t & strips);

// The triangles an index stream draws, in id's winding.
std::vector<std::array<std::uint8_t, 3>> WalkStrips(std::span<const std::uint8_t> stream);

} // namespace assets
