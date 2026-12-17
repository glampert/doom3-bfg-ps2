// ================================================================================================
// File: bump.h
// Brief: Bake a bumped surface's relit palette (docs/plans/BUMP_MAPPING.md, BM1): its normal map turned
// into the mesh's bind-pose object space, claimed batch by batch onto layers (each batch fitted an
// orthogonal transform onto what its layer holds: mirrored halves, repeated parts), quantised into 256
// entries and written as error-diffused PSMT8 indices. The cook's counterpart of
// src/tools/scripts/bump_preview.py, which measured the design.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "assets/image.h"
#include "assets/md5.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace assets
{

static constexpr std::size_t kBumpEntries = 256;
// A fit whose 90th percentile is worse puts the batch on another layer.
static constexpr float kBumpFitLimitDegrees = 10.0f;
// How far past its triangles a batch claims texels nothing covers (UVs squeezed under a texel, and the
// texel beyond an island's edge the GS's bilinear filter reads).
static constexpr float kBumpBorderTexels = 1.0f;
static constexpr std::size_t kBumpMaxLayers = 16;

// What a surface's bake reads: its normal map in tangent space, decoded as DecodeBimage gives a DXT5
// normal map (RGB 0..255 for -1..1), and the index textures' size (its diffuse's cooked size). Mips
// stop before a level's smaller side drops under 8; without them, one level. 'strength' scales the
// normals' slopes (tangent x and y) before anything else reads them, 0 flat; 'dither' false gives each
// texel its nearest entry (fine detail, as skin pores, shows error diffusion as dots up close).
struct BumpSource
{
    const RgbaImage * normal = nullptr;
    int width = 0;
    int height = 0;
    bool mips = false;
    bool dither = true;
    float strength = 1.0f;
};

// Angles in degrees: the fits' residuals over the texels a batch shared with its layer, a claimed
// normal against its nearest entry, and each batch's own normal against what its texel's dithered
// entry gives back through its fit.
struct BumpStats
{
    std::size_t texels = 0;    // claimed over every layer
    std::size_t reflected = 0; // fits that mirror
    float fitMean = 0.0f;
    float fitP99 = 0.0f;
    float paletteMean = 0.0f;
    float paletteP99 = 0.0f;
    float texelMean = 0.0f;
    float texelP99 = 0.0f;
    float texelMax = 0.0f;
};

struct BumpBake
{
    int width = 0;
    int height = 0;
    // Each entry's unit normal times 127.
    std::array<std::array<std::int8_t, 3>, kBumpEntries> palette = {};
    // Per layer, its levels' indices: level 0 width x height, each next a quarter, row-major.
    std::vector<std::vector<std::vector<std::uint8_t> > > layers;
    // Per batch, in the plans' order: its fit (row-major, taking its normals onto its layer's), its
    // layer, and its light slot (the palette slot of the joint weighting its vertices most).
    std::vector<std::array<float, 9> > fits;
    std::vector<std::uint32_t> fitLayers;
    std::vector<std::uint8_t> lightSlots;
    BumpStats stats;
};

// Bakes 'mesh' cut into 'plans' (every triangle in one, each plan's triangles of one bitangent sign:
// mirrored halves share texels, which hold only one side's normals). False, with 'error', on a bad
// source or more layers than kBumpMaxLayers.
bool BakeBump(const Md5Mesh & mesh, std::span<const Md5BatchPlan> plans, const BumpSource & source, BumpBake & output, std::string & error);

} // namespace assets
