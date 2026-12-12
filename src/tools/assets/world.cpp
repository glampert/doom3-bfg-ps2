// ================================================================================================
// File: world.cpp
// Brief: The world cook: batches of at most one VU1 input half, greedy strips over them, s16
// quantization, the VIF packets, the CPU mirror and the D3WD reader and writer.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/world.h"
#include "assets/bytes.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <utility>

namespace assets
{
namespace
{

// VIFcodes (EE manual, VIF chapter): CMD in bits 24-31, NUM in 16-23, IMMEDIATE in 0-15.
static constexpr std::uint32_t kVifNop = 0x00;
static constexpr std::uint32_t kVifStcycl = 0x01;
static constexpr std::uint32_t kVifItop = 0x04;
static constexpr std::uint32_t kVifUnpack = 0x60;
static constexpr std::uint32_t kUnpackV4_32 = 0xC;
static constexpr std::uint32_t kUnpackV4_16 = 0xD;
static constexpr std::uint32_t kUnpackV4_8 = 0xE;

static constexpr std::size_t kMaterialRecordBytes = 8;
static constexpr std::size_t kAreaRecordBytes = 64;
static constexpr std::size_t kSurfaceRecordBytes = 64;
static constexpr std::size_t kPortalRecordBytes = 16;
static constexpr std::size_t kPointRecordBytes = 12;
static constexpr std::size_t kNodeRecordBytes = 24;
static constexpr std::size_t kBatchRecordBytes = 64;
static constexpr std::size_t kMirrorPositionBytes = 6;
static constexpr std::size_t kMirrorIndexBytes = 2;

static constexpr std::size_t kRecordBytes[kD3wdSectionCount] = {
    0, kMaterialRecordBytes, kAreaRecordBytes, kSurfaceRecordBytes, kPortalRecordBytes, kPointRecordBytes,
    kNodeRecordBytes, kBatchRecordBytes, kMirrorPositionBytes, kMirrorIndexBytes, 0, 0, 0, 0, 0
};

constexpr std::uint32_t VifCode(std::uint32_t command, std::uint32_t num, std::uint32_t immediate)
{
    return (command << 24) | ((num & 0xFFU) << 16) | (immediate & 0xFFFFU);
}

constexpr std::uint32_t VifStcycl(std::uint32_t cycle, std::uint32_t write)
{
    return VifCode(kVifStcycl, 0, cycle | (write << 8));
}

// Every unpack of a batch is relative to TOPS: VIF1 alternates the two input halves.
constexpr std::uint32_t VifUnpack(std::uint32_t format, std::uint32_t count, std::uint32_t address, bool unsignedExtend)
{
    return VifCode(kVifUnpack | format, count, address | (unsignedExtend ? 1U << 14 : 0U) | (1U << 15));
}

std::uint32_t Pack16(std::int16_t low, std::int16_t high)
{
    return static_cast<std::uint32_t>(static_cast<std::uint16_t>(low)) | (static_cast<std::uint32_t>(static_cast<std::uint16_t>(high)) << 16);
}

std::uint32_t FloatBits(float value)
{
    return std::bit_cast<std::uint32_t>(value);
}

float BitsFloat(std::uint32_t bits)
{
    return std::bit_cast<float>(bits);
}

void Extend(WorldBounds & bounds, const std::array<float, 3> & point, bool & empty)
{
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        bounds.min[axis] = empty ? point[axis] : std::min(bounds.min[axis], point[axis]);
        bounds.max[axis] = empty ? point[axis] : std::max(bounds.max[axis], point[axis]);
    }

    empty = false;
}

void Extend(WorldBounds & bounds, const WorldBounds & other, bool & empty)
{
    Extend(bounds, other.min, empty);
    Extend(bounds, other.max, empty);
}

// The smallest power-of-two step that keeps every coordinate within s16 once the offset is snapped
// to that step. Power-of-two steps keep integer map coordinates exact.
bool QuantizeStep(const WorldBounds & bounds, std::array<float, 3> & offset, float & step)
{
    float half = 0.0f;

    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        half = std::max(half, (bounds.max[axis] - bounds.min[axis]) * 0.5f);
    }

    for (int exponent = -24; exponent <= 24; ++exponent)
    {
        step = std::ldexp(1.0f, exponent);

        if (half / step + 2.0f <= 32767.0f)
        {
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                offset[axis] = std::round((bounds.min[axis] + bounds.max[axis]) * 0.5f / step) * step;
            }

            return true;
        }
    }

    return false;
}

std::int16_t Quantize(float value, float offset, float step)
{
    const float scaled = std::round((value - offset) / step);
    return static_cast<std::int16_t>(std::clamp(scaled, -32767.0f, 32767.0f));
}

struct Writer
{
    std::vector<std::uint8_t> bytes;

    void U8(std::uint8_t value)
    {
        bytes.push_back(value);
    }

    void U16(std::uint16_t value)
    {
        bytes.push_back(static_cast<std::uint8_t>(value & 0xFFU));
        bytes.push_back(static_cast<std::uint8_t>(value >> 8));
    }

    void U32(std::uint32_t value)
    {
        for (int shift = 0; shift < 32; shift += 8)
        {
            bytes.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFU));
        }
    }

    void F32(float value)
    {
        U32(FloatBits(value));
    }

    void Zero(std::size_t count)
    {
        bytes.insert(bytes.end(), count, 0);
    }

    void Bounds(const WorldBounds & bounds, std::uint32_t afterMin, std::uint32_t afterMax)
    {
        F32(bounds.min[0]);
        F32(bounds.min[1]);
        F32(bounds.min[2]);
        U32(afterMin);
        F32(bounds.max[0]);
        F32(bounds.max[1]);
        F32(bounds.max[2]);
        U32(afterMax);
    }
};

class Reader final
{
public:
    explicit Reader(std::span<const std::uint8_t> bytes)
        : m_bytes(bytes)
    {
    }

    std::uint8_t U8()
    {
        return m_bytes[m_offset++];
    }

    std::uint16_t U16()
    {
        const std::uint16_t value = ReadLe16(m_bytes.data() + m_offset);
        m_offset += 2;
        return value;
    }

    std::uint32_t U32()
    {
        const std::uint32_t value = ReadLe32(m_bytes.data() + m_offset);
        m_offset += 4;
        return value;
    }

    float F32()
    {
        return BitsFloat(U32());
    }

    bool Zero(std::size_t count)
    {
        bool zero = true;

        for (std::size_t index = 0; index < count; ++index)
        {
            zero = U8() == 0 && zero;
        }

        return zero;
    }

    void Bounds(WorldBounds & bounds, std::uint32_t & afterMin, std::uint32_t & afterMax)
    {
        bounds.min = { F32(), F32(), F32() };
        afterMin = U32();
        bounds.max = { F32(), F32(), F32() };
        afterMax = U32();
    }

private:
    std::span<const std::uint8_t> m_bytes;
    std::size_t m_offset = 0;
};

// ------------------------------------------------------------------------------------------------
// Strips
// ------------------------------------------------------------------------------------------------

using Triangle = std::array<std::uint8_t, 3>;

class StripBuilder final
{
public:
    explicit StripBuilder(std::span<const Triangle> triangles)
        : m_triangles(triangles)
        , m_done(triangles.size(), false)
    {
        for (std::size_t index = 0; index < triangles.size(); ++index)
        {
            for (std::size_t corner = 0; corner < 3; ++corner)
            {
                m_byEdge[Key(triangles[index][corner], triangles[index][(corner + 1) % 3])].push_back(index);
            }
        }
    }

    std::vector<std::uint8_t> Build(std::size_t & strips)
    {
        std::vector<std::uint8_t> stream;
        strips = 0;

        for (std::size_t remaining = m_triangles.size(); remaining > 0;)
        {
            const std::size_t start = PickStart();
            std::vector<std::size_t> bestUsed;
            std::vector<std::uint8_t> best;

            // Every rotation of the start triangle leads in a different direction; keep the longest.
            for (std::size_t rotation = 0; rotation < 3; ++rotation)
            {
                std::vector<std::size_t> used = { start };
                std::vector<std::uint8_t> strip = { m_triangles[start][rotation], m_triangles[start][(rotation + 1) % 3],
                                                    m_triangles[start][(rotation + 2) % 3] };
                Extend(strip, used);

                if (strip.size() > best.size())
                {
                    best = std::move(strip);
                    bestUsed = std::move(used);
                }
            }

            for (const std::size_t index : bestUsed)
            {
                m_done[index] = true;
            }

            remaining -= bestUsed.size();
            stream.push_back(static_cast<std::uint8_t>(best[0] | kStripIndexAdc));
            stream.push_back(static_cast<std::uint8_t>(best[1] | kStripIndexAdc));
            stream.insert(stream.end(), best.begin() + 2, best.end());
            ++strips;
        }

        return stream;
    }

private:
    static std::uint16_t Key(std::uint8_t from, std::uint8_t to)
    {
        return static_cast<std::uint16_t>((from << 8) | to);
    }

    std::size_t OpenNeighbours(std::size_t index) const
    {
        std::size_t count = 0;

        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            // A consistently wound neighbour holds this edge reversed.
            const auto found = m_byEdge.find(Key(m_triangles[index][(corner + 1) % 3], m_triangles[index][corner]));

            if (found != m_byEdge.end())
            {
                count += static_cast<std::size_t>(std::count_if(found->second.begin(), found->second.end(), [this](std::size_t other) { return !m_done[other]; }));
            }
        }

        return count;
    }

    // Start where the fewest neighbours remain, so strips do not strand single triangles.
    std::size_t PickStart() const
    {
        std::size_t best = m_triangles.size();
        std::size_t bestCount = std::numeric_limits<std::size_t>::max();

        for (std::size_t index = 0; index < m_triangles.size(); ++index)
        {
            if (m_done[index])
            {
                continue;
            }

            const std::size_t count = OpenNeighbours(index);

            if (count < bestCount)
            {
                best = index;
                bestCount = count;
            }
        }

        return best;
    }

    void Extend(std::vector<std::uint8_t> & strip, std::vector<std::size_t> & used) const
    {
        for (;;)
        {
            const std::size_t next = strip.size() - 2;
            const std::uint8_t previous = strip[strip.size() - 2];
            const std::uint8_t last = strip[strip.size() - 1];
            // Triangle k is (k, k+1, k+2) for even k and (k+1, k, k+2) for odd k in id's winding.
            const bool even = (next & 1U) == 0;
            const std::uint8_t from = even ? previous : last;
            const std::uint8_t to = even ? last : previous;
            const auto found = m_byEdge.find(Key(from, to));

            if (found == m_byEdge.end())
            {
                return;
            }

            bool extended = false;

            for (const std::size_t candidate : found->second)
            {
                if (m_done[candidate] || std::find(used.begin(), used.end(), candidate) != used.end())
                {
                    continue;
                }

                const Triangle & triangle = m_triangles[candidate];
                const std::size_t corner = triangle[0] == to ? 0 : triangle[1] == to ? 1 : 2;
                strip.push_back(triangle[(corner + 1) % 3]);
                used.push_back(candidate);
                extended = true;
                break;
            }

            if (!extended)
            {
                return;
            }
        }
    }

    std::span<const Triangle> m_triangles;
    std::vector<bool> m_done;
    std::map<std::uint16_t, std::vector<std::size_t>> m_byEdge;
};

// ------------------------------------------------------------------------------------------------
// Batches
// ------------------------------------------------------------------------------------------------

struct SourceTriangle
{
    std::array<std::uint32_t, 3> corners = {};
    std::array<float, 3> centroid = {};
};

struct Fit
{
    std::vector<std::uint32_t> vertices;
    std::vector<Triangle> triangles;
    std::vector<std::uint8_t> stream;
    std::size_t strips = 0;
};

