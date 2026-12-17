// ================================================================================================
// File: bump.cpp
// Brief: Bake a bumped surface's relit palette (see bump.h; the design and its measurements are
// docs/plans/BUMP_MAPPING.md, sections 5 and 6).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/bump.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace assets
{
namespace
{

using Vec3 = std::array<double, 3>;
using Mat3 = std::array<std::array<double, 3>, 3>;

static constexpr std::size_t kMinFitTexels = 8;
static constexpr int kKmeansIterations = 30;
static constexpr int kMinMipExtent = 8;

double Dot(const Vec3 & a, const Vec3 & b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Vec3 Cross(const Vec3 & a, const Vec3 & b)
{
    return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
}

Vec3 Normalize(const Vec3 & v)
{
    const double length = std::sqrt(Dot(v, v));
    return length > 1e-12 ? Vec3{ v[0] / length, v[1] / length, v[2] / length } : Vec3{ 0.0, 0.0, 1.0 };
}

Vec3 Scale(const Vec3 & v, double s)
{
    return { v[0] * s, v[1] * s, v[2] * s };
}

Vec3 Add(const Vec3 & a, const Vec3 & b)
{
    return { a[0] + b[0], a[1] + b[1], a[2] + b[2] };
}

// M v, and M^T v.
Vec3 Apply(const Mat3 & m, const Vec3 & v)
{
    return { Dot(m[0], v), Dot(m[1], v), Dot(m[2], v) };
}

Vec3 ApplyTransposed(const Mat3 & m, const Vec3 & v)
{
    return { m[0][0] * v[0] + m[1][0] * v[1] + m[2][0] * v[2], m[0][1] * v[0] + m[1][1] * v[1] + m[2][1] * v[2],
             m[0][2] * v[0] + m[1][2] * v[1] + m[2][2] * v[2] };
}

double Degrees(const Vec3 & a, const Vec3 & b)
{
    return std::acos(std::clamp(Dot(a, b), -1.0, 1.0)) * (180.0 / std::numbers::pi);
}

Mat3 Identity()
{
    return { { { 1.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 }, { 0.0, 0.0, 1.0 } } };
}

double Determinant(const Mat3 & m)
{
    return Dot(m[0], Cross(m[1], m[2]));
}

// numpy's percentile (linear between the two nearest ranks); 0 for no values.
double Percentile(std::vector<double> values, double percent)
{
    if (values.empty())
    {
        return 0.0;
    }

    std::sort(values.begin(), values.end());
    const double rank = percent / 100.0 * static_cast<double>(values.size() - 1);
    const std::size_t low = static_cast<std::size_t>(std::floor(rank));
    const std::size_t high = std::min(low + 1, values.size() - 1);
    return values[low] + (values[high] - values[low]) * (rank - static_cast<double>(low));
}

double Mean(const std::vector<double> & values)
{
    double sum = 0.0;

    for (const double value : values)
    {
        sum += value;
    }

    return values.empty() ? 0.0 : sum / static_cast<double>(values.size());
}

// A symmetric matrix's eigenvectors (the columns of 'vectors') and eigenvalues, by cyclic Jacobi.
void SymmetricEigen(Mat3 a, Mat3 & vectors, Vec3 & values)
{
    vectors = Identity();

    for (int sweep = 0; sweep < 64; ++sweep)
    {
        const double off = a[0][1] * a[0][1] + a[0][2] * a[0][2] + a[1][2] * a[1][2];

        if (off < 1e-30)
        {
            break;
        }

        for (std::size_t p = 0; p < 2; ++p)
        {
            for (std::size_t q = p + 1; q < 3; ++q)
            {
                if (std::fabs(a[p][q]) < 1e-300)
                {
                    continue;
                }

                const double theta = (a[q][q] - a[p][p]) / (2.0 * a[p][q]);
                const double t = (theta >= 0.0 ? 1.0 : -1.0) / (std::fabs(theta) + std::sqrt(theta * theta + 1.0));
                const double c = 1.0 / std::sqrt(t * t + 1.0);
                const double s = t * c;

                for (std::size_t k = 0; k < 3; ++k)
                {
                    const double akp = a[k][p];
                    const double akq = a[k][q];
                    a[k][p] = c * akp - s * akq;
                    a[k][q] = s * akp + c * akq;
                }

                for (std::size_t k = 0; k < 3; ++k)
                {
                    const double apk = a[p][k];
                    const double aqk = a[q][k];
                    a[p][k] = c * apk - s * aqk;
                    a[q][k] = s * apk + c * aqk;
                }

                for (std::size_t k = 0; k < 3; ++k)
                {
                    const double vkp = vectors[k][p];
                    const double vkq = vectors[k][q];
                    vectors[k][p] = c * vkp - s * vkq;
                    vectors[k][q] = s * vkp + c * vkq;
                }
            }
        }
    }

    values = { a[0][0], a[1][1], a[2][2] };
}

// The orthogonal M (reflections allowed) taking the 'from' vectors closest onto 'to': with
// H = sum from to^T = U S V^T, M = V U^T (Kabsch without the determinant's correction).
Mat3 OrthogonalFit(const std::vector<Vec3> & from, const std::vector<Vec3> & to)
{
    Mat3 h = {};

    for (std::size_t index = 0; index < from.size(); ++index)
    {
        for (std::size_t row = 0; row < 3; ++row)
        {
            for (std::size_t column = 0; column < 3; ++column)
            {
                h[row][column] += from[index][row] * to[index][column];
            }
        }
    }

    // V and S from H^T H; U's columns H v / s, completed where H loses rank.
    Mat3 hth = {};

    for (std::size_t row = 0; row < 3; ++row)
    {
        for (std::size_t column = 0; column < 3; ++column)
        {
            for (std::size_t k = 0; k < 3; ++k)
            {
                hth[row][column] += h[k][row] * h[k][column];
            }
        }
    }

    Mat3 v;
    Vec3 eigen;
    SymmetricEigen(hth, v, eigen);
    std::array<std::size_t, 3> order = { 0, 1, 2 };
    std::sort(order.begin(), order.end(), [&eigen](std::size_t a, std::size_t b) { return eigen[a] > eigen[b]; });
    std::array<Vec3, 3> vColumns;
    std::array<Vec3, 3> uColumns;
    const double largest = std::sqrt(std::max(eigen[order[0]], 0.0));
    int rank = 0;

    for (std::size_t index = 0; index < 3; ++index)
    {
        const std::size_t column = order[index];
        vColumns[index] = { v[0][column], v[1][column], v[2][column] };
        const double sigma = std::sqrt(std::max(eigen[column], 0.0));

        if (sigma > largest * 1e-9 && sigma > 1e-12)
        {
            uColumns[index] = Normalize(Apply(h, vColumns[index]));
            ++rank;
        }
    }

    if (rank == 0)
    {
        return Identity();
    }

    if (rank == 1)
    {
        const Vec3 & u0 = uColumns[0];
        const Vec3 axis = std::fabs(u0[0]) < 0.9 ? Vec3{ 1.0, 0.0, 0.0 } : Vec3{ 0.0, 1.0, 0.0 };
        uColumns[1] = Normalize(Cross(u0, axis));
    }

    if (rank <= 2)
    {
        uColumns[2] = Normalize(Cross(uColumns[0], uColumns[1]));
    }

    Mat3 m = {};

    for (std::size_t row = 0; row < 3; ++row)
    {
        for (std::size_t column = 0; column < 3; ++column)
        {
            for (std::size_t k = 0; k < 3; ++k)
            {
                m[row][column] += vColumns[k][row] * uColumns[k][column];
            }
        }
    }

    return m;
}

// A deterministic generator for the k-means seeding (xorshift64*), so cooks repeat byte for byte.
struct Random
{
    std::uint64_t state = 0x9E3779B97F4A7C15ULL;

    double Next()
    {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        return static_cast<double>((state * 0x2545F4914F6CDD1DULL) >> 11) * (1.0 / 9007199254740992.0);
    }
};

// One batch's texels: their ids (layer-free) and its own object-space normals there.
struct BatchTexels
{
    std::vector<std::uint32_t> texels;
    std::vector<Vec3> normals;
};

struct Layer
{
    std::vector<Vec3> reference;
    std::vector<std::uint8_t> claimed;
};

// The tangent-space normal map at the index texture's texel centres: BakeCavity's sampling (bilinear,
// wrapping, the normal map's texel centres at the texel's centre), renormalised.
std::vector<Vec3> SampleNormals(const RgbaImage & normal, int width, int height, double strength)
{
    std::vector<Vec3> grid(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));

    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const double u = (x + 0.5) * normal.width / width - 0.5;
            const double v = (y + 0.5) * normal.height / height - 0.5;
            const int x0 = static_cast<int>(std::floor(u));
            const int y0 = static_cast<int>(std::floor(v));
            const double fu = u - x0;
            const double fv = v - y0;
            Vec3 n = {};

            for (int corner = 0; corner < 4; ++corner)
            {
                const int cx = ((x0 + (corner & 1)) % normal.width + normal.width) % normal.width;
                const int cy = ((y0 + (corner >> 1)) % normal.height + normal.height) % normal.height;
                const double weight = ((corner & 1) != 0 ? fu : 1.0 - fu) * ((corner >> 1) != 0 ? fv : 1.0 - fv);
                const std::uint8_t * texel = normal.At(cx, cy);

                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    n[axis] += weight * (texel[axis] / 127.5 - 1.0);
                }
            }

            n = Normalize(n);
            n[0] *= strength;
            n[1] *= strength;
            grid[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = Normalize(n);
        }
    }

    return grid;
}

