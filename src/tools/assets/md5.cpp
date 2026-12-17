// ================================================================================================
// File: md5.cpp
// Brief: Read the retail binary md5 meshes and animations and pose them with id's own joint
// arithmetic (see md5.h).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/md5.h"

#include "assets/bytes.h"
#include "assets/proc.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>

namespace assets
{
namespace
{

static constexpr std::uint32_t kMd5MeshMagic = (0x35U << 24) | (0x44U << 16) | (0x4DU << 8) | 106U; // '5' 'D' 'M' 106
static constexpr std::uint32_t kMd5AnimMagic = (0x42U << 24) | (0x4DU << 16) | (0x44U << 8) | 101U; // 'B' 'M' 'D' 101
static constexpr std::size_t kMaxNameBytes = 255;
static constexpr std::uint32_t kMaxJoints = 256;          // vertices name joints by byte
static constexpr std::uint32_t kMaxCount = 16U * 1024U * 1024U;
static constexpr std::size_t kDrawVertBytes = 32;
static constexpr int kAnimBitsMask = 0x3F;

// ------------------------------------------------------------------------------------------------
// Reading
// ------------------------------------------------------------------------------------------------

float HalfToFloat(std::uint16_t half)
{
    const int exponent = (half >> 10) & 0x1F;
    const int mantissa = half & 0x3FF;
    const float sign = (half & 0x8000) != 0 ? -1.0f : 1.0f;

    if (exponent == 0)
    {
        return sign * std::ldexp(static_cast<float>(mantissa), -24);
    }

    if (exponent == 31)
    {
        return sign * std::numeric_limits<float>::max();
    }

    return sign * std::ldexp(static_cast<float>(mantissa | 0x400), exponent - 25);
}

// A cursor over one file; every read checks the bounds and reports the offset it failed at.
class Reader final
{
public:
    Reader(std::span<const std::uint8_t> data, const char * what, std::string & error)
        : m_data(data), m_error(error), m_what(what)
    {
    }

    bool Fail(const std::string & message)
    {
        if (m_error.empty())
        {
            m_error = std::string(m_what) + " offset " + std::to_string(m_cursor) + ": " + message;
        }

        return false;
    }

    bool Take(std::size_t bytes, const std::uint8_t *& output)
    {
        if (bytes > m_data.size() - m_cursor)
        {
            return Fail("unexpected end of file");
        }

        output = m_data.data() + m_cursor;
        m_cursor += bytes;
        return true;
    }

    bool Skip(std::size_t bytes)
    {
        const std::uint8_t * ignored = nullptr;
        return Take(bytes, ignored);
    }

    // 'count' records of 'bytes' each, refusing counts the rest of the file cannot hold.
    bool SkipArray(std::uint32_t count, std::size_t bytes)
    {
        if (count > (m_data.size() - m_cursor) / bytes)
        {
            return Fail("array runs past the end of the file");
        }

        return Skip(count * bytes);
    }

    bool Be32(std::uint32_t & output)
    {
        const std::uint8_t * bytes = nullptr;

        if (!Take(4, bytes))
        {
            return false;
        }

        output = ReadBe32(bytes);
        return true;
    }

    bool SignedBe32(int & output)
    {
        std::uint32_t bits = 0;

        if (!Be32(bits))
        {
            return false;
        }

        output = static_cast<std::int32_t>(bits);
        return true;
    }

    // A WriteBig int that must lie in [0, maximum].
    bool Count(std::uint32_t maximum, std::uint32_t & output)
    {
        if (!Be32(output))
        {
            return false;
        }

        if (output > maximum)
        {
            return Fail("count " + std::to_string(static_cast<std::int32_t>(output)) + " out of range");
        }

        return true;
    }

    bool Float(bool bigEndian, float & output)
    {
        const std::uint8_t * bytes = nullptr;

        if (!Take(4, bytes))
        {
            return false;
        }

        output = std::bit_cast<float>(bigEndian ? ReadBe32(bytes) : ReadLe32(bytes));

        if (!std::isfinite(output))
        {
            return Fail("non-finite number");
        }

        return true;
    }

    bool Floats(bool bigEndian, std::span<float> output)
    {
        for (float & value : output)
        {
            if (!Float(bigEndian, value))
            {
                return false;
            }
        }

        return true;
    }

    // idFile::WriteString: a little-endian length, then the bytes without a terminator.
    bool String(std::string & output, bool allowEmpty)
    {
        const std::uint8_t * bytes = nullptr;

        if (!Take(4, bytes))
        {
            return false;
        }

        const std::uint32_t length = ReadLe32(bytes);

        if (length > kMaxNameBytes || (length == 0 && !allowEmpty) || !Take(length, bytes))
        {
            return Fail("invalid string");
        }

        output.assign(reinterpret_cast<const char *>(bytes), length);

        for (const char c : output)
        {
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F)
            {
                return Fail("control character in a string");
            }
        }

        return true;
    }

