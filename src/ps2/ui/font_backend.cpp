// ================================================================================================
// File: font_backend.cpp
// Brief: Admit checked English font records and preserve native modern glyphs and legacy layout.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/ui/font_backend.h"
#include "ps2/renderer/gs.h"
#include "ps2/renderer/image_backend.h"
#include "ps2/renderer/render_system.h"
#include "ps2/system/log.h"
#include "ps2/type_query.h"
#include "ps2/ui/draw.h"
#include "ps2/ui/font_format.h"
#include "ps2/ui/gstx_format.h"
#include "ps2/ui/assets.h"
#include "ps2/math/math.h"
#include <idlib/precompiled.h>
#include <renderer/Font.h>
#include <renderer/tr_local.h>

namespace
{

static constexpr float kVirtualWidth = 640.0f;
static constexpr float kVirtualHeight = 480.0f;

// A size matches a request within 1% on each axis; layout keeps native positions, so a glyph off
// by that much is still placed exactly.
static constexpr float kGlyphScaleTolerance = 0.01f;
static constexpr float kStrokeWeightTolerance = 0.01f;
static constexpr u32 kMaxLoggedGlyphSizes = 32;
static bool s_initialized = false;

// A registered retail font and, when the catalog has one, its glyph set image and tables.
struct GlyphSetState
{
    const idFont * font = nullptr;
    const idImage * image = nullptr;
    float inverseWidth = 0.0f;
    float inverseHeight = 0.0f;
};

struct LoggedGlyphSize
{
    const idFont * font = nullptr;
    s32 scaleX = 0;
    s32 scaleY = 0;
    s32 strokeWeight = 0;
};

static GlyphSetState s_glyphSets[ps2::ui::kMaxFonts] = {};

// The logical fonts, by family name; at most one per name a GUI asks for.
static constexpr int kMaxLogicalFonts = 32;
static idList<idFont *, TAG_FONT> s_logicalFonts;

// A family outside the cooked profile, or any family before the font owner exists, as a name with
// no glyphs: headless window GUIs load for the game's logic alone.
PS2_COLD_FUNC idFont * LogicalFont(const char * family)
{
    for (int index = 0; index < s_logicalFonts.Num(); ++index)
    {
        if (idStr::Icmp(s_logicalFonts[index]->GetName(), family) == 0)
        {
            return s_logicalFonts[index];
        }
    }

    if (s_logicalFonts.Num() >= kMaxLogicalFonts) [[unlikely]]
    {
        ps2::FatalError("logical font cache exceeded %d families", kMaxLogicalFonts);
    }

    auto * const font = new (TAG_FONT) idFont(family, idFont::logical_t{});
    s_logicalFonts.Append(font);
    ps2::Log(ps2::LogLevel::Info, "[D3BFG] UI font logical name=%s cached=%d\n", family, s_logicalFonts.Num());
    return font;
}
static LoggedGlyphSize s_loggedSizes[kMaxLoggedGlyphSizes] = {};
static u32 s_loggedSizeCount = 0;

s32 Fixed(float value)
{
    return static_cast<s32>(ps2::math::Floorf(value * 65536.0f + 0.5f));
}

PS2_COLD_FUNC void ClearGlyphSets()
{
    for (auto & state : s_glyphSets)
    {
        state = {};
    }

    s_loggedSizeCount = 0;
}

// Loads the glyph set image when a retail font registers, outside any frame like its atlas.
PS2_COLD_FUNC void RegisterGlyphSet(const idFont * font, const ps2::ui::FontRecord & record)
{
    const auto & catalog = ps2::ui::GetCatalog();
    GlyphSetState & state = s_glyphSets[record.index];
    ps2::ui::GlyphSetRecord set;
    ps2::ui::ImageRecord image;
    ps2::ui::gstx::Header header;
    state = {};
    state.font = font;

    if (!catalog.GetGlyphSet(record, set))
    {
        return;
    }

    if (!catalog.GetImage(set.imageIndex, image) || !ps2::ui::gstx::DecodeTables(image.descriptor, image.descriptorBytes, header)) [[unlikely]]
    {
        ps2::FatalError("retail glyph set image outside the catalog: %s", record.family);
    }

    state.image = globalImages->ImageFromFile(image.name, TF_LINEAR, TR_CLAMP, TD_FONT);
    state.inverseWidth = 1.0f / static_cast<float>(image.width);
    state.inverseHeight = 1.0f / static_cast<float>(image.height);

    ps2::Log(ps2::LogLevel::Info, "[D3BFG] UI glyph set ready font=%s sizes=%lu glyphs=%lu\n", record.family,
             static_cast<unsigned long>(set.sizeCount), static_cast<unsigned long>(set.entryCount));
}

// Records a size the font has no bitmaps for, once, so the screens drawing it can have it cooked.
void LogGlyphSize(const idFont * font, float scaleX, float scaleY, float strokeWeight)
{
    const LoggedGlyphSize size = { font, Fixed(scaleX), Fixed(scaleY), Fixed(strokeWeight) };

    for (u32 index = 0; index < s_loggedSizeCount; ++index)
    {
        const LoggedGlyphSize & logged = s_loggedSizes[index];

        if (logged.font == size.font && logged.scaleX == size.scaleX && logged.scaleY == size.scaleY &&
            logged.strokeWeight == size.strokeWeight)
        {
            return;
        }
    }

    if (s_loggedSizeCount == kMaxLoggedGlyphSizes)
    {
        return;
    }

    s_loggedSizes[s_loggedSizeCount++] = size;
    ps2::Log(ps2::LogLevel::Info, "[D3BFG] UI glyph size font=%s scale=%.5f,%.5f stroke=%.3f prerendered=no\n", font->GetName(),
             static_cast<double>(scaleX), static_cast<double>(scaleY), static_cast<double>(strokeWeight));
}

} // namespace