// Every texel centre within 'margin' texels of each triangle of 'plan' in UV space, with the normal
// map there in the mesh's bind-pose object space through the triangle's tangent frame (id's
// interaction: x along the tangent, y the bitangent). The first triangle to reach a texel keeps it.
BatchTexels RasterizeBatch(const Md5Mesh & mesh, const Md5BatchPlan & plan, const std::vector<Vec3> & local, int width, int height, double margin)
{
    std::vector<std::pair<std::uint32_t, Vec3> > found;

    for (const std::uint32_t triangle : plan.triangles)
    {
        std::array<const Md5Vertex *, 3> corners;
        std::array<std::array<double, 2>, 3> p;

        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            corners[corner] = &mesh.vertices[mesh.indices[3 * triangle + corner]];
            p[corner] = { static_cast<double>(corners[corner]->uv[0]) * width, static_cast<double>(corners[corner]->uv[1]) * height };
        }

        const double area = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[1][1] - p[0][1]) * (p[2][0] - p[0][0]);

        if (std::fabs(area) < 1e-9)
        {
            continue;
        }

        const double lowX = std::min({ p[0][0], p[1][0], p[2][0] });
        const double highX = std::max({ p[0][0], p[1][0], p[2][0] });
        const double lowY = std::min({ p[0][1], p[1][1], p[2][1] });
        const double highY = std::max({ p[0][1], p[1][1], p[2][1] });
        const int x0 = static_cast<int>(std::floor(lowX - 0.5 - margin));
        const int x1 = static_cast<int>(std::ceil(highX - 0.5 + margin));
        const int y0 = static_cast<int>(std::floor(lowY - 0.5 - margin));
        const int y1 = static_cast<int>(std::ceil(highY - 0.5 + margin));

        if (static_cast<double>(x1 - x0 + 1) * static_cast<double>(y1 - y0 + 1) > 4.0 * width * height)
        {
            continue;
        }

        // The margin in barycentric units per edge: a texel's distance past edge k over the height on it.
        std::array<double, 3> reach;

        for (std::size_t k = 0; k < 3; ++k)
        {
            const std::array<double, 2> & a = p[(k + 1) % 3];
            const std::array<double, 2> & b = p[(k + 2) % 3];
            reach[k] = margin * std::hypot(b[0] - a[0], b[1] - a[1]) / std::fabs(area) + 1e-6;
        }

        const float sign = corners[0]->bitangentSign;

        for (int y = y0; y <= y1; ++y)
        {
            for (int x = x0; x <= x1; ++x)
            {
                const double qx = x + 0.5;
                const double qy = y + 0.5;
                double w0 = ((p[1][0] - qx) * (p[2][1] - qy) - (p[1][1] - qy) * (p[2][0] - qx)) / area;
                double w1 = ((p[2][0] - qx) * (p[0][1] - qy) - (p[2][1] - qy) * (p[0][0] - qx)) / area;
                double w2 = 1.0 - w0 - w1;

                if (w0 < -reach[0] || w1 < -reach[1] || w2 < -reach[2])
                {
                    continue;
                }

                w0 = std::max(w0, 0.0);
                w1 = std::max(w1, 0.0);
                w2 = std::max(w2, 0.0);
                const double sum = w0 + w1 + w2;
                const std::array<double, 3> w = { w0 / sum, w1 / sum, w2 / sum };
                Vec3 n = {};
                Vec3 t = {};

                for (std::size_t corner = 0; corner < 3; ++corner)
                {
                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        n[axis] += w[corner] * static_cast<double>(corners[corner]->normal[axis]);
                        t[axis] += w[corner] * static_cast<double>(corners[corner]->tangent[axis]);
                    }
                }

                n = Normalize(n);
                t = Normalize(Add(t, Scale(n, -Dot(t, n))));
                const Vec3 b = Scale(Cross(n, t), static_cast<double>(sign));
                const std::uint32_t texel = static_cast<std::uint32_t>(((y % height + height) % height) * width + (x % width + width) % width);
                const Vec3 & tangentSpace = local[texel];
                found.emplace_back(texel, Normalize(Add(Add(Scale(t, tangentSpace[0]), Scale(b, tangentSpace[1])), Scale(n, tangentSpace[2]))));
            }
        }
    }

    std::stable_sort(found.begin(), found.end(), [](const auto & a, const auto & b) { return a.first < b.first; });
    BatchTexels output;

    for (std::size_t index = 0; index < found.size(); ++index)
    {
        if (index == 0 || found[index].first != found[index - 1].first)
        {
            output.texels.push_back(found[index].first);
            output.normals.push_back(found[index].second);
        }
    }

    return output;
}