    // An idJointQuat as both loaders read it: the quaternion with ReadBig, the translation with
    // ReadVec3 (little-endian).
    bool JointQuat(Md5JointQuat & output)
    {
        return Floats(true, output.q) && Floats(false, output.t);
    }

    bool AtEnd()
    {
        if (m_cursor != m_data.size())
        {
            return Fail(std::to_string(m_data.size() - m_cursor) + " bytes after the last record");
        }

        return true;
    }

    std::size_t m_cursor = 0;

private:
    std::span<const std::uint8_t> m_data;
    std::string & m_error;
    const char * m_what;
};

bool Mesh(Reader & reader, std::size_t jointCount, Md5Mesh & mesh)
{
    std::uint32_t vertexCount = 0;
    std::uint32_t triangleCount = 0;
    std::uint32_t meshJointCount = 0;
    std::uint32_t sourceVertices = 0;
    std::uint32_t outputVertices = 0;
    std::uint32_t indexCount = 0;
    std::uint32_t mirrored = 0;
    std::uint32_t duplicates = 0;
    std::uint32_t silEdges = 0;
    const std::uint8_t * bytes = nullptr;

    if (!reader.String(mesh.material, true) || !reader.Count(kMaxCount, vertexCount) || !reader.Count(kMaxCount, triangleCount) ||
        !reader.Count(kMaxJoints, meshJointCount) || !reader.Take(meshJointCount, bytes))
    {
        return false;
    }

    mesh.meshJoints.assign(bytes, bytes + meshJointCount);

    for (const std::uint8_t joint : mesh.meshJoints)
    {
        if (joint >= jointCount)
        {
            return reader.Fail("mesh joint out of range");
        }
    }

    if (!reader.Float(true, mesh.maxJointVertDist) || !reader.Count(kMaxCount, sourceVertices) || !reader.Count(65535, outputVertices) ||
        !reader.Count(kMaxCount, indexCount) || !reader.Count(kMaxCount, mirrored) || !reader.Count(kMaxCount, duplicates) ||
        !reader.Count(kMaxCount, silEdges))
    {
        return false;
    }

    if (indexCount % 3 != 0 || indexCount / 3 != triangleCount)
    {
        return reader.Fail("index count does not match the triangles");
    }

    if (outputVertices < sourceVertices)
    {
        return reader.Fail("fewer output vertices than source vertices");
    }

    if (outputVertices > 0)
    {
        if (!reader.Take(static_cast<std::size_t>(outputVertices) * kDrawVertBytes, bytes))
        {
            return false;
        }

        mesh.vertices.resize(outputVertices);

        for (Md5Vertex & vertex : mesh.vertices)
        {
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                vertex.position[axis] = std::bit_cast<float>(ReadBe32(bytes + axis * 4));

                if (!std::isfinite(vertex.position[axis]))
                {
                    return reader.Fail("non-finite vertex position");
                }
            }

            vertex.uv[0] = HalfToFloat(static_cast<std::uint16_t>((bytes[12] << 8) | bytes[13]));
            vertex.uv[1] = HalfToFloat(static_cast<std::uint16_t>((bytes[14] << 8) | bytes[15]));

            // Normal (16-19) and tangent (20-23, its fourth byte the bitangent's sign), then colour carries
            // the joints, color2 the weights.
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                vertex.normal[axis] = static_cast<float>(bytes[16 + axis]) * (2.0f / 255.0f) - 1.0f;
                vertex.tangent[axis] = static_cast<float>(bytes[20 + axis]) * (2.0f / 255.0f) - 1.0f;
            }

            vertex.bitangentSign = bytes[23] < 128 ? -1.0f : 1.0f;

            for (std::size_t slot = 0; slot < 4; ++slot)
            {
                vertex.joints[slot] = bytes[24 + slot];
                vertex.weights[slot] = bytes[28 + slot];

                if (vertex.weights[slot] != 0 && vertex.joints[slot] >= jointCount)
                {
                    return reader.Fail("vertex weights a joint out of range");
                }
            }

            if (vertex.weights[0] == 0)
            {
                return reader.Fail("vertex without a weight");
            }

            bytes += kDrawVertBytes;
        }
    }

    if (!reader.Take(static_cast<std::size_t>(indexCount) * 2, bytes))
    {
        return false;
    }

    mesh.indices.resize(indexCount);

    for (std::uint16_t & index : mesh.indices)
    {
        index = static_cast<std::uint16_t>((bytes[0] << 8) | bytes[1]);
        bytes += 2;

        if (index >= outputVertices)
        {
            return reader.Fail("index out of range");
        }
    }

    // Silhouette indexes (one per index), mirrored vertices, duplicate vertex pairs, silhouette
    // edges (four 16-bit indexes each), then the surface number.
    if (!reader.SkipArray(indexCount, 2) || !reader.SkipArray(mirrored, 4) || !reader.SkipArray(duplicates, 8) ||
        !reader.SkipArray(silEdges, 8) || !reader.Skip(4))
    {
        return false;
    }

    return true;
}

// ------------------------------------------------------------------------------------------------
// Joint arithmetic (id's, operation for operation)
// ------------------------------------------------------------------------------------------------