int InputQwords(WorldTopology topology, std::size_t vertices, std::size_t indices)
{
    if (topology == WorldTopology::Strips)
    {
        return kWorldHeaderQwords + kWorldVertexQwords * static_cast<int>(indices);
    }

    return kWorldHeaderQwords + static_cast<int>((indices + 3) / 4) + kWorldVertexQwords * static_cast<int>(vertices);
}

bool TryFit(const std::vector<SourceTriangle> & triangles, std::span<const std::size_t> run, WorldTopology topology, Fit & fit)
{
    fit = {};
    std::map<std::uint32_t, std::uint8_t> local;

    for (const std::size_t index : run)
    {
        Triangle triangle = {};

        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            const std::uint32_t source = triangles[index].corners[corner];
            const auto found = local.find(source);

            if (found != local.end())
            {
                triangle[corner] = found->second;
                continue;
            }

            if (fit.vertices.size() >= 127)
            {
                return false;
            }

            triangle[corner] = static_cast<std::uint8_t>(fit.vertices.size());
            local.emplace(source, triangle[corner]);
            fit.vertices.push_back(source);
        }

        fit.triangles.push_back(triangle);
    }

    if (topology == WorldTopology::IndexedStrips && fit.vertices.size() > static_cast<std::size_t>(kWorldMaxIndexedVertices))
    {
        return false;
    }

    fit.stream = BuildStrips(fit.triangles, fit.strips);
    return fit.stream.size() <= static_cast<std::size_t>(kWorldMaxStripIndices) &&
           InputQwords(topology, fit.vertices.size(), fit.stream.size()) <= kWorldBatchQwords;
}

// A breadth-first walk over shared edges, falling back to the nearest remaining triangle, so each
// batch is a compact piece of the surface.
std::vector<std::size_t> LocalityOrder(const std::vector<SourceTriangle> & triangles)
{
    std::map<std::uint64_t, std::vector<std::size_t>> byEdge;

    for (std::size_t index = 0; index < triangles.size(); ++index)
    {
        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            const std::uint64_t a = triangles[index].corners[corner];
            const std::uint64_t b = triangles[index].corners[(corner + 1) % 3];
            byEdge[(std::min(a, b) << 32) | std::max(a, b)].push_back(index);
        }
    }

    std::vector<std::size_t> order;
    std::vector<bool> queued(triangles.size(), false);
    std::size_t head = 0;

    while (order.size() < triangles.size())
    {
        if (head == order.size())
        {
            std::size_t pick = triangles.size();
            float bestDistance = std::numeric_limits<float>::max();
            const std::array<float, 3> from = order.empty() ? triangles[0].centroid : triangles[order.back()].centroid;

            for (std::size_t index = 0; index < triangles.size(); ++index)
            {
                if (queued[index])
                {
                    continue;
                }

                float distance = 0.0f;

                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    const float delta = triangles[index].centroid[axis] - from[axis];
                    distance += delta * delta;
                }

                if (distance < bestDistance)
                {
                    pick = index;
                    bestDistance = distance;
                }
            }

            queued[pick] = true;
            order.push_back(pick);
        }

        const std::size_t current = order[head++];

        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            const std::uint64_t a = triangles[current].corners[corner];
            const std::uint64_t b = triangles[current].corners[(corner + 1) % 3];

            for (const std::size_t neighbour : byEdge[(std::min(a, b) << 32) | std::max(a, b)])
            {
                if (!queued[neighbour])
                {
                    queued[neighbour] = true;
                    order.push_back(neighbour);
                }
            }
        }
    }

    return order;
}

std::array<float, 3> MaterialColor(const WorldPolicy & policy, const std::string & material)
{
    for (const WorldMaterialColor & entry : policy.colors)
    {
        if (entry.material == material)
        {
            return entry.color;
        }
    }

    if (policy.tint <= 0.0f)
    {
        return policy.defaultColor;
    }

    // A stable per-material shade around the default: each channel scales by 1 + tint x [-1, 1] from
    // the name's FNV-1a bytes, so neighbouring surfaces of different materials read apart.
    const auto * name = reinterpret_cast<const std::uint8_t *>(material.data());
    const std::uint32_t hash = Fnv1a32(std::span<const std::uint8_t>(name, material.size()));
    std::array<float, 3> color = policy.defaultColor;

    for (int channel = 0; channel < 3; ++channel)
    {
        const float unit = static_cast<float>((hash >> (8 * channel)) & 0xFFU) / 255.0f;
        color[static_cast<std::size_t>(channel)] *= 1.0f + policy.tint * (2.0f * unit - 1.0f);
    }

    return color;
}

std::uint8_t ColorByte(float value)
{
    // 0x80 is 1.0 for the GS.
    return static_cast<std::uint8_t>(std::clamp(std::round(value * 128.0f), 0.0f, 255.0f));
}

class Cook final
{
public:
    Cook(const WorldPolicy & policy, const WorldLighting * lighting, World & world, WorldCookStats & stats, std::string & error)
        : m_policy(policy)
        , m_lighting(lighting)
        , m_world(world)
        , m_stats(stats)
        , m_error(error)
    {
        const float length = std::sqrt(policy.light[0] * policy.light[0] + policy.light[1] * policy.light[1] + policy.light[2] * policy.light[2]);

        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            m_light[axis] = length > 0.0f ? policy.light[axis] / length : 0.0f;
        }
    }

    bool Fail(const std::string & message)
    {
        m_error = message;
        return false;
    }

    bool Run(const ProcFile & proc)
    {
        m_entities = proc.mergedEntities;

        // One material per name and parm set: id draws a merged entity's surfaces with its parms.
        for (const ProcModel & model : proc.models)
        {
            for (const ProcSurface & surface : model.surfaces)
            {
                m_materialIndex.emplace(std::make_pair(surface.material, surface.parms), std::uint16_t(0));
            }
        }

        for (const std::string & material : m_policy.extraMaterials)
        {
            m_materialIndex.emplace(std::make_pair(material, std::uint32_t(0)), std::uint16_t(0));
        }

        if (m_materialIndex.size() > 0xFFFFU)
        {
            return Fail("too many materials");
        }

        for (auto & [key, index] : m_materialIndex)
        {
            ProcSurface probe;
            probe.parms = key.second;
            index = static_cast<std::uint16_t>(m_world.materials.size());
            m_world.materials.push_back(key.first);
            m_world.materialParms.push_back(SurfaceParms(proc, probe));
            m_stageColors.push_back(m_policy.stageColor ? m_policy.stageColor(key.first, m_world.materialParms.back())
                                                        : std::array<float, 3>{ 1.0f, 1.0f, 1.0f });
        }

        std::size_t areaModels = 0;

        if (m_lighting != nullptr && (m_lighting->areas.size() != static_cast<std::size_t>(proc.areaCount) || m_lighting->pages > kD3wdMaxLightmapPages))
        {
            return Fail("the lighting does not match the areas");
        }

        m_world.lightmapPages = m_lighting != nullptr ? m_lighting->pages : 0U;

        if (m_lighting != nullptr)
        {
            if (m_lighting->layers.size() > 0xFFFFU)
            {
                return Fail("too many light layers");
            }

            for (const WorldLightLayer & layer : m_lighting->layers)
            {
                if (layer.lights.empty() || layer.lights.size() != layer.colors.size())
                {
                    return Fail("a light layer without lights or colours");
                }
            }

            m_world.layers = m_lighting->layers;

            if (!m_lighting->probes.empty() && m_lighting->probes.size() != static_cast<std::size_t>(proc.areaCount))
            {
                return Fail("probe grids do not match the areas");
            }

            m_world.probes = m_lighting->probes;
        }

        m_stats.batchesPerLayer.assign(m_world.layers.size(), 0);

        for (int area = 0; area < proc.areaCount; ++area)
        {
            const ProcModel * model = FindAreaModel(proc, area);

            if (model == nullptr || !Area(*model, static_cast<std::uint32_t>(area)))
            {
                return m_error.empty() ? Fail("missing area model") : false;
            }

            ++areaModels;
        }

        m_stats.skippedModels = proc.models.size() - areaModels;

        for (const ProcMergedEntity & entity : m_entities)
        {
            if (entity.drawn && entity.surfaceCount == 0)
            {
                return Fail("a drawn entity has no surface");
            }
        }

        m_world.entities = m_entities;
        m_world.guiSurfaces = proc.guiSurfaces;

        for (const ProcPortal & portal : proc.portals)
        {
            WorldPortal record;
            record.firstPoint = static_cast<std::uint32_t>(m_world.portalPoints.size());
            record.pointCount = static_cast<std::uint32_t>(portal.points.size());
            record.areas[0] = static_cast<std::uint32_t>(portal.areas[0]);
            record.areas[1] = static_cast<std::uint32_t>(portal.areas[1]);
            m_world.portalPoints.insert(m_world.portalPoints.end(), portal.points.begin(), portal.points.end());
            m_world.portals.push_back(record);
        }

        for (const ProcNode & node : proc.nodes)
        {
            WorldNode record;
            record.plane = node.plane;
            record.children[0] = node.children[0];
            record.children[1] = node.children[1];
            m_world.nodes.push_back(record);
        }

        m_stats.batches = m_world.batches.size();
        m_stats.packetBytes = m_world.packets.size();
        return true;
    }

