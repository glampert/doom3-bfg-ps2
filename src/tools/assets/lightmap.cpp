// ================================================================================================
// File: lightmap.cpp
// Brief: Bake a map's static lights (class A) into Light8 pages for the PS2's lightmapped world
// (RENDERING_ARCHITECTURE.md 8.2, 8.3): charts of the lit area surfaces, each texel's light from
// id's projection and falloff images with N.L and ray-cast shadows, split into a per-vertex chroma
// (times a per-chart exposure) and a texel intensity the GS multiplies in with Cd x As.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/lightmap.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <numeric>
#include <set>
#include <unordered_map>

namespace assets
{

namespace
{

// 255 / 128: the most either factor of Cd x As carries.
static constexpr float kMaxScale = 255.0f / 128.0f;
static constexpr int kBvhLeafTriangles = 4;
// Light this dim has no colour worth following.
static constexpr float kChromaDark = 0.02f;
// A texel's rebuilt light this far from the true one (relative) counts as off colour.
static constexpr float kOffColor = 0.1f;
// A vertex or triangle no chart took (degenerate triangles).
static constexpr std::size_t kNoChart = std::numeric_limits<std::size_t>::max();
// A chart baked again at the pattern luxel keeps its finer texels only when at least kPatternDetailTexels of
// them, and kPatternDetailShare of them all, differ from its coarse bake by more than kPatternDetail of
// intensity (1.0 the light's full colour): a pattern resolved, not an even dimming the coarse texels already
// hold, nor a large chart a pattern touches in a corner. The share is the knob that trades memory for detail
// (mars_city1's grate masks at 4 units: 0.1 kept 86% of the detail for 283,207 more texels, 0.2 63% for half
// of them).
static constexpr float kPatternDetail = 0.08f;
static constexpr std::size_t kPatternDetailTexels = 8;
static constexpr float kPatternDetailShare = 0.1f;
// A light whose projected image scores at least this (ImageDetail) is patterned: mars_city1's grate8,
// dropship, newalphagrate3 and newalphagrate3b (0.15 to 0.41); smooth spots and squares score about 0.04,
// soft triangles and lamps 0.05 to 0.08.
static constexpr float kPatternedLight = 0.1f;

static Vec3 Add(const Vec3 & a, const Vec3 & b)
{
    return { a[0] + b[0], a[1] + b[1], a[2] + b[2] };
}

static Vec3 Subtract(const Vec3 & a, const Vec3 & b)
{
    return { a[0] - b[0], a[1] - b[1], a[2] - b[2] };
}

static Vec3 Scale(const Vec3 & a, float scale)
{
    return { a[0] * scale, a[1] * scale, a[2] * scale };
}

static float Dot(const Vec3 & a, const Vec3 & b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static Vec3 Cross(const Vec3 & a, const Vec3 & b)
{
    return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
}

static float Length(const Vec3 & a)
{
    return std::sqrt(Dot(a, a));
}

static Vec3 Normalize(const Vec3 & a, const Vec3 & fallback)
{
    const float length = Length(a);
    return length > 1e-12f ? Scale(a, 1.0f / length) : fallback;
}

static float MaxChannel(const Vec3 & a)
{
    return std::max({ a[0], a[1], a[2] });
}

// ------------------------------------------------------------------------------------------------
// Shadow rays: a BVH over the occluders, any hit along a segment.
// ------------------------------------------------------------------------------------------------

// The shadow casters, in a bounding volume hierarchy. An alpha-tested caster filters a ray by its
// mask; any other stops it.
class Bvh final
{
public:
    Bvh(std::vector<Occluder> occluders, const std::vector<ShadowMask> & masks)
        : m_occluders(std::move(occluders))
        , m_masks(masks)
    {
        if (m_occluders.empty())
        {
            return;
        }

        m_order.resize(m_occluders.size());
        std::iota(m_order.begin(), m_order.end(), std::size_t(0));
        m_centroids.resize(m_occluders.size());

        for (std::size_t index = 0; index < m_occluders.size(); ++index)
        {
            const auto & corners = m_occluders[index].corners;
            m_centroids[index] = Scale(Add(Add(corners[0], corners[1]), corners[2]), 1.0f / 3.0f);
        }

        Build(0, m_order.size());

        // Leaves read occluders in node order.
        std::vector<Occluder> ordered;
        ordered.reserve(m_occluders.size());

        for (const std::size_t index : m_order)
        {
            ordered.push_back(m_occluders[index]);
        }

        m_occluders = std::move(ordered);
        m_texelsPerUnit.assign(m_occluders.size(), 0.0f);

        for (std::size_t index = 0; index < m_occluders.size(); ++index)
        {
            const Occluder & occluder = m_occluders[index];

            if (occluder.mask < 0)
            {
                continue;
            }

            ++m_masked;
            m_texelsPerUnit[index] = TexelsPerUnit(occluder, m_masks[static_cast<std::size_t>(occluder.mask)]);
        }
    }

    // The share of light that reaches 'to' from 'from': 0 past a solid caster, through alpha-tested ones
    // the product of what each lets through. 'footprint' is the spacing of the rays sampled around
    // 'from' (world units), which narrows toward 'to' as they converge on the light: a mask is read at
    // the level whose texels span it there.
    float Visibility(const Vec3 & from, const Vec3 & to, float footprint) const
    {
        if (m_nodes.empty())
        {
            return 1.0f;
        }

        const Vec3 direction = Subtract(to, from);
        Vec3 inverse = {};

        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            inverse[axis] = std::fabs(direction[axis]) > 1e-20f ? 1.0f / direction[axis] : (direction[axis] < 0.0f ? -1e20f : 1e20f);
        }

        std::size_t stack[64];
        std::size_t depth = 0;
        stack[depth++] = 0;
        float transmit = 1.0f;

        while (depth > 0)
        {
            const Node & node = m_nodes[stack[--depth]];

            if (!HitsBox(node, from, inverse))
            {
                continue;
            }

            if (node.count > 0)
            {
                for (std::size_t index = node.first; index < node.first + node.count; ++index)
                {
                    float t = 0.0f;
                    float u = 0.0f;
                    float v = 0.0f;

                    if (!HitsTriangle(m_occluders[index].corners, from, direction, t, u, v))
                    {
                        continue;
                    }

                    if (m_occluders[index].mask < 0)
                    {
                        return 0.0f;
                    }

                    const float passed = Transmit(index, t, u, v, footprint);

                    if (passed <= 0.0f)
                    {
                        return 0.0f;
                    }

                    ++m_maskedHits;
                    transmit *= passed;

                    if (transmit < 1.0f / 512.0f)
                    {
                        return 0.0f;
                    }
                }

                continue;
            }

            if (depth + 2 > std::size(stack))
            {
                // Deeper than any balanced tree of this size; treat as unoccluded.
                continue;
            }

            stack[depth++] = node.left;
            stack[depth++] = node.right;
        }

        return transmit;
    }

    std::size_t Size() const
    {
        return m_occluders.size();
    }

    std::size_t Masked() const
    {
        return m_masked;
    }

    std::size_t MaskedHits() const
    {
        return m_maskedHits;
    }

private:
    struct Node
    {
        Vec3 min = {};
        Vec3 max = {};
        // Leaves: the first occluder and the count; inner nodes: the children.
        std::size_t first = 0;
        std::size_t count = 0;
        std::size_t left = 0;
        std::size_t right = 0;
    };

    // How many of the mask's level 0 texels a world unit of the triangle spans (0 when degenerate).
    static float TexelsPerUnit(const Occluder & occluder, const ShadowMask & mask)
    {
        const ShadowMask::Level & level = mask.levels.front();
        // Both areas doubled: the ratio is the same.
        const float worldArea = Length(Cross(Subtract(occluder.corners[1], occluder.corners[0]), Subtract(occluder.corners[2], occluder.corners[0])));
        const float du1 = occluder.uv[1][0] - occluder.uv[0][0];
        const float dv1 = occluder.uv[1][1] - occluder.uv[0][1];
        const float du2 = occluder.uv[2][0] - occluder.uv[0][0];
        const float dv2 = occluder.uv[2][1] - occluder.uv[0][1];
        const float uvArea = std::fabs(du1 * dv2 - du2 * dv1) * static_cast<float>(level.width) * static_cast<float>(level.height);

        if (!(worldArea > 1e-6f) || !(uvArea > 0.0f))
        {
            return 0.0f;
        }

        return std::sqrt(uvArea / worldArea);
    }

    // What a masked occluder lets through where the ray crosses it (barycentrics u, v at t): its mask
    // sampled bilinearly, repeating, at the level whose texels span the ray's footprint there.
    float Transmit(std::size_t index, float t, float u, float v, float footprint) const
    {
        const Occluder & occluder = m_occluders[index];
        const ShadowMask & mask = m_masks[static_cast<std::size_t>(occluder.mask)];
        const float w = 1.0f - u - v;
        float s = w * occluder.uv[0][0] + u * occluder.uv[1][0] + v * occluder.uv[2][0];
        float r = w * occluder.uv[0][1] + u * occluder.uv[1][1] + v * occluder.uv[2][1];
        s -= std::floor(s);
        r -= std::floor(r);

        float span = footprint * (1.0f - t) * m_texelsPerUnit[index];
        std::size_t levelIndex = 0;

        while (span >= 2.0f && levelIndex + 1 < mask.levels.size())
        {
            span *= 0.5f;
            ++levelIndex;
        }

        const ShadowMask::Level & level = mask.levels[levelIndex];
        const float x = s * static_cast<float>(level.width) - 0.5f;
        const float y = r * static_cast<float>(level.height) - 0.5f;
        const float fx = std::floor(x);
        const float fy = std::floor(y);
        const float ax = x - fx;
        const float ay = y - fy;
        const auto wrap = [](int at, int size)
        {
            const int remainder = at % size;
            return remainder < 0 ? remainder + size : remainder;
        };
        const int x0 = wrap(static_cast<int>(fx), level.width);
        const int y0 = wrap(static_cast<int>(fy), level.height);
        const int x1 = wrap(x0 + 1, level.width);
        const int y1 = wrap(y0 + 1, level.height);
        const auto at = [&level](int column, int row)
        {
            return static_cast<float>(level.transmit[static_cast<std::size_t>(row) * static_cast<std::size_t>(level.width) + static_cast<std::size_t>(column)]);
        };
        const float top = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * ax;
        const float bottom = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * ax;
        return (top + (bottom - top) * ay) / 255.0f;
    }

    std::size_t Build(std::size_t begin, std::size_t end)
    {
        const std::size_t index = m_nodes.size();
        m_nodes.emplace_back();
        Node node;
        Vec3 centroidMin = m_centroids[m_order[begin]];
        Vec3 centroidMax = centroidMin;
        node.min = m_occluders[m_order[begin]].corners[0];
        node.max = node.min;

        for (std::size_t at = begin; at < end; ++at)
        {
            const std::size_t occluder = m_order[at];

            for (const Vec3 & corner : m_occluders[occluder].corners)
            {
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    node.min[axis] = std::min(node.min[axis], corner[axis]);
                    node.max[axis] = std::max(node.max[axis], corner[axis]);
                }
            }

            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                centroidMin[axis] = std::min(centroidMin[axis], m_centroids[occluder][axis]);
                centroidMax[axis] = std::max(centroidMax[axis], m_centroids[occluder][axis]);
            }
        }

        if (end - begin <= static_cast<std::size_t>(kBvhLeafTriangles))
        {
            node.first = begin;
            node.count = end - begin;
            m_nodes[index] = node;
            return index;
        }

        std::size_t axis = 0;

        for (std::size_t candidate = 1; candidate < 3; ++candidate)
        {
            if (centroidMax[candidate] - centroidMin[candidate] > centroidMax[axis] - centroidMin[axis])
            {
                axis = candidate;
            }
        }

        const std::size_t middle = begin + (end - begin) / 2;
        std::nth_element(m_order.begin() + static_cast<std::ptrdiff_t>(begin), m_order.begin() + static_cast<std::ptrdiff_t>(middle),
                         m_order.begin() + static_cast<std::ptrdiff_t>(end), [this, axis](std::size_t a, std::size_t b)
                         {
                             return m_centroids[a][axis] < m_centroids[b][axis] || (m_centroids[a][axis] == m_centroids[b][axis] && a < b);
                         });

        node.count = 0;
        node.left = Build(begin, middle);
        node.right = Build(middle, end);
        m_nodes[index] = node;
        return index;
    }

    static bool HitsBox(const Node & node, const Vec3 & from, const Vec3 & inverse)
    {
        float near = 0.0f;
        float far = 1.0f;

        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            float t0 = (node.min[axis] - from[axis]) * inverse[axis];
            float t1 = (node.max[axis] - from[axis]) * inverse[axis];

            if (t0 > t1)
            {
                std::swap(t0, t1);
            }

            near = std::max(near, t0);
            far = std::min(far, t1);

            if (near > far)
            {
                return false;
            }
        }

