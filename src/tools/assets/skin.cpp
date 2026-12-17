// ================================================================================================
// File: skin.cpp
// Brief: Cook an md5 mesh into a D3SK skinned mesh and read one back (see skin.h; the layout is
// src/ps2/renderer/skin_format.h's).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/skin.h"

#include "assets/bytes.h"
#include "ps2/renderer/skin_format.h"
#include "ps2/renderer/vif.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>

namespace assets
{
namespace
{

namespace skin = ps2::renderer::skin;
namespace dma = ps2::renderer::dma;

// A batch at most: kMaxBatchVertices vertices, kMaxPaletteJoints joints and the triangles whose
// entries fill the rest of the input half (2 + 85 + 4 x 40 + 3 x 16 = 295 qwords).
static constexpr std::size_t kMaxBatchTriangles =
    ((skin::kBatchQwords - skin::kHeaderQwords - skin::kVertexQwords * skin::kMaxBatchVertices - skin::kPaletteJointQwords * skin::kMaxPaletteJoints) *
     4U) / 3U;
static_assert(skin::kHeaderQwords + (3U * kMaxBatchTriangles + 3U) / 4U + skin::kVertexQwords * skin::kMaxBatchVertices +
                      skin::kPaletteJointQwords * skin::kMaxPaletteJoints <=
                  skin::kBatchQwords,
              "a full batch overflows the input half");

static constexpr float kMaxQuantized = 32767.0f;

std::int16_t Quantize(float value, float offset, float scale)
{
    const float steps = std::round((value - offset) / scale);
    return static_cast<std::int16_t>(std::clamp(steps, -kMaxQuantized, kMaxQuantized));
}

// The offset (the centre) and scale (one step) that spread 'low' to 'high' over the s16 range.
void Range(const float * low, const float * high, std::size_t axes, float * offset, float & scale)
{
    float extent = 0.0f;

    for (std::size_t axis = 0; axis < axes; ++axis)
    {
        offset[axis] = (low[axis] + high[axis]) * 0.5f;
        extent = std::max(extent, (high[axis] - low[axis]) * 0.5f);
    }

    scale = extent > 0.0f ? extent / kMaxQuantized : 1.0f / 4096.0f;
}

void PutWord(std::vector<std::uint8_t> & out, std::uint32_t value)
{
    out.push_back(static_cast<std::uint8_t>(value));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value >> 16));
    out.push_back(static_cast<std::uint8_t>(value >> 24));
}

void PutHalves(std::vector<std::uint8_t> & out, std::int32_t a, std::int32_t b)
{
    PutWord(out, static_cast<std::uint16_t>(a) | (static_cast<std::uint32_t>(static_cast<std::uint16_t>(b)) << 16));
}

void Pad(std::vector<std::uint8_t> & out, std::size_t alignment)
{
    while (out.size() % alignment != 0)
    {
        out.push_back(0);
    }
}

std::int32_t SignedHalf(const std::uint8_t * bytes)
{
    return static_cast<std::int16_t>(ReadLe16(bytes));
}

// A 16-byte aligned copy of a file, as the target holds one.
struct alignas(16) Block
{
    std::uint8_t bytes[16];
};

static constexpr Md5BatchCaps kCaps = { skin::kMaxBatchVertices, skin::kMaxPaletteJoints, kMaxBatchTriangles };

// The mesh's batches; a bumped mesh's cut apart by its triangles' bitangent sign (the first corner's),
// the positive ones first, each plan's triangles still the mesh's.
bool PlanBatches(const Md5Mesh & mesh, bool bySign, std::vector<Md5BatchPlan> & plans)
{
    plans.clear();

    if (!bySign)
    {
        return BuildMd5Batches(mesh, kCaps, true, plans);
    }

    for (const float sign : { 1.0f, -1.0f })
    {
        Md5Mesh half;
        half.material = mesh.material;
        half.vertices = mesh.vertices;
        std::vector<std::uint32_t> kept;

        for (std::size_t triangle = 0; triangle < mesh.indices.size() / 3; ++triangle)
        {
            if (mesh.vertices[mesh.indices[3 * triangle]].bitangentSign == sign)
            {
                kept.push_back(static_cast<std::uint32_t>(triangle));
                half.indices.insert(half.indices.end(), mesh.indices.begin() + static_cast<std::ptrdiff_t>(3 * triangle),
                                    mesh.indices.begin() + static_cast<std::ptrdiff_t>(3 * triangle + 3));
            }
        }

        if (kept.empty())
        {
            continue;
        }

        std::vector<Md5BatchPlan> halfPlans;

        if (!BuildMd5Batches(half, kCaps, true, halfPlans))
        {
            return false;
        }

        for (Md5BatchPlan & plan : halfPlans)
        {
            for (std::uint32_t & triangle : plan.triangles)
            {
                triangle = kept[triangle];
            }

            plans.push_back(std::move(plan));
        }
    }

    return true;
}

} // namespace

