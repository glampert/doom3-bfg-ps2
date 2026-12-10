// ================================================================================================
// File: anim_format.cpp
// Brief: Validate a cooked D3AN animation's head and decode its packed frames (see anim_format.h).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/game/anim_format.h"

#include "ps2/fnv.h"

#include <cmath>
#include <cstring>

namespace ps2::game::anim
{
namespace
{

std::uint32_t Word(const std::uint8_t * bytes)
{
    return static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8) | (static_cast<std::uint32_t>(bytes[2]) << 16) |
           (static_cast<std::uint32_t>(bytes[3]) << 24);
}

float Float(const std::uint8_t * bytes)
{
    float value = 0.0f;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

bool Finite(float value)
{
    return value == value && value - value == 0.0f;
}

template<typename T>
const T * Records(const std::uint8_t * bytes)
{
    return static_cast<const T *>(static_cast<const void *>(bytes));
}

// The joints: parents before their children, rotation slots and translation channels handed out in
// joint order, every name within the names.
const char * CheckJoints(const Head & head)
{
    std::uint32_t slot = 0;
    std::uint32_t channel = 0;

    for (std::uint32_t index = 0; index < head.joints; ++index)
    {
        const JointRecord & joint = head.jointRecords[index];
        const std::uint32_t bits = joint.animBits;

        if (joint.parent < -1 || joint.parent >= static_cast<std::int32_t>(index) || bits > (kTranslationBits | kRotationBits) ||
            joint.nameOffset >= head.nameBytes || joint.firstComponent > head.animatedComponents) [[unlikely]]
        {
            return "bad anim joint record";
        }

        const std::uint16_t expectedSlot = (bits & kRotationBits) != 0 ? static_cast<std::uint16_t>(slot) : kNone;
        const std::uint16_t expectedChannel = (bits & kTranslationBits) != 0 ? static_cast<std::uint16_t>(channel) : kNone;

        if (joint.rotationSlot != expectedSlot || joint.firstChannel != expectedChannel) [[unlikely]]
        {
            return "anim joint's slot or channels out of order";
        }

        slot += (bits & kRotationBits) != 0 ? 1U : 0U;
        channel += (bits & 1U) + ((bits >> 1) & 1U) + ((bits >> 2) & 1U);

        for (std::uint32_t axis = 0; axis < 8U; ++axis)
        {
            const float value = head.baseFrame[8U * index + axis];

            if (!Finite(value) || (axis == 7U && value != 0.0f)) [[unlikely]]
            {
                return "bad anim base frame";
            }
        }
    }

    if (slot != head.rotatingJoints || channel != head.channels) [[unlikely]]
    {
        return "anim joints disagree with the slot and channel counts";
    }

    return nullptr;
}

// The frame record's layout: the float channels, then the quantized ones, in channel order; then the
// quaternions and the largest axes.
const char * CheckChannels(Head & head)
{
    std::uint32_t floats = 0;

    for (std::uint32_t index = 0; index < head.channels; ++index)
    {
        floats += head.channelRecords[index].kind == ChannelKind::Float ? 1U : 0U;
    }

    std::uint32_t floatOffset = 0;
    std::uint32_t quantizedOffset = 4U * floats;

    for (std::uint32_t index = 0; index < head.channels; ++index)
    {
        const ChannelRecord & channel = head.channelRecords[index];

        if (channel.kind == ChannelKind::Float)
        {
            if (channel.offset != floatOffset || channel.minimum != 0.0f || channel.step != 0.0f) [[unlikely]]
            {
                return "bad anim float channel";
            }

            floatOffset += 4U;
        }
        else
        {
            if (channel.kind != ChannelKind::Quantized || channel.offset != quantizedOffset || !Finite(channel.minimum) || !Finite(channel.step) ||
                channel.step < 0.0f || channel.step > kMaxTranslationStep) [[unlikely]]
            {
                return "bad anim channel";
            }

            quantizedOffset += 2U;
        }
    }

    head.rotationOffset = quantizedOffset;
    head.largestOffset = quantizedOffset + 6U * head.rotatingJoints;
    const std::uint32_t used = head.largestOffset + (head.rotatingJoints + 3U) / 4U;

    if (head.frameBytes != ((used + 3U) & ~3U) || head.frameBytes == 0) [[unlikely]]
    {
        return "anim frame record size disagrees with its channels";
    }

    return nullptr;
}

} // namespace

PS2_COLD_FUNC const char * ValidateHead(const std::uint8_t * file, std::uint32_t bytes, std::uint32_t fileBytes, Head & output)
{
    output = {};

    if (bytes < kHeaderBytes + kVectorBytes || (reinterpret_cast<std::uintptr_t>(file) & 15U) != 0 || fileBytes > kMaxFileBytes) [[unlikely]]
    {
        return "truncated, oversized or misaligned anim file";
    }

    if (Word(file) != kMagic || Word(file + 4) != kVersion || Word(file + 8) != kConverterVersion || Word(file + 12) != fileBytes ||
        Word(file + 60) != 0) [[unlikely]]
    {
        return "not a version 1 anim file of this size";
    }

    Head head;
    head.frames = Word(file + 16);
    head.frameRate = Word(file + 20);
    head.animLength = Word(file + 24);
    head.joints = Word(file + 28);
    head.animatedComponents = Word(file + 32);
    head.rotatingJoints = Word(file + 36);
    head.channels = Word(file + 40);
    head.frameBytes = Word(file + 44);
    head.headBytes = Word(file + 48);
    head.tailFnv = Word(file + 52);
    head.fileBytes = fileBytes;

    if (head.frames == 0 || head.frames > kMaxFrames || head.frameRate == 0 || head.joints == 0 || head.joints > kMaxJoints ||
        head.rotatingJoints > head.joints || head.channels > 3U * head.joints || head.animatedComponents > 6U * head.joints ||
        head.animLength != ((head.frames - 1U) * 1000U + head.frameRate - 1U) / head.frameRate) [[unlikely]]
    {
        return "bad anim counts";
    }

    const std::uint32_t jointsOffset = kHeaderBytes + kVectorBytes;
    const std::uint32_t baseOffset = jointsOffset + 16U * head.joints;
    const std::uint32_t channelsOffset = baseOffset + 32U * head.joints;
    const std::uint32_t namesOffset = channelsOffset + 12U * head.channels;

    if (head.headBytes % 16U != 0 || head.headBytes <= namesOffset || head.headBytes > bytes || head.headBytes > fileBytes) [[unlikely]]
    {
        return "anim head out of range";
    }

    if (Fnv1a32(file + kHeaderBytes, head.headBytes - kHeaderBytes) != Word(file + 56)) [[unlikely]]
    {
        return "anim head checksum mismatch";
    }

    const std::uint64_t tail = static_cast<std::uint64_t>(BoundsBytes(head.frames)) + static_cast<std::uint64_t>(head.frames) * head.frameBytes;

    if (static_cast<std::uint64_t>(head.headBytes) + tail != fileBytes) [[unlikely]]
    {
        return "anim tail size disagrees with its frames";
    }

    head.framesOffset = head.headBytes + BoundsBytes(head.frames);

    for (std::uint32_t axis = 0; axis < 3U; ++axis)
    {
        head.delta[axis] = Float(file + kHeaderBytes + 4U * axis);
        head.boundsMinimum[axis] = Float(file + kHeaderBytes + 12U + 4U * axis);
        head.boundsStep[axis] = Float(file + kHeaderBytes + 24U + 4U * axis);

        if (!Finite(head.delta[axis]) || !Finite(head.boundsMinimum[axis]) || !Finite(head.boundsStep[axis]) || head.boundsStep[axis] < 0.0f ||
            Word(file + kHeaderBytes + 36U + 4U * axis) != 0) [[unlikely]]
        {
            return "bad anim vectors";
        }
    }

    head.jointRecords = Records<JointRecord>(file + jointsOffset);
    head.baseFrame = Records<float>(file + baseOffset);
    head.channelRecords = Records<ChannelRecord>(file + channelsOffset);
    head.names = static_cast<const char *>(static_cast<const void *>(file + namesOffset));
    head.nameBytes = head.headBytes - namesOffset;

    if (head.names[head.nameBytes - 1U] != '\0') [[unlikely]]
    {
        return "unterminated anim joint names";
    }

    if (const char * error = CheckJoints(head)) [[unlikely]]
    {
        return error;
    }

    if (const char * error = CheckChannels(head)) [[unlikely]]
    {
        return error;
    }

    output = head;
    return nullptr;
}

PS2_COLD_FUNC bool CheckTail(const Head & head, const std::uint8_t * tail, std::uint32_t bytes)
{
    return bytes == head.fileBytes - head.headBytes && Fnv1a32(tail, bytes) == head.tailFnv;
}

void DecodeJoint(const Head & head, const std::uint8_t * record, std::uint32_t joint, float * q, float * t)
{
    const JointRecord & info = head.jointRecords[joint];

    if (info.firstChannel != kNone)
    {
        const ChannelRecord * channel = head.channelRecords + info.firstChannel;

        for (std::uint32_t axis = 0; axis < 3U; ++axis)
        {
            if ((info.animBits & (1U << axis)) == 0)
            {
                continue;
            }

            const std::uint8_t * const value = record + channel->offset;

            if (channel->kind == ChannelKind::Float)
            {
                t[axis] = Float(value);
            }
            else
            {
                const std::uint32_t steps = static_cast<std::uint32_t>(value[0]) | (static_cast<std::uint32_t>(value[1]) << 8);
                t[axis] = channel->minimum + channel->step * static_cast<float>(steps);
            }

            ++channel;
        }
    }

    if (info.rotationSlot != kNone)
    {
        const std::uint32_t slot = info.rotationSlot;
        const std::uint8_t * const kept = record + head.rotationOffset + 6U * slot;
        const std::uint32_t largest = (record[head.largestOffset + slot / 4U] >> (2U * (slot & 3U))) & 3U;
        float sum = 0.0f;
        std::uint32_t next = 0;

        for (std::uint32_t axis = 0; axis < 4U; ++axis)
        {
            if (axis == largest)
            {
                continue;
            }

            const std::int16_t steps = static_cast<std::int16_t>(static_cast<std::uint16_t>(kept[2U * next] | (kept[2U * next + 1U] << 8)));
            const float value = static_cast<float>(steps) * kRotationScale;
            q[axis] = value;
            sum += value * value;
            ++next;
        }

        const float rest = 1.0f - sum;
        q[largest] = rest > 0.0f ? std::sqrt(rest) : 0.0f;

        // id's frames keep w >= 0 (idQuat::CalcW): q and -q are the same rotation.
        if (q[3] < 0.0f)
        {
            q[0] = -q[0];
            q[1] = -q[1];
            q[2] = -q[2];
            q[3] = -q[3];
        }
    }
}

void DecodeBounds(const Head & head, const std::uint8_t * bounds, std::uint32_t frame, float * minimum, float * maximum)
{
    const std::uint8_t * const entry = bounds + 12U * frame;

    for (std::uint32_t axis = 0; axis < 3U; ++axis)
    {
        const std::uint32_t low = static_cast<std::uint32_t>(entry[2U * axis]) | (static_cast<std::uint32_t>(entry[2U * axis + 1U]) << 8);
        const std::uint32_t high = static_cast<std::uint32_t>(entry[6U + 2U * axis]) | (static_cast<std::uint32_t>(entry[7U + 2U * axis]) << 8);
        minimum[axis] = head.boundsMinimum[axis] + head.boundsStep[axis] * static_cast<float>(low);
        maximum[axis] = head.boundsMinimum[axis] + head.boundsStep[axis] * static_cast<float>(high);
    }
}

} // namespace ps2::game::anim