// idQuat::ToMat3 then idJointMat::SetRotation and SetTranslation.
Md5JointMat JointMatFromQuat(const Md5JointQuat & joint)
{
    const float x = joint.q[0];
    const float y = joint.q[1];
    const float z = joint.q[2];
    const float w = joint.q[3];
    const float x2 = x + x;
    const float y2 = y + y;
    const float z2 = z + z;
    const float xx = x * x2;
    const float xy = x * y2;
    const float xz = x * z2;
    const float yy = y * y2;
    const float yz = y * z2;
    const float zz = z * z2;
    const float wx = w * x2;
    const float wy = w * y2;
    const float wz = w * z2;

    // idMat3 m: m[0] = (1 - (yy + zz), xy - wz, xz + wy), m[1] = (xy + wz, 1 - (xx + zz), yz - wx),
    // m[2] = (xz - wy, yz + wx, 1 - (xx + yy)); SetRotation stores its transpose.
    Md5JointMat mat = {};
    mat[0] = 1.0f - (yy + zz);
    mat[1] = xy + wz;
    mat[2] = xz - wy;
    mat[3] = joint.t[0];
    mat[4] = xy - wz;
    mat[5] = 1.0f - (xx + zz);
    mat[6] = yz + wx;
    mat[7] = joint.t[1];
    mat[8] = xz + wy;
    mat[9] = yz - wx;
    mat[10] = 1.0f - (xx + yy);
    mat[11] = joint.t[2];
    return mat;
}

// idJointMat::operator*=: 'mat' becomes mat * parent.
void MultiplyJoint(Md5JointMat & mat, const Md5JointMat & a)
{
    for (std::size_t column = 0; column < 4; ++column)
    {
        float tmp[3];

        for (std::size_t row = 0; row < 3; ++row)
        {
            tmp[row] = mat[0 * 4 + column] * a[row * 4 + 0] + mat[1 * 4 + column] * a[row * 4 + 1] + mat[2 * 4 + column] * a[row * 4 + 2];
        }

        if (column == 3)
        {
            for (std::size_t row = 0; row < 3; ++row)
            {
                tmp[row] += a[row * 4 + 3];
            }
        }

        for (std::size_t row = 0; row < 3; ++row)
        {
            mat[row * 4 + column] = tmp[row];
        }
    }
}

// The rotation between two joints' rotation parts, in degrees: the angle of R = A^T B from its
// sine (the skew part) and cosine (the trace) together, which resolves small angles where an acos of
// the trace alone bottoms out near 0.03 degrees.
float RotationDegrees(const Md5JointMat & a, const Md5JointMat & b)
{
    double r[3][3] = {};

    for (std::size_t row = 0; row < 3; ++row)
    {
        for (std::size_t column = 0; column < 3; ++column)
        {
            for (std::size_t k = 0; k < 3; ++k)
            {
                r[row][column] += static_cast<double>(a[k * 4 + row]) * static_cast<double>(b[k * 4 + column]);
            }
        }
    }

    const double cosine = (r[0][0] + r[1][1] + r[2][2] - 1.0) * 0.5;
    const double x = r[2][1] - r[1][2];
    const double y = r[0][2] - r[2][0];
    const double z = r[1][0] - r[0][1];
    const double sine = 0.5 * std::sqrt(x * x + y * y + z * z);
    return static_cast<float>(std::atan2(sine, cosine) * 180.0 / 3.14159265358979323846);
}

float PositionError(const Md5JointMat & a, const Md5JointMat & b)
{
    const float dx = a[3] - b[3];
    const float dy = a[7] - b[7];
    const float dz = a[11] - b[11];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

std::vector<int> AnimParents(const Md5Anim & anim)
{
    std::vector<int> parents;
    parents.reserve(anim.joints.size());

    for (const Md5AnimJoint & joint : anim.joints)
    {
        parents.push_back(joint.parent);
    }

    return parents;
}

// Whether component 'index' of a joint's frame record is a translation (the first popcount of the
// translation bits).
std::vector<bool> TranslationComponents(const Md5Anim & anim)
{
    std::vector<bool> translation(static_cast<std::size_t>(anim.animatedComponents), false);

    for (const Md5AnimJoint & joint : anim.joints)
    {
        const int count = std::popcount(static_cast<unsigned>(joint.animBits & 7));

        for (int component = 0; component < count; ++component)
        {
            translation[static_cast<std::size_t>(joint.firstComponent + component)] = true;
        }
    }

    return translation;
}

} // namespace

// ------------------------------------------------------------------------------------------------
// Files
// ------------------------------------------------------------------------------------------------