bool CookSkin(const Md5Model & model, std::vector<std::uint8_t> & file, SkinStats & stats, std::string & error, std::span<const BumpSource> bumps,
              std::vector<SkinBump> * bakes)
{
    stats = SkinStats();
    file.clear();
    error.clear();

    if (model.jointNames.empty() || model.jointNames.size() > skin::kMaxJoints || model.meshes.empty() ||
        (!bumps.empty() && bumps.size() != model.meshes.size()))
    {
        error = "no joints, more than a byte can name, no meshes, or bump sources not one per mesh";
        return false;
    }

    std::vector<std::uint8_t> strings;
    std::vector<skin::BumpSurfaceRecord> bumpSurfaces;
    std::vector<skin::BumpFitRecord> bumpFits;
    std::vector<skin::BumpEntry> bumpPalettes;
    std::vector<std::vector<Md5BatchPlan> > surfacePlans;
    std::vector<skin::SurfaceRecord> surfaces;
    std::vector<skin::BatchRecord> batches;
    std::vector<std::uint8_t> palette;
    std::vector<std::uint8_t> packets;
    std::vector<std::uint16_t> vertexNumbers;

    for (std::size_t meshIndex = 0; meshIndex < model.meshes.size(); ++meshIndex)
    {
        const Md5Mesh & mesh = model.meshes[meshIndex];

        if (mesh.indices.empty())
        {
            continue;
        }

        if (meshIndex > 0xFFFFU)
        {
            error = "more meshes than a surface record names";
            return false;
        }

        std::vector<Md5BatchPlan> plans;
        const bool bumped = !bumps.empty() && bumps[meshIndex].normal != nullptr;

        if (!PlanBatches(mesh, bumped, plans))
        {
            error = "mesh " + std::to_string(meshIndex) + " (" + mesh.material + ") has a triangle needing more than " +
                    std::to_string(skin::kMaxPaletteJoints) + " joints";
            return false;
        }

        // A bumped surface's bake: its record, a fit per batch and its palette, and the bake for the D3TX.
        BumpBake bake;

        if (bumped)
        {
            if (!BakeBump(mesh, plans, bumps[meshIndex], bake, error))
            {
                error = "mesh " + std::to_string(meshIndex) + " (" + mesh.material + "): " + error;
                return false;
            }

            skin::BumpSurfaceRecord record = {};
            record.surface = static_cast<std::uint32_t>(surfaces.size());
            record.firstFit = static_cast<std::uint32_t>(bumpFits.size());
            record.layers = static_cast<std::uint16_t>(bake.layers.size());
            record.width = static_cast<std::uint16_t>(bake.width);
            record.height = static_cast<std::uint16_t>(bake.height);
            bumpSurfaces.push_back(record);

            for (std::size_t batch = 0; batch < plans.size(); ++batch)
            {
                skin::BumpFitRecord fit = {};
                std::copy(bake.fits[batch].begin(), bake.fits[batch].end(), fit.matrix);
                fit.layer = bake.fitLayers[batch];
                bumpFits.push_back(fit);
            }

            for (const std::array<std::int8_t, 3> & entry : bake.palette)
            {
                bumpPalettes.push_back({ { entry[0], entry[1], entry[2] }, 0 });
            }

            ++stats.bumpedSurfaces;
        }

        skin::SurfaceRecord surface = {};
        surface.materialOffset = static_cast<std::uint32_t>(strings.size());
        surface.mesh = static_cast<std::uint16_t>(meshIndex);
        surface.flags = static_cast<std::uint16_t>((mesh.eyeball ? skin::kSurfaceEyeball : 0U) | (bumped ? skin::kSurfaceBumped : 0U));
        surface.firstBatch = static_cast<std::uint32_t>(batches.size());
        surface.batchCount = static_cast<std::uint32_t>(plans.size());
        strings.insert(strings.end(), mesh.material.begin(), mesh.material.end());
        strings.push_back(0);
        surfaces.push_back(surface);
        stats.vertices += mesh.vertices.size();
        stats.triangles += mesh.indices.size() / 3;

        for (std::size_t planIndex = 0; planIndex < plans.size(); ++planIndex)
        {
            const Md5BatchPlan & plan = plans[planIndex];
            const std::size_t count = plan.vertices.size();
            const std::size_t entries = 3 * plan.triangles.size();
            const std::uint32_t entryQwords = static_cast<std::uint32_t>((entries + 3) / 4);
            const std::uint32_t base = skin::kHeaderQwords + entryQwords;

            // Dequantisation: positions and UVs over the batch's own bounds.
            float low[3] = { 1e30f, 1e30f, 1e30f };
            float high[3] = { -1e30f, -1e30f, -1e30f };
            float uvLow[2] = { 1e30f, 1e30f };
            float uvHigh[2] = { -1e30f, -1e30f };

            for (const std::uint16_t index : plan.vertices)
            {
                const Md5Vertex & vertex = mesh.vertices[index];

                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    low[axis] = std::min(low[axis], vertex.position[axis]);
                    high[axis] = std::max(high[axis], vertex.position[axis]);
                }

                for (std::size_t axis = 0; axis < 2; ++axis)
                {
                    uvLow[axis] = std::min(uvLow[axis], vertex.uv[axis]);
                    uvHigh[axis] = std::max(uvHigh[axis], vertex.uv[axis]);
                }
            }

            skin::BatchRecord record = {};
            record.packetOffset = static_cast<std::uint32_t>(packets.size());
            record.vertexCount = static_cast<std::uint8_t>(count);
            record.paletteCount = static_cast<std::uint8_t>(plan.joints.size());
            record.entryCount = static_cast<std::uint16_t>(entries);
            record.pad = bumped ? static_cast<std::uint16_t>(skin::kBatchBumped | bake.lightSlots[planIndex]) : std::uint16_t(0);
            record.firstPalette = static_cast<std::uint32_t>(palette.size());
            record.firstVertex = static_cast<std::uint32_t>(vertexNumbers.size());
            vertexNumbers.insert(vertexNumbers.end(), plan.vertices.begin(), plan.vertices.end());
            Range(low, high, 3, record.positionOffset, record.positionScale);
            Range(uvLow, uvHigh, 2, record.uvOffset, record.uvScale);
            palette.insert(palette.end(), plan.joints.begin(), plan.joints.end());

            const auto slotOf = [&plan](std::uint8_t joint)
            {
                return static_cast<std::uint32_t>(std::lower_bound(plan.joints.begin(), plan.joints.end(), joint) - plan.joints.begin());
            };

            // The packet: header, entries, then positions, UVs and joints a vertex at kVertexQwords
            // apart, its count to ITOP.
            std::vector<std::uint8_t> packet;
            PutWord(packet, dma::VifStcycl(1U, 1U));
            PutWord(packet, dma::VifUnpack(dma::UnpackFormat::V4_32, 2U, 0U, true, false));
            PutWord(packet, std::bit_cast<std::uint32_t>(record.positionOffset[0]));
            PutWord(packet, std::bit_cast<std::uint32_t>(record.positionOffset[1]));
            PutWord(packet, std::bit_cast<std::uint32_t>(record.positionOffset[2]));
            PutWord(packet, entryQwords);
            PutWord(packet, std::bit_cast<std::uint32_t>(record.positionScale));
            PutWord(packet, std::bit_cast<std::uint32_t>(record.uvScale));
            PutWord(packet, std::bit_cast<std::uint32_t>(record.uvOffset[0]));
            PutWord(packet, std::bit_cast<std::uint32_t>(record.uvOffset[1]));
            PutWord(packet, dma::VifUnpack(dma::UnpackFormat::V4_16, entryQwords, skin::kHeaderQwords, true, true));

            for (std::size_t entry = 0; entry < 4U * entryQwords; entry += 2)
            {
                std::uint32_t pair = 0;

                for (std::size_t lane = 0; lane < 2; ++lane)
                {
                    std::uint32_t value = skin::kEntryAdc | base;

                    if (entry + lane < entries)
                    {
                        const std::size_t corner = entry + lane;
                        const std::uint16_t index = mesh.indices[3 * plan.triangles[corner / 3] + corner % 3];
                        const std::size_t local = static_cast<std::size_t>(
                            std::find(plan.vertices.begin(), plan.vertices.end(), index) - plan.vertices.begin());
                        value = (base + skin::kVertexQwords * static_cast<std::uint32_t>(local)) | (corner % 3 != 2 ? skin::kEntryAdc : 0U);
                    }

                    pair |= value << (16U * lane);
                }

                PutWord(packet, pair);
            }

            PutWord(packet, dma::VifStcycl(skin::kVertexQwords, 1U));
            PutWord(packet, dma::VifUnpack(dma::UnpackFormat::V4_16, static_cast<std::uint32_t>(count), base, true, false));
            std::vector<std::array<std::int32_t, 3> > weights(count);

            for (std::size_t local = 0; local < count; ++local)
            {
                const Md5Vertex & vertex = mesh.vertices[plan.vertices[local]];

                // Weights in 1/4096 of id's bytes over 255; the fourth is 1 less the others, so a
                // sum past 1 comes off the heaviest.
                std::int32_t sum = 0;

                for (std::size_t slot = 0; slot < 3; ++slot)
                {
                    weights[local][slot] = static_cast<std::int32_t>(std::lround(vertex.weights[slot] * static_cast<double>(skin::kWeightOne) / 255.0));
                    sum += weights[local][slot];
                }

                if (sum > static_cast<std::int32_t>(skin::kWeightOne))
                {
                    weights[local][0] -= sum - static_cast<std::int32_t>(skin::kWeightOne);
                }

                PutHalves(packet, Quantize(vertex.position[0], record.positionOffset[0], record.positionScale),
                          Quantize(vertex.position[1], record.positionOffset[1], record.positionScale));
                PutHalves(packet, Quantize(vertex.position[2], record.positionOffset[2], record.positionScale), weights[local][0]);
            }

            PutWord(packet, dma::VifUnpack(dma::UnpackFormat::V4_16, static_cast<std::uint32_t>(count), base + 1U, true, false));

            for (std::size_t local = 0; local < count; ++local)
            {
                const Md5Vertex & vertex = mesh.vertices[plan.vertices[local]];
                PutHalves(packet, Quantize(vertex.uv[0], record.uvOffset[0], record.uvScale), Quantize(vertex.uv[1], record.uvOffset[1], record.uvScale));
                PutHalves(packet, weights[local][1], weights[local][2]);
            }

            PutWord(packet, dma::VifUnpack(dma::UnpackFormat::V4_8, static_cast<std::uint32_t>(count), base + 2U, true, true));

            for (std::size_t local = 0; local < count; ++local)
            {
                const Md5Vertex & vertex = mesh.vertices[plan.vertices[local]];
                std::uint32_t joints = 0;

                // A slot without weight takes the first joint's offset: it multiplies by zero.
                for (std::size_t slot = 0; slot < 4; ++slot)
                {
                    const std::uint8_t joint = vertex.weights[slot] != 0 ? vertex.joints[slot] : vertex.joints[0];
                    joints |= (slotOf(joint) * skin::kPaletteJointQwords) << (8U * slot);
                }

                PutWord(packet, joints);
            }

            PutWord(packet, dma::VifItop(static_cast<std::uint32_t>(count)));

            while (packet.size() % 16 != 0)
            {
                PutWord(packet, dma::kVifNop);
            }

            record.packetQwords = static_cast<std::uint16_t>(packet.size() / 16);
            packets.insert(packets.end(), packet.begin(), packet.end());
            batches.push_back(record);
            stats.batchedVertices += count;
            stats.paletteJoints += plan.joints.size();
        }

        surfacePlans.push_back(std::move(plans));

        if (bumped && bakes != nullptr)
        {
            bakes->push_back({ static_cast<std::uint32_t>(meshIndex), std::move(bake) });
        }
    }

    // Header, directory, then the sections: strings, surfaces, batches and palette 16-byte aligned,
    // the packets 64-byte aligned.
    std::vector<std::uint8_t> sections[skin::kSectionCount];
    sections[0] = strings;
    sections[1].resize(surfaces.size() * sizeof(skin::SurfaceRecord));
    std::memcpy(sections[1].data(), surfaces.data(), sections[1].size());
    sections[2].resize(batches.size() * sizeof(skin::BatchRecord));
    std::memcpy(sections[2].data(), batches.data(), sections[2].size());
    sections[3] = palette;
    sections[4] = packets;

    for (const std::uint16_t number : vertexNumbers)
    {
        sections[5].push_back(static_cast<std::uint8_t>(number & 0xFFU));
        sections[5].push_back(static_cast<std::uint8_t>(number >> 8));
    }

    sections[6].resize(bumpSurfaces.size() * sizeof(skin::BumpSurfaceRecord));
    std::memcpy(sections[6].data(), bumpSurfaces.data(), sections[6].size());
    sections[7].resize(bumpFits.size() * sizeof(skin::BumpFitRecord));
    std::memcpy(sections[7].data(), bumpFits.data(), sections[7].size());
    sections[8].resize(bumpPalettes.size() * sizeof(skin::BumpEntry));
    std::memcpy(sections[8].data(), bumpPalettes.data(), sections[8].size());

    const std::uint32_t counts[skin::kSectionCount] = { static_cast<std::uint32_t>(strings.size()), static_cast<std::uint32_t>(surfaces.size()),
                                                        static_cast<std::uint32_t>(batches.size()), static_cast<std::uint32_t>(palette.size()),
                                                        static_cast<std::uint32_t>(packets.size() / 16),
                                                        static_cast<std::uint32_t>(vertexNumbers.size()),
                                                        static_cast<std::uint32_t>(bumpSurfaces.size()), static_cast<std::uint32_t>(bumpFits.size()),
                                                        static_cast<std::uint32_t>(bumpSurfaces.size()) };
    std::uint32_t offsets[skin::kSectionCount] = {};
    std::size_t end = skin::kDirectoryBytes;

    for (std::size_t index = 0; index < skin::kSectionCount; ++index)
    {
        const std::size_t alignment = index == static_cast<std::size_t>(skin::Section::Packets) ? skin::kPacketAlignment : 16U;
        end = (end + alignment - 1) / alignment * alignment;
        offsets[index] = static_cast<std::uint32_t>(end);
        end += sections[index].size();
    }

    end = (end + 15) / 16 * 16;
    PutWord(file, skin::kMagic);
    PutWord(file, skin::kVersion);
    PutWord(file, skin::kConverterVersion);
    PutWord(file, static_cast<std::uint32_t>(end));
    PutWord(file, static_cast<std::uint32_t>(model.jointNames.size()));
    PutWord(file, static_cast<std::uint32_t>(surfaces.size()));
    PutWord(file, static_cast<std::uint32_t>(batches.size()));
    PutWord(file, static_cast<std::uint32_t>(palette.size()));

    for (std::size_t index = 0; index < skin::kSectionCount; ++index)
    {
        PutWord(file, offsets[index]);
        PutWord(file, static_cast<std::uint32_t>(sections[index].size()));
        PutWord(file, counts[index]);
        PutWord(file, Fnv1a32(sections[index]));
    }

    for (std::size_t index = 0; index < skin::kSectionCount; ++index)
    {
        file.resize(offsets[index], 0);
        file.insert(file.end(), sections[index].begin(), sections[index].end());
    }

    Pad(file, 16);
    stats.surfaces = surfaces.size();
    stats.batches = batches.size();
    stats.packetBytes = packets.size();
    stats.fileBytes = file.size();

    // The target's reader takes it, and its vertices lie within the quantization of id's.
    std::vector<SkinBatch> read;

    if (!ReadSkin(file, read, error))
    {
        error = "the cooked file is refused: " + error;
        return false;
    }

    std::size_t batchIndex = 0;

    for (std::size_t surfaceIndex = 0; surfaceIndex < surfaces.size(); ++surfaceIndex)
    {
        const Md5Mesh & mesh = model.meshes[surfaces[surfaceIndex].mesh];

        for (const Md5BatchPlan & plan : surfacePlans[surfaceIndex])
        {
            const SkinBatch & batch = read[batchIndex++];

            for (std::size_t local = 0; local < plan.vertices.size(); ++local)
            {
                const Md5Vertex & original = mesh.vertices[plan.vertices[local]];
                const SkinVertex & cooked = batch.vertices[local];

                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    stats.positionError = std::max(stats.positionError, std::fabs(cooked.position[axis] - original.position[axis]));
                }

                for (std::size_t axis = 0; axis < 2; ++axis)
                {
                    stats.uvError = std::max(stats.uvError, std::fabs(cooked.uv[axis] - original.uv[axis]));
                }

                // Per model joint, the cooked weight against id's (a joint may fill several slots).
                for (std::size_t slot = 0; slot < 4; ++slot)
                {
                    const std::uint8_t joint = original.weights[slot] != 0 ? original.joints[slot] : original.joints[0];
                    float idWeight = 0.0f;
                    float cookedWeight = 0.0f;

                    for (std::size_t other = 0; other < 4; ++other)
                    {
                        idWeight += original.weights[other] != 0 && original.joints[other] == joint ? original.weights[other] / 255.0f : 0.0f;
                        cookedWeight += cooked.joints[other] == joint ? cooked.weights[other] : 0.0f;
                    }

                    stats.weightError = std::max(stats.weightError, std::fabs(cookedWeight - idWeight) * 255.0f);
                }
            }
        }
    }

    return true;
}

