// ================================================================================================
// File: main.cpp
// Brief: Re-export Doom 3 BFG assets in PS2-native form. The `ui` command converts the interface
// images a job file lists into paletted GSTX textures, with a report and previews; the `world`
// command cooks a map's .proc render geometry into a D3WD world file and its report; `map` cooks its
// entities and AAS; `sections` plans the sections a map too large for the heap is played in.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/aas_cook.h"
#include "assets/anim.h"
#include "assets/bimage.h"
#include "assets/bytes.h"
#include "assets/collision_file.h"
#include "assets/entity_defs.h"
#include "assets/glyph_set.h"
#include "assets/gui_refs.h"
#include "assets/json.h"
#include "assets/light.h"
#include "assets/lightmap.h"
#include "assets/map_cook.h"
#include "assets/map_entities.h"
#include "assets/material.h"
#include "assets/material_passes.h"
#include "assets/md5.h"
#include "assets/model_census.h"
#include "assets/skin.h"
#include "ps2/game/skin_table_format.h"
#include "ps2/renderer/quad_format.h"
#include "assets/png.h"
#include "assets/resources.h"
#include "assets/sections.h"
#include "assets/static_models.h"
#include "assets/texture_convert.h"
#include "assets/texture_pack.h"
#include "assets/world.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace
{
namespace fs = std::filesystem;
using namespace assets;

static constexpr std::size_t kMaxJobBytes = 16U * 1024U * 1024U;
// id's language files (english.lang is 551 KB).
static constexpr std::size_t kMaxLanguageBytes = 16U * 1024U * 1024U;
static constexpr std::size_t kMaxTextures = 256;
static constexpr std::size_t kMaxGlyphs = 1024;
static constexpr std::size_t kMaxGlyphSizes = 32;

struct TextureJob
{
    std::string name;
    std::string source;
    std::string output;
    // A decoded frame (a video's) beside the job file, width x height RGBA bytes, in place of a
    // BIMAGE from the containers; 'source' then only names it.
    std::string rgba;
    int width = 0;
    int height = 0;
    ConvertPolicy policy;
    std::vector<PlacementRequest> placements;
    // A glyph set renders the source font atlas's glyphs at these sizes instead of converting it.
    bool glyphSet = false;
    std::vector<GlyphMetrics> glyphs;
    std::vector<GlyphSizeRequest> glyphSizes;
};

static bool Fail(const std::string & message)
{
    std::cerr << "asset_reexport: " << message << '\n';
    return false;
}

static bool ReadFile(const fs::path & path, std::size_t limit, std::string & output)
{
    std::ifstream stream(path, std::ios::binary);

    if (!stream)
    {
        return Fail("cannot open " + path.string());
    }

    std::ostringstream text;
    text << stream.rdbuf();
    output = text.str();
    return output.size() <= limit || Fail("job file too large: " + path.string());
}

static bool WriteFile(const fs::path & path, const void * data, std::size_t bytes)
{
    std::FILE * stream = std::fopen(path.string().c_str(), "wb");

    if (stream == nullptr)
    {
        return Fail("cannot create " + path.string());
    }

    const bool written = bytes == 0 || std::fwrite(data, 1, bytes, stream) == bytes;
    return (std::fclose(stream) == 0 && written) || Fail("cannot write " + path.string());
}

// A plain file name: the job may not choose directories or escape the output root.
static bool SafeFileName(const std::string & name)
{
    if (name.empty() || name.size() > 128 || name.front() == '.')
    {
        return false;
    }

    for (const char character : name)
    {
        const bool valid = (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9') || character == '_' ||
                           character == '-' || character == '.';

        if (!valid)
        {
            return false;
        }
    }

    return true;
}

static bool GetRect(const JsonValue * value, Rect & output)
{
    if (value == nullptr || value->type != JsonValue::Type::Array || value->items.size() != 4)
    {
        return false;
    }

    int fields[4] = {};

    for (std::size_t index = 0; index < 4; ++index)
    {
        if (!value->items[index].IsInteger(0, kGstxMaxLogicalExtent))
        {
            return false;
        }

        fields[index] = static_cast<int>(value->items[index].number);
    }

    output = { fields[0], fields[1], fields[2], fields[3] };
    return true;
}

static bool GetNumber(const JsonValue & object, const char * key, double minimum, double maximum, double & output)
{
    const JsonValue * value = object.Find(key);

    if (value == nullptr)
    {
        return true;
    }

    if (value->type != JsonValue::Type::Number || value->number < minimum || value->number > maximum)
    {
        return Fail(std::string("policy field out of range: ") + key);
    }

    output = value->number;
    return true;
}

static bool GetInteger(const JsonValue & object, const char * key, int minimum, int maximum, int & output)
{
    const JsonValue * value = object.Find(key);

    if (value == nullptr)
    {
        return true;
    }

    if (!value->IsInteger(minimum, maximum))
    {
        return Fail(std::string("policy field out of range or not an integer: ") + key);
    }

    output = static_cast<int>(value->number);
    return true;
}

// Policy fields override the defaults they are applied to; unknown keys are refused.
static bool ApplyPolicy(const JsonValue & object, ConvertPolicy & policy)
{
    static const char * const kKeys[] = { "scale", "max_page_extent", "t4_max_rmse", "t4_max_error", "share_palettes",
                                          "group8_max_rmse", "group8_max_increase", "group4_max_rmse", "group4_max_increase",
                                          "group_max_error", "alpha_levels" };

    if (object.type != JsonValue::Type::Object)
    {
        return Fail("policy must be an object");
    }

    for (const std::string & key : object.keys)
    {
        if (std::find(std::begin(kKeys), std::end(kKeys), key) == std::end(kKeys))
        {
            return Fail("unknown policy field: " + key);
        }
    }

    int groupMaxError = policy.group8.maxError;

    if (!GetNumber(object, "scale", 0.01, 1.0, policy.scale) ||
        !GetInteger(object, "max_page_extent", 128, kGstxMaxPageExtent, policy.maxPageExtent) ||
        !GetNumber(object, "t4_max_rmse", 0.0, 255.0, policy.t4MaxRmse) || !GetInteger(object, "t4_max_error", 0, 255, policy.t4MaxError) ||
        !GetNumber(object, "group8_max_rmse", 0.0, 255.0, policy.group8.maxRmse) ||
        !GetNumber(object, "group8_max_increase", 0.0, 255.0, policy.group8.maxIncrease) ||
        !GetNumber(object, "group4_max_rmse", 0.0, 255.0, policy.group4.maxRmse) ||
        !GetNumber(object, "group4_max_increase", 0.0, 255.0, policy.group4.maxIncrease) ||
        !GetInteger(object, "group_max_error", 0, 255, groupMaxError) || !GetInteger(object, "alpha_levels", 2, 16, policy.alphaLevels))
    {
        return false;
    }

    policy.group8.maxError = groupMaxError;
    policy.group4.maxError = groupMaxError;

    if (policy.maxPageExtent % 128 != 0)
    {
        return Fail("max_page_extent must be a multiple of 128");
    }

    if (const JsonValue * share = object.Find("share_palettes"))
    {
        if (share->type != JsonValue::Type::Boolean)
        {
            return Fail("share_palettes must be a boolean");
        }

        policy.sharePalettes = share->boolean;
    }

    return true;
}

// "glyphs": {"glyphs": [{"codepoint", "s", "t", "width", "height", "left", "top"}, ...],
//            "sizes": [{"scale": [x, y], "stroke_weight": w}, ...]}, glyphs in codepoint order.
static bool ParseGlyphSet(const JsonValue & object, TextureJob & texture)
{
    const JsonValue * glyphs = object.Find("glyphs");
    const JsonValue * sizes = object.Find("sizes");

    if (object.type != JsonValue::Type::Object || glyphs == nullptr || glyphs->type != JsonValue::Type::Array ||
        glyphs->items.empty() || glyphs->items.size() > kMaxGlyphs || sizes == nullptr || sizes->type != JsonValue::Type::Array ||
        sizes->items.empty() || sizes->items.size() > kMaxGlyphSizes)
    {
        return Fail("glyph set needs 1-1024 glyphs and 1-32 sizes: " + texture.name);
    }

    for (const JsonValue & item : glyphs->items)
    {
        static const char * const kFields[] = { "codepoint", "s", "t", "width", "height", "left", "top" };
        int values[7] = {};

        for (std::size_t field = 0; field < 7; ++field)
        {
            const JsonValue * value = item.Find(kFields[field]);
            const int minimum = field == 0 ? 0 : (field >= 5 ? -4096 : 0);
            const int maximum = field == 0 ? 0x10FFFF : 4096;

            if (item.type != JsonValue::Type::Object || value == nullptr || !value->IsInteger(minimum, maximum))
            {
                return Fail(std::string("glyph field missing or out of range: ") + kFields[field] + " in " + texture.name);
            }

            values[field] = static_cast<int>(value->number);
        }

        texture.glyphs.push_back({ static_cast<std::uint32_t>(values[0]), values[1], values[2], values[3], values[4], values[5], values[6] });
    }

    for (const JsonValue & item : sizes->items)
    {
        const JsonValue * scale = item.Find("scale");
        GlyphSizeRequest request;

        if (item.type != JsonValue::Type::Object || scale == nullptr || scale->type != JsonValue::Type::Array || scale->items.size() != 2 ||
            scale->items[0].type != JsonValue::Type::Number || scale->items[1].type != JsonValue::Type::Number ||
            !GetNumber(item, "stroke_weight", 0.0, 16.0, request.strokeWeight))
        {
            return Fail("glyph size needs a scale pair and a stroke weight: " + texture.name);
        }

        if (item.Find("coverage_gain") != nullptr && !GetNumber(item, "coverage_gain", 1.0, 4.0, request.coverageGain))
        {
            return Fail("glyph size coverage_gain out of range: " + texture.name);
        }

        request.scaleX = scale->items[0].number;
        request.scaleY = scale->items[1].number;
        texture.glyphSizes.push_back(request);
    }

    texture.glyphSet = true;
    return true;
}

static bool ParseJob(const JsonValue & root, std::vector<std::string> & containers, std::vector<TextureJob> & textures)
{
    const JsonValue * version = root.Find("version");

    if (root.type != JsonValue::Type::Object || version == nullptr || !version->IsInteger(1, 1))
    {
        return Fail("job must be an object with version 1");
    }

    containers = { "_common.resources", "_ordered.resources" };

    if (const JsonValue * list = root.Find("containers"))
    {
        containers.clear();

        if (list->type != JsonValue::Type::Array || list->items.empty())
        {
            return Fail("containers must be a non-empty array");
        }

        for (const JsonValue & item : list->items)
        {
            if (item.type != JsonValue::Type::String || !SafeFileName(item.text))
            {
                return Fail("container names must be plain file names");
            }

            containers.push_back(item.text);
        }
    }

    ConvertPolicy defaults;

    if (const JsonValue * policy = root.Find("policy"); policy != nullptr && !ApplyPolicy(*policy, defaults))
    {
        return false;
    }

    const JsonValue * list = root.Find("textures");

    if (list == nullptr || list->type != JsonValue::Type::Array || list->items.empty() || list->items.size() > kMaxTextures)
    {
        return Fail("textures must be a non-empty array of at most 256 entries");
    }

    for (const JsonValue & item : list->items)
    {
        const JsonValue * name = item.Find("name");
        const JsonValue * source = item.Find("source");
        const JsonValue * output = item.Find("output");

        if (item.type != JsonValue::Type::Object || name == nullptr || name->type != JsonValue::Type::String ||
            source == nullptr || source->type != JsonValue::Type::String || output == nullptr ||
            output->type != JsonValue::Type::String || !SafeFileName(output->text))
        {
            return Fail("each texture needs a name, a source resource and a plain output file name");
        }

        TextureJob texture;
        texture.name = name->text;
        texture.source = source->text;
        texture.output = output->text;
        texture.policy = defaults;

        for (const TextureJob & previous : textures)
        {
            if (previous.output == texture.output)
            {
                return Fail("duplicate texture output: " + texture.output);
            }
        }

        if (const JsonValue * policy = item.Find("policy"); policy != nullptr && !ApplyPolicy(*policy, texture.policy))
        {
            return false;
        }

        const JsonValue * width = item.Find("width");
        const JsonValue * height = item.Find("height");

        if ((width != nullptr && !width->IsInteger(1, kGstxMaxLogicalExtent)) || (height != nullptr && !height->IsInteger(1, kGstxMaxLogicalExtent)))
        {
            return Fail("texture dimensions out of range: " + texture.name);
        }

        texture.width = width != nullptr ? static_cast<int>(width->number) : 0;
        texture.height = height != nullptr ? static_cast<int>(height->number) : 0;

        if (const JsonValue * rgba = item.Find("rgba"))
        {
            if (rgba->type != JsonValue::Type::String || !SafeFileName(rgba->text) || texture.width == 0 || texture.height == 0)
            {
                return Fail("an rgba source needs a plain file name and the texture's dimensions: " + texture.name);
            }

            texture.rgba = rgba->text;
        }

        if (const JsonValue * placements = item.Find("placements"))
        {
            if (placements->type != JsonValue::Type::Array || placements->items.size() > static_cast<std::size_t>(kGstxMaxPlacements))
            {
                return Fail("placements must be an array of at most 1024 entries: " + texture.name);
            }

            for (const JsonValue & entry : placements->items)
            {
                PlacementRequest request;

                if (entry.type != JsonValue::Type::Object || !GetRect(entry.Find("match"), request.match) ||
                    !GetRect(entry.Find("source"), request.source))
                {
                    return Fail("placement needs match and source rectangles: " + texture.name);
                }

                if (const JsonValue * scale = entry.Find("scale"))
                {
                    if (scale->type != JsonValue::Type::Number || scale->number <= 0.0 || scale->number > 1.0)
                    {
                        return Fail("placement scale out of range: " + texture.name);
                    }

                    request.scale = scale->number;
                }

                if (const JsonValue * gain = entry.Find("color_gain"))
                {
                    if (gain->type != JsonValue::Type::Number || gain->number < 1.0 || gain->number > 4.0)
                    {
                        return Fail("placement color_gain out of range: " + texture.name);
                    }

                    request.colorGain = gain->number;
                }

                texture.placements.push_back(request);
            }
        }

        if (const JsonValue * glyphs = item.Find("glyphs"))
        {
            if (!texture.placements.empty() || texture.width != 0 || texture.height != 0 || !texture.rgba.empty() ||
                !ParseGlyphSet(*glyphs, texture))
            {
                return Fail("a glyph set takes no placements or dimensions: " + texture.name);
            }
        }

        textures.push_back(std::move(texture));
    }

    return true;
}

static std::string RectJson(const Rect & rect)
{
    return "[" + std::to_string(rect.x) + ", " + std::to_string(rect.y) + ", " + std::to_string(rect.width) + ", " +
           std::to_string(rect.height) + "]";
}

static std::string Number(double value)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.4f", value);
    return text;
}

static const char * FormatName(IndexFormat format)
{
    return format == IndexFormat::T8 ? "psmt8" : "psmt4";
}

// The source as the converted texture covers it: match rectangles only, transparent elsewhere.
static RgbaImage MatchedSource(const RgbaImage & image, const GstxTexture & texture)
{
    RgbaImage output;
    output.Allocate(image.width, image.height);

    for (const GstxPlacement & placement : texture.placements)
    {
        for (int y = placement.match.y; y < placement.match.y + placement.match.height; ++y)
        {
            for (int x = placement.match.x; x < placement.match.x + placement.match.width; ++x)
            {
                std::copy(image.At(x, y), image.At(x, y) + 4, output.At(x, y));
            }
        }
    }

    return output;
}

static bool ConvertUi(const fs::path & data, const fs::path & jobPath, const fs::path & output, const fs::path & previews)
{
    std::string text;
    JsonValue root;
    std::string error;
    std::vector<std::string> containerNames;
    std::vector<TextureJob> textures;

    if (!ReadFile(jobPath, kMaxJobBytes, text) || (!ParseJson(text, root, error) && Fail("job: " + error)) ||
        !ParseJob(root, containerNames, textures))
    {
        return false;
    }

    std::vector<fs::path> containers;

    for (const std::string & name : containerNames)
    {
        containers.push_back(data / name);
    }

    ResourceCatalog catalog;

    if (!catalog.Open(containers, error))
    {
        return Fail(error);
    }

    std::error_code status;
    fs::create_directories(output, status);

    if (status || (!previews.empty() && (fs::create_directories(previews, status), status)))
    {
        return Fail("cannot create output directories");
    }

    std::string report = "{\n  \"version\": 1,\n  \"textures\": [";
    std::size_t totalFile = 0;
    std::size_t totalDecoded = 0;
    std::size_t totalVram = 0;

    for (std::size_t index = 0; index < textures.size(); ++index)
    {
        const TextureJob & job = textures[index];
        const auto started = std::chrono::steady_clock::now();
        std::vector<std::uint8_t> bytes;
        RgbaImage image;
        ConvertResult result;
        std::vector<std::uint8_t> file;
        GstxSizes sizes;
        GstxTexture check;

        if (!job.rgba.empty())
        {
            const std::size_t expected = static_cast<std::size_t>(job.width) * static_cast<std::size_t>(job.height) * 4U;
            std::string pixels;

            if (!ReadFile(jobPath.parent_path() / job.rgba, expected, pixels) || pixels.size() != expected)
            {
                return Fail(job.name + ": the rgba source is not " + std::to_string(expected) + " bytes");
            }

            image.Allocate(job.width, job.height);
            std::copy(pixels.begin(), pixels.end(), image.pixels.begin());
        }
        else if (!catalog.Read(job.source, bytes, error) || !DecodeBimage(bytes, 0, image, error))
        {
            return Fail(job.name + ": " + error);
        }

        if ((job.width != 0 && job.width != image.width) || (job.height != 0 && job.height != image.height))
        {
            return Fail(job.name + ": source dimensions differ from the job");
        }

        GlyphSetResult glyphSet;

        if (job.glyphSet)
        {
            if (!RenderGlyphSet(image, job.glyphs, job.glyphSizes, job.policy.maxPageExtent, glyphSet, error))
            {
                return Fail(job.name + ": " + error);
            }

            result.texture = glyphSet.texture;
            result.placements = glyphSet.placements;
            result.alphaOnly = true;
        }
        else if (!ConvertTexture(image, job.placements, job.policy, result, error))
        {
            return Fail(job.name + ": " + error);
        }

        if (!WriteGstx(result.texture, file, sizes, error) || !ReadGstx(file, check, error))
        {
            return Fail(job.name + ": " + error);
        }

        if (!WriteFile(output / job.output, file.data(), file.size()))
        {
            return false;
        }

        if (!previews.empty())
        {
            const std::string stem = job.output.substr(0, job.output.rfind('.'));

            // A glyph set's logical space is its sheet of pre-rendered bitmaps, not the source atlas.
            if ((!job.glyphSet && !WritePng(previews / (stem + ".original.png"), MatchedSource(image, check), error)) ||
                !WritePng(previews / (stem + ".converted.png"), RenderGstx(check), error))
            {
                return Fail(error);
            }
        }

        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        int t4 = 0;
        int t8 = 0;
        report += index == 0 ? "\n" : ",\n";
        report += "    {\n      \"name\": " + JsonString(job.name) + ",\n      \"source\": " + JsonString(job.source) +
                  ",\n      \"output\": " + JsonString(job.output) + ",\n      \"logical\": [" + std::to_string(check.logicalWidth) + ", " +
                  std::to_string(check.logicalHeight) + "],\n      \"source_bytes\": " + std::to_string(bytes.size()) +
                  ",\n      \"file_bytes\": " + std::to_string(sizes.fileBytes) + ",\n      \"table_bytes\": " +
                  std::to_string(sizes.tableBytes) + ",\n      \"decoded_bytes\": " + std::to_string(sizes.decodedBytes) +
                  ",\n      \"vram_bytes\": " + std::to_string(sizes.vramBytes) + ",\n      \"alpha_only\": " +
                  (result.alphaOnly ? "true" : "false") + ",\n      \"seconds\": " + Number(seconds) + ",\n      \"pages\": [";

        for (std::size_t page = 0; page < check.pages.size(); ++page)
        {
            report += (page == 0 ? "" : ", ") + std::string("{\"width\": ") + std::to_string(check.pages[page].width) +
                      ", \"height\": " + std::to_string(check.pages[page].height) + ", \"format\": \"" +
                      FormatName(check.pages[page].format) + "\"}";
        }

        report += "],\n      \"cluts\": [";

        for (std::size_t clut = 0; clut < check.cluts.size(); ++clut)
        {
            report += (clut == 0 ? "" : ", ") + std::to_string(check.cluts[clut].texels.size());
        }

        report += "],\n      \"placements\": [";

        for (std::size_t placement = 0; placement < result.placements.size(); ++placement)
        {
            const PlacementResult & entry = result.placements[placement];
            (entry.format == IndexFormat::T4 ? t4 : t8) += 1;
            report += (placement == 0 ? "\n" : ",\n") + std::string("        {\"match\": ") + RectJson(entry.placement.match) +
                      ", \"source\": " + RectJson(entry.placement.source) + ", \"dest\": " + RectJson(entry.placement.dest) +
                      ", \"page\": " + std::to_string(entry.placement.page) + ", \"clut\": " + std::to_string(entry.placement.clut) +
                      ", \"format\": \"" + FormatName(entry.format) + "\", \"rmse\": " + Number(entry.quality.rmse) +
                      ", \"max_error\": " + std::to_string(entry.quality.maxError) + ", \"over8\": " + Number(entry.quality.over8) + "}";
        }

        report += "\n      ],\n      \"psmt4_placements\": " + std::to_string(t4) + ",\n      \"psmt8_placements\": " + std::to_string(t8);

        if (job.glyphSet)
        {
            report += ",\n      \"glyph_set\": [";

            for (std::size_t size = 0; size < glyphSet.sizes.size(); ++size)
            {
                const GlyphSizeResult & entry = glyphSet.sizes[size];
                report += (size == 0 ? "\n" : ",\n") + std::string("        {\"stroke_weight\": ") + Number(entry.request.strokeWeight) +
                          ", \"glyphs\": [";

                for (std::size_t glyph = 0; glyph < entry.glyphs.size(); ++glyph)
                {
                    const PrerenderedGlyphResult & item = entry.glyphs[glyph];
                    report += (glyph == 0 ? "" : ", ") + std::string("{\"codepoint\": ") + std::to_string(item.codepoint) +
                              ", \"rect\": " + (item.rect.width == 0 ? std::string("null") : RectJson(item.rect)) +
                              ", \"outline\": " + (item.outline ? "true" : "false") + ", \"origin\": [" + std::to_string(item.originX) +
                              ", " + std::to_string(item.originY) + "]}";
                }

                report += "]}";
            }

            report += "\n      ]";
        }

        report += "\n    }";
        totalFile += sizes.fileBytes;
        totalDecoded += sizes.decodedBytes;
        totalVram += sizes.vramBytes;
        std::cout << job.name << ": " << image.width << "x" << image.height << " -> " << check.pages.size() << " page(s), "
                  << check.cluts.size() << " CLUT(s), " << t8 << " psmt8 / " << t4 << " psmt4 placement(s), " << sizes.fileBytes
                  << " bytes on disc, " << sizes.decodedBytes << " in memory\n";
    }

    report += "\n  ],\n  \"file_bytes\": " + std::to_string(totalFile) + ",\n  \"decoded_bytes\": " + std::to_string(totalDecoded) +
              ",\n  \"vram_bytes\": " + std::to_string(totalVram) + "\n}\n";
    return WriteFile(output / "report.json", report.data(), report.size());
}

// ------------------------------------------------------------------------------------------------
// World
// ------------------------------------------------------------------------------------------------

static constexpr std::size_t kMaxProcBytes = 256U * 1024U * 1024U;

static bool GetColor(const JsonValue * value, std::array<float, 3> & output)
{
    if (value == nullptr || value->type != JsonValue::Type::Array || value->items.size() != 3)
    {
        return false;
    }

    for (std::size_t index = 0; index < 3; ++index)
    {
        const JsonValue & item = value->items[index];

        if (item.type != JsonValue::Type::Number || item.number < 0.0 || item.number > 2.0)
        {
            return false;
        }

        output[index] = static_cast<float>(item.number);
    }

    return true;
}

// A relative path below --data: no '..', no leading slash, no backslashes.
static bool RelativeDataPath(const JsonValue * value)
{
    return value != nullptr && value->type == JsonValue::Type::String && !value->text.empty() && value->text.size() <= 128 &&
           value->text.find("..") == std::string::npos && value->text.front() != '/' && value->text.find('\\') == std::string::npos;
}

// The job's optional texture stage: where id's materials are, and the cook policy.
struct WorldTextureJob
{
    bool enabled = false;
    std::vector<std::string> materialContainers;
    TexturePolicy policy;
    // Bump maps baked into the diffuse (off at amplitude 0).
    CavityPolicy cavity;
    // The sky box's faces: one level of this size, a power of two. The sky is magnified on every
    // screen (a face spans more than 90 degrees of a 640-pixel view), so mips would never draw.
    int skyExtent = 128;
    // A projected light's image: one level of at most this size. A flashlight spreads it over a wall.
    int projectorExtent = 256;
    // Image paths (prefixes under generated/images/) cooked at their source size, for what the player sees
    // up close (an arcade cabinet's screen and panel): the job's scale does not apply to them.
    std::vector<std::string> fullResolution;
};

// Whether an image (its bimage path, generated/images/<name>#__<flags>.bimage) is one the job keeps at its
// source size.
static bool FullResolutionImage(const WorldTextureJob & job, const std::string & image)
{
    static constexpr std::string_view kPrefix = "generated/images/";
    const std::string_view path = std::string_view(image).substr(image.starts_with(kPrefix) ? kPrefix.size() : 0);

    for (const std::string & prefix : job.fullResolution)
    {
        if (path.starts_with(prefix))
        {
            return true;
        }
    }

    return false;
}

// A bumped material's own bake settings (BumpSource's): the job's 'material_settings' by name.
struct BumpMaterialSettings
{
    bool dither = true;
    float strength = 1.0f;
};

// The surfaces drawn with a relit palette (docs/plans/BUMP_MAPPING.md): a mesh's surface whose material
// both lists name, lowercase. 'mips' gives their index textures mips (the view weapons, always near,
// have none).
struct WorldBumpJob
{
    std::set<std::string> meshes;
    std::set<std::string> materials;
    std::map<std::string, BumpMaterialSettings> settings;
    bool mips = false;
};

// A bumped surface's bake, for the D3TX's index textures and its report.
struct CookedBump
{
    std::string mesh;
    std::uint32_t surface = 0;
    std::string material;
    BumpBake bake;
};

static bool ParseBumpJob(const JsonValue * value, WorldBumpJob & output)
{
    output = WorldBumpJob();

    if (value == nullptr)
    {
        return true;
    }

    if (value->type != JsonValue::Type::Object)
    {
        return Fail("bump must be an object");
    }

    for (const std::string & key : value->keys)
    {
        if (key != "meshes" && key != "materials" && key != "material_settings" && key != "mips")
        {
            return Fail("unknown bump field: " + key);
        }
    }

    for (const char * key : { "meshes", "materials" })
    {
        const JsonValue * list = value->Find(key);

        if (list == nullptr || list->type != JsonValue::Type::Array || list->items.empty())
        {
            return Fail(std::string("bump.") + key + " must be a non-empty array of names");
        }

        for (const JsonValue & item : list->items)
        {
            if (item.type != JsonValue::Type::String || item.text.empty())
            {
                return Fail(std::string("bump.") + key + " must be a non-empty array of names");
            }

            std::string name = item.text;
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
            (std::string_view(key) == "meshes" ? output.meshes : output.materials).insert(name);
        }
    }

    if (const JsonValue * mips = value->Find("mips"))
    {
        if (mips->type != JsonValue::Type::Boolean)
        {
            return Fail("bump.mips must be true or false");
        }

        output.mips = mips->boolean;
    }

    // { "<material>": { "dither": false, "strength": 0.5 } }, each a material the list names.
    if (const JsonValue * settings = value->Find("material_settings"))
    {
        if (settings->type != JsonValue::Type::Object)
        {
            return Fail("bump.material_settings must map material names to settings");
        }

        for (std::size_t index = 0; index < settings->keys.size(); ++index)
        {
            std::string name = settings->keys[index];
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
            const JsonValue & entry = settings->items[index];

            if (output.materials.count(name) == 0 || entry.type != JsonValue::Type::Object)
            {
                return Fail("bump.material_settings: " + settings->keys[index] + " is not an object for a listed material");
            }

            for (const std::string & key : entry.keys)
            {
                if (key != "dither" && key != "strength")
                {
                    return Fail("unknown bump.material_settings field: " + key);
                }
            }

            BumpMaterialSettings & material = output.settings[name];

            if (const JsonValue * dither = entry.Find("dither"))
            {
                if (dither->type != JsonValue::Type::Boolean)
                {
                    return Fail("bump.material_settings dither must be true or false");
                }

                material.dither = dither->boolean;
            }

            double strength = 1.0;

            if (!GetNumber(entry, "strength", 0.0, 1.0, strength))
            {
                return false;
            }

            material.strength = static_cast<float>(strength);
        }
    }

    return true;
}

static bool ParseTextureJob(const JsonValue & value, WorldTextureJob & output)
{
    if (value.type != JsonValue::Type::Object)
    {
        return Fail("textures must be an object");
    }

    for (const std::string & key : value.keys)
    {
        if (key != "material_containers" && key != "scale" && key != "min_extent" && key != "max_extent" && key != "min_mip_extent" &&
            key != "cavity" && key != "cavity_light" && key != "sky_extent" && key != "full_resolution")
        {
            return Fail("unknown textures field: " + key);
        }
    }

    const JsonValue * list = value.Find("material_containers");

    if (list == nullptr || list->type != JsonValue::Type::Array || list->items.empty())
    {
        return Fail("textures.material_containers must be a non-empty array");
    }

    for (const JsonValue & item : list->items)
    {
        if (!RelativeDataPath(&item))
        {
            return Fail("textures.material_containers must be relative paths without '..'");
        }

        output.materialContainers.push_back(item.text);
    }

    if (const JsonValue * scale = value.Find("scale"))
    {
        if (scale->type != JsonValue::Type::Number || scale->number <= 0.0 || scale->number > 1.0)
        {
            return Fail("textures.scale must be in (0, 1]");
        }

        output.policy.scale = scale->number;
    }

    if (const JsonValue * extent = value.Find("min_extent"))
    {
        if (!extent->IsInteger(1, kGstxV2MaxExtent))
        {
            return Fail("textures.min_extent must be an integer from 1 to 512");
        }

        output.policy.minExtent = static_cast<int>(extent->number);
    }

    if (const JsonValue * extent = value.Find("max_extent"))
    {
        if (!extent->IsInteger(1, kGstxV2MaxExtent) || static_cast<int>(extent->number) < output.policy.minExtent)
        {
            return Fail("textures.max_extent must be an integer from min_extent to 512");
        }

        output.policy.maxExtent = static_cast<int>(extent->number);
    }

    if (const JsonValue * extent = value.Find("min_mip_extent"))
    {
        if (!extent->IsInteger(1, 512))
        {
            return Fail("textures.min_mip_extent must be an integer from 1 to 512");
        }

        output.policy.minMipExtent = static_cast<int>(extent->number);
    }

    if (const JsonValue * cavity = value.Find("cavity"))
    {
        if (cavity->type != JsonValue::Type::Number || cavity->number < 0.0 || cavity->number > 2.0)
        {
            return Fail("textures.cavity must be a number in [0, 2]");
        }

        output.cavity.amplitude = static_cast<float>(cavity->number);
    }

    if (value.Find("cavity_light") != nullptr &&
        (!GetColor(value.Find("cavity_light"), output.cavity.light) || output.cavity.light[2] <= 0.0f))
    {
        return Fail("textures.cavity_light must be three numbers with z above 0");
    }

    if (const JsonValue * extent = value.Find("sky_extent"))
    {
        const int size = extent->IsInteger(8, 256) ? static_cast<int>(extent->number) : 0;

        if (size == 0 || (size & (size - 1)) != 0)
        {
            return Fail("textures.sky_extent must be a power of two from 8 to 256");
        }

        output.skyExtent = size;
    }

    if (const JsonValue * prefixes = value.Find("full_resolution"))
    {
        if (prefixes->type != JsonValue::Type::Array)
        {
            return Fail("textures.full_resolution must be an array of image path prefixes");
        }

        for (const JsonValue & item : prefixes->items)
        {
            if (!RelativeDataPath(&item))
            {
                return Fail("textures.full_resolution must be relative image paths without '..'");
            }

            output.fullResolution.push_back(item.text);
        }
    }

    output.enabled = true;
    return true;
}

struct WorldLightingJob
{
    bool enabled = false;
    // The map script (inside the containers) the light classes read; empty for none.
    std::string script;
    // r_lightScale's default.
    float lightScale = 3.0f;
    // Off, no light casts shadows (to judge occlusion in the bake).
    bool shadows = true;
    // Merge the static func_static brush models into the area models before the bake.
    bool staticModels = false;
    // With staticModels, merge the static func_statics' mesh models (.lwo, .ase) too, lit per vertex.
    bool meshModels = false;
    // Alpha-tested surfaces (grates, fences, perforated panels) cast their pattern: shadow rays read
    // their coverage (noShadows aside). Off, they cast whole or, with noShadows, nothing, as id's do.
    bool alphaShadows = false;
    LightmapPolicy policy;
};

static bool ParseLightingJob(const JsonValue & value, WorldLightingJob & output)
{
    if (value.type != JsonValue::Type::Object)
    {
        return Fail("lighting must be an object");
    }

    for (const std::string & key : value.keys)
    {
        if (key != "script" && key != "light_scale" && key != "luxel_size" && key != "shadow_samples" && key != "chart_angle" &&
            key != "ray_offset" && key != "min_exposure" && key != "flat_steps" && key != "shadows" && key != "static_models" &&
            key != "mesh_models" && key != "chroma_edge" && key != "chroma_error" && key != "probe_spacing" && key != "probe_height" &&
            key != "probe_facing" && key != "probe_spread" && key != "probe_ceiling" &&
            key != "alpha_shadows" && key != "pattern_luxel")
        {
            return Fail("unknown lighting field: " + key);
        }
    }

    if (const JsonValue * script = value.Find("script"))
    {
        if (!RelativeDataPath(script))
        {
            return Fail("lighting.script must be a relative path without '..'");
        }

        output.script = script->text;
    }

    struct Range
    {
        const char * key;
        double minimum;
        double maximum;
        float * target;
    };

    const Range ranges[] = {
        { "light_scale", 0.0, 16.0, &output.lightScale },
        { "luxel_size", 1.0, 256.0, &output.policy.luxelSize },
        { "chart_angle", 0.0, 89.0, &output.policy.chartAngle },
        { "ray_offset", 0.0, 16.0, &output.policy.rayOffset },
        { "min_exposure", 0.01, 1.99, &output.policy.minExposure },
        { "chroma_edge", 0.0, 4096.0, &output.policy.chromaEdge },
        { "chroma_error", 0.001, 1.0, &output.policy.chromaError },
        { "probe_spacing", 0.0, 512.0, &output.policy.probeSpacing },
        { "probe_height", 1.0, 1024.0, &output.policy.probeHeight },
        { "probe_facing", 0.0, 1.0, &output.policy.probeFacing },
        { "probe_spread", 0.0, 64.0, &output.policy.probeSpread },
        { "probe_ceiling", 1.0, 65536.0, &output.policy.probeCeiling },
    };

    for (const Range & range : ranges)
    {
        if (const JsonValue * number = value.Find(range.key))
        {
            if (number->type != JsonValue::Type::Number || number->number < range.minimum || number->number > range.maximum)
            {
                return Fail(std::string("lighting.") + range.key + " must be a number from " + Number(range.minimum) + " to " + Number(range.maximum));
            }

            *range.target = static_cast<float>(number->number);
        }
    }

    if (output.policy.probeSpacing != 0.0f && output.policy.probeSpacing < 8.0f)
    {
        return Fail("lighting.probe_spacing must be 0 (no probes) or at least 8");
    }

    if (const JsonValue * samples = value.Find("shadow_samples"))
    {
        if (!samples->IsInteger(1, 4) || (samples->number != 1.0 && samples->number != 4.0))
        {
            return Fail("lighting.shadow_samples must be 1 or 4");
        }

        output.policy.shadowSamples = static_cast<int>(samples->number);
    }

    if (const JsonValue * shadows = value.Find("shadows"))
    {
        if (shadows->type != JsonValue::Type::Boolean)
        {
            return Fail("lighting.shadows must be true or false");
        }

        output.shadows = shadows->boolean;
    }

    if (const JsonValue * staticModels = value.Find("static_models"))
    {
        if (staticModels->type != JsonValue::Type::Boolean)
        {
            return Fail("lighting.static_models must be true or false");
        }

        output.staticModels = staticModels->boolean;
    }

    if (const JsonValue * meshModels = value.Find("mesh_models"))
    {
        if (meshModels->type != JsonValue::Type::Boolean)
        {
            return Fail("lighting.mesh_models must be true or false");
        }

        output.meshModels = meshModels->boolean;
    }

    if (const JsonValue * alphaShadows = value.Find("alpha_shadows"))
    {
        if (alphaShadows->type != JsonValue::Type::Boolean)
        {
            return Fail("lighting.alpha_shadows must be true or false");
        }

        output.alphaShadows = alphaShadows->boolean;
    }

    if (const JsonValue * patternLuxel = value.Find("pattern_luxel"))
    {
        if (patternLuxel->type != JsonValue::Type::Number || patternLuxel->number < 0.0)
        {
            return Fail("lighting.pattern_luxel must be a number of units, 0 or more");
        }

        output.policy.patternLuxel = static_cast<float>(patternLuxel->number);
    }

    if (const JsonValue * steps = value.Find("flat_steps"))
    {
        if (!steps->IsInteger(0, 16))
        {
            return Fail("lighting.flat_steps must be an integer from 0 to 16");
        }

        output.policy.flatSteps = static_cast<int>(steps->number);
    }

    output.enabled = true;
    return true;
}

static bool ParseWorldJob(const JsonValue & root, std::string & map, std::vector<std::string> & containers, WorldPolicy & policy,
                          WorldTextureJob & textures, WorldLightingJob & lighting, std::vector<std::string> * sections = nullptr)
{
    const JsonValue * version = root.Find("version");

    if (root.type != JsonValue::Type::Object || version == nullptr || !version->IsInteger(1, 1))
    {
        return Fail("world job must be an object with version 1");
    }

    for (const std::string & key : root.keys)
    {
        if (key != "version" && key != "map" && key != "containers" && key != "shading" && key != "default_color" &&
            key != "material_tint" && key != "materials" && key != "textures" && key != "lighting" && key != "sections" && key != "proc" &&
            key != "extra_materials" && key != "models" && key != "entity_meshes" && key != "projected_lights" &&
            key != "dynamic_lights" && key != "extra_classes" && key != "bump")
        {
            return Fail("unknown world job field: " + key);
        }
    }

    // A map read from a .proc beside the job (the authored graybox under a retail job's --data), and
    // materials no surface draws that the world's tables and its D3TX still carry (R4's model scene).
    if (const JsonValue * proc = root.Find("proc"); proc != nullptr && (proc->type != JsonValue::Type::String || proc->text.empty()))
    {
        return Fail("proc must name a .proc file relative to the job");
    }

    if (const JsonValue * meshes = root.Find("entity_meshes"); meshes != nullptr && meshes->type != JsonValue::Type::Boolean)
    {
        return Fail("entity_meshes must be true or false");
    }

    if (const JsonValue * lights = root.Find("projected_lights"))
    {
        bool valid = lights->type == JsonValue::Type::Array;

        for (const JsonValue & item : valid ? lights->items : std::vector<JsonValue>())
        {
            valid = valid && item.type == JsonValue::Type::String && !item.text.empty();
        }

        if (!valid)
        {
            return Fail("projected_lights must be an array of entityDef names");
        }
    }

    if (const JsonValue * dynamic = root.Find("dynamic_lights"); dynamic != nullptr && dynamic->type != JsonValue::Type::Boolean)
    {
        return Fail("dynamic_lights must be true or false");
    }

    if (const JsonValue * models = root.Find("models"))
    {
        if (models->type != JsonValue::Type::Array)
        {
            return Fail("models must be an array of md5 mesh names");
        }

        for (const JsonValue & item : models->items)
        {
            if (item.type != JsonValue::Type::String || item.text.empty())
            {
                return Fail("models must be an array of md5 mesh names");
            }
        }
    }

    if (const JsonValue * extra = root.Find("extra_materials"))
    {
        if (extra->type != JsonValue::Type::Array)
        {
            return Fail("extra_materials must be an array of material names");
        }

        for (const JsonValue & item : extra->items)
        {
            if (item.type != JsonValue::Type::String || item.text.empty())
            {
                return Fail("extra_materials must be an array of material names");
            }

            std::string material = item.text;

            for (char & c : material)
            {
                c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
            }

            policy.extraMaterials.push_back(std::move(material));
        }
    }

    const JsonValue * name = root.Find("map");

    // Without its extension: <map>.proc below --data, or generated/<map>.bproc in the containers.
    if (!RelativeDataPath(name))
    {
        return Fail("map must be a relative path without '..'");
    }

    map = name->text;
    containers.clear();

    // Retail maps: the .resources containers below --data that hold the binary cache, later ones
    // winning as the engine's lookup does.
    if (const JsonValue * list = root.Find("containers"))
    {
        if (list->type != JsonValue::Type::Array || list->items.empty())
        {
            return Fail("containers must be a non-empty array");
        }

        for (const JsonValue & item : list->items)
        {
            if (!RelativeDataPath(&item))
            {
                return Fail("containers must be relative paths without '..'");
            }

            containers.push_back(item.text);
        }
    }

    if (const JsonValue * shading = root.Find("shading"))
    {
        const JsonValue * ambient = shading->type == JsonValue::Type::Object ? shading->Find("ambient") : nullptr;

        if (shading->type != JsonValue::Type::Object || shading->keys.size() != 2 || !GetColor(shading->Find("light"), policy.light) ||
            ambient == nullptr || ambient->type != JsonValue::Type::Number || ambient->number < 0.0 || ambient->number > 1.0)
        {
            return Fail("shading must hold a light direction and an ambient level in [0, 1]");
        }

        policy.ambient = static_cast<float>(ambient->number);
    }

    if (root.Find("default_color") != nullptr && !GetColor(root.Find("default_color"), policy.defaultColor))
    {
        return Fail("default_color must be three numbers in [0, 2]");
    }

    if (const JsonValue * tint = root.Find("material_tint"))
    {
        if (tint->type != JsonValue::Type::Number || tint->number < 0.0 || tint->number > 1.0)
        {
            return Fail("material_tint must be a number in [0, 1]");
        }

        policy.tint = static_cast<float>(tint->number);
    }

    if (const JsonValue * texturesValue = root.Find("textures"))
    {
        if (!ParseTextureJob(*texturesValue, textures))
        {
            return false;
        }
    }

    if (const JsonValue * lightingValue = root.Find("lighting"))
    {
        if (!ParseLightingJob(*lightingValue, lighting))
        {
            return false;
        }

        // The pages travel in the D3TX; the bake reads the light materials the textures section names.
        if (!textures.enabled || containers.empty())
        {
            return Fail("lighting needs a textures section and the map's containers");
        }
    }

    if (const JsonValue * materials = root.Find("materials"))
    {
        if (materials->type != JsonValue::Type::Object)
        {
            return Fail("materials must map names to colours");
        }

        for (std::size_t index = 0; index < materials->keys.size(); ++index)
        {
            WorldMaterialColor entry;
            entry.material = materials->keys[index];

            if (!GetColor(&materials->items[index], entry.color))
            {
                return Fail("bad colour for material " + entry.material);
            }

            policy.colors.push_back(std::move(entry));
        }
    }

    // The doors a map too large for the heap is cut into sections at (door teams or entity names).
    if (const JsonValue * doors = root.Find("sections"))
    {
        if (doors->type != JsonValue::Type::Array || doors->items.empty())
        {
            return Fail("sections must be a non-empty array of door names");
        }

        for (const JsonValue & door : doors->items)
        {
            if (door.type != JsonValue::Type::String || door.text.empty())
            {
                return Fail("sections must name doors by non-empty strings");
            }

            if (sections != nullptr)
            {
                sections->push_back(door.text);
            }
        }
    }

    return true;
}

static std::string Real(float value)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.6g", static_cast<double>(value));
    return text;
}

