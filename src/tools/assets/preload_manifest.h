// ================================================================================================
// File: preload_manifest.h
// Brief: Read and write id's preload manifests (maps/<map>.preload, idPreloadManifest): the resources
// a map's recorded play loaded, by type. The section cook writes each section's collision models in
// the same format, so the engine's own reader (idCollisionModelManager::Preload) takes them.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace assets
{

// preloadType_t (framework/File_Manifest.h).
enum class PreloadType : std::int32_t
{
    Image,
    Model,
    Sample,
    Anim,
    Collision,
    Particle
};

// preloadEntry_s: the type, the resource's name and an image's filter, repeat, usage and cube map
// (zeros for the other types).
struct PreloadEntry
{
    PreloadType type = PreloadType::Image;
    std::string name;
    std::array<std::int32_t, 4> image = {};
};

// Big-endian s32 entry count, the manifest's own name, then each entry: big-endian s32 type, the
// name, four big-endian s32 image fields. A name is a little-endian s32 length and its characters
// (idFile::WriteString), without a NUL.
struct PreloadManifest
{
    std::string name;
    std::vector<PreloadEntry> entries;
};

// Parses to the file's exact end; false with 'error' set for a truncated or malformed file.
bool ParsePreloadManifest(std::span<const std::uint8_t> data, PreloadManifest & output, std::string & error);

std::vector<std::uint8_t> WritePreloadManifest(const PreloadManifest & manifest);

} // namespace assets
