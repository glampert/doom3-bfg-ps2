// ================================================================================================
// File: skin_tests.cpp
// Brief: Cook synthetic md5 meshes into D3SK skinned meshes and hold them to the original: every
// triangle once, the caps of a VU1 input half, every vertex skinned by random joints within the
// quantization of id's skin, the target's reader refusing tampered files, and a mirrored surface's
// relit palette (BUMP_MAPPING.md, BM1): one layer, its mirrored half reflected onto the other.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/bytes.h"
#include "assets/md5.h"
#include "assets/skin.h"
#include "ps2/renderer/skin_format.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstddef>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace
{

using namespace assets;
namespace skin = ps2::renderer::skin;

bool Check(bool passed, const char * name)
{
    if (!passed)
    {
        std::fprintf(stderr, "Skin tests failed: %s\n", name);
    }

    return passed;
}

// A tube along x: 'rings' rings of 'segments' vertices, a joint every 'spacing' units, each vertex
// weighted to the joints around its x (up to three), and UVs tiling 'tiles' times along it.
Md5Model Tube(std::size_t rings, std::size_t segments, std::size_t joints, float spacing, float tiles)
{
    Md5Model model;

    for (std::size_t joint = 0; joint < joints; ++joint)
    {
        model.jointNames.push_back("joint" + std::to_string(joint));
        model.parents.push_back(static_cast<int>(joint) - 1);
    }

    Md5Mesh mesh;
    mesh.material = "textures/test/tube";
    const float length = spacing * static_cast<float>(joints - 1);

    for (std::size_t ring = 0; ring < rings; ++ring)
    {
        const float x = length * static_cast<float>(ring) / static_cast<float>(rings - 1);

        for (std::size_t segment = 0; segment < segments; ++segment)
        {
            const float angle = 6.2831853f * static_cast<float>(segment) / static_cast<float>(segments);
            Md5Vertex vertex;
            vertex.position = { x, 8.0f * std::cos(angle), 8.0f * std::sin(angle) };
            vertex.uv = { tiles * static_cast<float>(ring) / static_cast<float>(rings - 1), static_cast<float>(segment) / static_cast<float>(segments) };

            // The nearest joint heaviest, its neighbours sharing the rest by distance.
            const float position = x / spacing;
            const std::size_t nearest = std::min(joints - 1, static_cast<std::size_t>(std::lround(position)));
            std::array<float, 3> raw = { 1.0f, 0.0f, 0.0f };
            std::array<std::size_t, 3> named = { nearest, nearest, nearest };
            std::size_t used = 1;

            for (const int step : { -1, 1 })
            {
                const long neighbour = static_cast<long>(nearest) + step;

                if (neighbour >= 0 && neighbour < static_cast<long>(joints))
                {
                    const float distance = std::fabs(position - static_cast<float>(neighbour));
                    raw[used] = std::max(0.0f, 1.0f - distance) * 0.5f;
                    named[used] = static_cast<std::size_t>(neighbour);
                    used += raw[used] > 0.01f ? 1U : 0U;
                }
            }

            float total = 0.0f;

            for (std::size_t slot = 0; slot < used; ++slot)
            {
                total += raw[slot];
            }

            int bytes = 0;

            for (std::size_t slot = 0; slot < used; ++slot)
            {
                vertex.joints[slot] = static_cast<std::uint8_t>(named[slot]);
                vertex.weights[slot] = static_cast<std::uint8_t>(std::lround(raw[slot] / total * 255.0f));
                bytes += vertex.weights[slot];
            }

            // What rounding left over (either way) goes to the heaviest: the bytes sum to 255, as the
            // retail meshes' do.
            vertex.weights[0] = static_cast<std::uint8_t>(vertex.weights[0] + 255 - bytes);
            mesh.vertices.push_back(vertex);
        }
    }

    for (std::size_t ring = 0; ring + 1 < rings; ++ring)
    {
        for (std::size_t segment = 0; segment < segments; ++segment)
        {
            const auto at = [segments](std::size_t r, std::size_t s)
            {
                return static_cast<std::uint16_t>(r * segments + s % segments);
            };

            for (const std::uint16_t index : { at(ring, segment), at(ring + 1, segment), at(ring, segment + 1), at(ring, segment + 1),
                                               at(ring + 1, segment), at(ring + 1, segment + 1) })
            {
                mesh.indices.push_back(index);
            }
        }
    }

    model.meshes.push_back(mesh);
    return model;
}

// A random skinning matrix (idJointMat rows) as an animation gives one: a turn of up to 70 degrees about
// the joint's own place 'centre', and a small shift.
Md5JointMat RandomJoint(std::mt19937 & random, float centre)
{
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    float axis[3] = { unit(random), unit(random), unit(random) };
    const float length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]) + 1e-6f;
    const float angle = unit(random) * 1.2f;
    const float s = std::sin(angle * 0.5f) / length;
    Md5JointQuat joint;
    joint.q = { axis[0] * s, axis[1] * s, axis[2] * s, std::cos(angle * 0.5f) };
    std::vector<Md5JointMat> mats;
    const int parent = -1;
    Md5ModelSpace(std::span<const int>(&parent, 1), std::span<const Md5JointQuat>(&joint, 1), mats);
    Md5JointMat mat = mats[0];

    // p' = R (p - c) + c + shift: the translation column is c - R c + shift.
    const float c[3] = { centre, 0.0f, 0.0f };

    for (std::size_t row = 0; row < 3; ++row)
    {
        mat[row * 4 + 3] = c[row] - (mat[row * 4] * c[0] + mat[row * 4 + 1] * c[1] + mat[row * 4 + 2] * c[2]) + unit(random) * 4.0f;
    }

    return mat;
}