static std::string Bounds(const WorldBounds & bounds)
{
    return "[" + Real(bounds.min[0]) + ", " + Real(bounds.min[1]) + ", " + Real(bounds.min[2]) + ", " + Real(bounds.max[0]) + ", " +
           Real(bounds.max[1]) + ", " + Real(bounds.max[2]) + "]";
}

static std::string Ratio(std::size_t numerator, std::size_t denominator)
{
    return Number(denominator == 0 ? 0.0 : static_cast<double>(numerator) / static_cast<double>(denominator));
}

// The world's diffuse textures (RENDERING_ARCHITECTURE.md 10.4): each material's first diffuse
// stage, decoded from the BIMAGE id generated for it, its coverage image's alpha merged in when the
// stage alpha-tests, cooked into GSTX v2 and packed by material into <stem>.d3tx, with a report.
// A triangle's world and UV areas added to 'total' (world area, UV area).
static void AddTriangleAreas(const float (&a)[5], const float (&b)[5], const float (&c)[5], std::array<double, 2> & total)
{
    double edge1[3];
    double edge2[3];

    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        edge1[axis] = static_cast<double>(b[axis]) - static_cast<double>(a[axis]);
        edge2[axis] = static_cast<double>(c[axis]) - static_cast<double>(a[axis]);
    }

    const double cx = edge1[1] * edge2[2] - edge1[2] * edge2[1];
    const double cy = edge1[2] * edge2[0] - edge1[0] * edge2[2];
    const double cz = edge1[0] * edge2[1] - edge1[1] * edge2[0];
    const double du1 = static_cast<double>(b[3]) - static_cast<double>(a[3]);
    const double dv1 = static_cast<double>(b[4]) - static_cast<double>(a[4]);
    const double du2 = static_cast<double>(c[3]) - static_cast<double>(a[3]);
    const double dv2 = static_cast<double>(c[4]) - static_cast<double>(a[4]);
    total[0] += 0.5 * std::sqrt(cx * cx + cy * cy + cz * cz);
    total[1] += 0.5 * std::fabs(du1 * dv2 - dv1 * du2);
}

// Adds an md5 mesh's bind-pose triangles' world and UV areas to 'total'.
static void AddMeshAreas(const Md5Mesh & mesh, std::array<double, 2> & total)
{
    for (std::size_t corner = 0; corner + 2 < mesh.indices.size(); corner += 3)
    {
        float points[3][5];

        for (std::size_t k = 0; k < 3; ++k)
        {
            const Md5Vertex & vertex = mesh.vertices[mesh.indices[corner + k]];
            points[k][0] = vertex.position[0];
            points[k][1] = vertex.position[1];
            points[k][2] = vertex.position[2];
            points[k][3] = vertex.uv[0];
            points[k][4] = vertex.uv[1];
        }

        AddTriangleAreas(points[0], points[1], points[2], total);
    }
}

// The job's md5 models (R4's model scene): each mesh's material joins the world's extra materials, and
// its bind-pose triangles' world and UV areas go into 'totals', from which its UV density (the mip LOD)
// is set as an area surface's is. Read from the material catalog's generated/rendermodels/.
static bool AddModelMaterials(ResourceCatalog & catalog, const JsonValue * models, std::vector<std::string> & extraMaterials,
                              std::map<std::string, std::array<double, 2> > & totals)
{
    for (std::size_t index = 0; models != nullptr && index < models->items.size(); ++index)
    {
        std::string name = "generated/rendermodels/" + fs::path(models->items[index].text).replace_extension(".bmd5mesh").generic_string();

        for (char & c : name)
        {
            c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        }

        std::vector<std::uint8_t> bytes;
        std::string error;
        Md5Model model;

        if (!catalog.Read(name, bytes, error) || !ParseMd5Mesh(bytes, model, error))
        {
            return Fail(name + ": " + error);
        }

        for (const Md5Mesh & mesh : model.meshes)
        {
            std::string material = mesh.material;

            for (char & c : material)
            {
                c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
            }

            if (std::find(extraMaterials.begin(), extraMaterials.end(), material) == extraMaterials.end())
            {
                extraMaterials.push_back(material);
            }

            AddMeshAreas(mesh, totals[material]);
        }
    }

    return true;
}

// log2 of each material's UV units per world unit over the map's area surfaces (for a material no area
// draws, over the models' triangles, 'modelTotals'): the square root of its total UV area over its total world area (0 for a
// material without area).
static std::vector<float> MaterialUvDensity(const ProcFile & proc, const std::vector<std::string> & materials,
                                            const std::map<std::string, std::array<double, 2> > & modelTotals)
{
    std::map<std::string, std::array<double, 2> > totals;

    for (const ProcModel & model : proc.models)
    {
        if (model.name.rfind("_area", 0) != 0)
        {
            continue;
        }

        for (const ProcSurface & surface : model.surfaces)
        {
            std::array<double, 2> & total = totals[surface.material];

            for (std::size_t index = 0; index + 2 < surface.indices.size(); index += 3)
            {
                float points[3][5];

                for (std::size_t k = 0; k < 3; ++k)
                {
                    const ProcVertex & vertex = surface.vertices[surface.indices[index + k]];
                    points[k][0] = vertex.position[0];
                    points[k][1] = vertex.position[1];
                    points[k][2] = vertex.position[2];
                    points[k][3] = vertex.uv[0];
                    points[k][4] = vertex.uv[1];
                }

                AddTriangleAreas(points[0], points[1], points[2], total);
            }
        }
    }

    // A material the areas draw keeps their density; the models' set the rest.
    for (const auto & [material, total] : modelTotals)
    {
        totals.emplace(material, total);
    }

    std::vector<float> density;

    for (const std::string & material : materials)
    {
        const auto found = totals.find(material);
        const bool usable = found != totals.end() && found->second[0] > 0.0 && found->second[1] > 0.0;
        density.push_back(usable ? static_cast<float>(0.5 * std::log2(found->second[1] / found->second[0])) : 0.0f);
    }

    return density;
}

// Opens the material containers and the map's, later ones winning as the engine's lookup does.
static bool OpenMaterialCatalog(const fs::path & data, const std::vector<std::string> & containers, const WorldTextureJob & job,
                                ResourceCatalog & catalog)
{
    std::vector<fs::path> inputs;
    std::string error;

    for (const std::string & container : job.materialContainers)
    {
        inputs.push_back(data / container);
    }

    for (const std::string & container : containers)
    {
        inputs.push_back(data / container);
    }

    if (!catalog.Open(inputs, error))
    {
        return Fail("texture containers: " + error);
    }

    return true;
}

// Declarations in file-name order, the first definition of a name winning; tables likewise.
static bool ScanCatalogMaterials(ResourceCatalog & catalog, std::map<std::string, MaterialInfo> & declared, MaterialTables & tables)
{
    std::string error;

    for (const auto & entry : catalog.Entries())
    {
        if (entry.first.rfind("materials/", 0) != 0 || entry.first.size() < 4 || entry.first.compare(entry.first.size() - 4, 4, ".mtr") != 0)
        {
            continue;
        }

        std::vector<std::uint8_t> bytes;

        if (!catalog.Read(entry.first, bytes, error) ||
            !ScanMaterials(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), declared, error, &tables))
        {
            return Fail(entry.first + ": " + error);
        }
    }

    return true;
}

// The catalog's skins (skins/*.skin) in file-name order, the first definition of a name winning.
static bool ScanCatalogSkins(ResourceCatalog & catalog, std::map<std::string, Skin> & skins)
{
    std::string error;

    for (const auto & entry : catalog.Entries())
    {
        if (entry.first.rfind("skins/", 0) != 0 || entry.first.size() < 5 || entry.first.compare(entry.first.size() - 5, 5, ".skin") != 0)
        {
            continue;
        }

        std::vector<std::uint8_t> bytes;

        if (!catalog.Read(entry.first, bytes, error) ||
            !ScanSkins(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), skins, error))
        {
            return Fail(entry.first + ": " + error);
        }
    }

    return true;
}

// The catalog's entityDefs (def/*.def) in file-name order, as id's declaration manager lists them,
// the first definition of a class winning.
static bool ScanCatalogEntityDefs(ResourceCatalog & catalog, EntityDefs & defs)
{
    std::string error;
    std::vector<std::uint8_t> bytes;

    for (const auto & [name, entry] : catalog.Entries())
    {
        if (name.rfind("def/", 0) != 0 || name.size() < 8 || name.compare(name.size() - 4, 4, ".def") != 0)
        {
            continue;
        }

        if (!catalog.Read(name, bytes, error) ||
            !ParseEntityDefs(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), defs, error))
        {
            return Fail(entry.name + ": " + error);
        }
    }

    if (defs.empty())
    {
        return Fail("the containers hold no entityDef");
    }

    return true;
}

// textureUsage_t's TD_BUMP, which id loads bump maps with.
static constexpr int kTextureUsageBump = 3;

static std::string Lowercase(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
    return text;
}

// Adds every model declaration of the catalog's def/*.def files.
static bool ScanCatalogModelDefs(ResourceCatalog & catalog, ModelDefs & models)
{
    std::string error;
    std::vector<std::uint8_t> bytes;

    for (const auto & [name, entry] : catalog.Entries())
    {
        if (name.rfind("def/", 0) != 0 || name.size() < 8 || name.compare(name.size() - 4, 4, ".def") != 0)
        {
            continue;
        }

        if (!catalog.Read(name, bytes, error) || !ParseModelDefs(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), models, error))
        {
            return Fail(entry.name + ": " + error);
        }
    }

    return true;
}

// The decals the game projects (RENDERING_ARCHITECTURE.md 13.2): every class's mtr_detonate*,
// mtr_wound* and mtr_splat* materials (projectile impacts, wounds, blood splats), when declared, join
// 'extraMaterials' so the map's D3TX cooks them: any weapon or monster may reach the map. Returns how
// many joined.
static std::size_t AddDecalMaterials(const EntityDefs & defs, const std::map<std::string, MaterialInfo> & declared,
                                     std::vector<std::string> & extraMaterials)
{
    static constexpr std::string_view kPrefixes[] = { "mtr_detonate", "mtr_wound", "mtr_splat" };
    std::size_t added = 0;

    for (const auto & [className, def] : defs)
    {
        for (const auto & [key, value] : def.keys)
        {
            const bool decal = std::any_of(std::begin(kPrefixes), std::end(kPrefixes), [&](std::string_view prefix)
                                           {
                                               return std::string_view(key).starts_with(prefix);
                                           });

            if (!decal)
            {
                continue;
            }

            const std::string material = Lowercase(value);

            if (declared.count(material) != 0 && std::find(extraMaterials.begin(), extraMaterials.end(), material) == extraMaterials.end())
            {
                extraMaterials.push_back(material);
                ++added;
            }
        }
    }

    return added;
}

// What AddParticleMaterials found, for the report.
struct ParticleMaterials
{
    std::size_t systems = 0;   // particle systems named and declared
    std::size_t missing = 0;   // particle systems named but declared by no file
    std::size_t materials = 0; // their stage materials that joined
};

// The particle systems the game may draw (RENDERING_ARCHITECTURE.md 13.1): every value naming a .prt
// in the map's entities and in every class (emitters, impacts, smoke trails, muzzle smoke, blood puffs:
// any weapon or monster may reach the map), and the models and particles of the fx declarations those
// values name (func_fx). Their stages' materials, when declared, join 'extraMaterials' so the map's
// D3TX cooks them. False when a particle or fx file does not read or parse.
static bool AddParticleMaterials(ResourceCatalog & catalog, const std::vector<MapEntity> & entities, const EntityDefs & defs,
                                 const std::map<std::string, MaterialInfo> & declared, std::vector<std::string> & extraMaterials,
                                 ParticleMaterials & report)
{
    std::map<std::string, std::vector<std::string> > particles;
    std::map<std::string, std::vector<std::string> > effects;
    std::vector<std::uint8_t> bytes;
    std::string error;

    for (const auto & [name, entry] : catalog.Entries())
    {
        const bool particleFile = name.rfind("particles/", 0) == 0 && name.size() > 4 && name.compare(name.size() - 4, 4, ".prt") == 0;
        const bool fxFile = name.rfind("fx/", 0) == 0 && name.size() > 3 && name.compare(name.size() - 3, 3, ".fx") == 0;

        if (!particleFile && !fxFile)
        {
            continue;
        }

        if (!catalog.Read(name, bytes, error) ||
            !ParseDeclValues(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), particleFile ? "particle" : "fx",
                             particleFile ? std::vector<std::string_view>{ "material" } : std::vector<std::string_view>{ "model", "particle" },
                             particleFile ? particles : effects, error))
        {
            return Fail(entry.name + ": " + error);
        }
    }

    // A value names a particle system by its file name (sparks.prt), an fx by its declaration's.
    std::set<std::string> systems;

    const auto AddValue = [&](const std::string & raw)
    {
        const std::string value = Lowercase(raw);

        if (value.size() > 4 && value.compare(value.size() - 4, 4, ".prt") == 0)
        {
            systems.insert(value.substr(0, value.size() - 4));
            return;
        }

        const auto effect = effects.find(value);

        if (effect == effects.end())
        {
            return;
        }

        for (const std::string & named : effect->second)
        {
            if (named.size() > 4 && named.compare(named.size() - 4, 4, ".prt") == 0)
            {
                systems.insert(named.substr(0, named.size() - 4));
            }
        }
    };

    for (const MapEntity & entity : entities)
    {
        for (const auto & [key, value] : entity.keys)
        {
            AddValue(value);
        }
    }

    for (const auto & [className, def] : defs)
    {
        for (const auto & [key, value] : def.keys)
        {
            AddValue(value);
        }
    }

    for (const std::string & system : systems)
    {
        const auto found = particles.find(system);

        if (found == particles.end())
        {
            ++report.missing;
            continue;
        }

        ++report.systems;

        for (const std::string & material : found->second)
        {
            if (declared.count(material) != 0 && std::find(extraMaterials.begin(), extraMaterials.end(), material) == extraMaterials.end())
            {
                extraMaterials.push_back(material);
                ++report.materials;
            }
        }
    }

    return true;
}