// The batch on one layer: its fit when it takes the batch's normals onto what the layer claimed within
// the limit at the 90th percentile (the identity first: neighbours of one side share seam texels).
bool TryLayer(const Layer & layer, const BatchTexels & batch, Mat3 & matrix, std::vector<double> & residuals)
{
    std::vector<Vec3> from;
    std::vector<Vec3> to;

    for (std::size_t index = 0; index < batch.texels.size(); ++index)
    {
        if (layer.claimed[batch.texels[index]] != 0)
        {
            from.push_back(batch.normals[index]);
            to.push_back(layer.reference[batch.texels[index]]);
        }
    }

    residuals.clear();
    matrix = Identity();

    if (from.size() < kMinFitTexels)
    {
        return true;
    }

    for (std::size_t index = 0; index < from.size(); ++index)
    {
        residuals.push_back(Degrees(from[index], to[index]));
    }

    if (Percentile(residuals, 90.0) <= static_cast<double>(kBumpFitLimitDegrees))
    {
        return true;
    }

    matrix = OrthogonalFit(from, to);

    for (std::size_t index = 0; index < from.size(); ++index)
    {
        residuals[index] = Degrees(Apply(matrix, from[index]), to[index]);
    }

    return Percentile(residuals, 90.0) <= static_cast<double>(kBumpFitLimitDegrees);
}

