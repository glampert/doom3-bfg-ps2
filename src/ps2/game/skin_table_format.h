// ================================================================================================
// File: skin_table_format.h
// Brief: A map's cooked skins (D3KS): the skins its entities may draw with, each a list of material
// remaps (idDeclSkin's), so the PS2 fills a skin from the map's own small table instead of registering
// every .skin file's declarations (650 of them, 178 KB of debug heap after a spawn). Written by the
// world cook, validated at load in every build.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ps2::game::skins
{

static constexpr std::uint32_t kMagic = 0x534B3344; // "D3KS"
static constexpr std::uint32_t kVersion = 1;
static constexpr std::uint32_t kHeaderBytes = 32;
static constexpr std::uint32_t kMaxFileBytes = 1024U * 1024U;
static constexpr std::uint32_t kMaxSkins = 4096;
static constexpr std::uint32_t kMaxRemaps = 1U << 16;
// A remap whose 'from' is this applies to every material (id's "*").
static constexpr std::uint32_t kWildcard = 0xFFFFFFFFU;

// The header, little-endian: the checksum is FNV-1a over every byte after it.
struct Header
{
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t skinCount;
    std::uint32_t remapCount;
    std::uint32_t stringBytes;
    std::uint32_t checksum;
    std::uint32_t reserved[2];
};

// A skin: its name (canonical: lowercase, forward slashes, no extension) and its remaps, contiguous,
// in the declaration's order. Skins are sorted by name, each once.
struct SkinRecord
{
    std::uint32_t name;
    std::uint32_t firstRemap;
    std::uint32_t remapCount;
};

// A material remap: string offsets of the material it replaces (kWildcard: any) and its replacement.
struct RemapRecord
{
    std::uint32_t from;
    std::uint32_t to;
};

static_assert(sizeof(Header) == kHeaderBytes && sizeof(SkinRecord) == 12 && sizeof(RemapRecord) == 8);

// A validated file, viewed in place: the header, the skins, the remaps, then the strings.
struct View
{
    const Header * header = nullptr;
    const SkinRecord * skins = nullptr;
    const RemapRecord * remaps = nullptr;
    const char * strings = nullptr;
};

// A skin as the cook gathers it: its canonical name and its (from, to) remaps, an empty 'from' for "*".
struct SkinSource
{
    std::string name;
    std::vector<std::pair<std::string, std::string>> remaps;
};

// The file of 'skins' (each name once; sorted here). False with 'error' set past the format's limits.
bool Write(std::vector<SkinSource> skins, std::vector<std::uint8_t> & file, std::string & error);

// Checks the header, the counts, every record's range and string and the checksum; 'bytes' 4-byte
// aligned. False with 'error' set when the file cannot be used.
bool Validate(const void * bytes, std::size_t length, View & view, const char *& error);

// The skin named 'name' (canonical), or null: a binary search of the sorted names.
const SkinRecord * Find(const View & view, const char * name);

} // namespace ps2::game::skins
