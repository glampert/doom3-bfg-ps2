// ================================================================================================
// File: texture_pack.h
// Brief: Cook a level's world textures into GSTX v2 images (power-of-two levels, box-filtered mips,
// PSMT4 where its palette is good enough, PSMT8 otherwise, the bump map baked in as cavity shading)
// and pack them with the map's Light8 lightmap pages, each material's passes and its sky's six faces
// into D3TX v11, the map's texture package, indexed by the D3WD's material order and its batches'
// lightmap pages.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "assets/gstx_v2.h"
#include "assets/image.h"
#include "assets/palette.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace assets
{

// Little-endian. A 56-byte header, the material, pass, texture, lightmap page, expression node,
// table value, sky and bump tables, then the GSTX v2 files, each 64-byte aligned with zero padding (the
// DMA arena's alignment), in the order a streaming target reads them (TexturePack::fileOrder), which
// need not be their index order. Canonical like D3WD.
//
// Header:    u32 magic 'D3TX', u16 version 11, u16 header bytes 56, u32 material count, u32 texture
//            count, u32 FNV-1a of the world's material names (each with its NUL, the D3WD Strings
//            section), u32 file bytes, u32 FNV-1a of header and tables with this field read as zero,
//            u32 converter version, u32 lightmap page count, u32 pass count, u32 expression node
//            count, u32 table value count, u32 sky count (0 or 1), u32 bump count.
// Materials: 16 bytes each: u32 the base pass's texture, 0xFFFFFFFF (drawn untextured),
//            0xFFFFFFFE (no base pass: translucent, drawn by its passes alone) or 0xFFFFFFFD (a sky: drawn into depth alone, the sky box behind it
//            showing through; needs the sky); f32 log2 of the material's UV units per world unit over the map's
//            surfaces (0 without area), from which the target sets the mip LOD (TEX1.K); u16 the
//            first of its passes, u8 their count (drawn after the batches, in order), u8 the alpha
//            test's reference on the GS scale (0x80 = 1.0; 0 without a test); u32 0.
// Passes:    40 bytes each, a stage drawn with the batch's UVs and depth after the batches: an
//            opaque material's additive stage over its base pass, or a translucent material's stage
//            over the frame. u32 its texture, u8 x 4 its RGBA colour (0x80 = 1.0) when no expression
//            drives it, u8 the blend (1: its colour times its texture added to the frame; 2, a
//            translucent material's only: the frame times the texture's alpha times the colour's; 3,
//            likewise: the two mixed by that alpha), u8 flags (bit 0, an add of a translucent
//            material only: the batch's vertex colours instead of its colour; bit 1: a texture
//            matrix, which only the in-world GUIs and models apply: area batches never draw the
//            pass; bit 2 or bit 3, a translucent material's only: id's sprite or tube deform, which
//            the EE builds for a model's quads each view: area batches never draw it),
//            u16 the first of its expression nodes, u16 their count, u16 the node whose value is
//            its condition (the pass draws while it is non-zero) or 0xFFFF for always, u16 x 4 the
//            nodes of its colour channels or 0xFFFF for the constant, u16 x 6 the nodes of its
//            texture matrix (s' = m0 s + m1 t + m2, t' = m3 s + m4 t + m5; all 0xFFFF without one),
//            u32 0.
// Textures:  16 bytes each: u32 offset, u32 bytes, u32 flags (bit 0 alpha-tested, bit 1 a lightmap
//            page: GSTX usage Lightmap, which no material names; bit 2 a projected light's image: GSTX
//            usage Lightmap too, its intensity in the CLUT's alpha with a black border, named only by
//            a light material, which has no passes and no alpha test; bit 3 a bumped surface's index
//            texture: PSMT8, its indices a D3SK surface's palette entries, named only by a bump
//            record, its own CLUT a flat light), u32 0.
// Pages:     4 bytes each: u32 the lightmap texture of D3WD batch page N.
// Nodes:     12 bytes each, idMaterial's register ops with every input but time folded in by the cook
//            (the material's parms, zero globals and sound; a deform pass keeps its parms, which the
//            entity's shaderParms give each view): u8 op (ExpressionOp: Constant, Time, Parm with a
//            the parm's index, Table or an operator), u8 flags (Table: bit 0 snap, bit 1 clamp), u16 a, u16 b (operand
//            nodes, earlier in the same pass; Table: a the index, b its first value), u16 the table's
//            value count (its first value repeated at the end, as idDeclTable keeps it), f32 the
//            constant.
// Values:    4 bytes each: f32 table values.
// Sky:       32 bytes: u32 x 6 the textures of the sky box's faces in GL's cube order (+X, -X, +Y,
//            -Y, +Z, -Z in id's world axes, each face's S and T as GL's cube map lookup takes them),
//            u8 x 4 the RGBA colour they draw with (0x80 = 1.0), u32 0.
// Bumps:     16 bytes each, ascending by mesh then surface: u32 FNV-1a of the md5 mesh's name
//            (lowercase, as an entity's model names it), u32 the D3SK surface's md5 mesh index, u32
//            its first index texture, u32 its layers (that many textures from the first, each a layer
//            of the surface's batches, docs/plans/BUMP_MAPPING.md).
static constexpr std::uint32_t kD3txMagic = 0x58543344;
static constexpr std::uint16_t kD3txVersion = 11;
static constexpr std::uint32_t kD3txConverterVersion = 10;
static constexpr std::size_t kD3txHeaderBytes = 56;
static constexpr std::size_t kD3txMaterialRecordBytes = 16;
static constexpr std::size_t kD3txPassRecordBytes = 40;
static constexpr std::size_t kD3txTextureRecordBytes = 16;
static constexpr std::size_t kD3txPageRecordBytes = 4;
static constexpr std::size_t kD3txNodeRecordBytes = 12;
static constexpr std::size_t kD3txValueRecordBytes = 4;
static constexpr std::size_t kD3txSkyRecordBytes = 32;
static constexpr std::size_t kD3txBumpRecordBytes = 16;
static constexpr std::size_t kD3txAlignment = 64;
static constexpr std::uint32_t kD3txNoTexture = 0xFFFFFFFFU;
static constexpr std::uint32_t kD3txHidden = 0xFFFFFFFEU;
static constexpr std::uint32_t kD3txSky = 0xFFFFFFFDU;
static constexpr std::uint32_t kD3txMaxSkies = 1;
static constexpr std::size_t kD3txSkyFaces = 6;
static constexpr std::uint32_t kD3txFlagAlphaTest = 1U;
static constexpr std::uint32_t kD3txFlagLightmap = 2U;
static constexpr std::uint32_t kD3txFlagProjector = 4U;
static constexpr std::uint32_t kD3txFlagBumpIndex = 8U;
static constexpr std::uint32_t kD3txMaxBumps = 1024;
static constexpr std::uint32_t kD3txMaxBumpLayers = 16;
static constexpr std::uint32_t kD3txMaxPages = 256;
static constexpr std::uint32_t kD3txMaxMaterials = 4096;
static constexpr std::uint32_t kD3txMaxTextures = 4096;
static constexpr std::uint32_t kD3txMaxPasses = 4096;
static constexpr std::uint32_t kD3txMaxPassesPerMaterial = 32;
static constexpr std::uint32_t kD3txMaxNodes = 16384;
static constexpr std::uint32_t kD3txMaxNodesPerPass = 64;
static constexpr std::uint32_t kD3txMaxValues = 16384;
static constexpr std::uint8_t kD3txMaxAlphaRef = 0x80;
static constexpr std::uint8_t kD3txBlendAdd = 1;
static constexpr std::uint8_t kD3txBlendMultiply = 2;
static constexpr std::uint8_t kD3txBlendAlpha = 3;
static constexpr std::uint8_t kD3txBlendDarken = 4;
static constexpr std::uint8_t kD3txPassVertexColor = 1;
static constexpr std::uint8_t kD3txPassMatrix = 2;
static constexpr std::uint8_t kD3txPassSprite = 4;
static constexpr std::uint8_t kD3txPassTube = 8;
static constexpr std::uint8_t kD3txPassFadeAlpha = 16;
// A darken or multiply pass of one colour channel (1 red, 2 green, 3 blue in these bits; 0 all three):
// the frame keeps the others (FBMSK), and the pass's image holds that channel in its alpha.
// A pass whose Parm nodes are its entity's (an entity quad's, the map's quad file): they stay nodes.
static constexpr std::uint8_t kD3txPassEntity = 128;
static constexpr std::uint8_t kD3txPassChannelShift = 5;
static constexpr std::uint8_t kD3txPassChannelMask = 3U << kD3txPassChannelShift;
// idMaterial's shader parms (MAX_ENTITY_SHADER_PARMS): a Parm node's index is below this.
static constexpr std::uint16_t kD3txMaxParms = 12;
static constexpr std::uint16_t kD3txNoNode = 0xFFFF;
static constexpr std::uint8_t kD3txTableSnap = 1;
static constexpr std::uint8_t kD3txTableClamp = 2;

struct D3txNode
{
    std::uint8_t op = 0;
    std::uint8_t flags = 0;
    std::uint16_t a = 0;
    std::uint16_t b = 0;
    std::uint16_t count = 0;
    float value = 0.0f;

    bool operator==(const D3txNode &) const = default;
};

struct D3txPass
{
    std::uint32_t texture = 0;
    std::array<std::uint8_t, 4> color = { 0x80, 0x80, 0x80, 0x80 };
    std::uint8_t blend = kD3txBlendAdd;
    std::uint8_t flags = 0;
    std::uint16_t firstNode = 0;
    std::uint16_t nodeCount = 0;
    std::uint16_t condition = kD3txNoNode;
    std::array<std::uint16_t, 4> colorNodes = { kD3txNoNode, kD3txNoNode, kD3txNoNode, kD3txNoNode };
    std::array<std::uint16_t, 6> matrixNodes = { kD3txNoNode, kD3txNoNode, kD3txNoNode, kD3txNoNode, kD3txNoNode, kD3txNoNode };

    bool operator==(const D3txPass &) const = default;
};

// A bumped surface's index textures: one per layer, from 'firstTexture' on.
struct D3txBump
{
    std::uint32_t meshHash = 0;
    std::uint32_t surface = 0;
    std::uint32_t firstTexture = 0;
    std::uint32_t layers = 0;

    bool operator==(const D3txBump &) const = default;
};

// The sky box: its faces' textures and the colour they draw with.
struct D3txSky
{
    std::array<std::uint32_t, kD3txSkyFaces> faces = {};
    std::array<std::uint8_t, 4> color = { 0x80, 0x80, 0x80, 0x80 };

    bool operator==(const D3txSky &) const = default;
};

struct TexturePolicy
{
    // Level 0's size over the source's, rounded down to a power of two, never enlarging; a side
    // keeps at least min(its source rounded down, minExtent), since halving small textures loses
    // their detail for almost no VRAM.
    double scale = 0.5;
    int minExtent = 64;
    int maxExtent = 256;
    // Mips stop before a level's smaller side drops under this.
    int minMipExtent = 8;
    // PSMT4 when a 16-colour palette stays within both limits over every level.
    double t4MaxRmse = 3.0;
    int t4MaxError = 48;
    // When set, the format is decided on this image (the source's size) instead: the cavity bake
    // decides on the unbaked diffuse, so its shading never costs VRAM.
    const RgbaImage * formatSource = nullptr;
};

struct CookedTexture
{
    GstxV2Image image;
    QuantizeStats quality;
    int sourceWidth = 0;
    int sourceHeight = 0;
};

// Level 0's side for a source side of 'side' under 'policy' (what CookTexture gives it).
int CookedExtent(int side, const TexturePolicy & policy);

// 'source' straight RGBA; opaque textures have alpha 255 everywhere. The cooked image repeats on both axes.
bool CookTexture(const RgbaImage & source, const TexturePolicy & policy, GstxUsage usage, CookedTexture & output, std::string & error);

// The FNV-1a of material names as the D3WD Strings section holds them.
std::uint32_t MaterialNamesHash(const std::vector<std::string> & materials);

// Per material: its base texture, UV density, alpha test reference and passes (alike in length).
struct TexturePack
{
    std::uint32_t materialsHash = 0;
    std::vector<std::uint32_t> materialTextures;
    std::vector<float> materialUvDensity;
    std::vector<std::uint8_t> materialAlphaRef;
    std::vector<std::uint16_t> materialFirstPass;
    std::vector<std::uint8_t> materialPassCount;
    std::vector<D3txPass> passes;
    std::vector<std::uint32_t> textureFlags;
    std::vector<std::vector<std::uint8_t> > textures;
    std::vector<std::uint32_t> lightmapPages;
    std::vector<D3txNode> nodes;
    std::vector<float> tableValues;
    // At most kD3txMaxSkies; the materials marked kD3txSky draw it.
    std::vector<D3txSky> skies;
    // Ascending by mesh hash then surface.
    std::vector<D3txBump> bumps;
    // The textures in the order their files follow the tables (a permutation of their indices), or
    // empty for index order. The target streams them one at a time, so the textures a view and its
    // neighbours read lie together.
    std::vector<std::uint32_t> fileOrder;
};

// Cavity shading from a normal map (tangent space, decoded RGB with 0..255 for -1..1), the plan's
// default for bump maps on the GS (RENDERING_ARCHITECTURE.md 10.2): each diffuse texel scales by
// 1 + amplitude x (clamp(N.L / L.z, 0.5, 1.5) - 1), with L a key light fixed in tangent space, so
// the surface keeps its relief under the light that bakes it, then by one factor that keeps the
// texture's mean brightness (its opaque texels' RGB sum): a curved surface's normals tilt away from
// the light more than toward it, and the bake alone darkened faces. 'normal' is sampled at the
// diffuse's size, bilinearly, wrapping.
struct CavityPolicy
{
    float amplitude = 0.0f;
    std::array<float, 3> light = { 0.3f, 0.3f, 0.9f };
};

void BakeCavity(RgbaImage & diffuse, const RgbaImage & normal, const CavityPolicy & policy);

// A Light8 page: 'texels' (size x size, 128 = 1.0) as PSMT8 through an identity ramp CLUT whose
// alpha is the index (and RGB a grey of it), clamped, one level.
bool CookLightmapPage(int size, const std::vector<std::uint8_t> & texels, GstxV2Image & output, std::string & error);

// A projected light's image (a light material's stage, RENDERING_ARCHITECTURE.md 8.5) as a Light8
// page the PS2 projects into the frame's alpha: each texel's brightest channel (128 = 1.0), resampled
// to a square power of two of at most 'maxExtent' (the source's larger side rounded down, at least
// 16), its outermost texels black so a clamped lookup outside the image draws no light.
bool CookProjectorImage(const RgbaImage & source, int maxExtent, GstxV2Image & output, std::string & error);

// A bumped surface's index texture for one layer: its levels' palette indices (level n a quarter of
// the one before), PSMT8 repeating, its CLUT a flat light (every entry 0x80, the GS's 1.0).
bool CookBumpIndexImage(int width, int height, const std::vector<std::vector<std::uint8_t> > & levels, GstxV2Image & output,
                        std::string & error);

// The FNV-1a of a mesh name as a bump record keys it.
std::uint32_t BumpMeshHash(const std::string & mesh);

// Validates every texture (ReadGstxV2) and index, then encodes.
bool WriteD3tx(const TexturePack & pack, std::vector<std::uint8_t> & output, std::string & error);

// Validates the header, tables, alignment, padding and every texture.
bool ReadD3tx(std::span<const std::uint8_t> bytes, TexturePack & output, std::string & error);

} // namespace assets
