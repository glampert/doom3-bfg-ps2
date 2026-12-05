// ================================================================================================
// File: image_backend.h
// Brief: Own console intrinsics and the retail UI's resident paletted images.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"
#include "ps2/renderer/texture.h"
#include <cstddef>

class idImage;
class idMaterial;

namespace ps2::ui
{
class PagedImage;
} // namespace ps2::ui

namespace ps2::renderer
{

// The caller owns the device. Shutdown images before shutting down the texture owner/device.
PS2_COLD_FUNC bool InitConsoleImages();
PS2_COLD_FUNC void ShutdownConsoleImages();
bool ConsoleImagesInitialized();
idImage * ConsoleWhiteImage();
idImage * ConsoleCharsetImage();
tex::Handle ConsoleImageTexture(const idImage * image);

// Frees the game images: the stage images of materials no UI catalog draws (ImageFromFile), which
// hold a name and a sampler and never pixels. After the declarations, which point at them.
PS2_COLD_FUNC void ShutdownGameImages();

// Production opens the original charset from the retail catalog once that catalog is initialized;
// the core test image, which has no retail data, installs the generated RGBA fixture instead.
PS2_COLD_FUNC void OpenConsoleCharset();

#if PS2_D3BFG_TESTS
PS2_COLD_FUNC bool InstallConsoleCharset(const void * rgba, size_t bytes);
#endif // PS2_D3BFG_TESTS

// Assertion builds check that an image is a loaded direct intrinsic or cooked image. A paged image
// has logical atlas dimensions; it never exposes a single texture handle for the whole atlas.
void ValidateUiImage(const idImage * image);
ui::PagedImage * UiPageImage(const idImage * image);

// Whether the 2D path can draw a material: its first stage's image is the white image, the console
// charset or a retail catalog image (a world material's image is a name without pixels).
bool IsUiMaterial(const idMaterial * material);

// Screen blending carries one color channel per pass in alpha: gives a loaded retail image the
// channel CLUTs it needs. Outside a frame; white images need none.
PS2_COLD_FUNC void EnableScreenBlending(const idImage * image);

// A map load frees the pages of every loaded retail image but the console's charset (the menu's
// atlases, fonts and prompt art, about 1.7 MB); the materials keep their images, and the front end
// loads exactly those pages again before it draws (channel CLUTs come back with the next movie).
// Outside a frame.
PS2_COLD_FUNC void ReleaseRetailImages();
PS2_COLD_FUNC void RestoreRetailImages();

// Loads one released retail image's pages again, by catalog name (the HUD's, during a map); an
// image that was never created or is loaded stays as it is. Outside a frame.
PS2_COLD_FUNC void RestoreRetailImage(const char * name);

} // namespace ps2::renderer