// TransformVertsAndTangents' position: the weighted sum of the joints applied to the point.
std::array<float, 3> Skin(const std::vector<Md5JointMat> & joints, const float (&position)[3], const std::uint8_t (&slots)[4], const float (&weights)[4])
{
    std::array<float, 12> accum = {};

    for (std::size_t slot = 0; slot < 4; ++slot)
    {
        for (std::size_t k = 0; k < 12; ++k)
        {
            accum[k] += joints[slots[slot]][k] * weights[slot];
        }
    }

    std::array<float, 3> out;

    for (std::size_t row = 0; row < 3; ++row)
    {
        out[row] = accum[row * 4] * position[0] + accum[row * 4 + 1] * position[1] + accum[row * 4 + 2] * position[2] + accum[row * 4 + 3];
    }

    return out;
}

bool CookedMatchesOriginal(const Md5Model & model, float spacing, float uvTiles, const char * name)
{
    std::vector<std::uint8_t> file;
    SkinStats stats;
    std::string error;
    std::vector<SkinBatch> batches;

    if (!Check(CookSkin(model, file, stats, error), name) || !Check(ReadSkin(file, batches, error), name))
    {
        std::fprintf(stderr, "  %s\n", error.c_str());
        return false;
    }

    const Md5Mesh & mesh = model.meshes[0];
    bool passed = Check(stats.batches == batches.size() && stats.triangles == mesh.indices.size() / 3, "skin stats count the batches and triangles");
    std::size_t triangles = 0;
    std::vector<int> seen(mesh.indices.size() / 3, 0);

    for (const SkinBatch & batch : batches)
    {
        passed = passed && Check(batch.vertices.size() <= skin::kMaxBatchVertices && batch.palette.size() <= skin::kMaxPaletteJoints,
                                 "a batch within the VU1 caps");

        // Each cooked triangle is one of the mesh's, found by its corners' positions and UVs.
        for (std::size_t corner = 0; corner + 2 < batch.indices.size(); corner += 3)
        {
            ++triangles;
            bool found = false;

            for (std::size_t original = 0; original < seen.size() && !found; ++original)
            {
                bool same = true;

                for (std::size_t k = 0; k < 3 && same; ++k)
                {
                    const SkinVertex & cooked = batch.vertices[batch.indices[corner + k]];
                    const Md5Vertex & vertex = mesh.vertices[mesh.indices[3 * original + k]];

                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        same = same && std::fabs(cooked.position[axis] - vertex.position[axis]) < 0.01f;
                    }

                    for (std::size_t axis = 0; axis < 2; ++axis)
                    {
                        same = same && std::fabs(cooked.uv[axis] - vertex.uv[axis]) < 0.001f * std::max(1.0f, uvTiles);
                    }
                }

                if (same)
                {
                    ++seen[original];
                    found = true;
                }
            }

            passed = passed && Check(found, "every cooked triangle is one of the mesh's");
        }
    }

    passed = passed && Check(triangles == seen.size() && std::all_of(seen.begin(), seen.end(), [](int count)
    {
        return count == 1;
    }), "every triangle cooked once");

    // Skinned by random joints, every cooked vertex lands where id's skin puts the original.
    std::mt19937 random(1234);
    float worst = 0.0f;

    for (int round = 0; round < 4; ++round)
    {
        std::vector<Md5JointMat> joints;

        for (std::size_t joint = 0; joint < model.jointNames.size(); ++joint)
        {
            joints.push_back(RandomJoint(random, spacing * static_cast<float>(joint)));
        }

        for (const SkinBatch & batch : batches)
        {
            for (std::size_t corner = 0; corner < batch.indices.size(); ++corner)
            {
                const SkinVertex & cooked = batch.vertices[batch.indices[corner]];

                // The original vertex by position (the tube's vertices are distinct).
                for (const Md5Vertex & vertex : mesh.vertices)
                {
                    if (std::fabs(vertex.position[0] - cooked.position[0]) + std::fabs(vertex.position[1] - cooked.position[1]) +
                            std::fabs(vertex.position[2] - cooked.position[2]) >= 0.01f)
                    {
                        continue;
                    }

                    const float position[3] = { vertex.position[0], vertex.position[1], vertex.position[2] };
                    const std::uint8_t slots[4] = { vertex.joints[0], vertex.joints[1], vertex.joints[2], vertex.joints[3] };
                    const float weights[4] = { vertex.weights[0] / 255.0f, vertex.weights[1] / 255.0f, vertex.weights[2] / 255.0f,
                                               vertex.weights[3] / 255.0f };
                    const std::array<float, 3> expected = Skin(joints, position, slots, weights);
                    const float cookedPosition[3] = { cooked.position[0], cooked.position[1], cooked.position[2] };
                    const std::array<float, 3> actual = Skin(joints, cookedPosition, cooked.joints, cooked.weights);

                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        worst = std::max(worst, std::fabs(actual[axis] - expected[axis]));
                    }

                    break;
                }
            }
        }
    }

    // Weights in 1/4096 against id's 1/255 bytes, positions in s16 over a batch: well under 1/32 unit.
    return passed && Check(worst < 0.03f, "cooked vertices skin where id's do") && Check(stats.positionError < 0.002f, "position quantization") &&
           Check(stats.weightError < 0.1f, "weight quantization");
}