bool ParseMd5Mesh(std::span<const std::uint8_t> data, Md5Model & output, std::string & error)
{
    error.clear();
    ProcModel prefix;
    std::size_t consumed = 0;

    if (!ParseBinaryModelPrefix(data, prefix, consumed, error))
    {
        return false;
    }

    Reader reader(data, "md5 mesh", error);
    reader.m_cursor = consumed;
    Md5Model model;
    std::uint32_t magic = 0;
    std::uint32_t jointCount = 0;
    std::uint32_t count = 0;

    if (!reader.Be32(magic))
    {
        return false;
    }

    if (magic != kMd5MeshMagic)
    {
        return reader.Fail("not a version 106 md5 mesh");
    }

    if (!reader.Count(kMaxJoints, jointCount))
    {
        return false;
    }

    model.jointNames.resize(jointCount);
    model.parents.resize(jointCount);

    for (std::uint32_t joint = 0; joint < jointCount; ++joint)
    {
        if (!reader.String(model.jointNames[joint], false) || !reader.SignedBe32(model.parents[joint]))
        {
            return false;
        }

        if (model.parents[joint] < -1 || model.parents[joint] >= static_cast<int>(joint))
        {
            return reader.Fail("joint parent out of order");
        }
    }

    if (!reader.Count(kMaxJoints, count) || count != jointCount)
    {
        return reader.Fail("default pose does not match the joints");
    }

    model.defaultPose.resize(jointCount);

    for (Md5JointQuat & joint : model.defaultPose)
    {
        if (!reader.JointQuat(joint))
        {
            return false;
        }
    }

    // SIMD_ROUND_JOINTS: id rounds the inverted pose up to an even count; the pad matrix is kept.
    if (!reader.Count(kMaxJoints + 1, count) || count != ((jointCount + 1) & ~1U))
    {
        return reader.Fail("inverted default pose does not match the joints");
    }

    model.invertedDefaultPose.resize(count);

    for (Md5JointMat & mat : model.invertedDefaultPose)
    {
        if (!reader.Floats(true, mat))
        {
            return false;
        }
    }

    if (!reader.Count(kMaxCount, count))
    {
        return false;
    }

    model.meshes.resize(count);

    for (Md5Mesh & mesh : model.meshes)
    {
        if (!Mesh(reader, jointCount, mesh))
        {
            return false;
        }
    }

    if (!reader.AtEnd())
    {
        return false;
    }

    output = std::move(model);
    return true;
}

bool ParseMd5Anim(std::span<const std::uint8_t> data, Md5Anim & output, std::string & error)
{
    error.clear();
    Reader reader(data, "md5 anim", error);
    Md5Anim anim;
    std::uint32_t magic = 0;
    std::uint32_t frames = 0;
    std::uint32_t jointCount = 0;
    std::uint32_t animated = 0;
    std::uint32_t count = 0;

    if (!reader.Be32(magic))
    {
        return false;
    }

    if (magic != kMd5AnimMagic)
    {
        return reader.Fail("not a version 101 md5 anim");
    }

    if (!reader.Skip(8) || !reader.Count(kMaxCount, frames) || !reader.SignedBe32(anim.frameRate) || !reader.SignedBe32(anim.animLength) ||
        !reader.Count(kMaxJoints, jointCount) || !reader.Count(kMaxJoints * 6, animated))
    {
        return false;
    }

    if (frames == 0 || anim.frameRate <= 0 || anim.animLength < 0)
    {
        return reader.Fail("invalid frame count, rate or length");
    }

    anim.frames = static_cast<int>(frames);
    anim.animatedComponents = static_cast<int>(animated);

    if (!reader.Count(kMaxCount, count) || count != frames)
    {
        return reader.Fail("bounds do not match the frames");
    }

    anim.bounds.resize(count);

    for (std::array<float, 6> & bounds : anim.bounds)
    {
        if (!reader.Floats(true, bounds))
        {
            return false;
        }
    }

    if (!reader.Count(kMaxJoints, count) || count != jointCount)
    {
        return reader.Fail("joint table does not match the joints");
    }

    anim.joints.resize(count);

    for (std::size_t index = 0; index < anim.joints.size(); ++index)
    {
        Md5AnimJoint & joint = anim.joints[index];

        if (!reader.String(joint.name, true) || !reader.SignedBe32(joint.parent) || !reader.SignedBe32(joint.animBits) ||
            !reader.SignedBe32(joint.firstComponent))
        {
            return false;
        }

        const int components = std::popcount(static_cast<unsigned>(joint.animBits & kAnimBitsMask));

        if (joint.parent < -1 || joint.parent >= static_cast<int>(index) || (joint.animBits & ~kAnimBitsMask) != 0 ||
            joint.firstComponent < 0 || joint.firstComponent + components > anim.animatedComponents)
        {
            return reader.Fail("invalid joint " + joint.name);
        }
    }

    if (!reader.Count(kMaxJoints, count) || count != jointCount)
    {
        return reader.Fail("base frame does not match the joints");
    }

    anim.baseFrame.resize(count);

    for (Md5JointQuat & joint : anim.baseFrame)
    {
        if (!reader.JointQuat(joint))
        {
            return false;
        }
    }

    // The component count, then that many floats plus id's one pad float, all little-endian.
    if (!reader.Count(kMaxCount, count) || static_cast<std::uint64_t>(count) != static_cast<std::uint64_t>(frames) * animated)
    {
        return reader.Fail("component count does not match frames x animated components");
    }

    anim.components.resize(count);
    float pad = 0.0f;

    if (!reader.Floats(false, anim.components) || !reader.Float(false, pad) || !reader.Floats(false, anim.totalDelta) || !reader.AtEnd())
    {
        return false;
    }

    output = std::move(anim);
    return true;
}