        return true;
    }

    // Moller-Trumbore, both faces, hits strictly inside the segment: the hit's t along it and its
    // barycentrics (u for corner 1, v for corner 2).
    static bool HitsTriangle(const std::array<Vec3, 3> & triangle, const Vec3 & from, const Vec3 & direction, float & t, float & u, float & v)
    {
        static constexpr float kEpsilon = 1e-4f;
        const Vec3 edge1 = Subtract(triangle[1], triangle[0]);
        const Vec3 edge2 = Subtract(triangle[2], triangle[0]);
        const Vec3 p = Cross(direction, edge2);
        const float determinant = Dot(edge1, p);

        if (std::fabs(determinant) < 1e-12f)
        {
            return false;
        }

        const float inverse = 1.0f / determinant;
        const Vec3 s = Subtract(from, triangle[0]);
        u = Dot(s, p) * inverse;

        if (u < 0.0f || u > 1.0f)
        {
            return false;
        }

        const Vec3 q = Cross(s, edge1);
        v = Dot(direction, q) * inverse;

        if (v < 0.0f || u + v > 1.0f)
        {
            return false;
        }

        t = Dot(edge2, q) * inverse;
        return t > kEpsilon && t < 1.0f - kEpsilon;
    }

    std::vector<Occluder> m_occluders;
    const std::vector<ShadowMask> & m_masks;
    std::vector<float> m_texelsPerUnit;
    std::vector<Vec3> m_centroids;
    std::vector<std::size_t> m_order;
    std::vector<Node> m_nodes;
    std::size_t m_masked = 0;
    mutable std::size_t m_maskedHits = 0;
};

// ------------------------------------------------------------------------------------------------
// Areas: which lights reach which area (id floods a light through the portals its volume touches).
// ------------------------------------------------------------------------------------------------

static bool BoundsOverlap(const Vec3 & aMin, const Vec3 & aMax, const Vec3 & bMin, const Vec3 & bMax)
{
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        if (aMax[axis] < bMin[axis] || bMax[axis] < aMin[axis])
        {
            return false;
        }
    }

    return true;
}

struct AreaBounds
{
    Vec3 min = {};
    Vec3 max = {};
    bool empty = true;
};

static std::vector<std::vector<std::size_t> > AreaLights(const ProcFile & proc, const std::vector<LightSource> & lights,
                                                         const std::vector<AreaBounds> & areas)
{
    std::vector<std::vector<std::size_t> > reach(static_cast<std::size_t>(proc.areaCount));
    std::vector<std::vector<std::size_t> > portalsOf(static_cast<std::size_t>(proc.areaCount));
    std::vector<AreaBounds> portalBounds(proc.portals.size());

    for (std::size_t index = 0; index < proc.portals.size(); ++index)
    {
        const ProcPortal & portal = proc.portals[index];

        for (const auto & point : portal.points)
        {
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                portalBounds[index].min[axis] = portalBounds[index].empty ? point[axis] : std::min(portalBounds[index].min[axis], point[axis]);
                portalBounds[index].max[axis] = portalBounds[index].empty ? point[axis] : std::max(portalBounds[index].max[axis], point[axis]);
            }

            portalBounds[index].empty = false;
        }

        for (const int area : portal.areas)
        {
            if (area >= 0 && area < proc.areaCount)
            {
                portalsOf[static_cast<std::size_t>(area)].push_back(index);
            }
        }
    }

    for (std::size_t light = 0; light < lights.size(); ++light)
    {
        const LightVolume & volume = lights[light].volume;
        std::vector<bool> seen(static_cast<std::size_t>(proc.areaCount), false);
        std::vector<int> queue;
        const int start = PointInArea(proc, volume.origin);

        if (start >= 0)
        {
            queue.push_back(start);
            seen[static_cast<std::size_t>(start)] = true;
        }
        else
        {
            // In solid: every area the volume touches, as id falls back to.
            for (int area = 0; area < proc.areaCount; ++area)
            {
                const AreaBounds & bounds = areas[static_cast<std::size_t>(area)];

                if (!bounds.empty && BoundsOverlap(bounds.min, bounds.max, volume.boundsMin, volume.boundsMax))
                {
                    queue.push_back(area);
                    seen[static_cast<std::size_t>(area)] = true;
                }
            }
        }

        for (std::size_t head = 0; head < queue.size(); ++head)
        {
            const int area = queue[head];

            for (const std::size_t portal : portalsOf[static_cast<std::size_t>(area)])
            {
                if (portalBounds[portal].empty || !BoundsOverlap(portalBounds[portal].min, portalBounds[portal].max, volume.boundsMin, volume.boundsMax))
                {
                    continue;
                }

                for (const int other : proc.portals[portal].areas)
                {
                    if (other >= 0 && other < proc.areaCount && !seen[static_cast<std::size_t>(other)])
                    {
                        seen[static_cast<std::size_t>(other)] = true;
                        queue.push_back(other);
                    }
                }
            }
        }

        for (const int area : queue)
        {
            reach[static_cast<std::size_t>(area)].push_back(light);
        }
    }

    return reach;
}

// ------------------------------------------------------------------------------------------------
// Charts
// ------------------------------------------------------------------------------------------------

struct Chart
{
    std::size_t area = 0;
    std::size_t surface = 0;
    std::vector<std::size_t> triangles;
    Vec3 normal = {};
    Vec3 u = {};
    Vec3 v = {};
    float luxel = 16.0f;
    // The texel rect: texel 0 starts at (x0, y0) in luxel units of (u, v).
    int x0 = 0;
    int y0 = 0;
    int width = 0;
    int height = 0;
    bool point = false;
    // Baked: intensity over exposure per texel, the exposure, per chart vertex the chroma.
    std::vector<std::uint8_t> texels;
    float exposure = 1.0f;
    std::map<std::uint32_t, Vec3> chroma;
    // Placement.
    int page = -1;
    int pageX = 0;
    int pageY = 0;
};

static Vec3 FaceNormal(const ProcSurface & surface, const std::array<std::uint32_t, 3> & corners, float & area)
{
    const Vec3 & a = surface.vertices[corners[0]].position;
    const Vec3 & b = surface.vertices[corners[1]].position;
    const Vec3 & c = surface.vertices[corners[2]].position;
    Vec3 normal = Cross(Subtract(b, a), Subtract(c, a));
    area = 0.5f * Length(normal);

    // The proc's winding is id's; face the vertex normals whichever way that makes it.
    const Vec3 smooth = Add(Add(surface.vertices[corners[0]].normal, surface.vertices[corners[1]].normal), surface.vertices[corners[2]].normal);

    if (Dot(normal, smooth) < 0.0f)
    {
        normal = Scale(normal, -1.0f);
    }

    return Normalize(normal, Normalize(smooth, Vec3{ 0.0f, 0.0f, 1.0f }));
}

static void ChartBasis(Chart & chart)
{
    // The world axis least along the normal gives u, so axial planes keep axial texels.
    std::size_t axis = 0;

    for (std::size_t candidate = 1; candidate < 3; ++candidate)
    {
        if (std::fabs(chart.normal[candidate]) < std::fabs(chart.normal[axis]))
        {
            axis = candidate;
        }
    }

    Vec3 reference = {};
    reference[axis] = 1.0f;
    chart.u = Normalize(Subtract(reference, Scale(chart.normal, Dot(reference, chart.normal))), Vec3{ 1.0f, 0.0f, 0.0f });
    chart.v = Cross(chart.normal, chart.u);
}

static std::array<float, 2> Project(const Chart & chart, const Vec3 & point)
{
    return { Dot(point, chart.u) / chart.luxel, Dot(point, chart.v) / chart.luxel };
}

static std::uint64_t PositionKey(const Vec3 & position)
{
    std::uint64_t key = 1469598103934665603ULL;

    for (const float value : position)
    {
        const auto quantized = static_cast<std::int64_t>(std::llround(static_cast<double>(value) * 8.0));
        key = (key ^ static_cast<std::uint64_t>(quantized)) * 1099511628211ULL;
    }

    return key;
}

static std::vector<Chart> BuildCharts(const ProcSurface & surface, std::size_t area, std::size_t surfaceIndex, const LightmapPolicy & policy)
{
    const std::size_t count = surface.indices.size() / 3;
    std::vector<Vec3> normals(count);
    std::vector<float> areas(count, 0.0f);
    std::vector<bool> valid(count, false);
    std::unordered_map<std::uint64_t, std::vector<std::size_t> > byEdge;

    for (std::size_t triangle = 0; triangle < count; ++triangle)
    {
        const std::array<std::uint32_t, 3> corners = { surface.indices[triangle * 3], surface.indices[triangle * 3 + 1], surface.indices[triangle * 3 + 2] };
        normals[triangle] = FaceNormal(surface, corners, areas[triangle]);
        valid[triangle] = corners[0] != corners[1] && corners[1] != corners[2] && corners[0] != corners[2];

        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            std::uint64_t a = PositionKey(surface.vertices[corners[corner]].position);
            std::uint64_t b = PositionKey(surface.vertices[corners[(corner + 1) % 3]].position);

            if (a > b)
            {
                std::swap(a, b);
            }

            byEdge[a * 31 + b].push_back(triangle);
        }
    }

    std::vector<std::size_t> seeds(count);
    std::iota(seeds.begin(), seeds.end(), std::size_t(0));
    std::stable_sort(seeds.begin(), seeds.end(), [&areas](std::size_t a, std::size_t b) { return areas[a] > areas[b]; });

    const float minimumDot = std::cos(policy.chartAngle * 3.14159265f / 180.0f);
    std::vector<int> owner(count, -1);
    std::vector<Chart> charts;

    for (const std::size_t seed : seeds)
    {
        if (owner[seed] >= 0 || !valid[seed])
        {
            continue;
        }

        Chart chart;
        chart.area = area;
        chart.surface = surfaceIndex;
        chart.normal = normals[seed];
        chart.luxel = policy.luxelSize;
        const int id = static_cast<int>(charts.size());
        owner[seed] = id;
        chart.triangles.push_back(seed);

        for (std::size_t head = 0; head < chart.triangles.size(); ++head)
        {
            const std::size_t triangle = chart.triangles[head];

            for (std::size_t corner = 0; corner < 3; ++corner)
            {
                std::uint64_t a = PositionKey(surface.vertices[surface.indices[triangle * 3 + corner]].position);
                std::uint64_t b = PositionKey(surface.vertices[surface.indices[triangle * 3 + (corner + 1) % 3]].position);

                if (a > b)
                {
                    std::swap(a, b);
                }

                for (const std::size_t neighbour : byEdge[a * 31 + b])
                {
                    if (owner[neighbour] < 0 && valid[neighbour] && Dot(normals[neighbour], chart.normal) >= minimumDot)
                    {
                        owner[neighbour] = id;
                        chart.triangles.push_back(neighbour);
                    }
                }
            }
        }

        std::sort(chart.triangles.begin(), chart.triangles.end());
        ChartBasis(chart);
        charts.push_back(std::move(chart));
    }

    return charts;
}

// The texel rect a chart needs at its luxel size: every texel bilinear filtering reads, plus the border.
static void ChartRect(const ProcSurface & surface, Chart & chart, const LightmapPolicy & policy)
{
    float minimum[2] = { std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
    float maximum[2] = { -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };

    for (const std::size_t triangle : chart.triangles)
    {
        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            const std::array<float, 2> at = Project(chart, surface.vertices[surface.indices[triangle * 3 + corner]].position);

            for (std::size_t axis = 0; axis < 2; ++axis)
            {
                minimum[axis] = std::min(minimum[axis], at[axis]);
                maximum[axis] = std::max(maximum[axis], at[axis]);
            }
        }
    }

    chart.point = maximum[0] - minimum[0] < 1.0f && maximum[1] - minimum[1] < 1.0f;
    chart.x0 = static_cast<int>(std::floor(minimum[0] - 0.5f)) - policy.border;
    chart.y0 = static_cast<int>(std::floor(minimum[1] - 0.5f)) - policy.border;
    chart.width = static_cast<int>(std::floor(maximum[0] - 0.5f)) + 1 + policy.border - chart.x0 + 1;
    chart.height = static_cast<int>(std::floor(maximum[1] - 0.5f)) + 1 + policy.border - chart.y0 + 1;
}

// ------------------------------------------------------------------------------------------------
// Baking
// ------------------------------------------------------------------------------------------------

struct TexelSample
{
    int triangle = -1;
    float distance = std::numeric_limits<float>::max();
    std::array<float, 3> weights = {};
};

// The barycentric weights of 'p' in (a, b, c), and of the closest point of the triangle to it.
static void ClosestWeights(const std::array<float, 2> & p, const std::array<float, 2> & a, const std::array<float, 2> & b,
                           const std::array<float, 2> & c, std::array<float, 3> & weights, float & distance)
{
    const float v0x = b[0] - a[0];
    const float v0y = b[1] - a[1];
    const float v1x = c[0] - a[0];
    const float v1y = c[1] - a[1];
    const float v2x = p[0] - a[0];
    const float v2y = p[1] - a[1];
    const float d00 = v0x * v0x + v0y * v0y;
    const float d01 = v0x * v1x + v0y * v1y;
    const float d11 = v1x * v1x + v1y * v1y;
    const float d20 = v2x * v0x + v2y * v0y;
    const float d21 = v2x * v1x + v2y * v1y;
    const float denominator = d00 * d11 - d01 * d01;

    if (std::fabs(denominator) > 1e-12f)
    {
        const float wb = (d11 * d20 - d01 * d21) / denominator;
        const float wc = (d00 * d21 - d01 * d20) / denominator;
        const float wa = 1.0f - wb - wc;

        if (wa >= 0.0f && wb >= 0.0f && wc >= 0.0f)
        {
            weights = { wa, wb, wc };
            distance = 0.0f;
            return;
        }
    }

    // Outside (or degenerate in the plane): the nearest point of the three edges.
    const std::array<float, 2> corners[3] = { a, b, c };
    distance = std::numeric_limits<float>::max();

    for (std::size_t edge = 0; edge < 3; ++edge)
    {
        const std::array<float, 2> & from = corners[edge];
        const std::array<float, 2> & to = corners[(edge + 1) % 3];
        const float dx = to[0] - from[0];
        const float dy = to[1] - from[1];
        const float lengthSquared = dx * dx + dy * dy;
        const float t = lengthSquared > 1e-12f ? std::clamp(((p[0] - from[0]) * dx + (p[1] - from[1]) * dy) / lengthSquared, 0.0f, 1.0f) : 0.0f;
        const float ex = from[0] + dx * t - p[0];
        const float ey = from[1] + dy * t - p[1];
        const float edgeDistance = std::sqrt(ex * ex + ey * ey);

        if (edgeDistance < distance)
        {
            distance = edgeDistance;
            weights = { 0.0f, 0.0f, 0.0f };
            weights[edge] = 1.0f - t;
            weights[(edge + 1) % 3] = t;
        }
    }
}