bool Refusals()
{
    std::vector<std::uint8_t> file;
    SkinStats stats;
    std::string error;
    std::vector<SkinBatch> batches;
    bool passed = Check(CookSkin(Tube(10, 12, 4, 16.0f, 1.0f), file, stats, error), "the tube cooks");

    // A changed byte in any section fails its checksum.
    std::vector<std::uint8_t> tampered = file;
    tampered[tampered.size() - 40] ^= 1U;
    passed = passed && Check(!ReadSkin(tampered, batches, error), "a tampered packet is refused");

    // A batch record that disagrees with its packet, its checksum fixed, is refused by the packet walk.
    tampered = file;
    const std::uint32_t batchesOffset = ReadLe32(tampered.data() + skin::kHeaderBytes + 16U * 2U);
    const std::uint32_t batchesBytes = ReadLe32(tampered.data() + skin::kHeaderBytes + 16U * 2U + 4U);
    tampered[batchesOffset + 6] = static_cast<std::uint8_t>(tampered[batchesOffset + 6] - 1U); // vertexCount
    const std::uint32_t sum = Fnv1a32(std::span<const std::uint8_t>(tampered.data() + batchesOffset, batchesBytes));
    std::memcpy(tampered.data() + skin::kHeaderBytes + 16U * 2U + 12U, &sum, 4);
    passed = passed && Check(!ReadSkin(tampered, batches, error) && error.find("checksum") == std::string::npos, "a record disagreeing with its packet");

    // A trailing byte and a truncated file.
    tampered = file;
    tampered.push_back(0);
    passed = passed && Check(!ReadSkin(tampered, batches, error), "a file longer than its header says");
    tampered.assign(file.begin(), file.end() - 16);
    passed = passed && Check(!ReadSkin(tampered, batches, error), "a truncated file");

    // More joints than a byte names.
    Md5Model wide = Tube(4, 6, 2, 16.0f, 1.0f);

    while (wide.jointNames.size() <= skin::kMaxJoints)
    {
        wide.jointNames.push_back("extra");
        wide.parents.push_back(0);
    }

    return passed && Check(!CookSkin(wide, file, stats, error), "a model with more joints than a byte names");
}