private:
    bool Area(const ProcModel & model, std::uint32_t areaIndex)
    {
        WorldArea area;
        area.firstSurface = static_cast<std::uint32_t>(m_world.surfaces.size());
        area.firstBatch = static_cast<std::uint32_t>(m_world.batches.size());

        WorldBounds areaBounds;
        bool empty = true;

        for (const ProcSurface & surface : model.surfaces)
        {
            for (const ProcVertex & vertex : surface.vertices)
            {
                Extend(areaBounds, vertex.position, empty);
            }
        }

        if (!QuantizeStep(areaBounds, area.mirrorOffset, area.mirrorScale))
        {
            return Fail("area " + std::to_string(areaIndex) + " is too large for the s16 mirror");
        }

        bool areaEmpty = true;
        const std::vector<WorldLitSurface> * lit = m_lighting != nullptr ? &m_lighting->areas[areaIndex] : nullptr;

        if (lit != nullptr && lit->size() != model.surfaces.size())
        {
            return Fail("the lighting does not match area " + std::to_string(areaIndex));
        }

        for (std::size_t index = 0; index < model.surfaces.size(); ++index)
        {
            const ProcSurface & surface = model.surfaces[index];

            if (!Surface(surface, lit != nullptr ? &(*lit)[index] : nullptr, areaIndex, area))
            {
                return false;
            }

            // A drawn entity's surfaces: contiguous, in its own area.
            if (surface.entity != 0)
            {
                if (surface.entity > m_entities.size() || !m_entities[surface.entity - 1].drawn || m_entities[surface.entity - 1].area != areaIndex)
                {
                    return Fail("a surface names an entity drawn elsewhere");
                }

                ProcMergedEntity & entity = m_entities[surface.entity - 1];
                const auto global = static_cast<std::uint32_t>(m_world.surfaces.size() - 1);

                if (entity.surfaceCount != 0 && entity.firstSurface + entity.surfaceCount != global)
                {
                    return Fail("a drawn entity's surfaces are not contiguous");
                }

                entity.firstSurface = entity.surfaceCount == 0 ? global : entity.firstSurface;
                ++entity.surfaceCount;
            }

            if (!surface.vertices.empty())
            {
                Extend(area.bounds, m_world.surfaces.back().bounds, areaEmpty);
            }
        }

        // The layers' batches follow the surfaces' (their packets with them, in batch order).
        for (PendingBatch & pending : m_pending)
        {
            pending.batch.packetOffset = static_cast<std::uint32_t>(m_world.packets.size());
            m_world.packets.insert(m_world.packets.end(), pending.packet.begin(), pending.packet.end());
            m_world.batches.push_back(pending.batch);
        }

        area.layerBatchCount = static_cast<std::uint32_t>(m_pending.size());
        m_pending.clear();
        area.surfaceCount = static_cast<std::uint32_t>(m_world.surfaces.size()) - area.firstSurface;
        area.batchCount = static_cast<std::uint32_t>(m_world.batches.size()) - area.firstBatch;
        m_world.areas.push_back(area);
        return true;
    }

    // A lit surface replaces the source's vertices and indices; its lightmap UVs, colours and pages
    // stay beside them, indexed alike.
    bool Surface(const ProcSurface & source, const WorldLitSurface * lit, std::uint32_t areaIndex, const WorldArea & area)
    {
        ProcSurface relit;
        m_lightmapUvs.clear();
        m_colors.clear();
        std::vector<std::uint16_t> pages;

        if (lit != nullptr)
        {
            if (lit->pages.size() * 3 != lit->indices.size())
            {
                return Fail("a lit surface's pages do not match its triangles");
            }

            for (const std::uint16_t page : lit->pages)
            {
                if (page != kBatchNoLightmap && page >= m_lighting->pages)
                {
                    return Fail("a lit surface names a page the lighting lacks");
                }
            }

            for (const std::uint32_t index : lit->indices)
            {
                if (index >= lit->vertices.size())
                {
                    return Fail("a lit surface's index is out of range");
                }
            }

            for (const WorldLitLayer & layer : lit->layers)
            {
                if (layer.layer >= m_world.layers.size() || layer.lightmapUv.size() != lit->vertices.size() || layer.color.size() != lit->vertices.size() ||
                    layer.pages.size() != lit->pages.size())
                {
                    return Fail("a lit surface's layer does not match it");
                }

                for (const std::uint16_t page : layer.pages)
                {
                    if (page != kBatchNoLightmap && page != kLayerUntouched && page >= m_lighting->pages)
                    {
                        return Fail("a lit surface's layer names a page the lighting lacks");
                    }
                }
            }

            relit.material = source.material;
            relit.parms = source.parms;
            relit.indices = lit->indices;

            for (const WorldLitVertex & vertex : lit->vertices)
            {
                ProcVertex copy;
                copy.position = vertex.position;
                copy.uv = vertex.uv;
                copy.normal = vertex.normal;
                relit.vertices.push_back(copy);
                m_lightmapUvs.push_back(vertex.lightmapUv);
                m_colors.push_back(vertex.color);
            }

            pages = lit->pages;
        }

        const ProcSurface & surface = lit != nullptr ? relit : source;

        WorldSurface record;
        record.material = m_materialIndex.at(std::make_pair(surface.material, surface.parms));
        record.area = areaIndex;
        record.firstBatch = static_cast<std::uint32_t>(m_world.batches.size());
        record.firstVertex = static_cast<std::uint32_t>(m_world.mirrorPositions.size());
        record.firstIndex = static_cast<std::uint32_t>(m_world.mirrorIndices.size());

        bool empty = true;

        for (const ProcVertex & vertex : surface.vertices)
        {
            Extend(record.bounds, vertex.position, empty);
        }

        // The mirror: positions merged once quantized, every source triangle kept. A drawn entity's
        // surfaces have none: the game moves them, so the CPU's traces would find them at rest.
        const bool mirrored = source.entity == 0;
        std::map<std::array<std::int16_t, 3>, std::uint16_t> mirrorLookup;
        std::vector<std::uint16_t> mirrorOf(surface.vertices.size());

        for (std::size_t index = 0; index < surface.vertices.size() && mirrored; ++index)
        {
            const std::array<float, 3> & position = surface.vertices[index].position;
            const std::array<std::int16_t, 3> quantized = { Quantize(position[0], area.mirrorOffset[0], area.mirrorScale),
                                                            Quantize(position[1], area.mirrorOffset[1], area.mirrorScale),
                                                            Quantize(position[2], area.mirrorOffset[2], area.mirrorScale) };
            const auto [found, inserted] = mirrorLookup.emplace(quantized, static_cast<std::uint16_t>(mirrorLookup.size()));

            if (inserted)
            {
                m_world.mirrorPositions.push_back(quantized);
            }

            mirrorOf[index] = found->second;
        }

        std::vector<SourceTriangle> triangles;
        std::vector<std::uint16_t> trianglePages;
        // Per layer of the lit surface, each kept triangle's page on it (kLayerUntouched: not lit).
        std::vector<std::vector<std::uint16_t> > layerPages(lit != nullptr ? lit->layers.size() : 0U);

        for (std::size_t index = 0; index + 2 < surface.indices.size(); index += 3)
        {
            SourceTriangle triangle;
            triangle.corners = { surface.indices[index], surface.indices[index + 1], surface.indices[index + 2] };

            // Repeated indices draw nothing; id's loader keeps them, the GS packet does not.
            if (triangle.corners[0] == triangle.corners[1] || triangle.corners[1] == triangle.corners[2] || triangle.corners[0] == triangle.corners[2])
            {
                continue;
            }

            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                triangle.centroid[axis] = (surface.vertices[triangle.corners[0]].position[axis] + surface.vertices[triangle.corners[1]].position[axis] +
                                           surface.vertices[triangle.corners[2]].position[axis]) / 3.0f;
            }

            triangles.push_back(triangle);
            trianglePages.push_back(pages.empty() ? kBatchNoLightmap : pages[index / 3]);

            for (std::size_t layer = 0; layer < layerPages.size(); ++layer)
            {
                layerPages[layer].push_back(lit->layers[layer].pages[index / 3]);
            }

            for (std::size_t corner = 0; corner < triangle.corners.size() && mirrored; ++corner)
            {
                m_world.mirrorIndices.push_back(mirrorOf[triangle.corners[corner]]);
            }
        }

        record.vertexCount = static_cast<std::uint32_t>(m_world.mirrorPositions.size()) - record.firstVertex;
        record.indexCount = static_cast<std::uint32_t>(m_world.mirrorIndices.size()) - record.firstIndex;
        m_stats.triangles += triangles.size();

        // One batch list per page, in the order the pages first appear: a batch binds one page.
        const std::vector<std::size_t> locality = triangles.empty() ? std::vector<std::size_t>() : LocalityOrder(triangles);
        std::vector<std::uint16_t> pageOrder;

        for (const std::size_t index : locality)
        {
            if (std::find(pageOrder.begin(), pageOrder.end(), trianglePages[index]) == pageOrder.end())
            {
                pageOrder.push_back(trianglePages[index]);
            }
        }

        std::vector<std::size_t> order;
        std::vector<std::size_t> groupEnds;

        for (const std::uint16_t page : pageOrder)
        {
            for (const std::size_t index : locality)
            {
                if (trianglePages[index] == page)
                {
                    order.push_back(index);
                }
            }

            groupEnds.push_back(order.size());
        }

        std::size_t group = 0;

        for (std::size_t start = 0; start < order.size();)
        {
            while (start >= groupEnds[group])
            {
                ++group;
            }

            const std::span<const std::size_t> rest(order.data() + start, groupEnds[group] - start);
            Fit fit;
            std::size_t low = 1;
            std::size_t high = rest.size();

            // Batches are runs of the locality order; take the longest run that fits a half.
            while (low < high)
            {
                const std::size_t middle = (low + high + 1) / 2;

                if (TryFit(triangles, rest.first(middle), m_policy.topology, fit))
                {
                    low = middle;
                }
                else
                {
                    high = middle - 1;
                }
            }

            if (!TryFit(triangles, rest.first(low), m_policy.topology, fit))
            {
                return Fail("a triangle does not fit a VU1 input half");
            }

            if (!Batch(surface, record, fit, pageOrder[group]))
            {
                return false;
            }

            // Each layer the run's triangles reach draws them again, on the base batch's positions.
            const WorldBatch base = m_world.batches.back();

            for (std::size_t layer = 0; layer < layerPages.size(); ++layer)
            {
                if (!LayerBatches(surface, record, triangles, rest.first(low), layerPages[layer], lit->layers[layer], base))
                {
                    return false;
                }
            }

            start += low;
        }

        record.batchCount = static_cast<std::uint32_t>(m_world.batches.size()) - record.firstBatch;
        m_world.surfaces.push_back(record);
        return true;
    }

    // One layer's batches over a base batch's run: its touched triangles grouped by the layer's page,
    // each group in as few batches as fit (a group that does not fit whole splits in halves).
    bool LayerBatches(const ProcSurface & surface, WorldSurface & record, const std::vector<SourceTriangle> & triangles,
                      std::span<const std::size_t> run, const std::vector<std::uint16_t> & pages, const WorldLitLayer & lit, const WorldBatch & base)
    {
        std::map<std::uint16_t, std::vector<std::size_t> > groups;

        for (const std::size_t index : run)
        {
            if (pages[index] != kLayerUntouched)
            {
                groups[pages[index]].push_back(index);
            }
        }

        for (const auto & [page, group] : groups)
        {
            std::vector<std::span<const std::size_t> > pieces = { std::span<const std::size_t>(group) };

            while (!pieces.empty())
            {
                const std::span<const std::size_t> piece = pieces.back();
                pieces.pop_back();
                Fit fit;

                if (TryFit(triangles, piece, m_policy.topology, fit))
                {
                    const LayerSource layer = { &lit, &base };

                    if (!Batch(surface, record, fit, page, &layer))
                    {
                        return false;
                    }

                    continue;
                }

                if (piece.size() < 2)
                {
                    return Fail("a layer triangle does not fit a VU1 input half");
                }

                pieces.push_back(piece.subspan(piece.size() / 2));
                pieces.push_back(piece.first(piece.size() / 2));
            }
        }

        return true;
    }

    // A layer batch's source: the layer's light on the surface, and the base batch whose positions it
    // repeats.
    struct LayerSource
    {
        const WorldLitLayer * lit = nullptr;
        const WorldBatch * base = nullptr;
    };

    bool Batch(const ProcSurface & surface, WorldSurface & record, const Fit & fit, std::uint16_t page, const LayerSource * layer = nullptr)
    {
        WorldBatch batch;
        batch.material = static_cast<std::uint16_t>(record.material);
        batch.lightmapPage = page;
        batch.flags = kBatchLayoutWorldLightmapped | (m_policy.topology == WorldTopology::IndexedStrips ? kBatchFlagIndexedStrips : 0U);

        if (layer != nullptr)
        {
            batch.flags |= kBatchFlagLayer | (static_cast<std::uint32_t>(layer->lit->layer) << kBatchLayerShift);
        }

        WorldBounds source;
        bool empty = true;
        std::array<float, 2> uvMin = {};
        std::array<float, 2> uvMax = {};

        for (std::size_t index = 0; index < fit.vertices.size(); ++index)
        {
            const ProcVertex & vertex = surface.vertices[fit.vertices[index]];

            for (std::size_t axis = 0; axis < 2; ++axis)
            {
                uvMin[axis] = index == 0 ? vertex.uv[axis] : std::min(uvMin[axis], vertex.uv[axis]);
                uvMax[axis] = index == 0 ? vertex.uv[axis] : std::max(uvMax[axis], vertex.uv[axis]);
            }

            Extend(source, vertex.position, empty);
        }

        if (layer != nullptr)
        {
            // The base batch's quantisation: its vertices, and so the layer's, land on the same s16
            // positions, which the VU transforms to the same depths.
            batch.positionOffset = layer->base->positionOffset;
            batch.positionScale = layer->base->positionScale;
        }
        else if (!QuantizeStep(source, batch.positionOffset, batch.positionScale))
        {
            return Fail("batch too large for s16 positions");
        }

        // UVs keep 4.12 (the plan's format) unless the batch's range needs a coarser step; the
        // offset is whole so texture wrapping is unchanged.
        std::array<float, 2> uvOffset = {};
        float uvRange = 0.0f;

        for (std::size_t axis = 0; axis < 2; ++axis)
        {
            uvOffset[axis] = std::round((uvMin[axis] + uvMax[axis]) * 0.5f);
            uvRange = std::max({ uvRange, std::fabs(uvMax[axis] - uvOffset[axis]), std::fabs(uvMin[axis] - uvOffset[axis]) });
        }

        int uvBits = 12;

        while (uvBits >= 0 && uvRange * std::ldexp(1.0f, uvBits) > 32767.0f)
        {
            --uvBits;
        }

        if (uvBits < 0)
        {
            return Fail("UV range too large in " + surface.material);
        }

        const float uvScale = std::ldexp(1.0f, -uvBits);
        const std::array<float, 3> base = MaterialColor(m_policy, surface.material);
        const std::array<float, 3> & stage = m_stageColors[batch.material];

        struct Encoded
        {
            std::array<std::int16_t, 4> position;
            std::array<std::int16_t, 4> uv;
            std::array<std::uint8_t, 4> color;
        };

        std::vector<Encoded> encoded(fit.vertices.size());
        bool boundsEmpty = true;

        for (std::size_t index = 0; index < fit.vertices.size(); ++index)
        {
            const ProcVertex & vertex = surface.vertices[fit.vertices[index]];
            Encoded & output = encoded[index];
            std::array<float, 3> decoded = {};

            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                output.position[axis] = Quantize(vertex.position[axis], batch.positionOffset[axis], batch.positionScale);
                decoded[axis] = static_cast<float>(output.position[axis]) * batch.positionScale + batch.positionOffset[axis];
                m_stats.maxPositionError = std::max(m_stats.maxPositionError, std::fabs(decoded[axis] - vertex.position[axis]));
            }

            Extend(batch.bounds, decoded, boundsEmpty);
            output.position[3] = 0;

            for (std::size_t axis = 0; axis < 2; ++axis)
            {
                output.uv[axis] = static_cast<std::int16_t>(std::round((vertex.uv[axis] - uvOffset[axis]) / uvScale));
                const float uv = static_cast<float>(output.uv[axis]) * uvScale + uvOffset[axis];
                m_stats.maxUvError = std::max(m_stats.maxUvError, std::fabs(uv - vertex.uv[axis]));
            }

            output.uv[2] = 0;
            output.uv[3] = 0;

            if (!m_colors.empty())
            {
                // The lightmap UV in 4.12 of the page (the program's itof12), exact at texel centres.
                const std::array<float, 3> & color = layer != nullptr ? layer->lit->color[fit.vertices[index]] : m_colors[fit.vertices[index]];
                const std::array<float, 2> & lightmapUv = layer != nullptr ? layer->lit->lightmapUv[fit.vertices[index]] : m_lightmapUvs[fit.vertices[index]];

                for (std::size_t axis = 0; axis < 2; ++axis)
                {
                    const float value = page == kBatchNoLightmap ? 0.0f : lightmapUv[axis];
                    output.uv[2 + axis] = static_cast<std::int16_t>(std::clamp(std::round(value * 4096.0f), 0.0f, 4096.0f));
                }

                output.color = { ColorByte(color[0] * stage[0]), ColorByte(color[1] * stage[1]), ColorByte(color[2] * stage[2]), 0x80 };
            }
            else
            {
                const float facing = vertex.normal[0] * m_light[0] + vertex.normal[1] * m_light[1] + vertex.normal[2] * m_light[2];
                const float shade = m_policy.ambient + (1.0f - m_policy.ambient) * std::max(0.0f, facing);
                output.color = { ColorByte(base[0] * shade * stage[0]), ColorByte(base[1] * shade * stage[1]), ColorByte(base[2] * shade * stage[2]),
                                 0x80 };
            }
        }

        // The surface's bounds already hold its source vertices; add what the batch draws (a layer
        // batch draws nothing its base batch does not).
        bool recordEmpty = false;

        if (layer == nullptr)
        {
            Extend(record.bounds, batch.bounds, recordEmpty);
        }

        // The vertex stream: unique vertices for indexed strips, strip order for plain strips.
        std::vector<Encoded> stream;
        std::vector<std::uint8_t> indices;

        if (m_policy.topology == WorldTopology::IndexedStrips)
        {
            stream = encoded;
            indices = fit.stream;
        }
        else
        {
            for (const std::uint8_t entry : fit.stream)
            {
                Encoded vertex = encoded[entry & 0x7FU];
                vertex.position[3] = (entry & kStripIndexAdc) != 0 ? kStripVertexAdc : std::int16_t(0);
                stream.push_back(vertex);
            }
        }

        const std::uint32_t count = static_cast<std::uint32_t>(stream.size());
        const std::uint32_t indexQwords = static_cast<std::uint32_t>((indices.size() + 3) / 4);
        std::vector<std::uint32_t> words;

        words.push_back(VifStcycl(1, 1));
        words.push_back(VifUnpack(kUnpackV4_32, 2, 0, false));
        words.push_back(FloatBits(batch.positionOffset[0]));
        words.push_back(FloatBits(batch.positionOffset[1]));
        words.push_back(FloatBits(batch.positionOffset[2]));
        words.push_back(indexQwords);
        words.push_back(FloatBits(batch.positionScale));
        words.push_back(FloatBits(uvScale));
        words.push_back(FloatBits(uvOffset[0]));
        words.push_back(FloatBits(uvOffset[1]));

        const std::uint32_t vertexBase = 2U + indexQwords;

        if (!indices.empty())
        {
            words.push_back(VifUnpack(kUnpackV4_16, indexQwords, 2, true));

            // Each entry is the vertex's qword offset in the input half with the ADC flag in bit 15:
            // VU1 has no integer multiply or shift, so the program adds it to XTOP as it stands.
            // Padding repeats the first vertex with ADC, which draws nothing.
            for (std::size_t index = 0; index < indexQwords * 4; index += 2)
            {
                std::uint16_t pair[2] = {};

                for (std::size_t lane = 0; lane < 2; ++lane)
                {
                    const bool real = index + lane < indices.size();
                    const std::uint32_t entry = real ? indices[index + lane] : kStripIndexAdc;
                    const std::uint32_t offset = vertexBase + static_cast<std::uint32_t>(kWorldVertexQwords) * (entry & 0x7FU);
                    pair[lane] = static_cast<std::uint16_t>(offset | ((entry & kStripIndexAdc) != 0 ? kStripEntryAdc : 0U));
                }

                words.push_back(static_cast<std::uint32_t>(pair[0]) | (static_cast<std::uint32_t>(pair[1]) << 16));
            }
        }

        words.push_back(VifStcycl(static_cast<std::uint32_t>(kWorldVertexQwords), 1));
        words.push_back(VifUnpack(kUnpackV4_16, count, vertexBase, false));

        for (const Encoded & vertex : stream)
        {
            words.push_back(Pack16(vertex.position[0], vertex.position[1]));
            words.push_back(Pack16(vertex.position[2], vertex.position[3]));
        }

        words.push_back(VifUnpack(kUnpackV4_16, count, vertexBase + 1, false));

        for (const Encoded & vertex : stream)
        {
            words.push_back(Pack16(vertex.uv[0], vertex.uv[1]));
            words.push_back(Pack16(vertex.uv[2], vertex.uv[3]));
        }

        words.push_back(VifUnpack(kUnpackV4_8, count, vertexBase + 2, true));

        for (const Encoded & vertex : stream)
        {
            words.push_back(static_cast<std::uint32_t>(vertex.color[0]) | (static_cast<std::uint32_t>(vertex.color[1]) << 8) |
                            (static_cast<std::uint32_t>(vertex.color[2]) << 16) | (static_cast<std::uint32_t>(vertex.color[3]) << 24));
        }

        words.push_back(VifCode(kVifItop, 0, count));

        while (words.size() % 4 != 0)
        {
            words.push_back(VifCode(kVifNop, 0, 0));
        }

        batch.vertexCount = count;
        batch.indexCount = static_cast<std::uint16_t>(indices.size());
        batch.packetQwords = static_cast<std::uint32_t>(words.size() / 4);
        std::vector<std::uint8_t> & packets = layer != nullptr ? m_pending.emplace_back().packet : m_world.packets;
        batch.packetOffset = static_cast<std::uint32_t>(packets.size());

        for (const std::uint32_t word : words)
        {
            for (int shift = 0; shift < 32; shift += 8)
            {
                packets.push_back(static_cast<std::uint8_t>((word >> shift) & 0xFFU));
            }
        }

        if (layer != nullptr)
        {
            m_pending.back().batch = batch;
            ++m_stats.layerBatches;
            m_stats.layerPacketBytes += words.size() * 4;
            ++m_stats.batchesPerLayer[layer->lit->layer];
            return true;
        }

        m_world.batches.push_back(batch);
        m_stats.litBatches += page != kBatchNoLightmap ? 1U : 0U;
        m_stats.transformedVertices += fit.vertices.size();
        m_stats.emittedVertices += fit.stream.size();
        m_stats.strips += fit.strips;
        return true;
    }

    const WorldPolicy & m_policy;
    const WorldLighting * m_lighting = nullptr;
    World & m_world;
    WorldCookStats & m_stats;
    std::string & m_error;
    std::array<float, 3> m_light = {};
    std::map<std::pair<std::string, std::uint32_t>, std::uint16_t> m_materialIndex;
    std::vector<std::array<float, 3>> m_stageColors;
    // The current lit surface's per-vertex lightmap UVs and colours (empty when unlit).
    std::vector<std::array<float, 2> > m_lightmapUvs;
    std::vector<std::array<float, 3> > m_colors;
    // The proc's entity records, drawn ones getting their surface ranges.
    std::vector<ProcMergedEntity> m_entities;

    // The current area's layer batches, its packet each, appended after its surfaces' batches.
    struct PendingBatch
    {
        WorldBatch batch;
        std::vector<std::uint8_t> packet;
    };

    std::vector<PendingBatch> m_pending;
};