class Baker final
{
public:
    Baker(const LightmapScene & scene, const LightmapPolicy & policy, const Bvh & bvh, LightmapStats & stats)
        : m_scene(scene)
        , m_policy(policy)
        , m_bvh(bvh)
        , m_stats(stats)
    {
    }

    // The light at a vertex of a surface lit per vertex: one shadow ray per light, the colour
    // clipped to what the vertex colour carries.
    Vec3 VertexLight(const Vec3 & point, const Vec3 & normal, const std::vector<std::size_t> & lights)
    {
        Chart chart;
        chart.normal = normal;
        ChartBasis(chart);
        Vec3 light = Light(point, normal, chart, lights, 1);

        for (float & channel : light)
        {
            m_stats.clippedTexels += channel > kMaxScale ? 1U : 0U;
            channel = std::min(channel, kMaxScale);
        }

        return light;
    }

    // The light at a point of a lightmapped surface, as a texel there would take it.
    Vec3 PointLight(const Vec3 & point, const Vec3 & normal, const std::vector<std::size_t> & lights)
    {
        Chart chart;
        chart.normal = normal;
        chart.luxel = m_policy.luxelSize;
        ChartBasis(chart);
        return Light(point, normal, chart, lights, m_policy.shadowSamples);
    }

    // Whether anything that casts shadows lies over 'point' within 'reach' units (a ceiling; a grate
    // counts by what its pattern lets through).
    bool Covered(const Vec3 & point, float reach) const
    {
        return m_bvh.Visibility(point, { point[0], point[1], point[2] + reach }, m_policy.luxelSize) < 0.5f;
    }

    // The light a body at 'point' receives (LightmapPolicy's probes): each light as a surface facing it
    // takes it, times 'probeFacing' unless it is an ambient light, seen by four rays from points
    // 'probeSpread' around the point; the static lights' into 'base', each layer's into 'layers'. 'lean'
    // takes the static, non-ambient lights' directions toward them, each times the brightness it gives the
    // point, and 'weight' that brightness (CHARACTER_SHADOWS.md, SH2: their mean is the dominant direction).
    void ProbeLight(const Vec3 & point, const std::vector<std::size_t> & lights, Vec3 & base, std::map<int, Vec3> & layers, Vec3 & lean,
                    float & weight)
    {
        base = {};
        layers.clear();
        lean = {};
        weight = 0.0f;

        for (const std::size_t index : lights)
        {
            const LightSource & source = m_scene.lights[index];
            const LightVolume & volume = source.volume;
            bool inside = true;

            for (std::size_t axis = 0; axis < 3 && inside; ++axis)
            {
                inside = point[axis] >= volume.boundsMin[axis] - 1.0f && point[axis] <= volume.boundsMax[axis] + 1.0f;
            }

            if (!inside)
            {
                continue;
            }

            const Vec3 toward = Normalize(Subtract(volume.origin, point), { 0.0f, 0.0f, 1.0f });
            const Vec3 color = Scale(EvaluateLight(source, point, toward), source.ambient ? 1.0f : m_policy.probeFacing);

            if (MaxChannel(color) <= 1e-5f)
            {
                continue;
            }

            float visible = 1.0f;

            if (source.castsShadows)
            {
                static constexpr float kOffsets[4][2] = { { 1.0f, 0.0f }, { -1.0f, 0.0f }, { 0.0f, 1.0f }, { 0.0f, -1.0f } };
                float lit = 0.0f;

                for (const auto & offset : kOffsets)
                {
                    const Vec3 from = { point[0] + offset[0] * m_policy.probeSpread, point[1] + offset[1] * m_policy.probeSpread, point[2] };
                    ++m_stats.probeRays;
                    lit += m_bvh.Visibility(from, volume.origin, m_policy.probeSpread);
                }

                visible = lit / 4.0f;
            }

            Vec3 & target = source.layer < 0 ? base : layers[source.layer];
            target = Add(target, Scale(color, visible));

            if (source.layer < 0 && !source.ambient)
            {
                const float brightness = (0.299f * color[0] + 0.587f * color[1] + 0.114f * color[2]) * visible;
                lean = Add(lean, Scale(toward, brightness));
                weight += brightness;
            }
        }
    }

    // Lights the chart's texels and its vertices; texels end as intensity over exposure.
    void Bake(const ProcSurface & surface, const std::vector<std::size_t> & lights, Chart & chart)
    {
        const std::size_t texelCount = static_cast<std::size_t>(chart.width) * static_cast<std::size_t>(chart.height);
        std::vector<TexelSample> samples(texelCount);
        std::vector<Vec3> light(texelCount, Vec3{});

        if (chart.point)
        {
            // One sample: the centroid of the largest triangle.
            std::size_t largest = chart.triangles[0];
            float largestArea = -1.0f;

            for (const std::size_t triangle : chart.triangles)
            {
                float area = 0.0f;
                (void)FaceNormal(surface, { surface.indices[triangle * 3], surface.indices[triangle * 3 + 1], surface.indices[triangle * 3 + 2] }, area);

                if (area > largestArea)
                {
                    largest = triangle;
                    largestArea = area;
                }
            }

            TexelSample centre;
            centre.triangle = static_cast<int>(largest);
            centre.distance = 0.0f;
            centre.weights = { 1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f };
            std::fill(samples.begin(), samples.end(), centre);
        }
        else
        {
            Rasterize(surface, chart, samples);
        }

        std::map<std::uint32_t, Vec3> vertexLight;
        std::map<std::uint32_t, float> vertexWeight;
        Vec3 pointLight = {};

        for (std::size_t texel = 0; texel < texelCount; ++texel)
        {
            const TexelSample & sample = samples[texel];

            if (sample.triangle < 0 || (chart.point && texel > 0))
            {
                continue;
            }

            const std::size_t triangle = static_cast<std::size_t>(sample.triangle);
            Vec3 point = {};
            Vec3 normal = {};

            for (std::size_t corner = 0; corner < 3; ++corner)
            {
                const ProcVertex & vertex = surface.vertices[surface.indices[triangle * 3 + corner]];
                point = Add(point, Scale(vertex.position, sample.weights[corner]));
                normal = Add(normal, Scale(vertex.normal, sample.weights[corner]));
            }

            normal = Normalize(normal, chart.normal);
            light[texel] = Light(point, normal, chart, lights, m_policy.shadowSamples);

            if (chart.point)
            {
                pointLight = light[texel];
                continue;
            }

            if (sample.distance == 0.0f)
            {
                for (std::size_t corner = 0; corner < 3; ++corner)
                {
                    const std::uint32_t vertex = surface.indices[triangle * 3 + corner];
                    vertexLight[vertex] = Add(vertexLight[vertex], Scale(light[texel], sample.weights[corner]));
                    vertexWeight[vertex] += sample.weights[corner];
                }
            }
        }

        if (chart.point)
        {
            std::fill(light.begin(), light.end(), pointLight);
        }

        // Chroma per chart vertex; a vertex no texel centre fell inside is sampled where it is.
        for (const std::size_t triangle : chart.triangles)
        {
            for (std::size_t corner = 0; corner < 3; ++corner)
            {
                const std::uint32_t vertex = surface.indices[triangle * 3 + corner];

                if (chart.chroma.count(vertex) != 0)
                {
                    continue;
                }

                Vec3 sum = chart.point ? pointLight : vertexLight[vertex];

                if (!chart.point && vertexWeight[vertex] <= 1e-6f)
                {
                    const ProcVertex & source = surface.vertices[vertex];
                    sum = Light(source.position, Normalize(source.normal, chart.normal), chart, lights, m_policy.shadowSamples);
                }

                const float peak = MaxChannel(sum);
                chart.chroma[vertex] = peak > 1e-5f ? Scale(sum, 1.0f / peak) : Vec3{ 1.0f, 1.0f, 1.0f };
            }
        }

        // Each texel's intensity against the chroma the GS interpolates there.
        std::vector<float> intensity(texelCount, 0.0f);
        float peak = 0.0f;

        for (std::size_t texel = 0; texel < texelCount; ++texel)
        {
            const TexelSample & sample = samples[texel];

            if (sample.triangle < 0)
            {
                continue;
            }

            const std::size_t triangle = static_cast<std::size_t>(sample.triangle);
            Vec3 chroma = {};

            for (std::size_t corner = 0; corner < 3; ++corner)
            {
                chroma = Add(chroma, Scale(chart.chroma[surface.indices[triangle * 3 + corner]], sample.weights[corner]));
            }

            const float norm = Dot(chroma, chroma);
            intensity[texel] = norm > 1e-12f ? std::max(0.0f, Dot(light[texel], chroma) / norm) : 0.0f;
            peak = std::max(peak, intensity[texel]);

            // How far the colour the GS rebuilds (the intensity times the interpolated chroma) lands
            // from the light, inside the triangles.
            if (sample.distance == 0.0f && MaxChannel(light[texel]) >= kChromaDark)
            {
                const float miss = Length(Subtract(light[texel], Scale(chroma, intensity[texel]))) / Length(light[texel]);
                ++m_stats.litTexels;
                m_stats.offColorTexels += miss > kOffColor ? 1U : 0U;
            }
        }

        m_stats.maxIntensity = std::max(m_stats.maxIntensity, peak);
        chart.exposure = std::clamp(peak / kMaxScale, m_policy.minExposure, kMaxScale);
        chart.texels.assign(texelCount, 0);
        std::vector<bool> filled(texelCount, false);

        for (std::size_t texel = 0; texel < texelCount; ++texel)
        {
            if (samples[texel].triangle < 0)
            {
                continue;
            }

            const float value = std::round(intensity[texel] / chart.exposure * 128.0f);
            m_stats.clippedTexels += value > 255.0f ? 1U : 0U;
            chart.texels[texel] = static_cast<std::uint8_t>(std::clamp(value, 0.0f, 255.0f));
            filled[texel] = true;
        }

        Dilate(chart, filled);
    }

private:
    // Each texel's nearest triangle of the chart, within reach of the rect.
    void Rasterize(const ProcSurface & surface, const Chart & chart, std::vector<TexelSample> & samples) const
    {
        static constexpr float kReach = 2.5f;

        for (const std::size_t triangle : chart.triangles)
        {
            std::array<std::array<float, 2>, 3> corners = {};
            float minimum[2] = { std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
            float maximum[2] = { -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };

            for (std::size_t corner = 0; corner < 3; ++corner)
            {
                const std::array<float, 2> at = Project(chart, surface.vertices[surface.indices[triangle * 3 + corner]].position);
                corners[corner] = { at[0] - static_cast<float>(chart.x0), at[1] - static_cast<float>(chart.y0) };

                for (std::size_t axis = 0; axis < 2; ++axis)
                {
                    minimum[axis] = std::min(minimum[axis], corners[corner][axis]);
                    maximum[axis] = std::max(maximum[axis], corners[corner][axis]);
                }
            }

            const int xBegin = std::max(0, static_cast<int>(std::floor(minimum[0] - kReach)));
            const int yBegin = std::max(0, static_cast<int>(std::floor(minimum[1] - kReach)));
            const int xEnd = std::min(chart.width, static_cast<int>(std::ceil(maximum[0] + kReach)));
            const int yEnd = std::min(chart.height, static_cast<int>(std::ceil(maximum[1] + kReach)));

            for (int y = yBegin; y < yEnd; ++y)
            {
                for (int x = xBegin; x < xEnd; ++x)
                {
                    TexelSample & sample = samples[static_cast<std::size_t>(y) * static_cast<std::size_t>(chart.width) + static_cast<std::size_t>(x)];
                    std::array<float, 3> weights = {};
                    float distance = 0.0f;
                    ClosestWeights({ static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f }, corners[0], corners[1], corners[2], weights, distance);

                    if (distance <= kReach && distance < sample.distance)
                    {
                        sample.triangle = static_cast<int>(triangle);
                        sample.distance = distance;
                        sample.weights = weights;
                    }
                }
            }
        }
    }

    // 'shadowSamples' rays per shadowing light: 1, or 4 on a 2x2 grid inside the chart's texel.
    Vec3 Light(const Vec3 & point, const Vec3 & normal, const Chart & chart, const std::vector<std::size_t> & lights, int shadowSamples)
    {
        Vec3 sum = {};

        for (const std::size_t index : lights)
        {
            const LightSource & source = m_scene.lights[index];
            const LightVolume & volume = source.volume;
            bool inside = true;

            for (std::size_t axis = 0; axis < 3 && inside; ++axis)
            {
                inside = point[axis] >= volume.boundsMin[axis] - 1.0f && point[axis] <= volume.boundsMax[axis] + 1.0f;
            }

            if (!inside)
            {
                continue;
            }

            const Vec3 color = EvaluateLight(source, point, normal);

            if (MaxChannel(color) <= 1e-5f)
            {
                continue;
            }

            float visible = 1.0f;

            if (source.castsShadows)
            {
                const int samples = shadowSamples >= 4 ? 4 : 1;
                // The rays' spacing, which picks the level of a grate's mask they read.
                const float footprint = chart.luxel * (samples == 1 ? 1.0f : 0.5f);
                float lit = 0.0f;

                for (int sample = 0; sample < samples; ++sample)
                {
                    // A 2x2 grid a quarter texel from the centre, in the chart's plane.
                    const float du = samples == 1 ? 0.0f : ((sample & 1) != 0 ? 0.25f : -0.25f);
                    const float dv = samples == 1 ? 0.0f : ((sample & 2) != 0 ? 0.25f : -0.25f);
                    const Vec3 offset = Add(Scale(chart.u, du * chart.luxel), Scale(chart.v, dv * chart.luxel));
                    const Vec3 from = Add(Add(point, offset), Scale(normal, m_policy.rayOffset));
                    ++m_stats.rays;
                    lit += m_bvh.Visibility(from, volume.origin, footprint);
                }

                visible = lit / static_cast<float>(samples);
            }

            sum = Add(sum, Scale(color, visible));
        }

        return sum;
    }

    // Texels no triangle reached take the brightest filled neighbour.
    static void Dilate(Chart & chart, std::vector<bool> & filled)
    {
        for (int pass = 0; pass < chart.width + chart.height; ++pass)
        {
            bool changed = false;
            std::vector<bool> next = filled;

            for (int y = 0; y < chart.height; ++y)
            {
                for (int x = 0; x < chart.width; ++x)
                {
                    const std::size_t texel = static_cast<std::size_t>(y) * static_cast<std::size_t>(chart.width) + static_cast<std::size_t>(x);

                    if (filled[texel])
                    {
                        continue;
                    }

                    int best = -1;

                    for (int dy = -1; dy <= 1; ++dy)
                    {
                        for (int dx = -1; dx <= 1; ++dx)
                        {
                            const int nx = x + dx;
                            const int ny = y + dy;

                            if (nx < 0 || ny < 0 || nx >= chart.width || ny >= chart.height)
                            {
                                continue;
                            }

                            const std::size_t neighbour = static_cast<std::size_t>(ny) * static_cast<std::size_t>(chart.width) + static_cast<std::size_t>(nx);

                            if (filled[neighbour])
                            {
                                best = std::max(best, static_cast<int>(chart.texels[neighbour]));
                            }
                        }
                    }

                    if (best >= 0)
                    {
                        chart.texels[texel] = static_cast<std::uint8_t>(best);
                        next[texel] = true;
                        changed = true;
                    }
                }
            }

            filled = next;

            if (!changed)
            {
                break;
            }
        }
    }

    const LightmapScene & m_scene;
    const LightmapPolicy & m_policy;
    const Bvh & m_bvh;
    LightmapStats & m_stats;
};

// ------------------------------------------------------------------------------------------------
// Chroma subdivision
// ------------------------------------------------------------------------------------------------

// Cd x As carries a lightmapped surface's intensity per texel but its chroma per vertex, so a large
// triangle shows one colour gradient across it, whatever its lights do there. This splits the
// triangles whose light turns away from that gradient. Each split bisects a triangle's longest
// edge, after refining any neighbour across it whose own longest edge is another (Rivara's
// longest-edge propagation, which keeps the shapes from thinning), and every triangle sharing the
// edge, in any surface of any area, splits at the same point: no T-junction opens.
class ChromaSubdivider final
{
public:
    ChromaSubdivider(const LightmapPolicy & policy, Baker & baker, LightmapStats & stats)
        : m_policy(policy)
        , m_baker(baker)
        , m_stats(stats)
    {
    }

