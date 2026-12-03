// ================================================================================================
// File: language_format.h
// Brief: The cooked English dictionary (UILG), which src/tools/scripts/ui_language.py writes from
// strings/english.lang: a hash index the EE keeps resident and pages of key and value records it
// reads on demand, so the 9,000 strings no longer live in EE memory. Shared with the host tests.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include <cstddef>
#include <cstdint>

namespace ps2::ui::language
{

// A file is the header, the index (one Entry a key, sorted by hash) from kHeaderBytes, padding to
// pagesOffset, then pageCount pages of pageBytes. A page holds whole records, each the key and its
// value as NUL-terminated strings, then zeros to its end. Little-endian.
static constexpr std::uint32_t kMagic = 0x474C4955; // "UILG"
static constexpr std::uint32_t kVersion = 1;
static constexpr std::uint32_t kHeaderBytes = 48;
static constexpr std::uint32_t kPagesAlignment = 64;
static constexpr std::uint32_t kMinPageBytes = 1024;
static constexpr std::uint32_t kMaxPageBytes = 16384;
static constexpr std::uint32_t kMaxEntries = 16384;
static constexpr std::uint32_t kMaxKeyBytes = 255;

struct Header
{
    std::uint32_t entryCount;
    std::uint32_t pageBytes;
    std::uint32_t pageCount;
    std::uint32_t pagesOffset;
    std::uint32_t fileBytes;
};

// A key's hash and where its record starts.
struct Entry
{
    std::uint32_t hash;
    std::uint16_t page;
    std::uint16_t offset;
};

static_assert(sizeof(Entry) == 8, "the index is read straight into Entry records");

// FNV-1a over the key with ASCII letters lowered: keys compare as idStr::Icmp does.
std::uint32_t HashKey(const char * key);

// ASCII case-insensitive equality, idStr::Icmp's for the dictionary's ASCII keys.
bool KeysEqual(const char * a, const char * b);

// The first entry whose hash is not below `hash` (count when there is none).
std::uint32_t LowerBound(const Entry * entries, std::uint32_t count, std::uint32_t hash);

// The header of a file of fileBytes holding `entries` keys.
bool ParseHeader(const void * bytes, std::size_t length, std::uint32_t fileBytes, std::uint32_t entries, Header & header);

// Sorted by hash, every record inside a page.
bool ValidateIndex(const Entry * entries, const Header & header);

// One page's records: each key a '#'-prefixed printable ASCII name, each value without NUL, the
// zeros after the last, and every record named by exactly one index entry with its key's hash
// (marked in `seen`, one bit an entry). Adds the page's records to `records`.
bool ValidatePage(const std::uint8_t * page, std::uint32_t pageIndex, const Header & header, const Entry * entries,
                  std::uint8_t * seen, std::uint32_t & records);

} // namespace ps2::ui::language