// The md5 meshes the map's entities draw (ENTITY_RENDERING.md E6): each entity's (its keys over its
// class's), the classes they name to draw with them (heads, attachments, weapons) and the player's
// (worldspawn's def_player, else player_doommarine, with its weapons' view and world models). Each
// mesh's D3SK goes to 'output'/skins/<mesh>.d3sk, beside the name the game loads it by, and its
// declared materials join 'extraMaterials' so the map's D3TX cooks them. Meshes the containers lack
// and materials no file declares are reported and left out. Writes <stem>.skins.json.
// The game's own binaries a debug job's extra classes (extra_classes: monsters the map never places) load
// at run time from containers the map does not mount: each md5 mesh and rigid model (with its collision
// model) the classes may draw and every animation of their model declarations (inherited ones too), read from the job's containers into
// <output>/extra/<generated name>, listed in <stem>.extra.json for staging as loose files.
static bool CookExtraClassFiles(ResourceCatalog & catalog, const EntityDefs & defs, const std::vector<std::string> & classes, const fs::path & output,
                                const std::string & stem)
{
    ModelDefs models;

    if (!ScanCatalogModelDefs(catalog, models))
    {
        return false;
    }

    std::vector<std::string> meshes;
    std::vector<std::string> skins;
    std::vector<std::string> rigid;
    std::vector<std::string> anims;

    for (const std::string & className : classes)
    {
        const std::map<std::string, std::string> keys = EntityDefKeys(defs, className);
        AddClassMeshes(defs, models, keys, meshes, skins, &rigid);

        // The class's model declarations (its model and its head's: def_head names a model declaration, or an
        // entity whose model is one), each with the ones it inherits.
        for (const char * key : { "model", "def_head" })
        {
            const auto found = keys.find(key);
            std::string model = found == keys.end() ? std::string() : Lowercase(found->second);

            if (!model.empty() && std::string_view(key) == "def_head" && models.find(model) == models.end())
            {
                model = Lowercase(EntityDefKeys(defs, model)["model"]);
            }

            for (int depth = 0; !model.empty() && depth < 8; ++depth)
            {
                const auto declared = models.find(model);

                if (declared == models.end())
                {
                    break;
                }

                for (const std::string & anim : declared->second.anims)
                {
                    if (std::find(anims.begin(), anims.end(), Lowercase(anim)) == anims.end())
                    {
                        anims.push_back(Lowercase(anim));
                    }
                }

                model = Lowercase(declared->second.inherit);
            }
        }
    }

    // BFG's generated names: the path without its extension under generated/rendermodels or generated/anim,
    // and the binary extension (b + the source's).
    std::vector<std::string> names;
    const auto Generated = [&names](const std::string & folder, const std::string & source)
    {
        const fs::path path(Lowercase(source));
        const std::string name = folder + path.parent_path().generic_string() + "/" + path.stem().string() + ".b" + path.extension().string().substr(1);

        if (std::find(names.begin(), names.end(), name) == names.end())
        {
            names.push_back(name);
        }
    };

    for (const std::string & mesh : meshes)
    {
        Generated("generated/rendermodels/", mesh);
    }

    // A rigid model (a gib, a dropped item) is a physics body too: its collision model, generated beside it.
    for (const std::string & model : rigid)
    {
        Generated("generated/rendermodels/", model);
        const fs::path path(Lowercase(model));
        const std::string collision = "generated/collision/" + path.parent_path().generic_string() + "/" + path.stem().string() + ".bcmodel";

        if (std::find(names.begin(), names.end(), collision) == names.end())
        {
            names.push_back(collision);
        }
    }

    for (const std::string & anim : anims)
    {
        Generated("generated/anim/", anim);
    }

    std::string files;
    std::string missing;
    std::size_t bytes = 0;
    std::string error;

    for (const std::string & name : names)
    {
        std::vector<std::uint8_t> data;

        if (!catalog.Read(name, data, error))
        {
            missing += std::string(missing.empty() ? "" : ", ") + JsonString(name);
            continue;
        }

        const fs::path target = output / "extra" / name;
        std::error_code status;
        fs::create_directories(target.parent_path(), status);

        if (status || !WriteFile(target, data.data(), data.size()))
        {
            return Fail("cannot write " + target.string());
        }

        files += std::string(files.empty() ? "" : ", ") + JsonString(name);
        bytes += data.size();
    }

    const std::string report = "{ \"version\": 1, \"classes\": " + std::to_string(classes.size()) + ", \"bytes\": " + std::to_string(bytes) +
                               ", \"files\": [" + files + "], \"missing\": [" + missing + "] }\n";
    std::cout << stem << ".extra.json: " << classes.size() << " extra classes, " << meshes.size() << " meshes, " << rigid.size() << " rigid models, "
              << anims.size() << " animations, " << bytes << " bytes\n";
    return WriteFile(output / (stem + ".extra.json"), report.data(), report.size());
}

static bool CookEntityMeshes(ResourceCatalog & catalog, const std::vector<MapEntity> & entities, const EntityDefs & defs,
                             const std::map<std::string, MaterialInfo> & declared, const std::map<std::string, Skin> & skinDecls,
                             std::vector<std::string> & extraMaterials, std::map<std::string, std::array<double, 2> > & totals,
                             const WorldTextureJob & textureJob, const WorldBumpJob & bumpJob, std::vector<CookedBump> & bumps,
                             const fs::path & output, const std::string & stem)
{
    ModelDefs models;

    if (!ScanCatalogModelDefs(catalog, models))
    {
        return false;
    }

    std::vector<std::string> meshes;
    std::vector<std::string> skins;
    std::vector<std::string> rigid;
    std::set<std::string> placed;
    std::string playerClass = "player_doommarine";

    for (const MapEntity & entity : entities)
    {
        const std::string className = Lowercase(entity.String("classname"));
        std::map<std::string, std::string> keys = EntityDefKeys(defs, className);

        for (const auto & [key, value] : entity.keys)
        {
            keys[Lowercase(key)] = value;
        }

        if (className == "worldspawn")
        {
            playerClass = Lowercase(entity.String("def_player", playerClass));
            continue;
        }

        // A model the map places draws through the world's records or merged areas, never this path.
        const auto model = keys.find("model");

        if (model != keys.end())
        {
            placed.insert(Lowercase(model->second));
        }

        AddClassMeshes(defs, models, keys, meshes, skins, &rigid);
    }

    AddClassMeshes(defs, models, EntityDefKeys(defs, playerClass), meshes, skins, &rigid);
    std::sort(meshes.begin(), meshes.end());
    std::sort(rigid.begin(), rigid.end());
    rigid.erase(std::remove_if(rigid.begin(), rigid.end(), [&placed](const std::string & model)
                               {
                                   return placed.count(model) != 0;
                               }),
                rigid.end());

    // The materials the skins put on them (idDeclSkin's targets), when declared, and the map's skin
    // table the PS2 fills those skins from (<stem>.d3ks).
    std::size_t skinMaterials = 0;
    std::string missingSkins;
    std::vector<ps2::game::skins::SkinSource> tableSkins;
    std::set<std::string> meshMaterials;

    for (const std::string & skin : skins)
    {
        const auto found = skinDecls.find(CanonicalDeclName(skin));

        if (found == skinDecls.end())
        {
            missingSkins += std::string(missingSkins.empty() ? "" : ", ") + JsonString(skin);
            continue;
        }

        if (std::none_of(tableSkins.begin(), tableSkins.end(), [&found](const ps2::game::skins::SkinSource & source)
                         {
                             return source.name == found->first;
                         }))
        {
            tableSkins.push_back({ found->first, found->second.remaps });
        }

    }

    std::string report = "{\n  \"version\": 1,\n  \"player\": " + JsonString(playerClass) + ",\n  \"skins\": " + std::to_string(skins.size()) +
                         ",\n  \"missing_skins\": [" + missingSkins + "],\n  \"meshes\": [";
    std::string missing;
    std::string undeclared;
    std::size_t cooked = 0;
    std::size_t totalBytes = 0;
    std::size_t totalVertices = 0;
    std::size_t totalBatches = 0;
    // Eye surfaces whose deform was baked, and those refused (id draws nothing of them).
    std::size_t eyeballs = 0;
    std::string eyeballRefusals;

    for (const std::string & mesh : meshes)
    {
        const std::string name = "generated/rendermodels/" + fs::path(mesh).replace_extension(".bmd5mesh").generic_string();
        std::vector<std::uint8_t> bytes;
        std::string error;
        Md5Model model;
        std::vector<std::uint8_t> file;
        SkinStats stats;

        if (catalog.Find(name) == nullptr)
        {
            missing += std::string(missing.empty() ? "" : ", ") + JsonString(mesh);
            continue;
        }

        if (!catalog.Read(name, bytes, error) || !ParseMd5Mesh(bytes, model, error))
        {
            return Fail(name + ": " + error);
        }

        // An eye's material deforms it (id's R_EyeballDeform): its UVs are baked at the bind pose.
        for (Md5Mesh & surface : model.meshes)
        {
            const auto found = declared.find(Lowercase(surface.material));

            if (found == declared.end() || found->second.deform != "eyeball")
            {
                continue;
            }

            std::string refusal;

            if (BakeEyeballDeform(surface, refusal))
            {
                ++eyeballs;
            }
            else
            {
                eyeballRefusals += std::string(eyeballRefusals.empty() ? "" : ", ") + JsonString(mesh + " " + surface.material + ": " + refusal);
            }
        }

        // The job's bumped surfaces: each its normal map and its index textures' size (its diffuse's cooked size).
        std::vector<RgbaImage> normals(model.meshes.size());
        std::vector<BumpSource> sources;

        if (bumpJob.meshes.count(Lowercase(mesh)) != 0)
        {
            sources.resize(model.meshes.size());

            for (std::size_t surface = 0; surface < model.meshes.size(); ++surface)
            {
                const std::string material = Lowercase(model.meshes[surface].material);
                const auto found = declared.find(material);

                if (bumpJob.materials.count(material) == 0 || found == declared.end() || found->second.diffuse.empty() || found->second.bump.empty())
                {
                    continue;
                }

                const std::string diffuseName = GeneratedImageName(found->second.diffuse, kTextureUsageDiffuse);
                const std::string bumpName = GeneratedImageName(found->second.bump, kTextureUsageBump);
                std::vector<std::uint8_t> imageBytes;
                RgbaImage diffuse;

                if (!catalog.Read(bumpName, imageBytes, error) || !DecodeBimage(imageBytes, 0, normals[surface], error) ||
                    !catalog.Read(diffuseName, imageBytes, error) || !DecodeBimage(imageBytes, 0, diffuse, error))
                {
                    return Fail(mesh + " " + material + " (bump): " + error);
                }

                TexturePolicy policy = textureJob.policy;

                if (FullResolutionImage(textureJob, diffuseName))
                {
                    policy.scale = 1.0;
                }

                const auto settings = bumpJob.settings.find(material);
                const BumpMaterialSettings materialSettings = settings != bumpJob.settings.end() ? settings->second : BumpMaterialSettings();
                BumpSource & source = sources[surface];
                source.normal = &normals[surface];
                source.width = CookedExtent(diffuse.width, policy);
                source.height = CookedExtent(diffuse.height, policy);
                source.mips = bumpJob.mips;
                source.dither = materialSettings.dither;
                source.strength = materialSettings.strength;
            }
        }

        std::vector<SkinBump> bakes;

        if (!CookSkin(model, file, stats, error, sources, &bakes))
        {
            return Fail(name + ": " + error);
        }

        std::string bumpReport;

        for (SkinBump & bake : bakes)
        {
            const BumpStats & bumpStats = bake.bake.stats;
            const auto Number = [](float value)
            {
                return ::Number(static_cast<double>(value));
            };
            bumpReport += std::string(bumpReport.empty() ? "" : ", ") + "{ \"surface\": " + std::to_string(bake.mesh) + ", \"material\": " +
                          JsonString(Lowercase(model.meshes[bake.mesh].material)) + ", \"size\": [" + std::to_string(bake.bake.width) + ", " +
                          std::to_string(bake.bake.height) + "], \"layers\": " + std::to_string(bake.bake.layers.size()) + ", \"levels\": " +
                          std::to_string(bake.bake.layers.front().size()) + ", \"batches\": " + std::to_string(bake.bake.fits.size()) +
                          ", \"reflected\": " + std::to_string(bumpStats.reflected) + ", \"texels\": " + std::to_string(bumpStats.texels) +
                          ", \"fit\": [" + Number(bumpStats.fitMean) + ", " + Number(bumpStats.fitP99) + "], \"palette\": [" +
                          Number(bumpStats.paletteMean) + ", " + Number(bumpStats.paletteP99) + "], \"texel_error\": [" + Number(bumpStats.texelMean) +
                          ", " + Number(bumpStats.texelP99) + ", " + Number(bumpStats.texelMax) + "], \"dither\": " +
                          (sources[bake.mesh].dither ? "true" : "false") + ", \"strength\": " + Number(sources[bake.mesh].strength) + " }";
            bumps.push_back({ Lowercase(mesh), bake.mesh, Lowercase(model.meshes[bake.mesh].material), std::move(bake.bake) });
        }

        for (const Md5Mesh & surface : model.meshes)
        {
            const std::string material = Lowercase(surface.material);
            meshMaterials.insert(material);
            // Its UV density (the mip LOD) comes from the meshes' triangles as an area surface's does.
            AddMeshAreas(surface, totals[material]);

            // id makes an implicit material of an undeclared name; the D3TX cooks only declared ones.
            if (declared.count(material) == 0)
            {
                if (undeclared.find(JsonString(material)) == std::string::npos)
                {
                    undeclared += std::string(undeclared.empty() ? "" : ", ") + JsonString(material);
                }

                continue;
            }

            if (std::find(extraMaterials.begin(), extraMaterials.end(), material) == extraMaterials.end())
            {
                extraMaterials.push_back(material);
            }
        }

        const fs::path target = output / "skins" / fs::path(mesh).replace_extension(".d3sk");
        std::error_code status;
        fs::create_directories(target.parent_path(), status);

        if (status || !WriteFile(target, file.data(), file.size()))
        {
            return Fail("cannot write " + target.string());
        }

        report += std::string(cooked == 0 ? "" : ",") + "\n    { \"mesh\": " + JsonString(mesh) + ", \"surfaces\": " + std::to_string(stats.surfaces) +
                  ", \"batches\": " + std::to_string(stats.batches) + ", \"vertices\": " + std::to_string(stats.vertices) + ", \"triangles\": " +
                  std::to_string(stats.triangles) + ", \"file_bytes\": " + std::to_string(stats.fileBytes) +
                  (bumpReport.empty() ? std::string() : ", \"bump\": [" + bumpReport + "]") + " }";
        ++cooked;
        totalBytes += stats.fileBytes;
        totalVertices += stats.vertices;
        totalBatches += stats.batches;
    }

    // The mesh models the game spawns in play (gib pieces, dropped items, debris, brass, projectiles):
    // each a one-joint skinned mesh, every vertex on the joint, which the PS2 draws through model_skin
    // with an identity joint and the entity's pose (ENTITY_RENDERING.md, rigid models in play).
    std::size_t rigidCooked = 0;

    for (const std::string & rigidModel : rigid)
    {
        const std::string name = GeneratedModelName(rigidModel);
        std::vector<std::uint8_t> bytes;
        std::string error;
        ProcModel source;

        if (name.empty() || catalog.Find(name) == nullptr)
        {
            missing += std::string(missing.empty() ? "" : ", ") + JsonString(rigidModel);
            continue;
        }

        if (!catalog.Read(name, bytes, error) || !ParseBinaryModel(bytes, source, error))
        {
            return Fail(name + ": " + error);
        }

        Md5Model model;
        model.jointNames = { "origin" };
        model.parents = { -1 };
        model.defaultPose.resize(1);
        model.invertedDefaultPose.assign(2, Md5JointMat{ 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f });

        for (const ProcSurface & surface : source.surfaces)
        {
            Md5Mesh mesh;
            mesh.material = surface.material;
            mesh.meshJoints = { 0 };

            for (const ProcVertex & vertex : surface.vertices)
            {
                Md5Vertex out;
                out.position = vertex.position;
                out.uv = vertex.uv;
                out.joints = { 0, 0, 0, 0 };
                out.weights = { 255, 0, 0, 0 };
                mesh.vertices.push_back(out);
                mesh.maxJointVertDist = std::max(mesh.maxJointVertDist, std::sqrt(vertex.position[0] * vertex.position[0] +
                                                                                  vertex.position[1] * vertex.position[1] +
                                                                                  vertex.position[2] * vertex.position[2]));
            }

            for (const std::uint32_t index : surface.indices)
            {
                mesh.indices.push_back(static_cast<std::uint16_t>(index));
            }

            model.meshes.push_back(std::move(mesh));
        }

        std::vector<std::uint8_t> file;
        SkinStats stats;

        if (!CookSkin(model, file, stats, error))
        {
            return Fail(name + ": " + error);
        }

        for (const Md5Mesh & surface : model.meshes)
        {
            const std::string material = Lowercase(surface.material);
            AddMeshAreas(surface, totals[material]);

            if (declared.count(material) == 0)
            {
                if (undeclared.find(JsonString(material)) == std::string::npos)
                {
                    undeclared += std::string(undeclared.empty() ? "" : ", ") + JsonString(material);
                }

                continue;
            }

            if (std::find(extraMaterials.begin(), extraMaterials.end(), material) == extraMaterials.end())
            {
                extraMaterials.push_back(material);
            }
        }

        const fs::path target = output / "skins" / fs::path(rigidModel).replace_extension(".d3sk");
        std::error_code status;
        fs::create_directories(target.parent_path(), status);

        if (status || !WriteFile(target, file.data(), file.size()))
        {
            return Fail("cannot write " + target.string());
        }

        report += std::string(cooked == 0 ? "" : ",") + "\n    { \"mesh\": " + JsonString(rigidModel) + ", \"rigid\": true, \"surfaces\": " +
                  std::to_string(stats.surfaces) + ", \"batches\": " + std::to_string(stats.batches) + ", \"vertices\": " + std::to_string(stats.vertices) +
                  ", \"triangles\": " + std::to_string(stats.triangles) + ", \"file_bytes\": " + std::to_string(stats.fileBytes) + " }";
        ++cooked;
        ++rigidCooked;
        totalBytes += stats.fileBytes;
        totalVertices += stats.vertices;
        totalBatches += stats.batches;
    }

    report += "\n  ],\n  \"rigid_meshes\": " + std::to_string(rigidCooked) + ",\n  \"missing\": [" + missing + "],\n  \"undeclared_materials\": [" + undeclared + "],\n  \"vertices\": " + std::to_string(totalVertices) + ",\n  \"batches\": " +
              std::to_string(totalBatches) + ",\n  \"file_bytes\": " + std::to_string(totalBytes) + ",\n  \"eyeballs\": " + std::to_string(eyeballs) +
              ",\n  \"eyeball_refusals\": [" + eyeballRefusals + "]\n}\n";
    // The table keeps a remap only for a material the map's meshes draw (or "*"): a skin written for
    // several bodies names the others' materials too, and filling it would parse them all. Its declared
    // replacements join the world's materials.
    std::size_t remapsKept = 0;
    std::size_t remapsDropped = 0;

    for (ps2::game::skins::SkinSource & skin : tableSkins)
    {
        std::vector<std::pair<std::string, std::string>> kept;

        for (const auto & remap : skin.remaps)
        {
            if (remap.first.empty() || meshMaterials.count(remap.first) != 0)
            {
                kept.push_back(remap);

                // A replacement draws on the surfaces it replaces, at their UV density; "*" on all of them.
                std::array<double, 2> replaced = {};

                for (const std::string & material : meshMaterials)
                {
                    if (remap.first.empty() || remap.first == material)
                    {
                        const std::array<double, 2> & mesh = totals[material];
                        replaced[0] += mesh[0];
                        replaced[1] += mesh[1];
                    }
                }

                std::array<double, 2> & target = totals[remap.second];
                target[0] += replaced[0];
                target[1] += replaced[1];

                if (declared.count(remap.second) != 0 && std::find(extraMaterials.begin(), extraMaterials.end(), remap.second) == extraMaterials.end())
                {
                    extraMaterials.push_back(remap.second);
                    ++skinMaterials;
                }
            }
        }

        remapsKept += kept.size();
        remapsDropped += skin.remaps.size() - kept.size();
        skin.remaps = std::move(kept);
    }

    // After the report's last field (it ends "\n}\n").
    report.insert(report.size() - 3, ",\n  \"skin_materials\": " + std::to_string(skinMaterials) + ",\n  \"skin_remaps\": " + std::to_string(remapsKept) +
                                         ",\n  \"skin_remaps_left_out\": " + std::to_string(remapsDropped));

    std::vector<std::uint8_t> table;
    std::string tableError;
    ps2::game::skins::View tableView;
    const char * refused = nullptr;

    if (!ps2::game::skins::Write(tableSkins, table, tableError) || !ps2::game::skins::Validate(table.data(), table.size(), tableView, refused))
    {
        return Fail("skin table: " + (tableError.empty() ? std::string(refused != nullptr ? refused : "refused") : tableError));
    }

    std::cout << stem << ".skins.json: " << cooked << " of " << meshes.size() << " entity meshes cooked (" << totalBatches << " batches, " << totalBytes
              << " bytes); " << stem << ".d3ks: " << tableSkins.size() << " skins, " << remapsKept << " remaps (" << remapsDropped
              << " of other meshes' materials left out), " << table.size() << " bytes\n";
    return WriteFile(output / (stem + ".d3ks"), table.data(), table.size()) && WriteFile(output / (stem + ".skins.json"), report.data(), report.size());
}

// An image as the GS will sample it, back out of the cooked file, for the preview PNGs.
static bool WritePreviewPair(const fs::path & previews, const std::string & base, const RgbaImage & original, const GstxV2Texture & check)
{
    std::string error;
    RgbaImage preview;
    preview.Allocate(check.width, check.height);

    for (int y = 0; y < check.height; ++y)
    {
        for (int x = 0; x < check.width; ++x)
        {
            std::uint32_t value = 0;
            (void)SampleGstxV2(check, 0, x, y, value);
            std::uint8_t * texel = preview.At(x, y);
            texel[0] = static_cast<std::uint8_t>(value & 0xFFU);
            texel[1] = static_cast<std::uint8_t>((value >> 8) & 0xFFU);
            texel[2] = static_cast<std::uint8_t>((value >> 16) & 0xFFU);
            texel[3] = static_cast<std::uint8_t>(std::min(255U, (value >> 24) * 2U));
        }
    }

    if (!WritePng(previews / (base + ".original.png"), original, error) || !WritePng(previews / (base + ".cooked.png"), preview, error))
    {
        return Fail(error);
    }

    return true;
}

// The world textures: each material's base pass and its additive passes, every texture cooked once
// per image, alpha test and bump map; 'parms' are the materials' (World::materialParms).
// The order the package's texture files follow its tables in, for a target that streams them one at a
// time as the areas needing them come into view (world_textures.cpp): the lightmap pages and the sky's
// faces first (most views read them), then each area's textures as a walk outward through the portals
// from area 0 meets them, its batches in order; anything no area draws last.
static std::vector<std::uint32_t> StreamingOrder(const TexturePack & pack, const World & world)
{
    std::vector<std::uint32_t> order;
    std::vector<bool> placed(pack.textures.size(), false);
    const auto Place = [&](std::uint32_t texture)
    {
        if (texture < pack.textures.size() && !placed[texture])
        {
            placed[texture] = true;
            order.push_back(texture);
        }
    };

    for (const std::uint32_t page : pack.lightmapPages)
    {
        Place(page);
    }

    for (const D3txSky & sky : pack.skies)
    {
        for (const std::uint32_t face : sky.faces)
        {
            Place(face);
        }
    }

    std::vector<bool> visited(world.areas.size(), false);
    std::vector<std::uint32_t> queue;

    for (std::uint32_t root = 0; root < world.areas.size(); ++root)
    {
        if (visited[root])
        {
            continue;
        }

        visited[root] = true;
        queue.push_back(root);

        for (std::size_t next = queue.size() - 1; next < queue.size(); ++next)
        {
            const WorldArea & area = world.areas[queue[next]];

            for (std::uint32_t index = area.firstBatch; index < area.firstBatch + area.batchCount; ++index)
            {
                const std::uint16_t material = world.batches[index].material;
                Place(pack.materialTextures[material]);

                for (std::uint32_t pass = 0; pass < pack.materialPassCount[material]; ++pass)
                {
                    Place(pack.passes[pack.materialFirstPass[material] + pass].texture);
                }
            }

            for (const WorldPortal & portal : world.portals)
            {
                for (int side = 0; side < 2; ++side)
                {
                    const std::uint32_t other = portal.areas[1 - side];

                    if (portal.areas[side] == queue[next] && !visited[other])
                    {
                        visited[other] = true;
                        queue.push_back(other);
                    }
                }
            }
        }
    }

    for (std::uint32_t texture = 0; texture < pack.textures.size(); ++texture)
    {
        Place(texture);
    }

    return order;
}

// The materials the map's in-world GUIs may draw (gui_refs.h): each GUI surface's entity's GUI file and
// what it includes, every string naming a declared material or an image the catalog holds. An
// undeclared image takes id's implicit material (idMaterial::SetDefaultText: one alpha-blended stage,
// coloured by the vertex, clamped), added to 'declared'. The windows' filled rectangles and borders
// draw idDeviceContext's own white material, which no GUI file names. 'files' counts the GUI files
// read, 'missing' those the catalog lacks.
// 'modelGuis' are GUI files drawn on models' surfaces besides the world's GUI surfaces (the weapons'
// ammo displays, their classes' "gui" keys).
static bool GatherGuiMaterials(ResourceCatalog & catalog, const std::vector<MapEntity> & entities, const ProcFile & proc,
                               const std::vector<std::string> & modelGuis, const std::map<std::string, std::string> & fontAliases,
                               std::map<std::string, MaterialInfo> & declared, std::vector<std::string> & materials, std::size_t & files,
                               std::size_t & missing, std::size_t & fonts)
{
    std::map<std::string, const MapEntity *> byName;

    for (const MapEntity & entity : entities)
    {
        byName.emplace(Lowercase(entity.String("name")), &entity);
    }

    std::vector<std::string> queue;
    std::set<std::string> seen;

    for (const ProcGuiSurface & gui : proc.guiSurfaces)
    {
        const auto found = byName.find(Lowercase(gui.entity));
        const std::string key = gui.gui == 1 ? std::string("gui") : "gui" + std::to_string(gui.gui);
        const std::string file = found != byName.end() ? Lowercase(found->second->String(key)) : std::string();

        if (!file.empty() && seen.insert(file).second)
        {
            queue.push_back(file);
        }
    }

    for (const std::string & file : modelGuis)
    {
        if (seen.insert(Lowercase(file)).second)
        {
            queue.push_back(Lowercase(file));
        }
    }

    std::set<std::string> names;
    files = 0;
    missing = 0;

    // A declared material, or an image the catalog holds with id's implicit material; false when the
    // implicit text fails to scan.
    const auto AddName = [&](const std::string & name)
    {
        if (name.find('/') == std::string::npos || names.count(name) != 0)
        {
            return true;
        }

        if (declared.count(name) != 0)
        {
            names.insert(name);
            return true;
        }

        if (catalog.Find(GeneratedImageName(name, kTextureUsageDefault)) == nullptr)
        {
            return true;
        }

        std::string error;
        const std::string implicit = name + " { { blend blend\ncolored\nmap \"" + name + "\"\nclamp\n} }\n";

        if (!ScanMaterials(implicit, declared, error))
        {
            return Fail(name + ": " + error);
        }

        names.insert(name);
        return true;
    };

    // A font the GUIs name ("fonts/micro", or the default font a window without one draws with):
    // its glyphs draw with its atlas's material, which no file declares, over the font image.
    const auto AddFont = [&](const std::string & font)
    {
        const std::string name = GuiFontMaterial(font, fontAliases);

        if (names.count(name) != 0 || catalog.Find(GeneratedImageName(name, kTextureUsageFont)) == nullptr)
        {
            return true;
        }

        std::string error;
        const std::string implicit = name + " { { blend blend\ncolored\nmap \"" + name + "\"\nclamp\n} }\n";

        if (!ScanMaterials(implicit, declared, error))
        {
            return Fail(name + ": " + error);
        }

        names.insert(name);
        ++fonts;
        return true;
    };

    fonts = 0;

    for (std::size_t head = 0; head < queue.size(); ++head)
    {
        std::vector<std::uint8_t> bytes;
        std::string error;
        GuiReferences references;

        if (catalog.Find(queue[head]) == nullptr || !catalog.Read(queue[head], bytes, error))
        {
            ++missing;
            continue;
        }

        if (!ScanGuiReferences(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), references, error))
        {
            return Fail(queue[head] + ": " + error);
        }

        ++files;

        for (const std::string & include : references.includes)
        {
            const std::string file = Lowercase(include);

            if (seen.insert(file).second)
            {
                queue.push_back(file);
            }
        }

        for (const std::string & text : references.strings)
        {
            if (!AddName(GuiMaterialName(text)) || (text.find("fonts/") != std::string::npos && !AddFont(text)))
            {
                return false;
            }
        }
    }

    // idDeviceContext::Init's whiteImage ("guis/assets/white.tga"), and the default font every
    // window starts with (idWindow::CommonInit's RegisterFont( "" )).
    if (files != 0 && (!AddName("guis/assets/white") || !AddFont("")))
    {
        return false;
    }

    // The cursor an interactive GUI draws while the player looks at it (idDeviceContext::Init's
    // cursorImages: the arrow, and over an action the hand, or the hand with the pad's use button, the
    // PlayStation set on the PS2).
    static constexpr const char * kCursors[] = { "ui/assets/guicursor_arrow",       "ui/assets/guicursor_hand",
                                                 "ui/assets/guicursor_hand_cross",  "ui/assets/guicursor_hand_circle",
                                                 "ui/assets/guicursor_hand_square", "ui/assets/guicursor_hand_triangle" };

    for (const char * cursor : kCursors)
    {
        if (files != 0 && !AddName(cursor))
        {
            return false;
        }
    }

    // Added to the materials already named (the entities' meshes' among them).
    for (const std::string & name : names)
    {
        if (std::find(materials.begin(), materials.end(), name) == materials.end())
        {
            materials.push_back(name);
        }
    }

    return true;
}

