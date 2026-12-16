// ================================================================================================
// File: world_format.h
// Brief: Validate a cooked D3WD world file in place and expose its sections as record arrays, so a
// malformed or tampered file is refused at load and the batch packets the display list REFs are
// known to fit one VU1 input half. The packets come last in the file: a streamed world validates the
// part before them at load and each area's packets as they arrive.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"
#include <cstddef>
#include <cstdint>

namespace ps2::renderer::world
{

// The layout is defined by src/tools/assets/world.h, which writes it.
static constexpr std::uint32_t kMagic = 0x44573344;
static constexpr std::uint32_t kVersion = 11;
static constexpr std::uint32_t kConverterVersion = 10;
static constexpr std::uint32_t kHeaderBytes = 32;
static constexpr std::uint32_t kSectionCount = 15;
static constexpr std::uint32_t kDirectoryBytes = kHeaderBytes + kSectionCount * 16U;
static constexpr std::uint32_t kPacketAlignment = 64;
static constexpr std::uint32_t kMaxFileBytes = 16U * 1024U * 1024U;

static constexpr std::uint32_t kLayoutMask = 0xFU;
static constexpr std::uint32_t kLayoutWorldLightmapped = 0;
static constexpr std::uint32_t kFlagIndexedStrips = 1U << 4;
// A layer batch (the last ones of its area's range): some of a base batch's triangles on its
// positions, lit by the layer in bits 16-31.
static constexpr std::uint32_t kFlagLayer = 1U << 5;
static constexpr std::uint32_t kLayerShift = 16;
static constexpr std::uint32_t kNoLightmap = 0xFFFFU;
static constexpr std::uint32_t kMaxLightmapPages = 256;
static constexpr std::uint32_t kEntryAdc = 0x8000U;

// VU1 data memory (vu1progs/vu_memory.vush, checked in world.cpp against the world programs'
// generated layouts): a batch, its last write included, fits one input half.
static constexpr std::uint32_t kInputHalfQwords = 306;
// The half's last 11 qwords receive the batch's state (DisplayList::DrawBatch): the lightmap page's
// A+D packet, the material's, and the drawing tags.
static constexpr std::uint32_t kBatchStateQwords = 11;
static constexpr std::uint32_t kBatchQwords = kInputHalfQwords - kBatchStateQwords;
static constexpr std::uint32_t kHeaderQwords = 2;
static constexpr std::uint32_t kVertexQwords = 4;
static constexpr std::uint32_t kMaxIndexedVertices = 72;

enum class Section : std::uint32_t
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
    Packets
};

// Records exactly as the file holds them (little-endian, like the EE).
struct MaterialRecord
{
    std::uint32_t nameOffset;
    std::uint32_t nameBytes;
};

struct AreaRecord
{
    float boundsMin[3];
    std::uint32_t firstSurface;
    float boundsMax[3];
    std::uint32_t surfaceCount;
    float mirrorOffset[3];
    float mirrorScale;
    std::uint32_t firstBatch;
    std::uint32_t batchCount;
    std::uint32_t packetChecksum; // FNV-1a of the area's packets (AreaPacketRange)
    std::uint32_t layerBatchCount; // the last batches of the range: the layers'
};

struct SurfaceRecord
{
    float boundsMin[3];
    std::uint32_t material;
    float boundsMax[3];
    std::uint32_t area;
    std::uint32_t firstBatch;
    std::uint32_t batchCount;
    std::uint32_t firstVertex;
    std::uint32_t vertexCount;
    std::uint32_t firstIndex;
    std::uint32_t indexCount;
    std::uint32_t reserved[2];
};

struct PortalRecord
{
    std::uint32_t firstPoint;
    std::uint32_t pointCount;
    std::uint32_t areas[2];
};

struct NodeRecord
{
    float plane[4];
    std::int32_t children[2];
};

