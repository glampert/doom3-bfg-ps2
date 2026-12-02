// ================================================================================================
// File: collision_file.cpp
// Brief: The binary collision map reader and writer: idFile's byte order (big-endian numbers,
// little-endian string lengths) and LoadBinaryModelFromFile's checks, field for field.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/collision_file.h"

#include "assets/bytes.h"

#include <bit>

namespace assets
{
namespace
{

// BCM_MAGIC: ('B' << 24) | ('C' << 16) | ('M' << 16) | 100, the 'M' landing on the 'C' as id wrote it.
static constexpr std::uint32_t kModelMagic = 0x424F0064U;
static constexpr std::size_t kMaxStringBytes = 4096;
// A tree deeper than this is not id's (the retail world's is a few dozen levels).
static constexpr int kMaxNodeDepth = 1024;
static constexpr std::size_t kVertexBytes = 24;
static constexpr std::size_t kEdgeBytes = 36;

struct CollisionReader
{
    std::span<const std::uint8_t> data;
    std::size_t at = 0;
    bool failed = false;

    bool Has(std::size_t bytes)
    {
        failed = failed || data.size() - at < bytes;
        return !failed;
    }

    std::uint32_t U32()
    {
        if (!Has(4))
        {
            return 0;
        }

        const std::uint32_t value = ReadBe32(data.data() + at);
        at += 4;
        return value;
    }

    std::int32_t S32()
    {
        return static_cast<std::int32_t>(U32());
    }

    std::uint16_t U16()
    {
        if (!Has(2))
        {
            return 0;
        }

        const std::uint16_t value = static_cast<std::uint16_t>((data[at] << 8) | data[at + 1]);
        at += 2;
        return value;
    }

    std::uint8_t U8()
    {
        if (!Has(1))
        {
            return 0;
        }

        return data[at++];
    }

    std::int64_t S64()
    {
        const std::uint64_t high = U32();
        const std::uint64_t low = U32();
        return static_cast<std::int64_t>((high << 32) | low);
    }

    float F32()
    {
        return std::bit_cast<float>(U32());
    }

    template <std::size_t N>
    void Floats(std::array<float, N> & output)
    {
        for (float & value : output)
        {
            value = F32();
        }
    }

    std::string String()
    {
        if (!Has(4))
        {
            return std::string();
        }

        const std::uint32_t length = ReadLe32(data.data() + at);
        at += 4;

        if (length > kMaxStringBytes || !Has(length))
        {
            failed = true;
            return std::string();
        }

        std::string text(reinterpret_cast<const char *>(data.data() + at), length);
        at += length;
        return text;
    }

    // A count the remaining bytes can hold at 'bytes' each (guards the allocations it sizes).
    bool Count(std::int32_t count, std::size_t bytes)
    {
        failed = failed || count < 0 || static_cast<std::size_t>(count) > (data.size() - at) / bytes;
        return !failed;
    }
};

struct CollisionWriter
{
    std::vector<std::uint8_t> bytes;

    void U32(std::uint32_t value)
    {
        bytes.push_back(static_cast<std::uint8_t>(value >> 24));
        bytes.push_back(static_cast<std::uint8_t>(value >> 16));
        bytes.push_back(static_cast<std::uint8_t>(value >> 8));
        bytes.push_back(static_cast<std::uint8_t>(value));
    }

    void S32(std::int32_t value)
    {
        U32(static_cast<std::uint32_t>(value));
    }

    void U16(std::uint16_t value)
    {
        bytes.push_back(static_cast<std::uint8_t>(value >> 8));
        bytes.push_back(static_cast<std::uint8_t>(value));
    }

    void S64(std::int64_t value)
    {
        const std::uint64_t bits = static_cast<std::uint64_t>(value);
        U32(static_cast<std::uint32_t>(bits >> 32));
        U32(static_cast<std::uint32_t>(bits));
    }

    void F32(float value)
    {
        U32(std::bit_cast<std::uint32_t>(value));
    }

    template <std::size_t N>
    void Floats(const std::array<float, N> & values)
    {
        for (const float value : values)
        {
            F32(value);
        }
    }