namespace ps2::ui::fonts
{

bool IsInitialized()
{
    return s_initialized;
}

PS2_COLD_FUNC void Init()
{
    if (s_initialized || !ui::IsInitialized() || renderer::FrameStarted() || tr.fonts.Num() != 0) [[unlikely]]
    {
        FatalError("invalid native UI font startup ownership");
    }
    s_initialized = true;
}

PS2_COLD_FUNC void Shutdown()
{
    if (!s_initialized)
    {
        return;
    }
    if (!ui::IsInitialized() || renderer::FrameStarted()) [[unlikely]]
    {
        FatalError("invalid native UI font shutdown ownership");
    }

    tr.fonts.DeleteContents(true);
    ClearGlyphSets();
    s_initialized = false;
}

PS2_COLD_FUNC idFile * OpenFontAsset(const char * name)
{
    if (!s_initialized) [[unlikely]]
    {
        FatalError("native UI font opened before font startup");
    }

    ui::FontRecord record{};
    if (!ui::FindFont(name, record)) [[unlikely]]
    {
        FatalError("native UI font outside the admitted English profile: %s", name != nullptr ? name : "<null>");
    }

    return ui::OpenFont(record);
}

bool PreflightFont(idFile * file, const char * name)
{
    ui::FontRecord record{};
    ui::ImageRecord image{};
    const auto * const memory = DynCast<const idFile_Memory *>(file);
    if (!s_initialized || memory == nullptr || memory->Tell() != 0 || !ui::FindFont(name, record) ||
        memory->Length() != static_cast<int>(record.bytes) ||
        !ui::GetCatalog().GetImage(record.imageIndex, image))
    {
        return false;
    }

    FontFormatSummary summary{};
    return ValidateFontBytes(memory->GetDataPtr(), record.bytes, image.width, image.height, summary);
}

PS2_COLD_FUNC void ValidateFontMaterial(const idMaterial * material, const char * name)
{
    ui::FontRecord record{};
    ui::ImageRecord image{};
    if (!s_initialized || material == nullptr || material->GetNumStages() != 1 ||
        material->ConstantRegisters() == nullptr || material->TestMaterialFlag(MF_DEFAULTED | MF_POLYGONOFFSET) ||
        !ui::FindFont(name, record) || !ui::GetCatalog().GetImage(record.imageIndex, image)) [[unlikely]]
    {
        FatalError("native English font requires one admitted constant atlas material");
    }

    const shaderStage_t & stage = *material->GetStage(0);
    if (stage.texture.image == nullptr || stage.texture.image != globalImages->GetImage(image.name) ||
        stage.lighting != SL_AMBIENT || !stage.texture.image->IsLoaded() ||
        stage.texture.image->GetUploadWidth() != static_cast<int>(image.width) ||
        stage.texture.image->GetUploadHeight() != static_cast<int>(image.height)) [[unlikely]]
    {
        FatalError("native English font material does not reference its admitted atlas: %s", record.family);
    }
}

PS2_COLD_FUNC void GetFontLayout(const char * name, int index, int & width, int & height)
{
    if (!s_initialized || index < 0 || index >= 3) [[unlikely]]
    {
        FatalError("invalid native UI font layout query");
    }

    ui::FontRecord record{};
    if (!ui::FindFont(name, record)) [[unlikely]]
    {
        FatalError("native UI font layout outside the admitted English profile");
    }

    width = static_cast<int>(record.maxAdvance[static_cast<u32>(index)]);
    height = static_cast<int>(record.maxHeight[static_cast<u32>(index)]);
}

bool FindPrerenderedGlyph(const idFont * font, float scaleX, float scaleY, float strokeWeight, std::uint32_t codepoint,
                          PrerenderedGlyph & output)
{
    if (!s_initialized || font == nullptr || !ui::IsCatalogInitialized())
    {
        return false;
    }

    std::uint32_t index = 0;

    while (index < kMaxFonts && s_glyphSets[index].font != font)
    {
        ++index;
    }

    // Only fonts RegisterFont admitted have a glyph set slot.
    if (index == kMaxFonts)
    {
        return false;
    }

    // Virtual-screen units to GS pixels, as every UI quad maps them.
    const float pixelX = scaleX * static_cast<float>(renderer::gs::Width()) / kVirtualWidth;
    const float pixelY = scaleY * static_cast<float>(renderer::gs::Height()) / kVirtualHeight;
    const auto & catalog = GetCatalog();
    FontRecord record;
    GlyphSetRecord set;

    if (s_glyphSets[index].image != nullptr && catalog.GetFont(index, record) && catalog.GetGlyphSet(record, set))
    {
        for (std::uint32_t sizeIndex = 0; sizeIndex < set.sizeCount; ++sizeIndex)
        {
            GlyphSize size;
            catalog.GetGlyphSize(record, sizeIndex, size);
            const float sizeX = static_cast<float>(size.scaleX) / 65536.0f;
            const float sizeY = static_cast<float>(size.scaleY) / 65536.0f;
            const float stroke = static_cast<float>(size.strokeWeight) / 65536.0f;

            if (ps2::math::Fabsf(pixelX - sizeX) > kGlyphScaleTolerance * sizeX || ps2::math::Fabsf(pixelY - sizeY) > kGlyphScaleTolerance * sizeY ||
                ps2::math::Fabsf(strokeWeight - stroke) > kStrokeWeightTolerance)
            {
                continue;
            }

            // Entries of one size are sorted by codepoint. A glyph the set lacks keeps the native quad.
            std::uint32_t low = size.firstEntry;
            std::uint32_t high = size.firstEntry + size.entryCount;

            while (low < high)
            {
                const std::uint32_t middle = low + (high - low) / 2;
                GlyphEntry entry;
                catalog.GetGlyphEntry(record, middle, entry);

                if (entry.codepoint == codepoint)
                {
                    output = { index, entry.x, entry.y, entry.width, entry.height, entry.outline, entry.originX, entry.originY };
                    return true;
                }

                if (entry.codepoint < codepoint)
                {
                    low = middle + 1;
                }
                else
                {
                    high = middle;
                }
            }

            return false;
        }
    }

    LogGlyphSize(font, pixelX, pixelY, strokeWeight);
    return false;
}

void DrawPrerenderedGlyph(const PrerenderedGlyph & glyph, const idMaterial * fontMaterial, float originX, float originY, bool outline)
{
    if (glyph.width == 0 || (outline && !glyph.outline))
    {
        return;
    }

    PS2_AssertMsg(glyph.font < kMaxFonts && s_glyphSets[glyph.font].image != nullptr, "invalid native UI pre-rendered glyph");
    const GlyphSetState & state = s_glyphSets[glyph.font];
    // With an outline the rectangle holds the glyph on its left half and the outline on its right.
    const std::uint32_t bitmapWidth = glyph.outline ? glyph.width / 2U : glyph.width;
    const std::uint32_t bitmapX = glyph.x + (outline ? bitmapWidth : 0U);
    const float width = static_cast<float>(renderer::gs::Width());
    const float height = static_cast<float>(renderer::gs::Height());
    // The bitmap's corner lands on a whole pixel, then moves half a pixel up and left: every pixel
    // samples a texel center, so bilinear filtering returns the pre-rendered texels exactly.
    const float x = originX * width / kVirtualWidth - static_cast<float>(glyph.originX) / 16.0f;
    const float y = originY * height / kVirtualHeight - static_cast<float>(glyph.originY) / 16.0f;
    const float left = ps2::math::Floorf(x + 0.5f) - 0.5f;
    const float top = ps2::math::Floorf(y + 0.5f) - 0.5f;
    ui::DrawImageRect(left * kVirtualWidth / width, top * kVirtualHeight / height, static_cast<float>(bitmapWidth) * kVirtualWidth / width,
                      static_cast<float>(glyph.height) * kVirtualHeight / height, static_cast<float>(bitmapX) * state.inverseWidth,
                      static_cast<float>(glyph.y) * state.inverseHeight, static_cast<float>(bitmapX + bitmapWidth) * state.inverseWidth,
                      static_cast<float>(glyph.y + glyph.height) * state.inverseHeight, state.image, fontMaterial);
}

} // namespace ps2::ui::fonts