struct BatchRecord
{
    float boundsMin[3];
    std::uint32_t flags;
    float boundsMax[3];
    std::uint32_t vertexCount;
    float positionOffset[3];
    float positionScale;
    std::uint32_t packetOffset; // bytes into the packet section, qword aligned
    std::uint32_t packetQwords;
    std::uint16_t material;
    std::uint16_t lightmapPage;
    std::uint16_t indexCount;
    std::uint16_t area; // the area whose batch range holds it
};

// An entity whose model the areas draw: when the game spawns it, its model must not draw again (the
// surfaces in 'surfaces'; a partial merge's model keeps the rest). A drawn one is a rigid entity
// placed whole at its rest pose in surfaces of its own, which the game may move.
struct EntityRecord
{
    std::uint32_t nameOffset;  // bytes into the Entities section, NUL-terminated
    std::uint32_t modelOffset;
    std::uint32_t flags;       // kEntityPartial, kEntityDrawn, kEntityFolded
    std::uint32_t surfaces;    // bit i: the areas draw the model's surface i
    float origin[3];
    float axis[3][3];          // rows: a model point p lands at origin + p[i] * axis[i]
    std::uint32_t area;        // drawn: its area, and its surfaces there; zero otherwise
    std::uint32_t firstSurface;
    std::uint32_t surfaceCount;
    std::uint32_t reserved;
};

// A layer of switchable lights (RENDERING_ARCHITECTURE.md 8.2): its lights' records, contiguous.
struct LayerRecord
{
    std::uint32_t firstLight;
    std::uint32_t lightCount;
    std::uint32_t lightClass; // 1 animated, 2 switched, 3 sound
    std::uint32_t reserved;
};

// A layer's light: its name (bytes into the Layers section, NUL-terminated) and the colour it was
// baked with, which its current colour scales.
struct LayerLightRecord
{
    std::uint32_t nameOffset;
    float color[3];
};

// An entity GUI's surface: the entity (by name, bytes into the Guis section), which of its GUIs
// (1-3: renderEntity_t::gui[gui - 1]) and the rows taking the GUI's 640x480 to its model
// (R_SurfaceToTextureAxis): a GUI point (x, y) lands at x * rows[0] + y * rows[1] + rows[3].
struct GuiRecord
{
    std::uint32_t nameOffset;
    std::uint32_t gui;
    float rows[4][3];
    std::uint32_t reserved[2];
};

// The ambient probes (ENTITY_RENDERING.md E6): per area a grid, cell (x, y, z) at origin + spacing x
// (x, y, z), its probes sorted by cell key (x in bits 0-10, y 11-21, z 22-31) and each probe's light
// (RGB, 128 = 1.0, the static lights') and its layers' shares, which a layer's level scales.
struct ProbeGridRecord
{
    float origin[3];
    float spacing;
    std::uint32_t firstProbe;
    std::uint32_t probeCount;
    std::uint8_t fallback[3]; // the light of an entity in an area without probes
    std::uint8_t reserved[5];
};

struct ProbeRecord
{
    std::uint32_t cell;
    std::uint8_t color[3];
    std::uint8_t shareCount;
    std::uint32_t firstShare;
    // The static lights' dominant direction toward them (unit times 127, D3WD v11) and its strength (0-255).
    std::int8_t direction[3];
    std::uint8_t strength;
};

struct ProbeShareRecord
{
    std::uint16_t layer;
    std::uint8_t color[3];
    std::uint8_t reserved[3];
};

static constexpr std::uint32_t kProbeCellXBits = 11;
static constexpr std::uint32_t kProbeCellYBits = 11;
static constexpr std::uint32_t kProbeCellXYLimit = 2048;
static constexpr std::uint32_t kProbeCellZLimit = 1024;

static constexpr std::uint32_t kEntityPartial = 1U;
static constexpr std::uint32_t kEntityDrawn = 2U;
// Merged whole and named by nothing: the game keeps only its collision, on the world entity.
static constexpr std::uint32_t kEntityFolded = 4U;

