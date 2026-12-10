// ================================================================================================
// File: anim_tests.cpp
// Brief: Cook synthetic md5 animations into D3AN quantized animations and hold them to the original:
// every frame's joints decoded by the target's decoder within the quantization's tolerance (rotations
// through w = 0, a rotation of one animated component, a root travelling too far for 16 bits), bounds
// that hold every frame's, and the target's validator refusing tampered files.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/anim.h"
#include "assets/md5.h"
#include "ps2/fnv.h"
#include "ps2/game/anim_format.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{

using namespace assets;
namespace anim = ps2::game::anim;

bool Check(bool passed, const char * name)
{
    if (!passed)
    {
        std::fprintf(stderr, "Anim tests failed: %s\n", name);
    }

    return passed;
}

std::array<float, 4> AxisAngle(float x, float y, float z, float degrees)
{
    const float half = degrees * 3.14159265f / 360.0f;
    const float length = std::sqrt(x * x + y * y + z * z);
    const float s = std::sin(half) / length;
    std::array<float, 4> q = { x * s, y * s, z * s, std::cos(half) };

    // id's frames keep w >= 0.
    if (q[3] < 0.0f)
    {
        for (float & value : q)
        {
            value = -value;
        }
    }

    return q;
}

// A chain of four joints over 'frames' frames at 24 Hz: the root travelling 'rootTravel' units along x
// (all three translation axes animated, y constant), joint 1 turning a full circle about a tilted axis
// (through w = 0), joint 2 turning only about z (one animated component, x and y from the base frame),
// joint 3 still.
Md5Anim Chain(int frames, float rootTravel)
{
    Md5Anim result;
    result.frames = frames;
    result.frameRate = 24;
    result.animLength = ((frames - 1) * 1000 + 23) / 24;
    const int bits[4] = { 0x07, 0x38, 0x20, 0x00 };

    for (int joint = 0; joint < 4; ++joint)
    {
        Md5AnimJoint info;
        info.name = "joint" + std::to_string(joint);
        info.parent = joint - 1;
        info.animBits = bits[joint];
        info.firstComponent = result.animatedComponents;
        result.animatedComponents += (bits[joint] & 1) + ((bits[joint] >> 1) & 1) + ((bits[joint] >> 2) & 1) + ((bits[joint] >> 3) & 1) +
                                     ((bits[joint] >> 4) & 1) + ((bits[joint] >> 5) & 1);
        result.joints.push_back(info);

        Md5JointQuat base;
        base.t = { joint == 0 ? 0.0f : 10.0f, 0.0f, 0.0f };
        base.q = joint == 2 ? AxisAngle(1.0f, 1.0f, 0.0f, 20.0f) : std::array<float, 4>{ 0.0f, 0.0f, 0.0f, 1.0f };
        result.baseFrame.push_back(base);
    }

    for (int frame = 0; frame < frames; ++frame)
    {
        const float f = static_cast<float>(frame) / static_cast<float>(frames - 1);

        // Root: tx, ty (constant), tz.
        result.components.push_back(rootTravel * f);
        result.components.push_back(3.0f);
        result.components.push_back(5.0f * std::sin(6.2831853f * f));

        // Joint 1: qx, qy, qz of a turn about a tilted axis through 360 degrees.
        const std::array<float, 4> turn = AxisAngle(0.3f, 0.5f, 0.8f, 360.0f * f);
        result.components.push_back(turn[0]);
        result.components.push_back(turn[1]);
        result.components.push_back(turn[2]);

        // Joint 2: qz only.
        result.components.push_back(0.4f * std::sin(6.2831853f * f));

        std::array<float, 6> bounds = { -20.0f + rootTravel * f, -15.0f, -12.0f, 25.0f + rootTravel * f, 15.0f, 30.0f + 2.0f * f };
        result.bounds.push_back(bounds);
    }

    result.totalDelta = { rootTravel, 0.0f, 0.0f };
    return result;
}

// The largest difference between two parent-relative joints over every frame: rotations as the angle
// between them (q and -q equal), translations as distances.
void LocalError(const Md5Anim & source, const DecodedAnim & decoded, float & degrees, float & units)
{
    degrees = 0.0f;
    units = 0.0f;
    std::vector<Md5JointQuat> exact;

    for (int frame = 0; frame < source.frames; ++frame)
    {
        Md5DecodeFrame(source, source.components, frame, exact);

        for (std::size_t joint = 0; joint < exact.size(); ++joint)
        {
            const Md5JointQuat & a = exact[joint];
            const Md5JointQuat & b = decoded.joints[static_cast<std::size_t>(frame)][joint];
            // The angle between them from the chord of the nearer sign, in double: an acos of a float dot
            // bottoms out near 0.03 degrees.
            double same = 0.0;
            double opposite = 0.0;

            for (std::size_t axis = 0; axis < 4; ++axis)
            {
                const double x = static_cast<double>(a.q[axis]);
                const double y = static_cast<double>(b.q[axis]);
                same += (x - y) * (x - y);
                opposite += (x + y) * (x + y);
            }

            const double chord = std::sqrt(std::min(same, opposite));
            degrees = std::max(degrees, static_cast<float>(4.0 * std::asin(std::min(1.0, chord * 0.5)) * 57.29577951308232));
            const float dx = a.t[0] - b.t[0];
            const float dy = a.t[1] - b.t[1];
            const float dz = a.t[2] - b.t[2];
            units = std::max(units, std::sqrt(dx * dx + dy * dy + dz * dz));
        }
    }
}

