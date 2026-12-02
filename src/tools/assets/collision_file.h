// ================================================================================================
// File: collision_file.h
// Brief: Read and write id's binary collision map file (generated/<map>.bcm: the world model and the
// inline brush models, LoadCollisionModelFile and WriteBinaryModelToFile), field for field, so the
// section cook can write a section's collision in the format the engine's own loader reads.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace assets
{

// cm_vertex_t as written: the point, then per-trace state the PS2 skips.
struct CollisionVertex
{
    std::array<float, 3> point = {};
    std::int32_t checkcount = 0;
    std::uint32_t side = 0;
    std::uint32_t sideSet = 0;
};

// cm_edge_t as written. Edge 0 is a dummy.
struct CollisionEdge
{
    std::int32_t checkcount = 0;
    std::uint16_t internal = 0;
    std::uint16_t users = 0;
    std::uint32_t side = 0;
    std::uint32_t sideSet = 0;
    std::array<std::int32_t, 2> vertices = {};
    std::array<float, 3> normal = {};
};

struct CollisionPolygon
{
    std::int32_t material = 0;
    // min xyz, max xyz.
    std::array<float, 6> bounds = {};
    std::int32_t checkcount = 0;
    std::int32_t contents = 0;
    std::array<float, 4> plane = {};
    // Signed edge numbers: a negative one runs the edge backwards.
    std::vector<std::int32_t> edges;
};

struct CollisionBrush
{
    std::int32_t material = 0;
    std::int32_t checkcount = 0;
    std::array<float, 6> bounds = {};
    std::int32_t contents = 0;
    std::int32_t primitive = 0;
    std::vector<std::array<float, 4> > planes;
};

// A node of the model's tree, the tree held in preorder: an inner node's children follow it.
struct CollisionNode
{
    // -1 for a leaf.
    std::int32_t planeType = -1;
    float planeDist = 0.0f;
    // Indexes into the model's polygons and brushes, in the file's order (the loader prepends each,
    // so its lists run backwards).
    std::vector<std::int32_t> polygons;
    std::vector<std::int32_t> brushes;
    // Indexes into CollisionModel::nodes; -1 for a leaf.
    std::array<std::int32_t, 2> children = { -1, -1 };
};

struct CollisionModel
{
    std::int64_t timestamp = 0;
    std::string name;
    std::array<float, 6> bounds = {};
    std::int32_t contents = 0;
    bool convex = false;
    // Statistics of id's build, written as they were.
    std::int32_t internalEdges = 0;
    std::int32_t sharpEdges = 0;
    std::int32_t removedPolygons = 0;
    std::int32_t mergedPolygons = 0;
    std::vector<CollisionVertex> vertices;
    std::vector<CollisionEdge> edges;
    // The bytes the loader allocates a polygon and a brush beyond its edges and planes (the writer's
    // sizeof): a file's polygon memory is its polygons' records plus 4 bytes an edge past the first,
    // its brush memory its brushes' plus 16 a plane past the first.
    std::int32_t polygonRecordBytes = 60;
    std::int32_t brushRecordBytes = 60;
    // Material names; an empty one is none.
    std::vector<std::string> materials;
    std::vector<CollisionPolygon> polygons;
    std::vector<CollisionBrush> brushes;
    std::vector<CollisionNode> nodes;
};

// Big-endian s32 model count, the map name, big-endian u32 geometry CRC, the file id ("CM") and
// version ("1.00"), then each model as WriteBinaryModelToFile writes it. Strings are a little-endian
// s32 length and their characters (idFile::WriteString).
struct CollisionFile
{
    std::string mapName;
    std::uint32_t crc = 0;
    std::string fileId;
    std::string fileVersion;
    std::vector<CollisionModel> models;
};

// Parses to the file's exact end, checking every count, index and memory total against what the
// loader would build; false with 'error' set otherwise.
bool ParseCollisionFile(std::span<const std::uint8_t> data, CollisionFile & output, std::string & error);

// The file's bytes: counts and memory totals from the records, so a parsed file writes back as read.
std::vector<std::uint8_t> WriteCollisionFile(const CollisionFile & file);

} // namespace assets
