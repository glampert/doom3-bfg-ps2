// ================================================================================================
// File: anim.cpp
// Brief: Cook a retail md5 animation into a D3AN quantized animation and read one back (see anim.h): each
// rotating joint's quaternion as its smallest three components at 16 bits, each animated translation
// channel at 16 bits over its range (or as a float when that range is too wide), the bounds at 16 bits
// rounded outward. The target's own validator and decoder check and measure what is written.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/anim.h"

#include "ps2/fnv.h"
#include "ps2/game/anim_format.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace assets
{
namespace
{

namespace anim = ps2::game::anim;

static constexpr std::uint32_t kMaxSteps = 65535;

void PutWord(std::vector<std::uint8_t> & out, std::uint32_t value)
{
    for (std::uint32_t shift = 0; shift < 32U; shift += 8U)
    {
        out.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

void PutHalf(std::vector<std::uint8_t> & out, std::uint32_t value)
{
    out.push_back(static_cast<std::uint8_t>(value));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
}

void PutFloat(std::vector<std::uint8_t> & out, float value)
{
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    PutWord(out, bits);
}

void SetWord(std::vector<std::uint8_t> & out, std::size_t at, std::uint32_t value)
{
    for (std::size_t index = 0; index < 4; ++index)
    {
        out[at + index] = static_cast<std::uint8_t>(value >> (8U * index));
    }
}

void PadTo(std::vector<std::uint8_t> & out, std::size_t alignment)
{
    while (out.size() % alignment != 0)
    {
        out.push_back(0);
    }
}

// A value's steps over 'minimum' and 'step', rounded down or up so the decoded value never crosses it.
std::uint32_t Steps(float value, float minimum, float step, bool up)
{
    if (step <= 0.0f)
    {
        return 0;
    }

    const float exact = (value - minimum) / step;
    std::int64_t steps = static_cast<std::int64_t>(up ? std::ceil(exact) : std::floor(exact));
    steps = std::clamp<std::int64_t>(steps, 0, kMaxSteps);

    while (!up && steps > 0 && minimum + step * static_cast<float>(steps) > value)
    {
        --steps;
    }

    while (up && steps < kMaxSteps && minimum + step * static_cast<float>(steps) < value)
    {
        ++steps;
    }

    return static_cast<std::uint32_t>(steps);
}

// A translation channel: its joint, axis, range and kind.
struct Channel
{
    std::size_t joint;
    std::size_t axis;
    float minimum;
    float step;
    bool isFloat;
    std::uint32_t offset;
};

// The parent-relative joints of every frame of a decoded file, starting from the base frame.
bool DecodeAll(const std::vector<std::uint8_t> & file, DecodedAnim & output, std::string & error)
{
    anim::Head head;

    if (const char * refused = anim::ValidateHead(file.data(), static_cast<std::uint32_t>(file.size()), static_cast<std::uint32_t>(file.size()), head))
    {
        error = refused;
        return false;
    }

    if (!anim::CheckTail(head, file.data() + head.headBytes, static_cast<std::uint32_t>(file.size()) - head.headBytes))
    {
        error = "anim tail checksum mismatch";
        return false;
    }

    output = {};
    output.frames = static_cast<int>(head.frames);
    output.joints.resize(head.frames);
    output.bounds.resize(head.frames);

    for (std::uint32_t frame = 0; frame < head.frames; ++frame)
    {
        std::vector<Md5JointQuat> & joints = output.joints[frame];
        joints.resize(head.joints);
        const std::uint8_t * const record = file.data() + head.framesOffset + static_cast<std::size_t>(frame) * head.frameBytes;

        for (std::uint32_t joint = 0; joint < head.joints; ++joint)
        {
            for (std::size_t axis = 0; axis < 4; ++axis)
            {
                joints[joint].q[axis] = head.baseFrame[8U * joint + axis];
            }

            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                joints[joint].t[axis] = head.baseFrame[8U * joint + 4U + axis];
            }

            anim::DecodeJoint(head, record, joint, joints[joint].q.data(), joints[joint].t.data());
        }

        anim::DecodeBounds(head, file.data() + head.headBytes, frame, output.bounds[frame].data(), output.bounds[frame].data() + 3);
    }

    return true;
}

} // namespace

bool CookAnim(const Md5Anim & source, std::vector<std::uint8_t> & file, AnimCookStats & stats, std::string & error)
{
    file.clear();
    stats = {};
    const std::size_t jointCount = source.joints.size();
    const std::size_t frames = static_cast<std::size_t>(source.frames);

    if (frames == 0 || frames > anim::kMaxFrames || jointCount == 0 || jointCount > anim::kMaxJoints || source.frameRate <= 0 ||
        source.bounds.size() < frames || source.baseFrame.size() != jointCount ||
        source.animLength != ((source.frames - 1) * 1000 + source.frameRate - 1) / source.frameRate)
    {
        error = "an anim the D3AN format cannot hold";
        return false;
    }

    // id's own frames: every joint's parent-relative rotation and translation, w rebuilt.
    std::vector<std::vector<Md5JointQuat> > exact(frames);

    for (std::size_t frame = 0; frame < frames; ++frame)
    {
        Md5DecodeFrame(source, source.components, static_cast<int>(frame), exact[frame]);
    }

    // The channels and rotation slots, in joint order.
    std::vector<Channel> channels;
    std::vector<std::size_t> rotating;

    for (std::size_t joint = 0; joint < jointCount; ++joint)
    {
        const int bits = source.joints[joint].animBits;

        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            if ((bits & (1 << axis)) == 0)
            {
                continue;
            }

            float low = std::numeric_limits<float>::max();
            float high = -std::numeric_limits<float>::max();

            for (std::size_t frame = 0; frame < frames; ++frame)
            {
                low = std::min(low, exact[frame][joint].t[axis]);
                high = std::max(high, exact[frame][joint].t[axis]);
            }

            const float step = (high - low) / static_cast<float>(kMaxSteps);
            const bool isFloat = step > anim::kMaxTranslationStep;
            channels.push_back({ joint, axis, isFloat ? 0.0f : low, isFloat ? 0.0f : step, isFloat, 0 });
        }

        if ((bits & static_cast<int>(anim::kRotationBits)) != 0)
        {
            rotating.push_back(joint);
        }
    }

    // The frame record: float channels, then quantized ones, the quaternions, the largest axes.
    std::uint32_t offset = 0;

    for (Channel & channel : channels)
    {
        if (channel.isFloat)
        {
            channel.offset = offset;
            offset += 4U;
            ++stats.floatChannels;
        }
    }

    for (Channel & channel : channels)
    {
        if (!channel.isFloat)
        {
            channel.offset = offset;
            offset += 2U;
        }
    }

    const std::uint32_t rotationOffset = offset;
    const std::uint32_t largestOffset = rotationOffset + 6U * static_cast<std::uint32_t>(rotating.size());
    const std::uint32_t frameBytes = (largestOffset + (static_cast<std::uint32_t>(rotating.size()) + 3U) / 4U + 3U) & ~3U;

    // The bounds' range, with a step that leaves headroom for rounding outward.
    float boundsMinimum[3];
    float boundsStep[3];

    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        float low = std::numeric_limits<float>::max();
        float high = -std::numeric_limits<float>::max();

        for (std::size_t frame = 0; frame < frames; ++frame)
        {
            low = std::min(low, source.bounds[frame][axis]);
            high = std::max(high, source.bounds[frame][3 + axis]);
        }

        boundsMinimum[axis] = low;
        boundsStep[axis] = high > low ? (high - low) / static_cast<float>(kMaxSteps - 1U) : 0.0f;
    }

    // The head.
    std::vector<std::uint8_t> & out = file;
    out.assign(anim::kHeaderBytes, 0);

    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        PutFloat(out, source.totalDelta[axis]);
    }

    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        PutFloat(out, boundsMinimum[axis]);
    }

    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        PutFloat(out, boundsStep[axis]);
    }

    out.resize(out.size() + 12U, 0);

    std::string names;
    std::size_t nextChannel = 0;
    std::size_t nextSlot = 0;

    for (std::size_t joint = 0; joint < jointCount; ++joint)
    {
        const Md5AnimJoint & info = source.joints[joint];
        const int translations = (info.animBits & 1) + ((info.animBits >> 1) & 1) + ((info.animBits >> 2) & 1);
        PutWord(out, static_cast<std::uint32_t>(names.size()));
        PutWord(out, static_cast<std::uint32_t>(info.parent));
        PutHalf(out, static_cast<std::uint32_t>(info.animBits));
        PutHalf(out, (info.animBits & static_cast<int>(anim::kRotationBits)) != 0 ? static_cast<std::uint32_t>(nextSlot++) : anim::kNone);
        PutHalf(out, translations != 0 ? static_cast<std::uint32_t>(nextChannel) : anim::kNone);
        PutHalf(out, static_cast<std::uint32_t>(info.firstComponent));
        nextChannel += static_cast<std::size_t>(translations);
        names += info.name;
        names += '\0';
    }

    for (std::size_t joint = 0; joint < jointCount; ++joint)
    {
        for (float value : source.baseFrame[joint].q)
        {
            PutFloat(out, value);
        }

        for (float value : source.baseFrame[joint].t)
        {
            PutFloat(out, value);
        }

        PutFloat(out, 0.0f);
    }

    for (const Channel & channel : channels)
    {
        PutFloat(out, channel.minimum);
        PutFloat(out, channel.step);
        PutHalf(out, channel.offset);
        PutHalf(out, channel.isFloat ? static_cast<std::uint32_t>(anim::ChannelKind::Float) : static_cast<std::uint32_t>(anim::ChannelKind::Quantized));
    }

    out.insert(out.end(), names.begin(), names.end());
    PadTo(out, 16);
    const std::size_t headBytes = out.size();

    // The tail: the bounds, then the frame records.
    for (std::size_t frame = 0; frame < frames; ++frame)
    {
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            PutHalf(out, Steps(source.bounds[frame][axis], boundsMinimum[axis], boundsStep[axis], false));
        }

        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            PutHalf(out, Steps(source.bounds[frame][3 + axis], boundsMinimum[axis], boundsStep[axis], true));
        }
    }

    PadTo(out, 16);

    for (std::size_t frame = 0; frame < frames; ++frame)
    {
        const std::size_t record = out.size();
        out.resize(record + frameBytes, 0);

        for (const Channel & channel : channels)
        {
            const float value = exact[frame][channel.joint].t[channel.axis];

            if (channel.isFloat)
            {
                std::memcpy(out.data() + record + channel.offset, &value, sizeof(value));
            }
            else
            {
                const std::uint32_t steps = channel.step > 0.0f ? static_cast<std::uint32_t>(std::lround((value - channel.minimum) / channel.step)) : 0U;
                const std::uint32_t clamped = std::min(steps, kMaxSteps);
                out[record + channel.offset] = static_cast<std::uint8_t>(clamped);
                out[record + channel.offset + 1U] = static_cast<std::uint8_t>(clamped >> 8);
            }
        }

        for (std::size_t slot = 0; slot < rotating.size(); ++slot)
        {
            const std::array<float, 4> & q = exact[frame][rotating[slot]].q;
            std::size_t largest = 0;

            for (std::size_t axis = 1; axis < 4; ++axis)
            {
                largest = std::fabs(q[axis]) > std::fabs(q[largest]) ? axis : largest;
            }

            const float sign = q[largest] < 0.0f ? -1.0f : 1.0f;
            std::size_t next = 0;

            for (std::size_t axis = 0; axis < 4; ++axis)
            {
                if (axis == largest)
                {
                    continue;
                }

                const long steps = std::clamp(std::lround(q[axis] * sign / anim::kRotationScale), -32767L, 32767L);
                const std::uint16_t bits = static_cast<std::uint16_t>(static_cast<std::int16_t>(steps));
                out[record + rotationOffset + 6U * slot + 2U * next] = static_cast<std::uint8_t>(bits);
                out[record + rotationOffset + 6U * slot + 2U * next + 1U] = static_cast<std::uint8_t>(bits >> 8);
                ++next;
            }

            out[record + largestOffset + slot / 4U] = static_cast<std::uint8_t>(out[record + largestOffset + slot / 4U] | (largest << (2U * (slot & 3U))));
        }
    }

    // The header, with the checksums.
    SetWord(out, 0, anim::kMagic);
    SetWord(out, 4, anim::kVersion);
    SetWord(out, 8, anim::kConverterVersion);
    SetWord(out, 12, static_cast<std::uint32_t>(out.size()));
    SetWord(out, 16, static_cast<std::uint32_t>(frames));
    SetWord(out, 20, static_cast<std::uint32_t>(source.frameRate));
    SetWord(out, 24, static_cast<std::uint32_t>(source.animLength));
    SetWord(out, 28, static_cast<std::uint32_t>(jointCount));
    SetWord(out, 32, static_cast<std::uint32_t>(source.animatedComponents));
    SetWord(out, 36, static_cast<std::uint32_t>(rotating.size()));
    SetWord(out, 40, static_cast<std::uint32_t>(channels.size()));
    SetWord(out, 44, frameBytes);
    SetWord(out, 48, static_cast<std::uint32_t>(headBytes));
    SetWord(out, 52, ps2::Fnv1a32(out.data() + headBytes, out.size() - headBytes));
    SetWord(out, 56, ps2::Fnv1a32(out.data() + anim::kHeaderBytes, headBytes - anim::kHeaderBytes));

    // What it lost, decoded by the target's own decoder, in model space.
    DecodedAnim decoded;

    if (!DecodeAll(out, decoded, error))
    {
        error = "the cooked anim does not validate: " + error;
        return false;
    }

    std::vector<int> parents;

    for (const Md5AnimJoint & joint : source.joints)
    {
        parents.push_back(joint.parent);
    }

    std::vector<Md5JointMat> original;
    std::vector<Md5JointMat> altered;

    for (std::size_t frame = 0; frame < frames; ++frame)
    {
        Md5ModelSpace(parents, exact[frame], original);
        Md5ModelSpace(parents, decoded.joints[frame], altered);
        const Md5AnimError frameError = Md5PoseError(original, altered);
        stats.positionError = std::max(stats.positionError, frameError.position);
        stats.rotationDegrees = std::max(stats.rotationDegrees, frameError.rotationDegrees);

        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const float lower = source.bounds[frame][axis] - decoded.bounds[frame][axis];
            const float upper = decoded.bounds[frame][3 + axis] - source.bounds[frame][3 + axis];

            if (lower < 0.0f || upper < 0.0f)
            {
                error = "the cooked bounds do not hold a frame's";
                return false;
            }

            stats.boundsError = std::max(stats.boundsError, std::max(lower, upper));
        }
    }

    stats.fileBytes = out.size();
    stats.floatBytes = frames * (static_cast<std::size_t>(source.animatedComponents) * 4U + 24U);
    stats.rotatingJoints = rotating.size();
    stats.channels = channels.size();
    return true;
}

bool ReadAnim(std::span<const std::uint8_t> file, DecodedAnim & output, std::string & error)
{
    // The validator wants a 16-byte aligned copy.
    std::vector<std::uint8_t> copy(file.begin(), file.end());
    return DecodeAll(copy, output, error);
}

} // namespace assets
