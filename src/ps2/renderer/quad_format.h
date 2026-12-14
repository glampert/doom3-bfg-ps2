// ================================================================================================
// File: quad_format.h
// Brief: A map's entity quads (D3EQ): the small translucent surfaces id colours by their entity's
// shader parms (light flares, sprite flares, door lock lights), which the world cook keeps out of the
// merged world because their look follows the entity. Each is one quad in its entity's model space,
// named by its entity, which the PS2 builds each view (id's flare and sprite deforms) with the entity's
// live parms. Written by the world cook, validated at load in every build.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ps2::renderer::quads
{

static constexpr std::uint32_t kMagic = 0x51453344; // "D3EQ"
static constexpr std::uint32_t kVersion = 1;
static constexpr std::uint32_t kHeaderBytes = 32;
static constexpr std::uint32_t kMaxFileBytes = 1024U * 1024U;
static constexpr std::uint32_t kMaxQuads = 8192;

// How a quad draws: as cooked, turned to the view (id's sprite deform), or as id's flare deform.
static constexpr std::uint32_t kPlain = 0;
static constexpr std::uint32_t kSprite = 1;
static constexpr std::uint32_t kFlare = 2;

// The header, little-endian: the checksum is FNV-1a over every byte after it.
struct Header
{
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t quadCount;
    std::uint32_t stringBytes;
    std::uint32_t checksum;
    std::uint32_t reserved[3];
};

// A quad: its entity's name (lowercase) and its material's (string offsets), how it draws, a flare's
// spread (id's deform register, evaluated with the entity's parms at spawn), and its corners in winding
// order (in the entity's model space) with their texture coordinates. Quads are sorted by entity name.
struct QuadRecord
{
    std::uint32_t entity;
    std::uint32_t material;
    std::uint32_t kind;
    float spread;
    float corners[4][3];
    float uvs[4][2];
};

static_assert(sizeof(Header) == kHeaderBytes && sizeof(QuadRecord) == 96);

// A validated file, viewed in place: the header, the quads, then the strings.
struct View
{
    const Header * header = nullptr;
    const QuadRecord * quads = nullptr;
    const char * strings = nullptr;
};

// A quad as the cook gathers it.
struct QuadSource
{
    std::string entity;
    std::string material;
    std::uint32_t kind = kPlain;
    float spread = 0.0f;
    std::array<std::array<float, 3>, 4> corners = {};
    std::array<std::array<float, 2>, 4> uvs = {};
};

// The file of 'quads' (names lowercased and sorted here, each entity's quads in their order). False
// with 'error' set past the format's limits.
bool Write(std::vector<QuadSource> quads, std::vector<std::uint8_t> & file, std::string & error);

// Checks the header, the counts, every record's strings and kind, the sorted names and the checksum;
// 'bytes' 4-byte aligned. False with 'error' set when the file cannot be used.
bool Validate(const void * bytes, std::size_t length, View & view, const char *& error);

// The quads of entity 'name' (lowercase): the first one's index and their count (0 when none).
std::uint32_t FindEntity(const View & view, const char * name, std::uint32_t & first);

} // namespace ps2::renderer::quads