static_assert(sizeof(MaterialRecord) == 8  && sizeof(AreaRecord)   == 64 &&
              sizeof(SurfaceRecord)  == 64 && sizeof(PortalRecord) == 16 &&
              sizeof(NodeRecord)     == 24 && sizeof(BatchRecord)  == 64 &&
              sizeof(EntityRecord)   == 80 && sizeof(LayerRecord)  == 16 &&
              sizeof(LayerLightRecord) == 16 && sizeof(GuiRecord) == 64 &&
              sizeof(ProbeGridRecord) == 32 && sizeof(ProbeRecord) == 16 && sizeof(ProbeShareRecord) == 8);

// Views into a validated file. Names are NUL-terminated inside 'strings'.
struct Sections
{
    const char * strings;
    const MaterialRecord * materials;
    const AreaRecord * areas;
    const SurfaceRecord * surfaces;
    const PortalRecord * portals;
    const float * portalPoints; // xyz per point
    const NodeRecord * nodes;
    const BatchRecord * batches;
    const std::int16_t * mirrorPositions; // xyz per vertex
    const std::uint16_t * mirrorIndices;
    // The whole packet section (Validate), or null when it stays in the file (ValidateResident).
    const std::uint8_t * packets;
    // The merged entities; their names lie in the same section, after the records.
    const EntityRecord * entities;
    const char * entityNames;
    // The light layers, their lights, and the section their names lie in.
    const LayerRecord * layers;
    const LayerLightRecord * layerLights;
    const char * layerNames;
    // The entity GUIs' surfaces, their names in the same section after the records.
    const GuiRecord * guis;
    const char * guiNames;
    // The probes: a grid per area (null for a world without probes), the probes and their shares.
    const ProbeGridRecord * probeGrids;
    const ProbeRecord * probes;
    const ProbeShareRecord * probeShares;
    std::uint32_t materialCount;
    std::uint32_t areaCount;
    std::uint32_t surfaceCount;
    std::uint32_t portalCount;
    std::uint32_t portalPointCount;
    std::uint32_t nodeCount;
    std::uint32_t batchCount;
    std::uint32_t mirrorVertexCount;
    std::uint32_t mirrorIndexCount;
    std::uint32_t packetBytes;
    // Where the packet section starts in the file: the bytes before it are the resident part.
    std::uint32_t packetsOffset;
    std::uint32_t entityCount;
    std::uint32_t layerCount;
    std::uint32_t layerLightCount;
    std::uint32_t guiCount;
    std::uint32_t probeCount;
    std::uint32_t probeShareCount;
    // The map's D3TX holds this many Light8 pages; a batch names one or kNoLightmap.
    std::uint32_t lightmapPages;
};

// An area's packets: its batches' packets, contiguous in batch order, from 'start' bytes into the
// packet section ('bytes' 0 for an area without batches).
struct PacketRange
{
    std::uint32_t start;
    std::uint32_t bytes;
};

PacketRange AreaPacketRange(const Sections & sections, std::uint32_t area);

// The resident part's size from the first kDirectoryBytes of a file of 'fileBytes': the packet
// section's offset, or 0 when the directory cannot be a world's (ValidateResident says why).
PS2_COLD_FUNC std::uint32_t ResidentBytes(const std::uint8_t * directory, std::uint32_t fileBytes);

// Validates the header, directory, checksums, every record range and cross reference and each
// batch packet's VIFcodes against its header. 'file' must be 16-byte aligned (64 for the packets
// to be REF'd in place). Returns null when valid, else what was wrong.
PS2_COLD_FUNC const char * Validate(const std::uint8_t * file, std::uint32_t bytes, Sections & output);

// The same for the first 'residentBytes' of a file of 'fileBytes' (ResidentBytes): everything but
// the packets' contents, which ValidateAreaPackets checks as each area's arrive. 'packets' is null.
PS2_COLD_FUNC const char * ValidateResident(const std::uint8_t * file, std::uint32_t residentBytes, std::uint32_t fileBytes,
                                            Sections & output);

// Area 'area''s packets (AreaPacketRange's bytes at 'packets', 16-byte aligned) against the area's
// checksum and each of its batch headers; null when valid.
PS2_COLD_FUNC const char * ValidateAreaPackets(const Sections & sections, std::uint32_t area, const std::uint8_t * packets);

} // namespace ps2::renderer::world
