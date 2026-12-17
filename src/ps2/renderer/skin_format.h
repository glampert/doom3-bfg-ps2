// ================================================================================================
// File: skin_format.h
// Brief: Validate a cooked D3SK skinned mesh in place and expose its records: an md5 mesh cut into
// batches that one VU1 input half holds with their joint palette, quantized at cook time
// (docs/plans/ENTITY_RENDERING.md, E2). A malformed or tampered file is refused at load.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"
#include "ps2/renderer/world_format.h"

#include <cstddef>
#include <cstdint>

namespace ps2::renderer::skin
{

// The layout is written by src/tools/assets/skin.cpp.
//
// Header (32 bytes): u32 magic 'D3SK', version, converter version, file bytes, the model's joint
// count, surfaces, batches, palette entries. Directory: per section (strings, surfaces, batches,
// palette, packets, vertex numbers, bump surfaces, bump fits, bump palettes) its offset, bytes, record
// count and FNV-1a, 16 bytes each. The vertex numbers (v3) give each batch vertex's index in id's
// surface (deformInfo's output vertices, which an overlay's vertexNum names), u16 each, the batches'
// in order. The bump sections (v4, docs/plans/BUMP_MAPPING.md) hold each bumped surface's relit
// palette: its record, a fit per batch and 256 entries. Sections start 16-byte aligned, the packets
// 64-byte aligned (the DMA REFs them in place); zero bytes pad.
//
// A batch in its VU1 input half (qwords relative to TOPS):
//   0-1        header: position offset (xyz), entry qwords (int); position scale, UV scale, UV offset
//   2-         entries, four a qword: each its vertex's qword address, kEntryAdc on the two corners
//              that open a triangle; padding repeats the first vertex with ADC
//   then       vertices, kVertexQwords each: position (s16 xyz) and weight 0, UV (s16 st) and weights
//              1 and 2, the four joints' palette offsets (bytes, slot x 3), one free qword; weights in
//              1/4096 (itof12), the fourth 1 less the other three
//   then       the palette, written by the EE per draw: kPaletteJointQwords a joint, the rows of
//              its skinning matrix (the entity's joint x the inverted default pose, idJointMat)
static constexpr std::uint32_t kMagic = 0x4B533344; // 'D3SK'
static constexpr std::uint32_t kVersion = 4;
static constexpr std::uint32_t kConverterVersion = 2;
static constexpr std::uint32_t kHeaderBytes = 32;
static constexpr std::uint32_t kSectionCount = 9;
static constexpr std::uint32_t kDirectoryBytes = kHeaderBytes + kSectionCount * 16U;
static constexpr std::uint32_t kPacketAlignment = 64;
static constexpr std::uint32_t kMaxFileBytes = 4U * 1024U * 1024U;

static constexpr std::uint32_t kMaxJoints = 256;      // vertices name joints by byte
static constexpr std::uint32_t kMaxBatchVertices = 40;
static constexpr std::uint32_t kMaxPaletteJoints = 16;
static constexpr std::uint32_t kPaletteJointQwords = 3;
static constexpr std::uint32_t kWeightOne = 4096;     // a weight of 1.0
static constexpr std::uint32_t kHeaderQwords = world::kHeaderQwords;
static constexpr std::uint32_t kVertexQwords = world::kVertexQwords;
static constexpr std::uint32_t kBatchQwords = world::kBatchQwords;
static constexpr std::uint32_t kEntryAdc = world::kEntryAdc;
static constexpr std::uint32_t kBumpPaletteEntries = 256;
static constexpr std::uint32_t kMaxBumpLayers = 16;
static constexpr std::uint32_t kMaxBumpExtent = 512;

enum class Section : std::uint32_t
{
    Strings,
    Surfaces,
    Batches,
    Palette,
    Packets,
    VertexNumbers,
    BumpSurfaces,
    BumpFits,
    BumpPalettes
};

// A surface's flags: its UVs are id's eyeball deform's, baked at the bind pose (its material's
// 'deform eyeBall' draws it as it is).
static constexpr std::uint16_t kSurfaceEyeball = 1;
// A surface drawn with a relit palette: it has a bump record, and its batches' fits.
static constexpr std::uint16_t kSurfaceBumped = 2;
// A bumped surface's batch: its record's 'pad' holds this flag and its light slot, the palette slot of
// the joint whose rotation turns the light for the whole batch.
static constexpr std::uint16_t kBatchBumped = 0x8000;
static constexpr std::uint16_t kBatchLightSlotMask = 0x000F;

// Records exactly as the file holds them (little-endian, like the EE).
struct SurfaceRecord
{
    std::uint32_t materialOffset; // into the strings, NUL-terminated
    std::uint16_t mesh;           // the md5 mesh it cooks (idRenderModelMD5's mesh and surface id)
    std::uint16_t flags;          // kSurface*
    std::uint32_t firstBatch;
    std::uint32_t batchCount;
};

struct BatchRecord
{
    std::uint32_t packetOffset; // into the packets section, 16-byte aligned
    std::uint16_t packetQwords;
    std::uint8_t vertexCount;
    std::uint8_t paletteCount;
    std::uint16_t entryCount;
    std::uint16_t pad;          // 0, or a bumped surface's: kBatchBumped | its light slot
    std::uint32_t firstPalette; // into the palette: the model joints of its slots
    float positionOffset[3];
    float positionScale;
    float uvOffset[2];
    float uvScale;
    std::uint32_t firstVertex; // into the vertex numbers: id's index of each of its vertices
};

// A bumped surface: its fits (one per batch, from 'firstFit', in its batches' order), its layers (each
// a D3TX index texture of 'width' x 'height' texels), its palette the same index in the palettes.
struct BumpSurfaceRecord
{
    std::uint32_t surface; // the surface record's index, ascending
    std::uint32_t firstFit;
    std::uint16_t layers;
    std::uint16_t width;
    std::uint16_t height;
    std::uint16_t pad;
};

// A batch's fit: the orthogonal matrix (row-major, reflections allowed) that takes its bind-pose normals
// onto its layer's, which the light goes through backwards: L_layer = matrix x L_bind.
struct BumpFitRecord
{
    float matrix[9];
    std::uint32_t layer;
};

// A palette entry: the unit normal it stands for, times 127 (x, y, z), then 0.
struct BumpEntry
{
    std::int8_t normal[3];
    std::uint8_t pad;
};

static_assert(sizeof(SurfaceRecord) == 16, "D3SK surface record layout");
static_assert(sizeof(BatchRecord) == 48, "D3SK batch record layout");
static_assert(sizeof(BumpSurfaceRecord) == 16 && sizeof(BumpFitRecord) == 40 && sizeof(BumpEntry) == 4, "D3SK bump record layout");

// The qword address of a batch's palette in its input half: after the header, its entries and its
// vertices.
constexpr std::uint32_t PaletteBase(const BatchRecord & batch)
{
    return kHeaderQwords + (static_cast<std::uint32_t>(batch.entryCount) + 3U) / 4U + kVertexQwords * batch.vertexCount;
}

// The words of a batch's packet before its vertices' joint bytes (four a vertex, the heaviest
// weight's palette offset first): STCYCL and the header's unpack with its 8 words, the entries' unpack
// and words, STCYCL, the positions' and UVs' unpacks and words, and the joints' unpack.
constexpr std::uint32_t PacketJointWords(const BatchRecord & batch)
{
    return 10U + 1U + 2U * ((static_cast<std::uint32_t>(batch.entryCount) + 3U) / 4U) + 2U + 2U * batch.vertexCount + 1U + 2U * batch.vertexCount + 1U;
}

struct Sections
{
    std::uint32_t jointCount = 0;
    std::uint32_t surfaceCount = 0;
    std::uint32_t batchCount = 0;
    std::uint32_t paletteCount = 0;
    std::uint32_t packetBytes = 0;
    const char * strings = nullptr;
    std::uint32_t stringBytes = 0;
    const SurfaceRecord * surfaces = nullptr;
    const BatchRecord * batches = nullptr;
    const std::uint8_t * palette = nullptr;
    const std::uint8_t * packets = nullptr;
    const std::uint16_t * vertexNumbers = nullptr;
    std::uint32_t vertexNumberCount = 0;
    const BumpSurfaceRecord * bumpSurfaces = nullptr;
    std::uint32_t bumpSurfaceCount = 0;
    const BumpFitRecord * bumpFits = nullptr;
    std::uint32_t bumpFitCount = 0;
    const BumpEntry * bumpPalettes = nullptr; // kBumpPaletteEntries per bump surface
};

// Validates 'file' (16-byte aligned, 'bytes' long) whole: header, directory, checksums, records, and
// every batch's packet VIFcode for VIFcode. Null on success with 'output' filled; otherwise the
// reason, with 'output' cleared.
PS2_COLD_FUNC const char * Validate(const std::uint8_t * file, std::uint32_t bytes, Sections & output);

} // namespace ps2::renderer::skin
