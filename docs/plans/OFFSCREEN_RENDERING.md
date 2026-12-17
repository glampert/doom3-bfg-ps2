# Offscreen rendering: mirrors, screen copies and full-screen effects (VX4)

The plan for the views and screen reads id's renderer makes besides the player's view: what retail data
needs, how the PS2 draws each, in what order, and how each step is tested. It replaces the subview
paragraphs of [RENDERING_ARCHITECTURE.md](RENDERING_ARCHITECTURE.md) 13.3, whose counts (6 mirrors, 3
remote cameras) came from the material files, not from what the levels use.

## 1. What retail data needs

id's renderer makes three kinds of offscreen draw. Surveyed on 2026-12-15 over the BFG material files and
mars_city1's cook:

| Kind | id's mechanism | Retail users | mars_city1 |
|---|---|---|---|
| **Mirror** | A surface whose material says `mirror` (sort `SS_SUBVIEW`): `R_GenerateSurfaceSubview` renders the view reflected through its plane **straight into the frame buffer**, scissored to the surface's screen rectangle, before the main view; the surface's own stage then blends over it | washroom mirrors | one: `textures/washroom/mirror`, a quad in area 23 (section 1), its stage a multiply (`gl_dst_color, gl_zero`) |
| **Remote camera, mirror or X-ray texture** | `remoteRenderMap`, `mirrorRenderMap`, `xrayRenderMap` stages: a view rendered into a cropped viewport, then copied into an image | **none**: only id's test materials (`aaduffytest.mtr`, `shaderdemo.mtr`) use them. The security monitors are GUIs | none |
| **Screen copy** (`_currentRender`) | `CaptureRenderToImage` copies the frame so far into an image; a stage samples it through a fragment program (`heatHaze.vfp`) | glass panes' haze, heat-haze particle stages, the BFG and soul cube effects, and the game's full-screen effects (`PlayerView.cpp`: berserk, hell time, influence, the portal sky's capture) | glass (`glass1`, `glass2`, on the D3EQ's panes, haze scroll `time * 0`: static), the hot grate's shimmer and the rocket explosion's ring (particle stages) |

Two more items are related but not offscreen draws, and stay separate in [TODO.md](../TODO.md):
- **The portal sky** (the hangar, section 2): the plan already draws it as the cooked sky box (13.3).
- **Video materials** (five GUIs, two world materials): still frames or flipbooks from the UI cook's decode.

So for mars_city1 the work is **one mirror** and **the screen copy**. Remote cameras are dropped from scope:
no level uses them. If one ever does, the mirror step's second view is the hard part, and a render target in
VRAM is a small addition to it.

## 2. What the PS2 already has

- **A second view is a second world pass.** `scene::RenderView` turns id's portal-flowed `viewDef_t` into one
  `world::BeginPass`/`DrawArea`/`EndPass`. Nothing in `world_lm` or `model_skin` depends on which view it is:
  the view-projection, the window transform and the scissor are frame constants and GS registers.