PS2_COLD_FUNC idFont * idRenderSystemLocal::RegisterFont(const char * fontName)
{
    if (this != &tr || fontName == nullptr) [[unlikely]]
    {
        ps2::FatalError("native UI font registration outside the render system");
    }

    // The cooked profile's fonts: the menus', and the window GUIs' (doors, screens), whose text the
    // world draws with its own copy of their atlases. Without the profile a font is logical.
    ps2::ui::FontRecord record{};
    idStr request(fontName);
    request.Replace("fonts/", "");
    if (!ps2::ui::fonts::IsInitialized() || !ps2::ui::IsInitialized() || !ps2::ui::FindFont(request, record))
    {
        return LogicalFont(request.c_str());
    }

    const char * const canonical = record.family;

    for (int index = 0; index < fonts.Num(); ++index)
    {
        if (strcmp(fonts[index]->GetName(), canonical) == 0)
        {
            fonts[index]->Touch();
            return fonts[index];
        }
    }

    if (fonts.Num() >= static_cast<int>(ps2::ui::kMaxFonts)) [[unlikely]]
    {
        ps2::FatalError("native UI font cache exceeded the bounded English profile");
    }

    auto * const font = new (TAG_FONT) idFont(canonical);
    fonts.Append(font);
    ps2::Log(ps2::LogLevel::Info, "[D3BFG] UI font ready name=%s cached=%d\n", canonical, fonts.Num());

    RegisterGlyphSet(font, record);
    return font;
}

PS2_COLD_FUNC void ps2::ui::fonts::ShutdownLogicalFonts()
{
    s_logicalFonts.DeleteContents(true);
}

PS2_COLD_FUNC void idRenderSystemLocal::ResetFonts()
{
    if (this != &tr || !ps2::ui::fonts::IsInitialized() || ps2::renderer::FrameStarted()) [[unlikely]]
    {
        ps2::FatalError("invalid native UI font reset ownership");
    }

    fonts.DeleteContents(true);
    ClearGlyphSets();
}