// ------------------------------------------------------------------------------------------------
// Poses
// ------------------------------------------------------------------------------------------------

void Md5DecodeFrame(const Md5Anim & anim, std::span<const float> components, int frame, std::vector<Md5JointQuat> & output)
{
    output.assign(anim.baseFrame.begin(), anim.baseFrame.end());
    const float * record = components.data() + static_cast<std::size_t>(frame) * static_cast<std::size_t>(anim.animatedComponents);

    for (std::size_t index = 0; index < anim.joints.size(); ++index)
    {
        const Md5AnimJoint & info = anim.joints[index];

        if (info.animBits == 0)
        {
            continue;
        }

        Md5JointQuat & joint = output[index];
        const float * value = record + info.firstComponent;

        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            if ((info.animBits & (1 << axis)) != 0)
            {
                joint.t[axis] = *value++;
            }
        }

        if ((info.animBits & 0x38) != 0)
        {
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                if ((info.animBits & (8 << axis)) != 0)
                {
                    joint.q[axis] = *value++;
                }
            }

            joint.q[3] = std::sqrt(std::fabs(1.0f - (joint.q[0] * joint.q[0] + joint.q[1] * joint.q[1] + joint.q[2] * joint.q[2])));
        }
    }
}

void Md5ModelSpace(std::span<const int> parents, std::span<const Md5JointQuat> local, std::vector<Md5JointMat> & output)
{
    output.resize(local.size());

    for (std::size_t joint = 0; joint < local.size(); ++joint)
    {
        output[joint] = JointMatFromQuat(local[joint]);
    }

    for (std::size_t joint = 0; joint < local.size(); ++joint)
    {
        if (parents[joint] >= 0)
        {
            MultiplyJoint(output[joint], output[static_cast<std::size_t>(parents[joint])]);
        }
    }
}

// ------------------------------------------------------------------------------------------------
// Census
// ------------------------------------------------------------------------------------------------

std::array<std::size_t, 4> Md5WeightClasses(const Md5Mesh & mesh)
{
    std::array<std::size_t, 4> classes = {};

    for (const Md5Vertex & vertex : mesh.vertices)
    {
        std::size_t used = 0;

        for (const std::uint8_t weight : vertex.weights)
        {
            used += weight != 0 ? 1U : 0U;
        }

        ++classes[used - 1];
    }

    return classes;
}