    // Every surface added splits with its neighbours; the 'chroma' ones (lightmapped) are tested.
    void AddSurface(ProcSurface & surface, std::vector<std::size_t> lights, bool chroma)
    {
        Piece piece;
        piece.surface = &surface;
        piece.lights = std::move(lights);
        piece.chroma = chroma;
        piece.firstTriangle = static_cast<std::uint32_t>(m_triangles.size());
        piece.triangleCount = static_cast<std::uint32_t>(surface.indices.size() / 3);
        piece.vertexChroma.assign(surface.vertices.size(), Vec3{});
        piece.chromaKnown.assign(surface.vertices.size(), false);

        for (const ProcVertex & vertex : surface.vertices)
        {
            piece.keys.push_back(PositionKey(vertex.position));
        }

        const auto pieceIndex = static_cast<std::uint32_t>(m_pieces.size());
        m_pieces.push_back(std::move(piece));

        for (std::size_t index = 0; index + 2 < surface.indices.size(); index += 3)
        {
            Triangle triangle;
            triangle.piece = pieceIndex;
            triangle.corners = { surface.indices[index], surface.indices[index + 1], surface.indices[index + 2] };
            m_triangles.push_back(triangle);
            Register(static_cast<std::uint32_t>(m_triangles.size() - 1));
        }
    }

    // Splits until no tested triangle needs it, then writes each changed surface's triangles back,
    // a source triangle's pieces where it stood.
    bool Run(std::string & error)
    {
        const std::size_t raysBefore = m_stats.rays;
        const std::size_t limit = m_triangles.size() * 8 + 65536;

        for (const Piece & piece : m_pieces)
        {
            for (std::uint32_t triangle = 0; piece.chroma && triangle < piece.triangleCount; ++triangle)
            {
                m_queue.push_back(piece.firstTriangle + triangle);
            }
        }

        while (!m_queue.empty())
        {
            const std::uint32_t triangle = m_queue.front();
            m_queue.pop_front();

            if (Alive(triangle) && NeedsSplit(triangle))
            {
                Bisect(triangle, 0);
            }

            if (m_triangles.size() > limit)
            {
                error = "chroma subdivision split more than " + std::to_string(limit) + " triangles";
                return false;
            }
        }

        m_stats.chromaRays += m_stats.rays - raysBefore;

        // No live triangle may keep an edge another split: its neighbours' new vertex would sit on it.
        for (const Piece & piece : m_pieces)
        {
            for (const auto & [edge, middle] : piece.midpoints)
            {
                const std::uint64_t a = piece.keys[edge.first];
                const std::uint64_t b = piece.keys[edge.second];

                if (a != b && !Neighbours(kNone, a < b ? EdgeKey{ a, b } : EdgeKey{ b, a }).empty())
                {
                    error = "chroma subdivision left a T-junction in " + piece.surface->material;
                    return false;
                }
            }
        }

        for (Piece & piece : m_pieces)
        {
            if (!piece.changed)
            {
                continue;
            }

            if (piece.surface->vertices.size() > 0xFFFFU)
            {
                error = "chroma subdivision gave a surface of " + piece.surface->material + " more than 65,535 vertices";
                return false;
            }

            std::vector<std::uint32_t> indices;
            std::vector<std::uint32_t> stack;

            for (std::uint32_t root = 0; root < piece.triangleCount; ++root)
            {
                stack.push_back(piece.firstTriangle + root);

                while (!stack.empty())
                {
                    const std::uint32_t triangle = stack.back();
                    stack.pop_back();
                    const Triangle & current = m_triangles[triangle];

                    if (Alive(triangle))
                    {
                        indices.insert(indices.end(), current.corners.begin(), current.corners.end());
                        continue;
                    }

                    stack.push_back(current.children[1]);
                    stack.push_back(current.children[0]);
                }
            }

            piece.surface->indices = std::move(indices);
        }

        return true;
    }

private:
    using EdgeKey = std::pair<std::uint64_t, std::uint64_t>;

    // Neighbour refinement deeper than this splits across the edge as it stands (still conforming).
    static constexpr int kMaxDepth = 48;
    // Sample rows per side of a tested triangle, at most.
    static constexpr int kMaxSteps = 8;

    struct Piece
    {
        ProcSurface * surface = nullptr;
        std::vector<std::size_t> lights;
        bool chroma = false;
        bool changed = false;
        std::uint32_t firstTriangle = 0;
        std::uint32_t triangleCount = 0;
        std::vector<std::uint64_t> keys;
        std::vector<Vec3> vertexChroma;
        std::vector<bool> chromaKnown;
        // The vertex made on each split edge, by its corners' indices (low first).
        std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> midpoints;
    };

    static constexpr std::uint32_t kNone = 0xFFFFFFFFU;

    struct Triangle
    {
        std::uint32_t piece = 0;
        std::array<std::uint32_t, 3> corners = {};
        // Set once split: the halves, which hold the split edge's two parts.
        std::array<std::uint32_t, 2> children = { kNone, kNone };
    };

    static std::uint64_t EdgeHash(const EdgeKey & key)
    {
        return (key.first * 0x9E3779B97F4A7C15ULL) ^ key.second;
    }

    bool Alive(std::uint32_t triangle) const
    {
        return m_triangles[triangle].children[0] == kNone;
    }

    EdgeKey KeyOf(std::uint32_t triangle, int edge) const
    {
        const Triangle & current = m_triangles[triangle];
        const Piece & piece = m_pieces[current.piece];
        const std::uint64_t a = piece.keys[current.corners[static_cast<std::size_t>(edge)]];
        const std::uint64_t b = piece.keys[current.corners[static_cast<std::size_t>((edge + 1) % 3)]];
        return a < b ? EdgeKey{ a, b } : EdgeKey{ b, a };
    }

    double EdgeLengthSquared(std::uint32_t triangle, int edge) const
    {
        const Triangle & current = m_triangles[triangle];
        const ProcSurface & surface = *m_pieces[current.piece].surface;
        const Vec3 & a = surface.vertices[current.corners[static_cast<std::size_t>(edge)]].position;
        const Vec3 & b = surface.vertices[current.corners[static_cast<std::size_t>((edge + 1) % 3)]].position;
        double sum = 0.0;

        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const double delta = static_cast<double>(a[axis]) - static_cast<double>(b[axis]);
            sum += delta * delta;
        }

        return sum;
    }

    // The longest edge, ties broken by the edge's key so every triangle sharing it agrees.
    int LongestEdge(std::uint32_t triangle) const
    {
        int best = 0;
        double bestLength = -1.0;
        EdgeKey bestKey = {};

        for (int edge = 0; edge < 3; ++edge)
        {
            const double length = EdgeLengthSquared(triangle, edge);
            const EdgeKey key = KeyOf(triangle, edge);

            if (length > bestLength || (length == bestLength && key > bestKey))
            {
                best = edge;
                bestLength = length;
                bestKey = key;
            }
        }

        return best;
    }

    // Two corners in one place (to the keys' 1/8 unit): a sliver no crack could show through. It
    // joins no edge and never splits, so no split edge reappears in its halves.
    bool Degenerate(std::uint32_t triangle) const
    {
        for (int edge = 0; edge < 3; ++edge)
        {
            const EdgeKey key = KeyOf(triangle, edge);

            if (key.first == key.second)
            {
                return true;
            }
        }

        return false;
    }

    // Lists the triangle under its edges.
    void Register(std::uint32_t triangle)
    {
        if (Degenerate(triangle))
        {
            return;
        }

        for (int edge = 0; edge < 3; ++edge)
        {
            m_edges[EdgeHash(KeyOf(triangle, edge))].push_back(triangle);
        }
    }

    // The live triangles other than 'triangle' with an edge 'key', and which edge it is in each.
    std::vector<std::pair<std::uint32_t, int> > Neighbours(std::uint32_t triangle, const EdgeKey & key) const
    {
        std::vector<std::pair<std::uint32_t, int> > neighbours;
        const auto found = m_edges.find(EdgeHash(key));

        if (found == m_edges.end())
        {
            return neighbours;
        }

        for (const std::uint32_t other : found->second)
        {
            const bool listed =
                std::any_of(neighbours.begin(), neighbours.end(), [other](const std::pair<std::uint32_t, int> & entry) { return entry.first == other; });

            if (other == triangle || listed || !Alive(other))
            {
                continue;
            }

            for (int edge = 0; edge < 3; ++edge)
            {
                if (KeyOf(other, edge) == key)
                {
                    neighbours.emplace_back(other, edge);
                    break;
                }
            }
        }

        return neighbours;
    }

    // The vertex halfway along the piece's edge (a, b), made once per edge: its position is the same
    // sum in every surface whose corners are the same, so the halves meet exactly.
    std::uint32_t Midpoint(Piece & piece, std::uint32_t a, std::uint32_t b)
    {
        const std::pair<std::uint32_t, std::uint32_t> edge = a < b ? std::make_pair(a, b) : std::make_pair(b, a);
        const auto found = piece.midpoints.find(edge);

        if (found != piece.midpoints.end())
        {
            return found->second;
        }

        const ProcVertex & from = piece.surface->vertices[a];
        const ProcVertex & to = piece.surface->vertices[b];
        ProcVertex middle;

        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            middle.position[axis] = (from.position[axis] + to.position[axis]) * 0.5f;
        }