// ------------------------------------------------------------------------------------------------
// Packet validation
// ------------------------------------------------------------------------------------------------

bool CheckPacket(std::span<const std::uint8_t> packet, const WorldBatch & batch, std::string & error)
{
    const auto fail = [&error](const char * message)
    {
        error = std::string("batch packet: ") + message;
        return false;
    };

    std::vector<std::uint32_t> words(packet.size() / 4);

    for (std::size_t index = 0; index < words.size(); ++index)
    {
        words[index] = ReadLe32(packet.data() + index * 4);
    }

    const bool indexed = (batch.flags & kBatchFlagIndexedStrips) != 0;
    const std::uint32_t count = batch.vertexCount;
    const std::uint32_t indexCount = batch.indexCount;
    const std::uint32_t indexQwords = (indexCount + 3U) / 4U;

    if (indexed != (indexCount != 0) || count == 0 || (indexed && count > static_cast<std::uint32_t>(kWorldMaxIndexedVertices)) ||
        static_cast<int>(2U + indexQwords + static_cast<std::uint32_t>(kWorldVertexQwords) * count) > kWorldBatchQwords)
    {
        return fail("counts exceed the VU1 input half");
    }

    std::size_t at = 0;
    const auto take = [&words, &at](std::uint32_t expected)
    {
        return at < words.size() && words[at++] == expected;
    };

    if (!take(VifStcycl(1, 1)) || !take(VifUnpack(kUnpackV4_32, 2, 0, false)) || at + 8 > words.size())
    {
        return fail("bad header unpack");
    }

    if (words[at] != FloatBits(batch.positionOffset[0]) || words[at + 1] != FloatBits(batch.positionOffset[1]) ||
        words[at + 2] != FloatBits(batch.positionOffset[2]) || words[at + 3] != indexQwords || words[at + 4] != FloatBits(batch.positionScale))
    {
        return fail("VU header disagrees with the batch header");
    }

    const float uvScale = BitsFloat(words[at + 5]);

    if (!(uvScale > 0.0f) || !std::isfinite(BitsFloat(words[at + 6])) || !std::isfinite(BitsFloat(words[at + 7])))
    {
        return fail("bad UV transform");
    }

    at += 8;

    const std::uint32_t base = 2U + indexQwords;

    if (indexed)
    {
        if (!take(VifUnpack(kUnpackV4_16, indexQwords, 2, true)) || at + 2U * indexQwords > words.size())
        {
            return fail("bad index unpack");
        }

        std::uint32_t run = 0;

        for (std::uint32_t index = 0; index < indexQwords * 4U; ++index)
        {
            const std::uint32_t entry = (words[at + index / 2U] >> (16U * (index % 2U))) & 0xFFFFU;
            const std::uint32_t offset = entry & ~kStripEntryAdc;

            if (index >= indexCount)
            {
                if (entry != (kStripEntryAdc | base))
                {
                    return fail("bad index padding");
                }

                continue;
            }

            if (offset < base || (offset - base) % static_cast<std::uint32_t>(kWorldVertexQwords) != 0 ||
                (offset - base) / static_cast<std::uint32_t>(kWorldVertexQwords) >= count)
            {
                return fail("strip index out of range");
            }

            // Two ADC entries open a strip, which then closes at least one triangle.
            const bool adc = (entry & kStripEntryAdc) != 0;

            if ((adc && run == 2) || (!adc && run < 2))
            {
                return fail("malformed strip");
            }

            run = adc ? (run == 1 ? 2U : 1U) : run + 1U;
        }

        if (run < 3 && indexCount > 0)
        {
            return fail("unfinished strip");
        }

        at += 2U * indexQwords;
    }

    if (!take(VifStcycl(static_cast<std::uint32_t>(kWorldVertexQwords), 1)) || !take(VifUnpack(kUnpackV4_16, count, base, false)) || at + 2U * count > words.size())
    {
        return fail("bad position unpack");
    }

    for (std::uint32_t vertex = 0; vertex < count; ++vertex)
    {
        const std::uint32_t w = words[at + 2U * vertex + 1U] >> 16;

        if (indexed ? w != 0 : (w != 0 && w != 0x8000U))
        {
            return fail("bad position flag");
        }
    }

    at += 2U * count;

    if (!take(VifUnpack(kUnpackV4_16, count, base + 1U, false)) || at + 2U * count > words.size())
    {
        return fail("bad UV unpack");
    }

    at += 2U * count;

    if (!take(VifUnpack(kUnpackV4_8, count, base + 2U, true)) || at + count > words.size())
    {
        return fail("bad colour unpack");
    }

    at += count;

    if (!take(VifCode(kVifItop, 0, count)))
    {
        return fail("bad packet tail");
    }

    while (at < words.size())
    {
        if (!take(VifCode(kVifNop, 0, 0)))
        {
            return fail("bad packet padding");
        }
    }

    return at % 4 == 0 || fail("packet not qword sized");
}