bool BuildMd5Batches(const Md5Mesh & mesh, const Md5BatchCaps & caps, bool grow, std::vector<Md5BatchPlan> & output)
{
    output.clear();
    const std::size_t triangles = mesh.indices.size() / 3;
    std::vector<std::vector<std::uint8_t> > jointSets(triangles);
    std::vector<std::vector<std::size_t> > vertexTriangles(mesh.vertices.size());

    for (std::size_t triangle = 0; triangle < triangles; ++triangle)
    {
        std::set<std::uint8_t> joints;

        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            const Md5Vertex & vertex = mesh.vertices[mesh.indices[triangle * 3 + corner]];
            vertexTriangles[mesh.indices[triangle * 3 + corner]].push_back(triangle);

            for (std::size_t slot = 0; slot < 4; ++slot)
            {
                if (vertex.weights[slot] != 0)
                {
                    joints.insert(vertex.joints[slot]);
                }
            }
        }

        jointSets[triangle].assign(joints.begin(), joints.end());

        if (jointSets[triangle].size() > caps.joints || caps.vertices < 3 || caps.triangles == 0)
        {
            return false;
        }
    }

    std::vector<std::size_t> order(triangles);

    for (std::size_t triangle = 0; triangle < triangles; ++triangle)
    {
        order[triangle] = triangle;
    }

    if (grow)
    {
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b)
        {
            // Lexicographic by joint, then shorter first (an explicit loop: GCC's memcmp bounds check
            // misfires on vector<uint8_t>'s operator<).
            const std::vector<std::uint8_t> & left = jointSets[a];
            const std::vector<std::uint8_t> & right = jointSets[b];

            for (std::size_t index = 0; index < left.size() && index < right.size(); ++index)
            {
                if (left[index] != right[index])
                {
                    return left[index] < right[index];
                }
            }

            return left.size() < right.size();
        });
    }

    std::vector<bool> grouped(triangles, false);
    std::size_t cursor = 0;
    Md5BatchPlan batch;

    // Whether 'triangle' fits the open batch, and how many vertices it would add.
    const auto fits = [&](std::size_t triangle, std::size_t & newVertices) -> bool
    {
        newVertices = 0;

        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            const std::uint16_t vertex = mesh.indices[triangle * 3 + corner];
            bool seen = std::find(batch.vertices.begin(), batch.vertices.end(), vertex) != batch.vertices.end();

            for (std::size_t earlier = 0; earlier < corner && !seen; ++earlier)
            {
                seen = mesh.indices[triangle * 3 + earlier] == vertex;
            }

            newVertices += seen ? 0U : 1U;
        }

        std::size_t newJoints = 0;

        for (const std::uint8_t joint : jointSets[triangle])
        {
            newJoints += std::binary_search(batch.joints.begin(), batch.joints.end(), joint) ? 0U : 1U;
        }

        return batch.vertices.size() + newVertices <= caps.vertices && batch.joints.size() + newJoints <= caps.joints &&
               batch.triangles.size() < caps.triangles;
    };

    const auto add = [&](std::size_t triangle)
    {
        grouped[triangle] = true;
        batch.triangles.push_back(static_cast<std::uint32_t>(triangle));

        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            const std::uint16_t vertex = mesh.indices[triangle * 3 + corner];

            if (std::find(batch.vertices.begin(), batch.vertices.end(), vertex) == batch.vertices.end())
            {
                batch.vertices.push_back(vertex);
            }
        }

        for (const std::uint8_t joint : jointSets[triangle])
        {
            const auto place = std::lower_bound(batch.joints.begin(), batch.joints.end(), joint);

            if (place == batch.joints.end() || *place != joint)
            {
                batch.joints.insert(place, joint);
            }
        }
    };

    const auto close = [&]()
    {
        if (!batch.triangles.empty())
        {
            output.push_back(std::move(batch));
        }

        batch = Md5BatchPlan();
    };

    while (true)
    {
        while (cursor < triangles && grouped[order[cursor]])
        {
            ++cursor;
        }

        if (cursor == triangles)
        {
            break;
        }

        std::size_t newVertices = 0;

        if (!fits(order[cursor], newVertices))
        {
            close();
            continue;
        }

        add(order[cursor]);

        if (!grow)
        {
            continue;
        }

        // Grow: add the ungrouped neighbour that shares the most vertices with the batch while one fits.
        while (true)
        {
            std::size_t best = triangles;
            std::size_t bestNew = 4;

            for (const std::uint16_t vertex : batch.vertices)
            {
                for (const std::size_t triangle : vertexTriangles[vertex])
                {
                    std::size_t added = 0;

                    if (!grouped[triangle] && fits(triangle, added) && added < bestNew)
                    {
                        best = triangle;
                        bestNew = added;
                    }
                }
            }

            if (best == triangles)
            {
                break;
            }

            add(best);
        }
    }

    close();
    return true;
}

Md5Batching SimulateMd5Batches(const Md5Mesh & mesh, std::size_t vertexCap, std::size_t paletteCap, bool grow)
{
    Md5Batching result;
    std::vector<Md5BatchPlan> batches;

    if (!BuildMd5Batches(mesh, { vertexCap, paletteCap, mesh.indices.size() / 3 + 1 }, grow, batches))
    {
        result.fits = false;
        return result;
    }

    for (const Md5BatchPlan & batch : batches)
    {
        ++result.batches;
        result.vertices += batch.vertices.size();
        result.paletteJoints += batch.joints.size();
        result.largestPalette = std::max(result.largestPalette, batch.joints.size());
        result.largestTriangles = std::max(result.largestTriangles, batch.triangles.size());
    }

    return result;
}