        middle.uv = { (from.uv[0] + to.uv[0]) * 0.5f, (from.uv[1] + to.uv[1]) * 0.5f };
        middle.normal = Normalize(Add(from.normal, to.normal), from.normal);
        const auto index = static_cast<std::uint32_t>(piece.surface->vertices.size());
        piece.surface->vertices.push_back(middle);
        piece.keys.push_back(PositionKey(middle.position));
        piece.vertexChroma.push_back(Vec3{});
        piece.chromaKnown.push_back(false);
        piece.midpoints.emplace(edge, index);
        ++m_stats.chromaVertices;
        return index;
    }

    // Halves the triangle at its 'edge', the winding kept.
    void Split(std::uint32_t triangle, int edge)
    {
        const Triangle current = m_triangles[triangle];
        Piece & piece = m_pieces[current.piece];
        const std::uint32_t a = current.corners[static_cast<std::size_t>(edge)];
        const std::uint32_t b = current.corners[static_cast<std::size_t>((edge + 1) % 3)];
        const std::uint32_t c = current.corners[static_cast<std::size_t>((edge + 2) % 3)];
        const std::uint32_t middle = Midpoint(piece, a, b);
        const auto first = static_cast<std::uint32_t>(m_triangles.size());

        Triangle half;
        half.piece = current.piece;
        half.corners = { a, middle, c };
        m_triangles.push_back(half);
        half.corners = { middle, b, c };
        m_triangles.push_back(half);
        m_triangles[triangle].children = { first, first + 1 };
        Register(first);
        Register(first + 1);
        piece.changed = true;
        ++m_stats.chromaTriangles;

        if (piece.chroma)
        {
            m_queue.push_back(first);
            m_queue.push_back(first + 1);
        }
    }

    // Bisects the triangle's longest edge and every triangle across it, refining first a neighbour
    // whose longest edge is another.
    void Bisect(std::uint32_t triangle, int depth)
    {
        while (Alive(triangle))
        {
            const int edge = LongestEdge(triangle);
            const EdgeKey key = KeyOf(triangle, edge);
            const std::vector<std::pair<std::uint32_t, int> > neighbours = Neighbours(triangle, key);
            bool refined = false;

            for (std::size_t index = 0; depth < kMaxDepth && index < neighbours.size() && !refined; ++index)
            {
                if (LongestEdge(neighbours[index].first) != neighbours[index].second)
                {
                    Bisect(neighbours[index].first, depth + 1);
                    refined = true;
                }
            }

            if (refined)
            {
                continue;
            }

            Split(triangle, edge);

            for (const auto & [other, otherEdge] : neighbours)
            {
                Split(other, otherEdge);
            }
        }
    }

    // The colour of the light at a vertex, its brightest channel 1 (white where it is dark), as the
    // bake's vertex colours carry it.
    const Vec3 & VertexChroma(Piece & piece, std::uint32_t vertex)
    {
        if (!piece.chromaKnown[vertex])
        {
            const ProcVertex & source = piece.surface->vertices[vertex];
            const Vec3 light = m_baker.PointLight(source.position, Normalize(source.normal, Vec3{ 0.0f, 0.0f, 1.0f }), piece.lights);
            const float peak = MaxChannel(light);
            piece.vertexChroma[vertex] = peak > 1e-5f ? Scale(light, 1.0f / peak) : Vec3{ 1.0f, 1.0f, 1.0f };
            piece.chromaKnown[vertex] = true;
        }

        return piece.vertexChroma[vertex];
    }

    // Whether the light anywhere on a grid across the triangle (rows about chromaEdge apart) turns
    // further from the colour its corners interpolate there than the policy allows.
    bool NeedsSplit(std::uint32_t triangle)
    {
        const Triangle current = m_triangles[triangle];
        Piece & piece = m_pieces[current.piece];

        if (!piece.chroma || Degenerate(triangle))
        {
            return false;
        }

        const double longest = std::sqrt(EdgeLengthSquared(triangle, LongestEdge(triangle)));

        if (longest <= static_cast<double>(m_policy.chromaEdge))
        {
            return false;
        }

        ++m_stats.chromaTested;
        std::array<Vec3, 3> chroma = {};

        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            chroma[corner] = VertexChroma(piece, current.corners[corner]);
        }

        const ProcSurface & surface = *piece.surface;
        const int steps = std::min(kMaxSteps, static_cast<int>(std::ceil(longest / static_cast<double>(m_policy.chromaEdge))));

        for (int i = 0; i <= steps; ++i)
        {
            for (int j = 0; i + j <= steps; ++j)
            {
                const int k = steps - i - j;

                if (i == steps || j == steps || k == steps)
                {
                    continue;
                }

                const std::array<float, 3> weights = { static_cast<float>(i) / static_cast<float>(steps), static_cast<float>(j) / static_cast<float>(steps),
                                                       static_cast<float>(k) / static_cast<float>(steps) };
                Vec3 point = {};
                Vec3 normal = {};
                Vec3 interpolated = {};

                for (std::size_t corner = 0; corner < 3; ++corner)
                {
                    const ProcVertex & vertex = surface.vertices[current.corners[corner]];
                    point = Add(point, Scale(vertex.position, weights[corner]));
                    normal = Add(normal, Scale(vertex.normal, weights[corner]));
                    interpolated = Add(interpolated, Scale(chroma[corner], weights[corner]));
                }

                const Vec3 light = m_baker.PointLight(point, Normalize(normal, Vec3{ 0.0f, 0.0f, 1.0f }), piece.lights);
                const float norm = Dot(interpolated, interpolated);

                if (MaxChannel(light) < kChromaDark || norm <= 1e-12f)
                {
                    continue;
                }

                // What the texel's intensity cannot fix: the light's part across the interpolated chroma.
                const Vec3 across = Subtract(light, Scale(interpolated, Dot(light, interpolated) / norm));

                if (Length(across) > m_policy.chromaError * Length(light))
                {
                    ++m_stats.chromaSplit;
                    return true;
                }
            }
        }

        return false;
    }

    const LightmapPolicy & m_policy;
    Baker & m_baker;
    LightmapStats & m_stats;
    std::vector<Piece> m_pieces;
    std::vector<Triangle> m_triangles;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t> > m_edges;
    std::deque<std::uint32_t> m_queue;
};

// The lights whose volume reaches the surface, of those its area receives.
static std::vector<std::size_t> SurfaceLights(const ProcSurface & surface, const std::vector<std::size_t> & areaLights, const std::vector<LightSource> & sources)
{
    AreaBounds bounds;

    for (const ProcVertex & vertex : surface.vertices)
    {
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            bounds.min[axis] = bounds.empty ? vertex.position[axis] : std::min(bounds.min[axis], vertex.position[axis]);
            bounds.max[axis] = bounds.empty ? vertex.position[axis] : std::max(bounds.max[axis], vertex.position[axis]);
        }

        bounds.empty = false;
    }

    std::vector<std::size_t> lights;

    for (const std::size_t light : areaLights)
    {
        const LightVolume & volume = sources[light].volume;

        if (BoundsOverlap(bounds.min, bounds.max, volume.boundsMin, volume.boundsMax))
        {
            lights.push_back(light);
        }
    }

    return lights;
}

// The lights of 'lights' that bake into 'layer' (-1: the static light).
static std::vector<std::size_t> OfLayer(const std::vector<std::size_t> & lights, const std::vector<LightSource> & sources, int layer)
{
    std::vector<std::size_t> output;

    for (const std::size_t light : lights)
    {
        if (sources[light].layer == layer)
        {
            output.push_back(light);
        }
    }

    return output;
}

// Whether a layer's baked chart lights anything: a texel of at least two steps (1.5% of the least
// exposure) is worth a draw.
static bool LayerTouches(const Chart & chart)
{
    return std::any_of(chart.texels.begin(), chart.texels.end(), [](std::uint8_t texel)
                       {
                           return texel >= 2;
                       });
}

// A chart whose texels vary by at most 'steps' becomes one texel (3x3 with its border).
// How many of a finer bake's texels its coarse bake misses by more than kPatternDetail of intensity, the
// coarse texels read bilinearly where the fine texel's centre falls: the detail the finer texels show.
static std::size_t PatternDetail(const Chart & coarse, const Chart & fine)
{
    const auto coarseAt = [&coarse](int x, int y)
    {
        x = std::clamp(x, 0, coarse.width - 1);
        y = std::clamp(y, 0, coarse.height - 1);
        return static_cast<float>(coarse.texels[static_cast<std::size_t>(y) * static_cast<std::size_t>(coarse.width) + static_cast<std::size_t>(x)]) /
               128.0f * coarse.exposure;
    };
    const float scale = fine.luxel / coarse.luxel;
    std::size_t detail = 0;

    for (int y = 0; y < fine.height; ++y)
    {
        for (int x = 0; x < fine.width; ++x)
        {
            const float cx = (static_cast<float>(fine.x0 + x) + 0.5f) * scale - static_cast<float>(coarse.x0) - 0.5f;
            const float cy = (static_cast<float>(fine.y0 + y) + 0.5f) * scale - static_cast<float>(coarse.y0) - 0.5f;
            const float fx = std::floor(cx);
            const float fy = std::floor(cy);
            const int ix = static_cast<int>(fx);
            const int iy = static_cast<int>(fy);
            const float ax = cx - fx;
            const float ay = cy - fy;
            const float top = coarseAt(ix, iy) + (coarseAt(ix + 1, iy) - coarseAt(ix, iy)) * ax;
            const float bottom = coarseAt(ix, iy + 1) + (coarseAt(ix + 1, iy + 1) - coarseAt(ix, iy + 1)) * ax;
            const float expected = top + (bottom - top) * ay;
            const float actual =
                static_cast<float>(fine.texels[static_cast<std::size_t>(y) * static_cast<std::size_t>(fine.width) + static_cast<std::size_t>(x)]) / 128.0f *
                fine.exposure;
            detail += std::fabs(actual - expected) > kPatternDetail ? 1U : 0U;
        }
    }

    return detail;
}

// How patterned a light's projected image is: the mean difference between its brightness and a copy box
// blurred over an eighth of its size, over its mean brightness. id paints grate and fan shadows into some
// lights' images (lights/newalphagrate3), which 16-unit texels blur; a smooth spot or square scores near 0.
static float ImageDetail(const LightImage & image)
{
    if (image.width <= 0 || image.height <= 0 || image.rgb.size() < static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 3U)
    {
        return 0.0f;
    }

    const int width = image.width;
    const int height = image.height;
    std::vector<float> brightness(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));

    for (std::size_t index = 0; index < brightness.size(); ++index)
    {
        brightness[index] = std::max(image.rgb[index * 3], std::max(image.rgb[index * 3 + 1], image.rgb[index * 3 + 2]));
    }

    // A summed-area table, for box sums of any size.
    std::vector<double> sums(static_cast<std::size_t>(width + 1) * static_cast<std::size_t>(height + 1), 0.0);
    const auto at = [width](int x, int y)
    {
        return static_cast<std::size_t>(y) * static_cast<std::size_t>(width + 1) + static_cast<std::size_t>(x);
    };

    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            sums[at(x + 1, y + 1)] = static_cast<double>(brightness[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)]) +
                                     sums[at(x, y + 1)] + sums[at(x + 1, y)] - sums[at(x, y)];
        }
    }

    const int radiusX = std::max(1, width / 16);
    const int radiusY = std::max(1, height / 16);
    double difference = 0.0;
    double total = 0.0;

    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const int x0 = std::max(0, x - radiusX);
            const int x1 = std::min(width, x + radiusX + 1);
            const int y0 = std::max(0, y - radiusY);
            const int y1 = std::min(height, y + radiusY + 1);
            const double blurred = (sums[at(x1, y1)] - sums[at(x0, y1)] - sums[at(x1, y0)] + sums[at(x0, y0)]) / static_cast<double>((x1 - x0) * (y1 - y0));
            const double value = static_cast<double>(brightness[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)]);
            difference += std::fabs(value - blurred);
            total += value;
        }
    }

    return total > 0.0 ? static_cast<float>(difference / total) : 0.0f;
}

static void CollapseFlat(Chart & chart, const LightmapPolicy & policy)
{
    if (chart.texels.empty())
    {
        return;
    }

    const auto [low, high] = std::minmax_element(chart.texels.begin(), chart.texels.end());

    if (!chart.point && static_cast<int>(*high) - static_cast<int>(*low) > policy.flatSteps)
    {
        return;
    }

    const std::uint8_t value = static_cast<std::uint8_t>((static_cast<int>(*high) + static_cast<int>(*low) + 1) / 2);
    chart.point = true;
    chart.width = 1 + 2 * policy.border;
    chart.height = chart.width;
    chart.texels.assign(static_cast<std::size_t>(chart.width) * static_cast<std::size_t>(chart.height), value);
}

// ------------------------------------------------------------------------------------------------
// Packing: a skyline per page, bottom-left placement.
// ------------------------------------------------------------------------------------------------

class Skyline final
{
public:
    explicit Skyline(int size)
        : m_size(size)
    {
        m_segments.push_back({ 0, 0, size });
    }