std::size_t Align(std::size_t value, std::size_t alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

} // namespace

// ------------------------------------------------------------------------------------------------
// Public interface
// ------------------------------------------------------------------------------------------------

std::vector<std::uint8_t> BuildStrips(std::span<const std::array<std::uint8_t, 3>> triangles, std::size_t & strips)
{
    StripBuilder builder(triangles);
    return builder.Build(strips);
}

std::vector<std::array<std::uint8_t, 3>> WalkStrips(std::span<const std::uint8_t> stream)
{
    std::vector<std::array<std::uint8_t, 3>> triangles;
    std::uint8_t window[2] = {};
    std::size_t run = 0;

    for (const std::uint8_t entry : stream)
    {
        const std::uint8_t vertex = static_cast<std::uint8_t>(entry & 0x7FU);

        if ((entry & kStripIndexAdc) != 0)
        {
            run = run == 1 ? 2 : 1;
        }
        else if (run >= 2)
        {
            const bool even = (run & 1U) == 0;
            triangles.push_back(even ? std::array<std::uint8_t, 3>{ window[0], window[1], vertex } : std::array<std::uint8_t, 3>{ window[1], window[0], vertex });
            ++run;
        }

        window[0] = window[1];
        window[1] = vertex;
    }

    return triangles;
}

bool CookWorld(const ProcFile & proc, const WorldPolicy & policy, World & output, WorldCookStats & stats, std::string & error,
               const WorldLighting * lighting)
{
    output = {};
    stats = {};
    error.clear();
    Cook cook(policy, lighting, output, stats, error);
    return cook.Run(proc);
}