Md5AnimError QuantizeMd5Anim(const Md5Anim & anim, int bits, Md5Rotations rotations)
{
    const std::size_t animated = static_cast<std::size_t>(anim.animatedComponents);
    const std::vector<bool> translation = TranslationComponents(anim);
    std::vector<float> quantized = anim.components;
    const float signedSteps = static_cast<float>((1 << (bits - 1)) - 1);
    const float unsignedSteps = static_cast<float>((1 << bits) - 1);

    for (std::size_t component = 0; component < animated; ++component)
    {
        if (translation[component])
        {
            float low = std::numeric_limits<float>::max();
            float high = -std::numeric_limits<float>::max();

            for (int frame = 0; frame < anim.frames; ++frame)
            {
                const float value = anim.components[static_cast<std::size_t>(frame) * animated + component];
                low = std::min(low, value);
                high = std::max(high, value);
            }

            const float range = high - low;

            for (int frame = 0; frame < anim.frames; ++frame)
            {
                float & value = quantized[static_cast<std::size_t>(frame) * animated + component];
                value = range > 0.0f ? low + std::round((value - low) / range * unsignedSteps) / unsignedSteps * range : low;
            }
        }
        else if (rotations == Md5Rotations::Xyz)
        {
            for (int frame = 0; frame < anim.frames; ++frame)
            {
                float & value = quantized[static_cast<std::size_t>(frame) * animated + component];
                value = std::round(std::clamp(value, -1.0f, 1.0f) * signedSteps) / signedSteps;
            }
        }
    }

    const std::vector<int> parents = AnimParents(anim);
    std::vector<Md5JointQuat> exact;
    std::vector<Md5JointQuat> local;
    std::vector<Md5JointMat> original;
    std::vector<Md5JointMat> altered;
    Md5AnimError error;
    const float smallestSteps = signedSteps / std::numbers::sqrt2_v<float>; // the other three lie within +-1/sqrt(2)

    for (int frame = 0; frame < anim.frames; ++frame)
    {
        Md5DecodeFrame(anim, anim.components, frame, exact);
        Md5ModelSpace(parents, exact, original);
        Md5DecodeFrame(anim, quantized, frame, local);

        if (rotations == Md5Rotations::SmallestThree)
        {
            // Every rotating joint stores its whole quaternion: the index of its largest component
            // (made positive) and the other three, from which the largest is rebuilt.
            for (std::size_t joint = 0; joint < anim.joints.size(); ++joint)
            {
                if ((anim.joints[joint].animBits & 0x38) == 0)
                {
                    continue;
                }

                std::array<float, 4> q = exact[joint].q;
                std::size_t largest = 0;

                for (std::size_t axis = 1; axis < 4; ++axis)
                {
                    largest = std::fabs(q[axis]) > std::fabs(q[largest]) ? axis : largest;
                }

                const float sign = q[largest] < 0.0f ? -1.0f : 1.0f;
                float sum = 0.0f;

                for (std::size_t axis = 0; axis < 4; ++axis)
                {
                    if (axis != largest)
                    {
                        q[axis] = std::round(q[axis] * sign * smallestSteps) / smallestSteps;
                        sum += q[axis] * q[axis];
                    }
                }

                q[largest] = std::sqrt(std::max(0.0f, 1.0f - sum));
                local[joint].q = q;
            }
        }

        Md5ModelSpace(parents, local, altered);

        for (std::size_t joint = 0; joint < original.size(); ++joint)
        {
            error.position = std::max(error.position, PositionError(original[joint], altered[joint]));
            error.rotationDegrees = std::max(error.rotationDegrees, RotationDegrees(original[joint], altered[joint]));
        }
    }

    return error;
}

Md5AnimError Md5PoseError(std::span<const Md5JointMat> a, std::span<const Md5JointMat> b)
{
    Md5AnimError error;

    for (std::size_t joint = 0; joint < a.size() && joint < b.size(); ++joint)
    {
        error.position = std::max(error.position, PositionError(a[joint], b[joint]));
        error.rotationDegrees = std::max(error.rotationDegrees, RotationDegrees(a[joint], b[joint]));
    }

    return error;
}

Md5AnimError HalveMd5AnimRate(const Md5Anim & anim)
{
    const std::vector<int> parents = AnimParents(anim);
    std::vector<Md5JointQuat> before;
    std::vector<Md5JointQuat> after;
    std::vector<Md5JointQuat> local;
    std::vector<Md5JointMat> original;
    std::vector<Md5JointMat> rebuilt;
    Md5AnimError error;

    // Each odd frame but a last one is dropped and sampled halfway between its neighbours, as
    // idMD5Anim::GetInterpolatedFrame blends them: translations lerped, rotations slerped.
    for (int frame = 1; frame + 1 < anim.frames; frame += 2)
    {
        Md5DecodeFrame(anim, anim.components, frame - 1, before);
        Md5DecodeFrame(anim, anim.components, frame + 1, after);
        Md5DecodeFrame(anim, anim.components, frame, local);
        Md5ModelSpace(parents, local, original);

        for (std::size_t joint = 0; joint < local.size(); ++joint)
        {
            const Md5JointQuat & a = before[joint];
            const Md5JointQuat & b = after[joint];
            double cosine = 0.0;

            for (std::size_t axis = 0; axis < 4; ++axis)
            {
                cosine += static_cast<double>(a.q[axis]) * static_cast<double>(b.q[axis]);
            }

            const double sign = cosine < 0.0 ? -1.0 : 1.0;
            cosine *= sign;
            double scaleA = 0.5;
            double scaleB = 0.5;

            if (1.0 - cosine > 1e-6)
            {
                const double omega = std::acos(std::min(cosine, 1.0));
                scaleA = std::sin(0.5 * omega) / std::sin(omega);
                scaleB = scaleA;
            }

            for (std::size_t axis = 0; axis < 4; ++axis)
            {
                local[joint].q[axis] = static_cast<float>(scaleA * static_cast<double>(a.q[axis]) + scaleB * sign * static_cast<double>(b.q[axis]));
            }

            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                local[joint].t[axis] = (a.t[axis] + b.t[axis]) * 0.5f;
            }
        }

        Md5ModelSpace(parents, local, rebuilt);

        for (std::size_t joint = 0; joint < original.size(); ++joint)
        {
            error.position = std::max(error.position, PositionError(original[joint], rebuilt[joint]));
            error.rotationDegrees = std::max(error.rotationDegrees, RotationDegrees(original[joint], rebuilt[joint]));
        }
    }

    return error;
}