// Whether a stage's image is coloured: more than 1 % of its texels' channels differ by more than the
// block compression's noise. A darken stage over one (blood) draws a pass a channel; over a grey one
// (a bullet hole) one pass by its luminance does the same.
static bool ColouredImage(ResourceCatalog & catalog, const std::string & name)
{
    static constexpr int kGreyTolerance = 24;

    for (const int usage : { kTextureUsageDefault, kTextureUsageDiffuse, kTextureUsageFont })
    {
        std::vector<std::uint8_t> bytes;
        RgbaImage pixels;
        std::string error;

        if (!catalog.Read(GeneratedImageName(name, usage), bytes, error) || !DecodeBimage(bytes, 0, pixels, error))
        {
            continue;
        }

        std::size_t coloured = 0;

        for (int y = 0; y < pixels.height; ++y)
        {
            for (int x = 0; x < pixels.width; ++x)
            {
                const std::uint8_t * texel = pixels.At(x, y);
                const int high = std::max({ texel[0], texel[1], texel[2] });
                const int low = std::min({ texel[0], texel[1], texel[2] });
                coloured += high - low > kGreyTolerance ? 1U : 0U;
            }
        }

        return coloured * 100U > static_cast<std::size_t>(pixels.width) * static_cast<std::size_t>(pixels.height);
    }

    return false;
}

// The intrinsic images the cook makes, which no container holds. id's _quadratic (Image_intrinsic.cpp,
// R_QuadraticImage): 32 by 4, a quadratic falloff across from the middle, which its flares sample along s
// (0.5 bright, 0 dark). The PS2's _ps2blobshadow (CHARACTER_SHADOWS.md, SH1): 32 by 32, white, its alpha
// a blob shadow's darkness, 0.55 x (1 - r^2)^2 from the middle (r 1 at the rim, 0 past it, the outer texels
// clear so clamping adds nothing). The PS2's _ps2lightglow (a light's glow in a mirror's view,
// OFFSCREEN_RENDERING.md): 32 by 32, opaque, its colour (1 - r^2)^2 from the middle, black at the rim and past it.
// False for any other name.
static bool QuadraticImage(const std::string & name, RgbaImage & pixels)
{
    if (name == "_ps2lightglow")
    {
        static constexpr int kSize = 32;
        static constexpr float kRadius = kSize / 2 - 1.0f;
        pixels.Allocate(kSize, kSize);

        for (int y = 0; y < kSize; ++y)
        {
            for (int x = 0; x < kSize; ++x)
            {
                const float dx = (static_cast<float>(x) - (kSize / 2 - 0.5f)) / kRadius;
                const float dy = (static_cast<float>(y) - (kSize / 2 - 0.5f)) / kRadius;
                const float fall = std::max(0.0f, 1.0f - (dx * dx + dy * dy));
                std::uint8_t * texel = pixels.At(x, y);
                texel[0] = texel[1] = texel[2] = static_cast<std::uint8_t>(std::lround(fall * fall * 255.0f));
                texel[3] = 255;
            }
        }

        return true;
    }

    if (name == "_ps2blobshadow")
    {
        static constexpr int kSize = 32;
        static constexpr float kRadius = kSize / 2 - 1.0f;
        static constexpr float kDarkness = 0.55f;
        pixels.Allocate(kSize, kSize);

        for (int y = 0; y < kSize; ++y)
        {
            for (int x = 0; x < kSize; ++x)
            {
                const float dx = (static_cast<float>(x) - (kSize / 2 - 0.5f)) / kRadius;
                const float dy = (static_cast<float>(y) - (kSize / 2 - 0.5f)) / kRadius;
                const float fall = std::max(0.0f, 1.0f - (dx * dx + dy * dy));
                std::uint8_t * texel = pixels.At(x, y);
                texel[0] = texel[1] = texel[2] = 255;
                texel[3] = static_cast<std::uint8_t>(std::lround(kDarkness * fall * fall * 255.0f));
            }
        }

        return true;
    }

    if (name != "_quadratic")
    {
        return false;
    }

    static constexpr int kWidth = 32;
    static constexpr int kHeight = 4;
    pixels.Allocate(kWidth, kHeight);

    for (int y = 0; y < kHeight; ++y)
    {
        for (int x = 0; x < kWidth; ++x)
        {
            float d = std::fabs(static_cast<float>(x) - (kWidth / 2 - 0.5f)) - 0.5f;
            d = 1.0f - d / (kWidth / 2);
            const int value = std::clamp(static_cast<int>(d * d * 255.0f), 0, 255);
            std::uint8_t * texel = pixels.At(x, y);
            texel[0] = texel[1] = texel[2] = static_cast<std::uint8_t>(value);
            texel[3] = 255;
        }
    }

    return true;
}

static bool CookWorldTextures(ResourceCatalog & catalog, const std::map<std::string, MaterialInfo> & declared, const MaterialTables & tables,
                              const WorldTextureJob & job, const World & world, const std::vector<float> & density,
                              const std::vector<LightmapPage> & pages, const std::set<std::string> & projectedLights,
                              const std::set<std::string> & entityMaterials, const std::vector<CookedBump> & bumps, const fs::path & output,
                              const std::string & stem, const fs::path & previews)
{
    // A bumped surface's material keeps its diffuse unbaked: its palette carries all the shading.
    std::set<std::string> bumpedMaterials;

    for (const CookedBump & bump : bumps)
    {
        bumpedMaterials.insert(bump.material);
    }

    const std::vector<std::string> & materials = world.materials;
    const std::vector<ShaderParms> & parms = world.materialParms;
    std::string error;
    TexturePack pack;
    pack.materialsHash = MaterialNamesHash(materials);
    pack.materialUvDensity = density;
    std::map<std::string, std::uint32_t> cooked;
    std::map<std::string, std::uint16_t> tableOffsets;
    std::string textureReport;
    std::string untextured;
    std::string passReport;
    std::size_t vramBytes = 0;
    std::size_t t4 = 0;
    std::size_t cavities = 0;
    std::size_t dynamicPasses = 0;
    std::size_t channelSplits = 0;
    // Translucent materials drawn by their passes, and those passes.
    std::size_t translucentDrawn = 0;
    std::size_t translucentPasses = 0;

    if (!previews.empty())
    {
        std::error_code status;
        fs::create_directories(previews, status);

        if (status)
        {
            return Fail("cannot create " + previews.string());
        }
    }

    // Cooks 'image' (a generated BIMAGE name; a cube's 'face') once per key, under the job's policy
    // or 'custom'; 'prepare' adjusts the decoded pixels. Returns the texture's index, or
    // kD3txNoTexture when the image is unavailable.
    const auto CookImage = [&](const std::string & key, const std::string & image, const std::string & label, bool & coverage,
                               const std::function<void(RgbaImage &, bool &, RgbaImage &)> & prepare, std::uint32_t & index, int face = 0,
                               const TexturePolicy * custom = nullptr) -> bool
    {
        const auto previous = cooked.find(key);

        if (previous != cooked.end())
        {
            index = previous->second;
            coverage = (pack.textureFlags[index] & kD3txFlagAlphaTest) != 0;
            return true;
        }

        std::vector<std::uint8_t> bytes;
        RgbaImage pixels;

        if (QuadraticImage(label, pixels))
        {
            // An intrinsic image no container holds.
        }
        else if (!catalog.Read(image, bytes, error) || !DecodeBimage(bytes, 0, pixels, error, face))
        {
            index = kD3txNoTexture;
            return true;
        }

        coverage = false;
        RgbaImage reference;
        prepare(pixels, coverage, reference);

        CookedTexture texture;
        std::vector<std::uint8_t> file;
        GstxV2Texture check;
        TexturePolicy policy = custom != nullptr ? *custom : job.policy;
        policy.formatSource = reference.width > 0 ? &reference : nullptr;

        if (custom == nullptr && FullResolutionImage(job, image))
        {
            policy.scale = 1.0;
        }

        if (!CookTexture(pixels, policy, GstxUsage::Diffuse, texture, error) || !WriteGstxV2(texture.image, file, error) ||
            !ReadGstxV2(file, check, error))
        {
            return Fail(label + ": " + error);
        }

        index = static_cast<std::uint32_t>(pack.textures.size());
        cooked.emplace(key, index);
        pack.textures.push_back(std::move(file));
        pack.textureFlags.push_back(coverage ? kD3txFlagAlphaTest : 0U);
        vramBytes += static_cast<std::size_t>(check.blocks) * kGsBlockBytes;
        t4 += texture.image.psm == GsPsm::T4 ? 1U : 0U;
        textureReport += std::string(index == 0 ? "" : ",") + "\n    { \"image\": " + JsonString(image) + ", \"key\": " + JsonString(key) +
                         ", \"source\": [" + std::to_string(texture.sourceWidth) + ", " + std::to_string(texture.sourceHeight) + "], \"size\": [" +
                         std::to_string(texture.image.width) + ", " + std::to_string(texture.image.height) + "], \"psm\": \"" +
                         (texture.image.psm == GsPsm::T4 ? "PSMT4" : "PSMT8") + "\", \"levels\": " + std::to_string(texture.image.levels.size()) +
                         ", \"blocks\": " + std::to_string(check.blocks) + ", \"alpha_test\": " + (coverage ? "true" : "false") +
                         ", \"rmse\": " + Number(texture.quality.rmse) + ", \"max_error\": " + std::to_string(texture.quality.maxError) + " }";

        return previews.empty() || WritePreviewPair(previews, std::to_string(index) + "-" + fs::path(label).filename().string(), pixels, check);
    };

    const auto Opaque = [](RgbaImage & pixels)
    {
        for (int y = 0; y < pixels.height; ++y)
        {
            for (int x = 0; x < pixels.width; ++x)
            {
                pixels.At(x, y)[3] = 255;
            }
        }
    };

    // A cube map's average colour over its six faces (0-255), once per cube: what a reflection adds.
    std::map<std::string, std::array<float, 3>> cubeAverages;
    const auto CubeAverage = [&](const std::string & cube, std::array<float, 3> & average) -> bool
    {
        const auto previous = cubeAverages.find(cube);

        if (previous != cubeAverages.end())
        {
            average = previous->second;
            return true;
        }

        std::vector<std::uint8_t> bytes;

        if (!catalog.Read(cube, bytes, error))
        {
            return false;
        }

        std::array<double, 3> sum = { 0.0, 0.0, 0.0 };
        double count = 0.0;

        for (int face = 0; face < static_cast<int>(kD3txSkyFaces); ++face)
        {
            RgbaImage pixels;

            if (!DecodeBimage(bytes, 0, pixels, error, face))
            {
                return false;
            }

            for (int y = 0; y < pixels.height; ++y)
            {
                for (int x = 0; x < pixels.width; ++x)
                {
                    const std::uint8_t * texel = pixels.At(x, y);

                    for (std::size_t channel = 0; channel < 3; ++channel)
                    {
                        sum[channel] += texel[channel];
                    }
                }
            }

            count += static_cast<double>(pixels.width) * static_cast<double>(pixels.height);
        }

        for (std::size_t channel = 0; channel < 3; ++channel)
        {
            average[channel] = count > 0.0 ? static_cast<float>(sum[channel] / count) : 0.0f;
        }

        cubeAverages.emplace(cube, average);
        return true;
    };

    // The map's sky: the first sky material's cube map, its six faces cooked at the job's sky size,
    // and the colour its stage draws them with (parms folded in, time at 0). Every later sky
    // material draws the same sky; one with another cube map or colour is noted in the report.
    std::string skyReport = "null";
    std::string skyNotes;
    std::string skyCube;
    std::size_t skyMaterials = 0;

    const auto CookSky = [&](const MaterialInfo & info, const ShaderParms & surfaceParms, const std::string & material) -> bool
    {
        const MaterialStage & stage = info.stages[static_cast<std::size_t>(info.skyStage)];
        const std::string cube = GeneratedImageName(stage.cubeMap, kTextureUsageDefault, stage.cameraCube ? kCubeFilesCamera : kCubeFilesNative);
        ExpressionInputs inputs;
        std::copy(surfaceParms.begin(), surfaceParms.end(), inputs.parms.begin());
        inputs.tables = &tables;
        std::array<std::uint8_t, 4> color = { 0x80, 0x80, 0x80, 0x80 };
        bool timed = false;

        for (std::size_t channel = 0; channel < 3; ++channel)
        {
            const float value = EvaluateExpression(stage.color[channel], inputs, 1.0f) * 128.0f;
            color[channel] = static_cast<std::uint8_t>(std::clamp(std::round(value), 0.0f, 255.0f));
            timed = timed || (ExpressionReads(stage.color[channel]) & kExpressionReadsTime) != 0;
        }

        if (!pack.skies.empty())
        {
            if (cube != skyCube || color != pack.skies.front().color)
            {
                skyNotes += std::string(skyNotes.empty() ? "" : ", ") + JsonString(material + " draws the map's first sky, not its own (" + stage.cubeMap + ")");
            }

            return true;
        }

        TexturePolicy policy = job.policy;
        policy.scale = 1.0;
        policy.minExtent = job.skyExtent;
        policy.maxExtent = job.skyExtent;
        policy.minMipExtent = job.skyExtent;
        D3txSky sky;
        sky.color = color;
        const auto opaque = [&Opaque](RgbaImage & pixels, bool &, RgbaImage &)
        {
            Opaque(pixels);
        };

        for (std::size_t face = 0; face < kD3txSkyFaces; ++face)
        {
            bool coverage = false;
            const std::string label = stage.cubeMap + "-face" + std::to_string(face);

            if (!CookImage(cube + "#face" + std::to_string(face), cube, label, coverage, opaque, sky.faces[face], static_cast<int>(face), &policy))
            {
                return false;
            }

            // A cube BIMAGE holds all six faces or fails whole.
            if (sky.faces[face] == kD3txNoTexture)
            {
                return true;
            }
        }

        pack.skies.push_back(sky);
        skyCube = cube;
        skyReport = "{ \"material\": " + JsonString(material) + ", \"cube\": " + JsonString(cube) + ", \"size\": " + std::to_string(job.skyExtent) +
                    ", \"faces\": [";

        for (std::size_t face = 0; face < kD3txSkyFaces; ++face)
        {
            skyReport += (face == 0 ? "" : ", ") + std::to_string(sky.faces[face]);
        }

        skyReport += "], \"color\": [" + std::to_string(color[0]) + ", " + std::to_string(color[1]) + ", " + std::to_string(color[2]) + ", " +
                     std::to_string(color[3]) + "], \"time_fixed\": " + (timed ? "true" : "false") + " }";
        return true;
    };

    // A projected light's material: its one stage's image as a Light8 page the PS2 projects into the
    // frame's alpha (RENDERING_ARCHITECTURE.md 8.5). The PS2 draws id's default falloff for a
    // projected light (_noFalloff), and takes the light's colour from its def at run time.
    std::string projectorReport;
    std::size_t projectorBytes = 0;
    // Lights sharing an image (the imp's fireball and its impact flash) share its texture.
    std::map<std::string, std::uint32_t> projectorTextures;

    const auto CookProjector = [&](const MaterialInfo & info, const std::string & material, std::uint32_t & index) -> bool
    {
        const std::string falloff = Lowercase(info.lightFalloffImage);
        std::vector<const MaterialStage *> mapped;

        for (const MaterialStage & stage : info.stages)
        {
            if (!stage.map.empty())
            {
                mapped.push_back(&stage);
            }
        }

        if ((!falloff.empty() && falloff != "_nofalloff") || mapped.size() != 1)
        {
            return Fail("projected light " + material + ": the PS2 draws one image stage with id's default falloff");
        }

        std::vector<std::uint8_t> bytes;
        RgbaImage pixels;
        GstxV2Image image;
        std::vector<std::uint8_t> file;
        GstxV2Texture check;
        const std::string name = GeneratedImageName(mapped.front()->map, kTextureUsageLight);

        if (const auto shared = projectorTextures.find(name); shared != projectorTextures.end())
        {
            index = shared->second;
            projectorReport += std::string(projectorReport.empty() ? "" : ",") + "\n    { \"material\": " + JsonString(material) + ", \"image\": " +
                               JsonString(name) + ", \"texture\": " + std::to_string(index) + ", \"shared\": true }";
            return true;
        }

        if (!catalog.Read(name, bytes, error) || !DecodeBimage(bytes, 0, pixels, error) ||
            !CookProjectorImage(pixels, job.projectorExtent, image, error) || !WriteGstxV2(image, file, error) || !ReadGstxV2(file, check, error))
        {
            return Fail("projected light " + material + " (" + name + "): " + error);
        }

        index = static_cast<std::uint32_t>(pack.textures.size());
        projectorTextures.emplace(name, index);
        pack.textures.push_back(std::move(file));
        pack.textureFlags.push_back(kD3txFlagProjector);
        projectorBytes += static_cast<std::size_t>(check.blocks) * kGsBlockBytes;
        projectorReport += std::string(projectorReport.empty() ? "" : ",") + "\n    { \"material\": " + JsonString(material) + ", \"image\": " +
                           JsonString(name) + ", \"source\": [" + std::to_string(pixels.width) + ", " + std::to_string(pixels.height) +
                           "], \"size\": " + std::to_string(image.width) + ", \"texture\": " + std::to_string(index) + " }";
        return true;
    };

    for (std::size_t materialIndex = 0; materialIndex < materials.size(); ++materialIndex)
    {
        const std::string & material = materials[materialIndex];
        const auto found = declared.find(Lowercase(material));

        if (found != declared.end() && projectedLights.count(Lowercase(material)) != 0)
        {
            std::uint32_t texture = kD3txNoTexture;

            if (!CookProjector(found->second, material, texture))
            {
                return false;
            }

            pack.materialTextures.push_back(texture);
            pack.materialAlphaRef.push_back(0);
            pack.materialFirstPass.push_back(static_cast<std::uint16_t>(pack.passes.size()));
            pack.materialPassCount.push_back(0);
            continue;
        }
        // A sky stage on a material without a diffuse one: the sky box shows through its surfaces.
        const bool sky = found != declared.end() && found->second.skyStage >= 0 && found->second.diffuse.empty();
        // A translucent material is not drawn textured until its blend stages draw: without a diffuse
        // stage it has nothing the textured pass draws, and with one (decals, lettering) id adds the
        // stage's lighting over the surface below, so drawing it opaque shows its black background.
        const bool hidden = !sky && found != declared.end() && found->second.translucent && !found->second.alphaTest;
        const char * reason = found == declared.end()         ? "undeclared"
                              : sky                           ? nullptr
                              : hidden                        ? "translucent: no stage the PS2 draws"
                              : found->second.diffuse.empty() ? "no diffuse stage"
                                                              : nullptr;
        std::uint32_t index = hidden ? kD3txHidden : kD3txNoTexture;
        MaterialPassPlan plan;
        bool coverage = false;
        bool baked = false;

        // A translucent material has no base pass: its stages draw over the frame as passes.
        if (hidden)
        {
            plan = PlanMaterialPasses(found->second, parms[materialIndex], tables, entityMaterials.count(Lowercase(material)) != 0);
        }

        if (sky)
        {
            if (!CookSky(found->second, parms[materialIndex], material))
            {
                return false;
            }

            index = pack.skies.empty() ? kD3txNoTexture : kD3txSky;
            reason = pack.skies.empty() ? "sky images unavailable" : nullptr;
            skyMaterials += pack.skies.empty() ? 0U : 1U;
        }
        else if (reason == nullptr)
        {
            const MaterialInfo & info = found->second;
            plan = PlanMaterialPasses(info, parms[materialIndex], tables);
            const std::string image = GeneratedImageName(info.diffuse, kTextureUsageDiffuse);
            const std::string bump = info.bump.empty() || job.cavity.amplitude <= 0.0f || bumpedMaterials.count(Lowercase(material)) != 0
                                         ? std::string()
                                         : GeneratedImageName(info.bump, kTextureUsageBump);
            const std::string key = image + (info.alphaTest ? "#alphatest" : "") + (bump.empty() ? "" : "#cavity:" + bump);

            const auto prepare = [&](RgbaImage & pixels, bool & hasCoverage, RgbaImage & reference)
            {
                std::vector<std::uint8_t> bytes;

                if (info.alphaTest)
                {
                    RgbaImage mask;
                    hasCoverage = catalog.Read(GeneratedImageName(info.diffuse, kTextureUsageCoverage), bytes, error) &&
                                  DecodeBimage(bytes, 0, mask, error) && mask.width == pixels.width && mask.height == pixels.height;

                    for (int y = 0; hasCoverage && y < pixels.height; ++y)
                    {
                        for (int x = 0; x < pixels.width; ++x)
                        {
                            pixels.At(x, y)[3] = mask.At(x, y)[3];
                        }
                    }
                }

                if (!hasCoverage)
                {
                    Opaque(pixels);
                }

                RgbaImage normal;

                if (!bump.empty() && catalog.Read(bump, bytes, error) && DecodeBimage(bytes, 0, normal, error))
                {
                    reference = pixels;
                    BakeCavity(pixels, normal, job.cavity);
                    baked = true;
                }
            };

            if (!CookImage(key, image, info.diffuse, coverage, prepare, index))
            {
                return false;
            }

            if (index == kD3txNoTexture)
            {
                reason = "diffuse image unavailable";
            }

            cavities += baked ? 1U : 0U;
        }

        pack.materialTextures.push_back(index);
        pack.materialAlphaRef.push_back(coverage ? plan.alphaRef : std::uint8_t(0));
        pack.materialFirstPass.push_back(static_cast<std::uint16_t>(pack.passes.size()));
        std::string passes;

        // A darken or multiply stage over a coloured image (blood, a wound) draws a pass a channel, the
        // frame's others masked: the GS takes one alpha a pixel, and each channel's is the image's own there.
        std::vector<PlannedPass> cookedPasses;

        for (const PlannedPass & planned : index < kD3txSky || index == kD3txHidden ? plan.passes : std::vector<PlannedPass>())
        {
            if ((planned.pass.blend != kD3txBlendDarken && planned.pass.blend != kD3txBlendMultiply) || planned.source != PassImage::Luminance ||
                !ColouredImage(catalog, planned.image))
            {
                cookedPasses.push_back(planned);
                continue;
            }

            static constexpr PassImage kChannels[3] = { PassImage::Red, PassImage::Green, PassImage::Blue };

            for (std::size_t channel = 0; channel < 3; ++channel)
            {
                PlannedPass split = planned;
                split.source = kChannels[channel];
                split.pass.flags = static_cast<std::uint8_t>(split.pass.flags | ((channel + 1U) << kD3txPassChannelShift));
                split.pass.color[3] = PassColorByte(planned.tint[channel]);
                cookedPasses.push_back(std::move(split));
            }

            ++channelSplits;
        }

        for (const PlannedPass & planned : cookedPasses)
        {
            const std::string label = material + " stage " + std::to_string(planned.stage);
            std::uint32_t texture = kD3txNoTexture;
            bool opaqueCoverage = false;
            const bool reflection = planned.source == PassImage::Reflection;
            const std::string cube = reflection ? GeneratedImageName(planned.cube, kTextureUsageDefault,
                                                                     planned.cameraCube ? kCubeFilesCamera : kCubeFilesNative)
                                                : std::string();
            std::array<float, 3> average = { 0.0f, 0.0f, 0.0f };

            if (reflection && !CubeAverage(cube, average))
            {
                plan.skipped.push_back("stage " + std::to_string(planned.stage) + " (" + planned.cube + "): cube map unavailable");
                continue;
            }

            // What the texture holds of the image: opaque for an add, the luminance in the alpha over white
            // for a multiply or a darken (or one channel, for a darken a pass a channel), the image's own
            // alpha for a blend.
            const auto prepare = [&Opaque, &planned, &average](RgbaImage & pixels, bool &, RgbaImage &)
            {
                if (planned.source == PassImage::Opaque || planned.source == PassImage::Diffuse)
                {
                    Opaque(pixels);
                    return;
                }

                // A reflection adds the cube's average where its mask's alpha lets it (everywhere without one).
                if (planned.source == PassImage::Reflection)
                {
                    if (planned.image.empty())
                    {
                        pixels.Allocate(8, 8);
                    }

                    for (int y = 0; y < pixels.height; ++y)
                    {
                        for (int x = 0; x < pixels.width; ++x)
                        {
                            std::uint8_t * texel = pixels.At(x, y);
                            const float weight = planned.image.empty() ? 1.0f : static_cast<float>(texel[3]) / 255.0f;

                            for (std::size_t channel = 0; channel < 3; ++channel)
                            {
                                texel[channel] = static_cast<std::uint8_t>(std::lround(std::clamp(average[channel] * weight, 0.0f, 255.0f)));
                            }

                            texel[3] = 255;
                        }
                    }

                    return;
                }

                for (int y = 0; planned.source != PassImage::Alpha && y < pixels.height; ++y)
                {
                    for (int x = 0; x < pixels.width; ++x)
                    {
                        std::uint8_t * texel = pixels.At(x, y);
                        const int luminance = (77 * texel[0] + 150 * texel[1] + 29 * texel[2] + 128) >> 8;
                        texel[3] = planned.source == PassImage::Red     ? texel[0]
                                   : planned.source == PassImage::Green ? texel[1]
                                   : planned.source == PassImage::Blue  ? texel[2]
                                                                        : static_cast<std::uint8_t>(luminance);
                        texel[0] = 255;
                        texel[1] = 255;
                        texel[2] = 255;
                    }
                }
            };

            const char * suffix = planned.source == PassImage::Luminance ? "#luminance"
                                  : planned.source == PassImage::Alpha   ? "#alpha"
                                  : planned.source == PassImage::Red     ? "#red"
                                  : planned.source == PassImage::Green   ? "#green"
                                  : planned.source == PassImage::Blue    ? "#blue"
                                  : reflection                           ? "#reflect"
                                                                         : "";

            // A flat reflection's texture is made from the cube's average (decoded from its first face).
            if (reflection && planned.image.empty() &&
                !CookImage(cube + "#reflectflat", cube, label, opaqueCoverage, prepare, texture))
            {
                return false;
            }

            // id loads a blend stage's image as TD_DEFAULT (some ship only as diffuse), a diffuse
            // stage's as TD_DIFFUSE.
            for (const int usage : { kTextureUsageDefault, kTextureUsageDiffuse, kTextureUsageFont })
            {
                const std::string image = planned.image.empty() ? std::string() : GeneratedImageName(planned.image, usage);
                const bool skip = (planned.source == PassImage::Diffuse && usage != kTextureUsageDiffuse) || image.empty();
                const std::string key = image + suffix + (reflection ? ":" + cube : std::string());

                if (texture == kD3txNoTexture && !skip && !CookImage(key, image, planned.image, opaqueCoverage, prepare, texture))
                {
                    return false;
                }
            }

            if (texture == kD3txNoTexture)
            {
                plan.skipped.push_back("stage " + std::to_string(planned.stage) + " (" + planned.image + "): image unavailable");
                continue;
            }

            AddPlannedPass(pack, planned, texture, tables, tableOffsets);
            const D3txPass & pass = pack.passes.back();
            dynamicPasses += planned.nodes.empty() ? 0U : 1U;
            const char * blend = pass.blend == kD3txBlendMultiply                 ? "multiply"
                                 : pass.blend == kD3txBlendAlpha                  ? "alpha"
                                 : pass.blend == kD3txBlendDarken                 ? "darken"
                                 : (pass.flags & kD3txPassVertexColor) != 0       ? "lit"
                                                                                  : "add";
            passes += std::string(passes.empty() ? "" : ", ") + "{ \"stage\": " + std::to_string(planned.stage) + ", \"blend\": \"" + blend + "\", \"image\": " +
                      JsonString(planned.image) + ", \"color\": [" + std::to_string(pass.color[0]) + ", " + std::to_string(pass.color[1]) + ", " +
                      std::to_string(pass.color[2]) + ", " + std::to_string(pass.color[3]) + "], \"nodes\": " + std::to_string(pass.nodeCount) +
                      ((pass.flags & kD3txPassMatrix) != 0 ? ", \"matrix\": true" : "") + " }";
        }

        pack.materialPassCount.push_back(static_cast<std::uint8_t>(pack.passes.size() - pack.materialFirstPass.back()));
        translucentPasses += hidden ? pack.materialPassCount.back() : 0U;
        translucentDrawn += hidden && pack.materialPassCount.back() != 0 ? 1U : 0U;
        reason = hidden && pack.materialPassCount.back() != 0 ? nullptr : reason;

        if (reason != nullptr)
        {
            untextured += std::string(untextured.empty() ? "" : ",") + "\n    { \"material\": " + JsonString(material) + ", \"reason\": \"" + reason + "\" }";
        }

        if (!passes.empty() || !plan.skipped.empty() || pack.materialAlphaRef.back() != 0 || baked)
        {
            std::string skipped;

            for (const std::string & entry : plan.skipped)
            {
                skipped += std::string(skipped.empty() ? "" : ", ") + JsonString(entry);
            }

            passReport += std::string(passReport.empty() ? "" : ",") + "\n    { \"material\": " + JsonString(material) + ", \"index\": " +
                          std::to_string(materialIndex) + ", \"alpha_ref\": " + std::to_string(pack.materialAlphaRef.back()) + ", \"cavity\": " +
                          (baked ? "true" : "false") + ", \"passes\": [" + passes + "], \"skipped\": [" + skipped + "] }";
        }
    }

    std::size_t pageBytes = 0;

    for (std::size_t index = 0; index < pages.size(); ++index)
    {
        GstxV2Image image;
        std::vector<std::uint8_t> file;
        GstxV2Texture check;

        if (!CookLightmapPage(pages[index].size, pages[index].texels, image, error) || !WriteGstxV2(image, file, error) ||
            !ReadGstxV2(file, check, error))
        {
            return Fail("lightmap page " + std::to_string(index) + ": " + error);
        }

        pack.lightmapPages.push_back(static_cast<std::uint32_t>(pack.textures.size()));
        pack.textures.push_back(std::move(file));
        pack.textureFlags.push_back(kD3txFlagLightmap);
        pageBytes += static_cast<std::size_t>(check.blocks) * kGsBlockBytes;

        if (!previews.empty())
        {
            RgbaImage preview;
            preview.Allocate(pages[index].size, pages[index].size);

            for (int y = 0; y < pages[index].size; ++y)
            {
                for (int x = 0; x < pages[index].size; ++x)
                {
                    // 0x80 (1.0) shows as mid grey.
                    const std::uint8_t value = pages[index].texels[static_cast<std::size_t>(y) * static_cast<std::size_t>(pages[index].size) + static_cast<std::size_t>(x)];
                    std::uint8_t * texel = preview.At(x, y);
                    texel[0] = value;
                    texel[1] = value;
                    texel[2] = value;
                    texel[3] = 255;
                }
            }

            if (!WritePng(previews / ("lightmap-" + std::to_string(index) + ".png"), preview, error))
            {
                return Fail(error);
            }
        }
    }

    // The bumped surfaces' index textures, a texture per layer, and the bump table (by mesh, then surface).
    std::vector<const CookedBump *> sortedBumps;

    for (const CookedBump & bump : bumps)
    {
        sortedBumps.push_back(&bump);
    }

    std::sort(sortedBumps.begin(), sortedBumps.end(), [](const CookedBump * a, const CookedBump * b)
              {
                  const std::uint32_t ha = BumpMeshHash(a->mesh);
                  const std::uint32_t hb = BumpMeshHash(b->mesh);
                  return ha != hb ? ha < hb : a->surface < b->surface;
              });

    std::string bumpReport;
    std::size_t bumpBytes = 0;

    for (const CookedBump * bump : sortedBumps)
    {
        D3txBump record;
        record.meshHash = BumpMeshHash(bump->mesh);
        record.surface = bump->surface;
        record.firstTexture = static_cast<std::uint32_t>(pack.textures.size());
        record.layers = static_cast<std::uint32_t>(bump->bake.layers.size());
        std::size_t blocks = 0;

        for (const std::vector<std::vector<std::uint8_t> > & levels : bump->bake.layers)
        {
            GstxV2Image image;
            std::vector<std::uint8_t> encoded;
            GstxV2Texture checked;

            if (!CookBumpIndexImage(bump->bake.width, bump->bake.height, levels, image, error) || !WriteGstxV2(image, encoded, error) ||
                !ReadGstxV2(encoded, checked, error))
            {
                return Fail(bump->mesh + " " + bump->material + " (bump index): " + error);
            }

            pack.textures.push_back(std::move(encoded));
            pack.textureFlags.push_back(kD3txFlagBumpIndex);
            blocks += checked.blocks;
        }

        pack.bumps.push_back(record);
        bumpBytes += blocks * kGsBlockBytes;
        bumpReport += std::string(bumpReport.empty() ? "" : ",") + "\n    { \"mesh\": " + JsonString(bump->mesh) + ", \"surface\": " +
                      std::to_string(bump->surface) + ", \"material\": " + JsonString(bump->material) + ", \"first_texture\": " +
                      std::to_string(record.firstTexture) + ", \"layers\": " + std::to_string(record.layers) + ", \"vram_bytes\": " +
                      std::to_string(blocks * kGsBlockBytes) + " }";
    }

    std::vector<std::uint8_t> file;
    TexturePack check;
    pack.fileOrder = StreamingOrder(pack, world);

    if (!WriteD3tx(pack, file, error) || !ReadD3tx(file, check, error))
    {
        return Fail("texture pack: " + error);
    }

    if (!WriteFile(output / (stem + ".d3tx"), file.data(), file.size()))
    {
        return false;
    }

    // The pages' texels as the GS reads them back out of the written package (the CLUT entry's
    // alpha, which the lightmap pass multiplies by): the retail gate's reference samples these.
    std::vector<std::uint8_t> lightmaps;
    const auto PutU32 = [&lightmaps](std::uint32_t value)
    {
        for (int shift = 0; shift < 32; shift += 8)
        {
            lightmaps.push_back(static_cast<std::uint8_t>(value >> shift));
        }
    };

    PutU32(static_cast<std::uint32_t>(check.lightmapPages.size()));

    for (std::size_t index = 0; index < check.lightmapPages.size(); ++index)
    {
        GstxV2Texture page;

        if (!ReadGstxV2(check.textures[check.lightmapPages[index]], page, error))
        {
            return Fail("lightmap page " + std::to_string(index) + ": " + error);
        }

        PutU32(static_cast<std::uint32_t>(page.width));
        PutU32(static_cast<std::uint32_t>(page.height));

        for (int y = 0; y < page.height; ++y)
        {
            for (int x = 0; x < page.width; ++x)
            {
                std::uint32_t value = 0;

                if (!SampleGstxV2(page, 0, x, y, value))
                {
                    return Fail("lightmap page " + std::to_string(index) + " cannot be sampled");
                }

                lightmaps.push_back(static_cast<std::uint8_t>(value >> 24));
            }
        }
    }

    if (!WriteFile(output / (stem + ".lightmaps.raw"), lightmaps.data(), lightmaps.size()))
    {
        return false;
    }

    // Likewise each projected light's image, by its light material (<stem>.projectors.raw: u32 count,
    // then per light u32 name bytes, the name, u32 width, u32 height and the texels, row by row).
    std::vector<std::uint8_t> projectors;
    std::uint32_t projectorCount = 0;
    const auto PutProjectorU32 = [&projectors](std::uint32_t value)
    {
        for (int shift = 0; shift < 32; shift += 8)
        {
            projectors.push_back(static_cast<std::uint8_t>(value >> shift));
        }
    };

    PutProjectorU32(0);

    for (std::size_t material = 0; material < materials.size(); ++material)
    {
        const std::uint32_t texture = check.materialTextures[material];

        if (texture >= check.textures.size() || check.textureFlags[texture] != kD3txFlagProjector)
        {
            continue;
        }

        GstxV2Texture image;

        if (!ReadGstxV2(check.textures[texture], image, error))
        {
            return Fail("projected light " + materials[material] + ": " + error);
        }

        PutProjectorU32(static_cast<std::uint32_t>(materials[material].size()));
        projectors.insert(projectors.end(), materials[material].begin(), materials[material].end());
        PutProjectorU32(static_cast<std::uint32_t>(image.width));
        PutProjectorU32(static_cast<std::uint32_t>(image.height));

        for (int y = 0; y < image.height; ++y)
        {
            for (int x = 0; x < image.width; ++x)
            {
                std::uint32_t value = 0;

                if (!SampleGstxV2(image, 0, x, y, value))
                {
                    return Fail("projected light " + materials[material] + " cannot be sampled");
                }

                projectors.push_back(static_cast<std::uint8_t>(value >> 24));
            }
        }

        ++projectorCount;
    }

    for (int shift = 0; shift < 32; shift += 8)
    {
        projectors[static_cast<std::size_t>(shift / 8)] = static_cast<std::uint8_t>(projectorCount >> shift);
    }

    if (!WriteFile(output / (stem + ".projectors.raw"), projectors.data(), projectors.size()))
    {
        return false;
    }

    const std::size_t textured = static_cast<std::size_t>(std::count_if(pack.materialTextures.begin(), pack.materialTextures.end(),
                                                                        [](std::uint32_t texture) { return texture < kD3txSky; }));
    const std::string report = "{\n  \"materials\": " + std::to_string(materials.size()) + ",\n  \"textured_materials\": " +
                               std::to_string(textured) + ",\n  \"textures\": " + std::to_string(pack.textures.size()) + ",\n  \"psmt4\": " +
                               std::to_string(t4) + ",\n  \"vram_bytes\": " + std::to_string(vramBytes) + ",\n  \"cavity_baked\": " +
                               std::to_string(cavities) + ",\n  \"passes\": " + std::to_string(pack.passes.size()) + ",\n  \"channel_split_passes\": " + std::to_string(channelSplits) + ",\n  \"dynamic_passes\": " +
                               std::to_string(dynamicPasses) + ",\n  \"translucent_materials\": " + std::to_string(translucentDrawn) +
                               ",\n  \"translucent_passes\": " + std::to_string(translucentPasses) +
                               ",\n  \"expression_nodes\": " + std::to_string(pack.nodes.size()) +
                               ",\n  \"table_values\": " + std::to_string(pack.tableValues.size()) + ",\n  \"lightmap_pages\": " +
                               std::to_string(pages.size()) + ",\n  \"lightmap_vram_bytes\": " + std::to_string(pageBytes) + ",\n  \"file_bytes\": " +
                               std::to_string(file.size()) + ",\n  \"sky\": " + skyReport + ",\n  \"sky_materials\": " +
                               std::to_string(skyMaterials) + ",\n  \"sky_notes\": [" + skyNotes + "],\n  \"projected_lights\": [" + projectorReport +
                               "\n  ],\n  \"projector_vram_bytes\": " + std::to_string(projectorBytes) + ",\n  \"bumps\": [" + bumpReport +
                               "\n  ],\n  \"bump_vram_bytes\": " + std::to_string(bumpBytes) + ",\n  \"texture_list\": [" + textureReport +
                               "\n  ],\n  \"material_passes\": [" + passReport + "\n  ],\n  \"untextured\": [" + untextured + "\n  ]\n}\n";
    std::cout << stem << ".d3tx: " << pack.textures.size() << " textures for " << textured << " of " << materials.size() << " materials ("
              << cavities << " with cavity, " << skyMaterials << " showing the sky" << (pack.skies.empty() ? "" : " box") << "), "
              << pack.passes.size() << " passes (" << dynamicPasses << " driven by time, " << translucentPasses << " for " << translucentDrawn
              << " translucent materials), " << vramBytes
              << " bytes of VRAM, " << pages.size() << " lightmap pages (" << pageBytes << " bytes), " << (projectorBytes == 0 ? "" : "projected lights (")
              << (projectorBytes == 0 ? "" : std::to_string(projectorBytes) + " bytes), ")
              << (bumpBytes == 0 ? "" : std::to_string(pack.bumps.size()) + " bumped surfaces (" + std::to_string(bumpBytes) + " bytes of index textures), ")
              << file.size() << " bytes\n";
    return WriteFile(output / (stem + ".textures.json"), report.data(), report.size());
}