bool TestRoundTrip()
{
    bool passed = true;
    const Md5Anim source = Chain(61, 120.0f);
    std::vector<std::uint8_t> file;
    AnimCookStats stats;
    std::string error;

    if (!Check(CookAnim(source, file, stats, error), "cooks a chain"))
    {
        std::fprintf(stderr, "  %s\n", error.c_str());
        return false;
    }

    DecodedAnim decoded;
    passed &= Check(ReadAnim(file, decoded, error) && decoded.frames == 61, "reads it back");

    float degrees = 0.0f;
    float units = 0.0f;
    LocalError(source, decoded, degrees, units);

    // 16-bit smallest three: about 0.002 degrees a component; translations within half a step of a
    // 120-unit range (0.001).
    passed &= Check(degrees < 0.01f, "rotations within 0.01 degrees, through w = 0");
    passed &= Check(units < 0.002f, "translations within half a step");
    passed &= Check(stats.positionError < 0.01f && stats.rotationDegrees < 0.02f, "model-space errors within the tolerance");
    passed &= Check(stats.rotatingJoints == 2 && stats.channels == 3 && stats.floatChannels == 0, "two rotating joints, three quantized channels");
    passed &= Check(stats.fileBytes < stats.floatBytes + 600U, "smaller frames than id's floats");
    passed &= Check(stats.boundsError < 0.01f, "bounds within a step of id's, outward");

    // Joint 2's rotation keeps its base frame's x and y as id's decode does.
    std::vector<Md5JointQuat> exact;
    Md5DecodeFrame(source, source.components, 30, exact);
    passed &= Check(std::fabs(decoded.joints[30][2].q[0] - exact[2].q[0]) < 1e-4f && std::fabs(decoded.joints[30][2].q[1] - exact[2].q[1]) < 1e-4f,
                    "one animated component keeps the base frame's others");

    // Every decoded w is non-negative, as id's CalcW leaves it.
    bool positive = true;

    for (const std::vector<Md5JointQuat> & frame : decoded.joints)
    {
        for (const Md5JointQuat & joint : frame)
        {
            positive = positive && joint.q[3] >= 0.0f;
        }
    }

    passed &= Check(positive, "decoded rotations keep w >= 0");
    return passed;
}

bool TestWideChannelKeepsFloats()
{
    bool passed = true;
    const Md5Anim source = Chain(25, 20000.0f);
    std::vector<std::uint8_t> file;
    AnimCookStats stats;
    std::string error;
    passed &= Check(CookAnim(source, file, stats, error), "cooks a far-travelling root");
    passed &= Check(stats.floatChannels == 1, "a channel too wide for 16 bits keeps its floats");

    DecodedAnim decoded;
    float degrees = 0.0f;
    float units = 0.0f;
    passed &= Check(ReadAnim(file, decoded, error), "reads the far root back");
    LocalError(source, decoded, degrees, units);
    passed &= Check(units < 0.002f, "the float channel is exact and the others within a step");
    return passed;
}

// Flips the low bit of byte 'at' of 'bytes'.
void Flip(std::vector<std::uint8_t> & bytes, std::size_t at)
{
    if (at < bytes.size())
    {
        bytes[at] = static_cast<std::uint8_t>(bytes[at] ^ 1U);
    }
}

bool TestRefusals()
{
    bool passed = true;
    const Md5Anim source = Chain(13, 40.0f);
    std::vector<std::uint8_t> file;
    AnimCookStats stats;
    std::string error;
    passed &= Check(CookAnim(source, file, stats, error), "cooks the refusal fixture");

    anim::Head head;
    const auto size = static_cast<std::uint32_t>(file.size());
    passed &= Check(anim::ValidateHead(file.data(), size, size, head) == nullptr, "the fixture validates");
    const std::uint32_t headBytes = head.headBytes;

    std::vector<std::uint8_t> tampered = file;
    Flip(tampered, anim::kHeaderBytes + 50);
    passed &= Check(anim::ValidateHead(tampered.data(), size, size, head) != nullptr, "a tampered head is refused");

    tampered = file;
    Flip(tampered, tampered.size() - 1);
    passed &= Check(anim::ValidateHead(tampered.data(), size, size, head) == nullptr &&
                        !anim::CheckTail(head, tampered.data() + head.headBytes, size - head.headBytes),
                    "a tampered tail fails its checksum");

    passed &= Check(anim::ValidateHead(file.data(), size, size + 4U, head) != nullptr, "a file of another length is refused");

    tampered = file;
    Flip(tampered, 5);
    passed &= Check(anim::ValidateHead(tampered.data(), size, size, head) != nullptr, "another version is refused");

    // A joint record whose rotation slot is out of order, its checksum made good: the tables are checked
    // beyond the checksum.
    tampered = file;
    Flip(tampered, anim::kHeaderBytes + anim::kVectorBytes + 16U * 1U + 10U);
    const std::uint32_t fnv = ps2::Fnv1a32(tampered.data() + anim::kHeaderBytes, headBytes - anim::kHeaderBytes);

    for (std::size_t index = 0; index < 4 && 56U + index < tampered.size(); ++index)
    {
        tampered[56U + index] = static_cast<std::uint8_t>(fnv >> (8U * index));
    }
    passed &= Check(anim::ValidateHead(tampered.data(), size, size, head) != nullptr, "an out-of-order rotation slot is refused");
    return passed;
}

} // namespace

int main()
{
    bool passed = TestRoundTrip();
    passed &= TestWideChannelKeepsFloats();
    passed &= TestRefusals();

    if (!passed)
    {
        return 1;
    }

    std::printf("Anim tests passed\n");
    return 0;
}