bool WriteD3wd(const World & world, std::vector<std::uint8_t> & file, std::string & error)
{
    Writer sections[kD3wdSectionCount];
    std::uint32_t counts[kD3wdSectionCount] = {};

    // Each batch's area (a u16 in its record) and each area's packet checksum: an area's batches'
    // packets lie together, in batch order, so the target can read and check them on their own.
    if (world.areas.size() > 0xFFFFU)
    {
        error = "more areas than a batch record can name";
        return false;
    }

    std::vector<std::uint16_t> batchAreas(world.batches.size(), 0);
    std::vector<std::uint32_t> areaChecksums;

    for (std::size_t area = 0; area < world.areas.size(); ++area)
    {
        const WorldArea & record = world.areas[area];

        if (record.firstBatch > world.batches.size() || record.batchCount > world.batches.size() - record.firstBatch)
        {
            error = "an area's batches out of range";
            return false;
        }

        std::size_t start = 0;
        std::size_t end = 0;

        for (std::uint32_t batch = record.firstBatch; batch < record.firstBatch + record.batchCount; ++batch)
        {
            const WorldBatch & header = world.batches[batch];
            const std::size_t bytes = static_cast<std::size_t>(header.packetQwords) * 16;

            if (header.packetOffset > world.packets.size() || bytes > world.packets.size() - header.packetOffset ||
                (batch != record.firstBatch && header.packetOffset != end))
            {
                error = "an area's packets out of range or apart";
                return false;
            }

            start = batch == record.firstBatch ? header.packetOffset : start;
            end = header.packetOffset + bytes;
            batchAreas[batch] = static_cast<std::uint16_t>(area);
        }

        areaChecksums.push_back(Fnv1a32(std::span<const std::uint8_t>(world.packets).subspan(start, end - start)));
    }

    for (const std::string & name : world.materials)
    {
        Writer & material = sections[static_cast<int>(D3wdSection::Materials)];
        Writer & strings = sections[static_cast<int>(D3wdSection::Strings)];
        material.U32(static_cast<std::uint32_t>(strings.bytes.size()));
        material.U32(static_cast<std::uint32_t>(name.size()));
        strings.bytes.insert(strings.bytes.end(), name.begin(), name.end());
        strings.U8(0);
    }

    counts[static_cast<int>(D3wdSection::Strings)] = static_cast<std::uint32_t>(world.materials.size());

    for (const WorldArea & area : world.areas)
    {
        Writer & out = sections[static_cast<int>(D3wdSection::Areas)];
        out.Bounds(area.bounds, area.firstSurface, area.surfaceCount);
        out.F32(area.mirrorOffset[0]);
        out.F32(area.mirrorOffset[1]);
        out.F32(area.mirrorOffset[2]);
        out.F32(area.mirrorScale);
        out.U32(area.firstBatch);
        out.U32(area.batchCount);
        out.U32(areaChecksums[static_cast<std::size_t>(&area - world.areas.data())]);
        out.U32(area.layerBatchCount);
    }

    for (const WorldSurface & surface : world.surfaces)
    {
        Writer & out = sections[static_cast<int>(D3wdSection::Surfaces)];
        out.Bounds(surface.bounds, surface.material, surface.area);
        out.U32(surface.firstBatch);
        out.U32(surface.batchCount);
        out.U32(surface.firstVertex);
        out.U32(surface.vertexCount);
        out.U32(surface.firstIndex);
        out.U32(surface.indexCount);
        out.Zero(8);
    }

    for (const WorldPortal & portal : world.portals)
    {
        Writer & out = sections[static_cast<int>(D3wdSection::Portals)];
        out.U32(portal.firstPoint);
        out.U32(portal.pointCount);
        out.U32(portal.areas[0]);
        out.U32(portal.areas[1]);
    }

    for (const std::array<float, 3> & point : world.portalPoints)
    {
        Writer & out = sections[static_cast<int>(D3wdSection::PortalPoints)];
        out.F32(point[0]);
        out.F32(point[1]);
        out.F32(point[2]);
    }

    for (const WorldNode & node : world.nodes)
    {
        Writer & out = sections[static_cast<int>(D3wdSection::Nodes)];

        for (const float value : node.plane)
        {
            out.F32(value);
        }

        out.U32(static_cast<std::uint32_t>(node.children[0]));
        out.U32(static_cast<std::uint32_t>(node.children[1]));
    }

    for (const WorldBatch & batch : world.batches)
    {
        Writer & out = sections[static_cast<int>(D3wdSection::Batches)];
        const std::uint16_t area = batchAreas[static_cast<std::size_t>(&batch - world.batches.data())];
        out.Bounds(batch.bounds, batch.flags, batch.vertexCount);
        out.F32(batch.positionOffset[0]);
        out.F32(batch.positionOffset[1]);
        out.F32(batch.positionOffset[2]);
        out.F32(batch.positionScale);
        out.U32(batch.packetOffset);
        out.U32(batch.packetQwords);
        out.U16(batch.material);
        out.U16(batch.lightmapPage);
        out.U16(batch.indexCount);
        out.U16(area);
    }

    for (const std::array<std::int16_t, 3> & position : world.mirrorPositions)
    {
        Writer & out = sections[static_cast<int>(D3wdSection::MirrorPositions)];

        for (const std::int16_t value : position)
        {
            out.U16(static_cast<std::uint16_t>(value));
        }
    }

    for (const std::uint16_t index : world.mirrorIndices)
    {
        sections[static_cast<int>(D3wdSection::MirrorIndices)].U16(index);
    }

    sections[static_cast<int>(D3wdSection::Packets)].bytes = world.packets;

    if (world.packets.size() % 16 != 0)
    {
        error = "packets are not qword sized";
        return false;
    }

    counts[static_cast<int>(D3wdSection::Packets)] = static_cast<std::uint32_t>(world.packets.size() / 16);

    {
        Writer & out = sections[static_cast<int>(D3wdSection::Entities)];
        Writer names;
        const std::size_t namesAt = kD3wdEntityRecordBytes * world.entities.size();

        for (const ProcMergedEntity & entity : world.entities)
        {
            if (entity.name.empty() || entity.model.empty() || entity.name.find('\0') != std::string::npos ||
                entity.model.find('\0') != std::string::npos || entity.surfaces == 0)
            {
                error = "a merged entity without a name, a model or a surface";
                return false;
            }

            if (entity.folded && (entity.partial || entity.drawn))
            {
                error = "a folded entity that is not merged whole";
                return false;
            }

            out.U32(static_cast<std::uint32_t>(namesAt + names.bytes.size()));
            names.bytes.insert(names.bytes.end(), entity.name.begin(), entity.name.end());
            names.U8(0);
            out.U32(static_cast<std::uint32_t>(namesAt + names.bytes.size()));
            names.bytes.insert(names.bytes.end(), entity.model.begin(), entity.model.end());
            names.U8(0);
            out.U32((entity.partial ? kD3wdEntityPartial : 0U) | (entity.drawn ? kD3wdEntityDrawn : 0U) | (entity.folded ? kD3wdEntityFolded : 0U));
            out.U32(entity.surfaces);

            for (const float value : entity.origin)
            {
                out.F32(value);
            }

            for (const std::array<float, 3> & row : entity.axis)
            {
                for (const float value : row)
                {
                    out.F32(value);
                }
            }

            out.U32(entity.drawn ? entity.area : 0U);
            out.U32(entity.drawn ? entity.firstSurface : 0U);
            out.U32(entity.drawn ? entity.surfaceCount : 0U);
            out.Zero(4);
        }

        out.bytes.insert(out.bytes.end(), names.bytes.begin(), names.bytes.end());
        counts[static_cast<int>(D3wdSection::Entities)] = static_cast<std::uint32_t>(world.entities.size());
    }

    {
        Writer & out = sections[static_cast<int>(D3wdSection::Layers)];
        Writer lights;
        Writer names;
        std::size_t lightCount = 0;

        for (const WorldLightLayer & layer : world.layers)
        {
            lightCount += layer.lights.size();
        }

        const std::size_t namesAt = kD3wdLayerRecordBytes * world.layers.size() + kD3wdLayerLightRecordBytes * lightCount;
        std::uint32_t firstLight = 0;

        for (const WorldLightLayer & layer : world.layers)
        {
            if (layer.lights.empty() || layer.lights.size() != layer.colors.size() || layer.lightClass < 1 || layer.lightClass > 3)
            {
                error = "a light layer without lights, colours or a class";
                return false;
            }

            out.U32(firstLight);
            out.U32(static_cast<std::uint32_t>(layer.lights.size()));
            out.U32(layer.lightClass);
            out.Zero(4);
            firstLight += static_cast<std::uint32_t>(layer.lights.size());

            for (std::size_t index = 0; index < layer.lights.size(); ++index)
            {
                const std::string & name = layer.lights[index];

                if (name.empty() || name.find('\0') != std::string::npos)
                {
                    error = "a light layer's light without a name";
                    return false;
                }

                lights.U32(static_cast<std::uint32_t>(namesAt + names.bytes.size()));

                for (const float channel : layer.colors[index])
                {
                    lights.F32(channel);
                }

                names.bytes.insert(names.bytes.end(), name.begin(), name.end());
                names.U8(0);
            }
        }

        out.bytes.insert(out.bytes.end(), lights.bytes.begin(), lights.bytes.end());
        out.bytes.insert(out.bytes.end(), names.bytes.begin(), names.bytes.end());
        counts[static_cast<int>(D3wdSection::Layers)] = static_cast<std::uint32_t>(world.layers.size());
    }

    {
        Writer & out = sections[static_cast<int>(D3wdSection::Guis)];
        Writer names;
        const std::size_t namesAt = kD3wdGuiRecordBytes * world.guiSurfaces.size();

        for (const ProcGuiSurface & gui : world.guiSurfaces)
        {
            if (gui.entity.empty() || gui.entity.find('\0') != std::string::npos || gui.gui < 1 || gui.gui > 3)
            {
                error = "a GUI surface without an entity or an entity GUI";
                return false;
            }

            out.U32(static_cast<std::uint32_t>(namesAt + names.bytes.size()));
            out.U32(gui.gui);

            for (const std::array<float, 3> & row : gui.rows)
            {
                for (const float value : row)
                {
                    out.F32(value);
                }
            }

            out.Zero(8);
            names.bytes.insert(names.bytes.end(), gui.entity.begin(), gui.entity.end());
            names.U8(0);
        }

        out.bytes.insert(out.bytes.end(), names.bytes.begin(), names.bytes.end());
        counts[static_cast<int>(D3wdSection::Guis)] = static_cast<std::uint32_t>(world.guiSurfaces.size());
    }

    {
        Writer & out = sections[static_cast<int>(D3wdSection::Probes)];
        Writer probes;
        Writer shares;
        std::uint32_t probeCount = 0;
        std::uint32_t shareCount = 0;

        if (!world.probes.empty() && world.probes.size() != world.areas.size())
        {
            error = "probe grids do not match the areas";
            return false;
        }

        for (const WorldProbeGrid & grid : world.probes)
        {
            if (!(grid.spacing > 0.0f) || !std::isfinite(grid.spacing) || !std::isfinite(grid.origin[0]) || !std::isfinite(grid.origin[1]) ||
                !std::isfinite(grid.origin[2]))
            {
                error = "a probe grid without a spacing or origin";
                return false;
            }

            std::uint32_t previous = 0;

            for (std::size_t index = 0; index < grid.probes.size(); ++index)
            {
                const WorldProbe & probe = grid.probes[index];
                const std::uint32_t key = ProbeCellKey(probe.cell);

                if (probe.cell[0] >= kD3wdProbeCellXY || probe.cell[1] >= kD3wdProbeCellXY || probe.cell[2] >= kD3wdProbeCellZ ||
                    (index != 0 && key <= previous) || probe.layers.size() > 0xFFU)
                {
                    error = "probes out of their grid or order";
                    return false;
                }

                previous = key;
                probes.U32(key);
                probes.U8(probe.color[0]);
                probes.U8(probe.color[1]);
                probes.U8(probe.color[2]);
                probes.U8(static_cast<std::uint8_t>(probe.layers.size()));
                probes.U32(shareCount);

                for (const WorldProbeShare & share : probe.layers)
                {
                    if (share.layer >= world.layers.size())
                    {
                        error = "a probe's share of a layer the world lacks";
                        return false;
                    }

                    shares.U16(share.layer);
                    shares.U8(share.color[0]);
                    shares.U8(share.color[1]);
                    shares.U8(share.color[2]);
                    shares.Zero(3);
                    ++shareCount;
                }
            }

            probeCount += static_cast<std::uint32_t>(grid.probes.size());
        }

        out.U32(static_cast<std::uint32_t>(world.probes.size()));
        out.U32(probeCount);
        out.U32(shareCount);
        out.Zero(4);
        std::uint32_t firstProbe = 0;

        for (const WorldProbeGrid & grid : world.probes)
        {
            out.F32(grid.origin[0]);
            out.F32(grid.origin[1]);
            out.F32(grid.origin[2]);
            out.F32(grid.spacing);
            out.U32(firstProbe);
            out.U32(static_cast<std::uint32_t>(grid.probes.size()));
            out.U8(grid.fallback[0]);
            out.U8(grid.fallback[1]);
            out.U8(grid.fallback[2]);
            out.Zero(5);
            firstProbe += static_cast<std::uint32_t>(grid.probes.size());
        }

        out.bytes.insert(out.bytes.end(), probes.bytes.begin(), probes.bytes.end());
        out.bytes.insert(out.bytes.end(), shares.bytes.begin(), shares.bytes.end());
        counts[static_cast<int>(D3wdSection::Probes)] = probeCount;
    }

    for (int section = 1; section <= static_cast<int>(D3wdSection::MirrorIndices); ++section)
    {
        counts[section] = static_cast<std::uint32_t>(sections[section].bytes.size() / kRecordBytes[section]);
    }

    std::size_t offset = kD3wdHeaderBytes + kD3wdDirectoryRecordBytes * static_cast<std::size_t>(kD3wdSectionCount);
    std::size_t offsets[kD3wdSectionCount] = {};

    for (int section = 0; section < kD3wdSectionCount; ++section)
    {
        offset = Align(offset, section == static_cast<int>(D3wdSection::Packets) ? kD3wdPacketAlignment : 16);
        offsets[section] = offset;
        offset += sections[section].bytes.size();
    }

    const std::size_t fileBytes = Align(offset, 16);

    if (fileBytes > std::numeric_limits<std::uint32_t>::max())
    {
        error = "world file too large";
        return false;
    }

    Writer header;
    header.U32(kD3wdMagic);
    header.U16(kD3wdVersion);
    header.U16(static_cast<std::uint16_t>(kD3wdHeaderBytes));
    header.U16(static_cast<std::uint16_t>(kD3wdSectionCount));
    header.U16(0);
    header.U32(static_cast<std::uint32_t>(fileBytes));
    header.U32(0);
    header.U32(kD3wdConverterVersion);
    header.U32(world.lightmapPages);
    header.Zero(4);

    for (int section = 0; section < kD3wdSectionCount; ++section)
    {
        header.U32(static_cast<std::uint32_t>(offsets[section]));
        header.U32(static_cast<std::uint32_t>(sections[section].bytes.size()));
        header.U32(counts[section]);
        header.U32(Fnv1a32(sections[section].bytes));
    }

    WriteLe32(header.bytes.data() + 16, Fnv1a32(header.bytes));

    file.assign(fileBytes, 0);
    std::copy(header.bytes.begin(), header.bytes.end(), file.begin());

    for (int section = 0; section < kD3wdSectionCount; ++section)
    {
        std::copy(sections[section].bytes.begin(), sections[section].bytes.end(), file.begin() + static_cast<std::ptrdiff_t>(offsets[section]));
    }

    return true;
}