bool ReadSkin(const std::vector<std::uint8_t> & file, std::vector<SkinBatch> & batches, std::string & error)
{
    batches.clear();

    // skin::Validate takes a 32-bit size. Bounding it here also keeps GCC 13's -Wrestrict from
    // assuming a copy of 2^63 bytes (CI's Ubuntu job).
    if (file.size() < skin::kHeaderBytes || file.size() > std::numeric_limits<std::uint32_t>::max())
    {
        error = "file size out of range";
        return false;
    }

    std::unique_ptr<Block[]> copy(new Block[(file.size() + 15) / 16]);
    std::memcpy(copy.get(), file.data(), file.size());
    skin::Sections sections;

    if (const char * refused = skin::Validate(copy[0].bytes, static_cast<std::uint32_t>(file.size()), sections))
    {
        error = refused;
        return false;
    }

    for (std::uint32_t surfaceIndex = 0; surfaceIndex < sections.surfaceCount; ++surfaceIndex)
    {
        const skin::SurfaceRecord & surface = sections.surfaces[surfaceIndex];

        for (std::uint32_t index = surface.firstBatch; index < surface.firstBatch + surface.batchCount; ++index)
        {
            const skin::BatchRecord & record = sections.batches[index];
            const std::uint8_t * const packet = sections.packets + record.packetOffset;
            const std::uint32_t count = record.vertexCount;
            const std::uint32_t entryQwords = (record.entryCount + 3U) / 4U;
            const std::uint32_t base = skin::kHeaderQwords + entryQwords;
            SkinBatch batch;
            batch.surface = surfaceIndex;
            batch.palette.assign(sections.palette + record.firstPalette, sections.palette + record.firstPalette + record.paletteCount);

            // The words the validator walked: 2 VIFcodes and 8 header words, an unpack and the
            // entries, STCYCL and an unpack, the positions, an unpack, the UVs, an unpack, the joints.
            const std::uint8_t * const entries = packet + 4U * 11U;
            const std::uint8_t * const positions = entries + 8U * entryQwords + 8U;
            const std::uint8_t * const uvs = positions + 8U * count + 4U;
            const std::uint8_t * const joints = uvs + 8U * count + 4U;

            for (std::uint32_t entry = 0; entry < record.entryCount; ++entry)
            {
                const std::uint32_t offset = ReadLe16(entries + 2U * entry) & ~skin::kEntryAdc;
                batch.indices.push_back((offset - base) / skin::kVertexQwords);
            }

            for (std::uint32_t vertex = 0; vertex < count; ++vertex)
            {
                SkinVertex out = {};

                for (std::uint32_t axis = 0; axis < 3; ++axis)
                {
                    out.position[axis] = static_cast<float>(SignedHalf(positions + 8U * vertex + 2U * axis)) * record.positionScale + record.positionOffset[axis];
                }

                for (std::uint32_t axis = 0; axis < 2; ++axis)
                {
                    out.uv[axis] = static_cast<float>(SignedHalf(uvs + 8U * vertex + 2U * axis)) * record.uvScale + record.uvOffset[axis];
                }

                const float one = static_cast<float>(skin::kWeightOne);
                out.weights[0] = static_cast<float>(SignedHalf(positions + 8U * vertex + 6U)) / one;
                out.weights[1] = static_cast<float>(SignedHalf(uvs + 8U * vertex + 4U)) / one;
                out.weights[2] = static_cast<float>(SignedHalf(uvs + 8U * vertex + 6U)) / one;
                out.weights[3] = 1.0f - out.weights[0] - out.weights[1] - out.weights[2];

                for (std::uint32_t slot = 0; slot < 4; ++slot)
                {
                    out.joints[slot] = batch.palette[joints[4U * vertex + slot] / skin::kPaletteJointQwords];
                }

                batch.vertices.push_back(out);
            }

            batches.push_back(std::move(batch));
        }
    }

    return true;
}

} // namespace assets
