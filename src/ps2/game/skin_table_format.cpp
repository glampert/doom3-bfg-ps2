// ================================================================================================
// File: skin_table_format.cpp
// Brief: The D3KS writer (the host's world cook) and validator (the PS2's load, every build): counts,
// record ranges, NUL-terminated strings inside the block, sorted names and the checksum.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/game/skin_table_format.h"
#include "ps2/fnv.h"

#include <algorithm>
#include <cstring>
#include <map>

namespace ps2::game::skins
{
namespace
{

static void Put32(std::vector<std::uint8_t> & out, std::uint32_t value)
{
    for (int shift = 0; shift < 32; shift += 8)
    {
        out.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

} // namespace

bool Write(std::vector<SkinSource> skins, std::vector<std::uint8_t> & file, std::string & error)
{
    std::sort(skins.begin(), skins.end(), [](const SkinSource & a, const SkinSource & b)
              {
                  return a.name < b.name;
              });

    std::size_t remapCount = 0;

    for (std::size_t index = 0; index < skins.size(); ++index)
    {
        if (skins[index].name.empty() || (index != 0 && skins[index].name == skins[index - 1].name))
        {
            error = "a skin without a name, or named twice";
            return false;
        }

        remapCount += skins[index].remaps.size();
    }

    if (skins.size() > kMaxSkins || remapCount > kMaxRemaps)
    {
        error = "more skins or remaps than the format holds";
        return false;
    }

    // Each string once, in the order first used.
    std::vector<std::uint8_t> strings;
    std::map<std::string, std::uint32_t> offsets;

    const auto Intern = [&](const std::string & text)
    {
        const auto found = offsets.find(text);

        if (found != offsets.end())
        {
            return found->second;
        }

        const auto offset = static_cast<std::uint32_t>(strings.size());
        strings.insert(strings.end(), text.begin(), text.end());
        strings.push_back(0);
        offsets.emplace(text, offset);
        return offset;
    };

    std::vector<std::uint8_t> body;
    std::vector<std::uint8_t> remaps;
    std::uint32_t firstRemap = 0;

    for (const SkinSource & skin : skins)
    {
        Put32(body, Intern(skin.name));
        Put32(body, firstRemap);
        Put32(body, static_cast<std::uint32_t>(skin.remaps.size()));
        firstRemap += static_cast<std::uint32_t>(skin.remaps.size());

        for (const auto & [from, to] : skin.remaps)
        {
            if (to.empty())
            {
                error = "skin " + skin.name + " remaps to no material";
                return false;
            }

            Put32(remaps, from.empty() ? kWildcard : Intern(from));
            Put32(remaps, Intern(to));
        }
    }

    body.insert(body.end(), remaps.begin(), remaps.end());
    body.insert(body.end(), strings.begin(), strings.end());

    while (body.size() % 4 != 0)
    {
        body.push_back(0);
    }

    if (kHeaderBytes + body.size() > kMaxFileBytes)
    {
        error = "skin table larger than the format holds";
        return false;
    }

    file.clear();
    Put32(file, kMagic);
    Put32(file, kVersion);
    Put32(file, static_cast<std::uint32_t>(skins.size()));
    Put32(file, static_cast<std::uint32_t>(remapCount));
    Put32(file, static_cast<std::uint32_t>(body.size() - skins.size() * sizeof(SkinRecord) - remapCount * sizeof(RemapRecord)));
    Put32(file, Fnv1a32(body.data(), body.size()));
    Put32(file, 0);
    Put32(file, 0);
    file.insert(file.end(), body.begin(), body.end());
    return true;
}

bool Validate(const void * bytes, std::size_t length, View & view, const char *& error)
{
    view = View{};

    if (bytes == nullptr || length < kHeaderBytes || length > kMaxFileBytes || length % 4 != 0) [[unlikely]]
    {
        error = "file size outside the format's bounds";
        return false;
    }

    if ((reinterpret_cast<std::uintptr_t>(bytes) & 3U) != 0) [[unlikely]]
    {
        error = "file buffer is not 4-byte aligned";
        return false;
    }

    const auto * const data = static_cast<const std::uint8_t *>(bytes);
    const auto * const header = static_cast<const Header *>(bytes);

    if (header->magic != kMagic || header->version != kVersion || header->reserved[0] != 0 || header->reserved[1] != 0) [[unlikely]]
    {
        error = "not a D3KS version 1 file";
        return false;
    }

    if (header->skinCount > kMaxSkins || header->remapCount > kMaxRemaps ||
        kHeaderBytes + header->skinCount * sizeof(SkinRecord) + header->remapCount * sizeof(RemapRecord) + header->stringBytes != length) [[unlikely]]
    {
        error = "counts that do not fill the file";
        return false;
    }

    if (Fnv1a32(data + kHeaderBytes, length - kHeaderBytes) != header->checksum) [[unlikely]]
    {
        error = "checksum mismatch";
        return false;
    }

    const auto * const skins = static_cast<const SkinRecord *>(static_cast<const void *>(data + kHeaderBytes));
    const auto * const remaps = static_cast<const RemapRecord *>(static_cast<const void *>(skins + header->skinCount));
    const char * const strings = static_cast<const char *>(static_cast<const void *>(remaps + header->remapCount));
    const std::uint32_t stringBytes = header->stringBytes;

    // A string starts inside the block and ends with a NUL inside it.
    const auto ValidString = [&](std::uint32_t offset)
    {
        return offset < stringBytes && std::memchr(strings + offset, 0, stringBytes - offset) != nullptr && strings[offset] != '\0';
    };

    std::uint32_t nextRemap = 0;

    for (std::uint32_t index = 0; index < header->skinCount; ++index)
    {
        const SkinRecord & skin = skins[index];

        if (!ValidString(skin.name) || skin.firstRemap != nextRemap || skin.remapCount > header->remapCount - nextRemap ||
            (index != 0 && std::strcmp(strings + skins[index - 1].name, strings + skin.name) >= 0)) [[unlikely]]
        {
            error = "bad skin record";
            return false;
        }

        nextRemap += skin.remapCount;
    }

    if (nextRemap != header->remapCount) [[unlikely]]
    {
        error = "remaps no skin holds";
        return false;
    }

    for (std::uint32_t index = 0; index < header->remapCount; ++index)
    {
        if ((remaps[index].from != kWildcard && !ValidString(remaps[index].from)) || !ValidString(remaps[index].to)) [[unlikely]]
        {
            error = "bad remap record";
            return false;
        }
    }

    view.header = header;
    view.skins = skins;
    view.remaps = remaps;
    view.strings = strings;
    return true;
}

const SkinRecord * Find(const View & view, const char * name)
{
    if (view.header == nullptr)
    {
        return nullptr;
    }

    std::uint32_t low = 0;
    std::uint32_t high = view.header->skinCount;

    while (low < high)
    {
        const std::uint32_t middle = low + (high - low) / 2U;
        const int order = std::strcmp(view.strings + view.skins[middle].name, name);

        if (order == 0)
        {
            return &view.skins[middle];
        }

        if (order < 0)
        {
            low = middle + 1U;
        }
        else
        {
            high = middle;
        }
    }

    return nullptr;
}

} // namespace ps2::game::skins
