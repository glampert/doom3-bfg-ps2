// ================================================================================================
// File: lightmap.h
// Brief: Bake a map's static lights (class A) into Light8 pages for the PS2's lightmapped world
// (RENDERING_ARCHITECTURE.md 8.2, 8.3): charts of the lit area surfaces, each texel's light from
// id's projection and falloff images with N.L and ray-cast shadows, split into a per-vertex chroma
// (times a per-chart exposure) and a texel intensity the GS multiplies in with Cd x As.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "assets/light.h"
#include "assets/proc.h"
#include "assets/world.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace assets
{

struct LightmapPolicy
{
    // World units per texel; a chart too large for a page takes a coarser one.
    float luxelSize = 16.0f;
    int pageSize = 256;
    // Texels around each chart beyond the half texel bilinear filtering reads, so the GS's 1/16
    // texel UV steps never reach a neighbour.
    int border = 1;
    // Triangles join a chart while their normal stays within this many degrees of its first one.
    float chartAngle = 30.0f;
    // Shadow rays per texel for lights that cast shadows: 1, or 4 on a 2x2 grid inside the texel.
    int shadowSamples = 4;
    // Ray origins leave the surface by this much, along its normal.
    float rayOffset = 0.5f;
    // A chart a pattern may fall on bakes again at this many units a texel, when finer than its own, and
    // keeps it where the finer texels show detail (lightmap.cpp, kPatternDetailShare): one some of whose
    // rays an alpha-tested caster's mask filtered (a grate), or one a patterned light reaches (a projected
    // image with a grate painted in, lightmap.cpp's kPatternedLight). 0 keeps every chart's.
    float patternLuxel = 0.0f;
    // A chart whose texels stay within this many steps of each other becomes one texel.
    int flatSteps = 1;
    // The chart exposure E, the vertex colour's share of the light (texels hold I / E; each side
    // reaches 255 / 128 at most): E = max intensity / (255 / 128), clamped to [minExposure, 255 / 128].
    float minExposure = 0.25f;
    // Chroma subdivision: the vertex colours carry the light's colour, so a lightmapped triangle
    // longer than 'chromaEdge' units splits while its light turns away from the colour its corners
    // interpolate by more than 'chromaError' (the sine of the angle between them). 0 turns it off.
    float chromaEdge = 0.0f;
    float chromaError = 0.1f;
    // Ambient probes (WorldProbeGrid, ENTITY_RENDERING.md E6), on a grid of 'probeSpacing' units (0:
    // none), in the cells up to 'probeHeight' above a floor (an upward-facing lit or shadowing
    // triangle) that lie in their area. A probe takes each light as a surface facing it would, times
    // 'probeFacing' (a body's sides face it at an angle; ambient lights whole), seen by four shadow
    // rays from points 'probeSpread' units around it.
    float probeSpacing = 64.0f;
    // Under the open sky (nothing overhead within 'probeCeiling' units) probes stand only in every
    // 'probeOutdoorStride'th column across: an exterior's light is even, and its terrain would
    // otherwise hold most of a map's probes.
    float probeCeiling = 1024.0f;
    int probeOutdoorStride = 4;
    float probeHeight = 96.0f;
    float probeFacing = 0.5f;
    float probeSpread = 12.0f;
};

// What the bake reads from a surface's material.
struct SurfaceShading
{
    bool lit = false;
    bool castsShadow = false;
    // Lit per vertex, without a page. Alpha-tested: the lightmap pass cannot test the diffuse's alpha
    // (and the GS has no EQUAL depth test), so it would darken whatever the holes show. Translucent:
    // its diffuse adds over the frame (with the light in its vertex colours), where the lightmap pass
    // would darken the surface below.
    bool vertexLit = false;
    // An alpha-tested surface's coverage in LightmapScene::masks, or -1: it casts its pattern, whatever
    // its castsShadow (id marks grates noShadows, since a shadow volume could only cast them whole).
    int mask = -1;
};

// A layer: the lights of classes B to D one switch group drives (RENDERING_ARCHITECTURE.md 8.2),
// baked apart from the static light so the PS2 can add it in at its current level.
struct LightmapLayer
{
    LightClass lightClass = LightClass::Switched;
    std::vector<std::string> lights;
    // Each light's colour as baked (its stages' colours summed), the reference its level scales.
    std::vector<Vec3> colors;
};

// An alpha-tested surface's coverage as shadow rays read it: level 0 holds 255 where the alpha test
// discards (light passes) and 0 where it draws, each further level the box average of the one above, so
// a ray whose footprint spans many texels takes the share of light the pattern lets through.
struct ShadowMask
{
    struct Level
    {
        int width = 0;
        int height = 0;
        std::vector<std::uint8_t> transmit;
    };

    std::vector<Level> levels;
};

// Builds a mask from an image's alpha (row by row, 'alpha' bytes) and the alpha test's reference
// (a fragment draws when its alpha is at least it, 0..1). False for an empty image.
bool BuildShadowMask(int width, int height, const std::vector<std::uint8_t> & alpha, float reference, ShadowMask & mask);

// A shadow caster: a triangle, and for an alpha-tested one its UVs (repeating) and its mask.
struct Occluder
{
    std::array<Vec3, 3> corners = {};
    std::array<std::array<float, 2>, 3> uv = {};
    int mask = -1;
};

struct LightmapScene
{
    const ProcFile * proc = nullptr;
    // Keyed by the material name as the proc spells it; an absent material is neither lit nor
    // a shadow caster.
    std::map<std::string, SurfaceShading> materials;
    // Every light the bake reads: the static ones (layer -1) and the layers' (their LightSource::layer).
    std::vector<LightSource> lights;
    std::vector<LightmapLayer> layers;
    // Shadow casters besides the area models (entity brush models placed in the world).
    std::vector<Occluder> occluders;
    // The alpha-tested materials' coverage (SurfaceShading::mask, Occluder::mask).
    std::vector<ShadowMask> masks;
};

// One page's texels, row by row: the intensity over the chart's exposure, 128 = 1.0.
struct LightmapPage
{
    int size = 0;
    std::vector<std::uint8_t> texels;
};

struct LightmapStats
{
    std::size_t litSurfaces = 0;
    std::size_t vertexLitSurfaces = 0;
    std::size_t charts = 0;
    // Charts baked to a single value (small, unlit or flat), drawn from a 3x3 block.
    std::size_t pointCharts = 0;
    std::size_t scaledCharts = 0;
    std::size_t texels = 0;
    std::size_t pages = 0;
    std::size_t occluders = 0;
    // Occluders an alpha test's mask filters, and the ray hits on them that let some light through.
    std::size_t maskedOccluders = 0;
    std::size_t maskedHits = 0;
    // Lights whose projected image is patterned; charts baked again at the pattern luxel, and the texels they
    // added.
    std::size_t patternedLights = 0;
    std::size_t patternCharts = 0;
    std::size_t patternTexels = 0;
    std::size_t rays = 0;
    // Texels or vertex colours the exposure range clipped.
    std::size_t clippedTexels = 0;
    // Lights per lit surface (the ones whose volume and area flood reach it).
    std::size_t surfaceLights = 0;
    std::size_t maxSurfaceLights = 0;
    float maxIntensity = 0.0f;
    // Chroma subdivision: the triangles it tested and those it found needing a split, the triangles
    // and vertices it added (with the neighbours split alike across a shared edge), and its rays.
    std::size_t chromaTested = 0;
    std::size_t chromaSplit = 0;
    std::size_t chromaTriangles = 0;
    std::size_t chromaVertices = 0;
    std::size_t chromaRays = 0;
    // Texels inside the lightmapped triangles bright enough to have a colour, and those whose rebuilt
    // light (intensity times the interpolated chroma) misses the true one by more than 10%.
    std::size_t litTexels = 0;
    std::size_t offColorTexels = 0;
    // The layers: charts (copies of base charts a layer's light reaches), their texels and pages
    // (after the base pages), and per layer the surfaces and triangles it lights.
    std::size_t layerCharts = 0;
    std::size_t layerTexels = 0;
    std::size_t layerPages = 0;
    struct Layer
    {
        std::size_t charts = 0;
        std::size_t texels = 0;
        std::size_t surfaces = 0;
        std::size_t triangles = 0;
    };
    std::vector<Layer> layers;
    // The probes, their layer shares and rays; the floor cells left out as outside their area (in
    // solid or another area), and the areas left with none (lit by their grid's fallback).
    std::size_t probes = 0;
    std::size_t probeShares = 0;
    std::size_t probeRays = 0;
    std::size_t probeCellsOutside = 0;
    std::size_t probeEmptyAreas = 0;
    // The probes kept under the open sky.
    std::size_t probeOutdoor = 0;
    // Floor cells under the open sky left out between the outdoor stride's.
    std::size_t probeOutdoorSkipped = 0;
};

// Bakes every area model of the scene's proc: 'lighting' gets one entry per area surface (lit or
// not), 'pages' the Light8 pages its triangles name, the layers' after the static light's. With
// chroma subdivision, its surfaces hold the subdivided triangles, which replace the proc's. With a
// probe spacing, 'lighting.probes' gets a probe grid per area.
bool BakeLightmaps(const LightmapScene & scene, const LightmapPolicy & policy, WorldLighting & lighting, std::vector<LightmapPage> & pages,
                   LightmapStats & stats, std::string & error);

} // namespace assets
