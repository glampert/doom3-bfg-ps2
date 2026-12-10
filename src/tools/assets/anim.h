// ================================================================================================
// File: anim.h
// Brief: Cook a retail md5 animation into a D3AN quantized animation (src/ps2/game/anim_format.h), and
// read one back, for the model scene's animations (docs/plans/ENTITY_RENDERING.md, E4).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "assets/md5.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace assets
{

// What a cook wrote and lost: the file's bytes against id's frames and bounds as floats, the channels
// kept as floats, and the largest joint errors over every frame in model space (units, degrees), and
// of the bounds (units, outward only).
struct AnimCookStats
{
    std::size_t fileBytes = 0;
    std::size_t floatBytes = 0;
    std::size_t rotatingJoints = 0;
    std::size_t channels = 0;
    std::size_t floatChannels = 0;
    float positionError = 0.0f;
    float rotationDegrees = 0.0f;
    float boundsError = 0.0f;
};

// Writes 'anim' as a D3AN file into 'file', validates it with the target's checks and measures what it
// lost decoding it with the target's decoder. False with 'error' when the anim cannot be cooked.
bool CookAnim(const Md5Anim & anim, std::vector<std::uint8_t> & file, AnimCookStats & stats, std::string & error);

// Every frame of a D3AN file decoded as the target decodes it: per frame, each joint's parent-relative
// rotation and translation, and the frame's bounds. False with 'error' for a file the target refuses.
struct DecodedAnim
{
    int frames = 0;
    std::vector<std::vector<Md5JointQuat> > joints;
    std::vector<std::array<float, 6> > bounds;
};

bool ReadAnim(std::span<const std::uint8_t> file, DecodedAnim & output, std::string & error);

} // namespace assets