bool ReadD3wd(std::span<const std::uint8_t> file, World & world, std::string & error)
{
    world = {};
    const auto fail = [&error](const std::string & message)
    {
        error = "D3WD: " + message;
        return false;
    };

    const std::size_t directoryEnd = kD3wdHeaderBytes + kD3wdDirectoryRecordBytes * static_cast<std::size_t>(kD3wdSectionCount);

    if (file.size() < directoryEnd)
    {
        return fail("truncated header");
    }

    Reader header(file);
    const std::uint32_t magic = header.U32();
    const std::uint16_t version = header.U16();
    const std::uint16_t headerBytes = header.U16();
    const std::uint16_t sectionCount = header.U16();
    const std::uint16_t flags = header.U16();
    const std::uint32_t fileBytes = header.U32();
    const std::uint32_t checksum = header.U32();
    const std::uint32_t converter = header.U32();
    world.lightmapPages = header.U32();

    if (magic != kD3wdMagic || version != kD3wdVersion || headerBytes != kD3wdHeaderBytes || sectionCount != kD3wdSectionCount || flags != 0 ||
        converter != kD3wdConverterVersion || world.lightmapPages > kD3wdMaxLightmapPages || !header.Zero(4))
    {
        return fail("unsupported header");
    }

    if (fileBytes != file.size() || fileBytes % 16 != 0)
    {
        return fail("file size mismatch");
    }

    std::vector<std::uint8_t> headerCopy(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(directoryEnd));
    WriteLe32(headerCopy.data() + 16, 0);

    if (Fnv1a32(headerCopy) != checksum)
    {
        return fail("header checksum mismatch");
    }

    std::span<const std::uint8_t> sections[kD3wdSectionCount];
    std::uint32_t counts[kD3wdSectionCount] = {};
    std::size_t expected = directoryEnd;

    for (int section = 0; section < kD3wdSectionCount; ++section)
    {
        const std::uint32_t offset = header.U32();
        const std::uint32_t bytes = header.U32();
        counts[section] = header.U32();
        const std::uint32_t sectionChecksum = header.U32();
        const std::size_t previousEnd = expected;
        expected = Align(expected, section == static_cast<int>(D3wdSection::Packets) ? kD3wdPacketAlignment : 16);

        if (offset != expected || offset > file.size() || bytes > file.size() - offset)
        {
            return fail("section " + std::to_string(section) + " out of place");
        }

        for (std::size_t pad = previousEnd; pad < offset; ++pad)
        {
            if (file[pad] != 0)
            {
                return fail("nonzero padding");
            }
        }

        sections[section] = file.subspan(offset, bytes);
        expected = offset + bytes;

        if (Fnv1a32(sections[section]) != sectionChecksum)
        {
            return fail("section " + std::to_string(section) + " checksum mismatch");
        }

        if (kRecordBytes[section] != 0 && static_cast<std::size_t>(counts[section]) * kRecordBytes[section] != bytes)
        {
            return fail("section " + std::to_string(section) + " size mismatch");
        }
    }

    if (Align(expected, 16) != file.size())
    {
        return fail("trailing bytes");
    }

    for (std::size_t pad = expected; pad < file.size(); ++pad)
    {
        if (file[pad] != 0)
        {
            return fail("nonzero padding");
        }
    }

    const std::span<const std::uint8_t> strings = sections[static_cast<int>(D3wdSection::Strings)];
    const std::span<const std::uint8_t> packets = sections[static_cast<int>(D3wdSection::Packets)];

    if (packets.size() != static_cast<std::size_t>(counts[static_cast<int>(D3wdSection::Packets)]) * 16 ||
        counts[static_cast<int>(D3wdSection::Strings)] != counts[static_cast<int>(D3wdSection::Materials)])
    {
        return fail("bad string or packet count");
    }

    Reader materials(sections[static_cast<int>(D3wdSection::Materials)]);
    std::size_t stringEnd = 0;

    for (std::uint32_t index = 0; index < counts[static_cast<int>(D3wdSection::Materials)]; ++index)
    {
        const std::uint32_t offset = materials.U32();
        const std::uint32_t bytes = materials.U32();

        // Canonical: names packed in order, each NUL-terminated.
        if (offset != stringEnd || bytes == 0 || bytes >= strings.size() - offset || strings[offset + bytes] != 0)
        {
            return fail("bad material name");
        }

        world.materials.emplace_back(reinterpret_cast<const char *>(strings.data() + offset), bytes);

        if (world.materials.back().find('\0') != std::string::npos)
        {
            return fail("bad material name");
        }

        stringEnd = offset + bytes + 1;
    }

    if (stringEnd != strings.size())
    {
        return fail("unused string bytes");
    }

    const std::size_t surfaceCount = counts[static_cast<int>(D3wdSection::Surfaces)];
    const std::size_t batchCount = counts[static_cast<int>(D3wdSection::Batches)];
    const std::size_t pointCount = counts[static_cast<int>(D3wdSection::PortalPoints)];
    const std::size_t mirrorVertexCount = counts[static_cast<int>(D3wdSection::MirrorPositions)];
    const std::size_t mirrorIndexCount = counts[static_cast<int>(D3wdSection::MirrorIndices)];
    const std::size_t areaCount = counts[static_cast<int>(D3wdSection::Areas)];

    Reader areas(sections[static_cast<int>(D3wdSection::Areas)]);
    std::uint32_t nextSurface = 0;
    std::uint32_t nextBatch = 0;
    std::vector<std::uint32_t> areaChecksums;

    for (std::size_t index = 0; index < areaCount; ++index)
    {
        WorldArea area;
        areas.Bounds(area.bounds, area.firstSurface, area.surfaceCount);
        area.mirrorOffset = { areas.F32(), areas.F32(), areas.F32() };
        area.mirrorScale = areas.F32();
        area.firstBatch = areas.U32();
        area.batchCount = areas.U32();
        areaChecksums.push_back(areas.U32());
        area.layerBatchCount = areas.U32();

        if (area.layerBatchCount > area.batchCount || areaCount > 0xFFFFU || area.firstSurface != nextSurface || area.surfaceCount > surfaceCount - nextSurface || area.firstBatch != nextBatch ||
            area.batchCount > batchCount - nextBatch || !(area.mirrorScale > 0.0f) || !std::isfinite(area.mirrorScale))
        {
            return fail("bad area record");
        }

        nextSurface += area.surfaceCount;
        nextBatch += area.batchCount;
        world.areas.push_back(area);
    }

    if (nextSurface != surfaceCount || nextBatch != batchCount)
    {
        return fail("areas do not cover the surfaces and batches");
    }

    // Each area's surfaces cover its batches in order, unless it keeps none (a section's world);
    // the mirror runs through every surface.
    Reader surfaces(sections[static_cast<int>(D3wdSection::Surfaces)]);
    std::uint32_t nextVertex = 0;
    std::uint32_t nextIndex = 0;
    nextBatch = 0;

    for (std::size_t index = 0; index < surfaceCount; ++index)
    {
        WorldSurface surface;
        surfaces.Bounds(surface.bounds, surface.material, surface.area);
        surface.firstBatch = surfaces.U32();
        surface.batchCount = surfaces.U32();
        surface.firstVertex = surfaces.U32();
        surface.vertexCount = surfaces.U32();
        surface.firstIndex = surfaces.U32();
        surface.indexCount = surfaces.U32();

        const bool inArea = surface.area < areaCount && index >= world.areas[surface.area].firstSurface &&
                            index - world.areas[surface.area].firstSurface < world.areas[surface.area].surfaceCount;

        if (inArea && index == world.areas[surface.area].firstSurface)
        {
            nextBatch = world.areas[surface.area].firstBatch;
        }

        if (!surfaces.Zero(8) || !inArea || surface.material >= world.materials.size() || surface.firstBatch != nextBatch ||
            surface.batchCount > batchCount - nextBatch || surface.firstVertex != nextVertex || surface.vertexCount > mirrorVertexCount - nextVertex ||
            surface.vertexCount > 65536U || surface.firstIndex != nextIndex || surface.indexCount > mirrorIndexCount - nextIndex || surface.indexCount % 3 != 0)
        {
            return fail("bad surface record");
        }

        nextBatch += surface.batchCount;
        nextVertex += surface.vertexCount;
        nextIndex += surface.indexCount;
        world.surfaces.push_back(surface);
        const WorldArea & area = world.areas[surface.area];

        if (index + 1 == area.firstSurface + area.surfaceCount && nextBatch != area.firstBatch + area.batchCount - area.layerBatchCount)
        {
            return fail("an area's surfaces do not cover its batches");
        }
    }

    if (nextVertex != mirrorVertexCount || nextIndex != mirrorIndexCount)
    {
        return fail("surfaces do not cover the mirror");
    }

    Reader portals(sections[static_cast<int>(D3wdSection::Portals)]);
    std::uint32_t nextPoint = 0;

    for (std::uint32_t index = 0; index < counts[static_cast<int>(D3wdSection::Portals)]; ++index)
    {
        WorldPortal portal;
        portal.firstPoint = portals.U32();
        portal.pointCount = portals.U32();
        portal.areas[0] = portals.U32();
        portal.areas[1] = portals.U32();

        if (portal.firstPoint != nextPoint || portal.pointCount < 3 || portal.pointCount > pointCount - nextPoint || portal.areas[0] >= areaCount ||
            portal.areas[1] >= areaCount || portal.areas[0] == portal.areas[1])
        {
            return fail("bad portal record");
        }

        nextPoint += portal.pointCount;
        world.portals.push_back(portal);
    }

    if (nextPoint != pointCount)
    {
        return fail("unused portal points");
    }

    Reader points(sections[static_cast<int>(D3wdSection::PortalPoints)]);

    for (std::size_t index = 0; index < pointCount; ++index)
    {
        world.portalPoints.push_back({ points.F32(), points.F32(), points.F32() });
    }

    Reader nodes(sections[static_cast<int>(D3wdSection::Nodes)]);
    const std::size_t nodeCount = counts[static_cast<int>(D3wdSection::Nodes)];

    for (std::size_t index = 0; index < nodeCount; ++index)
    {
        WorldNode node;
        node.plane = { nodes.F32(), nodes.F32(), nodes.F32(), nodes.F32() };
        node.children[0] = static_cast<std::int32_t>(nodes.U32());
        node.children[1] = static_cast<std::int32_t>(nodes.U32());

        // Children follow their node, as dmap numbers them, so the engine's recursive walks end.
        for (const std::int32_t child : node.children)
        {
            if ((child > 0 && (static_cast<std::size_t>(child) >= nodeCount || static_cast<std::size_t>(child) <= index)) ||
                (child < 0 && static_cast<std::size_t>(-1 - static_cast<std::int64_t>(child)) >= areaCount))
            {
                return fail("bad node child");
            }
        }

        world.nodes.push_back(node);
    }

    if (nodeCount == 0)
    {
        return fail("no nodes");
    }

    // The layers: their records, then their lights' records, then the names packed in order.
    const std::span<const std::uint8_t> layerBytes = sections[static_cast<int>(D3wdSection::Layers)];
    const std::size_t layerCount = counts[static_cast<int>(D3wdSection::Layers)];

    if (layerCount > 0xFFFFU || layerCount > layerBytes.size() / kD3wdLayerRecordBytes)
    {
        return fail("bad layer count");
    }

    {
        Reader layerRecords(layerBytes);
        std::uint32_t nextLight = 0;
        std::vector<std::array<std::uint32_t, 2> > ranges;

        for (std::size_t index = 0; index < layerCount; ++index)
        {
            WorldLightLayer layer;
            const std::uint32_t firstLight = layerRecords.U32();
            const std::uint32_t lightCount = layerRecords.U32();
            layer.lightClass = layerRecords.U32();

            if (!layerRecords.Zero(4) || firstLight != nextLight || lightCount == 0 || lightCount > 4096U || layer.lightClass < 1 ||
                layer.lightClass > 3)
            {
                return fail("bad layer record");
            }

            nextLight += lightCount;
            ranges.push_back({ firstLight, lightCount });
            world.layers.push_back(std::move(layer));
        }

        const std::size_t lightsAt = kD3wdLayerRecordBytes * layerCount;
        std::size_t nameEnd = lightsAt + kD3wdLayerLightRecordBytes * static_cast<std::size_t>(nextLight);

        if (nameEnd > layerBytes.size())
        {
            return fail("bad layer light count");
        }

        Reader lightRecords(layerBytes.subspan(lightsAt));

        for (std::size_t index = 0; index < layerCount; ++index)
        {
            for (std::uint32_t light = 0; light < ranges[index][1]; ++light)
            {
                const std::uint32_t nameOffset = lightRecords.U32();
                std::array<float, 3> color = { lightRecords.F32(), lightRecords.F32(), lightRecords.F32() };
                const auto terminator = nameOffset < layerBytes.size()
                                            ? std::find(layerBytes.begin() + static_cast<std::ptrdiff_t>(nameOffset), layerBytes.end(), std::uint8_t(0))
                                            : layerBytes.end();

                if (nameOffset != nameEnd || terminator == layerBytes.end() || terminator == layerBytes.begin() + static_cast<std::ptrdiff_t>(nameOffset) ||
                    !std::isfinite(color[0]) || !std::isfinite(color[1]) || !std::isfinite(color[2]))
                {
                    return fail("bad layer light record");
                }

                world.layers[index].lights.emplace_back(reinterpret_cast<const char *>(layerBytes.data() + nameOffset),
                                                        static_cast<std::size_t>(terminator - layerBytes.begin()) - nameOffset);
                world.layers[index].colors.push_back(color);
                nameEnd = static_cast<std::size_t>(terminator - layerBytes.begin()) + 1;
            }
        }

        if (nameEnd != layerBytes.size())
        {
            return fail("unused layer bytes");
        }
    }

    // The GUI surfaces: their records, then their entities' names packed in record order.
    {
        const std::span<const std::uint8_t> guiBytes = sections[static_cast<int>(D3wdSection::Guis)];
        const std::size_t guiCount = counts[static_cast<int>(D3wdSection::Guis)];

        if (guiCount > guiBytes.size() / kD3wdGuiRecordBytes)
        {
            return fail("bad GUI surface count");
        }

        Reader guiRecords(guiBytes);
        std::size_t nameEnd = kD3wdGuiRecordBytes * guiCount;

        for (std::size_t index = 0; index < guiCount; ++index)
        {
            ProcGuiSurface gui;
            const std::uint32_t nameOffset = guiRecords.U32();
            gui.gui = guiRecords.U32();
            bool finite = true;

            for (std::array<float, 3> & row : gui.rows)
            {
                for (float & value : row)
                {
                    value = guiRecords.F32();
                    finite = finite && std::isfinite(value);
                }
            }

            const auto terminator = nameOffset < guiBytes.size()
                                        ? std::find(guiBytes.begin() + static_cast<std::ptrdiff_t>(nameOffset), guiBytes.end(), std::uint8_t(0))
                                        : guiBytes.end();

            if (!guiRecords.Zero(8) || gui.gui < 1 || gui.gui > 3 || !finite || nameOffset != nameEnd || terminator == guiBytes.end() ||
                terminator == guiBytes.begin() + static_cast<std::ptrdiff_t>(nameOffset))
            {
                return fail("bad GUI surface record");
            }

            gui.entity.assign(reinterpret_cast<const char *>(guiBytes.data() + nameOffset), static_cast<std::size_t>(terminator - guiBytes.begin()) - nameOffset);
            nameEnd = static_cast<std::size_t>(terminator - guiBytes.begin()) + 1;
            world.guiSurfaces.push_back(std::move(gui));
        }

        if (nameEnd != guiBytes.size())
        {
            return fail("unused GUI surface bytes");
        }
    }

    // The probes: the head, a grid per area, the probes and their layer shares.
    {
        const std::span<const std::uint8_t> probeBytes = sections[static_cast<int>(D3wdSection::Probes)];

        if (probeBytes.size() < kD3wdProbeHeadBytes)
        {
            return fail("truncated probes");
        }

        Reader head(probeBytes);
        const std::size_t gridCount = head.U32();
        const std::size_t probeCount = head.U32();
        const std::size_t shareCount = head.U32();

        if (!head.Zero(4) || (gridCount != 0 && gridCount != areaCount) || probeCount != counts[static_cast<int>(D3wdSection::Probes)] ||
            probeBytes.size() != kD3wdProbeHeadBytes + kD3wdProbeGridBytes * gridCount + kD3wdProbeBytes * probeCount + kD3wdProbeShareBytes * shareCount)
        {
            return fail("bad probe counts");
        }

        Reader grids(probeBytes.subspan(kD3wdProbeHeadBytes));
        Reader probes(probeBytes.subspan(kD3wdProbeHeadBytes + kD3wdProbeGridBytes * gridCount));
        Reader shares(probeBytes.subspan(kD3wdProbeHeadBytes + kD3wdProbeGridBytes * gridCount + kD3wdProbeBytes * probeCount));
        std::size_t nextProbe = 0;
        std::size_t nextShare = 0;

        for (std::size_t index = 0; index < gridCount; ++index)
        {
            WorldProbeGrid grid;
            grid.origin = { grids.F32(), grids.F32(), grids.F32() };
            grid.spacing = grids.F32();
            const std::uint32_t firstProbe = grids.U32();
            const std::uint32_t count = grids.U32();
            grid.fallback = { grids.U8(), grids.U8(), grids.U8() };

            if (!grids.Zero(5) || firstProbe != nextProbe || count > probeCount - nextProbe || !(grid.spacing > 0.0f) || !std::isfinite(grid.spacing) ||
                !std::isfinite(grid.origin[0]) || !std::isfinite(grid.origin[1]) || !std::isfinite(grid.origin[2]))
            {
                return fail("bad probe grid");
            }

            nextProbe += count;
            std::uint32_t previous = 0;

            for (std::uint32_t probeIndex = 0; probeIndex < count; ++probeIndex)
            {
                WorldProbe probe;
                const std::uint32_t key = probes.U32();
                probe.cell = { static_cast<std::uint16_t>(key & 0x7FFU), static_cast<std::uint16_t>((key >> 11) & 0x7FFU), static_cast<std::uint16_t>(key >> 22) };
                probe.color = { probes.U8(), probes.U8(), probes.U8() };
                const std::size_t layers = probes.U8();
                const std::uint32_t firstShare = probes.U32();

                if ((probeIndex != 0 && key <= previous) || firstShare != nextShare || layers > shareCount - nextShare)
                {
                    return fail("bad probe");
                }

                previous = key;

                for (std::size_t share = 0; share < layers; ++share)
                {
                    WorldProbeShare record;
                    record.layer = shares.U16();
                    record.color = { shares.U8(), shares.U8(), shares.U8() };

                    if (!shares.Zero(3) || record.layer >= world.layers.size())
                    {
                        return fail("bad probe layer share");
                    }

                    probe.layers.push_back(record);
                }

                nextShare += layers;
                grid.probes.push_back(std::move(probe));
            }

            world.probes.push_back(std::move(grid));
        }

        if (nextProbe != probeCount || nextShare != shareCount)
        {
            return fail("unused probes");
        }
    }

    Reader batches(sections[static_cast<int>(D3wdSection::Batches)]);
    std::size_t nextPacket = 0;
    std::size_t batchArea = 0;

    for (std::size_t index = 0; index < batchCount; ++index)
    {
        // The area whose batch range holds this batch (areas cover the batches in order).
        while (batchArea < areaCount && index >= world.areas[batchArea].firstBatch + world.areas[batchArea].batchCount)
        {
            ++batchArea;
        }

        WorldBatch batch;
        batches.Bounds(batch.bounds, batch.flags, batch.vertexCount);
        batch.positionOffset = { batches.F32(), batches.F32(), batches.F32() };
        batch.positionScale = batches.F32();
        batch.packetOffset = batches.U32();
        batch.packetQwords = batches.U32();
        batch.material = batches.U16();
        batch.lightmapPage = batches.U16();
        batch.indexCount = batches.U16();

        // A layer batch: one of its area's last ones, of a layer the file has.
        const bool layer = (batch.flags & kBatchFlagLayer) != 0;
        const bool layerPlace = batchArea < areaCount && index >= world.areas[batchArea].firstBatch + world.areas[batchArea].batchCount -
                                                                   world.areas[batchArea].layerBatchCount;

        if (layer != layerPlace || (layer && (batch.flags >> kBatchLayerShift) >= layerCount) || (!layer && (batch.flags >> kBatchLayerShift) != 0))
        {
            return fail("bad layer batch");
        }

        if (batches.U16() != batchArea || (batch.flags & ~(kBatchLayoutMask | kBatchFlagIndexedStrips | kBatchFlagLayer | (0xFFFFU << kBatchLayerShift))) != 0 ||
            (batch.flags & kBatchLayoutMask) != kBatchLayoutWorldLightmapped || batch.material >= world.materials.size() ||
            (batch.lightmapPage != kBatchNoLightmap && batch.lightmapPage >= world.lightmapPages) || batch.packetOffset != nextPacket || batch.packetQwords == 0 ||
            batch.packetQwords > (packets.size() - nextPacket) / 16 || !(batch.positionScale > 0.0f) || !std::isfinite(batch.positionScale))
        {
            return fail("bad batch record");
        }

        if (!CheckPacket(packets.subspan(batch.packetOffset, static_cast<std::size_t>(batch.packetQwords) * 16), batch, error))
        {
            return fail(error + " in batch " + std::to_string(index));
        }

        // One VU1 program draws a world's whole pass.
        if (index != 0 && ((batch.flags ^ world.batches.front().flags) & kBatchFlagIndexedStrips) != 0)
        {
            return fail("batches mix topologies");
        }

        nextPacket += static_cast<std::size_t>(batch.packetQwords) * 16;
        world.batches.push_back(batch);
    }

    if (nextPacket != packets.size())
    {
        return fail("unused packet bytes");
    }

    for (std::size_t index = 0; index < areaCount; ++index)
    {
        const WorldArea & area = world.areas[index];
        const std::size_t start = area.batchCount != 0 ? world.batches[area.firstBatch].packetOffset : 0;
        const std::size_t end = area.batchCount != 0 ? world.batches[area.firstBatch + area.batchCount - 1].packetOffset +
                                                           static_cast<std::size_t>(world.batches[area.firstBatch + area.batchCount - 1].packetQwords) * 16
                                                     : 0;

        if (Fnv1a32(packets.subspan(start, end - start)) != areaChecksums[index])
        {
            return fail("area " + std::to_string(index) + " packet checksum mismatch");
        }
    }

    for (const WorldSurface & surface : world.surfaces)
    {
        for (std::uint32_t batch = surface.firstBatch; batch < surface.firstBatch + surface.batchCount; ++batch)
        {
            if (world.batches[batch].material != surface.material)
            {
                return fail("batch material differs from its surface");
            }
        }
    }

    Reader positions(sections[static_cast<int>(D3wdSection::MirrorPositions)]);

    for (std::size_t index = 0; index < mirrorVertexCount; ++index)
    {
        world.mirrorPositions.push_back({ static_cast<std::int16_t>(positions.U16()), static_cast<std::int16_t>(positions.U16()),
                                          static_cast<std::int16_t>(positions.U16()) });
    }

    Reader mirrorIndices(sections[static_cast<int>(D3wdSection::MirrorIndices)]);

    for (const WorldSurface & surface : world.surfaces)
    {
        for (std::uint32_t index = 0; index < surface.indexCount; ++index)
        {
            const std::uint16_t value = mirrorIndices.U16();

            if (value >= surface.vertexCount)
            {
                return fail("mirror index out of range");
            }

            world.mirrorIndices.push_back(value);
        }
    }

    world.packets.assign(packets.begin(), packets.end());

    // The merged entities: the records, then their names packed in record order.
    const std::span<const std::uint8_t> entities = sections[static_cast<int>(D3wdSection::Entities)];
    const std::size_t entityCount = counts[static_cast<int>(D3wdSection::Entities)];

    if (entityCount > entities.size() / kD3wdEntityRecordBytes)
    {
        return fail("bad entity count");
    }

    Reader records(entities);
    std::size_t nameEnd = kD3wdEntityRecordBytes * entityCount;
    const auto Name = [&](std::uint32_t offset, std::string & name)
    {
        if (offset != nameEnd || offset >= entities.size())
        {
            return false;
        }

        const auto terminator = std::find(entities.begin() + static_cast<std::ptrdiff_t>(offset), entities.end(), std::uint8_t(0));

        if (terminator == entities.end() || terminator == entities.begin() + static_cast<std::ptrdiff_t>(offset))
        {
            return false;
        }

        name.assign(reinterpret_cast<const char *>(entities.data() + offset), static_cast<std::size_t>(terminator - entities.begin()) - offset);
        nameEnd = static_cast<std::size_t>(terminator - entities.begin()) + 1;
        return true;
    };

    for (std::size_t index = 0; index < entityCount; ++index)
    {
        ProcMergedEntity entity;
        const std::uint32_t nameOffset = records.U32();
        const std::uint32_t modelOffset = records.U32();
        const std::uint32_t entityFlags = records.U32();
        entity.surfaces = records.U32();
        bool finite = true;

        for (float & value : entity.origin)
        {
            value = records.F32();
            finite = finite && std::isfinite(value);
        }

        for (std::array<float, 3> & row : entity.axis)
        {
            for (float & value : row)
            {
                value = records.F32();
                finite = finite && std::isfinite(value);
            }
        }

        entity.partial = (entityFlags & kD3wdEntityPartial) != 0;
        entity.drawn = (entityFlags & kD3wdEntityDrawn) != 0;
        entity.folded = (entityFlags & kD3wdEntityFolded) != 0;
        entity.area = records.U32();
        entity.firstSurface = records.U32();
        entity.surfaceCount = records.U32();

        // A drawn entity's surfaces lie in its area; a merged one names none.
        const bool range = entity.drawn ? entity.area < world.areas.size() && entity.surfaceCount != 0 &&
                                              entity.firstSurface >= world.areas[entity.area].firstSurface &&
                                              entity.surfaceCount <= world.areas[entity.area].surfaceCount &&
                                              entity.firstSurface - world.areas[entity.area].firstSurface <=
                                                  world.areas[entity.area].surfaceCount - entity.surfaceCount && !entity.partial
                                        : entity.area == 0 && entity.firstSurface == 0 && entity.surfaceCount == 0;

        // Only a whole merge folds.
        const bool fold = !entity.folded || (!entity.partial && !entity.drawn);

        if (!records.Zero(4) || !range || !fold || (entityFlags & ~(kD3wdEntityPartial | kD3wdEntityDrawn | kD3wdEntityFolded)) != 0 ||
            entity.surfaces == 0 || !finite || !Name(nameOffset, entity.name) ||
            !Name(modelOffset, entity.model))
        {
            return fail("bad entity record");
        }

        world.entities.push_back(std::move(entity));
    }

    if (nameEnd != entities.size())
    {
        return fail("unused entity bytes");
    }

    return true;
}

} // namespace assets
