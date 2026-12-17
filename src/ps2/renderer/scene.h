// ================================================================================================
// File: scene.h
// Brief: Draw id's views on the PS2. id's portal flow (FindViewLightsAndEntities) lists what a
// view can see; RenderView sends the world areas it reached through the VU1 world pass, in place
// of id's light, model and draw-surface passes (RENDERING_ARCHITECTURE.md 5.2, 5.3).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"

// Included by id's frontend, which has no tamtypes.h.
#include <cstdint>

struct viewDef_t;
class idRenderWorld;

namespace ps2::renderer::scene
{

// The frame arena id's frontend allocates views from (R_InitFrameData), for visible
// presentation only; Shutdown releases it.
PS2_COLD_FUNC void Init();
PS2_COLD_FUNC void Shutdown();
bool IsInitialized();

// Resets the frame arena: once per renderer frame, before any view.
void BeginFrame();

// Draws one view into the open renderer frame; R_RenderView calls it after the portal flow.
void RenderView(const viewDef_t & view);

struct Stats
{
    std::uint32_t views      = 0;  // views drawn since Init
    std::uint32_t frame      = 0;  // the renderer frame count once the last view's frame is presented
    int           area       = -1; // the area the last view started in, -1 outside the world
    std::uint32_t entities   = 0;  // view entities the portal flow listed for the last view
    std::uint32_t areas      = 0;  // world areas the last view drew
    std::uint32_t batches    = 0;  // world batches the last view drew
    std::uint32_t rigid      = 0;  // the game's rigid entities the last view drew (world.h's BindEntity)
    std::uint32_t moved      = 0;  // ...and those of them away from their rest pose
    std::uint32_t guis       = 0;  // in-world GUIs the last view redrew (world.h's CollectGuis)
    std::uint32_t arenaBytes = 0;  // the frame arena's largest use in one frame
    float         eye[3]     = {}; // the last view's origin
    float         forward[3] = {}; // and the axis it looks down
    float         fovX       = 0.0f;
    float         fovY       = 0.0f;
    // The last player view's mirror (OFFSCREEN_RENDERING.md, OS1): its reflection drawn first (1) or
    // not, the mirrors facing it in its drawn areas, the reflection's rectangle (GS pixels, x0 y0 x1 y1),
    // its areas and batches, and the material.
    std::uint32_t mirror        = 0;
    std::uint32_t mirrorsSeen   = 0;
    int           mirrorRect[4] = {};
    std::uint32_t mirrorAreas   = 0;
    std::uint32_t mirrorBatches = 0;
    const char *  mirrorName    = nullptr;
};

const Stats & GetStats();

// The decals a render world's entities hold (built when their entity was last seen), for the world
// viewer's report: their count, geometry, total area and world-space bounds.
struct DecalStats
{
    std::uint32_t entities  = 0; // entities holding at least one decal
    std::uint32_t decals    = 0;
    std::uint32_t vertices  = 0;
    std::uint32_t triangles = 0; // without the degenerate ones padding each index list
    float         area      = 0.0f;
    float         boundsMin[3] = {};
    float         boundsMax[3] = {};
};

PS2_COLD_FUNC DecalStats MeasureDecals(const idRenderWorld & world);

// Logs the rigid entities the last pass over 'world''s cooked world drew, for a capture's reference:
// a RIGID line with their records, and a RIGIDPOSE line for each one moved with its transform from
// its rest pose (rows of a 4x3 matrix, row vectors). Nothing for a world the game does not own.
PS2_COLD_FUNC void LogRigidEntities(const idRenderWorld & world, const char * capture);

// Logs the switchable lights' layers of the last pass over 'world''s cooked world, for a capture's
// reference: a LAYERS line with the batches the layer phase drew and each lit layer's level (in
// world::kLayerSteps). Nothing before the game binds a light.
PS2_COLD_FUNC void LogLayers(const idRenderWorld & world, const char * capture);

// Logs an AMBIENT line: the probe light an entity at 'point' takes (world::AmbientLight), its area and
// how it found it.
PS2_COLD_FUNC void LogAmbient(const idRenderWorld & world, const float (&point)[3]);

// Logs the in-world GUIs the last pass over 'world''s cooked world drew, for a capture: a GUIS line
// with the GUIs redrawn, their batches, the draws left out and the frame's packet bytes.
PS2_COLD_FUNC void LogGuis(const idRenderWorld & world, const char * capture);

// Logs the last pass's GUI candidates left out by reason (GUISKIPS); nothing without the game's GUIs.
PS2_COLD_FUNC void LogGuiSkips(const idRenderWorld & world);

// Logs where every bound GUI of 'world' lies (world::LogGuiPlaces); nothing without the game's GUIs.
PS2_COLD_FUNC void LogGuiPlaces(const idRenderWorld & world);

#if PS2_D3BFG_DEBUG
// The projector's debug light: on, every view projects 'material' (a projected light's material) from
// the eye along the view, in id's flashlight frustum (weapon_flashlight_new: 1,280 units ahead, 640 up
// and right) with its default falloff, in 'count' projector slots (1 to world::kMaxProjectors: the same
// light drawn in that many phases, to measure what a light costs); off (null) leaves the projector to
// the game.
PS2_COLD_FUNC void SetEyeProjector(const char * material, unsigned count = 1);
// Keeps the eye light where the next view's camera is, until SetEyeProjector (ps2_world projector hold).
PS2_COLD_FUNC void HoldEyeProjector();

// Logs every light def of 'world' the projector could draw (PROJLIGHT: not baked, its shader one of the
// level's projector materials): shader, whether a point light, origin, the views it is allowed in and
// suppressed from, and whether this view's portal flow reached it.
PS2_COLD_FUNC void LogProjectedLights(const idRenderWorld & world);

// The game's projector lights (ApplyProjectors) on (the default) or off, for A/B captures.
PS2_COLD_FUNC void SetDynamicLights(bool on);

// OS0's second view (OFFSCREEN_RENDERING.md): with 'on', every player view first draws the camera at
// 'eye' (yaw and pitch in degrees, as id's angles) into the rectangle x0..x1, y0..y1 of the frame
// (pixels, inclusive), through its own portal flow; off draws the player's view alone.
PS2_COLD_FUNC void SetDebugSubview(bool on, const float (&eye)[3], float yaw, float pitch, const int (&rect)[4]);

// Draws a mirror's reflection over the player's view (on) instead of under it, to see it alone.
PS2_COLD_FUNC void SetDebugMirrorOver(bool on);
#endif // PS2_D3BFG_DEBUG

} // namespace ps2::renderer::scene