// id's _noFalloff: white, zero clamped, with a black border (Image_intrinsic.cpp).
static LightImage NoFalloffImage()
{
    RgbaImage image;
    image.Allocate(64, 16);

    for (int y = 0; y < 16; ++y)
    {
        for (int x = 0; x < 64; ++x)
        {
            const std::uint8_t value = x > 0 && x < 63 && y > 0 && y < 15 ? 255 : 0;
            std::uint8_t * texel = image.At(x, y);
            texel[0] = value;
            texel[1] = value;
            texel[2] = value;
            texel[3] = value;
        }
    }

    return LightImage::FromRgba(image);
}

// Classifies the map's lights, bakes the static ones and writes <stem>.lights.json.
// The map's entities and the light context (targets, the map script) the lighting job reads.
static bool ReadMapEntities(ResourceCatalog & catalog, const std::string & map, const WorldLightingJob & job, std::vector<MapEntity> & entities,
                            LightContext & context)
{
    std::string error;
    std::vector<std::uint8_t> bytes;

    if (!catalog.Read(map + ".map", bytes, error) ||
        !ParseMapEntities(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), entities, error))
    {
        return Fail(map + ".map: " + error);
    }

    std::string script;

    if (!job.script.empty())
    {
        if (!catalog.Read(job.script, bytes, error))
        {
            return Fail(job.script + ": " + error);
        }

        script.assign(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    }

    context = MakeLightContext(entities, script);
    return true;
}

static bool BakeWorldLighting(ResourceCatalog & catalog, const std::map<std::string, MaterialInfo> & declared, const MaterialTables & tables,
                              const std::vector<MapEntity> & entities, const LightContext & context, const ProcFile & proc,
                              const WorldLightingJob & job, WorldLighting & lighting, std::vector<LightmapPage> & pages, const fs::path & output,
                              const std::string & stem)
{
    std::string error;
    std::map<std::string, LightImage> images;
    std::string imageError;

    // Generated BIMAGEs by name (level 0), decoded once; null when unavailable.
    const auto Image = [&](const std::string & name, int usage) -> const LightImage *
    {
        const std::string key = Lowercase(name) == "_nofalloff" ? std::string("_nofalloff") : GeneratedImageName(name, usage);
        const auto found = images.find(key);

        if (found != images.end())
        {
            return &found->second;
        }

        if (key == "_nofalloff")
        {
            return &images.emplace(key, NoFalloffImage()).first->second;
        }

        std::vector<std::uint8_t> file;
        RgbaImage pixels;
        std::string readError;

        if (!catalog.Read(key, file, readError) || !DecodeBimage(file, 0, pixels, readError))
        {
            imageError = key + ": " + readError;
            return nullptr;
        }

        return &images.emplace(key, LightImage::FromRgba(pixels)).first->second;
    };

    const auto DefaultFalloff = [&declared](const char * material)
    {
        const auto found = declared.find(material);
        return found != declared.end() ? found->second.lightFalloffImage : std::string();
    };

    const std::string pointFalloff = DefaultFalloff("lights/defaultpointlight");
    const std::string projectedFalloff = DefaultFalloff("lights/defaultprojectedlight");
    LightmapScene scene;
    scene.proc = &proc;
    std::array<std::size_t, static_cast<std::size_t>(LightClass::Count)> classes = {};
    std::map<std::string, std::size_t> reasons;
    std::size_t lights = 0;
    std::size_t refused = 0;
    std::size_t dark = 0;
    std::size_t shadowed = 0;
    std::string lightList;

    // Who switches each light: the entities whose target keys name it.
    std::map<std::string, std::set<std::string> > targeters;

    for (const MapEntity & entity : entities)
    {
        for (const auto & [key, value] : entity.keys)
        {
            if (key.rfind("target", 0) == 0 && key.find("_") == std::string::npos)
            {
                targeters[Lowercase(value)].insert(Lowercase(entity.String("name")));
            }
        }
    }

    // A layer per switch group (RENDERING_ARCHITECTURE.md 8.2): lights the same entities alone switch,
    // starting alike, light together (a switched light's stages do not move, so its level alone sets
    // its scale, whatever its shader). One a script names, that can break or that nothing switches is
    // a group of its own, as is every sound light; animated lights group by shader and parms, which
    // their tables read.
    std::map<std::string, std::size_t> layerOfKey;

    for (const MapEntity & entity : entities)
    {
        if (Lowercase(entity.String("classname")) != "light")
        {
            continue;
        }

        ++lights;
        RenderLight light;

        if (!ParseRenderLight(entity, light, error))
        {
            // id spawns it without a volume: nothing to light.
            ++refused;
            continue;
        }

        const auto found = declared.find(light.shader);
        const MaterialInfo * material = found != declared.end() ? &found->second : nullptr;
        std::string reason;
        const LightClass lightClass = ClassifyLight(entity, light, material, context, reason);
        ++classes[static_cast<std::size_t>(lightClass)];
        ++reasons[std::string(LightClassName(lightClass)) + ": " + reason];
        lightList += std::string(lightList.empty() ? "" : ",") + "\n    { \"name\": " + JsonString(light.name) + ", \"class\": \"" +
                     LightClassName(lightClass) + "\", \"shader\": " + JsonString(light.shader) + ", \"reason\": " + JsonString(reason) + " }";

        const bool layered = lightClass == LightClass::Animated || lightClass == LightClass::Switched || lightClass == LightClass::Sound;

        if (lightClass != LightClass::Static && !layered)
        {
            continue;
        }

        LightSource source;
        source.name = light.name;
        source.castsShadows = job.shadows && !light.noShadows;
        source.ambient = material->ambientLight;

        if (!DeriveLightVolume(light, source.volume, error))
        {
            return Fail(error);
        }

        source.stages = EvaluateLightStages(*material, light, &tables, job.lightScale);

        // An animated or sound light bakes at its brightest (its tables over eight seconds, sound at
        // full amplitude), which its run-time level then scales down.
        if (lightClass == LightClass::Animated || lightClass == LightClass::Sound)
        {
            const auto Sum = [](const std::vector<LightStageColor> & stages)
            {
                float sum = 0.0f;

                for (const LightStageColor & stage : stages)
                {
                    sum += stage.color[0] + stage.color[1] + stage.color[2];
                }

                return sum;
            };

            const float sound = lightClass == LightClass::Sound ? 1.0f : 0.0f;
            source.stages = EvaluateLightStages(*material, light, &tables, job.lightScale, 0.0f, sound);

            for (int step = 1; step < 128; ++step)
            {
                std::vector<LightStageColor> stages = EvaluateLightStages(*material, light, &tables, job.lightScale, static_cast<float>(step) / 16.0f, sound);

                if (Sum(stages) > Sum(source.stages))
                {
                    source.stages = std::move(stages);
                }
            }
        }

        if (source.stages.empty())
        {
            ++dark;
            continue;
        }

        const std::string & falloff = !material->lightFalloffImage.empty() ? material->lightFalloffImage : light.pointLight ? pointFalloff : projectedFalloff;
        source.falloff = falloff.empty() ? nullptr : Image(falloff, kTextureUsageDefault);

        if (!falloff.empty() && source.falloff == nullptr)
        {
            return Fail("light " + light.name + " falloff " + imageError);
        }

        for (const LightStageColor & stage : source.stages)
        {
            const LightImage * image = Image(stage.image, kTextureUsageLight);

            if (image == nullptr)
            {
                return Fail("light " + light.name + " image " + imageError);
            }

            source.images.push_back(image);
        }

        if (layered)
        {
            const std::string name = Lowercase(light.name);
            const auto switched = targeters.find(name);
            const bool alone = lightClass == LightClass::Sound || switched == targeters.end() || ScriptMentions(context, light.name) ||
                               entity.Int("health", 0) > 0 || !entity.String("broken").empty() || entity.Bool("break", false);
            std::string key = std::to_string(static_cast<int>(lightClass)) + "|" + (lightClass == LightClass::Switched ? std::string() : light.shader) + "|" +
                              (entity.Bool("start_off", false) ? "off" : "on");

            if (alone)
            {
                key += "|" + name;
            }
            else
            {
                for (const std::string & targeter : switched->second)
                {
                    key += "|" + targeter;
                }
            }

            if (lightClass == LightClass::Animated)
            {
                for (const float parm : light.parms)
                {
                    key += "|" + Real(parm);
                }
            }

            const auto [entry, inserted] = layerOfKey.emplace(key, scene.layers.size());

            if (inserted)
            {
                LightmapLayer layer;
                layer.lightClass = lightClass;
                scene.layers.push_back(std::move(layer));
            }

            // The reference the run-time level scales: the stages' colours without r_lightScale, as the
            // PS2 evaluates the light's shader.
            Vec3 color = {};

            for (const LightStageColor & stage : source.stages)
            {
                color = { color[0] + stage.color[0] / job.lightScale, color[1] + stage.color[1] / job.lightScale,
                          color[2] + stage.color[2] / job.lightScale };
            }

            source.layer = static_cast<int>(entry->second);
            scene.layers[entry->second].lights.push_back(light.name);
            scene.layers[entry->second].colors.push_back(color);
        }

        shadowed += source.castsShadows ? 1U : 0U;
        scene.lights.push_back(std::move(source));
    }

    // Alpha-tested materials' coverage, by material (the index in scene.masks, or -1 without one).
    std::map<std::string, int> maskOf;
    std::size_t maskRefusals = 0;
    std::string maskList;

    const auto shadowMask = [&](const std::string & name, const MaterialInfo & info)
    {
        const auto known = maskOf.find(name);

        if (known != maskOf.end())
        {
            return known->second;
        }

        int index = -1;
        const char * reason = nullptr;

        if (!job.alphaShadows || !job.shadows || !info.alphaTest || info.diffuseStage < 0)
        {
            maskOf.emplace(name, -1);
            return -1;
        }

        const MaterialStage & stage = info.stages[static_cast<std::size_t>(info.diffuseStage)];
        std::vector<std::uint8_t> bytes;
        RgbaImage coverage;
        std::string readError;

        if (std::any_of(stage.matrixRoots.begin(), stage.matrixRoots.end(), [](int root) { return root >= 0; }))
        {
            // A moving or scaled texture: the static UVs would place the pattern wrong.
            reason = "texture matrix";
        }
        else if (!catalog.Read(GeneratedImageName(info.diffuse, kTextureUsageCoverage), bytes, readError) ||
                 !DecodeBimage(bytes, 0, coverage, readError))
        {
            reason = "no coverage image";
        }
        else
        {
            ExpressionInputs inputs;
            const ShaderParms parms = WorldShaderParms();
            std::copy(parms.begin(), parms.end(), inputs.parms.begin());
            inputs.tables = &tables;
            const float reference = std::clamp(EvaluateExpression(stage.alphaTestValue, inputs, 0.5f), 0.0f, 1.0f);
            std::vector<std::uint8_t> alpha(static_cast<std::size_t>(coverage.width) * static_cast<std::size_t>(coverage.height));

            for (int y = 0; y < coverage.height; ++y)
            {
                for (int x = 0; x < coverage.width; ++x)
                {
                    alpha[static_cast<std::size_t>(y) * static_cast<std::size_t>(coverage.width) + static_cast<std::size_t>(x)] = coverage.At(x, y)[3];
                }
            }

            ShadowMask mask;

            if (BuildShadowMask(coverage.width, coverage.height, alpha, reference, mask))
            {
                index = static_cast<int>(scene.masks.size());
                scene.masks.push_back(std::move(mask));
            }
            else
            {
                reason = "empty coverage image";
            }
        }

        maskRefusals += reason != nullptr ? 1U : 0U;
        maskList += std::string(maskList.empty() ? "" : ",") + "\n    { \"material\": " + JsonString(name) + ", \"mask\": " +
                    (reason == nullptr ? std::string("true") : "false, \"reason\": " + JsonString(reason)) +
                    (reason == nullptr ? ", \"size\": \"" + std::to_string(coverage.width) + "x" + std::to_string(coverage.height) + "\"" : std::string()) +
                    " }";
        maskOf.emplace(name, index);
        return index;
    };

    for (const ProcModel & model : proc.models)
    {
        for (const ProcSurface & surface : model.surfaces)
        {
            const auto found = declared.find(Lowercase(surface.material));
            SurfaceShading shading;

            if (found != declared.end())
            {
                shading.lit = found->second.lit;
                shading.castsShadow = found->second.castsShadow;
                shading.vertexLit = found->second.alphaTest || found->second.translucent;
                shading.mask = shadowMask(Lowercase(surface.material), found->second);
            }

            scene.materials.emplace(surface.material, shading);
        }
    }

    // Brush entities left out of the area models shadow too: their inline models sit at the
    // entity's origin and axis.
    std::map<std::string, const ProcModel *> inlineModels;

    for (const ProcModel & model : proc.models)
    {
        inlineModels.emplace(Lowercase(model.name), &model);
    }

    std::size_t staticModels = 0;

    for (const MapEntity & entity : entities)
    {
        const auto found = inlineModels.find(Lowercase(entity.String("model")));

        if (Lowercase(entity.String("classname")) != "func_static" || found == inlineModels.end() || found->first.rfind("_area", 0) == 0)
        {
            continue;
        }

        Vec3 origin = {};
        std::array<Vec3, 3> axis = {};
        entity.Placement(origin, axis);

        ++staticModels;

        for (const ProcSurface & surface : found->second->surfaces)
        {
            const auto shading = scene.materials.find(surface.material);

            if (shading == scene.materials.end() || !(shading->second.castsShadow || shading->second.mask >= 0))
            {
                continue;
            }

            for (std::size_t index = 0; index + 2 < surface.indices.size(); index += 3)
            {
                Occluder occluder;
                occluder.mask = shading->second.mask;

                for (std::size_t corner = 0; corner < 3; ++corner)
                {
                    const ProcVertex & vertex = surface.vertices[surface.indices[index + corner]];
                    const auto & local = vertex.position;
                    occluder.uv[corner] = vertex.uv;

                    for (std::size_t component = 0; component < 3; ++component)
                    {
                        occluder.corners[corner][component] = origin[component] + local[0] * axis[0][component] + local[1] * axis[1][component] +
                                                              local[2] * axis[2][component];
                    }
                }

                scene.occluders.push_back(occluder);
            }
        }
    }

    LightmapStats stats;
    const auto started = std::chrono::steady_clock::now();

    if (!BakeLightmaps(scene, job.policy, lighting, pages, stats, error))
    {
        return Fail("lightmaps: " + error);
    }

    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::string classReport;

    for (std::size_t index = 0; index < classes.size(); ++index)
    {
        classReport += std::string(index == 0 ? "" : ", ") + "\"" + LightClassName(static_cast<LightClass>(index)) + "\": " + std::to_string(classes[index]);
    }

    std::string reasonReport;

    for (const auto & [reason, count] : reasons)
    {
        reasonReport += std::string(reasonReport.empty() ? "" : ",") + "\n    " + JsonString(reason) + ": " + std::to_string(count);
    }

    std::string layerReport;
    std::size_t layerLights = 0;

    for (std::size_t index = 0; index < scene.layers.size(); ++index)
    {
        const LightmapLayer & layer = scene.layers[index];
        const LightmapStats::Layer & baked = stats.layers[index];
        std::string names;

        for (const std::string & name : layer.lights)
        {
            names += std::string(names.empty() ? "" : ", ") + JsonString(name);
        }

        layerLights += layer.lights.size();
        layerReport += std::string(layerReport.empty() ? "" : ",") + "\n    { \"class\": \"" + LightClassName(layer.lightClass) + "\", \"lights\": [" + names +
                       "], \"charts\": " + std::to_string(baked.charts) + ", \"texels\": " + std::to_string(baked.texels) + ", \"surfaces\": " +
                       std::to_string(baked.surfaces) + ", \"triangles\": " + std::to_string(baked.triangles) + " }";
    }

    const std::string report = "{\n  \"lights\": " + std::to_string(lights) + ",\n  \"refused\": " + std::to_string(refused) + ",\n  \"classes\": { " +
                               classReport + " },\n  \"baked\": " + std::to_string(scene.lights.size() - layerLights) + ",\n  \"layer_lights\": " +
                               std::to_string(layerLights) + ",\n  \"layer_charts\": " + std::to_string(stats.layerCharts) + ",\n  \"layer_texels\": " +
                               std::to_string(stats.layerTexels) + ",\n  \"layer_pages\": " + std::to_string(stats.layerPages) +
                               ",\n  \"baked_shadowed\": " +
                               std::to_string(shadowed) + ",\n  \"baked_dark\": " + std::to_string(dark) + ",\n  \"entity_occluder_models\": " +
                               std::to_string(staticModels) + ",\n  \"occluders\": " + std::to_string(stats.occluders) + ",\n  \"masked_occluders\": " +
                               std::to_string(stats.maskedOccluders) + ",\n  \"masked_hits\": " + std::to_string(stats.maskedHits) +
                               ",\n  \"patterned_lights\": " + std::to_string(stats.patternedLights) + ",\n  \"pattern_charts\": " +
                               std::to_string(stats.patternCharts) + ",\n  \"pattern_texels\": " + std::to_string(stats.patternTexels) + ",\n  \"shadow_masks\": " + std::to_string(scene.masks.size()) + ",\n  \"shadow_mask_refusals\": " +
                               std::to_string(maskRefusals) + ",\n  \"shadow_mask_materials\": [" + maskList + "\n  ],\n  \"lit_surfaces\": " +
                               std::to_string(stats.litSurfaces) + ",\n  \"vertex_lit_surfaces\": " + std::to_string(stats.vertexLitSurfaces) +
                               ",\n  \"lights_per_lit_surface\": " + Ratio(stats.surfaceLights, stats.litSurfaces) +
                               ",\n  \"max_lights_per_surface\": " + std::to_string(stats.maxSurfaceLights) + ",\n  \"charts\": " +
                               std::to_string(stats.charts) + ",\n  \"point_charts\": " + std::to_string(stats.pointCharts) +
                               ",\n  \"scaled_charts\": " + std::to_string(stats.scaledCharts) + ",\n  \"texels\": " + std::to_string(stats.texels) +
                               ",\n  \"pages\": " + std::to_string(stats.pages) + ",\n  \"rays\": " + std::to_string(stats.rays) +
                               ",\n  \"clipped\": " + std::to_string(stats.clippedTexels) + ",\n  \"max_intensity\": " + Real(stats.maxIntensity) +
                               ",\n  \"chroma_tested\": " + std::to_string(stats.chromaTested) + ",\n  \"chroma_split\": " +
                               std::to_string(stats.chromaSplit) + ",\n  \"chroma_triangles\": " + std::to_string(stats.chromaTriangles) +
                               ",\n  \"chroma_vertices\": " + std::to_string(stats.chromaVertices) + ",\n  \"chroma_rays\": " +
                               std::to_string(stats.chromaRays) + ",\n  \"lit_texels\": " + std::to_string(stats.litTexels) +
                               ",\n  \"off_color_texels\": " + std::to_string(stats.offColorTexels) +
                               ",\n  \"probes\": " + std::to_string(stats.probes) + ",\n  \"probe_shares\": " + std::to_string(stats.probeShares) +
                               ",\n  \"probe_rays\": " + std::to_string(stats.probeRays) + ",\n  \"probe_cells_outside\": " +
                               std::to_string(stats.probeCellsOutside) + ",\n  \"probe_empty_areas\": " + std::to_string(stats.probeEmptyAreas) +
                               ",\n  \"probe_outdoor\": " + std::to_string(stats.probeOutdoor) + ",\n  \"probe_outdoor_skipped\": " +
                               std::to_string(stats.probeOutdoorSkipped) +
                               ",\n  \"seconds\": " + Number(seconds) + ",\n  \"reasons\": {" + reasonReport + "\n  },\n  \"layers\": [" + layerReport +
                               "\n  ],\n  \"light_list\": [" + lightList +
                               "\n  ]\n}\n";
    std::cout << stem << ".lights.json: " << lights << " lights, " << scene.lights.size() - layerLights << " baked (" << shadowed << " shadowed) into "
              << stats.pages << " pages of " << stats.charts << " charts, " << scene.layers.size() << " layers of " << layerLights << " lights on "
              << stats.layerPages << " pages of " << stats.layerCharts << " charts, " << stats.rays << " rays, " << stats.chromaTriangles
              << " triangles added for chroma, " << stats.probes << " probes (" << stats.probeShares << " layer shares, " << stats.probeEmptyAreas
              << " areas without), " << Number(seconds) << " s\n";
    return WriteFile(output / (stem + ".lights.json"), report.data(), report.size());
}