std::size_t Nearest(const std::vector<Vec3> & entries, const Vec3 & v)
{
    std::size_t best = 0;
    double bestDot = -2.0;

    for (std::size_t index = 0; index < entries.size(); ++index)
    {
        const double dot = Dot(entries[index], v);

        if (dot > bestDot)
        {
            bestDot = dot;
            best = index;
        }
    }

    return best;
}

// kBumpEntries unit centroids over unit 'points': spherical k-means, k-means++ seeding.
std::vector<Vec3> SphericalKmeans(const std::vector<Vec3> & points)
{
    std::vector<Vec3> centroids;
    Random random;

    if (points.empty())
    {
        centroids.assign(kBumpEntries, Vec3{ 0.0, 0.0, 1.0 });
        return centroids;
    }

    centroids.push_back(points[static_cast<std::size_t>(random.Next() * static_cast<double>(points.size())) % points.size()]);
    std::vector<double> distance(points.size());

    for (std::size_t index = 0; index < points.size(); ++index)
    {
        distance[index] = 1.0 - Dot(points[index], centroids[0]);
    }

    while (centroids.size() < std::min(kBumpEntries, points.size()))
    {
        double total = 0.0;

        for (const double d : distance)
        {
            total += std::max(d, 0.0) * std::max(d, 0.0);
        }

        std::size_t pick = static_cast<std::size_t>(random.Next() * static_cast<double>(points.size())) % points.size();

        if (total > 0.0)
        {
            double target = random.Next() * total;

            for (std::size_t index = 0; index < points.size(); ++index)
            {
                target -= std::max(distance[index], 0.0) * std::max(distance[index], 0.0);

                if (target <= 0.0)
                {
                    pick = index;
                    break;
                }
            }
        }

        centroids.push_back(points[pick]);

        for (std::size_t index = 0; index < points.size(); ++index)
        {
            distance[index] = std::min(distance[index], 1.0 - Dot(points[index], points[pick]));
        }
    }

    std::vector<std::size_t> labels(points.size(), 0);

    for (int iteration = 0; iteration < kKmeansIterations; ++iteration)
    {
        bool changed = false;
        std::vector<Vec3> sums(centroids.size(), Vec3{});

        for (std::size_t index = 0; index < points.size(); ++index)
        {
            const std::size_t label = Nearest(centroids, points[index]);
            changed = changed || label != labels[index] || iteration == 0;
            labels[index] = label;
            sums[label] = Add(sums[label], points[index]);
        }

        // An empty centroid takes the point its centroid fits worst.
        for (std::size_t entry = 0; entry < centroids.size(); ++entry)
        {
            if (Dot(sums[entry], sums[entry]) > 1e-18)
            {
                centroids[entry] = Normalize(sums[entry]);
                continue;
            }

            std::size_t worst = 0;
            double worstDot = 2.0;

            for (std::size_t index = 0; index < points.size(); ++index)
            {
                const double dot = Dot(points[index], centroids[labels[index]]);

                if (dot < worstDot)
                {
                    worstDot = dot;
                    worst = index;
                }
            }

            centroids[entry] = points[worst];
        }

        if (!changed)
        {
            break;
        }
    }

    while (centroids.size() < kBumpEntries)
    {
        centroids.push_back(centroids.back());
    }

    return centroids;
}

