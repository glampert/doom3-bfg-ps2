// ================================================================================================
// File: preload_manifest.cpp
// Brief: The preload manifest reader and writer: idPreloadManifest's byte order, field for field.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/preload_manifest.h"

#include "assets/bytes.h"

namespace assets
{
namespace
{

// A manifest larger than this is not a map's (the retail ones hold a few thousand entries).
static constexpr std::size_t kMaxEntries = 1U << 20;
static constexpr std::size_t kMaxNameBytes = 4096;

struct ManifestReader
{
    std::span<const std::uint8_t> data;
    std::size_t at = 0;
    bool failed = false;

    std::int32_t Be32()
    {
        if (failed || data.size() - at < 4)
        {
            failed = true;
            return 0;
        }

        const std::uint32_t value = ReadBe32(data.data() + at);
        at += 4;
        return static_cast<std::int32_t>(value);
    }

    std::string String()
    {
        if (failed || data.size() - at < 4)
        {
            failed = true;
            return std::string();
        }

        const std::uint32_t length = ReadLe32(data.data() + at);
        at += 4;

        if (length > kMaxNameBytes || data.size() - at < length)
        {
            failed = true;
            return std::string();
        }

        std::string text(reinterpret_cast<const char *>(data.data() + at), length);
        at += length;
        return text;
    }
};

static void AppendBe32(std::vector<std::uint8_t> & bytes, std::int32_t value)
{
    const std::uint32_t bits = static_cast<std::uint32_t>(value);
    bytes.push_back(static_cast<std::uint8_t>(bits >> 24));
    bytes.push_back(static_cast<std::uint8_t>(bits >> 16));
    bytes.push_back(static_cast<std::uint8_t>(bits >> 8));
    bytes.push_back(static_cast<std::uint8_t>(bits));
}

static void AppendString(std::vector<std::uint8_t> & bytes, const std::string & text)
{
    const std::size_t at = bytes.size();
    bytes.resize(at + 4);
    WriteLe32(bytes.data() + at, static_cast<std::uint32_t>(text.size()));
    bytes.insert(bytes.end(), text.begin(), text.end());
}

} // namespace

bool ParsePreloadManifest(std::span<const std::uint8_t> data, PreloadManifest & output, std::string & error)
{
    output = PreloadManifest();
    ManifestReader reader{ data };
    const std::int32_t count = reader.Be32();
    output.name = reader.String();

    if (reader.failed || count < 0 || static_cast<std::size_t>(count) > kMaxEntries)
    {
        error = "bad manifest header";
        return false;
    }

    for (std::int32_t index = 0; index < count; ++index)
    {
        PreloadEntry entry;
        const std::int32_t type = reader.Be32();
        entry.name = reader.String();

        for (std::int32_t & field : entry.image)
        {
            field = reader.Be32();
        }

        if (reader.failed || type < static_cast<std::int32_t>(PreloadType::Image) || type > static_cast<std::int32_t>(PreloadType::Particle))
        {
            error = "bad manifest entry " + std::to_string(index);
            return false;
        }

        entry.type = static_cast<PreloadType>(type);
        output.entries.push_back(std::move(entry));
    }

    if (reader.at != data.size())
    {
        error = "bytes after the manifest's last entry";
        return false;
    }

    return true;
}

std::vector<std::uint8_t> WritePreloadManifest(const PreloadManifest & manifest)
{
    std::vector<std::uint8_t> bytes;
    AppendBe32(bytes, static_cast<std::int32_t>(manifest.entries.size()));
    AppendString(bytes, manifest.name);

    for (const PreloadEntry & entry : manifest.entries)
    {
        AppendBe32(bytes, static_cast<std::int32_t>(entry.type));
        AppendString(bytes, entry.name);

        for (const std::int32_t field : entry.image)
        {
            AppendBe32(bytes, field);
        }
    }

    return bytes;
}

} // namespace assets