// The light materials the PS2 draws as projector lights besides the flashlight (RENDERING_ARCHITECTURE.md
// 8.4, DL1 and DL2): every class's flash shader (mtr_flashShader, its muzzle light), projectile lights
// (mtr_light_shader in flight, mtr_explode_light_shader at the impact) and exploding moveables'
// (mtr_lightexplode), the light actions of the fx declarations the map's entities and the classes name,
// and the shader of each map light bound to a mover or joint (the bake's class E, which it leaves out).
// Each joins the world's materials as a projected light's does; one the projector cannot draw (more than
// one image stage, its own falloff image) is left out and named in 'refused'. A texture matrix is the
// scene's to apply to the light's projection (scene.cpp, LightProjector).
struct DynamicLightMaterials
{
    std::set<std::string> materials;
    std::vector<std::string> refused;
    std::size_t flashShaders = 0;
    std::size_t projectileShaders = 0;
    std::size_t fxShaders = 0;
    std::size_t boundLights = 0;
};

static bool AddDynamicLightMaterials(ResourceCatalog & catalog, const EntityDefs & defs, const std::vector<MapEntity> & entities,
                                     std::map<std::string, MaterialInfo> & declared, std::set<std::string> & projectedLights,
                                     std::vector<std::string> & extraMaterials, DynamicLightMaterials & found)
{
    std::set<std::string> wanted;

    for (const auto & [className, def] : defs)
    {
        const std::string * shader = FindEntityDefKey(defs, className, "mtr_flashshader");

        if (shader != nullptr && !shader->empty() && wanted.insert(Lowercase(*shader)).second)
        {
            ++found.flashShaders;
        }

        for (const char * key : { "mtr_light_shader", "mtr_explode_light_shader", "mtr_lightexplode" })
        {
            shader = FindEntityDefKey(defs, className, key);

            if (shader != nullptr && !shader->empty() && wanted.insert(Lowercase(*shader)).second)
            {
                ++found.projectileShaders;
            }
        }
    }

    // An fx's light actions (light "shader", r, g, b, radius), for the fx declarations a value names
    // (func_fx's fx key, a class's fx_* keys), as AddParticleMaterials finds their particles.
    std::map<std::string, std::vector<std::string> > effects;
    std::vector<std::uint8_t> bytes;
    std::string error;

    for (const auto & [name, entry] : catalog.Entries())
    {
        if (name.rfind("fx/", 0) != 0 || name.size() <= 3 || name.compare(name.size() - 3, 3, ".fx") != 0)
        {
            continue;
        }

        if (!catalog.Read(name, bytes, error) ||
            !ParseDeclValues(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), "fx", { "light" }, effects, error))
        {
            return Fail(entry.name + ": " + error);
        }
    }

    const auto AddEffectLights = [&](const std::string & value)
    {
        const auto effect = effects.find(Lowercase(value));

        if (effect == effects.end())
        {
            return;
        }

        for (const std::string & shader : effect->second)
        {
            if (!shader.empty() && wanted.insert(shader).second)
            {
                ++found.fxShaders;
            }
        }
    };

    for (const MapEntity & entity : entities)
    {
        for (const auto & [key, value] : entity.keys)
        {
            AddEffectLights(value);
        }
    }

    for (const auto & [className, def] : defs)
    {
        for (const auto & [key, value] : def.keys)
        {
            AddEffectLights(value);
        }
    }

    for (const MapEntity & entity : entities)
    {
        if (Lowercase(entity.String("classname")) != "light" || (entity.Find("bind") == nullptr && entity.Find("bindtojoint") == nullptr))
        {
            continue;
        }

        const bool projected = entity.Find("light_target") != nullptr;
        const std::string shader = Lowercase(entity.String("texture", projected ? "lights/defaultprojectedlight" : "lights/defaultpointlight"));
        found.boundLights += 1;
        wanted.insert(shader);
    }

    for (const std::string & material : wanted)
    {
        if (declared.count(material) == 0)
        {
            // id makes an implicit material of an undeclared name with an image of that name.
            std::string scanError;
            const std::string implicit = material + " { { blend blend\ncolored\nmap \"" + material + "\"\nclamp\n} }\n";

            if (catalog.Find(GeneratedImageName(material, kTextureUsageLight)) == nullptr || !ScanMaterials(implicit, declared, scanError))
            {
                found.refused.push_back(material + ": no material or image");
                continue;
            }
        }

        const MaterialInfo & info = declared.at(material);
        const std::string falloff = Lowercase(info.lightFalloffImage);
        std::size_t mapped = 0;
        std::string image;

        for (const MaterialStage & stage : info.stages)
        {
            mapped += stage.map.empty() ? 0U : 1U;
            image = stage.map.empty() ? image : stage.map;
        }

        // A class may name a light whose image only another level's containers hold (an expansion's).
        const char * reason = info.fogLight || info.blendLight ? "a fog or blend light"
                              : mapped != 1                   ? "not one image stage"
                              : !falloff.empty() && falloff != "_nofalloff" ? "its own falloff image"
                              : catalog.Find(GeneratedImageName(image, kTextureUsageLight)) == nullptr ? "its image is not in the containers"
                                                              : nullptr;

        if (reason != nullptr)
        {
            found.refused.push_back(material + ": " + reason);
            continue;
        }

        found.materials.insert(material);
        projectedLights.insert(material);

        if (std::find(extraMaterials.begin(), extraMaterials.end(), material) == extraMaterials.end())
        {
            extraMaterials.push_back(material);
        }
    }

    return true;
}

static bool CookWorldFile(const fs::path & data, const fs::path & jobPath, const fs::path & output, const fs::path & previews)
{
    std::string jobText;
    JsonValue root;
    std::string error;
    std::string map;
    std::vector<std::string> containers;
    WorldPolicy policy;
    WorldTextureJob textures;
    WorldLightingJob lightingJob;

    if (!ReadFile(jobPath, kMaxJobBytes, jobText))
    {
        return false;
    }

    if (!ParseJson(jobText, root, error))
    {
        return Fail(jobPath.string() + ": " + error);
    }

    if (!ParseWorldJob(root, map, containers, policy, textures, lightingJob))
    {
        return false;
    }

    const JsonValue * const procOverride = root.Find("proc");
    const fs::path procPath = procOverride != nullptr ? jobPath.parent_path() / procOverride->text : data / (map + ".proc");
    // What the report names as the cook's input, relative to --data or the containers.
    std::string source = map + ".proc";
    ProcFile proc;

    if (containers.empty())
    {
        std::string procText;

        if (!ReadFile(procPath, kMaxProcBytes, procText))
        {
            return false;
        }

        if (!ParseProc(procText, proc, error))
        {
            return Fail(procPath.string() + ": " + error);
        }
    }
    else
    {
        // The binary cache id's loader would read first (idRenderWorldLocal::InitFromMap).
        std::vector<fs::path> inputs;
        ResourceCatalog catalog;
        std::vector<std::uint8_t> bytes;
        const std::string name = "generated/" + map + ".bproc";

        for (const std::string & container : containers)
        {
            inputs.push_back(data / container);
        }

        source = name;

        if (!catalog.Open(inputs, error) || !catalog.Read(name, bytes, error))
        {
            return Fail(name + ": " + error);
        }

        if (!ParseBinaryProc(bytes, proc, error))
        {
            return Fail(name + ": " + error);
        }
    }

    std::error_code status;
    fs::create_directories(output, status);

    if (status)
    {
        return Fail("cannot create " + output.string());
    }

    const std::string stem = fs::path(map).filename().string();
    ResourceCatalog materialCatalog;
    std::map<std::string, MaterialInfo> declared;
    MaterialTables tables;
    WorldLighting lighting;
    std::vector<LightmapPage> pages;

    if (textures.enabled && (!OpenMaterialCatalog(data, containers, textures, materialCatalog) || !ScanCatalogMaterials(materialCatalog, declared, tables)))
    {
        return false;
    }

    std::map<std::string, std::array<double, 2> > modelTotals;

    if (root.Find("models") != nullptr && (!textures.enabled || !AddModelMaterials(materialCatalog, root.Find("models"), policy.extraMaterials, modelTotals)))
    {
        return textures.enabled ? false : Fail("models need a textures section");
    }

    // The projected lights the game can create (a weapon's flashlight): each class's light material
    // joins the world's materials, so the D3TX cooks its image for the PS2 to project (id makes an
    // implicit material of an undeclared name with an image of that name, as for lights/flashlight5).
    EntityDefs defs;
    std::set<std::string> projectedLights;

    if (const JsonValue * lights = root.Find("projected_lights"); lights != nullptr && !lights->items.empty())
    {
        if (!textures.enabled)
        {
            return Fail("projected_lights need a textures section");
        }

        if (!ScanCatalogEntityDefs(materialCatalog, defs))
        {
            return false;
        }

        for (const JsonValue & item : lights->items)
        {
            const std::string className = Lowercase(item.text);
            const std::string * shader = FindEntityDefKey(defs, className, "mtr_flashshader");
            const std::string * point = FindEntityDefKey(defs, className, "flashpointlight");

            if (shader == nullptr || shader->empty() || (point != nullptr && *point != "0"))
            {
                return Fail("projected light " + item.text + " is not a class with a projected mtr_flashShader");
            }

            const std::string material = Lowercase(*shader);

            if (declared.count(material) == 0)
            {
                std::string scanError;
                const std::string implicit = material + " { { blend blend\ncolored\nmap \"" + material + "\"\nclamp\n} }\n";

                if (materialCatalog.Find(GeneratedImageName(material, kTextureUsageLight)) == nullptr || !ScanMaterials(implicit, declared, scanError))
                {
                    return Fail("projected light " + item.text + ": no material or image " + material);
                }
            }

            projectedLights.insert(material);

            if (std::find(policy.extraMaterials.begin(), policy.extraMaterials.end(), material) == policy.extraMaterials.end())
            {
                policy.extraMaterials.push_back(material);
            }
        }
    }

    for (const std::string & material : policy.extraMaterials)
    {
        if (declared.count(material) == 0)
        {
            return Fail("extra material " + material + " is not declared in the material containers");
        }
    }

    std::vector<MapEntity> entities;
    LightContext context;
    StaticModelStats staticModels;

    if (lightingJob.enabled && !ReadMapEntities(materialCatalog, map, lightingJob, entities, context))
    {
        return false;
    }

    DynamicLightMaterials dynamicLights;

    if (const JsonValue * dynamic = root.Find("dynamic_lights"); dynamic != nullptr && dynamic->boolean)
    {
        if (!textures.enabled || !lightingJob.enabled)
        {
            return Fail("dynamic_lights needs textures and lighting sections (the map's lights)");
        }

        if (defs.empty() && !ScanCatalogEntityDefs(materialCatalog, defs))
        {
            return false;
        }

        if (!AddDynamicLightMaterials(materialCatalog, defs, entities, declared, projectedLights, policy.extraMaterials, dynamicLights))
        {
            return false;
        }

        std::cout << "dynamic lights: " << dynamicLights.materials.size() << " materials (" << dynamicLights.flashShaders << " flash shaders, "
                  << dynamicLights.projectileShaders << " projectile and explosion shaders, " << dynamicLights.fxShaders << " fx shaders, "
                  << dynamicLights.boundLights << " bound map lights), " << dynamicLights.refused.size() << " refused\n";

        for (const std::string & refusal : dynamicLights.refused)
        {
            std::cout << "  refused " << refusal << "\n";
        }
    }

    // The mesh models' census first (it reads the proc's areas before the merge changes them, which
    // its placement does not depend on), then the merge.
    MeshModelStats meshModels;
    const ResourceReader readModel = [&materialCatalog](const std::string & name, std::vector<std::uint8_t> & bytes, std::string & readError)
    {
        readError.clear();
        return materialCatalog.Find(name) != nullptr && materialCatalog.Read(name, bytes, readError);
    };

    if (lightingJob.staticModels && !CensusMeshModels(proc, entities, context, declared, readModel, meshModels, error))
    {
        return Fail("mesh models: " + error);
    }

    std::map<std::string, Skin> skins;

    if (lightingJob.staticModels && !ScanCatalogSkins(materialCatalog, skins))
    {
        return false;
    }

    if (lightingJob.staticModels &&
        !MergeStaticModels(proc, entities, context, declared, staticModels, error, lightingJob.meshModels ? &readModel : nullptr, &skins))
    {
        return Fail("static models: " + error);
    }

    // The rigid entities the merge left (doors, movers, bound models) and the moveables and items whose
    // class gives their model, whole at their rest pose.

    if (lightingJob.staticModels && lightingJob.meshModels)
    {
        if (!ScanCatalogEntityDefs(materialCatalog, defs))
        {
            return false;
        }

        if (!PlaceEntityModels(proc, entities, declared, staticModels, error, &readModel, &skins, &defs))
        {
            return Fail("entity models: " + error);
        }
    }

    // The whole merges nothing names, which the game keeps only as collision.
    if (lightingJob.staticModels)
    {
        MarkFoldedEntities(proc, entities, context, staticModels);
    }

    // The quads the merge kept for their entities' parms (flares, lock lights): <stem>.d3eq, their
    // materials in the D3TX with their Parm nodes kept (the entity's each view).
    std::set<std::string> entityMaterials;

    if (lightingJob.staticModels)
    {
        std::vector<ps2::renderer::quads::QuadSource> quads;

        for (const ProcEntityQuad & quad : proc.entityQuads)
        {
            const std::string material = Lowercase(quad.material);
            const auto info = declared.find(material);

            // A material the PS2 draws no pass of (glass: a heat haze and a mask of the frame's alpha).
            if (info == declared.end() || PlanMaterialPasses(info->second, WorldShaderParms(), tables, true).passes.empty())
            {
                continue;
            }

            ps2::renderer::quads::QuadSource cooked;
            cooked.entity = quad.entity;
            cooked.material = material;
            cooked.kind = quad.kind;
            cooked.spread = quad.spread;
            cooked.corners = quad.corners;
            cooked.uvs = quad.uvs;
            quads.push_back(std::move(cooked));

            if (entityMaterials.insert(material).second && std::find(policy.extraMaterials.begin(), policy.extraMaterials.end(), material) ==
                                                               policy.extraMaterials.end())
            {
                policy.extraMaterials.push_back(material);
            }
        }

        std::vector<std::uint8_t> quadFile;

        if (!ps2::renderer::quads::Write(quads, quadFile, error) || !WriteFile(output / (stem + ".d3eq"), quadFile.data(), quadFile.size()))
        {
            return Fail(stem + ".d3eq: " + (error.empty() ? std::string("cannot write") : error));
        }

        std::cout << stem << ".d3eq: " << quads.size() << " entity quads, " << entityMaterials.size() << " materials, " << quadFile.size()
                  << " bytes\n";
    }

    // The md5 meshes the game's entities draw, and their materials and the game's decals in the D3TX; the
    // job's bumped surfaces among them.
    WorldBumpJob bumpJob;
    std::vector<CookedBump> cookedBumps;

    if (!ParseBumpJob(root.Find("bump"), bumpJob))
    {
        return false;
    }

    std::size_t decalMaterials = 0;
    ParticleMaterials particleMaterials;

    if (const JsonValue * entityMeshes = root.Find("entity_meshes"); entityMeshes != nullptr && entityMeshes->boolean)
    {
        if (!textures.enabled || !lightingJob.enabled)
        {
            return Fail("entity_meshes needs textures and lighting sections (the map's entities)");
        }

        if (defs.empty() && !ScanCatalogEntityDefs(materialCatalog, defs))
        {
            return false;
        }

        if (skins.empty() && !ScanCatalogSkins(materialCatalog, skins))
        {
            return false;
        }

        // The blob shadow under characters (CHARACTER_SHADOWS.md, SH1): a darken by its intrinsic image's
        // alpha, faded by the vertex alpha. The PS2's renderer finds it by this name.
        static constexpr const char * kBlobShadow = "_ps2/blobshadow";
        std::string blobError;

        if (!ScanMaterials(std::string(kBlobShadow) + " { translucent { blend gl_zero, gl_one_minus_src_alpha map _ps2blobshadow vertexColor clamp } }\n",
                           declared, blobError))
        {
            return Fail(std::string(kBlobShadow) + ": " + blobError);
        }

        if (std::find(policy.extraMaterials.begin(), policy.extraMaterials.end(), kBlobShadow) == policy.extraMaterials.end())
        {
            policy.extraMaterials.push_back(kBlobShadow);
        }

        // A projected light's glow where a mirror's view sees it pointed back (the player's flashlight): an additive
        // radial image times the vertex colour. The PS2's renderer finds it by this name too.
        static constexpr const char * kLightGlow = "_ps2/lightglow";

        if (!ScanMaterials(std::string(kLightGlow) + " { translucent { blend add map _ps2lightglow vertexColor clamp } }\n", declared, blobError))
        {
            return Fail(std::string(kLightGlow) + ": " + blobError);
        }

        if (std::find(policy.extraMaterials.begin(), policy.extraMaterials.end(), kLightGlow) == policy.extraMaterials.end())
        {
            policy.extraMaterials.push_back(kLightGlow);
        }

        // A debug job's extra classes (extra_classes: monsters to spawn in a map that places none) walk with
        // the map's entities, and their binaries are staged loose (CookExtraClassFiles).
        std::vector<MapEntity> walked = entities;
        std::vector<std::string> extraClasses;

        if (const JsonValue * extra = root.Find("extra_classes"))
        {
            if (extra->type != JsonValue::Type::Array)
            {
                return Fail("extra_classes must be an array of entity classes");
            }

            for (const JsonValue & item : extra->items)
            {
                if (item.type != JsonValue::Type::String || defs.find(Lowercase(item.text)) == defs.end())
                {
                    return Fail("extra_classes names an undeclared class: " + item.text);
                }

                MapEntity entity;
                entity.keys = { { "classname", Lowercase(item.text) }, { "name", "extra_" + Lowercase(item.text) } };
                walked.push_back(std::move(entity));
                extraClasses.push_back(Lowercase(item.text));
            }
        }

        if (!CookEntityMeshes(materialCatalog, walked, defs, declared, skins, policy.extraMaterials, modelTotals, textures, bumpJob, cookedBumps, output,
                              stem))
        {
            return false;
        }

        decalMaterials = AddDecalMaterials(defs, declared, policy.extraMaterials);

        if (!AddParticleMaterials(materialCatalog, walked, defs, declared, policy.extraMaterials, particleMaterials))
        {
            return false;
        }

        // The previous cook's list goes; staging copies only what the list names.
        std::error_code removed;
        fs::remove(output / (stem + ".extra.json"), removed);

        if (!extraClasses.empty() && !CookExtraClassFiles(materialCatalog, defs, extraClasses, output, stem))
        {
            return false;
        }
    }

    // What the in-world GUIs draw, named by the world so its D3TX cooks them; their fonts follow
    // the language file's aliases (a loose file, like the game's).
    std::size_t guiFiles = 0;
    std::size_t guiFilesMissing = 0;
    std::size_t guiFonts = 0;
    std::map<std::string, std::string> fontAliases;
    const std::size_t namedMaterials = policy.extraMaterials.size();

    if (textures.enabled && lightingJob.staticModels)
    {
        std::string language;
        const fs::path languagePath = data / "strings/english.lang";

        if (fs::exists(languagePath) &&
            (!ReadFile(languagePath, kMaxLanguageBytes, language) || !ReadFontAliases(language, fontAliases, error)))
        {
            return Fail("strings/english.lang: " + error);
        }

        // The weapons' ammo displays: every class with a view model and a "gui" key (the player's weapons).
        std::vector<std::string> modelGuis;

        if (defs.empty() && !ScanCatalogEntityDefs(materialCatalog, defs))
        {
            return false;
        }

        for (const auto & [className, def] : defs)
        {
            const std::string * gui = FindEntityDefKey(defs, className, "gui");
            const std::string * view = FindEntityDefKey(defs, className, "model_view");

            if (gui != nullptr && !gui->empty() && view != nullptr && !view->empty())
            {
                modelGuis.push_back(*gui);
            }
        }

        if (!GatherGuiMaterials(materialCatalog, entities, proc, modelGuis, fontAliases, declared, policy.extraMaterials, guiFiles,
                                guiFilesMissing, guiFonts))
        {
            return false;
        }
    }

    if (lightingJob.enabled &&
        !BakeWorldLighting(materialCatalog, declared, tables, entities, context, proc, lightingJob, lighting, pages, output, stem))
    {
        return false;
    }

    // The diffuse stage's colour registers under each surface's parms tint its vertex colours.
    if (textures.enabled)
    {
        policy.stageColor = [&declared, &tables](const std::string & material, const ShaderParms & parms)
        {
            const auto found = declared.find(Lowercase(material));
            return found == declared.end() ? std::array<float, 3>{ 1.0f, 1.0f, 1.0f } : PlanMaterialPasses(found->second, parms, tables).diffuseColor;
        };
    }

    World world;
    WorldCookStats stats;
    std::vector<std::uint8_t> file;
    World check;

    if (!CookWorld(proc, policy, world, stats, error, lightingJob.enabled ? &lighting : nullptr) || !WriteD3wd(world, file, error))
    {
        return Fail(procPath.string() + ": " + error);
    }

    // The target admits exactly what the reader admits; never publish a file it would refuse.
    if (!ReadD3wd(file, check, error))
    {
        return Fail("cooked world fails validation: " + error);
    }

    if (!WriteFile(output / (stem + ".d3wd"), file.data(), file.size()))
    {
        return false;
    }

    std::string report = "{\n  \"map\": " + JsonString(map) + ",\n  \"source\": " + JsonString(source) +
                         ",\n";
    report += "  \"areas\": " + std::to_string(world.areas.size()) + ",\n  \"surfaces\": " + std::to_string(world.surfaces.size()) +
              ",\n  \"materials\": " + std::to_string(world.materials.size()) + ",\n  \"portals\": " + std::to_string(world.portals.size()) +
              ",\n  \"nodes\": " + std::to_string(world.nodes.size()) + ",\n  \"skipped_models\": " + std::to_string(stats.skippedModels) +
              ",\n  \"triangles\": " + std::to_string(stats.triangles) + ",\n  \"batches\": " + std::to_string(stats.batches) +
              ",\n  \"strips\": " + std::to_string(stats.strips) + ",\n  \"transformed_vertices\": " + std::to_string(stats.transformedVertices) +
              ",\n  \"emitted_vertices\": " + std::to_string(stats.emittedVertices) +
              ",\n  \"triangles_per_strip\": " + Ratio(stats.triangles, stats.strips) +
              ",\n  \"transformed_per_triangle\": " + Ratio(stats.transformedVertices, stats.triangles) +
              ",\n  \"emitted_per_triangle\": " + Ratio(stats.emittedVertices, stats.triangles) +
              ",\n  \"triangles_per_batch\": " + Ratio(stats.triangles, stats.batches) +
              ",\n  \"lit_batches\": " + std::to_string(stats.litBatches) + ",\n  \"layers\": " + std::to_string(world.layers.size()) +
              ",\n  \"layer_batches\": " + std::to_string(stats.layerBatches) + ",\n  \"layer_packet_bytes\": " +
              std::to_string(stats.layerPacketBytes) + ",\n  \"lightmap_pages\": " + std::to_string(world.lightmapPages) +
              ",\n  \"packet_bytes\": " + std::to_string(stats.packetBytes) + ",\n  \"file_bytes\": " + std::to_string(file.size()) +
              ",\n  \"max_position_error\": " + Real(stats.maxPositionError) + ",\n  \"max_uv_error\": " + Real(stats.maxUvError) + ",\n";

    if (lightingJob.staticModels)
    {
        std::string kept;

        for (const auto & [reason, count] : staticModels.kept)
        {
            kept += std::string(kept.empty() ? "" : ", ") + JsonString(reason) + ": " + std::to_string(count);
        }

        std::string meshKept;
        std::string drawnKept;

        for (const auto & [reason, count] : staticModels.meshKept)
        {
            meshKept += std::string(meshKept.empty() ? "" : ", ") + JsonString(reason) + ": " + std::to_string(count);
        }

        for (const auto & [reason, count] : staticModels.drawnKept)
        {
            drawnKept += std::string(drawnKept.empty() ? "" : ", ") + JsonString(reason) + ": " + std::to_string(count);
        }

        std::string foldKept;

        for (const auto & [reason, count] : staticModels.foldKept)
        {
            foldKept += std::string(foldKept.empty() ? "" : ", ") + JsonString(reason) + ": " + std::to_string(count);
        }

        std::string parmMaterials;

        for (const auto & [material, count] : staticModels.parmMaterials)
        {
            parmMaterials += std::string(parmMaterials.empty() ? "" : ", ") + JsonString(material) + ": " + std::to_string(count);
        }

        report += "  \"kept_parm_materials\": { " + parmMaterials + " },\n";
        report += "  \"static_models\": { \"inline\": " + std::to_string(staticModels.inlineModels) + ", \"merged\": " +
                  std::to_string(staticModels.merged) + ", \"partial\": " + std::to_string(staticModels.partial) + ", \"kept_surfaces\": " +
                  std::to_string(staticModels.keptSurfaces) + ", \"parm_surfaces\": " + std::to_string(staticModels.parmSurfaces) + ", \"parm_sets\": " +
                  std::to_string(staticModels.parmSets) + ", \"triangles\": " + std::to_string(staticModels.triangles) + ", \"solid_triangles\": " +
                  std::to_string(staticModels.solidTriangles) + ", \"surfaces_added\": " + std::to_string(staticModels.surfacesAdded) +
                  ", \"kept\": { " + kept + " }, \"mesh_models\": " + std::to_string(staticModels.meshModels) + ", \"mesh_merged\": " +
                  std::to_string(staticModels.meshMerged) + ", \"mesh_partial\": " + std::to_string(staticModels.meshPartial) +
                  ", \"mesh_triangles\": " + std::to_string(staticModels.meshTriangles) + ", \"mesh_solid_triangles\": " +
                  std::to_string(staticModels.meshSolidTriangles) + ", \"mesh_kept\": { " + meshKept + " }, \"drawn_entities\": " +
                  std::to_string(staticModels.drawnEntities) + ", \"drawn_class_entities\": " + std::to_string(staticModels.drawnClassEntities) +
                  ", \"drawn_triangles\": " + std::to_string(staticModels.drawnTriangles) + ", \"gui_surfaces\": " +
                  std::to_string(staticModels.guiSurfaces) + ", \"gui_surfaces_left_out\": " + std::to_string(staticModels.guiSurfacesLeftOut) +
                  ", \"gui_files\": " + std::to_string(guiFiles) + ", \"gui_files_missing\": " + std::to_string(guiFilesMissing) +
                  ", \"gui_materials\": " + std::to_string(policy.extraMaterials.size() - namedMaterials) + ", \"decal_materials\": " + std::to_string(decalMaterials) + ", \"particle_systems\": " + std::to_string(particleMaterials.systems) +
                  ", \"particle_systems_missing\": " + std::to_string(particleMaterials.missing) + ", \"particle_materials\": " + std::to_string(particleMaterials.materials) + ", \"gui_fonts\": " + std::to_string(guiFonts) +
                  ", \"drawn_kept\": { " + drawnKept + " }, \"merged_entities\": " + std::to_string(staticModels.mergedEntities) +
                  ", \"folded_entities\": " + std::to_string(staticModels.foldedEntities) + ", \"fold_kept\": { " + foldKept + " } },\n";

        const auto CountJson = [](const MeshModelStats::Count & count)
        {
            return "{ \"entities\": " + std::to_string(count.entities) + ", \"triangles\": " + std::to_string(count.triangles) +
                   ", \"vertices\": " + std::to_string(count.vertices) + " }";
        };
        std::string classes;
        std::string refused;
        std::string areas;

        for (const auto & [name, count] : meshModels.classes)
        {
            classes += std::string(classes.empty() ? "" : ", ") + JsonString(name) + ": " + CountJson(count);
        }

        for (const auto & [reason, count] : meshModels.kept)
        {
            refused += std::string(refused.empty() ? "" : ", ") + JsonString(reason) + ": " + CountJson(count);
        }

        for (const std::size_t triangles : meshModels.areaTriangles)
        {
            areas += std::string(areas.empty() ? "" : ", ") + std::to_string(triangles);
        }

        report += "  \"mesh_models\": { \"models\": " + std::to_string(meshModels.models) + ", \"model_triangles\": " +
                  std::to_string(meshModels.modelTriangles) + ", \"model_bytes\": " + std::to_string(meshModels.modelBytes) + ", \"missing\": " +
                  std::to_string(meshModels.missing) + ", \"classes\": { " + classes + " }, \"static\": " + CountJson(meshModels.staticMeshes) +
                  ", \"kept\": { " + refused + " }, \"translucent_triangles\": " + std::to_string(meshModels.translucentTriangles) +
                  ", \"parm_triangles\": " + std::to_string(meshModels.parmTriangles) + ", \"undeclared_triangles\": " +
                  std::to_string(meshModels.undeclaredTriangles) + ", \"solid_triangles\": " + std::to_string(meshModels.solidTriangles) +
                  ", \"largest\": " + JsonString(meshModels.largest) + ", \"largest_triangles\": " + std::to_string(meshModels.largestTriangles) +
                  ", \"area_triangles\": [" + areas + "] },\n";
        std::cout << stem << " mesh models: " << meshModels.models << " files (" << meshModels.modelTriangles << " triangles), "
                  << meshModels.staticMeshes.entities << " static func_static entities placing " << meshModels.staticMeshes.triangles
                  << " triangles, " << meshModels.missing << " missing\n";
    }

    report += "  \"area_list\": [";

    for (std::size_t index = 0; index < world.areas.size(); ++index)
    {
        const WorldArea & area = world.areas[index];
        std::size_t triangles = 0;

        for (std::uint32_t surface = area.firstSurface; surface < area.firstSurface + area.surfaceCount; ++surface)
        {
            triangles += world.surfaces[surface].indexCount / 3;
        }

        report += std::string(index == 0 ? "" : ",") + "\n    { \"surfaces\": " + std::to_string(area.surfaceCount) + ", \"batches\": " +
                  std::to_string(area.batchCount - area.layerBatchCount) + ", \"layer_batches\": " + std::to_string(area.layerBatchCount) +
                  ", \"triangles\": " + std::to_string(triangles) + ", \"bounds\": " + Bounds(area.bounds) + " }";
    }

    // The material names in the file's order: test packages declare them until the cook compiles
    // material passes (R2).
    report += "\n  ],\n  \"material_names\": [";

    for (std::size_t index = 0; index < world.materials.size(); ++index)
    {
        report += std::string(index == 0 ? "" : ",") + "\n    " + JsonString(world.materials[index]);
    }

    report += "\n  ]\n}\n";
    std::cout << stem << ".d3wd: " << world.areas.size() << " areas, " << stats.triangles << " triangles in " << stats.batches << " batches, "
              << file.size() << " bytes\n";

    if (!WriteFile(output / (stem + ".report.json"), report.data(), report.size()))
    {
        return false;
    }

    return !textures.enabled ||
           CookWorldTextures(materialCatalog, declared, tables, textures, world, MaterialUvDensity(proc, world.materials, modelTotals), pages, projectedLights,
                             entityMaterials, cookedBumps, output, stem, previews);
}