// An eye as id's heads build one: a quad, the upright triangle behind it (its origin) and one in
// front (its focus), each its own island.
Md5Mesh Eye(bool focus)
{
    Md5Mesh mesh;
    mesh.material = "models/characters/common/lefteye";
    mesh.meshJoints = { 0 };
    const std::array<std::array<float, 3>, 10> positions = { { { 5.0f, -1.0f, -1.0f }, { 5.0f, 1.0f, -1.0f }, { 5.0f, 1.0f, 1.0f }, { 5.0f, -1.0f, 1.0f },
                                                               { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f },
                                                               { 20.0f, 0.0f, 0.0f }, { 21.0f, 0.0f, 0.0f }, { 20.0f, 0.0f, 1.0f } } };

    for (const std::array<float, 3> & position : positions)
    {
        Md5Vertex vertex;
        vertex.position = position;
        vertex.weights = { 255, 0, 0, 0 };
        mesh.vertices.push_back(vertex);
    }

    mesh.indices = { 0, 1, 2, 0, 2, 3, 4, 5, 6 };

    if (focus)
    {
        mesh.indices.insert(mesh.indices.end(), { 7, 8, 9 });
    }

    return mesh;
}

bool Eyeball()
{
    // The origin triangle's normal is -y and the focus lies along +x: u = 0.5 - y, v = 0.5 + z from
    // the origin triangle's centre (0.5, 0, 0.5); the marks are dropped.
    Md5Mesh mesh = Eye(true);
    std::string error;
    bool passed = Check(BakeEyeballDeform(mesh, error) && mesh.eyeball && mesh.indices.size() == 6, "an eye bakes and drops its marks");
    const auto near = [](const std::array<float, 2> & uv, float u, float v)
    {
        return std::fabs(uv[0] - u) < 1e-5f && std::fabs(uv[1] - v) < 1e-5f;
    };
    passed = passed && Check(near(mesh.vertices[0].uv, 1.5f, -1.0f) && near(mesh.vertices[2].uv, -0.5f, 1.0f), "an eye's UVs are id's projection");

    Md5Mesh unmarked = Eye(false);
    const std::vector<std::uint16_t> indices = unmarked.indices;
    passed = passed && Check(!BakeEyeballDeform(unmarked, error) && !unmarked.eyeball && unmarked.indices == indices, "an eye without its focus is refused");

    // The cooked surface carries the flag.
    Md5Model model = Tube(4, 6, 2, 16.0f, 1.0f);
    model.meshes.push_back(mesh);
    std::vector<std::uint8_t> file;
    SkinStats stats;
    passed = passed && Check(CookSkin(model, file, stats, error), "a model with an eye cooks");
    std::unique_ptr<std::uint64_t[]> copy(new std::uint64_t[(file.size() + 7) / 8 + 1]);
    std::memcpy(copy.get(), file.data(), file.size());
    skin::Sections sections;
    passed = passed && Check(skin::Validate(static_cast<const std::uint8_t *>(static_cast<const void *>(copy.get())), static_cast<std::uint32_t>(file.size()),
                                            sections) == nullptr &&
                                 sections.surfaceCount == 2 && sections.surfaces[0].flags == 0 && sections.surfaces[1].flags == skin::kSurfaceEyeball,
                             "the eye's surface is flagged");
    return passed;
}

