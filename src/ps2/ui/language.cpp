// ================================================================================================
// File: language.cpp
// Brief: The English dictionary on demand: the cooked file is validated whole when the UI admits it,
// then only its hash index stays resident and each record is read through a small page cache.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/ui/language.h"
#include "ps2/fnv.h"
#include "ps2/system/heap.h"
#include "ps2/system/log.h"
#include "ps2/ui/language_format.h"

#include <cstdio>
#include <cstring>
#include <idlib/precompiled.h>

namespace ps2::ui::language
{
namespace
{

// idLangDict::MAX_REDIRECTION_DEPTH: a key whose value names a key resolves through at most two.
static constexpr int kMaxLookups = 2;

// A cached page: the file's page it holds (-1 none) and the clock when a record last came from it.
struct Slot
{
    int page;
    u32 used;
};

static std::FILE * s_file = nullptr;
static Header s_header = {};
static Entry * s_entries = nullptr;
static u8 * s_pages = nullptr;
static Slot s_slots[kCachedPages] = {};
static u32 s_clock = 0;
static Stats s_stats = {};

static PS2_COLD_FUNC void Release()
{
    if (s_file != nullptr)
    {
        std::fclose(s_file);
        s_file = nullptr;
    }

    system::heap::Free(s_entries);
    system::heap::Free(s_pages);
    s_entries = nullptr;
    s_pages = nullptr;
    s_header = {};
    s_clock = 0;
    s_stats = {};
}

[[noreturn]] static PS2_COLD_FUNC void Refuse(u8 * seen, const char * message, const char * path)
{
    system::heap::Free(seen);
    Release();
    FatalError("%s%s", message, path);
}

static bool ReadAt(u32 offset, void * output, u32 bytes)
{
    return std::fseek(s_file, static_cast<long>(offset), SEEK_SET) == 0 && std::fread(output, 1, bytes, s_file) == bytes;
}

// idLangDict::IsStringId.
static bool IsStringId(const char * text)
{
    return idStr::Icmpn(text, "#str_", 5) == 0;
}

// An entry's record (its key, then its value), from a cached page or read into the least recently
// used one.
static const char * Record(u32 index)
{
    const Entry & entry = s_entries[index];
    u32 slot = kCachedPages;
    u32 oldest = 0;

    for (u32 candidate = 0; candidate < kCachedPages; ++candidate)
    {
        if (s_slots[candidate].page == static_cast<int>(entry.page))
        {
            slot = candidate;
            break;
        }

        if (s_slots[candidate].used < s_slots[oldest].used)
        {
            oldest = candidate;
        }
    }

    u8 * const page = s_pages + (slot == kCachedPages ? oldest : slot) * s_header.pageBytes;

    if (slot == kCachedPages)
    {
        slot = oldest;
        s_slots[slot].page = -1;

        if (!ReadAt(s_header.pagesOffset + static_cast<u32>(entry.page) * s_header.pageBytes, page, s_header.pageBytes)) [[unlikely]]
        {
            FatalError("retail English dictionary page %u unreadable", static_cast<u32>(entry.page));
        }

        s_slots[slot].page = entry.page;
        ++s_stats.pageReads;
    }
    else
    {
        ++s_stats.pageHits;
    }

    s_slots[slot].used = ++s_clock;
    return reinterpret_cast<const char *>(page + entry.offset);
}

} // namespace

PS2_COLD_FUNC void Open(const char * path, u32 bytes, u32 checksum, u32 entries)
{
    if (s_file != nullptr || path == nullptr) [[unlikely]]
    {
        FatalError("invalid retail English dictionary open");
    }

    s_file = std::fopen(fileSystem->RelativePathToOSPath(path), "rb");

    if (s_file == nullptr) [[unlikely]]
    {
        Refuse(nullptr, "retail movie resource missing: ", path);
    }

    // Page reads go straight to the drive: the file keeps no stdio buffer while it stays open.
    std::setvbuf(s_file, nullptr, _IONBF, 0);

    if (std::fseek(s_file, 0, SEEK_END) != 0 || std::ftell(s_file) != static_cast<long>(bytes)) [[unlikely]]
    {
        Refuse(nullptr, "retail movie resource length mismatch: ", path);
    }

    u8 head[kHeaderBytes];

    if (!ReadAt(0, head, kHeaderBytes) || !ParseHeader(head, sizeof(head), bytes, entries, s_header)) [[unlikely]]
    {
        Refuse(nullptr, "retail English dictionary structural preflight failed: ", path);
    }

    // The index and its padding to the pages, read whole: the zeros are checked with it.
    const u32 tableBytes = s_header.pagesOffset - kHeaderBytes;
    const u32 indexBytes = s_header.entryCount * static_cast<u32>(sizeof(Entry));
    s_entries = static_cast<Entry *>(system::heap::Alloc(tableBytes, TAG_STRING));
    s_pages = static_cast<u8 *>(system::heap::Alloc(kCachedPages * s_header.pageBytes, TAG_STRING, 64));
    auto * const seen = static_cast<u8 *>(system::heap::Alloc((s_header.entryCount + 7U) / 8U, TAG_TEMP));
    memset(seen, 0, (s_header.entryCount + 7U) / 8U);
    const auto * const table = reinterpret_cast<const u8 *>(s_entries);
    bool valid = ReadAt(kHeaderBytes, s_entries, tableBytes) && ValidateIndex(s_entries, s_header);

    for (u32 offset = indexBytes; valid && offset < tableBytes; ++offset)
    {
        valid = table[offset] == 0;
    }

    u32 hash = Fnv1a32(table, tableBytes, Fnv1a32(head, kHeaderBytes));
    std::uint32_t records = 0;

    // The pages stream through the cache, as many at a time as it holds.
    for (u32 first = 0; valid && first < s_header.pageCount; first += kCachedPages)
    {
        const u32 count = s_header.pageCount - first < kCachedPages ? s_header.pageCount - first : kCachedPages;
        valid = ReadAt(s_header.pagesOffset + first * s_header.pageBytes, s_pages, count * s_header.pageBytes);
        hash = valid ? Fnv1a32(s_pages, count * s_header.pageBytes, hash) : hash;

        for (u32 page = 0; valid && page < count; ++page)
        {
            valid = ValidatePage(s_pages + page * s_header.pageBytes, first + page, s_header, s_entries, seen, records);
        }
    }

    if (!valid || records != s_header.entryCount) [[unlikely]]
    {
        Refuse(seen, "retail English dictionary structural preflight failed: ", path);
    }

    if (hash != checksum) [[unlikely]]
    {
        Refuse(seen, "retail movie resource checksum mismatch: ", path);
    }

    system::heap::Free(seen);

    for (Slot & slot : s_slots)
    {
        slot = { -1, 0 };
    }
}

PS2_COLD_FUNC void Close()
{
    Release();
}

bool IsOpen()
{
    return s_file != nullptr;
}

u32 Count()
{
    return s_file != nullptr ? s_header.entryCount : 0;
}

int FindIndex(const char * key)
{
    // Every key starts with '#': other text (most of what a screen asks about) is no key.
    if (s_file == nullptr || key == nullptr || key[0] != '#')
    {
        return -1;
    }

    ++s_stats.lookups;
    const u32 hash = HashKey(key);

    for (u32 index = LowerBound(s_entries, s_header.entryCount, hash); index < s_header.entryCount && s_entries[index].hash == hash; ++index)
    {
        if (KeysEqual(Record(index), key))
        {
            ++s_stats.found;
            return static_cast<int>(index);
        }
    }

    return -1;
}

const char * Key(int index)
{
    if (s_file == nullptr || index < 0 || static_cast<u32>(index) >= s_header.entryCount)
    {
        return nullptr;
    }

    return Record(static_cast<u32>(index));
}

const char * Value(int index)
{
    const char * const key = Key(index);
    return key != nullptr ? key + strlen(key) + 1 : nullptr;
}

const char * Find(const char * key)
{
    for (int lookup = 0; lookup < kMaxLookups; ++lookup)
    {
        if (key == nullptr || key[0] == '\0')
        {
            return nullptr;
        }

        const char * const value = Value(FindIndex(key));

        if (value == nullptr || !IsStringId(value))
        {
            return value;
        }

        // The value names another key. Its page is the most recently used, so the next read cannot
        // evict it while it is compared.
        key = value;
    }

    Log(LogLevel::Warning, "String '%s', indirection depth > %d\n", key, kMaxLookups);
    return nullptr;
}

Stats GetStats()
{
    Stats stats = s_stats;
    stats.entries = Count();
    stats.pages = s_header.pageCount;
    return stats;
}

} // namespace ps2::ui::language
