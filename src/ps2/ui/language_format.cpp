// ================================================================================================
// File: language_format.cpp
// Brief: Validate a cooked English dictionary (UILG) as it streams in at admission: the header, the
// hash index and every page's records, so the reads made later trust what they find.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/ui/language_format.h"
#include "ps2/fnv.h"

namespace ps2::ui::language
{
namespace
{

static std::uint32_t Word(const std::uint8_t * bytes)
{
    return static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8) |
           (static_cast<std::uint32_t>(bytes[2]) << 16) | (static_cast<std::uint32_t>(bytes[3]) << 24);
}

static std::uint8_t Lower(std::uint8_t c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<std::uint8_t>(c + ('a' - 'A')) : c;
}

static bool PowerOfTwo(std::uint32_t value)
{
    return value != 0 && (value & (value - 1U)) == 0;
}

} // namespace

std::uint32_t HashKey(const char * key)
{
    std::uint32_t hash = kFnv1a32Basis;

    for (const auto * c = reinterpret_cast<const std::uint8_t *>(key); *c != 0; ++c)
    {
        hash = Fnv1a32Byte(hash, Lower(*c));
    }

    return hash;
}

bool KeysEqual(const char * a, const char * b)
{
    const auto * first = reinterpret_cast<const std::uint8_t *>(a);
    const auto * second = reinterpret_cast<const std::uint8_t *>(b);

    while (*first != 0 && Lower(*first) == Lower(*second))
    {
        ++first;
        ++second;
    }

    return *first == 0 && *second == 0;
}

std::uint32_t LowerBound(const Entry * entries, std::uint32_t count, std::uint32_t hash)
{
    std::uint32_t low = 0;
    std::uint32_t high = count;

    while (low < high)
    {
        const std::uint32_t middle = low + (high - low) / 2U;

        if (entries[middle].hash < hash)
        {
            low = middle + 1U;
        }
        else
        {
            high = middle;
        }
    }

    return low;
}

bool ParseHeader(const void * bytes, std::size_t length, std::uint32_t fileBytes, std::uint32_t entries, Header & header)
{
    if (bytes == nullptr || length < kHeaderBytes)
    {
        return false;
    }

    const auto * const data = static_cast<const std::uint8_t *>(bytes);

    if (Word(data) != kMagic || Word(data + 4) != kVersion || Word(data + 8) != kHeaderBytes || Word(data + 24) != kHeaderBytes ||
        Word(data + 36) != 0 || Word(data + 40) != 0 || Word(data + 44) != 0)
    {
        return false;
    }

    header.entryCount = Word(data + 12);
    header.pageBytes = Word(data + 16);
    header.pageCount = Word(data + 20);
    header.pagesOffset = Word(data + 28);
    header.fileBytes = Word(data + 32);

    if (header.entryCount != entries || entries == 0 || entries > kMaxEntries || !PowerOfTwo(header.pageBytes) ||
        header.pageBytes < kMinPageBytes || header.pageBytes > kMaxPageBytes || header.pageCount == 0 || header.pageCount > 0xFFFFU)
    {
        return false;
    }

    const std::uint64_t index = static_cast<std::uint64_t>(kHeaderBytes) + static_cast<std::uint64_t>(entries) * sizeof(Entry);
    const std::uint64_t pages = (index + kPagesAlignment - 1U) / kPagesAlignment * kPagesAlignment;
    const std::uint64_t total = pages + static_cast<std::uint64_t>(header.pageCount) * header.pageBytes;
    return header.pagesOffset == pages && header.fileBytes == total && header.fileBytes == fileBytes;
}

bool ValidateIndex(const Entry * entries, const Header & header)
{
    for (std::uint32_t index = 0; index < header.entryCount; ++index)
    {
        const Entry & entry = entries[index];

        // The smallest record is a two-character key and an empty value.
        if (entry.page >= header.pageCount || entry.offset + 4U > header.pageBytes ||
            (index != 0 && entry.hash < entries[index - 1U].hash))
        {
            return false;
        }
    }

    return true;
}

bool ValidatePage(const std::uint8_t * page, std::uint32_t pageIndex, const Header & header, const Entry * entries,
                  std::uint8_t * seen, std::uint32_t & records)
{
    const std::uint32_t end = header.pageBytes;
    std::uint32_t cursor = 0;

    while (cursor < end && page[cursor] != 0)
    {
        const std::uint32_t start = cursor;

        if (page[cursor] != '#')
        {
            return false;
        }

        while (cursor < end && page[cursor] != 0)
        {
            if (page[cursor] <= ' ' || page[cursor] >= 127 || cursor - start >= kMaxKeyBytes)
            {
                return false;
            }

            ++cursor;
        }

        // The key needs a character after '#', and both strings their terminators inside the page.
        if (cursor - start < 2U || cursor >= end)
        {
            return false;
        }

        ++cursor;

        while (cursor < end && page[cursor] != 0)
        {
            ++cursor;
        }

        if (cursor >= end)
        {
            return false;
        }

        ++cursor;

        const std::uint32_t hash = HashKey(reinterpret_cast<const char *>(page + start));
        bool named = false;

        for (std::uint32_t index = LowerBound(entries, header.entryCount, hash); index < header.entryCount && entries[index].hash == hash;
             ++index)
        {
            if (entries[index].page == pageIndex && entries[index].offset == start)
            {
                const std::uint8_t bit = static_cast<std::uint8_t>(1U << (index & 7U));

                if ((seen[index >> 3] & bit) != 0)
                {
                    return false;
                }

                seen[index >> 3] = static_cast<std::uint8_t>(seen[index >> 3] | bit);
                named = true;
                break;
            }
        }

        if (!named)
        {
            return false;
        }

        ++records;
    }

    for (; cursor < end; ++cursor)
    {
        if (page[cursor] != 0)
        {
            return false;
        }
    }

    return true;
}

} // namespace ps2::ui::language