// Floyd-Steinberg over a layer's claimed texels in raster order: what a texel's entry misses goes to
// its unvisited claimed neighbours, so the GS's bilinear filter, averaging four texels' light, sees
// finer steps than the palette's. Without 'dither', each texel's nearest entry.
std::vector<std::uint8_t> DitherLayer(const Layer & layer, const std::vector<Vec3> & entries, int width, int height, bool dither)
{
    std::vector<std::uint8_t> indices(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0);
    std::vector<Vec3> target = layer.reference;
    static constexpr std::array<std::array<int, 2>, 4> kTaps = { { { 1, 0 }, { -1, 1 }, { 0, 1 }, { 1, 1 } } };
    static constexpr std::array<double, 4> kShares = { 7.0 / 16.0, 3.0 / 16.0, 5.0 / 16.0, 1.0 / 16.0 };

    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const std::size_t texel = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);

            if (layer.claimed[texel] == 0)
            {
                continue;
            }

            const Vec3 wanted = Normalize(target[texel]);
            const std::size_t entry = Nearest(entries, wanted);
            indices[texel] = static_cast<std::uint8_t>(entry);

            if (!dither)
            {
                continue;
            }

            const Vec3 error = Add(wanted, Scale(entries[entry], -1.0));

            for (std::size_t tap = 0; tap < kTaps.size(); ++tap)
            {
                const int nx = x + kTaps[tap][0];
                const int ny = y + kTaps[tap][1];

                if (nx < 0 || nx >= width || ny >= height)
                {
                    continue;
                }

                const std::size_t neighbour = static_cast<std::size_t>(ny) * static_cast<std::size_t>(width) + static_cast<std::size_t>(nx);

                if (layer.claimed[neighbour] != 0)
                {
                    target[neighbour] = Add(target[neighbour], Scale(error, kShares[tap]));
                }
            }
        }
    }

    return indices;
}

} // namespace