    void String(const std::string & text)
    {
        const std::size_t at = bytes.size();
        bytes.resize(at + 4);
        WriteLe32(bytes.data() + at, static_cast<std::uint32_t>(text.size()));
        bytes.insert(bytes.end(), text.begin(), text.end());
    }
};

// One node and, for an inner node, its children's subtrees (ReadNodeTree's order).
static bool ReadNode(CollisionReader & reader, CollisionModel & model, int depth)
{
    if (depth > kMaxNodeDepth)
    {
        return false;
    }

    const std::size_t index = model.nodes.size();
    model.nodes.emplace_back();
    model.nodes[index].planeType = reader.S32();
    model.nodes[index].planeDist = reader.F32();

    for (std::int32_t entry = reader.S32(); !reader.failed && entry >= 0; entry = reader.S32())
    {
        if (static_cast<std::size_t>(entry) >= model.polygons.size())
        {
            return false;
        }

        model.nodes[index].polygons.push_back(entry);
    }

    for (std::int32_t entry = reader.S32(); !reader.failed && entry >= 0; entry = reader.S32())
    {
        if (static_cast<std::size_t>(entry) >= model.brushes.size())
        {
            return false;
        }

        model.nodes[index].brushes.push_back(entry);
    }

    if (reader.failed || model.nodes[index].planeType == -1)
    {
        return !reader.failed;
    }

    for (std::size_t child = 0; child < 2; ++child)
    {
        model.nodes[index].children[child] = static_cast<std::int32_t>(model.nodes.size());

        if (!ReadNode(reader, model, depth + 1))
        {
            return false;
        }
    }

    return true;
}

static void WriteNode(CollisionWriter & writer, const CollisionModel & model, std::size_t index)
{
    const CollisionNode & node = model.nodes[index];
    writer.S32(node.planeType);
    writer.F32(node.planeDist);

    for (const std::int32_t entry : node.polygons)
    {
        writer.S32(entry);
    }

    writer.S32(-1);

    for (const std::int32_t entry : node.brushes)
    {
        writer.S32(entry);
    }

    writer.S32(-1);

    if (node.planeType != -1)
    {
        WriteNode(writer, model, static_cast<std::size_t>(node.children[0]));
        WriteNode(writer, model, static_cast<std::size_t>(node.children[1]));
    }
}

static bool ReadModel(CollisionReader & reader, CollisionModel & model, std::string & error)
{
    if (reader.U32() != kModelMagic)
    {
        error = "not a binary collision model";
        return false;
    }

    model.timestamp = reader.S64();
    model.name = reader.String();
    reader.Floats(model.bounds);
    model.contents = reader.S32();
    model.convex = reader.U8() != 0;
    std::int32_t counts[11] = {};

    for (std::int32_t & count : counts)
    {
        count = reader.S32();
    }

    const auto [vertexCount, edgeCount, polygonCount, brushCount, nodeCount, brushRefs, polygonRefs, internalEdges, sharpEdges, removed, merged] = counts;
    model.internalEdges = internalEdges;
    model.sharpEdges = sharpEdges;
    model.removedPolygons = removed;
    model.mergedPolygons = merged;
    error = "collision model " + model.name + ": ";

    if (!reader.Count(vertexCount, kVertexBytes))
    {
        error += "bad vertex count";
        return false;
    }

    model.vertices.resize(static_cast<std::size_t>(vertexCount));

    for (CollisionVertex & vertex : model.vertices)
    {
        reader.Floats(vertex.point);
        vertex.checkcount = reader.S32();
        vertex.side = reader.U32();
        vertex.sideSet = reader.U32();
    }

    if (!reader.Count(edgeCount, kEdgeBytes))
    {
        error += "bad edge count";
        return false;
    }

    model.edges.resize(static_cast<std::size_t>(edgeCount));

    for (CollisionEdge & edge : model.edges)
    {
        edge.checkcount = reader.S32();
        edge.internal = reader.U16();
        edge.users = reader.U16();
        edge.side = reader.U32();
        edge.sideSet = reader.U32();
        edge.vertices = { reader.S32(), reader.S32() };
        reader.Floats(edge.normal);

        // Edge 0 is a dummy naming vertex 0, also in a model without vertices.
        for (const std::int32_t vertex : edge.vertices)
        {
            if (vertex < 0 || vertex >= (vertexCount > 0 ? vertexCount : 1))
            {
                error += "an edge names a missing vertex";
                return false;
            }
        }
    }

    const std::int32_t polygonMemory = reader.S32();
    const std::int32_t brushMemory = reader.S32();
    const std::int32_t materialCount = reader.S32();

    if (!reader.Count(materialCount, 4))
    {
        error += "bad material count";
        return false;
    }

    for (std::int32_t index = 0; index < materialCount; ++index)
    {
        model.materials.push_back(reader.String());
    }

    // 2 s32, the bounds, 2 s32 and the plane before the edges.
    if (!reader.Count(polygonCount, 56))
    {
        error += "bad polygon count";
        return false;
    }

    std::int64_t extraEdges = 0;

    for (std::int32_t index = 0; index < polygonCount; ++index)
    {
        CollisionPolygon polygon;
        polygon.material = reader.S32();
        const std::int32_t edges = reader.S32();
        reader.Floats(polygon.bounds);
        polygon.checkcount = reader.S32();
        polygon.contents = reader.S32();
        reader.Floats(polygon.plane);

        if (reader.failed || polygon.material < 0 || polygon.material >= materialCount || !reader.Count(edges, 4))
        {
            error += "bad polygon " + std::to_string(index);
            return false;
        }

        for (std::int32_t edge = 0; edge < edges; ++edge)
        {
            const std::int32_t number = reader.S32();

            if (number <= -edgeCount || number >= edgeCount)
            {
                error += "polygon " + std::to_string(index) + " names a missing edge";
                return false;
            }

            polygon.edges.push_back(number);
        }

        extraEdges += edges - 1;
        model.polygons.push_back(std::move(polygon));
    }

    if (!reader.Count(brushCount, 44))
    {
        error += "bad brush count";
        return false;
    }

    std::int64_t extraPlanes = 0;

    for (std::int32_t index = 0; index < brushCount; ++index)
    {
        CollisionBrush brush;
        brush.material = reader.S32();
        const std::int32_t planes = reader.S32();
        brush.checkcount = reader.S32();
        reader.Floats(brush.bounds);
        brush.contents = reader.S32();
        brush.primitive = reader.S32();

        if (reader.failed || brush.material < 0 || brush.material >= materialCount || !reader.Count(planes, 16))
        {
            error += "bad brush " + std::to_string(index);
            return false;
        }

        brush.planes.resize(static_cast<std::size_t>(planes));

        for (std::array<float, 4> & plane : brush.planes)
        {
            reader.Floats(plane);
        }

        extraPlanes += planes - 1;
        model.brushes.push_back(std::move(brush));
    }

    // The record sizes the memory totals imply (the loader carves every record from one block).
    const std::int64_t polygonRecords = polygonMemory - 4 * extraEdges;
    const std::int64_t brushRecords = brushMemory - 16 * extraPlanes;

    if (polygonCount > 0 ? polygonRecords <= 0 || polygonRecords % polygonCount != 0 : polygonMemory != 0)
    {
        error += "polygon memory does not divide into its polygons";
        return false;
    }

    if (brushCount > 0 ? brushRecords <= 0 || brushRecords % brushCount != 0 : brushMemory != 0)
    {
        error += "brush memory does not divide into its brushes";
        return false;
    }

    model.polygonRecordBytes = polygonCount > 0 ? static_cast<std::int32_t>(polygonRecords / polygonCount) : model.polygonRecordBytes;
    model.brushRecordBytes = brushCount > 0 ? static_cast<std::int32_t>(brushRecords / brushCount) : model.brushRecordBytes;

    if (!ReadNode(reader, model, 0))
    {
        error += "bad node tree";
        return false;
    }

    std::size_t treePolygonRefs = 0;
    std::size_t treeBrushRefs = 0;

    for (const CollisionNode & node : model.nodes)
    {
        treePolygonRefs += node.polygons.size();
        treeBrushRefs += node.brushes.size();
    }

    if (static_cast<std::size_t>(nodeCount) != model.nodes.size() || static_cast<std::size_t>(polygonRefs) != treePolygonRefs ||
        static_cast<std::size_t>(brushRefs) != treeBrushRefs)
    {
        error += "its counts disagree with its tree";
        return false;
    }

    error.clear();
    return true;
}

static void WriteModel(CollisionWriter & writer, const CollisionModel & model)
{
    std::size_t polygonRefs = 0;
    std::size_t brushRefs = 0;
    std::int64_t polygonMemory = 0;
    std::int64_t brushMemory = 0;

    for (const CollisionNode & node : model.nodes)
    {
        polygonRefs += node.polygons.size();
        brushRefs += node.brushes.size();
    }

    for (const CollisionPolygon & polygon : model.polygons)
    {
        polygonMemory += model.polygonRecordBytes + 4 * (static_cast<std::int64_t>(polygon.edges.size()) - 1);
    }

    for (const CollisionBrush & brush : model.brushes)
    {
        brushMemory += model.brushRecordBytes + 16 * (static_cast<std::int64_t>(brush.planes.size()) - 1);
    }

    writer.U32(kModelMagic);
    writer.S64(model.timestamp);
    writer.String(model.name);
    writer.Floats(model.bounds);
    writer.S32(model.contents);
    writer.bytes.push_back(static_cast<std::uint8_t>(model.convex ? 1 : 0));

    for (const std::size_t count : { model.vertices.size(), model.edges.size(), model.polygons.size(), model.brushes.size(), model.nodes.size(),
                                     brushRefs, polygonRefs })
    {
        writer.S32(static_cast<std::int32_t>(count));
    }

    writer.S32(model.internalEdges);
    writer.S32(model.sharpEdges);
    writer.S32(model.removedPolygons);
    writer.S32(model.mergedPolygons);

    for (const CollisionVertex & vertex : model.vertices)
    {
        writer.Floats(vertex.point);
        writer.S32(vertex.checkcount);
        writer.U32(vertex.side);
        writer.U32(vertex.sideSet);
    }

    for (const CollisionEdge & edge : model.edges)
    {
        writer.S32(edge.checkcount);
        writer.U16(edge.internal);
        writer.U16(edge.users);
        writer.U32(edge.side);
        writer.U32(edge.sideSet);
        writer.S32(edge.vertices[0]);
        writer.S32(edge.vertices[1]);
        writer.Floats(edge.normal);
    }

    writer.S32(static_cast<std::int32_t>(polygonMemory));
    writer.S32(static_cast<std::int32_t>(brushMemory));
    writer.S32(static_cast<std::int32_t>(model.materials.size()));

    for (const std::string & material : model.materials)
    {
        writer.String(material);
    }

    for (const CollisionPolygon & polygon : model.polygons)
    {
        writer.S32(polygon.material);
        writer.S32(static_cast<std::int32_t>(polygon.edges.size()));
        writer.Floats(polygon.bounds);
        writer.S32(polygon.checkcount);
        writer.S32(polygon.contents);
        writer.Floats(polygon.plane);

        for (const std::int32_t edge : polygon.edges)
        {
            writer.S32(edge);
        }
    }

    for (const CollisionBrush & brush : model.brushes)
    {
        writer.S32(brush.material);
        writer.S32(static_cast<std::int32_t>(brush.planes.size()));
        writer.S32(brush.checkcount);
        writer.Floats(brush.bounds);
        writer.S32(brush.contents);
        writer.S32(brush.primitive);

        for (const std::array<float, 4> & plane : brush.planes)
        {
            writer.Floats(plane);
        }
    }

    if (!model.nodes.empty())
    {
        WriteNode(writer, model, 0);
    }
}

} // namespace

bool ParseCollisionFile(std::span<const std::uint8_t> data, CollisionFile & output, std::string & error)
{
    output = CollisionFile();
    CollisionReader reader{ data };
    const std::int32_t count = reader.S32();
    output.mapName = reader.String();
    output.crc = reader.U32();
    output.fileId = reader.String();
    output.fileVersion = reader.String();

    if (reader.failed || count <= 0 || !reader.Count(count, 64))
    {
        error = "bad collision file header";
        return false;
    }

    output.models.resize(static_cast<std::size_t>(count));

    for (CollisionModel & model : output.models)
    {
        if (!ReadModel(reader, model, error))
        {
            if (error.empty() || reader.failed)
            {
                error = "collision model " + model.name + ": truncated";
            }

            return false;
        }
    }

    if (reader.at != data.size())
    {
        error = "bytes after the last collision model";
        return false;
    }

    return true;
}

std::vector<std::uint8_t> WriteCollisionFile(const CollisionFile & file)
{
    CollisionWriter writer;
    writer.S32(static_cast<std::int32_t>(file.models.size()));
    writer.String(file.mapName);
    writer.U32(file.crc);
    writer.String(file.fileId);
    writer.String(file.fileVersion);

    for (const CollisionModel & model : file.models)
    {
        WriteModel(writer, model);
    }

    return std::move(writer.bytes);
}

} // namespace assets