// The vertex numbers (v3): each batch vertex's index in id's surface, so an overlay's triangle (id's
// vertex numbers) finds a batch of its surface that holds all three of its corners.
bool VertexNumbers()
{
    const Md5Model model = Tube(40, 16, 8, 24.0f, 40.0f);
    std::vector<std::uint8_t> file;
    SkinStats stats;
    std::string error;
    bool passed = Check(CookSkin(model, file, stats, error), "a long tube cooks");
    std::unique_ptr<std::uint64_t[]> copy(new std::uint64_t[(file.size() + 7) / 8 + 1]);
    std::memcpy(copy.get(), file.data(), file.size());
    skin::Sections sections;
    passed = passed && Check(skin::Validate(static_cast<const std::uint8_t *>(static_cast<const void *>(copy.get())), static_cast<std::uint32_t>(file.size()),
                                            sections) == nullptr,
                             "the tube validates");

    if (!passed)
    {
        return false;
    }

    const Md5Mesh & mesh = model.meshes[0];
    std::uint32_t total = 0;
    bool inRange = true;

    for (std::uint32_t index = 0; index < sections.batchCount; ++index)
    {
        const skin::BatchRecord & batch = sections.batches[index];
        total += batch.vertexCount;

        for (std::uint32_t vertex = 0; vertex < batch.vertexCount; ++vertex)
        {
            inRange = inRange && sections.vertexNumbers[batch.firstVertex + vertex] < mesh.vertices.size();
        }
    }

    passed = passed && Check(total == sections.vertexNumberCount && inRange, "every batch vertex names one of the mesh's");
    bool found = true;

    for (std::size_t corner = 0; corner < mesh.indices.size(); corner += 3)
    {
        bool held = false;

        for (std::uint32_t index = 0; index < sections.batchCount && !held; ++index)
        {
            const skin::BatchRecord & batch = sections.batches[index];
            const std::uint16_t * numbers = sections.vertexNumbers + batch.firstVertex;
            const auto holds = [&](std::uint16_t vertex)
            {
                return std::find(numbers, numbers + batch.vertexCount, vertex) != numbers + batch.vertexCount;
            };
            held = holds(mesh.indices[corner]) && holds(mesh.indices[corner + 1]) && holds(mesh.indices[corner + 2]);
        }

        found = found && held;
    }

    passed = passed && Check(found, "every triangle of the mesh lies in a batch holding its three corners");

    // A batch whose first vertex skips one is refused.
    if (sections.batchCount > 1)
    {
        std::vector<std::uint8_t> bad = file;
        const std::uint32_t batchesAt = static_cast<std::uint32_t>(static_cast<const std::uint8_t *>(static_cast<const void *>(sections.batches)) -
                                                                   static_cast<const std::uint8_t *>(static_cast<const void *>(copy.get())));
        const std::size_t field = batchesAt + sizeof(skin::BatchRecord) + offsetof(skin::BatchRecord, firstVertex);
        bad[field] = static_cast<std::uint8_t>(bad[field] + 1U);
        std::memcpy(copy.get(), bad.data(), bad.size());
        skin::Sections refused;
        passed = passed && Check(skin::Validate(static_cast<const std::uint8_t *>(static_cast<const void *>(copy.get())), static_cast<std::uint32_t>(bad.size()),
                                                refused) != nullptr,
                                 "a batch whose vertex numbers do not follow the last's is refused");
    }

    return passed;
}