    bool Place(int width, int height, int & outX, int & outY)
    {
        int bestY = std::numeric_limits<int>::max();
        int bestX = 0;
        std::size_t bestIndex = m_segments.size();

        for (std::size_t index = 0; index < m_segments.size(); ++index)
        {
            const int x = m_segments[index].x;

            if (x + width > m_size)
            {
                break;
            }

            int y = 0;
            int covered = 0;

            for (std::size_t next = index; next < m_segments.size() && covered < width; ++next)
            {
                y = std::max(y, m_segments[next].y);
                covered += m_segments[next].width;
            }

            if (y + height <= m_size && y < bestY)
            {
                bestY = y;
                bestX = x;
                bestIndex = index;
            }
        }

        if (bestIndex == m_segments.size())
        {
            return false;
        }

        // Replace the covered span with the new top.
        std::vector<Segment> segments(m_segments.begin(), m_segments.begin() + static_cast<std::ptrdiff_t>(bestIndex));
        segments.push_back({ bestX, bestY + height, width });

        for (std::size_t index = bestIndex; index < m_segments.size(); ++index)
        {
            const Segment & segment = m_segments[index];
            const int end = segment.x + segment.width;

            if (end <= bestX + width)
            {
                continue;
            }

            const int start = std::max(segment.x, bestX + width);
            segments.push_back({ start, segment.y, end - start });
        }

        // Merge equal heights.
        m_segments.clear();

        for (const Segment & segment : segments)
        {
            if (!m_segments.empty() && m_segments.back().y == segment.y)
            {
                m_segments.back().width += segment.width;
            }
            else
            {
                m_segments.push_back(segment);
            }
        }

        outX = bestX;
        outY = bestY;
        return true;
    }

private:
    struct Segment
    {
        int x = 0;
        int y = 0;
        int width = 0;
    };

    int m_size = 0;
    std::vector<Segment> m_segments;
};

} // namespace

// ------------------------------------------------------------------------------------------------
// Ambient probes
// ------------------------------------------------------------------------------------------------

// A floor: a triangle facing up within about 45 degrees.
static constexpr float kFloorNormal = 0.7f;

// A light as a probe stores it: 128 = 1.0, clipped to a byte.
static std::array<std::uint8_t, 3> ProbeColor(const Vec3 & light)
{
    std::array<std::uint8_t, 3> color = {};

    for (std::size_t channel = 0; channel < 3; ++channel)
    {
        color[channel] = static_cast<std::uint8_t>(std::clamp(std::lround(light[channel] * 128.0f), 0L, 255L));
    }

    return color;
}

// The floor cells of an area model: per column a floor triangle's plane covers (its column centres
// inside the triangle's footprint, and the columns its corners fall in), the cells above it up to
// 'height'. Keys are ProbeCellKey's; cells past the key's range are left out.
static std::set<std::uint32_t> FloorCells(const ProcModel & model, const LightmapScene & scene, const std::array<float, 3> & origin, float spacing,
                                          float height)
{
    std::set<std::uint32_t> cells;

    const auto AddColumn = [&](long x, long y, const Vec3 & a, const Vec3 & normal)
    {
        if (x < 0 || y < 0 || x >= static_cast<long>(kD3wdProbeCellXY) || y >= static_cast<long>(kD3wdProbeCellXY))
        {
            return;
        }

        // The plane's height at the column.
        const float px = origin[0] + static_cast<float>(x) * spacing;
        const float py = origin[1] + static_cast<float>(y) * spacing;
        const float floor = a[2] - (normal[0] * (px - a[0]) + normal[1] * (py - a[1])) / normal[2];
        const long first = static_cast<long>(std::floor((floor - origin[2]) / spacing)) + 1;
        const long last = static_cast<long>(std::floor((floor + height - origin[2]) / spacing));

        for (long z = std::max(first, 0L); z <= last && z < static_cast<long>(kD3wdProbeCellZ); ++z)
        {
            cells.insert(ProbeCellKey({ static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y), static_cast<std::uint16_t>(z) }));
        }
    };

    for (const ProcSurface & surface : model.surfaces)
    {
        const auto found = scene.materials.find(surface.material);

        // Drawn entities' surfaces move with the game.
        if (surface.entity != 0 || found == scene.materials.end() || (!found->second.lit && !found->second.castsShadow))
        {
            continue;
        }

        for (std::size_t index = 0; index + 2 < surface.indices.size(); index += 3)
        {
            const Vec3 & a = surface.vertices[surface.indices[index]].position;
            const Vec3 & b = surface.vertices[surface.indices[index + 1]].position;
            const Vec3 & c = surface.vertices[surface.indices[index + 2]].position;
            float area = 0.0f;
            const Vec3 normal = FaceNormal(surface, { surface.indices[index], surface.indices[index + 1], surface.indices[index + 2] }, area);

            if (normal[2] < kFloorNormal || area <= 0.0f)
            {
                continue;
            }

            const Vec3 * corners[3] = { &a, &b, &c };
            float low[2] = { a[0], a[1] };
            float high[2] = { a[0], a[1] };

            for (const Vec3 * corner : corners)
            {
                for (std::size_t axis = 0; axis < 2; ++axis)
                {
                    low[axis] = std::min(low[axis], (*corner)[axis]);
                    high[axis] = std::max(high[axis], (*corner)[axis]);
                }

                AddColumn(std::lround(((*corner)[0] - origin[0]) / spacing), std::lround(((*corner)[1] - origin[1]) / spacing), a, normal);
            }

            // Column centres inside the footprint, whichever way the corners wind seen from above.
            const long x0 = static_cast<long>(std::ceil((low[0] - origin[0]) / spacing));
            const long x1 = static_cast<long>(std::floor((high[0] - origin[0]) / spacing));
            const long y0 = static_cast<long>(std::ceil((low[1] - origin[1]) / spacing));
            const long y1 = static_cast<long>(std::floor((high[1] - origin[1]) / spacing));

            for (long y = y0; y <= y1; ++y)
            {
                for (long x = x0; x <= x1; ++x)
                {
                    const float px = origin[0] + static_cast<float>(x) * spacing;
                    const float py = origin[1] + static_cast<float>(y) * spacing;
                    bool front = true;
                    bool back = true;

                    for (std::size_t edge = 0; edge < 3; ++edge)
                    {
                        const Vec3 & from = *corners[edge];
                        const Vec3 & to = *corners[(edge + 1) % 3];
                        const float side = (to[0] - from[0]) * (py - from[1]) - (to[1] - from[1]) * (px - from[0]);
                        front = front && side >= 0.0f;
                        back = back && side <= 0.0f;
                    }

                    if (front || back)
                    {
                        AddColumn(x, y, a, normal);
                    }
                }
            }
        }
    }

    return cells;
}

// One probe grid per area: its floor cells inside the area, each lit by the lights that reach the
// area, in cell order; an area left without probes keeps the light at its centre as its fallback.
static void BakeProbes(const ProcFile & proc, const LightmapScene & scene, const LightmapPolicy & policy, const std::vector<const ProcModel *> & models,
                       const std::vector<AreaBounds> & areaBounds, const std::vector<std::vector<std::size_t> > & areaLights, Baker & baker,
                       std::vector<WorldProbeGrid> & grids, LightmapStats & stats)
{
    grids.assign(models.size(), WorldProbeGrid{});
    std::map<int, Vec3> layers;

    for (std::size_t area = 0; area < models.size(); ++area)
    {
        WorldProbeGrid & grid = grids[area];
        const AreaBounds & bounds = areaBounds[area];
        const float spacing = policy.probeSpacing;
        grid.spacing = spacing;

        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            grid.origin[axis] = bounds.empty ? 0.0f : std::floor(bounds.min[axis] / spacing) * spacing;
        }

        const std::set<std::uint32_t> cells = FloorCells(*models[area], scene, grid.origin, spacing, policy.probeHeight);

        for (const std::uint32_t key : cells)
        {
            WorldProbe probe;
            probe.cell = { static_cast<std::uint16_t>(key & 0x7FFU), static_cast<std::uint16_t>((key >> 11) & 0x7FFU), static_cast<std::uint16_t>(key >> 22) };
            const Vec3 point = { grid.origin[0] + static_cast<float>(probe.cell[0]) * spacing, grid.origin[1] + static_cast<float>(probe.cell[1]) * spacing,
                                 grid.origin[2] + static_cast<float>(probe.cell[2]) * spacing };

            if (PointInArea(proc, point) != static_cast<int>(area))
            {
                ++stats.probeCellsOutside;
                continue;
            }

            // Under the open sky only the outdoor stride's columns (every level of the floor's band).
            if (!baker.Covered(point, policy.probeCeiling))
            {
                const int stride = std::max(policy.probeOutdoorStride, 1);

                if (probe.cell[0] % stride != 0 || probe.cell[1] % stride != 0)
                {
                    ++stats.probeOutdoorSkipped;
                    continue;
                }

                ++stats.probeOutdoor;
            }

            Vec3 base = {};
            Vec3 lean = {};
            float weight = 0.0f;
            baker.ProbeLight(point, areaLights[area], base, layers, lean, weight);
            probe.color = ProbeColor(base);

            // The dominant direction toward the static lights, and how much they agree on it: the length of
            // their brightness-weighted mean direction (1 for one light, 0 for lights all round).
            if (weight > 1e-5f)
            {
                const Vec3 mean = Scale(lean, 1.0f / weight);
                const Vec3 direction = Normalize(mean, { 0.0f, 0.0f, 1.0f });

                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    probe.direction[axis] = static_cast<std::int8_t>(std::lround(std::clamp(direction[axis], -1.0f, 1.0f) * 127.0f));
                }

                probe.strength = static_cast<std::uint8_t>(std::lround(std::clamp(Length(mean), 0.0f, 1.0f) * 255.0f));
            }

            for (const auto & [layer, light] : layers)
            {
                const std::array<std::uint8_t, 3> color = ProbeColor(light);

                if (color[0] != 0 || color[1] != 0 || color[2] != 0)
                {
                    probe.layers.push_back({ static_cast<std::uint16_t>(layer), color });
                }
            }

            stats.probeShares += probe.layers.size();
            grid.probes.push_back(std::move(probe));
        }

        stats.probes += grid.probes.size();

        if (!grid.probes.empty())
        {
            // The mean of its probes (an entity only takes it in an area without probes).
            std::array<std::size_t, 3> sum = {};

            for (const WorldProbe & probe : grid.probes)
            {
                for (std::size_t channel = 0; channel < 3; ++channel)
                {
                    sum[channel] += probe.color[channel];
                }
            }

            for (std::size_t channel = 0; channel < 3; ++channel)
            {
                grid.fallback[channel] = static_cast<std::uint8_t>((sum[channel] + grid.probes.size() / 2U) / grid.probes.size());
            }
        }
        else
        {
            ++stats.probeEmptyAreas;
            Vec3 base = {};

            if (!bounds.empty)
            {
                const Vec3 centre = { (bounds.min[0] + bounds.max[0]) * 0.5f, (bounds.min[1] + bounds.max[1]) * 0.5f, (bounds.min[2] + bounds.max[2]) * 0.5f };
                Vec3 lean = {};
                float weight = 0.0f;
                baker.ProbeLight(centre, areaLights[area], base, layers, lean, weight);
            }

            grid.fallback = ProbeColor(base);
        }
    }
}

bool BuildShadowMask(int width, int height, const std::vector<std::uint8_t> & alpha, float reference, ShadowMask & mask)
{
    mask = {};

    if (width <= 0 || height <= 0 || alpha.size() != static_cast<std::size_t>(width) * static_cast<std::size_t>(height))
    {
        return false;
    }

    // id draws a fragment whose alpha is at least the reference; the rest let the light through.
    ShadowMask::Level level;
    level.width = width;
    level.height = height;
    level.transmit.resize(alpha.size());

    for (std::size_t index = 0; index < alpha.size(); ++index)
    {
        level.transmit[index] = static_cast<float>(alpha[index]) / 255.0f >= reference ? 0 : 255;
    }

    mask.levels.push_back(std::move(level));

    while (mask.levels.back().width > 1 || mask.levels.back().height > 1)
    {
        const ShadowMask::Level & above = mask.levels.back();
        ShadowMask::Level below;
        below.width = std::max(1, above.width / 2);
        below.height = std::max(1, above.height / 2);
        below.transmit.resize(static_cast<std::size_t>(below.width) * static_cast<std::size_t>(below.height));

        for (int y = 0; y < below.height; ++y)
        {
            for (int x = 0; x < below.width; ++x)
            {
                // A 2x2 box (an odd edge's last texel taken twice).
                unsigned sum = 0;

                for (int dy = 0; dy < 2; ++dy)
                {
                    for (int dx = 0; dx < 2; ++dx)
                    {
                        const int column = std::min(x * 2 + dx, above.width - 1);
                        const int row = std::min(y * 2 + dy, above.height - 1);
                        sum += above.transmit[static_cast<std::size_t>(row) * static_cast<std::size_t>(above.width) + static_cast<std::size_t>(column)];
                    }
                }

                below.transmit[static_cast<std::size_t>(y) * static_cast<std::size_t>(below.width) + static_cast<std::size_t>(x)] =
                    static_cast<std::uint8_t>((sum + 2U) / 4U);
            }
        }

        mask.levels.push_back(std::move(below));
    }

    return true;
}

