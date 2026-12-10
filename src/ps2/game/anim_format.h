// ================================================================================================
// File: anim_format.h
// Brief: A cooked D3AN md5 animation: id's .bmd5anim quantized at cook time (docs/plans/ENTITY_RENDERING.md,
// E4), about half its bytes, read in two parts: the head (the header, the joints, the base frame and the
// decode tables) at load, validated whole, and the tail (each frame's bounds and its packed record) on
// first use, which idMD5Anim decodes joint by joint as it samples. A malformed head is refused at load.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"

#include <cstdint>

namespace ps2::game::anim
{

// The layout is written by src/tools/assets/anim.cpp.
//
// Header (64 bytes): u32 magic 'D3AN', version, converter version, file bytes, frames, frame rate,
// animation length (ms), joints, id's animated components, rotating joints, translation channels, frame
// record bytes, head bytes, the tail's FNV-1a, the head body's FNV-1a, 0.
//
// Head body: the movement delta, the bounds' minimum and step (3 floats each, then 3 zero floats); the
// joints (JointRecord); the base frame (8 floats a joint: q, t, 0); the translation channels
// (ChannelRecord); the joints' names, NUL-terminated. Zero bytes pad it to 16.
//
// Tail, from the head's end: each frame's bounds (6 u16 over the bounds' minimum and step, rounded
// outward), padded to 16; then each frame's record, kFrameRecord bytes apart:
//   floats     the translation channels kept as floats (their step would exceed kMaxTranslationStep)
//   u16        the other translation channels, each over its channel's minimum and step
//   s16 x 3    each rotating joint's quaternion as its smallest three components (over kRotationRange,
//              in axis order x, y, z, w), the largest rebuilt as positive
//   2 bits     each rotating joint's largest axis, four a byte
//   padding    to a 4-byte boundary
static constexpr std::uint32_t kMagic = 0x4E413344; // 'D3AN'
static constexpr std::uint32_t kVersion = 1;
static constexpr std::uint32_t kConverterVersion = 1;
static constexpr std::uint32_t kHeaderBytes = 64;
static constexpr std::uint32_t kVectorBytes = 48;
static constexpr std::uint32_t kMaxJoints = 256;
static constexpr std::uint32_t kMaxFrames = 65535;
static constexpr std::uint32_t kMaxFileBytes = 16U * 1024U * 1024U;
static constexpr std::uint16_t kNone = 0xFFFF;

// id's animBits: the three translation axes, then the three rotation components.
static constexpr std::uint32_t kTranslationBits = 0x07;
static constexpr std::uint32_t kRotationBits = 0x38;

// The rotation components a quaternion keeps lie within +-1/sqrt(2); s16 spans that.
static constexpr float kRotationRange = 0.70710678f;
static constexpr float kRotationScale = kRotationRange / 32767.0f;

// A translation channel whose u16 step would exceed this keeps its floats (a cinematic root that
// travels thousands of units).
static constexpr float kMaxTranslationStep = 1.0f / 16.0f;

// Records exactly as the file holds them (little-endian, like the EE).
struct JointRecord
{
    std::uint32_t nameOffset;
    std::int32_t parent;          // -1 for the root, otherwise below the joint's index
    std::uint16_t animBits;       // id's
    std::uint16_t rotationSlot;   // its quaternion's slot, or kNone when no rotation component animates
    std::uint16_t firstChannel;   // its first translation channel (one an animated axis, in axis order), or kNone
    std::uint16_t firstComponent; // id's, kept for its readers
};

enum class ChannelKind : std::uint16_t
{
    Quantized,
    Float
};

struct ChannelRecord
{
    float minimum;
    float step;
    std::uint16_t offset; // in the frame record
    ChannelKind kind;
};

static_assert(sizeof(JointRecord) == 16, "D3AN joint record layout");
static_assert(sizeof(ChannelRecord) == 12, "D3AN channel record layout");

// A validated head: its counts, the tail's layout and its tables, pointing into the head.
struct Head
{
    std::uint32_t frames = 0;
    std::uint32_t frameRate = 0;
    std::uint32_t animLength = 0;
    std::uint32_t joints = 0;
    std::uint32_t animatedComponents = 0;
    std::uint32_t rotatingJoints = 0;
    std::uint32_t channels = 0;
    std::uint32_t frameBytes = 0;
    std::uint32_t headBytes = 0;     // the tail starts here
    std::uint32_t framesOffset = 0;  // the frame records, from the file's start
    std::uint32_t fileBytes = 0;
    std::uint32_t tailFnv = 0;
    std::uint32_t rotationOffset = 0; // in a frame record: the quaternions, then the largest axes
    std::uint32_t largestOffset = 0;
    float delta[3] = {};
    float boundsMinimum[3] = {};
    float boundsStep[3] = {};
    const JointRecord * jointRecords = nullptr;
    const float * baseFrame = nullptr; // 8 floats a joint
    const ChannelRecord * channelRecords = nullptr;
    const char * names = nullptr;
    std::uint32_t nameBytes = 0;
};

// The tail's bytes: the bounds, then the frame records.
constexpr std::uint32_t BoundsBytes(std::uint32_t frames)
{
    return (frames * 12U + 15U) & ~15U;
}

// Validates the head at 'file' (16-byte aligned, at least its head bytes long; 'fileBytes' the whole
// file's length): header, layout, checksum and tables. Null on success with 'output' filled, pointing
// into 'file'; otherwise the reason, with 'output' cleared.
PS2_COLD_FUNC const char * ValidateHead(const std::uint8_t * file, std::uint32_t bytes, std::uint32_t fileBytes, Head & output);

// The tail's FNV-1a against the head's ('tail' the bytes from headBytes to the file's end).
PS2_COLD_FUNC bool CheckTail(const Head & head, const std::uint8_t * tail, std::uint32_t bytes);

// Joint 'joint''s animated components in 'record' (a frame record): its whole rotation (w >= 0, as id's
// CalcW leaves it) when a rotation component animates, and its animated translation axes. Others are
// left as they were (the base frame's).
void DecodeJoint(const Head & head, const std::uint8_t * record, std::uint32_t joint, float * q, float * t);

// Frame 'frame''s bounds (min then max) from the tail's bounds.
void DecodeBounds(const Head & head, const std::uint8_t * bounds, std::uint32_t frame, float * minimum, float * maximum);

} // namespace ps2::game::anim
