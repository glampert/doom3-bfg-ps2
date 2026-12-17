// ================================================================================================
// File: skin.h
// Brief: Cook an md5 mesh into a D3SK skinned mesh (src/ps2/renderer/skin_format.h): its triangles
// grouped into batches one VU1 input half holds with their joint palette, quantized at cook time
// (docs/plans/ENTITY_RENDERING.md, E2), and read back for the host tests and the cook's own checks.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "assets/bump.h"
#include "assets/md5.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace assets
{

// What a cooked mesh holds, and how far its quantized vertices lie from id's: the largest position
// error (units), UV error and weight error (on id's byte scale over 255) over every vertex.
struct SkinStats
{
    std::size_t surfaces = 0;
    std::size_t batches = 0;
    std::size_t vertices = 0;        // the mesh's
    std::size_t batchedVertices = 0; // summed over batches
    std::size_t triangles = 0;
    std::size_t paletteJoints = 0;
    std::size_t packetBytes = 0;
    std::size_t fileBytes = 0;
    float positionError = 0.0f;
    float uvError = 0.0f;
    float weightError = 0.0f;
    std::size_t bumpedSurfaces = 0;
};

// A bumped surface's bake (bump.h): its md5 mesh index and what the D3TX's index textures need.
struct SkinBump
{
    std::uint32_t mesh = 0;
    BumpBake bake;
};

// Cooks 'model' into 'file' (a whole D3SK, validated by the target's reader before it returns), every
// surface whose triangles fit the batch caps. 'bumps', when not empty, holds a source per md5 mesh:
// a mesh whose source has a normal map is batched apart by bitangent sign and baked (BakeBump), its
// palette and fits written to the file and its bake appended to 'bakes'. Fails on a triangle needing
// more joints than a palette holds, a model with more joints than bytes can name, a bake that fails, or
// a file the reader refuses.
bool CookSkin(const Md5Model & model, std::vector<std::uint8_t> & file, SkinStats & stats, std::string & error,
              std::span<const BumpSource> bumps = {}, std::vector<SkinBump> * bakes = nullptr);

// One batch of a cooked file read back: its surface, the model joints of its palette, its vertices
// dequantized (positions, UVs, the four model joints and weights, the fourth 1 less the others) and its
// triangles (local vertex indices).
struct SkinVertex
{
    float position[3];
    float uv[2];
    std::uint8_t joints[4];
    float weights[4];
};

struct SkinBatch
{
    std::uint32_t surface = 0;
    std::vector<std::uint8_t> palette;
    std::vector<SkinVertex> vertices;
    std::vector<std::uint32_t> indices;
};

// Reads every batch of a cooked file back; false (with 'error') when the target's reader refuses it.
bool ReadSkin(const std::vector<std::uint8_t> & file, std::vector<SkinBatch> & batches, std::string & error);

} // namespace assets