// Reads 'name' from the job's containers, or below --data when it lists none.
static bool ReadMapInput(const fs::path & data, ResourceCatalog * catalog, const std::string & name, std::vector<std::uint8_t> & bytes,
                         std::string & error)
{
    if (catalog != nullptr)
    {
        return catalog->Read(name, bytes, error);
    }

    std::string text;

    if (!ReadFile(data / name, kMaxProcBytes, text))
    {
        error = "cannot read";
        return false;
    }

    bytes.assign(text.begin(), text.end());
    return true;
}

// The PS2's virtual screen, which the loading picture is letterboxed into whole.
static constexpr int kScreenWidth = 640;
static constexpr int kScreenHeight = 480;

// The map's loading picture (generated/images/guis/assets/loadscreens/<stem>, 900x480 in the retail
// containers) cooked into <output>/<stem>.loadscreen.gstx for the PS2's loading screen
// (src/ps2/ui/loading_screen.h): scaled whole to fit 640x480, one placement per page-wide column so
// that each rectangle the screen draws samples one page. A map without a picture cooks none.
static bool CookLoadScreen(ResourceCatalog & catalog, const std::string & stem, const fs::path & output)
{
    std::string prefix = "generated/images/guis/assets/loadscreens/" + stem + "#";
    NormalizeResourceName(prefix);
    std::string name;

    for (const auto & [key, entry] : catalog.Entries())
    {
        if (key.compare(0, prefix.size(), prefix) == 0)
        {
            name = entry.name;
            break;
        }
    }

    if (name.empty())
    {
        std::cout << stem << ": no loading screen picture\n";
        return true;
    }

    std::vector<std::uint8_t> bytes;
    RgbaImage image;
    std::string error;

    if (!catalog.Read(name, bytes, error) || !DecodeBimage(bytes, 0, image, error))
    {
        return Fail(name + ": " + error);
    }

    const double scale = std::min(static_cast<double>(kScreenWidth) / image.width, static_cast<double>(kScreenHeight) / image.height);
    const int column = static_cast<int>(std::floor(kGstxMaxPageExtent / scale));
    std::vector<PlacementRequest> placements;

    for (int x = 0; x < image.width; x += column)
    {
        const Rect source{ x, 0, std::min(column, image.width - x), image.height };
        placements.push_back({ source, source, scale });
    }

    // One picture, one palette: columns with palettes of their own (or a 4-bit column) would meet in
    // a colour step.
    ConvertPolicy policy;
    policy.t4MaxRmse = -1.0;
    policy.group8 = { 256, std::numeric_limits<double>::max(), std::numeric_limits<double>::max(), 0 };
    ConvertResult result;
    std::vector<std::uint8_t> file;
    GstxSizes sizes;
    GstxTexture check;

    if (!ConvertTexture(image, placements, policy, result, error) || !WriteGstx(result.texture, file, sizes, error) ||
        !ReadGstx(file, check, error))
    {
        return Fail(name + ": " + error);
    }

    const fs::path target = output / (stem + ".loadscreen.gstx");

    if (!WriteFile(target, file.data(), file.size()))
    {
        return false;
    }

    double rmse = 0.0;

    for (const PlacementResult & placement : result.placements)
    {
        rmse = std::max(rmse, placement.quality.rmse);
    }

    char rmseText[16] = {};
    std::snprintf(rmseText, sizeof(rmseText), "%.2f", rmse);
    std::cout << target.string() << ": " << image.width << "x" << image.height << " at " << std::lround(image.width * scale) << "x"
              << std::lround(image.height * scale) << ", " << check.pages.size() << " page(s), " << check.cluts.size() << " CLUT(s), "
              << sizes.fileBytes << " bytes, " << sizes.vramBytes << " bytes of VRAM, RMSE " << rmseText << "\n";
    return true;
}

// The world job's map cooked into <output>/<name>.d3me: its entities (but the lights the PS2 never
// spawns, UnspawnedLights) and the geometry CRC its generated/<map>.bcm was built against; and each <map>.aasN into <output>/<name>.aasN.d3as,
// which must name the same CRC.
static bool CookMapFile(const fs::path & data, const fs::path & jobPath, const fs::path & output)
{
    std::string jobText;
    JsonValue root;
    std::string error;
    std::string map;
    std::vector<std::string> containers;
    WorldPolicy policy;
    WorldTextureJob textures;
    WorldLightingJob lightingJob;

    if (!ReadFile(jobPath, kMaxJobBytes, jobText))
    {
        return false;
    }

    if (!ParseJson(jobText, root, error))
    {
        return Fail(jobPath.string() + ": " + error);
    }

    if (!ParseWorldJob(root, map, containers, policy, textures, lightingJob))
    {
        return false;
    }

    ResourceCatalog catalog;

    if (!containers.empty())
    {
        // The map's containers, and the material containers that hold its script.
        std::vector<fs::path> inputs;

        for (const std::string & container : textures.materialContainers)
        {
            inputs.push_back(data / container);
        }

        for (const std::string & container : containers)
        {
            inputs.push_back(data / container);
        }

        if (!catalog.Open(inputs, error))
        {
            return Fail("map containers: " + error);
        }
    }

    ResourceCatalog * const source = containers.empty() ? nullptr : &catalog;
    std::vector<std::uint8_t> bytes;
    const std::string mapName = map + ".map";

    if (!ReadMapInput(data, source, mapName, bytes, error))
    {
        return Fail(mapName + ": " + error);
    }

    std::vector<MapEntity> entities;

    if (!ParseMapEntities(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), entities, error))
    {
        return Fail(mapName + ": " + error);
    }

    const std::string collisionName = "generated/" + map + ".bcm";
    std::uint32_t crc = 0;

    if (!ReadMapInput(data, source, collisionName, bytes, error) || !CollisionGeometryCrc(bytes, crc, error))
    {
        return Fail(collisionName + ": " + error);
    }

    // Every AAS type the map ships (<map>.aas48, .aas96, ...), each loaded against the same CRC.
    std::vector<std::string> aasNames;

    if (source != nullptr)
    {
        std::string prefix = map + ".aas";
        NormalizeResourceName(prefix);

        for (const auto & [name, entry] : source->Entries())
        {
            if (name.compare(0, prefix.size(), prefix) == 0)
            {
                aasNames.push_back(entry.name);
            }
        }
    }
    else
    {
        const fs::path directory = (data / map).parent_path();
        const std::string stem = fs::path(map).filename().string() + ".aas";
        std::error_code status;

        for (const fs::directory_entry & entry : fs::directory_iterator(directory, status))
        {
            const std::string fileName = entry.path().filename().string();

            if (entry.is_regular_file() && fileName.compare(0, stem.size(), stem) == 0)
            {
                aasNames.push_back((fs::path(map).parent_path() / fileName).generic_string());
            }
        }
    }

    std::sort(aasNames.begin(), aasNames.end());
    std::vector<std::pair<std::string, std::vector<std::uint8_t> > > aasFiles;

    for (const std::string & aasName : aasNames)
    {
        std::vector<std::uint8_t> aasCooked;
        std::uint32_t aasCrc = 0;

        if (!ReadMapInput(data, source, aasName, bytes, error) ||
            !CookAas(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), aasCooked, aasCrc, error))
        {
            return Fail(aasName + ": " + error);
        }

        if (aasCrc != crc)
        {
            return Fail(aasName + " names another geometry CRC than " + collisionName);
        }

        aasFiles.emplace_back(fs::path(aasName).filename().string() + ".d3as", std::move(aasCooked));
    }

    // The lights the PS2 never spawns stay out (assets/sections.h, UnspawnedLights).
    std::string script;

    if (!lightingJob.script.empty())
    {
        if (!ReadMapInput(data, source, lightingJob.script, bytes, error))
        {
            return Fail(lightingJob.script + ": " + error);
        }

        script.assign(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    }

    const std::vector<bool> unspawned = UnspawnedLights(entities, script);
    std::vector<MapEntity> spawned;

    for (std::size_t index = 0; index < entities.size(); ++index)
    {
        if (!unspawned[index])
        {
            spawned.push_back(entities[index]);
        }
    }

    const std::size_t lightsLeftOut = entities.size() - spawned.size();
    entities = std::move(spawned);
    std::vector<std::uint8_t> cooked;

    if (!WriteCookedMap(entities, crc, cooked, error))
    {
        return Fail(mapName + ": " + error);
    }

    std::error_code status;
    fs::create_directories(output, status);

    if (status)
    {
        return Fail("cannot create " + output.string());
    }

    const fs::path target = output / (fs::path(map).filename().string() + ".d3me");

    if (!WriteFile(target, cooked.data(), cooked.size()))
    {
        return false;
    }

    std::size_t pairs = 0;

    for (const MapEntity & entity : entities)
    {
        pairs += entity.written.size();
    }

    char crcText[16] = {};
    std::snprintf(crcText, sizeof(crcText), "0x%08x", crc);
    std::cout << target.string() << ": " << entities.size() << " entities (" << lightsLeftOut << " lights nothing names left out), " << pairs
              << " pairs, " << cooked.size()
              << " bytes, geometry CRC " << crcText << (aasFiles.empty() ? " (no AAS)" : " (collision and AAS agree)") << "\n";

    for (const auto & [aasFile, aasCooked] : aasFiles)
    {
        const fs::path aasTarget = output / aasFile;

        if (!WriteFile(aasTarget, aasCooked.data(), aasCooked.size()))
        {
            return false;
        }

        // The header's counts: areas, reachabilities, planes and nodes (src/ps2/game/aas_format.h).
        const std::uint8_t * const header = aasCooked.data();
        std::cout << aasTarget.string() << ": " << ReadLe32(header + 40) << " areas, " << ReadLe32(header + 60) << " reachabilities, "
                  << ReadLe32(header + 16) << " planes, " << ReadLe32(header + 44) << " nodes, " << aasCooked.size() << " bytes\n";
    }

    return source == nullptr || CookLoadScreen(*source, fs::path(map).filename().string(), output);
}

// A list of numbers as JSON.
template <typename T>
static std::string JsonNumbers(const std::vector<T> & values)
{
    std::string text = "[";

    for (std::size_t index = 0; index < values.size(); ++index)
    {
        text += (index == 0 ? "" : ", ") + std::to_string(values[index]);
    }

    return text + "]";
}