bool BakeBump(const Md5Mesh & mesh, std::span<const Md5BatchPlan> plans, const BumpSource & source, BumpBake & output, std::string & error)
{
    output = BumpBake();
    const int width = source.width;
    const int height = source.height;

    if (source.normal == nullptr || source.normal->width < 1 || source.normal->height < 1 || width < 1 || height < 1 || width > 512 ||
        height > 512 || plans.empty() || !(source.strength >= 0.0f && source.strength <= 1.0f))
    {
        error = "bad bump source";
        return false;
    }

    const std::size_t texelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    const std::vector<Vec3> local = SampleNormals(*source.normal, width, height, static_cast<double>(source.strength));
    std::vector<BatchTexels> core;
    std::vector<BatchTexels> border;

    for (const Md5BatchPlan & plan : plans)
    {
        core.push_back(RasterizeBatch(mesh, plan, local, width, height, 0.0));
        border.push_back(RasterizeBatch(mesh, plan, local, width, height, static_cast<double>(kBumpBorderTexels)));
    }

    // The largest batches claim first; each takes the first layer it fits, or a new one.
    std::vector<std::size_t> order(plans.size());

    for (std::size_t index = 0; index < order.size(); ++index)
    {
        order[index] = index;
    }

    std::stable_sort(order.begin(), order.end(), [&core](std::size_t a, std::size_t b) { return core[a].texels.size() > core[b].texels.size(); });
    std::vector<Layer> layers;
    std::vector<Mat3> fits(plans.size(), Identity());
    std::vector<std::uint32_t> fitLayers(plans.size(), 0);
    std::vector<double> allResiduals;

    for (const std::size_t batch : order)
    {
        Mat3 matrix = Identity();
        std::vector<double> residuals;
        std::size_t chosen = layers.size();

        for (std::size_t layer = 0; layer < layers.size(); ++layer)
        {
            if (TryLayer(layers[layer], core[batch], matrix, residuals))
            {
                chosen = layer;
                break;
            }
        }

        if (chosen == layers.size())
        {
            if (layers.size() == kBumpMaxLayers)
            {
                error = "bump needs more than " + std::to_string(kBumpMaxLayers) + " layers";
                return false;
            }

            layers.push_back({ std::vector<Vec3>(texelCount, Vec3{ 0.0, 0.0, 1.0 }), std::vector<std::uint8_t>(texelCount, 0) });
            matrix = Identity();
            residuals.clear();
        }

        Layer & layer = layers[chosen];

        for (std::size_t index = 0; index < core[batch].texels.size(); ++index)
        {
            const std::uint32_t texel = core[batch].texels[index];

            if (layer.claimed[texel] == 0)
            {
                layer.reference[texel] = Apply(matrix, core[batch].normals[index]);
                layer.claimed[texel] = 1;
            }
        }

        fits[batch] = matrix;
        fitLayers[batch] = static_cast<std::uint32_t>(chosen);
        allResiduals.insert(allResiduals.end(), residuals.begin(), residuals.end());
    }

    // The border: texels near a batch's triangles that nothing covers.
    for (const std::size_t batch : order)
    {
        Layer & layer = layers[fitLayers[batch]];

        for (std::size_t index = 0; index < border[batch].texels.size(); ++index)
        {
            const std::uint32_t texel = border[batch].texels[index];

            if (layer.claimed[texel] == 0)
            {
                layer.reference[texel] = Apply(fits[batch], border[batch].normals[index]);
                layer.claimed[texel] = 1;
            }
        }
    }

    // The palette over every layer's claimed normals, kept as the s8 the D3SK stores.
    std::vector<Vec3> points;

    for (const Layer & layer : layers)
    {
        for (std::size_t texel = 0; texel < texelCount; ++texel)
        {
            if (layer.claimed[texel] != 0)
            {
                points.push_back(layer.reference[texel]);
            }
        }
    }

    std::vector<Vec3> entries = SphericalKmeans(points);

    for (std::size_t entry = 0; entry < kBumpEntries; ++entry)
    {
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            output.palette[entry][axis] = static_cast<std::int8_t>(std::clamp(std::lround(entries[entry][axis] * 127.0), -127L, 127L));
        }

        entries[entry] = Normalize({ output.palette[entry][0] / 127.0, output.palette[entry][1] / 127.0, output.palette[entry][2] / 127.0 });
    }

    // Each layer's indices, dithered at level 0; its mips the entry nearest each block's average normal.
    int levels = 1;

    while (source.mips && levels < 7 && std::min(width, height) >> levels >= kMinMipExtent)
    {
        ++levels;
    }

    for (const Layer & layer : layers)
    {
        std::vector<std::vector<std::uint8_t> > image;
        image.push_back(DitherLayer(layer, entries, width, height, source.dither));

        for (int level = 1; level < levels; ++level)
        {
            const int levelWidth = std::max(1, width >> level);
            const int levelHeight = std::max(1, height >> level);
            const int block = 1 << level;
            std::vector<std::uint8_t> indices(static_cast<std::size_t>(levelWidth) * static_cast<std::size_t>(levelHeight), 0);

            for (int y = 0; y < levelHeight; ++y)
            {
                for (int x = 0; x < levelWidth; ++x)
                {
                    Vec3 sum = {};

                    for (int by = 0; by < block; ++by)
                    {
                        for (int bx = 0; bx < block; ++bx)
                        {
                            const std::size_t texel = static_cast<std::size_t>(y * block + by) * static_cast<std::size_t>(width) +
                                                      static_cast<std::size_t>(x * block + bx);

                            if (layer.claimed[texel] != 0)
                            {
                                sum = Add(sum, layer.reference[texel]);
                            }
                        }
                    }

                    if (Dot(sum, sum) > 1e-18)
                    {
                        indices[static_cast<std::size_t>(y) * static_cast<std::size_t>(levelWidth) + static_cast<std::size_t>(x)] =
                            static_cast<std::uint8_t>(Nearest(entries, Normalize(sum)));
                    }
                }
            }

            image.push_back(std::move(indices));
        }

        output.layers.push_back(std::move(image));
    }

    // Each batch's light slot: its palette's joint with the largest weight sum over its vertices.
    for (const Md5BatchPlan & plan : plans)
    {
        std::vector<double> sums(plan.joints.size(), 0.0);

        for (const std::uint16_t vertex : plan.vertices)
        {
            const Md5Vertex & v = mesh.vertices[vertex];

            for (std::size_t slot = 0; slot < 4; ++slot)
            {
                const auto found = std::lower_bound(plan.joints.begin(), plan.joints.end(), v.joints[slot]);

                if (v.weights[slot] != 0 && found != plan.joints.end() && *found == v.joints[slot])
                {
                    sums[static_cast<std::size_t>(found - plan.joints.begin())] += v.weights[slot];
                }
            }
        }

        output.lightSlots.push_back(static_cast<std::uint8_t>(std::max_element(sums.begin(), sums.end()) - sums.begin()));
    }

    // The statistics, then the fits as the D3SK stores them.
    std::vector<double> paletteErrors;
    std::vector<double> texelErrors;

    for (std::size_t layer = 0; layer < layers.size(); ++layer)
    {
        for (std::size_t texel = 0; texel < texelCount; ++texel)
        {
            if (layers[layer].claimed[texel] != 0)
            {
                paletteErrors.push_back(Degrees(layers[layer].reference[texel], entries[Nearest(entries, layers[layer].reference[texel])]));
            }
        }
    }

    for (std::size_t batch = 0; batch < plans.size(); ++batch)
    {
        const std::vector<std::uint8_t> & indices = output.layers[fitLayers[batch]][0];

        for (std::size_t index = 0; index < core[batch].texels.size(); ++index)
        {
            const Vec3 back = ApplyTransposed(fits[batch], entries[indices[core[batch].texels[index]]]);
            texelErrors.push_back(Degrees(core[batch].normals[index], back));
        }

        std::array<float, 9> record;

        for (std::size_t row = 0; row < 3; ++row)
        {
            for (std::size_t column = 0; column < 3; ++column)
            {
                record[3 * row + column] = static_cast<float>(fits[batch][row][column]);
            }
        }

        output.fits.push_back(record);
        output.fitLayers.push_back(fitLayers[batch]);
        output.stats.reflected += Determinant(fits[batch]) < 0.0 ? 1U : 0U;
    }

    output.width = width;
    output.height = height;
    output.stats.texels = points.size();
    output.stats.fitMean = static_cast<float>(Mean(allResiduals));
    output.stats.fitP99 = static_cast<float>(Percentile(allResiduals, 99.0));
    output.stats.paletteMean = static_cast<float>(Mean(paletteErrors));
    output.stats.paletteP99 = static_cast<float>(Percentile(paletteErrors, 99.0));
    output.stats.texelMean = static_cast<float>(Mean(texelErrors));
    output.stats.texelP99 = static_cast<float>(Percentile(texelErrors, 99.0));
    output.stats.texelMax = texelErrors.empty() ? 0.0f : static_cast<float>(*std::max_element(texelErrors.begin(), texelErrors.end()));
    return true;
}

} // namespace assets