bool BakeLightmaps(const LightmapScene & scene, const LightmapPolicy & policy, WorldLighting & lighting, std::vector<LightmapPage> & pages,
                   LightmapStats & stats, std::string & error)
{
    lighting = {};
    pages.clear();
    stats = {};

    if (scene.proc == nullptr || policy.pageSize < 16 || policy.pageSize > 512 || policy.border < 0 || !(policy.luxelSize > 0.0f) ||
        !(policy.patternLuxel >= 0.0f) ||
        !(policy.minExposure > 0.0f) || policy.minExposure > kMaxScale || !(policy.chromaEdge >= 0.0f) || !(policy.chromaError > 0.0f))
    {
        error = "bad lightmap policy";
        return false;
    }

    for (const LightSource & light : scene.lights)
    {
        if (light.layer < -1 || light.layer >= static_cast<int>(scene.layers.size()))
        {
            error = "light " + light.name + " names a layer the scene lacks";
            return false;
        }
    }

    const ProcFile & proc = *scene.proc;
    std::vector<const ProcModel *> models(static_cast<std::size_t>(proc.areaCount), nullptr);
    std::vector<AreaBounds> areaBounds(static_cast<std::size_t>(proc.areaCount));
    std::vector<Occluder> occluders = scene.occluders;

    for (const Occluder & occluder : scene.occluders)
    {
        if (occluder.mask >= static_cast<int>(scene.masks.size()) || (occluder.mask >= 0 && scene.masks[static_cast<std::size_t>(occluder.mask)].levels.empty()))
        {
            error = "an occluder names a shadow mask the scene lacks";
            return false;
        }
    }

    for (int area = 0; area < proc.areaCount; ++area)
    {
        const ProcModel * model = FindAreaModel(proc, area);

        if (model == nullptr)
        {
            error = "missing area model " + std::to_string(area);
            return false;
        }

        models[static_cast<std::size_t>(area)] = model;
        AreaBounds & bounds = areaBounds[static_cast<std::size_t>(area)];

        for (const ProcSurface & surface : model->surfaces)
        {
            const auto found = scene.materials.find(surface.material);
            const int mask = found != scene.materials.end() ? found->second.mask : -1;
            const bool casts = found != scene.materials.end() && (found->second.castsShadow || mask >= 0);

            if (mask >= static_cast<int>(scene.masks.size()) || (mask >= 0 && scene.masks[static_cast<std::size_t>(mask)].levels.empty()))
            {
                error = "material " + surface.material + " names a shadow mask the scene lacks";
                return false;
            }

            for (const ProcVertex & vertex : surface.vertices)
            {
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    bounds.min[axis] = bounds.empty ? vertex.position[axis] : std::min(bounds.min[axis], vertex.position[axis]);
                    bounds.max[axis] = bounds.empty ? vertex.position[axis] : std::max(bounds.max[axis], vertex.position[axis]);
                }

                bounds.empty = false;
            }

            for (std::size_t index = 0; casts && index + 2 < surface.indices.size(); index += 3)
            {
                Occluder occluder;
                occluder.mask = mask;

                for (std::size_t corner = 0; corner < 3; ++corner)
                {
                    const ProcVertex & vertex = surface.vertices[surface.indices[index + corner]];
                    occluder.corners[corner] = vertex.position;
                    occluder.uv[corner] = vertex.uv;
                }

                occluders.push_back(occluder);
            }
        }
    }

    const Bvh bvh(std::move(occluders), scene.masks);

    // Lights whose projected image has a pattern painted in: a chart they reach is a pattern candidate.
    std::vector<bool> patterned(scene.lights.size(), false);

    for (std::size_t light = 0; light < scene.lights.size(); ++light)
    {
        for (const LightImage * image : scene.lights[light].images)
        {
            patterned[light] = patterned[light] || (image != nullptr && ImageDetail(*image) >= kPatternedLight);
        }

        stats.patternedLights += patterned[light] ? 1U : 0U;
    }

    stats.occluders = bvh.Size();
    stats.maskedOccluders = bvh.Masked();
    const std::vector<std::vector<std::size_t> > areaLights = AreaLights(proc, scene.lights, areaBounds);
    Baker baker(scene, policy, bvh, stats);

    // Chroma subdivision works on copies of the area models, whose triangles the lit surfaces then
    // carry; the drawn entities' surfaces stay whole (the game moves them).
    std::vector<ProcModel> subdivided;

    if (policy.chromaEdge > 0.0f)
    {
        subdivided.reserve(models.size());
        ChromaSubdivider subdivider(policy, baker, stats);

        for (std::size_t area = 0; area < models.size(); ++area)
        {
            subdivided.push_back(*models[area]);

            for (ProcSurface & surface : subdivided.back().surfaces)
            {
                if (surface.entity != 0)
                {
                    continue;
                }

                const auto found = scene.materials.find(surface.material);
                const bool lightmapped = found != scene.materials.end() && found->second.lit && !found->second.vertexLit && !surface.vertexLit;
                subdivider.AddSurface(surface, lightmapped ? OfLayer(SurfaceLights(surface, areaLights[area], scene.lights), scene.lights, -1)
                                                           : std::vector<std::size_t>{},
                                      lightmapped);
            }
        }

        if (!subdivider.Run(error))
        {
            return false;
        }

        for (std::size_t area = 0; area < models.size(); ++area)
        {
            models[area] = &subdivided[area];
        }
    }

    std::vector<Chart> charts;
    std::map<std::pair<std::size_t, std::size_t>, std::vector<Vec3> > vertexLit;
    // A layer's charts: copies of the base charts its lights reach, baked with them alone, and per
    // vertex-lit surface each layer's vertex colours.
    struct LayerChart
    {
        int layer = 0;
        std::size_t base = 0;
        Chart chart;
    };

    std::vector<LayerChart> layerCharts;
    std::map<std::pair<std::size_t, std::size_t>, std::map<int, std::vector<Vec3> > > vertexLitLayers;
    stats.layers.resize(scene.layers.size());
    lighting.areas.resize(static_cast<std::size_t>(proc.areaCount));

    for (const LightmapLayer & layer : scene.layers)
    {
        WorldLightLayer record;
        record.lightClass = static_cast<std::uint32_t>(layer.lightClass);
        record.lights = layer.lights;

        for (const Vec3 & color : layer.colors)
        {
            record.colors.push_back({ color[0], color[1], color[2] });
        }

        lighting.layers.push_back(std::move(record));
    }

    for (std::size_t area = 0; area < models.size(); ++area)
    {
        const ProcModel & model = *models[area];

        for (std::size_t surfaceIndex = 0; surfaceIndex < model.surfaces.size(); ++surfaceIndex)
        {
            const ProcSurface & surface = model.surfaces[surfaceIndex];
            const auto found = scene.materials.find(surface.material);

            if (found == scene.materials.end() || !found->second.lit || surface.indices.empty())
            {
                continue;
            }

            ++stats.litSurfaces;
            const std::vector<std::size_t> reaching = SurfaceLights(surface, areaLights[area], scene.lights);
            const std::vector<std::size_t> lights = OfLayer(reaching, scene.lights, -1);
            std::map<int, std::vector<std::size_t> > layerLights;

            // A drawn entity's surfaces move with the game, so no layer lights them where they rest.
            for (const std::size_t light : reaching)
            {
                if (scene.lights[light].layer >= 0 && surface.entity == 0)
                {
                    layerLights[scene.lights[light].layer].push_back(light);
                }
            }

            stats.surfaceLights += lights.size();
            stats.maxSurfaceLights = std::max(stats.maxSurfaceLights, lights.size());

            if (found->second.vertexLit || surface.vertexLit)
            {
                std::vector<Vec3> & colors = vertexLit[{ area, surfaceIndex }];

                for (const ProcVertex & vertex : surface.vertices)
                {
                    colors.push_back(baker.VertexLight(vertex.position, Normalize(vertex.normal, Vec3{ 0.0f, 0.0f, 1.0f }), lights));
                }

                for (const auto & [layer, sources] : layerLights)
                {
                    std::vector<Vec3> layerColors;
                    bool touched = false;

                    for (const ProcVertex & vertex : surface.vertices)
                    {
                        layerColors.push_back(baker.VertexLight(vertex.position, Normalize(vertex.normal, Vec3{ 0.0f, 0.0f, 1.0f }), sources));
                        touched = touched || MaxChannel(layerColors.back()) >= 2.0f / 128.0f;
                    }

                    if (touched)
                    {
                        vertexLitLayers[{ area, surfaceIndex }][layer] = std::move(layerColors);
                    }
                }

                ++stats.vertexLitSurfaces;
                continue;
            }

            for (Chart & chart : BuildCharts(surface, area, surfaceIndex, policy))
            {
                const auto fit = [&surface, &policy, &stats](Chart & placed)
                {
                    ChartRect(surface, placed, policy);

                    // Too large for a page: coarser texels until it fits.
                    while (placed.width > policy.pageSize || placed.height > policy.pageSize)
                    {
                        const float factor =
                            static_cast<float>(std::max(placed.width, placed.height)) / static_cast<float>(policy.pageSize - 2 - 2 * policy.border);
                        placed.luxel *= std::max(factor, 1.01f);
                        ChartRect(surface, placed, policy);
                        ++stats.scaledCharts;
                    }

                    if (placed.point)
                    {
                        placed.width = 1 + 2 * policy.border;
                        placed.height = placed.width;
                    }
                };

                fit(chart);

                // Each layer bakes the chart's texels as they stand, before the static light flattens them.
                Chart geometry = chart;
                const std::size_t maskedBefore = bvh.MaskedHits();
                const std::size_t litTexelsBefore = stats.litTexels;
                const std::size_t offColorBefore = stats.offColorTexels;
                baker.Bake(surface, lights, chart);

                // A pattern may fall on it (a grate's mask filtered its rays, or a patterned light reaches it):
                // again at the pattern luxel, so the texels resolve the bars.
                const bool candidate = bvh.MaskedHits() > maskedBefore ||
                                       std::any_of(lights.begin(), lights.end(), [&patterned](std::size_t light) { return patterned[light]; });

                if (policy.patternLuxel > 0.0f && policy.patternLuxel < chart.luxel && !chart.point && candidate)
                {
                    Chart fine = geometry;
                    fine.luxel = policy.patternLuxel;
                    fit(fine);

                    if (!fine.point && fine.luxel < chart.luxel)
                    {
                        const Chart fineGeometry = fine;
                        const std::size_t litTexelsCoarse = stats.litTexels;
                        const std::size_t offColorCoarse = stats.offColorTexels;
                        const float peak = stats.maxIntensity;
                        baker.Bake(surface, lights, fine);

                        const std::size_t detail = PatternDetail(chart, fine);
                        const std::size_t fineCount = static_cast<std::size_t>(fine.width) * static_cast<std::size_t>(fine.height);

                        if (detail >= kPatternDetailTexels && static_cast<float>(detail) >= kPatternDetailShare * static_cast<float>(fineCount))
                        {
                            // The finer bake's texels replace the coarse one's in the counts.
                            const std::size_t coarse = static_cast<std::size_t>(chart.width) * static_cast<std::size_t>(chart.height);
                            const std::size_t fineTexels = static_cast<std::size_t>(fine.width) * static_cast<std::size_t>(fine.height);
                            stats.litTexels = litTexelsBefore + (stats.litTexels - litTexelsCoarse);
                            stats.offColorTexels = offColorBefore + (stats.offColorTexels - offColorCoarse);
                            geometry = fineGeometry;
                            chart = std::move(fine);
                            ++stats.patternCharts;
                            stats.patternTexels += fineTexels - std::min(coarse, fineTexels);
                        }
                        else
                        {
                            stats.litTexels = litTexelsCoarse;
                            stats.offColorTexels = offColorCoarse;
                            stats.maxIntensity = peak;
                        }
                    }
                }

                CollapseFlat(chart, policy);
                charts.push_back(std::move(chart));

                for (const auto & [layer, sources] : layerLights)
                {
                    LayerChart copy;
                    copy.layer = layer;
                    copy.base = charts.size() - 1;
                    copy.chart = geometry;
                    baker.Bake(surface, sources, copy.chart);

                    if (LayerTouches(copy.chart))
                    {
                        CollapseFlat(copy.chart, policy);
                        layerCharts.push_back(std::move(copy));
                    }
                }
            }
        }
    }

    // Pack area by area, tallest first, into the last open page or a new one.
    std::vector<std::size_t> order(charts.size());
    std::iota(order.begin(), order.end(), std::size_t(0));
    std::stable_sort(order.begin(), order.end(), [&charts](std::size_t a, std::size_t b)
                     {
                         return charts[a].area != charts[b].area ? charts[a].area < charts[b].area : charts[a].height > charts[b].height;
                     });
    std::vector<Skyline> skylines;

    for (const std::size_t index : order)
    {
        Chart & chart = charts[index];
        bool placed = false;

        for (std::size_t back = 0; back < 2 && back < skylines.size() && !placed; ++back)
        {
            const std::size_t page = skylines.size() - 1 - back;

            if (skylines[page].Place(chart.width, chart.height, chart.pageX, chart.pageY))
            {
                chart.page = static_cast<int>(page);
                placed = true;
            }
        }

        if (!placed)
        {
            if (skylines.size() >= kD3wdMaxLightmapPages)
            {
                error = "the lightmaps need more than " + std::to_string(kD3wdMaxLightmapPages) + " pages";
                return false;
            }

            skylines.emplace_back(policy.pageSize);
            pages.push_back({ policy.pageSize, std::vector<std::uint8_t>(static_cast<std::size_t>(policy.pageSize) * static_cast<std::size_t>(policy.pageSize), 0) });

            if (!skylines.back().Place(chart.width, chart.height, chart.pageX, chart.pageY))
            {
                error = "a chart does not fit a lightmap page";
                return false;
            }

            chart.page = static_cast<int>(skylines.size()) - 1;
        }

        LightmapPage & page = pages[static_cast<std::size_t>(chart.page)];

        for (int y = 0; y < chart.height; ++y)
        {
            for (int x = 0; x < chart.width; ++x)
            {
                page.texels[static_cast<std::size_t>(chart.pageY + y) * static_cast<std::size_t>(page.size) + static_cast<std::size_t>(chart.pageX + x)] =
                    chart.texels[static_cast<std::size_t>(y) * static_cast<std::size_t>(chart.width) + static_cast<std::size_t>(x)];
            }
        }

        ++stats.charts;
        stats.pointCharts += chart.point ? 1U : 0U;
        stats.texels += static_cast<std::size_t>(chart.width) * static_cast<std::size_t>(chart.height);
    }

    stats.pages = pages.size();

    // The layers' charts on pages after the static light's, layer by layer, so a layer's charts
    // share as few pages as they can.
    const std::size_t basePages = pages.size();
    std::vector<std::size_t> layerOrder(layerCharts.size());
    std::iota(layerOrder.begin(), layerOrder.end(), std::size_t(0));
    std::stable_sort(layerOrder.begin(), layerOrder.end(), [&layerCharts](std::size_t a, std::size_t b)
                     {
                         const Chart & left = layerCharts[a].chart;
                         const Chart & right = layerCharts[b].chart;

                         if (layerCharts[a].layer != layerCharts[b].layer)
                         {
                             return layerCharts[a].layer < layerCharts[b].layer;
                         }

                         return left.area != right.area ? left.area < right.area : left.height > right.height;
                     });
    std::vector<Skyline> layerSkylines;

    for (const std::size_t index : layerOrder)
    {
        Chart & chart = layerCharts[index].chart;
        bool placed = false;

        for (std::size_t back = 0; back < 2 && back < layerSkylines.size() && !placed; ++back)
        {
            const std::size_t page = layerSkylines.size() - 1 - back;

            if (layerSkylines[page].Place(chart.width, chart.height, chart.pageX, chart.pageY))
            {
                chart.page = static_cast<int>(basePages + page);
                placed = true;
            }
        }

        if (!placed)
        {
            if (pages.size() >= kD3wdMaxLightmapPages)
            {
                error = "the lightmaps and their layers need more than " + std::to_string(kD3wdMaxLightmapPages) + " pages";
                return false;
            }

            layerSkylines.emplace_back(policy.pageSize);
            pages.push_back({ policy.pageSize, std::vector<std::uint8_t>(static_cast<std::size_t>(policy.pageSize) * static_cast<std::size_t>(policy.pageSize), 0) });

            if (!layerSkylines.back().Place(chart.width, chart.height, chart.pageX, chart.pageY))
            {
                error = "a layer chart does not fit a lightmap page";
                return false;
            }

            chart.page = static_cast<int>(pages.size()) - 1;
        }

        LightmapPage & page = pages[static_cast<std::size_t>(chart.page)];

        for (int y = 0; y < chart.height; ++y)
        {
            for (int x = 0; x < chart.width; ++x)
            {
                page.texels[static_cast<std::size_t>(chart.pageY + y) * static_cast<std::size_t>(page.size) + static_cast<std::size_t>(chart.pageX + x)] =
                    chart.texels[static_cast<std::size_t>(y) * static_cast<std::size_t>(chart.width) + static_cast<std::size_t>(x)];
            }
        }

        const std::size_t texels = static_cast<std::size_t>(chart.width) * static_cast<std::size_t>(chart.height);
        ++stats.layerCharts;
        stats.layerTexels += texels;
        ++stats.layers[static_cast<std::size_t>(layerCharts[index].layer)].charts;
        stats.layers[static_cast<std::size_t>(layerCharts[index].layer)].texels += texels;
    }

    stats.layerPages = pages.size() - basePages;
    lighting.pages = static_cast<std::uint32_t>(pages.size());

    // Each base chart's layer copies, by layer.
    std::map<std::size_t, std::map<int, std::size_t> > layersOfChart;

    for (std::size_t index = 0; index < layerCharts.size(); ++index)
    {
        layersOfChart[layerCharts[index].base][layerCharts[index].layer] = index;
    }

    // A vertex's place on a chart's page, as the GS samples it (4.12 of the page).
    const auto ChartUv = [&policy](const Chart & chart, const Vec3 & position)
    {
        const float scale = 1.0f / static_cast<float>(policy.pageSize);
        float x = static_cast<float>(policy.border) + 0.5f;
        float y = x;

        if (!chart.point)
        {
            const std::array<float, 2> at = Project(chart, position);
            x = at[0] - static_cast<float>(chart.x0);
            y = at[1] - static_cast<float>(chart.y0);
        }

        return std::array<float, 2>{ (static_cast<float>(chart.pageX) + x) * scale, (static_cast<float>(chart.pageY) + y) * scale };
    };

    // The lit surfaces: a vertex per (source vertex, chart), every triangle on its chart's page.
    std::map<std::pair<std::size_t, std::size_t>, std::vector<std::size_t> > chartsOf;

    for (std::size_t index = 0; index < charts.size(); ++index)
    {
        chartsOf[{ charts[index].area, charts[index].surface }].push_back(index);
    }

    for (std::size_t area = 0; area < models.size(); ++area)
    {
        const ProcModel & model = *models[area];
        std::vector<WorldLitSurface> & surfaces = lighting.areas[area];
        surfaces.resize(model.surfaces.size());

        for (std::size_t surfaceIndex = 0; surfaceIndex < model.surfaces.size(); ++surfaceIndex)
        {
            const ProcSurface & surface = model.surfaces[surfaceIndex];
            WorldLitSurface & output = surfaces[surfaceIndex];
            const auto found = chartsOf.find({ area, surfaceIndex });

            if (found == chartsOf.end())
            {
                // Unlit (full vertex colour) or lit per vertex: the source's vertices, no page.
                const auto perVertex = vertexLit.find({ area, surfaceIndex });

                for (std::size_t index = 0; index < surface.vertices.size(); ++index)
                {
                    const ProcVertex & vertex = surface.vertices[index];
                    WorldLitVertex copy;
                    copy.position = vertex.position;
                    copy.uv = vertex.uv;
                    copy.normal = vertex.normal;

                    if (perVertex != vertexLit.end())
                    {
                        copy.color = perVertex->second[index];
                    }

                    output.vertices.push_back(copy);
                }

                output.indices = surface.indices;
                output.pages.assign(surface.indices.size() / 3, kBatchNoLightmap);
                const auto layered = vertexLitLayers.find({ area, surfaceIndex });

                if (layered != vertexLitLayers.end())
                {
                    for (const auto & [layer, colors] : layered->second)
                    {
                        WorldLitLayer lit;
                        lit.layer = static_cast<std::uint16_t>(layer);
                        lit.lightmapUv.assign(output.vertices.size(), {});

                        for (const Vec3 & color : colors)
                        {
                            lit.color.push_back({ color[0], color[1], color[2] });
                        }

                        for (std::size_t triangle = 0; triangle * 3 + 2 < output.indices.size(); ++triangle)
                        {
                            bool touched = false;

                            for (std::size_t corner = 0; corner < 3; ++corner)
                            {
                                touched = touched || MaxChannel(colors[output.indices[triangle * 3 + corner]]) >= 2.0f / 128.0f;
                            }

                            lit.pages.push_back(touched ? kBatchNoLightmap : kLayerUntouched);
                            stats.layers[static_cast<std::size_t>(layer)].triangles += touched ? 1U : 0U;
                        }

                        ++stats.layers[static_cast<std::size_t>(layer)].surfaces;
                        output.layers.push_back(std::move(lit));
                    }
                }

                continue;
            }

            std::map<std::pair<std::uint32_t, std::size_t>, std::uint32_t> remap;
            // Each output vertex's source vertex and chart, and each triangle's chart (kNoChart for
            // the degenerate ones no chart took), for the layers.
            std::vector<std::pair<std::uint32_t, std::size_t> > vertexCharts;
            std::vector<std::size_t> triangleCharts;

            for (const std::size_t chartIndex : found->second)
            {
                const Chart & chart = charts[chartIndex];
                const float scale = 1.0f / static_cast<float>(policy.pageSize);

                for (const std::size_t triangle : chart.triangles)
                {
                    for (std::size_t corner = 0; corner < 3; ++corner)
                    {
                        const std::uint32_t source = surface.indices[triangle * 3 + corner];
                        const auto [entry, inserted] = remap.emplace(std::make_pair(source, chartIndex), static_cast<std::uint32_t>(output.vertices.size()));

                        if (inserted)
                        {
                            const ProcVertex & vertex = surface.vertices[source];
                            WorldLitVertex lit;
                            lit.position = vertex.position;
                            lit.uv = vertex.uv;
                            lit.normal = vertex.normal;
                            float x = static_cast<float>(policy.border) + 0.5f;
                            float y = x;

                            if (!chart.point)
                            {
                                const std::array<float, 2> at = Project(chart, vertex.position);
                                x = at[0] - static_cast<float>(chart.x0);
                                y = at[1] - static_cast<float>(chart.y0);
                            }

                            lit.lightmapUv = { (static_cast<float>(chart.pageX) + x) * scale, (static_cast<float>(chart.pageY) + y) * scale };
                            const Vec3 chroma = chart.chroma.at(source);

                            for (std::size_t channel = 0; channel < 3; ++channel)
                            {
                                const float value = chroma[channel] * chart.exposure;
                                stats.clippedTexels += value > kMaxScale ? 1U : 0U;
                                lit.color[channel] = std::min(value, kMaxScale);
                            }

                            output.vertices.push_back(lit);
                            vertexCharts.emplace_back(source, chartIndex);
                        }

                        output.indices.push_back(entry->second);
                    }

                    output.pages.push_back(static_cast<std::uint16_t>(chart.page));
                    triangleCharts.push_back(chartIndex);
                }
            }

            // Degenerate triangles no chart took keep their place, unlit.
            std::set<std::size_t> charted;

            for (const std::size_t chartIndex : found->second)
            {
                charted.insert(charts[chartIndex].triangles.begin(), charts[chartIndex].triangles.end());
            }

            for (std::size_t triangle = 0; triangle * 3 + 2 < surface.indices.size(); ++triangle)
            {
                if (charted.count(triangle) != 0)
                {
                    continue;
                }

                for (std::size_t corner = 0; corner < 3; ++corner)
                {
                    const ProcVertex & vertex = surface.vertices[surface.indices[triangle * 3 + corner]];
                    WorldLitVertex copy;
                    copy.position = vertex.position;
                    copy.uv = vertex.uv;
                    copy.normal = vertex.normal;
                    output.indices.push_back(static_cast<std::uint32_t>(output.vertices.size()));
                    output.vertices.push_back(copy);
                    vertexCharts.emplace_back(0U, kNoChart);
                }

                output.pages.push_back(output.pages.empty() ? kBatchNoLightmap : output.pages.back());
                triangleCharts.push_back(kNoChart);
            }

            // The layers this surface's charts have copies for.
            std::set<int> surfaceLayers;

            for (const std::size_t chartIndex : found->second)
            {
                const auto copies = layersOfChart.find(chartIndex);

                if (copies != layersOfChart.end())
                {
                    for (const auto & entry : copies->second)
                    {
                        surfaceLayers.insert(entry.first);
                    }
                }
            }

            for (const int layer : surfaceLayers)
            {
                WorldLitLayer lit;
                lit.layer = static_cast<std::uint16_t>(layer);
                lit.lightmapUv.assign(output.vertices.size(), {});
                lit.color.assign(output.vertices.size(), {});

                const auto CopyOf = [&layersOfChart, &layerCharts, layer](std::size_t chartIndex) -> const Chart *
                {
                    const auto copies = layersOfChart.find(chartIndex);

                    if (copies == layersOfChart.end())
                    {
                        return nullptr;
                    }

                    const auto copy = copies->second.find(layer);
                    return copy == copies->second.end() ? nullptr : &layerCharts[copy->second].chart;
                };

                for (std::size_t index = 0; index < output.vertices.size(); ++index)
                {
                    const auto [source, chartIndex] = vertexCharts[index];
                    const Chart * copy = chartIndex == kNoChart ? nullptr : CopyOf(chartIndex);

                    if (copy == nullptr)
                    {
                        continue;
                    }

                    lit.lightmapUv[index] = ChartUv(*copy, surface.vertices[source].position);
                    const Vec3 chroma = copy->chroma.at(source);

                    for (std::size_t channel = 0; channel < 3; ++channel)
                    {
                        lit.color[index][channel] = std::min(chroma[channel] * copy->exposure, kMaxScale);
                    }
                }

                for (const std::size_t chartIndex : triangleCharts)
                {
                    const Chart * copy = chartIndex == kNoChart ? nullptr : CopyOf(chartIndex);
                    lit.pages.push_back(copy != nullptr ? static_cast<std::uint16_t>(copy->page) : kLayerUntouched);
                    stats.layers[static_cast<std::size_t>(layer)].triangles += copy != nullptr ? 1U : 0U;
                }

                ++stats.layers[static_cast<std::size_t>(layer)].surfaces;
                output.layers.push_back(std::move(lit));
            }
        }
    }

    if (policy.probeSpacing > 0.0f)
    {
        BakeProbes(proc, scene, policy, models, areaBounds, areaLights, baker, lighting.probes, stats);
    }

    stats.maskedHits = bvh.MaskedHits();
    return true;
}

} // namespace assets
