// ================================================================================================
// File: loading_screen.cpp
// Brief: Draw a map load's screen: the map's cooked loading picture, whole and letterboxed into the
// 4:3 virtual screen, and a progress bar in the band below it.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/ui/loading_screen.h"
#include "ps2/system/heap.h"
#include "ps2/system/log.h"
#include "ps2/ui/draw.h"
#include "ps2/ui/paletted_image.h"

#include <cstdio>
#include <idlib/precompiled.h>

namespace
{

// id's virtual screen, which every UI draw maps once to the GS.
static constexpr float kVirtualWidth = 640.0f;
static constexpr float kVirtualHeight = 480.0f;

// The bar: centred in the band under the picture, or at the screen's foot when the picture fills it.
static constexpr float kBarWidth = 320.0f;
static constexpr float kBarHeight = 6.0f;
static constexpr float kBarMinimumBand = 24.0f;
static constexpr float kBarTrackGrey = 0.18f;
static constexpr float kBarFillGrey = 0.78f;

static bool s_open = false;
static ps2::ui::PalettedImage * s_picture = nullptr;

// A GSTX header's table byte count (src/tools/assets/gstx.h: little-endian, at byte 20).
static constexpr long kTableBytesOffset = 20;

PS2_COLD_FUNC u32 ReadTableBytes(const u8 * header)
{
    return static_cast<u32>(header[kTableBytesOffset]) | (static_cast<u32>(header[kTableBytesOffset + 1]) << 8) |
           (static_cast<u32>(header[kTableBytesOffset + 2]) << 16) | (static_cast<u32>(header[kTableBytesOffset + 3]) << 24);
}

// The picture is admitted by its own tables, which PalettedImage::Open validates whole (counts,
// checksum, records, canonical offsets) before it reads any page and checks each page's checksum.
PS2_COLD_FUNC bool OpenPicture(const char * path, ps2::ui::PalettedImage & picture)
{
    std::FILE * file = std::fopen(path, "rb");

    if (file == nullptr)
    {
        return false;
    }

    u8 header[ps2::ui::gstx::kHeaderBytes] = {};
    bool valid = std::fread(header, 1, sizeof(header), file) == sizeof(header);
    const u32 tableBytes = valid ? ReadTableBytes(header) : 0;
    valid = valid && tableBytes >= ps2::ui::gstx::kHeaderBytes && tableBytes <= ps2::ui::gstx::kMaxTableBytes;
    u8 * tables = valid ? static_cast<u8 *>(ps2::system::heap::TryAlloc(tableBytes, TAG_RENDER)) : nullptr;
    valid = tables != nullptr && std::fseek(file, 0, SEEK_SET) == 0 && std::fread(tables, 1, tableBytes, file) == tableBytes &&
            std::fseek(file, 0, SEEK_END) == 0;
    const long length = valid ? std::ftell(file) : -1;
    valid = std::fclose(file) == 0 && valid && length > 0 && length <= static_cast<long>(ps2::ui::gstx::kMaxFileBytes);
    valid = valid && picture.Open(path, tables, tableBytes, static_cast<u32>(length));

    if (tables != nullptr)
    {
        ps2::system::heap::Free(tables);
    }

    if (!valid) [[unlikely]]
    {
        ps2::FatalError("loading screen picture refused: %s", path);
    }

    return true;
}

} // namespace

namespace ps2::ui
{

PS2_COLD_FUNC void OpenLoadingScreen(const char * map)
{
    if (s_open || map == nullptr || renderer::FrameStarted()) [[unlikely]]
    {
        FatalError("invalid loading screen open");
    }

    idStrStatic<MAX_OSPATH> name = "maps/";
    name += map;
    name += ".loadscreen.gstx";
    const char * const path = fileSystem->RelativePathToOSPath(name.c_str());
    s_picture = new (TAG_RENDER) PalettedImage;

    if (!OpenPicture(path, *s_picture))
    {
        Log(LogLevel::Warning, "no loading screen picture %s; the load shows its bar alone\n", name.c_str());
        delete s_picture;
        s_picture = nullptr;
    }

    s_open = true;
}

PS2_COLD_FUNC void CloseLoadingScreen()
{
    if (!s_open || renderer::FrameStarted()) [[unlikely]]
    {
        FatalError("invalid loading screen close");
    }

    delete s_picture;
    s_picture = nullptr;
    s_open = false;
}

bool IsLoadingScreenOpen()
{
    return s_open;
}

bool HasLoadingPicture()
{
    return s_picture != nullptr;
}

void DrawLoadingScreen(int permille)
{
    PS2_AssertMsg(s_open && renderer::FrameStarted() && permille >= 0 && permille <= 1000, "invalid loading screen draw");

    // The picture whole, at the largest scale that fits, one rectangle per placement (each samples
    // only its own page, so a rectangle never straddles two).
    float bottom = kVirtualHeight;

    if (s_picture != nullptr)
    {
        const gstx::Header & header = s_picture->GetHeader();
        const float width = static_cast<float>(header.logicalWidth);
        const float height = static_cast<float>(header.logicalHeight);
        const float scale = kVirtualWidth * height <= kVirtualHeight * width ? kVirtualWidth / width : kVirtualHeight / height;
        const float left = (kVirtualWidth - width * scale) * 0.5f;
        const float top = (kVirtualHeight - height * scale) * 0.5f;

        for (u32 index = 0; index < header.placementCount; ++index)
        {
            const gstx::Rect match = s_picture->GetPlacement(index).match;
            const float x = static_cast<float>(match.x);
            const float y = static_cast<float>(match.y);
            const float right = static_cast<float>(match.x + match.width);
            const float foot = static_cast<float>(match.y + match.height);
            DrawPagedRect(*s_picture, left + x * scale, top + y * scale, (right - x) * scale, (foot - y) * scale, x / width, y / height,
                          right / width, foot / height);
        }

        bottom = top + height * scale;
    }

    const float band = kVirtualHeight - bottom;
    const float barTop = band >= kBarMinimumBand ? bottom + (band - kBarHeight) * 0.5f : kVirtualHeight - kBarMinimumBand * 0.5f - kBarHeight * 0.5f;
    const float barLeft = (kVirtualWidth - kBarWidth) * 0.5f;
    const float filled = kBarWidth * static_cast<float>(permille) / 1000.0f;

    renderSystem->DrawFilled(idVec4(kBarTrackGrey, kBarTrackGrey, kBarTrackGrey, 1.0f), barLeft, barTop, kBarWidth, kBarHeight);

    if (filled > 0.0f)
    {
        renderSystem->DrawFilled(idVec4(kBarFillGrey, kBarFillGrey, kBarFillGrey, 1.0f), barLeft, barTop, filled, kBarHeight);
    }
}

} // namespace ps2::ui