- **No back-face culling on the GS or in the VU programs**, so a mirrored view's flipped winding needs nothing.
- **id's subview code is built** (`tr_frontend_subview.cpp`, in the campaign group), but it walks `drawSurf_t`
  arrays the PS2 never builds. Its math is what the PS2 needs: `R_MirrorViewBySurface` (the mirrored axis and
  origin, `viewID` 0 so the player's body shows and the view weapon does not, the clip plane) and the scissor
  from `R_PreciseCullSurface`.
- **Depth-only surfaces exist**: the sky's surfaces draw into depth alone before the other batches (`ATST
  NEVER`, `AFAIL ZB_ONLY`), which is what a mirror's surface needs.
- **The GS can draw into and read any VRAM block**, and the chain runs in order, so a copy lands before a draw
  that reads it with no fence (the mid-pass eviction relies on this already).

## 3. Mirrors (OS1)

id draws the reflection into the frame buffer under the mirror and multiplies the mirror's texture over it.
The PS2 does the same:

1. **Cook.** The world cook records each mirror surface in the D3WD (a new table, a version bump): its plane,
   its winding (mars_city1's is 4 points), its area, and its material. The mirror's material cooks a multiply
   pass for its stage, as other multiply stages do, and is flagged as a mirror instead of "a mirror: skipped".
2. **Choose.** Each view, the scene takes the mirrors in the drawn areas whose plane faces the eye, projects
   their windings to the screen and clips them to the area's scissor, as `R_PreciseCullSurface` does. It keeps
   **one mirror a frame**: the one covering the most pixels, if it covers at least a minimum (to be measured,
   about 1 % of the screen). `ps2_subviews 0` (a cvar) turns mirrors off.
3. **The mirrored view.** A `viewDef_t` built as `R_MirrorViewBySurface` builds it (axis and origin reflected
   through the plane, `viewID` 0, the mirror's area as the start), its scissor the mirror's rectangle. It runs
   the same portal flow the main view runs, so only areas seen through the mirror's rectangle are visited.
4. **Draw order in the frame.**
   - After the frame's clear: **the mirrored view** as a world pass, with the GS SCISSOR registers of both
     contexts set to the mirror's rectangle and restored after. Models draw as usual (the player's body, since
     `viewID` is 0). Projector lights are left out of the mirrored view at first.
   - **Depth reset** in the rectangle: one sprite that writes far depth and no colour (FBMSK all), so the main
     view's depth tests start from a clear buffer there.
   - **The main view**, with the mirror's batches drawn into depth alone before the other batches, as sky
     surfaces are. Walls behind the mirror then fail the depth test and leave the reflection.
   - **The mirror's multiply pass** in the multiply phase, which darkens the reflection by the mirror's image.
5. **No clip plane.** id clips the mirrored view at the mirror's plane with a user clip plane; the GS and the
   VU programs have none. The portal flow keeps most of what lies behind the mirror out, and the scene drops
   batches and models wholly on the wrong side of the plane (their boxes against it, as the projector culls).
   What straddles the plane shows through. An oblique near plane is ruled out: it changes clip z, which
   VU1's clipping relies on (the depth hack's lesson in [gs-renderer.md](../../.claude/rules/gs-renderer.md)).
6. **Cost.** A second world pass over the mirrored areas: EE view build, VU1 and the GS within the rectangle.
   The scissor saves only pixel work; VU1 still transforms every batch of the visited areas. Measured with the
   frame log on a walk past the washroom mirror, mirror on and off. The two passes share the frame's texture
   arena and packet streaming: the texture plan `BeginPass` builds must cover both, or the second pass's textures evict the
   first's mid-frame.

**Test:** a scripted session in section 1 at the washroom mirror, captures with mirrors on and off, the
mirrored view's capture held to `world_reference.py` at the reflected camera inside the rectangle (it renders
any camera; the rectangle and the mirror's multiply are new to it), and the cost on the frame log. The map
gates must stay as they are (no mirror in section 0).

### As built (OS0 and OS1, 2026-12-15)

**OS0, a second view in a frame.** `scene::DrawSubview` copies the player's `viewDef_t`, moves it to the
subview's camera (`viewID` 0, `isSubview`), sets id's scissor to the rectangle (y counted up from the bottom),
and calls id's `R_RenderView`, whose portal flow then reaches `scene::RenderView` as any view's does. Its
pass draws inside the rectangle (`world::SetPassScissor`: both contexts' SCISSOR from `BeginPass` to
`EndPass`), and the rectangle's depth goes back to far (`gs::ClearDepthRect`). What one pass per frame had
assumed:
- **Model transforms** restarted at 0 each pass, so a second pass rewrote the colour blocks the first had
  REF'd: they now count on across a frame's passes (reset with the frame's packets).
- **Texture state blocks** were stamped with a counter that steps per pass, so a second pass rewrote in place
  a block the first had REF'd when its texture moved, and reused the first pass's moved blocks; so did the GUI
  pass pool. They are stamped with a chain serial (`Textures::chain`), which steps when
  `renderer::FrameCount` changes and never repeats (a display mode change sets that count back to 0).
- **Projector lights** were picked by `light->viewCount == tr.viewCount`, which a view drawn inside another
  moves on: they come from the view's own `viewLights` list now.
Packets (models', sprites', decals', particles', GUIs'), streaming and evictions already worked per frame or in
chain order. Debug `ps2_world subview X Y Z YAW PITCH X0 Y0 X1 Y1` draws a camera into a rectangle over the
player's view: in the map viewer the corridor drawn into the `east` view's corner matched the same camera
drawn whole pixel for pixel, and `off` left no trace (`docs/images/renderer-subview-os0-ntsc.png`).

**OS1, the mirror.** It departs from section 3 in three places:
- **No cook table.** The runtime finds mirrors as it builds the area models from the cooked world's CPU copy
  (`AddMirror` in `world_map.cpp`: a surface whose material id sorts `SS_SUBVIEW`), up to `kMaxMirrors` (4)
  a level, each with its plane, corners, area and material. mars_city1 has one, a quad in area 23. The cook's
  only change is that a mirror's stage plans as any multiply (split by channel: three passes).
- **The clip plane is an oblique near plane.** Batches cannot be culled at the plane: the washroom's wall,
  ceiling and trim materials are each one batch round the room, 15 of area 23's batches straddle the mirror's
  plane and the wall behind the mirror covered the whole reflection. `scene::ViewProjection` replaces a mirror
  view's z column with W - s C (C the plane in eye space, the near plane being z/w = +1, w - z >= 0 inside;
  s puts the far plane through the far frustum corner furthest along C), so VU1's own near clipping cuts at the
  mirror. Its trap: VU1's CLIP judges x, y and z against |w|, and under this row a vertex behind the eye and
  behind the mirror passes as inside when s |C.p| <= 2 |w|; the wall behind the mirror does. The subview's
  guard band is narrowed to the screen and a tenth (`clipScale` 4096 / (1.1 x width), and height), which
  flags such vertices: they lie far to the side, the mirror's room never lies in the reflected eye's backward
  cone (it points into the space behind the mirror's wall), and their triangles reach the clipper, which keeps
  w's sign. Batches, entities and models wholly behind the reflected eye are left out (`SetPassEyePlane`), the
  plan and the draw alike. An earlier version left out everything not wholly in front of the eye: at an angle
  that dropped the room's walls.
- **The mirror's depth** is written with the sky's before the view's other batches (`DrawAreaSky`), only when
  the reflection drew (`SetPassMirror`); otherwise the mirror's multiply darkens the wall behind it, as before.
  A subview leaves its mirrors out (seen from behind their plane, their depth would cover the reflection).

Each player view takes the mirror facing it in a drawn area with the largest screen rectangle (its corners'
bounds within the area's portal scissor, or the scissor whole when a corner is behind the eye), if it covers
2,000 pixels or more; `ps2_subviews 0` turns them off. A mirror's view draws no projected lights, sky box,
GUIs, decals, particles, entity quads or translucent model surfaces (their quads have no box to test), and
no moved rigid entity.

Seen in the washroom (PCSX2, debug 128 MB, section 1, `docs/images/renderer-mirror-os1-washroom-ntsc.png`:
off, on, at an angle, close, steep, near): the room reflected with the player's body, the doorway and a
character, no stray triangles. Facing the mirror, the reflection drawn over the view (debug `ps2_world subview
over`) matches the exact reflected camera drawn plainly with its near plane at the mirror, flipped, on 99.88 %
of its pixels within 8 levels (one pixel's shift for the flip about pixel 319.5). Cost in that view (debug
build): the view's 244 batches drawn again (+246), +6,300 vertices, +47 KB of chain and +3.5 ms of EE view time
a frame; the frame stays at two fields.

### As built: the flashlight in a mirror (2026-12-17)

A mirror's view draws no projected light, so the player's flashlight did not show in it at all. Now each projected
(not point) light the player's view would draw (not baked, a projector material, shown in the mirror's view ID 0:
the flashlight's world light, which the player's own view suppresses) gets a glow in the mirror's pass: a square
of the cook's `_ps2/lightglow` (an additive generated radial image, `_ps2lightglow`, times the vertex colour), 12
units to each side, facing the mirror's camera, 6 units toward it, in the decals' buffer with their depth nudge.
Its colour is the light's (`shaderParms`) times the cosine between the light's direction and the way to the camera,
to the fourth power; none under 0.05, at most 4 a view (`CollectModels`, `AddDecalQuad`, which the blob shadow
now shares). The `MODELS` line counts them (`light_glows=`, the frame's mirror view's); `ps2_models lightglows
on|off` turns them off for an A/B. Seen in the washroom (`docs/images/renderer-mirror-flashlight-glow-ntsc.png`,
without and with): the flashlight on the reflected player's shoulder, 1,327 pixels brighter. The reflected room
stays as dark as before: lighting it with the flashlight would mean projector phases in the mirror's pass too.

## 4. Screen copies and heat haze (OS2)

`_currentRender` is the frame drawn so far. On the PS2 it becomes a bounded copy:

1. **The copy.** Before the first stage that reads it, the region of the frame under the surfaces that read it
   (the union of their screen rectangles, clamped to at most 256 x 128 texels) is drawn as a sprite into a
   scratch texture at half resolution, bilinear: 64 KB as PSMCT32, 32 KB as PSMCT16. It takes its blocks
   from the texture arena's top while a frame needs it and gives them back after, as pass textures do. The
   chain's order makes the copy land before the reads; the copy waits for the draws before it (FLUSH).
2. **The distortion.** id's `heatHaze.vfp` offsets each pixel's read by a normal map scrolled over time. The
   GS has no dependent read, so the PS2 offsets per vertex: each haze quad's corners read the copy at their
   own screen position plus an offset that moves with time (a sine of the corner's position and time, scaled
   by the stage's magnitude). Particle quads are small and many, so a per-corner wobble reads as shimmer.
3. **Cook.** A `heatHaze` stage becomes a pass of a new kind (a screen read) carrying its magnitude and scroll
   expressions; today it is left out by name.
4. **What draws it.** The heat-haze particle stages (the hot grate, the rocket explosion's ring). **Glass
   panes' haze stays out**: their scroll is `time * 0`, a still distortion that per-vertex offsets on a
   two-triangle pane cannot show; their masked reflection (VX3) stays as it is.

**Test:** the hot grate (Marine Command Access) captured with the haze on and off at stopped time, the copy's
cost on the frame log, PAL's arena checked for the extra blocks (it already loads textures mid-frame).

## 5. Full-screen effects (OS3, when a level needs them)

`PlayerView.cpp`'s full-screen effects (berserk, hell time, the influence and BFG visions) read
`_currentRender` over the whole screen. With OS2's copy at the whole screen (half resolution), each effect's
material draws as a screen quad. None shows in mars_city1, so this waits for a level that has one, and for
VX2's lesson: check what PC BFG really shows first.

## 6. What it does not need

- **No VU1 program changes.** The mirrored view uses `world_lm` and `model_skin` as they are; the haze's
  offsets are computed on the EE into list packets, as particles are. VU1's 66 free instructions stay free.
- **No render target for mirrors**: the reflection is drawn in place. Only the screen copy takes VRAM.

## 7. Steps

| Step | Work | Acceptance |
|---|---|---|
| **OS0** (done) | Checks before code: a second view through the PS2's portal flow and `scene::RenderView` in one frame (frame arena, streaming, the texture plan, the frame log's per-view counters); the GS SCISSOR per context in the world pass; the player's body mesh in mars_city1's cook (`spplayer`, `player` head are cooked) | A debug `ps2_world subview` that draws any second camera into a rectangle of the frame, captured |
| **OS1** (done) | Mirrors (section 3) | Washroom mirror captures and reference; frame-log cost; debug world and map gates |
| **OS2** | Screen copy and particle heat haze (section 4) | Hot grate captures; copy cost; PAL arena; gates |
| **OS3** | Full-screen effects (section 5) | When a level has one |

## 8. Risks

- **Two world passes a frame** are new: texture residency, streamed packets and the per-pass state (`s_passCount`,
  the plan, the eviction's next-use links) were written for one. OS0 exists to find what breaks before OS1
  depends on it.
- **Frame time.** A mirror in view could double the view's cost. The one-mirror cap, the minimum size and the
  cvar are the levers; a console run prices it.
- **What straddles the mirror's plane** shows in the reflection without a clip plane. The washroom's layout
  will tell whether it matters.
- **PAL's texture arena** is already over-full; the screen copy uses PSMCT16 there if 32-bit does not fit.

## 9. Decisions to confirm

1. Remote cameras dropped (no retail level uses them).
2. Glass panes' heat haze left out (a still distortion the PS2 cannot show per vertex).
3. One mirror a frame, drawn in place at full resolution.
4. Order: OS0, then OS1 (mirrors), then OS2 (heat haze); OS3 waits for a level that needs it.