// The world job's sections planned (assets/sections.h) into <output>/<name>.sections.json, with a
// summary on stdout: each section's areas, fringe, entities, start and size, the detached areas, and
// every reference and script function that crosses a cut. Each section's entities are cooked into
// <output>/<name>.sectionN.d3me with the whole map's geometry CRC. --world names the map's cooked
// D3WD: each area's packet bytes, and each section's render world cut from it into
// <output>/<name>.sectionN.d3wd (assets/sections.h, SectionWorld), with its collision cut from the
// map's .bcm into <output>/<name>.sectionN.bcm (SectionCollision) and its AAS from each of the map's
// into <output>/<name>.sectionN.aas48.d3as (SectionAas).
static bool PlanMapSections(const fs::path & data, const fs::path & jobPath, const fs::path & output, const fs::path & worldPath)
{
    std::string jobText;
    JsonValue root;
    std::string error;
    std::string map;
    std::vector<std::string> containers;
    WorldPolicy policy;
    WorldTextureJob textures;
    WorldLightingJob lightingJob;
    std::vector<std::string> doors;

    if (!ReadFile(jobPath, kMaxJobBytes, jobText))
    {
        return false;
    }

    if (!ParseJson(jobText, root, error))
    {
        return Fail(jobPath.string() + ": " + error);
    }

    if (!ParseWorldJob(root, map, containers, policy, textures, lightingJob, &doors))
    {
        return false;
    }

    if (doors.empty() || containers.empty())
    {
        return Fail(jobPath.string() + ": planning sections needs the job's sections and the map's containers");
    }

    // The map's containers, and the material containers that hold the mesh models' binary files.
    ResourceCatalog catalog;
    std::vector<fs::path> inputs;

    for (const std::string & container : textures.materialContainers)
    {
        inputs.push_back(data / container);
    }

    for (const std::string & container : containers)
    {
        inputs.push_back(data / container);
    }

    if (!catalog.Open(inputs, error))
    {
        return Fail("containers: " + error);
    }

    std::vector<std::uint8_t> bytes;
    ProcFile proc;
    const std::string procName = "generated/" + map + ".bproc";

    if (!catalog.Read(procName, bytes, error) || !ParseBinaryProc(bytes, proc, error))
    {
        return Fail(procName + ": " + error);
    }

    std::vector<MapEntity> entities;

    if (!catalog.Read(map + ".map", bytes, error) ||
        !ParseMapEntities(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), entities, error))
    {
        return Fail(map + ".map: " + error);
    }

    std::string script;

    if (!lightingJob.script.empty())
    {
        if (!catalog.Read(lightingJob.script, bytes, error))
        {
            return Fail(lightingJob.script + ": " + error);
        }

        script.assign(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    }

    // The entityDefs, for which classes have a model: a model-less entity named across a cut is
    // carried, not crossed.
    EntityDefs defs;

    if (!ScanCatalogEntityDefs(catalog, defs))
    {
        return false;
    }

    const ClassModelTest classHasModel = [&defs](const std::string & className)
    {
        // An unknown class counts as one with a model: nothing is carried on a guess.
        if (defs.find(Lowercase(className)) == defs.end())
        {
            return true;
        }

        const std::string * const model = FindEntityDefKey(defs, className, "model");
        return model != nullptr && !model->empty();
    };

    // The geometry CRC every section's entities carry: the whole map's collision for now.
    const std::string collisionName = "generated/" + map + ".bcm";
    std::uint32_t crc = 0;

    if (!catalog.Read(collisionName, bytes, error) || !CollisionGeometryCrc(bytes, crc, error))
    {
        return Fail(collisionName + ": " + error);
    }

    // The map's collision, which each section's is cut from; it must write back as read.
    CollisionFile collision;

    if (!ParseCollisionFile(bytes, collision, error))
    {
        return Fail(collisionName + ": " + error);
    }

    if (WriteCollisionFile(collision) != bytes)
    {
        return Fail(collisionName + ": does not write back byte for byte");
    }

    const std::size_t collisionFileBytes = bytes.size();

    // The map's AAS files (<map>.aas48, ...), cooked as the map command cooks them; each must read
    // back and write again byte for byte.
    std::vector<std::pair<std::string, AasFile> > aasFiles;
    std::string aasPrefix = map + ".aas";
    NormalizeResourceName(aasPrefix);

    for (const auto & [name, entry] : catalog.Entries())
    {
        if (name.compare(0, aasPrefix.size(), aasPrefix) != 0)
        {
            continue;
        }

        std::vector<std::uint8_t> cooked;
        std::vector<std::uint8_t> again;
        std::uint32_t aasCrc = 0;
        AasFile aas;

        if (!catalog.Read(name, bytes, error) ||
            !CookAas(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), cooked, aasCrc, error) ||
            !ReadD3as(cooked, aas, error) || !WriteD3as(aas, again, error))
        {
            return Fail(entry.name + ": " + error);
        }

        if (again != cooked || aasCrc != crc)
        {
            return Fail(entry.name + ": does not write back byte for byte, or names another geometry CRC");
        }

        // "maps/game/mars_city1.aas48" gives the "aas48" of mars_city1.sectionN.aas48.d3as.
        aasFiles.emplace_back(fs::path(entry.name).extension().string().substr(1), std::move(aas));
    }

    // Each mesh model's bounds, read once from its binary render model.
    std::map<std::string, std::pair<std::array<float, 3>, std::array<float, 3> > > modelBounds;
    const ModelBoundsReader readBounds = [&catalog, &modelBounds](const std::string & model, std::array<float, 3> & min, std::array<float, 3> & max,
                                                                   std::string & readError)
    {
        readError.clear();
        const std::string name = GeneratedModelName(model);
        const auto cached = modelBounds.find(name);

        if (cached != modelBounds.end())
        {
            min = cached->second.first;
            max = cached->second.second;
            return true;
        }

        std::vector<std::uint8_t> file;
        ProcModel parsed;

        if (catalog.Find(name) == nullptr)
        {
            return false;
        }

        if (!catalog.Read(name, file, readError) || !ParseBinaryModel(file, parsed, readError))
        {
            return false;
        }

        bool any = false;

        for (const ProcSurface & surface : parsed.surfaces)
        {
            for (const ProcVertex & vertex : surface.vertices)
            {
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    min[axis] = any ? std::min(min[axis], vertex.position[axis]) : vertex.position[axis];
                    max[axis] = any ? std::max(max[axis], vertex.position[axis]) : vertex.position[axis];
                }

                any = true;
            }
        }

        if (any)
        {
            modelBounds.emplace(name, std::make_pair(min, max));
        }

        return any;
    };

    SectionPlan plan;

    if (!PlanSections(proc, entities, script, doors, readBounds, classHasModel, plan, error))
    {
        return Fail(map + " sections: " + error);
    }

    // The map's cooked world when given: packet bytes per area, and the section worlds cut from it.
    std::vector<std::size_t> areaPackets;
    World world;
    std::uint32_t worldResident = 0;

    if (!worldPath.empty())
    {
        std::string worldText;

        if (!ReadFile(worldPath, kMaxProcBytes, worldText))
        {
            return false;
        }

        const std::vector<std::uint8_t> worldBytes(worldText.begin(), worldText.end());

        if (!ReadD3wd(worldBytes, world, error))
        {
            return Fail(worldPath.string() + ": " + error);
        }

        if (world.areas.size() != static_cast<std::size_t>(proc.areaCount))
        {
            return Fail(worldPath.string() + " is another map's world");
        }

        worldResident = ReadLe32(worldBytes.data() + kD3wdHeaderBytes + kD3wdDirectoryRecordBytes * static_cast<std::size_t>(D3wdSection::Packets));

        for (const WorldArea & area : world.areas)
        {
            std::size_t packetBytes = 0;

            for (std::uint32_t batch = area.firstBatch; batch < area.firstBatch + area.batchCount; ++batch)
            {
                packetBytes += static_cast<std::size_t>(world.batches[batch].packetQwords) * 16U;
            }

            areaPackets.push_back(packetBytes);
        }
    }

    const auto AreaTriangles = [&proc](int area)
    {
        std::size_t triangles = 0;

        if (const ProcModel * model = FindAreaModel(proc, area))
        {
            for (const ProcSurface & surface : model->surfaces)
            {
                triangles += surface.indices.size() / 3;
            }
        }

        return triangles;
    };
    const auto NameOf = [&entities](std::size_t index)
    {
        return JsonString(entities[index].String("name"));
    };
    const auto ClassOf = [&entities](std::size_t index)
    {
        return entities[index].String("classname");
    };
    const std::string stem = fs::path(map).filename().string();
    std::error_code status;
    fs::create_directories(output, status);

    if (status)
    {
        return Fail("cannot create " + output.string());
    }

    // An earlier plan's section files go first: staging copies every one it finds (and older cooks
    // wrote each section's collision preload, a .preload nothing reads now).
    const std::string sectionPrefix = stem + ".section";

    for (const fs::directory_entry & entry : fs::directory_iterator(output, status))
    {
        const std::string fileName = entry.path().filename().string();

        if (entry.is_regular_file() && fileName.rfind(sectionPrefix, 0) == 0 &&
            (entry.path().extension() == ".d3me" || entry.path().extension() == ".d3wd" || entry.path().extension() == ".preload" ||
             entry.path().extension() == ".bcm" || entry.path().extension() == ".d3as"))
        {
            fs::remove(entry.path(), status);
        }
    }

    std::string report = "{\n  \"map\": " + JsonString(map) + ",\n  \"cuts\": [";

    for (std::size_t index = 0; index < plan.cuts.size(); ++index)
    {
        const SectionCut & cut = plan.cuts[index];
        std::string members;

        for (const std::size_t entity : cut.entities)
        {
            members += std::string(members.empty() ? "" : ", ") + NameOf(entity);
        }

        report += std::string(index == 0 ? "" : ",") + "\n    { \"door\": " + JsonString(cut.door) + ", \"portal\": " + std::to_string(cut.portal) +
                  ", \"areas\": [" + std::to_string(cut.areas[0]) + ", " + std::to_string(cut.areas[1]) + "], \"sections\": [" +
                  std::to_string(cut.sections[0]) + ", " + std::to_string(cut.sections[1]) + "], \"entities\": [" + members + "] }";
    }

    report += "\n  ],\n  \"sections\": [";
    std::cout << stem << ": " << plan.sections.size() << " sections\n";

    for (std::size_t section = 0; section < plan.sections.size(); ++section)
    {
        const SectionInfo & info = plan.sections[section];
        std::size_t own = 0;
        std::size_t shared = 0;
        std::size_t triangles = 0;
        std::size_t fringeTriangles = 0;
        std::size_t packets = 0;
        std::map<std::string, std::size_t> classes;
        std::vector<std::string> marks;

        for (std::size_t entity = 1; entity < entities.size(); ++entity)
        {
            const std::vector<std::size_t> & sections = plan.entities[entity].sections;

            if (std::binary_search(sections.begin(), sections.end(), section))
            {
                ++(sections.size() == 1 ? own : shared);
                ++classes[ClassOf(entity)];
                const std::string type = Lowercase(ClassOf(entity));

                if (type == "info_player_start" || type == "target_endlevel")
                {
                    marks.push_back(type + " " + entities[entity].String("name"));
                }
            }
        }

        for (const int area : info.areas)
        {
            triangles += AreaTriangles(area);
            packets += areaPackets.empty() ? 0U : areaPackets[static_cast<std::size_t>(area)];
        }

        for (const int area : info.fringe)
        {
            fringeTriangles += AreaTriangles(area);
        }

        std::vector<std::pair<std::size_t, std::string> > ranked;

        for (const auto & [name, count] : classes)
        {
            ranked.emplace_back(count, name);
        }

        std::sort(ranked.begin(), ranked.end(), [](const auto & a, const auto & b)
                  {
                      return a.first != b.first ? a.first > b.first : a.second < b.second;
                  });
        std::string classText;

        for (const auto & [count, name] : ranked)
        {
            classText += std::string(classText.empty() ? "" : ", ") + JsonString(name) + ": " + std::to_string(count);
        }

        // The section's entities, cooked.
        const std::vector<MapEntity> spawned = SectionEntities(entities, plan, section);
        std::vector<std::uint8_t> cooked;
        const std::string cookedName = sectionPrefix + std::to_string(section) + ".d3me";

        if (!WriteCookedMap(spawned, crc, cooked, error))
        {
            return Fail(cookedName + ": " + error);
        }

        if (!WriteFile(output / cookedName, cooked.data(), cooked.size()))
        {
            return false;
        }

        // The section's render world: the whole map's areas, batches and packets, its own mirror.
        std::string worldText;

        if (!worldPath.empty())
        {
            World cut;
            std::vector<std::uint8_t> worldFile;
            const std::string worldName = sectionPrefix + std::to_string(section) + ".d3wd";

            if (!SectionWorld(world, entities, plan, section, cut, error) || !WriteD3wd(cut, worldFile, error))
            {
                return Fail(worldName + ": " + error);
            }

            if (!WriteFile(output / worldName, worldFile.data(), worldFile.size()))
            {
                return false;
            }

            const std::uint32_t resident =
                ReadLe32(worldFile.data() + kD3wdHeaderBytes + kD3wdDirectoryRecordBytes * static_cast<std::size_t>(D3wdSection::Packets));

            worldText = ", \"d3wd\": { \"surfaces\": " + std::to_string(cut.surfaces.size()) + ", \"mirror_vertices\": " +
                        std::to_string(cut.mirrorPositions.size()) + ", \"mirror_indices\": " + std::to_string(cut.mirrorIndices.size()) +
                        ", \"entity_records\": " + std::to_string(cut.entities.size()) + ", \"resident_bytes\": " + std::to_string(resident) +
                        ", \"bytes\": " + std::to_string(worldFile.size()) + " }";
            std::cout << "    " << worldName << ": " << cut.surfaces.size() << " of " << world.surfaces.size() << " surfaces, "
                      << cut.mirrorPositions.size() << " of " << world.mirrorPositions.size() << " mirror vertices, " << cut.entities.size() << " of "
                      << world.entities.size() << " entity records; " << resident << " resident bytes of the whole map's " << worldResident << "\n";

            // Its collision: the world model in the areas it plays in, its entities' inline models.
            std::vector<bool> areas;
            CollisionFile sectionCollision;
            const std::string collisionFileName = sectionPrefix + std::to_string(section) + ".bcm";

            if (!SectionAreas(world, entities, plan, section, areas, error) ||
                !SectionCollision(collision, proc, entities, plan, section, areas, sectionCollision, error))
            {
                return Fail(collisionFileName + ": " + error);
            }

            const std::vector<std::uint8_t> sectionCollisionBytes = WriteCollisionFile(sectionCollision);
            CollisionFile reread;

            if (!ParseCollisionFile(sectionCollisionBytes, reread, error))
            {
                return Fail(collisionFileName + " does not read back: " + error);
            }

            if (!WriteFile(output / collisionFileName, sectionCollisionBytes.data(), sectionCollisionBytes.size()))
            {
                return false;
            }

            const CollisionModel & cutWorld = sectionCollision.models[0];
            const CollisionModel & wholeWorld = collision.models[0];
            worldText += ", \"collision\": { \"polygons\": " + std::to_string(cutWorld.polygons.size()) + ", \"brushes\": " +
                         std::to_string(cutWorld.brushes.size()) + ", \"nodes\": " + std::to_string(cutWorld.nodes.size()) + ", \"inline_models\": " +
                         std::to_string(sectionCollision.models.size() - 1) + ", \"bytes\": " + std::to_string(sectionCollisionBytes.size()) + " }";
            std::cout << "    " << collisionFileName << ": world " << cutWorld.polygons.size() << " of " << wholeWorld.polygons.size() << " polygons, "
                      << cutWorld.brushes.size() << " of " << wholeWorld.brushes.size() << " brushes, " << cutWorld.nodes.size() << " of "
                      << wholeWorld.nodes.size() << " nodes; " << sectionCollision.models.size() - 1 << " of " << collision.models.size() - 1
                      << " inline models; " << sectionCollisionBytes.size() << " of " << collisionFileBytes << " bytes\n";

            // Its AAS: the areas it plays in, keeping the routing's structure.
            for (const auto & [extension, aas] : aasFiles)
            {
                AasFile cutAas;
                std::size_t keptAreas = 0;
                std::vector<std::uint8_t> aasBytes;
                const std::string aasName = sectionPrefix + std::to_string(section) + "." + extension + ".d3as";

                if (!SectionAas(aas, proc, areas, cutAas, keptAreas, error) || !WriteD3as(cutAas, aasBytes, error))
                {
                    return Fail(aasName + ": " + error);
                }

                if (!WriteFile(output / aasName, aasBytes.data(), aasBytes.size()))
                {
                    return false;
                }

                worldText += ", \"" + extension + "\": { \"areas\": " + std::to_string(keptAreas) + ", \"reachabilities\": " +
                             std::to_string(cutAas.reaches.size()) + ", \"faces\": " + std::to_string(cutAas.faces.size()) + ", \"bytes\": " +
                             std::to_string(aasBytes.size()) + " }";
                std::cout << "    " << aasName << ": " << keptAreas << " of " << aas.areas.size() << " areas, " << cutAas.reaches.size() << " of "
                          << aas.reaches.size() << " reachabilities, " << cutAas.faces.size() << " of " << aas.faces.size() << " faces; "
                          << aasBytes.size() << " bytes\n";
            }
        }

        const std::string startText = info.entry == SectionInfo::kNoEntry
                                          ? std::string()
                                          : ", \"entry\": " + std::to_string(info.entry) + ", \"start\": [" + Real(info.start[0]) + ", " +
                                                Real(info.start[1]) + ", " + Real(info.start[2]) + "], \"yaw\": " + Real(info.yaw);
        report += std::string(section == 0 ? "" : ",") + "\n    { \"areas\": " + JsonNumbers(info.areas) + ", \"fringe\": " +
                  JsonNumbers(info.fringe) + ", \"cuts\": " + JsonNumbers(info.cuts) + startText + ", \"d3me\": { \"entities\": " +
                  std::to_string(spawned.size()) + ", \"bytes\": " + std::to_string(cooked.size()) + " }" + worldText + ", \"entities\": " + std::to_string(own) +
                  ", \"shared_entities\": " + std::to_string(shared) + ", \"triangles\": " + std::to_string(triangles) + ", \"fringe_triangles\": " +
                  std::to_string(fringeTriangles) + (areaPackets.empty() ? std::string() : ", \"packet_bytes\": " + std::to_string(packets)) +
                  ", \"classes\": { " + classText + " } }";
        std::cout << "  section " << section << ": " << info.areas.size() << " areas, fringe " << JsonNumbers(info.fringe) << ", " << own
                  << " entities and " << shared << " shared, " << triangles << " area triangles";

        if (!areaPackets.empty())
        {
            std::cout << ", " << packets << " packet bytes";
        }

        for (const std::string & mark : marks)
        {
            std::cout << "; " << mark;
        }

        if (info.entry != SectionInfo::kNoEntry)
        {
            std::cout << "; entered through " << plan.cuts[info.entry].door << " at (" << Real(info.start[0]) << " " << Real(info.start[1])
                      << " " << Real(info.start[2]) << ") facing " << Real(info.yaw);
        }

        std::cout << "\n    " << cookedName << ": " << spawned.size() << " entities, " << cooked.size() << " bytes\n";
    }

    for (const SectionCut & cut : plan.cuts)
    {
        std::cout << "  cut " << cut.door << ": portal " << cut.portal << " between areas " << cut.areas[0] << " and " << cut.areas[1]
                  << ", sections " << cut.sections[0] << " and " << cut.sections[1] << ", " << cut.entities.size() << " door entities\n";
    }

    // Areas no portal path joins to a section, with what stands in them.
    report += "\n  ],\n  \"detached_areas\": [";
    std::size_t detached = 0;

    for (std::size_t area = 0; area < plan.areaSections.size(); ++area)
    {
        bool inSection = false;

        for (const SectionInfo & info : plan.sections)
        {
            inSection = inSection || std::binary_search(info.areas.begin(), info.areas.end(), static_cast<int>(area));
        }

        if (inSection)
        {
            continue;
        }

        std::string standing;

        for (std::size_t entity = 1; entity < entities.size(); ++entity)
        {
            const std::vector<int> & areas = plan.entities[entity].areas;

            if (std::find(areas.begin(), areas.end(), static_cast<int>(area)) != areas.end())
            {
                standing += std::string(standing.empty() ? "" : ", ") + NameOf(entity);
            }
        }

        report += std::string(detached == 0 ? "" : ",") + "\n    { \"area\": " + std::to_string(area) + ", \"sections\": " +
                  JsonNumbers(plan.areaSections[area]) + ", \"triangles\": " + std::to_string(AreaTriangles(static_cast<int>(area))) +
                  ", \"entities\": [" + standing + "] }";
        std::cout << "  detached area " << area << ": sections " << JsonNumbers(plan.areaSections[area]) << ", "
                  << AreaTriangles(static_cast<int>(area)) << " triangles, entities [" << standing << "]\n";
        ++detached;
    }

    std::map<std::string, std::size_t> placements;
    std::size_t carried = 0;
    report += "\n  ],\n  \"entities\": [";

    for (std::size_t entity = 0; entity < entities.size(); ++entity)
    {
        const EntitySections & placed = plan.entities[entity];
        ++placements[SectionPlacementName(placed.placement)];
        carried += placed.carried.empty() ? 0U : 1U;
        report += std::string(entity == 0 ? "" : ",") + "\n    { \"name\": " + NameOf(entity) + ", \"class\": " + JsonString(ClassOf(entity)) +
                  ", \"placement\": \"" + SectionPlacementName(placed.placement) + "\", \"areas\": " + JsonNumbers(placed.areas) +
                  ", \"sections\": " + JsonNumbers(placed.sections) +
                  (placed.carried.empty() ? std::string() : ", \"carried\": " + JsonNumbers(placed.carried)) + " }";
    }

    std::string placementText;

    for (const auto & [name, count] : placements)
    {
        placementText += std::string(placementText.empty() ? "" : ", ") + name + " " + std::to_string(count);
    }

    std::cout << "  entities placed by " << placementText << "; " << carried << " carried into the sections of entities naming them\n";

    std::map<std::string, std::size_t> crossingKinds;
    report += "\n  ],\n  \"crossings\": [";

    for (std::size_t index = 0; index < plan.crossings.size(); ++index)
    {
        const SectionReference & reference = plan.crossings[index];
        ++crossingKinds[SectionReferenceKindName(reference.kind)];
        report += std::string(index == 0 ? "" : ",") + "\n    { \"from\": " + NameOf(reference.from) + ", \"from_class\": " +
                  JsonString(ClassOf(reference.from)) + ", \"key\": " + JsonString(reference.key) + ", \"kind\": \"" +
                  SectionReferenceKindName(reference.kind) + "\", \"to\": " + NameOf(reference.to) + ", \"to_class\": " +
                  JsonString(ClassOf(reference.to)) + ", \"from_sections\": " + JsonNumbers(plan.entities[reference.from].sections) +
                  ", \"to_sections\": " + JsonNumbers(plan.entities[reference.to].sections) + ", \"missing\": " + JsonNumbers(reference.missing) +
                  " }";
    }

    std::string kindText;

    for (const auto & [name, count] : crossingKinds)
    {
        kindText += std::string(kindText.empty() ? "" : ", ") + name + " " + std::to_string(count);
    }

    std::cout << "  references crossing a cut: " << plan.crossings.size() << (kindText.empty() ? std::string() : " (" + kindText + ")") << "\n";

    std::size_t spanning = 0;
    report += "\n  ],\n  \"functions\": [";

    for (std::size_t index = 0; index < plan.functions.size(); ++index)
    {
        const SectionScriptFunction & function = plan.functions[index];
        std::string named;
        std::string callers;

        for (const std::size_t entity : function.named)
        {
            named += std::string(named.empty() ? "" : ", ") + NameOf(entity);
        }

        for (const std::size_t entity : function.callers)
        {
            callers += std::string(callers.empty() ? "" : ", ") + NameOf(entity);
        }

        spanning += function.sections.size() > 1 ? 1U : 0U;
        report += std::string(index == 0 ? "" : ",") + "\n    { \"name\": " + JsonString(function.name) + ", \"sections\": " +
                  JsonNumbers(function.sections) + ", \"named\": [" + named + "], \"callers\": [" + callers + "] }";
    }

    report += "\n  ]";
    std::cout << "  script functions naming entities: " << plan.functions.size() << ", " << spanning << " of them in more than one section\n";
    report += "\n}\n";
    return WriteFile(output / (stem + ".sections.json"), report.data(), report.size());
}

// R4's skinned meshes (docs/plans/ENTITY_RENDERING.md, E2): every md5 mesh a model scene names
// (config/models_scene.json: its containers, searched in order, and its entities' meshes), cooked into
// <output>/<mesh path>.d3sk, with skins.report.json.
static bool CookSkins(const fs::path & data, const fs::path & jobPath, const fs::path & output)
{
    std::string text;
    JsonValue root;
    std::string error;

    if (!ReadFile(jobPath, kMaxJobBytes, text) || !ParseJson(text, root, error))
    {
        return Fail(jobPath.string() + ": " + error);
    }

    const JsonValue * containers = root.Find("containers");
    const JsonValue * entities = root.Find("entities");

    if (containers == nullptr || containers->type != JsonValue::Type::Array || entities == nullptr || entities->type != JsonValue::Type::Array)
    {
        return Fail("a model scene needs containers and entities");
    }

    std::vector<ResourceContainer> opened(containers->items.size());

    for (std::size_t index = 0; index < containers->items.size(); ++index)
    {
        if (containers->items[index].type != JsonValue::Type::String || !opened[index].Open(data / containers->items[index].text, index, error))
        {
            return Fail("container " + std::to_string(index) + ": " + error);
        }
    }

    std::vector<std::string> meshes;

    for (const JsonValue & entity : entities->items)
    {
        const JsonValue * mesh = entity.Find("mesh");

        if (mesh == nullptr || mesh->type != JsonValue::Type::String || !RelativeDataPath(mesh))
        {
            return Fail("every entity needs a relative mesh path");
        }

        if (std::find(meshes.begin(), meshes.end(), mesh->text) == meshes.end())
        {
            meshes.push_back(mesh->text);
        }
    }

    std::string report = "{\n  \"version\": 1,\n  \"meshes\": [";
    std::size_t totalVertices = 0;
    std::size_t totalBatched = 0;
    std::size_t totalBytes = 0;

    for (std::size_t index = 0; index < meshes.size(); ++index)
    {
        const std::string name = Lowercase("generated/rendermodels/" + fs::path(meshes[index]).replace_extension(".bmd5mesh").generic_string());
        std::vector<std::uint8_t> bytes;
        bool found = false;

        for (ResourceContainer & container : opened)
        {
            for (const ResourceEntry & entry : container.Entries())
            {
                if (entry.name == name)
                {
                    found = container.Read(entry, bytes, error);
                }
            }

            if (found)
            {
                break;
            }
        }

        Md5Model model;
        std::vector<std::uint8_t> file;
        SkinStats stats;

        if (!found || !ParseMd5Mesh(bytes, model, error) || !CookSkin(model, file, stats, error))
        {
            return Fail(name + ": " + (found ? error : std::string("in no container")));
        }

        const fs::path target = output / fs::path(meshes[index]).replace_extension(".d3sk");
        std::error_code status;
        fs::create_directories(target.parent_path(), status);

        if (status || !WriteFile(target, file.data(), file.size()))
        {
            return Fail("cannot write " + target.string());
        }

        const double duplication = static_cast<double>(stats.batchedVertices) / static_cast<double>(std::max<std::size_t>(stats.vertices, 1));
        std::cout << "  " << meshes[index] << ": " << stats.surfaces << " surfaces, " << stats.batches << " batches, " << stats.vertices
                  << " vertices (" << Number(duplication) << "x batched), " << stats.triangles << " triangles, " << stats.fileBytes
                  << " bytes (" << Number(static_cast<double>(stats.packetBytes) / static_cast<double>(std::max<std::size_t>(stats.batchedVertices, 1)))
                  << " packet bytes a batched vertex); errors: position " << Real(stats.positionError) << ", UV " << Real(stats.uvError)
                  << ", weight " << Real(stats.weightError) << " of 255\n";
        report += std::string(index == 0 ? "" : ",") + "\n    { \"mesh\": " + JsonString(meshes[index]) + ", \"surfaces\": " +
                  std::to_string(stats.surfaces) + ", \"batches\": " + std::to_string(stats.batches) + ", \"vertices\": " +
                  std::to_string(stats.vertices) + ", \"batched_vertices\": " + std::to_string(stats.batchedVertices) + ", \"triangles\": " +
                  std::to_string(stats.triangles) + ", \"palette_joints\": " + std::to_string(stats.paletteJoints) + ", \"packet_bytes\": " +
                  std::to_string(stats.packetBytes) + ", \"file_bytes\": " + std::to_string(stats.fileBytes) + ", \"position_error\": " +
                  Real(stats.positionError) + ", \"uv_error\": " + Real(stats.uvError) + ", \"weight_error\": " + Real(stats.weightError) + " }";
        totalVertices += stats.vertices;
        totalBatched += stats.batchedVertices;
        totalBytes += stats.fileBytes;
    }

    report += "\n  ],\n  \"vertices\": " + std::to_string(totalVertices) + ",\n  \"batched_vertices\": " + std::to_string(totalBatched) +
              ",\n  \"file_bytes\": " + std::to_string(totalBytes) + "\n}\n";
    std::cout << "skins: " << meshes.size() << " meshes, " << totalVertices << " vertices, " << totalBytes << " bytes\n";
    return WriteFile(output / "skins.report.json", report.data(), report.size());
}

// R4's quantized animations (docs/plans/ENTITY_RENDERING.md, E4): every md5 animation a model scene
// names (its entities' poses and its playback sequences), cooked into <output>/generated/anim/<anim
// path>.d3an beside where id's generated .bMD5anim lives, with anims.report.json.
static bool CookAnims(const fs::path & data, const fs::path & jobPath, const fs::path & output)
{
    std::string text;
    JsonValue root;
    std::string error;

    if (!ReadFile(jobPath, kMaxJobBytes, text) || !ParseJson(text, root, error))
    {
        return Fail(jobPath.string() + ": " + error);
    }

    const JsonValue * containers = root.Find("containers");
    const JsonValue * entities = root.Find("entities");

    if (containers == nullptr || containers->type != JsonValue::Type::Array || entities == nullptr || entities->type != JsonValue::Type::Array)
    {
        return Fail("a model scene needs containers and entities");
    }

    std::vector<ResourceContainer> opened(containers->items.size());

    for (std::size_t index = 0; index < containers->items.size(); ++index)
    {
        if (containers->items[index].type != JsonValue::Type::String || !opened[index].Open(data / containers->items[index].text, index, error))
        {
            return Fail("container " + std::to_string(index) + ": " + error);
        }
    }

    // The poses' anims, then the playback sequences'.
    std::vector<std::string> anims;
    const auto add = [&anims](const JsonValue * anim)
    {
        if (anim == nullptr || anim->type != JsonValue::Type::String || !RelativeDataPath(anim))
        {
            return false;
        }

        if (std::find(anims.begin(), anims.end(), anim->text) == anims.end())
        {
            anims.push_back(anim->text);
        }

        return true;
    };

    for (const JsonValue & entity : entities->items)
    {
        const JsonValue * pose = entity.Find("pose");

        if (pose != nullptr && !add(pose->Find("anim")))
        {
            return Fail("a pose needs a relative anim path");
        }
    }

    if (const JsonValue * playback = root.Find("playback"); playback != nullptr && playback->type == JsonValue::Type::Array)
    {
        for (const JsonValue & sequence : playback->items)
        {
            const JsonValue * played = sequence.Find("anims");

            if (played == nullptr || played->type != JsonValue::Type::Object)
            {
                return Fail("a playback sequence needs its anims");
            }

            for (const JsonValue & member : played->items)
            {
                if (!add(&member))
                {
                    return Fail("a playback anim needs a relative path");
                }
            }
        }
    }

    std::string report = "{\n  \"version\": 1,\n  \"anims\": [";
    std::size_t totalBytes = 0;
    std::size_t totalFloatBytes = 0;

    for (std::size_t index = 0; index < anims.size(); ++index)
    {
        const std::string generated = "generated/anim/" + fs::path(anims[index]).replace_extension("").generic_string();
        const std::string name = Lowercase(generated + ".bmd5anim");
        std::vector<std::uint8_t> bytes;
        bool found = false;

        for (ResourceContainer & container : opened)
        {
            for (const ResourceEntry & entry : container.Entries())
            {
                if (!found && entry.name == name)
                {
                    found = container.Read(entry, bytes, error);
                }
            }

            if (found)
            {
                break;
            }
        }

        Md5Anim anim;
        std::vector<std::uint8_t> file;
        AnimCookStats stats;

        if (!found || !ParseMd5Anim(bytes, anim, error) || !CookAnim(anim, file, stats, error))
        {
            return Fail(name + ": " + (found ? error : std::string("in no container")));
        }

        const fs::path target = output / (generated + ".d3an");
        std::error_code status;
        fs::create_directories(target.parent_path(), status);

        if (status || !WriteFile(target, file.data(), file.size()))
        {
            return Fail("cannot write " + target.string());
        }

        std::cout << "  " << anims[index] << ": " << anim.frames << " frames, " << anim.joints.size() << " joints, " << stats.fileBytes << " bytes ("
                  << stats.floatBytes << " as id's floats), " << stats.floatChannels << " float channels; errors: position "
                  << Real(stats.positionError) << ", rotation " << Real(stats.rotationDegrees) << " degrees, bounds " << Real(stats.boundsError) << "\n";
        report += std::string(index == 0 ? "" : ",") + "\n    { \"anim\": " + JsonString(anims[index]) + ", \"frames\": " + std::to_string(anim.frames) +
                  ", \"joints\": " + std::to_string(anim.joints.size()) + ", \"rotating_joints\": " + std::to_string(stats.rotatingJoints) +
                  ", \"channels\": " + std::to_string(stats.channels) + ", \"float_channels\": " + std::to_string(stats.floatChannels) +
                  ", \"file_bytes\": " + std::to_string(stats.fileBytes) + ", \"float_bytes\": " + std::to_string(stats.floatBytes) +
                  ", \"position_error\": " + Real(stats.positionError) + ", \"rotation_degrees\": " + Real(stats.rotationDegrees) +
                  ", \"bounds_error\": " + Real(stats.boundsError) + " }";
        totalBytes += stats.fileBytes;
        totalFloatBytes += stats.floatBytes;
    }

    report += "\n  ],\n  \"file_bytes\": " + std::to_string(totalBytes) + ",\n  \"float_bytes\": " + std::to_string(totalFloatBytes) + "\n}\n";
    std::cout << "anims: " << anims.size() << " animations, " << totalBytes << " bytes (" << totalFloatBytes << " as id's floats)\n";
    return WriteFile(output / "anims.report.json", report.data(), report.size());
}

static void Usage()
{
    std::cout << "Usage: asset_reexport ui --data DIR --job FILE.json --output DIR [--previews DIR]\n"
                 "       asset_reexport world --data DIR --job FILE.json --output DIR [--previews DIR]\n"
                 "       asset_reexport map --data DIR --job FILE.json --output DIR\n"
                 "       asset_reexport sections --data DIR --job FILE.json --output DIR [--world FILE.d3wd]\n"
                 "       asset_reexport models --data DIR --output DIR\n"
                 "       asset_reexport skins --data DIR --job SCENE.json --output DIR\n"
                 "       asset_reexport anims --data DIR --job SCENE.json --output DIR\n"
                 "ui converts the retail interface textures a job lists into paletted GSTX files.\n"
                 "--data names the retail installation holding the job's .resources containers.\n"
                 "--output receives one file per texture and report.json; existing files are replaced.\n"
                 "--previews also writes <output>.original.png and <output>.converted.png per texture.\n"
                 "world cooks <data>/<map>.proc, the map the job names, into <output>/<name>.d3wd and\n"
                 "<name>.report.json; with containers listed, it reads generated/<map>.bproc from them.\n"
                 "A job with a textures section also cooks each material's diffuse image into <name>.d3tx\n"
                 "and <name>.textures.json; --previews then\n"
                 "writes each texture's original and cooked level 0 as PNGs.\n"
                 "map cooks a world job's <map>.map into <output>/<name>.d3me: its entities and the geometry\n"
                 "CRC its generated/<map>.bcm was built against, for the PS2's idMapFile; and each of the\n"
                 "map's AAS files (<map>.aas48, ...) into <output>/<name>.aas48.d3as, for idAASFileLocal; and\n"
                 "the map's loading picture into <output>/<name>.loadscreen.gstx, for the loading screen.\n"
                 "sections plans the sections a world job's \"sections\" doors cut its map into, writing\n"
                 "<output>/<name>.sections.json and each section's entities to <output>/<name>.sectionN.d3me;\n"
                 "--world names the map's cooked D3WD, for each section's packet bytes, its render world\n"
                 "(<output>/<name>.sectionN.d3wd), its collision (<output>/<name>.sectionN.bcm) and its AAS\n"
                 "(<output>/<name>.sectionN.aas48.d3as, ...).\n"
                 "models is the R4 census of the retail md5 meshes and animations (_common, _ordered and the\n"
                 "campaign maps): skinned batches, weights, and what quantizing their vertices and animations\n"
                 "costs; it writes <output>/models.census.json and models.census.txt.\n"
                 "skins cooks every md5 mesh a model scene names (config/models_scene.json) into a D3SK skinned\n"
                 "mesh, <output>/<mesh path>.d3sk, with <output>/skins.report.json.\n"
                 "anims cooks every md5 animation a model scene names (its poses and playback) into a D3AN\n"
                 "quantized animation, <output>/generated/anim/<anim path>.d3an, with <output>/anims.report.json.\n";
}

static int Run(int argc, char ** argv)
{
    if (argc < 2 || std::string(argv[1]) == "--help" || std::string(argv[1]) == "-h")
    {
        Usage();
        return argc < 2 ? 2 : 0;
    }

    const std::string command(argv[1]);

    if (command != "ui" && command != "world" && command != "map" && command != "sections" && command != "models" && command != "skins" &&
        command != "anims")
    {
        Fail("unknown command: " + command);
        return 2;
    }

    fs::path data;
    fs::path job;
    fs::path output;
    fs::path previews;
    fs::path world;

    for (int index = 2; index < argc; ++index)
    {
        const std::string argument(argv[index]);
        fs::path * target = argument == "--data"                         ? &data
                            : argument == "--job"                        ? &job
                            : argument == "--output"                     ? &output
                            : argument == "--previews"                   ? &previews
                            : argument == "--world" && command == "sections" ? &world
                                                                         : nullptr;

        if (target == nullptr || index + 1 >= argc || !target->empty())
        {
            Fail("unknown, repeated or incomplete option: " + argument);
            return 2;
        }

        *target = argv[++index];
    }

    if (command == "models")
    {
        if (data.empty() || output.empty() || !job.empty() || !previews.empty())
        {
            Usage();
            return 2;
        }

        std::string error;

        if (!assets::RunModelCensus(data, output, error))
        {
            Fail(error);
            return 1;
        }

        return 0;
    }

    if (data.empty() || job.empty() || output.empty())
    {
        Usage();
        return 2;
    }

    if (command == "skins")
    {
        return CookSkins(data, job, output) ? 0 : 1;
    }

    if (command == "anims")
    {
        return CookAnims(data, job, output) ? 0 : 1;
    }

    if (command == "world")
    {
        return CookWorldFile(data, job, output, previews) ? 0 : 1;
    }

    if (command == "map")
    {
        return CookMapFile(data, job, output) ? 0 : 1;
    }

    if (command == "sections")
    {
        return PlanMapSections(data, job, output, world) ? 0 : 1;
    }

    return ConvertUi(data, job, output, previews) ? 0 : 1;
}

} // namespace

int main(int argc, char ** argv)
{
    const int result = Run(argc, argv);
    std::cout.flush();
    return result;
}
