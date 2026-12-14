// ================================================================================================
// File: quad_format.cpp
// Brief: The D3EQ writer (the host's world cook) and validator (the PS2's load, every build): counts,
// record strings and kinds, sorted entity names and the checksum.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/renderer/quad_format.h"
#include "ps2/fnv.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>

namespace ps2::renderer::quads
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

static void PutFloat(std::vector<std::uint8_t> & out, float value)
{
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    Put32(out, bits);
}

static std::string Lower(std::string text)
{
    for (char & character : text)
    {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }

    return text;
}

} // namespace

bool Write(std::vector<QuadSource> quads, std::vector<std::uint8_t> & file, std::string & error)
{
    for (QuadSource & quad : quads)
    {
        quad.entity = Lower(quad.entity);
        quad.material = Lower(quad.material);

        if (quad.entity.empty() || quad.material.empty() || quad.kind > kFlare || !(quad.spread >= 0.0f && quad.spread < 1.0e6f))
        {
            error = "a quad without an entity or a material, or of no known kind";
            return false;
        }
    }

    std::stable_sort(quads.begin(), quads.end(), [](const QuadSource & a, const QuadSource & b)
                     {
                         return a.entity < b.entity;
                     });

    if (quads.size() > kMaxQuads)
    {
        error = "more quads than the format holds";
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

    for (const QuadSource & quad : quads)
    {
        Put32(body, Intern(quad.entity));
        Put32(body, Intern(quad.material));
        Put32(body, quad.kind);
        PutFloat(body, quad.spread);

        for (const auto & corner : quad.corners)
        {
            for (const float value : corner)
            {
                PutFloat(body, value);
            }
        }

        for (const auto & uv : quad.uvs)
        {
            for (const float value : uv)
            {
                PutFloat(body, value);
            }
        }
    }

    body.insert(body.end(), strings.begin(), strings.end());

    while (body.size() % 4 != 0)
    {
        body.push_back(0);
    }

    if (kHeaderBytes + body.size() > kMaxFileBytes)
    {
        error = "entity quads larger than the format holds";
        return false;
    }

    file.clear();
    Put32(file, kMagic);
    Put32(file, kVersion);
    Put32(file, static_cast<std::uint32_t>(quads.size()));
    Put32(file, static_cast<std::uint32_t>(body.size() - quads.size() * sizeof(QuadRecord)));
    Put32(file, Fnv1a32(body.data(), body.size()));
    Put32(file, 0);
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

    if (header->magic != kMagic || header->version != kVersion || header->reserved[0] != 0 || header->reserved[1] != 0 || header->reserved[2] != 0)
        [[unlikely]]
    {
        error = "not a D3EQ version 1 file";
        return false;
    }

    if (header->quadCount > kMaxQuads || kHeaderBytes + header->quadCount * sizeof(QuadRecord) + header->stringBytes != length) [[unlikely]]
    {
        error = "counts that do not fill the file";
        return false;
    }

    if (Fnv1a32(data + kHeaderBytes, length - kHeaderBytes) != header->checksum) [[unlikely]]
    {
        error = "checksum mismatch";
        return false;
    }

    const auto * const quads = static_cast<const QuadRecord *>(static_cast<const void *>(data + kHeaderBytes));
    const char * const strings = static_cast<const char *>(static_cast<const void *>(quads + header->quadCount));
    const std::uint32_t stringBytes = header->stringBytes;

    // A string starts inside the block and ends with a NUL inside it.
    const auto ValidString = [&](std::uint32_t offset)
    {
        return offset < stringBytes && std::memchr(strings + offset, 0, stringBytes - offset) != nullptr && strings[offset] != '\0';
    };

    for (std::uint32_t index = 0; index < header->quadCount; ++index)
    {
        const QuadRecord & quad = quads[index];

        if (!ValidString(quad.entity) || !ValidString(quad.material) || quad.kind > kFlare || !(quad.spread >= 0.0f && quad.spread < 1.0e6f) ||
            (index != 0 && std::strcmp(strings + quads[index - 1].entity, strings + quad.entity) > 0)) [[unlikely]]
        {
            error = "bad quad record";
            return false;
        }
    }

    view.header = header;
    view.quads = quads;
    view.strings = strings;
    return true;
}

std::uint32_t FindEntity(const View & view, const char * name, std::uint32_t & first)
{
    first = 0;

    if (view.header == nullptr)
    {
        return 0;
    }

    // The first record not before 'name', then the run named like it.
    std::uint32_t low = 0;
    std::uint32_t high = view.header->quadCount;

    while (low < high)
    {
        const std::uint32_t middle = low + (high - low) / 2U;

        if (std::strcmp(view.strings + view.quads[middle].entity, name) < 0)
        {
            low = middle + 1U;
        }
        else
        {
            high = middle;
        }
    }

    std::uint32_t end = low;

    while (end < view.header->quadCount && std::strcmp(view.strings + view.quads[end].entity, name) == 0)
    {
        ++end;
    }

    first = low;
    return end - low;
}

} // namespace ps2::renderer::quads
