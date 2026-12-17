// ================================================================================================
// File: texture_format.h
// Brief: Validate a cooked GSTX v2 texture in place (its GS memory image, upload stream and register
// templates) and relocate the registers to an allocation, so a file the GS would misread or hang
// on is refused at load and an upload needs no work per texel.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"
#include <cstddef>
#include <cstdint>

namespace ps2::renderer::tex
{

// The layout is defined by src/tools/assets/gstx_v2.h, which writes it.
static constexpr std::uint32_t kImageMagic = 0x58545347;
static constexpr std::uint32_t kImageVersion = 2;
static constexpr std::uint32_t kImageHeaderBytes = 96;
static constexpr std::uint32_t kImageMaxExtent = 512;
static constexpr std::uint32_t kImageMaxLevels = 7;
static constexpr std::uint32_t kImageMaxBlocks = 2048;
static constexpr std::uint32_t kImageMaxRectangles = 7;
static constexpr std::uint32_t kImageTagQwordsPerRectangle = 5;
static constexpr std::uint32_t kImageMaxFileBytes = kImageHeaderBytes + 16U * (kImageMaxRectangles * kImageTagQwordsPerRectangle + kImageMaxBlocks * 16U);

static constexpr std::uint8_t kPsmCt32 = 0x00;
static constexpr std::uint8_t kPsmCt16 = 0x02;
static constexpr std::uint8_t kPsmT8 = 0x13;
static constexpr std::uint8_t kPsmT4 = 0x14;

enum class ImageUsage : std::uint8_t
{
    Diffuse,
    Default,
    Light,
    Sphere,
    Lightmap,
    Count
};

// A validated file. The stream points into it: the BITBLTBUF the uploader writes, then a REF of
// 'streamQwords' from 'stream', recreate the image at the allocation.
struct Image
{
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t levels;
    std::uint32_t blocks;
    std::uint32_t streamQwords;
    std::uint8_t psm;
    ImageUsage usage;
    std::uint64_t tex0;
    std::uint64_t tex1;
    std::uint64_t miptbp1;
    std::uint64_t miptbp2;
    std::uint64_t clamp;
    const std::uint8_t * stream;
};

// Null when the file is valid; it must stay alive and 16-byte aligned. The stream's checksum is
// checked only in assertion builds (corrupt texels cannot hang the GIF; every tag is checked).
PS2_COLD_FUNC const char * ValidateImage(const std::uint8_t * file, std::uint32_t bytes, Image & output);

// A map's texture package (D3TX v11, src/tools/assets/texture_pack.h), validated in place: the
// material, pass, texture, lightmap page, expression node, table value, sky and bump tables, then
// each texture validated as an Image. 64-byte aligned like the D3WD.
static constexpr std::uint32_t kPackMagic = 0x58543344;
static constexpr std::uint32_t kPackVersion = 11;
static constexpr std::uint32_t kPackConverterVersion = 10;
static constexpr std::uint32_t kPackHeaderBytes = 56;
static constexpr std::uint32_t kPackMaterialBytes = 16;
static constexpr std::uint32_t kPackPassBytes = 40;
static constexpr std::uint32_t kPackTextureBytes = 16;
static constexpr std::uint32_t kPackPageBytes = 4;
static constexpr std::uint32_t kPackNodeBytes = 12;
static constexpr std::uint32_t kPackValueBytes = 4;
static constexpr std::uint32_t kPackSkyBytes = 32;
static constexpr std::uint32_t kPackBumpBytes = 16;
static constexpr std::uint32_t kPackMaxBumps = 1024;
static constexpr std::uint32_t kPackMaxBumpLayers = 16;
static constexpr std::uint32_t kPackMaxSkies = 1;
static constexpr std::uint32_t kPackSkyFaces = 6;
static constexpr std::uint32_t kPackAlignment = 64;
static constexpr std::uint32_t kPackMaxMaterials = 4096;
static constexpr std::uint32_t kPackMaxTextures = 4096;
static constexpr std::uint32_t kPackMaxPasses = 4096;
static constexpr std::uint32_t kPackMaxPassesPerMaterial = 32;
static constexpr std::uint32_t kPackMaxNodes = 16384;
static constexpr std::uint32_t kPackMaxNodesPerPass = 64;
static constexpr std::uint32_t kPackMaxValues = 16384;
// A sanity bound: the file streams, only its tables are resident (world_textures.cpp).
static constexpr std::uint32_t kPackMaxFileBytes = 64U * 1024U * 1024U;
static constexpr std::uint32_t kPackNoTexture = 0xFFFFFFFFU;
// Translucent without a diffuse stage: the textured pass leaves it to the material's own stages.
static constexpr std::uint32_t kPackHidden = 0xFFFFFFFEU;
// A sky surface: the textured pass writes its depth alone, and the sky box behind shows through.
static constexpr std::uint32_t kPackSky = 0xFFFFFFFDU;
static constexpr std::uint32_t kPackFlagAlphaTest = 1U;
// A Light8 page: usage Lightmap, named by the page table, never by a material.
static constexpr std::uint32_t kPackFlagLightmap = 2U;
// A projected light's image: usage Lightmap too, its intensity in the CLUT's alpha and a black border,
// named only by its light material, which has no passes and no alpha test.
static constexpr std::uint32_t kPackFlagProjector = 4U;
// A bumped surface's index texture (docs/plans/BUMP_MAPPING.md): PSMT8, named only by a bump record.
static constexpr std::uint32_t kPackFlagBumpIndex = 8U;
// Either Light8 kind, which no pass or sky draws.
static constexpr std::uint32_t kPackFlagsLight8 = kPackFlagLightmap | kPackFlagProjector;
static constexpr std::uint32_t kPackMaxPages = 256;
static constexpr std::uint8_t kPackMaxAlphaRef = 0x80;
// A pass's blend: its colour times its texture added to the frame; the frame times the texture's
// alpha (a translucent material's multiply stages, their image's luminance in the alpha); the two
// mixed by the texture's alpha; or the frame darkened by it, Cd - Cd x As (id's GL_ZERO,
// GL_ONE_MINUS_SRC_COLOR with the image's luminance in the alpha, or GL_ONE_MINUS_SRC_ALPHA), which
// leaves the frame as it was where the alpha fades to zero (a decal's fade).
static constexpr std::uint8_t kPackBlendAdd = 1;
static constexpr std::uint8_t kPackBlendMultiply = 2;
static constexpr std::uint8_t kPackBlendAlpha = 3;
static constexpr std::uint8_t kPackBlendDarken = 4;
// The pass draws with the batch's vertex colours (the cook's light per vertex), not its colour: a
// translucent material's diffuse stage, which id lights over the surface below.
static constexpr std::uint8_t kPackPassVertexColor = 1;
// The pass's UVs go through its texture matrix, which only the in-world GUIs apply: area batches,
// whose UVs are cooked into their packets, never draw it.
static constexpr std::uint8_t kPackPassMatrix = 2;
// A translucent material's pass whose quads id's sprite or tube deform rebuilds each view: only a
// model draws it (the EE builds the quads), its Parm nodes the entity's shaderParms.
static constexpr std::uint8_t kPackPassSprite = 4;
static constexpr std::uint8_t kPackPassTube = 8;
// A darken pass whose image's alpha is its own (GL_ONE_MINUS_SRC_ALPHA): a decal's fade reaches it
// through its vertices' alpha; without it, through their colour's luminance, as id's src_color.
static constexpr std::uint8_t kPackPassFadeAlpha = 16;
// A darken or multiply pass of one colour channel (1 red, 2 green, 3 blue in these bits; 0 all three):
// id's GL_ONE_MINUS_SRC_COLOR (blood) or GL_DST_COLOR, GL_ZERO (a wound) over a coloured image, each channel
// its own pass, the frame's other channels masked (FBMSK), the image's channel in the alpha.
// A pass whose Parm nodes are its entity's (an entity quad's, D3EQ), evaluated with its live shaderParms.
static constexpr std::uint8_t kPackPassEntity = 128;
static constexpr std::uint8_t kPackPassChannelShift = 5;
static constexpr std::uint8_t kPackPassChannelMask = 3U << kPackPassChannelShift;
static constexpr std::uint32_t kPackMaxParms = 12;
static constexpr std::uint16_t kPackNoNode = 0xFFFF;
static constexpr std::uint8_t kPackTableSnap = 1;
static constexpr std::uint8_t kPackTableClamp = 2;

// The cooked register ops (the cook's ExpressionOp, src/tools/assets/material.h; globals and sound
// are folded in by the cook and refused here, and parms but in a deform pass).
enum class PackOp : std::uint8_t
{
    Constant,
    Time,
    Parm,
    Global,
    Sound,
    Table,
    Add,
    Subtract,
    Multiply,
    Divide,
    Mod,
    Greater,
    GreaterEqual,
    Less,
    LessEqual,
    Equal,
    NotEqual,
    And,
    Or
};

struct PackMaterial
{
    std::uint32_t texture;  // kPackNoTexture: drawn untextured; kPackHidden: no base pass (translucent); kPackSky: depth only
    float uvDensityLog2;    // log2 of UV units per world unit
    std::uint16_t firstPass;
    std::uint8_t passCount;
    std::uint8_t alphaRef;  // the alpha test's reference, 0x80 = 1.0; 0 without a test
    std::uint32_t reserved;
};

// A pass over the base pass (an opaque material's additive stage) or, for a translucent material,
// one of its stages over the frame, drawn while its condition holds with its colour times its texture.
struct PackPass
{
    std::uint32_t texture;
    std::uint8_t color[4];  // 0x80 = 1.0, for channels no node drives
    std::uint8_t blend;     // kPackBlendAdd, kPackBlendMultiply or kPackBlendAlpha
    std::uint8_t flags;     // kPackPassVertexColor, kPackPassMatrix
    std::uint16_t firstNode;
    std::uint16_t nodeCount;
    std::uint16_t condition; // kPackNoNode: always
    std::uint16_t colorNodes[4];
    std::uint16_t matrixNodes[6]; // kPackPassMatrix: s' = m0 s + m1 t + m2, t' = m3 s + m4 t + m5; else kPackNoNode
    std::uint32_t reserved;
};

struct PackTexture
{
    std::uint32_t offset;
    std::uint32_t bytes;
    std::uint32_t flags;
    std::uint32_t reserved;
};

struct PackNode
{
    PackOp op;
    std::uint8_t flags;  // Table: kPackTableSnap, kPackTableClamp
    std::uint16_t a;     // operands, earlier nodes of the pass; Table: the index
    std::uint16_t b;     // Table: its first value
    std::uint16_t count; // Table: its values, the first repeated at the end
    float value;         // Constant
};

// The sky box: its faces in GL's cube order (+X, -X, +Y, -Y, +Z, -Z in id's world axes) and the
// colour they draw with.
struct PackSky
{
    std::uint32_t faces[kPackSkyFaces];
    std::uint8_t color[4]; // 0x80 = 1.0
    std::uint32_t reserved;
};

// A bumped surface's index textures, one per layer from 'firstTexture': the D3SK surface 'surface' (its
// md5 mesh index) of the mesh whose lowercase name hashes (FNV-1a) to 'meshHash'. Ascending by mesh, then
// surface.
struct PackBump
{
    std::uint32_t meshHash;
    std::uint32_t surface;
    std::uint32_t firstTexture;
    std::uint32_t layers;
};

static_assert(sizeof(PackMaterial) == kPackMaterialBytes && sizeof(PackPass) == kPackPassBytes && sizeof(PackTexture) == kPackTextureBytes &&
              sizeof(PackNode) == kPackNodeBytes && sizeof(PackSky) == kPackSkyBytes && sizeof(PackBump) == kPackBumpBytes);

struct Pack
{
    std::uint32_t materialCount;
    std::uint32_t textureCount;
    std::uint32_t materialsHash; // FNV-1a of the world's material names, each with its NUL
    std::uint32_t pageCount;
    std::uint32_t passCount;
    std::uint32_t nodeCount;
    std::uint32_t valueCount;
    std::uint32_t skyCount;
    std::uint32_t bumpCount;
    const PackMaterial * materials;
    const PackPass * passes;
    const PackTexture * textures;
    const std::uint32_t * pages; // the texture of each D3WD lightmap page
    const PackNode * nodes;
    const float * values;
    const PackSky * sky; // null without one
    const PackBump * bumps;
};

// Evaluates a validated pass's nodes at 'time' (seconds) into 'registers' (its nodeCount of them),
// as idMaterial::EvaluateRegisters does the cooked ops: a divide by zero gives zero, a modulo works
// on integers, and a table is idDeclTable::TableLookup. A Parm node reads 'parms' (kPackMaxParms of
// them: an entity's shaderParms), zero without.
void EvaluatePassNodes(const Pack & pack, const PackPass & pass, float time, float * registers, const float * parms = nullptr);

// Where a package's tables end (the bytes to read before ValidatePackTables), from its first
// kPackHeaderBytes, in a file of 'fileBytes'; 0 when they are not a D3TX header of this version and converter.
PS2_COLD_FUNC std::uint32_t PackTablesBytes(const std::uint8_t * header, std::uint32_t fileBytes);

// Null when the header and tables in 'file' (64-byte aligned, at least 'tablesBytes' of the package's
// 'fileBytes') are valid, every texture record inside the file. The textures themselves are not
// read: a streaming loader checks each with ValidatePackTexture as it arrives.
PS2_COLD_FUNC const char * ValidatePackTables(const std::uint8_t * file, std::uint32_t tablesBytes, std::uint32_t fileBytes, Pack & output);

// Null when texture 'index' of a validated package, read into 'file' (its record's bytes, 16-byte
// aligned and kept alive), is valid: its Image, and its flags against its usage.
PS2_COLD_FUNC const char * ValidatePackTexture(const Pack & pack, std::uint32_t index, const std::uint8_t * file, Image & output);

// Null when the whole package in 'file' is valid; 'images' receives every texture's Image
// (textureCount of them). The file must stay alive and 64-byte aligned.
PS2_COLD_FUNC const char * ValidatePack(const std::uint8_t * file, std::uint32_t bytes, Pack & output, Image * images,
                                        std::uint32_t imageCapacity);

// The registers of an image uploaded at block 'base': every block address moves by 'base'
// (TEX0's TBP0 and CBP, MIPTBP's TBP1..TBP6). No field overflows below block 16,384.
inline std::uint64_t RelocateTex0(std::uint64_t tex0, std::uint32_t base)
{
    return tex0 + static_cast<std::uint64_t>(base) * (1ULL | (1ULL << 37));
}

inline std::uint64_t RelocateMiptbp(std::uint64_t miptbp, std::uint32_t base)
{
    return miptbp + static_cast<std::uint64_t>(base) * (1ULL | (1ULL << 20) | (1ULL << 40));
}

} // namespace ps2::renderer::tex
