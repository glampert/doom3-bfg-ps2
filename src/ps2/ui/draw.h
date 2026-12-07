// ================================================================================================
// File: draw.h
// Brief: Activate native screen-space console drawing independently of logical worlds and OpenGL.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"
#include "ps2/renderer/gs.h"

class idDrawVert;
class idImage;
class idMaterial;

namespace ps2::ui
{

class PagedImage;

// Device ownership remains with the renderer; initialize after it, shut down before it.
PS2_COLD_FUNC bool Init();
PS2_COLD_FUNC void Shutdown();
bool IsInitialized();

static constexpr int kMaxVertices = 4096;
static constexpr int kMaxIndexes = 6144;
static constexpr int kMaxDraws = 128;
// An in-world GUI's consecutive draws of one material merge into one up to this many vertices (a
// world GUI batch's): text arrives a glyph a draw.
static constexpr int kWorldGuiMergeVertices = 64;

struct GeometryStats
{
    u32 peakVertices;
    u32 peakIndexes;
    u32 peakDraws;
    u32 flushes;
    u32 triangles;

    // Completed native SWF mask captures and the most masks simultaneously clipping geometry.
    u32 masks;
    u32 peakMasks;

    // Captures the convex bridge could not take, drawn into the GS depth buffer instead.
    u32 depthMasks;

    // Native line-mode segments drawn (SWF shape outlines).
    u32 lines;

    // Source primitives drawn with screen blending, and with a color transform's additive term.
    u32 screen;
    u32 colorTerms;
};

const GeometryStats & GetGeometryStats();

void BeginGeometryFrame();
void EndGeometryFrame();
void Flush();

// Write the complete returned span before the next allocation/draw. A flush consumes and recycles
// these CPU spans; no pointer or index handle may survive a flush or frame boundary.
idDrawVert * AllocTrisForImage(int vertices, const u16 * indexes, int indexCount,
                               const idImage * image, renderer::gs::BlendMode blend);

void DrawIndexed(const idDrawVert * vertices, int vertexCount, const u16 * indexes, int indexCount,
                 const idImage * image, renderer::gs::BlendMode blend);

// Draws a virtual-screen rectangle from `image` with the tint and blend `material` takes under the
// current color and GL state, so a font's pre-rendered glyph draws like its atlas quad would.
void DrawImageRect(float x, float y, float width, float height, float s0, float t0, float s1, float t1,
                   const idImage * image, const idMaterial * material);

// Draws a virtual-screen rectangle of a paged image the caller owns rather than an idImage (the
// loading screen's picture), untinted with straight alpha. Its UVs must lie in one placement.
void DrawPagedRect(PagedImage & image, float x, float y, float width, float height, float s0, float t0, float s1, float t1);

// Native SWF draws: normal, additive and screen blends, color transform terms and line-mode
// outlines map to GS passes. Scope it explicitly; ordinary UI callers retain their stricter
// state/color2 contract.
void BeginSwfDraw();
void EndSwfDraw();

// Masks collect native transformed fill triangles and outline segments without drawing. A completed
// convex mask clips subsequent geometry on the CPU until its display-entry key is removed; removal
// need not be in stack order. Any other mask (concave, holed, disconnected, stroked or large) goes
// into the GS depth buffer, which holds one at a time beside the convex masks.
void BeginSwfMask(const void * key);
void EndSwfMask();
void RemoveSwfMask(const void * key);
void ValidateSwfMaskState(int activeMasks, bool capturing);

// In-world GUIs (renderer/world_gui.cpp): between BeginWorldGui and EndWorldGui the render system's
// 2D calls record their triangles in the GUI's 640x480 space, with their material and id's vertex
// colours, instead of drawing them. EndWorldGui hands each recorded draw to 'visit', in order, and
// clears them; draws past the collector's room are left out (counted in 'dropped').
struct WorldGuiDraw
{
    const idMaterial * material;
    const idDrawVert * vertices;
    const u16 * indexes;
    int vertexCount;
    int indexCount;
};

using WorldGuiVisitor = void (*)(void * context, const WorldGuiDraw & draw);

void BeginWorldGui();
void EndWorldGui(WorldGuiVisitor visit, void * context, u32 & dropped);
bool WorldGuiOpen();

} // namespace ps2::ui
