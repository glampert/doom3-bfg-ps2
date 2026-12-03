// ================================================================================================
// File: ui_language_format_tests.cpp
// Brief: Exercise the cooked English dictionary's admission (header, index, pages) and its key
// hashing and search on images built here, refusing each malformed variant.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/ui/language_format.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace
{

namespace language = ps2::ui::language;

static constexpr std::uint32_t kPageBytes = 1024;

struct Image
{
    std::vector<std::uint8_t> bytes;
    std::uint32_t entries = 0;
};

static int s_failures = 0;

static void Check(bool passed, const char * message)
{
    if (!passed)
    {
        std::fprintf(stderr, "UI language format failed: %s\n", message);
        ++s_failures;
    }
}

static void PutWord(std::vector<std::uint8_t> & bytes, std::size_t offset, std::uint32_t value)
{
    for (std::uint32_t byte = 0; byte < 4; ++byte)
    {
        bytes[offset + byte] = static_cast<std::uint8_t>(value >> (byte * 8));
    }
}

// The layout ui_language.py writes: records packed into pages in order, the index sorted by hash.
static Image Build(const std::vector<std::pair<std::string, std::string>> & records)
{
    std::vector<std::vector<std::uint8_t>> pages(1, std::vector<std::uint8_t>(kPageBytes, 0));
    std::vector<language::Entry> entries;
    std::uint32_t used = 0;

    for (const auto & [key, value] : records)
    {
        const std::uint32_t size = static_cast<std::uint32_t>(key.size() + value.size() + 2U);

        if (used + size > kPageBytes)
        {
            pages.emplace_back(kPageBytes, 0);
            used = 0;
        }

        std::memcpy(pages.back().data() + used, key.c_str(), key.size() + 1U);
        std::memcpy(pages.back().data() + used + key.size() + 1U, value.c_str(), value.size() + 1U);
        entries.push_back({ language::HashKey(key.c_str()), static_cast<std::uint16_t>(pages.size() - 1U), static_cast<std::uint16_t>(used) });
        used += size;
    }

    std::stable_sort(entries.begin(), entries.end(), [](const language::Entry & a, const language::Entry & b)
    {
        return a.hash < b.hash;
    });

    const std::uint32_t index = language::kHeaderBytes + static_cast<std::uint32_t>(entries.size() * sizeof(language::Entry));
    const std::uint32_t pagesOffset = (index + language::kPagesAlignment - 1U) / language::kPagesAlignment * language::kPagesAlignment;
    Image image;
    image.entries = static_cast<std::uint32_t>(entries.size());
    image.bytes.assign(pagesOffset + pages.size() * kPageBytes, 0);
    const std::uint32_t words[] = { language::kMagic, language::kVersion, language::kHeaderBytes, image.entries, kPageBytes,
                                    static_cast<std::uint32_t>(pages.size()), language::kHeaderBytes, pagesOffset,
                                    static_cast<std::uint32_t>(image.bytes.size()) };

    for (std::uint32_t word = 0; word < 9; ++word)
    {
        PutWord(image.bytes, word * 4U, words[word]);
    }

    std::memcpy(image.bytes.data() + language::kHeaderBytes, entries.data(), entries.size() * sizeof(language::Entry));

    for (std::size_t page = 0; page < pages.size(); ++page)
    {
        std::memcpy(image.bytes.data() + pagesOffset + page * kPageBytes, pages[page].data(), kPageBytes);
    }

    return image;
}

// The admission the EE's Open makes, without its file and checksum.
static bool Admit(const Image & image)
{
    language::Header header;

    if (!language::ParseHeader(image.bytes.data(), image.bytes.size(), static_cast<std::uint32_t>(image.bytes.size()), image.entries, header))
    {
        return false;
    }

    std::vector<language::Entry> entries(header.entryCount);
    std::memcpy(entries.data(), image.bytes.data() + language::kHeaderBytes, entries.size() * sizeof(language::Entry));

    if (!language::ValidateIndex(entries.data(), header))
    {
        return false;
    }

    std::vector<std::uint8_t> seen((header.entryCount + 7U) / 8U, 0);
    std::uint32_t records = 0;

    for (std::uint32_t page = 0; page < header.pageCount; ++page)
    {
        if (!language::ValidatePage(image.bytes.data() + header.pagesOffset + page * header.pageBytes, page, header, entries.data(), seen.data(),
                                    records))
        {
            return false;
        }
    }

    return records == header.entryCount;
}

static std::vector<std::pair<std::string, std::string>> Records()
{
    std::vector<std::pair<std::string, std::string>> records = { { "#str_00001", "Alpha" },
                                                                 { "#STR_SWF_ACCEPT", "Accept" },
                                                                 { "#font_an", "ps2_ascii" },
                                                                 { "#str_empty", "" },
                                                                 { "#str_utf8", "snowman \xE2\x98\x83" } };

    // Long values push records onto later pages.
    for (int index = 0; index < 12; ++index)
    {
        records.emplace_back("#str_long_" + std::to_string(index), std::string(300, static_cast<char>('a' + index)));
    }

    return records;
}

static void TestHashing()
{
    Check(language::HashKey("#STR_Swf_Accept") == language::HashKey("#str_swf_accept"), "hash ignores ASCII case");
    Check(language::HashKey("#str_a") != language::HashKey("#str_b"), "hash separates keys");
    Check(language::KeysEqual("#STR_SWF_ACCEPT", "#str_swf_accept"), "keys compare without case");
    Check(!language::KeysEqual("#str_a", "#str_ab") && !language::KeysEqual("#str_ab", "#str_a"), "keys compare whole");

    const language::Entry entries[] = { { 1, 0, 0 }, { 3, 0, 0 }, { 3, 0, 8 }, { 7, 0, 0 } };
    Check(language::LowerBound(entries, 4, 0) == 0 && language::LowerBound(entries, 4, 3) == 1 && language::LowerBound(entries, 4, 4) == 3 &&
              language::LowerBound(entries, 4, 8) == 4,
          "lower bound finds the first equal hash");
}

static void TestAdmission()
{
    const Image image = Build(Records());
    Check(Admit(image), "a cooked image is admitted");

    language::Header header;
    Check(language::ParseHeader(image.bytes.data(), image.bytes.size(), static_cast<std::uint32_t>(image.bytes.size()), image.entries, header) &&
              header.pageCount > 2,
          "long values span pages");

    // Every key resolves through the index to its own record and value.
    std::vector<language::Entry> entries(header.entryCount);
    std::memcpy(entries.data(), image.bytes.data() + language::kHeaderBytes, entries.size() * sizeof(language::Entry));

    for (const auto & [key, value] : Records())
    {
        const std::uint32_t hash = language::HashKey(key.c_str());
        const std::uint32_t index = language::LowerBound(entries.data(), header.entryCount, hash);
        const char * record = index < header.entryCount && entries[index].hash == hash
                                  ? reinterpret_cast<const char *>(image.bytes.data() + header.pagesOffset +
                                                                   entries[index].page * header.pageBytes + entries[index].offset)
                                  : "";
        Check(language::KeysEqual(record, key.c_str()) && value == record + std::strlen(record) + 1, "a key finds its record");
    }
}

static void TestRefusals()
{
    const Image valid = Build(Records());
    language::Header header;
    language::ParseHeader(valid.bytes.data(), valid.bytes.size(), static_cast<std::uint32_t>(valid.bytes.size()), valid.entries, header);
    const std::size_t firstRecord = header.pagesOffset;
    const std::size_t lastPage = header.pagesOffset + (header.pageCount - 1U) * header.pageBytes;

    Image image = valid;
    image.bytes[0] ^= 1U;
    Check(!Admit(image), "a bad magic is refused");

    image = valid;
    image.entries += 1;
    Check(!Admit(image), "an entry count the profile does not name is refused");

    image = valid;
    image.bytes.push_back(0);
    Check(!Admit(image), "a file longer than its pages is refused");

    image = valid;
    PutWord(image.bytes, 16, 1000);
    Check(!Admit(image), "a page size that is no power of two is refused");

    image = valid;
    PutWord(image.bytes, 40, 1);
    Check(!Admit(image), "nonzero reserved words are refused");

    // The index: unsorted, a page past the last, an offset past the page.
    image = valid;
    std::swap_ranges(image.bytes.begin() + language::kHeaderBytes, image.bytes.begin() + language::kHeaderBytes + 8,
                     image.bytes.begin() + language::kHeaderBytes + 8);
    Check(!Admit(image), "an unsorted index is refused");

    image = valid;
    image.bytes[language::kHeaderBytes + 4] = static_cast<std::uint8_t>(header.pageCount);
    image.bytes[language::kHeaderBytes + 5] = 0;
    Check(!Admit(image), "an entry past the last page is refused");

    image = valid;
    image.bytes[language::kHeaderBytes + 6] = 0xFF;
    image.bytes[language::kHeaderBytes + 7] = 0xFF;
    Check(!Admit(image), "an entry past its page is refused");

    // The pages: a key without '#', a key with a space, an unnamed record, a dirty pad, an
    // unterminated value.
    image = valid;
    image.bytes[firstRecord] = 's';
    Check(!Admit(image), "a key without '#' is refused");

    image = valid;
    image.bytes[firstRecord + 3] = ' ';
    Check(!Admit(image), "a key with a space is refused");

    image = valid;
    image.bytes[firstRecord + 6] = 'X';
    Check(!Admit(image), "a record no entry names is refused");

    image = valid;
    image.bytes[lastPage + header.pageBytes - 1U] = 1;
    Check(!Admit(image), "a nonzero pad is refused");

    image = valid;
    std::memset(image.bytes.data() + lastPage, 'a', header.pageBytes);
    image.bytes[lastPage] = '#';
    Check(!Admit(image), "a record running off its page is refused");

    // Two entries naming one record leave a record count short of the entries.
    image = valid;
    std::memcpy(image.bytes.data() + language::kHeaderBytes + 8, image.bytes.data() + language::kHeaderBytes, 4);
    std::memcpy(image.bytes.data() + language::kHeaderBytes + 12, image.bytes.data() + language::kHeaderBytes + 4, 4);
    Check(!Admit(image), "an entry repeated in place of another is refused");
}

} // namespace

int main()
{
    TestHashing();
    TestAdmission();
    TestRefusals();

    if (s_failures != 0)
    {
        return 1;
    }

    std::printf("UI language format: hashing, admission and refusals passed\n");
    return 0;
}