// Two flat 64-unit squares side by side sharing one UV square, the left one mirrored (its tangent along
// -x, bitangent sign -1), under one joint, the normal map rippling: its batches split by sign, and the
// bake keeps one layer, every fit of the half that came second a reflection across x.
bool Bump()
{
    Md5Model model;
    model.jointNames = { "origin" };
    model.parents = { -1 };
    Md5Mesh mesh;
    mesh.material = "textures/test/mirrored";
    static constexpr int kSteps = 8;

    for (const float side : { 1.0f, -1.0f })
    {
        const std::uint16_t first = static_cast<std::uint16_t>(mesh.vertices.size());

        for (int y = 0; y <= kSteps; ++y)
        {
            for (int x = 0; x <= kSteps; ++x)
            {
                Md5Vertex vertex;
                vertex.position = { side * 8.0f * static_cast<float>(x), 8.0f * static_cast<float>(y), 0.0f };
                vertex.uv = { static_cast<float>(x) / kSteps, static_cast<float>(y) / kSteps };
                vertex.weights = { 255, 0, 0, 0 };
                vertex.normal = { 0.0f, 0.0f, 1.0f };
                vertex.tangent = { side, 0.0f, 0.0f };
                vertex.bitangentSign = side;
                mesh.vertices.push_back(vertex);
            }
        }

        for (int y = 0; y < kSteps; ++y)
        {
            for (int x = 0; x < kSteps; ++x)
            {
                const auto at = [first](int cx, int cy)
                {
                    return static_cast<std::uint16_t>(first + cy * (kSteps + 1) + cx);
                };

                for (const std::uint16_t index : { at(x, y), at(x + 1, y), at(x, y + 1), at(x, y + 1), at(x + 1, y), at(x + 1, y + 1) })
                {
                    mesh.indices.push_back(index);
                }
            }
        }
    }

    model.meshes.push_back(mesh);

    // A tangent-space normal map of ripples along both axes, decoded as DecodeBimage gives one.
    RgbaImage normal;
    normal.Allocate(64, 64);

    for (int y = 0; y < 64; ++y)
    {
        for (int x = 0; x < 64; ++x)
        {
            const float nx = 0.4f * std::sin(6.2831853f * static_cast<float>(x) / 16.0f);
            const float ny = 0.3f * std::cos(6.2831853f * static_cast<float>(y) / 16.0f);
            const float length = std::sqrt(nx * nx + ny * ny + 1.0f);
            std::uint8_t * texel = normal.At(x, y);
            texel[0] = static_cast<std::uint8_t>(std::lround((nx / length * 0.5f + 0.5f) * 255.0f));
            texel[1] = static_cast<std::uint8_t>(std::lround((ny / length * 0.5f + 0.5f) * 255.0f));
            texel[2] = static_cast<std::uint8_t>(std::lround((1.0f / length * 0.5f + 0.5f) * 255.0f));
            texel[3] = 255;
        }
    }

    const BumpSource sources[] = { { &normal, 64, 64, true } };
    std::vector<std::uint8_t> file;
    SkinStats stats;
    std::string error;
    std::vector<SkinBump> bakes;
    bool passed = Check(CookSkin(model, file, stats, error, sources, &bakes), "a mirrored bumped surface cooks") &&
                  Check(stats.bumpedSurfaces == 1 && bakes.size() == 1 && bakes[0].mesh == 0, "its bake comes back");

    if (!passed)
    {
        return false;
    }

    const BumpBake & bake = bakes[0].bake;
    struct alignas(16) Qword
    {
        std::uint8_t bytes[16];
    };

    std::unique_ptr<Qword[]> copy(new Qword[(file.size() + 15) / 16]);
    std::memcpy(copy.get(), file.data(), file.size());
    skin::Sections sections;
    passed = Check(skin::Validate(static_cast<const std::uint8_t *>(static_cast<const void *>(copy.get())), static_cast<std::uint32_t>(file.size()),
                                  sections) == nullptr,
                   "the target takes a bumped skin") &&
             Check(sections.bumpSurfaceCount == 1 && sections.bumpFitCount == sections.batchCount && (sections.surfaces[0].flags & skin::kSurfaceBumped) != 0,
                   "a bump record and a fit per batch");

    // Each batch one side: its triangles' first corners share a bitangent sign.
    for (std::uint32_t index = 0; passed && index < sections.batchCount; ++index)
    {
        const skin::BatchRecord & batch = sections.batches[index];
        const std::uint16_t * numbers = sections.vertexNumbers + batch.firstVertex;
        bool left = false;
        bool right = false;

        for (std::uint32_t vertex = 0; vertex < batch.vertexCount; ++vertex)
        {
            (mesh.vertices[numbers[vertex]].bitangentSign > 0.0f ? right : left) = true;
        }

        passed = Check(!(left && right) && (batch.pad & skin::kBatchBumped) != 0 && (batch.pad & skin::kBatchLightSlotMask) < batch.paletteCount,
                       "a bumped batch holds one side and names its light slot");
    }

    // One layer; the half that claimed second reflected across x onto the first.
    std::size_t reflections = 0;

    for (std::uint32_t index = 0; index < sections.bumpFitCount; ++index)
    {
        const float * m = sections.bumpFits[index].matrix;
        const float det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
        reflections += det < 0.0f && std::fabs(m[0] + 1.0f) < 0.05f && std::fabs(m[4] - 1.0f) < 0.05f && std::fabs(m[8] - 1.0f) < 0.05f ? 1U : 0U;
        passed = passed && Check(std::fabs(std::fabs(det) - 1.0f) < 0.01f && sections.bumpFits[index].layer == 0, "every fit is orthogonal, on layer 0");
    }

    std::size_t leftBatches = 0;

    for (std::uint32_t index = 0; index < sections.batchCount; ++index)
    {
        leftBatches += mesh.vertices[sections.vertexNumbers[sections.batches[index].firstVertex]].bitangentSign < 0.0f ? 1U : 0U;
    }

    passed = passed && Check(bake.layers.size() == 1 && sections.bumpSurfaces[0].layers == 1 && bake.layers[0].size() == 4,
                             "one layer, with mips down to 8") &&
             Check(reflections == std::min(leftBatches, sections.batchCount - leftBatches) && reflections > 0, "the second half reflects onto the first") &&
             Check(bake.stats.texelMean < 3.0f && bake.stats.texelP99 < 10.0f && bake.stats.fitP99 < 1.0f, "the palette holds the ripples");

    // Entries are unit normals; a bumped surface's batches all have fits; a tampered fit is refused.
    for (std::uint32_t entry = 0; passed && entry < skin::kBumpPaletteEntries; ++entry)
    {
        const skin::BumpEntry & e = sections.bumpPalettes[entry];
        const float length = std::sqrt(static_cast<float>(e.normal[0] * e.normal[0] + e.normal[1] * e.normal[1] + e.normal[2] * e.normal[2]));
        passed = Check(std::fabs(length - 127.0f) < 2.0f && e.pad == 0, "palette entries are unit normals");
    }

    std::vector<std::uint8_t> tampered = file;
    const std::uint32_t fitsAt = ReadLe32(file.data() + skin::kHeaderBytes + 16U * static_cast<std::uint32_t>(skin::Section::BumpFits));
    WriteLe32(tampered.data() + fitsAt, std::bit_cast<std::uint32_t>(2.0f));
    const std::uint8_t * const entry = tampered.data() + skin::kHeaderBytes + 16U * static_cast<std::uint32_t>(skin::Section::BumpFits);
    const std::uint32_t fitsBytes = ReadLe32(entry + 4);
    WriteLe32(tampered.data() + skin::kHeaderBytes + 16U * static_cast<std::uint32_t>(skin::Section::BumpFits) + 12U,
              Fnv1a32({ tampered.data() + fitsAt, fitsBytes }));
    std::vector<SkinBatch> batches;
    passed = passed && Check(!ReadSkin(tampered, batches, error), "a fit out of range is refused");
    return passed;
}

} // namespace

int main()
{
    // A small tube, one long enough for many batches with UVs tiling past the s16 range of 1/4096,
    // and one with many joints for palettes past one batch's.
    if (!CookedMatchesOriginal(Tube(6, 8, 3, 20.0f, 1.0f), 20.0f, 1.0f, "a small tube") ||
        !CookedMatchesOriginal(Tube(40, 16, 8, 24.0f, 40.0f), 24.0f, 40.0f, "a long tiled tube") ||
        !CookedMatchesOriginal(Tube(60, 10, 40, 6.0f, 4.0f), 6.0f, 4.0f, "a tube of many joints") || !Refusals() || !Eyeball() || !VertexNumbers() ||
        !Bump())
    {
        return 1;
    }

    std::puts("Skin tests passed.");
    return 0;
}