bool BakeEyeballDeform(Md5Mesh & mesh, std::string & error)
{
    using Vec3 = std::array<float, 3>;
    const auto sub = [](const Vec3 & a, const Vec3 & b)
    {
        return Vec3{ a[0] - b[0], a[1] - b[1], a[2] - b[2] };
    };
    const auto dot = [](const Vec3 & a, const Vec3 & b)
    {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };
    const auto cross = [](const Vec3 & a, const Vec3 & b)
    {
        return Vec3{ a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
    };
    const auto normalize = [&dot](Vec3 & v)
    {
        const float length = std::sqrt(dot(v, v));

        if (length > 0.0f)
        {
            v = { v[0] / length, v[1] / length, v[2] / length };
        }
    };

    // AddTriangleToIsland_r: a triangle joins the island of any triangle it shares a vertex index with.
    const std::size_t triangles = mesh.indices.size() / 3;
    std::vector<int> island(triangles, -1);
    std::vector<std::vector<std::size_t>> islands;

    for (std::size_t seed = 0; seed < triangles; ++seed)
    {
        if (island[seed] >= 0)
        {
            continue;
        }

        const int current = static_cast<int>(islands.size());
        islands.emplace_back();
        std::vector<std::size_t> pending = { seed };
        island[seed] = current;

        while (!pending.empty())
        {
            const std::size_t triangle = pending.back();
            pending.pop_back();
            islands.back().push_back(triangle);

            for (std::size_t other = 0; other < triangles; ++other)
            {
                if (island[other] >= 0)
                {
                    continue;
                }

                bool shares = false;

                for (std::size_t a = 0; a < 3 && !shares; ++a)
                {
                    for (std::size_t b = 0; b < 3 && !shares; ++b)
                    {
                        shares = mesh.indices[triangle * 3 + a] == mesh.indices[other * 3 + b];
                    }
                }

                if (shares)
                {
                    island[other] = current;
                    pending.push_back(other);
                }
            }
        }
    }

    if (islands.size() != 3)
    {
        error = std::to_string(islands.size()) + " triangle islands, not an eye and its two marks";
        return false;
    }

    // Each island's bounds' centre.
    std::vector<Vec3> middles;

    for (const std::vector<std::size_t> & members : islands)
    {
        Vec3 low = { std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
        Vec3 high = { -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };

        for (const std::size_t triangle : members)
        {
            for (std::size_t corner = 0; corner < 3; ++corner)
            {
                const Vec3 & p = mesh.vertices[mesh.indices[triangle * 3 + corner]].position;

                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    low[axis] = std::min(low[axis], p[axis]);
                    high[axis] = std::max(high[axis], p[axis]);
                }
            }
        }

        middles.push_back({ (low[0] + high[0]) * 0.5f, (low[1] + high[1]) * 0.5f, (low[2] + high[2]) * 0.5f });
    }

    std::vector<std::uint16_t> indices;

    for (std::size_t eye = 0; eye < islands.size(); ++eye)
    {
        if (islands[eye].size() == 1)
        {
            continue;
        }

        // The islands by distance from the eye's centre: itself, its origin, its focus.
        std::array<std::size_t, 3> order = { 0, 1, 2 };
        std::array<float, 3> distance = {};

        for (std::size_t other = 0; other < 3; ++other)
        {
            const Vec3 way = sub(middles[other], middles[eye]);
            distance[other] = std::sqrt(dot(way, way));
        }

        std::stable_sort(order.begin(), order.end(), [&distance](std::size_t a, std::size_t b)
                         {
                             return distance[a] < distance[b];
                         });

        const std::size_t originIsland = order[1];
        const Vec3 origin = middles[originIsland];
        Vec3 dir = sub(middles[order[2]], origin);
        normalize(dir);

        const std::size_t mark = islands[originIsland][0];
        const Vec3 & p1 = mesh.vertices[mesh.indices[mark * 3 + 0]].position;
        const Vec3 & p2 = mesh.vertices[mesh.indices[mark * 3 + 1]].position;
        const Vec3 & p3 = mesh.vertices[mesh.indices[mark * 3 + 2]].position;
        Vec3 v1 = sub(p2, p1);
        normalize(v1);
        Vec3 v2 = sub(p3, p1);
        normalize(v2);

        // The projection: the origin triangle's normal, and across it and the way to the focus.
        std::array<Vec3, 2> texVec;
        texVec[0] = cross(v1, v2);
        texVec[1] = cross(texVec[0], dir);

        for (Vec3 & axis : texVec)
        {
            const float along = dot(axis, dir);
            axis = { axis[0] - dir[0] * along, axis[1] - dir[1] * along, axis[2] - dir[2] * along };
            normalize(axis);
        }

        for (const std::size_t triangle : islands[eye])
        {
            for (std::size_t corner = 0; corner < 3; ++corner)
            {
                const std::uint16_t index = mesh.indices[triangle * 3 + corner];
                Md5Vertex & vertex = mesh.vertices[index];
                const Vec3 local = sub(vertex.position, origin);
                vertex.uv = { 0.5f + dot(local, texVec[0]), 0.5f + dot(local, texVec[1]) };
                indices.push_back(index);
            }
        }
    }

    mesh.indices = std::move(indices);
    mesh.eyeball = true;
    return true;
}

} // namespace assets
