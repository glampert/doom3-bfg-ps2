# Rendering architecture plan: Doom 3 BFG on the PlayStation 2

Opened **2026-11-02**. This is the design and implementation plan for the 3D renderer: the
frame pipeline, the VU1 microprogram suite, the seam into id's renderer, lighting, shadows,
materials, skinning, the asset re-export and the budgets. It supersedes the renderer rows
of [IMPLEMENTATION_PLAN.md §8](IMPLEMENTATION_PLAN.md#8-renderer-adaptation) and
continues from the accepted 2D work in [RENDERER_2D_PLAN.md](RENDERER_2D_PLAN.md).
Each section states what is verified (source, manual, retail data) and what is a design decision
or an estimate; "As built" paragraphs record what the port implements, with dates. Pending work is
in [TODO.md](../TODO.md); section 19 names the milestones (R0 to R9) its items refer to.

The evidence behind this plan was gathered on 2026-11-02 from id's source in `src/neo`,
the retail data in `gamedata/d3_bfg`, the GS/EE/VU manuals
(`~/Repos/GitHub/PS2Docs/markdown`), the `quake2-ps2` reference and the Black and
TimeSplitters Future Perfect reverse-engineering notes. Retail numbers quoted below were
measured on the extracted `mars_city1` and `alphalabs1` containers and on all 60 map
containers where stated.

Contents:

1. [Goals and constraints](#1-goals-and-constraints)
2. [What the reference games teach](#2-what-the-reference-games-teach)
3. [Hardware facts that shape the design](#3-hardware-facts-that-shape-the-design)
4. [Frame architecture](#4-frame-architecture)
5. [The seam into id's renderer](#5-the-seam-into-ids-renderer)
6. [Scene data on the PS2](#6-scene-data-on-the-ps2)
7. [VU1 microprograms and their manager](#7-vu1-microprograms-and-their-manager)
8. [Lighting](#8-lighting)
9. [Shadows](#9-shadows)
10. [Materials, normal maps and textures](#10-materials-normal-maps-and-textures)
11. [Animation and skinning](#11-animation-and-skinning)
12. [VU0 and the scratchpad](#12-vu0-and-the-scratchpad)
13. [Particles, decals, GUIs, subviews, fog and post-processing](#13-particles-decals-guis-subviews-fog-and-post-processing)
14. [The UI on PATH1](#14-the-ui-on-path1)
15. [Asset re-export pipeline](#15-asset-re-export-pipeline)
16. [Memory budgets](#16-memory-budgets)
17. [Performance budget and measurement](#17-performance-budget-and-measurement)
18. [Code design](#18-code-design)
19. [Milestones and acceptance gates](#19-milestones-and-acceptance-gates)
20. [Decision log, risks and open questions](#20-decision-log-risks-and-open-questions)
21. [References](#21-references)

---

## 1. Goals and constraints

**Goal.** Doom 3 BFG's single-player campaign fully playable on the PS2 at 30 fps NTSC
(two 59.94 Hz fields per frame) and 25 fps PAL (two 50 Hz fields), preserving the
original look as closely as the hardware allows: the dark, hard-lit rooms, the
projected light patterns, the specular sheen on metal, animated monsters with moving
shadows, and the in-game interfaces.

**Hard constraints.**

| Resource | Size | Where it bites |
| --- | --- | --- |
| EE RAM | 32 MiB, first MiB kernel | About 10 to 11 MB remain after the retail declarations and scripts boot ([memory-budget.md](../../.claude/rules/memory-budget.md)). Everything below must stream per area. |
| GS local memory | 4 MiB, 512 pages of 8 KiB | Frame buffers, Z, textures, lightmaps, CLUTs and a shadow scratch share it. |
| VU1 | 16 KiB micro memory (2,048 instructions), 16 KiB data (1,024 qwords) | Bounds vertices per batch and the number of resident programs. |
| VU0 | 4 KiB micro, 4 KiB data | Macro-mode matrix math; micro mode is optional. |
| Scratchpad | 16 KiB, DMA to and from main RAM and VU memory | The display-list build buffer. |
| GS fill | 16 pixels per cycle untextured, 8 textured, at 150 MHz | 40 M textured pixels per 30 fps frame, 174 full 512x448 layers at peak. Fill is not the first limit; passes and page breaks are. |
| GS blend | `(A - B) * C + D` with `C` a scalar alpha | No colour x colour. Lightmap, bump and light-texture modulation need alpha, vertex colour or channel passes. |
| GS depth test | NEVER, ALWAYS, GEQUAL, GREATER | No EQUAL; no stencil buffer; no face culling. |

**Principles.**

1. **The EE never touches a vertex at draw time.** Cooked geometry is DMA'd as the asset
   pipeline wrote it (Black §5, TimeSplitters chapter 06). The EE's per-frame work is per
   batch: visibility, light binding, state, tags. This is the only way the 30 fps target
   survives Doom's triangle counts (section 17).
2. **Every asset is re-exported** into GS/VU-ready formats by the host tools, with
   validation on load. The retail BIMAGE, BMD5MESH, BMD5ANIM and BPROC formats are inputs
   to the cook, never runtime formats.
3. **Keep id's world database and visibility; replace everything from "what to draw" down.**
   Section 5 fixes the seam at the end of portal flow (`FindViewLightsAndEntities`).
4. **Bake what is static, compute what moves.** World lighting and static shadows are baked
   offline into lightmaps with switchable layers; entities, projectiles, the flashlight and
   moving lights are lit per vertex on VU1.
5. **Measure before committing to a fidelity feature.** PCSX2 models neither GS cost nor the
   EE cache ([performance.md](../../.claude/rules/performance.md)). Every stretch rung below
   has a PCSX2 functional gate and a hardware timing gate.

**Out of scope.** Multiplayer, stereo rendering, the BFG resolution scaler and post-process
copy, demo recording, the editor and all developer visualisation in release builds. Classic
Doom is removed. Expansion campaigns inherit whatever works.

---

## 2. What the reference games teach

| Topic | Black (2006, Criterion) | TimeSplitters FP (2005, Free Radical) | quake2-ps2 (this author) | Adopted here |
| --- | --- | --- | --- | --- |
| Display list | Built in **scratchpad**, drained to a triple-buffered main-RAM chain by `fromSPR` DMA in 8 KiB bursts; CNT/CALL/REF tags with VIF codes in the tag (TTE) | Two frame lists in main RAM, 16 chains per frame, gfx thread sends them; GS `SIGNAL` ends each chain | One 768 KiB chain per frame in main RAM, FINISH fence, one frame of latency | Black's SPR builder (section 12), TimeSplitters' per-frame chain split for mid-frame fences, quake2's FINISH fence model |
| Geometry on disc | Ready-to-DMA VIF packets: `STCYCL` + `UNPACK` per attribute stream, `ITOP` count, `MSCNT`; 16-bit positions with a per-batch offset smuggled into `w` lanes; strips with the ADC bit | Chunk packets with the GIF tag unpacked to qword 0; EE adds matrices, lights and flags in qwords 1 to 7 | 32-byte `DrawVertex` REF'd in place from the loader memory | Black's packet shape; TimeSplitters' per-batch header block (section 6) |
| VU1 programs | 24 hand-written programs chosen by a shader table; `MSCAL 0` init then `MSCNT` per batch; constants at the top of VU memory | Six packages, each a complete micro-memory image swapped with one `FLUSH` + REF; eight common loader routines at fixed addresses; a dispatcher jumps to the renderer through `jr` | Two resident programs, 1,912 of 2,048 instructions used | A **resident kernel plus swapped programs** (section 7): TimeSplitters' fixed common routines, Black's per-shader programs, quake2's clipper verbatim |
| Lighting | Per-vertex directional plus ambient (shader 4); lightmap and second UV for the world (shader 1); no bump mapping | Per-vertex, three directional lights plus ambient per matrix slot; prelit colours; no bump mapping | Lightmap intensity through a CLUT with `Cd x As`, chroma per vertex; four VU1 point lights | quake2's lightmap split, extended with switchable layers; per-vertex dynamic lights on VU1 (section 8) |
| Specular and detail | Gloss mask in texture alpha, additive environment pass with `(Cs - 0) x Ad + Cd`; reflective floors with a per-vertex paraboloid env map | None | None | Black's gloss pass for metal and weapons; `HIGHLIGHT2` per-vertex specular (section 10) |
| Shadows | Projected decals (program `3852379027`, `ALPHA 0x44`, no Z write) | Blob shadows as separate chunks | Planar squash shadow through the same stream | Baked static shadows, planar and blob entity shadows, a counting stencil as a stretch (section 9) |
| Skinning | Bone palette in VU memory, bone index in position `w` | 45 matrix slots per skinned package, slot index times 8 in `w` | Two-keyframe lerp on VU1 | Per-batch joint palette of 24 joints, 40 vertices, three weight kernels (section 11) |
| Textures | 4- and 8-bit, pre-swizzled, uploaded as `PSMCT16`/`PSMCT32` by prebuilt chains with relative block addresses, PATH3 interleaved with `MSKPATH3` | All `PSMT8` with a CSM1 CLUT, levels pre-swizzled for a 32-bit upload, uploaded inside the VIF1 chain with `FLUSHA; DIRECT` | PATH3 after `WaitIdle`, synchronous | A file is the texture's GS memory image (levels and CLUT), uploaded as `PSMCT32` rectangles inside the chain and relocated by adding the base (section 10.4); PATH3 interleave as an optimisation |
| Frame buffer | `PSMCT32` 640x448 interlaced, `PSMZ24` | not recorded | `PSMCT16` + `Z16`, DIMX dither | `PSMCT32` + `Z16S` at 512x448 proposed, `PSMCT16` + `Z16` kept as a profile (section 4) |

Black is the closest visual target: dark interiors, glossy metal, environment passes and a
world shader that carries two UV sets. Its disc format, where the EE only `CALL`s packets,
is the model for our cook. TimeSplitters contributes the package manager and the dispatcher
discipline. quake2-ps2 contributes code: the clipper, the window macros, the lightmap
scheme, the VU0 matrix math, the VU build rule and the checker, all listed in
[REUSE.md](../REUSE.md) once imported.

---

## 3. Hardware facts that shape the design

Verified in the manuals (GS User's Manual, GS Supplement, EE User's Manual, VU User's
Manual); section references are to those documents.

1. **Blend** `Cv = (A - B) * C >> 7 + D`; `A`, `B`, `D` are `Cs`, `Cd` or 0; `C` is `As`,
   `Ad` or `FIX` (GS §3.8.1). Blending computes RGB only: the destination alpha receives
   the source alpha as written, or OR'd with `FBA`. There is no alpha arithmetic.
2. **Destination alpha** is 8 bits in `PSMCT32`, 1 bit in `PSMCT16` (0 or 0x80 as a
   factor), constant 0x80 in `PSMCT24`. `DATE`/`DATM` test only its MSB (GS §3.7.3).
3. **Depth test** `ZTST` is NEVER, ALWAYS, GEQUAL or GREATER; `ZTE` must be 1 (GS §3.7.4).
   Z-only writes use `ATE=1, ATST=NEVER, AFAIL=ZB_ONLY`. Colour-only writes that leave
   alpha and Z use `AFAIL=RGB_ONLY` (`PSMCT32` only) or `FBMSK`.
4. **Frame and Z format groups** (GS §2.5.4): `PSMCT32/24/16S` pair with `PSMZ32/24/16S`;
   `PSMCT16` pairs only with `PSMZ16`. Any colour target sharing a Z buffer must be in its
   group, and shares its `FBW`.
5. **Texture function** MODULATE multiplies texel by Gouraud colour with 0x80 as 1.0 and
   up to 2x headroom; HIGHLIGHT and HIGHLIGHT2 add the fragment alpha as white to RGB
   (GS §3.4.9). TEXA expands `PSMCT16`/`PSMCT24` alpha; with `AEM=1` a black `PSMCT24` texel, or a
   black `PSMCT16` texel whose A bit is 0, gets alpha 0 (a black texel with A set gets `TA1`).
6. **CLUTs**: a 1 KiB on-chip buffer holds 16 `PSMCT32` palettes of 16 entries (`CSA`), or
   one of 256; `CLD` 4/5 skip reloading an unchanged `CBP`; CSM1 stores each group of 32
   entries with its two middle 8-entry blocks swapped (GS §2.7.3, §3.4.7).
7. **Page geometry**: `PSMCT32` 64x32, `PSMCT16` 64x64, `PSMT8` 128x64, `PSMT4` 128x128
   texels per 8 KiB page; the texture cache is one page (Supplement §1.4). Mip levels and
   the textures of one batch should share pages.
8. **Fill and setup** (GS §1.3, Supplement §1.3): 16 or 8 pixels per cycle; textured
   Gouraud triangle setup 4 cycles; fog +1; AA1 6 to 9 cycles; read-modify-write at least
   7 cycles, with a heavy penalty for stacking tiny sprites on the same pixels.
9. **PATH arbitration** PATH1 > PATH2 > PATH3, one idle cycle per switch; a second
   XGKICK while PATH1 is busy stalls the VU; PATH3 IMAGE can run in intermittent mode and
   is masked by `MSKPATH3` (EE §7.1).
10. **VIF UNPACK** widens S/V2/V3/V4 x 32/16/8-bit and V4-5 data for free, with sign or
    zero extension, skipping writes (`STCYCL CL > WL`), fill writes from Row/Col with the
    mask, and offset or difference addition (EE §6.3.4 to §6.3.7). The VIF is our vertex
    decompressor.
11. **Double buffering**: `BASE`/`OFFSET`, `TOPS` flips on every `MSCAL`/`MSCNT`, the
    program reads its buffer with `XTOP` and its count with `XITOP` (EE §6.3.8).
12. **VU1 timing**: FMAC 4-cycle latency, DIV and SQRT 7, RSQRT 13, EFU 11 to 54, one
    branch delay slot; the EFU is not pipelined across operations. `MPG` uploads at most
    256 instructions per tag and waits for the running program (VU §3.4, EE §6.3).
13. **DMAC**: no bus snooping (flush the D-cache or write through the scratchpad); source
    chain tags CNT, NEXT, REF, REFS, CALL (stack depth 2), RET, END; `TTE` sends the
    tag's upper 64 bits to VIF as two VIFcodes; `fromSPR` and `toSPR` move 16 KiB
    scratchpad data in bursts, also to and from VU memory (EE §5).
14. **Interlace**: `SMODE2.FFMD` selects FIELD (every other line from a full-height
    buffer) or FRAME (a half-height buffer shown on both fields); `CSR.FIELD` gives the
    parity (GS §5.2.2).
15. **No NaN or Inf** on the EE FPU or the VUs; division by zero saturates; rounding
    truncates toward zero (VU §2).

Consequences used repeatedly below: no colour x colour (lightmaps and light textures go
through alpha or vertex colour); no counting in alpha (stencil counters live in RGB of a
scratch target); no EQUAL (second passes use GEQUAL with Z writes off after a complete
first pass with bit-identical VU transforms); no culling (the VU splits front and back
faces when a pass needs them).

---

## 4. Frame architecture

### 4.1 The pipeline

```
   EE (294.9 MHz)                 DMAC / VIF1                     VU1 (16K/16K)             GS
   ────────────────────────────   ────────────────────────────    ──────────────────────    ───────────────
   game tick (frame N+1)          ┌─ chain N (built last frame) ──┐
   portal flow, light binding     │ CNT  FLUSH MSCAL ...          │  xtop/xitop
   per batch: state, lights,      │ REF  cooked vertex packet ────┼─▶ UNPACK into TOPS half
     tags into the SCRATCHPAD     │ CALL program MPG (if swap)    │  transform, light,
   8 KiB full → fromSPR DMA ──▶   │ CNT  DIRECT  GS registers ────┼────────── PATH2 ───────▶ A+D state
     main-RAM chain ring N+1      │ CNT  DIRECT  IMAGE texture ───┼────────── PATH2 ───────▶ VRAM upload
                                  │ ...                           │  clip, build GIF packet
   end of frame: END tag,         │ CNT  FLUSH DIRECT FINISH ─────┼─▶ xgkick ── PATH1 ─────▶ triangles
     wait FINISH of N,            └───────────────────────────────┘                          FINISH → CSR
     flip DISPFB to N at the next vsync,
     kick chain N+1
```

- One frame of latency: while the EE builds chain N+1 it never waits for the GS except at
  the frame boundary, where it waits for chain N's FINISH before flipping and before
  reusing N's chain ring and dynamic buffers. The dma/gs half came on 2026-11-03
  (`dma::EndFrame` kicks without waiting, `dma::Kick` waits for the previous chain before
  sending); production's Common frames run this way since 2026-11-26
  (`renderer::EndFrame(gs::PresentMode::Pipelined)`, `ps2_pipelineFrames`): the kick that sends
  N+1 first waits for N and presents it (`dma::BeforeNextSend`), so N+1 never draws into the
  buffer still on display, and a kick in the middle of a frame (a UI texture's fence) presents N
  early. The flip lands on the next vsync of either field, as an immediate present's does, so a
  frame that fits a field shows at 60/50 fps. Captures, redraws between Common frames and the test
  images present immediately.
- Two chain rings (N, N+1) of 384 KiB each in main RAM, two frame buffers in VRAM.
- **Order inside a chain:** VU program and constant uploads, texture uploads for this frame
  (section 10.5), the depth and base pass of the world, the lit passes, entities,
  translucent surfaces back to front, particles and decals, fog and blend lights, the
  in-game GUIs, then the 2D menu, HUD and console. Textures referenced by a draw are
  uploaded earlier in the same chain or are resident from earlier frames.
- **Ordering rule.** VIF1 decodes a `DIRECT` block as soon as it arrives, without waiting
  for the running microprogram, so a `DIRECT` register write is not ordered against
  geometry the previous batch has yet to `XGKICK`. Per-batch pass state therefore travels
  in the VU output packet (the 7-qword A+D block every window carries, ordered by
  `XGKICK`); texture uploads are preceded by `FLUSHA`; and a bare `DIRECT` state block is
  used only for frame-start state or after an explicit `FLUSH`, whose lost overlap section
  17.1 charges.
- **Fences.** The whole chain ends with `FLUSH` and a `DIRECT` write of `FINISH`. Mid-frame
  fences are `SIGNAL` writes through a PATH1 pass-through program (TimeSplitters) when a
  later stage needs the GS to have finished (shadow scratch resolve, framebuffer-as-texture).
  Both are polled; interrupts stay masked as today (`gs.cpp`).

### 4.2 Pacing and display

- Present every second field: the flip waits for a vsync whose `CSR.FIELD` makes the
  frame display for two fields. A late frame slips to the next pair (30 fps falls to 20 fps on NTSC),
  never to a single field, so animation timing stays even. NTSC keeps `com_engineHz` 60
  and draws every second tick; PAL runs `com_engineHz` 50 so a 40 ms frame is also two
  ticks (id's game time is derived from the latched engine Hz; gate R1 verifies that no
  gameplay code assumes 60). The even-field flip (`CSR.FIELD`) and the PAL 50 Hz policy
  (`presentation.cpp`) exist since 2026-11-03.
- Display mode stays interlaced FIELD mode with a full-height 512x448 (NTSC) or 512x512
  (PAL) buffer, as the 2D path uses today. FRAME mode with a half-height buffer is the
  fallback if flicker on thin lit edges proves worse than the resolution loss; gate R1
  captures both.
- 640 wide is the default since 2026-11-06: the user set it as the fidelity target the port
  ships with, and 512 as the fallback if the in-game texture working set does not fit (R9). 640
  costs 25% more frame-buffer VRAM and fill than 512. Two 640-wide 32-bit buffers leave too
  little texture VRAM for the retail menus, so the front end draws in the 32/16 profile (4.3) and
  a loaded map switches to the preferred profile. The menu's glyph sets are cooked for 640.
- Implemented 2026-11-05: `system::video` holds each standard's resolution table (512 and 640
  wide at the standard's lines) and the interlace mode (`Interlace::Field`, `Interlace::Frame`
  with a half-height buffer, no flicker filter and a flip on any field); `renderer::DisplayMode`
  carries resolution, interlace and frame format, and `renderer::SetDisplayMode` restarts the GS
  between frames. Live through `ps2_resolution 0|1` and `ps2_interlace field|frame`
  ([CVARS.md](../CVARS.md)); the GS gate's `display-mode-switch` and `make test-world` exercise
  both. FIELD stays the interlace default; the width default became 640 the next day.
- Future follow-up: 480p progressive output (`GRAPH_MODE_HDTV_480P`, component cables) as one
  more resolution entry: 640x480 drawn whole each frame, no interlace or flicker filter, the
  frame shown for two vsyncs. It costs 3,072,000 bytes of fixed VRAM at 32 bits (about 1.1 MB
  left for textures; about 1.84 MB fixed at 16 bits) and is judged with the 640 experiment.
  gsKit's multi-pass 1080i/720p (`gsHires.c`: one buffer in bands redrawn behind the beam
  from HSYNC interrupts) was considered on 2026-11-05 and not adopted for the world: the whole
  list replays three times per field (VU1 and setup cost six times per 30 fps frame), a late
  band corrupts the picture instead of slipping a frame, textures must stay resident across
  replays, no whole frame exists for framebuffer-as-texture effects or captures, and it needs
  16-bit colour and an interrupt-driven device.

### 4.3 Frame buffer format

Proposed default: **`PSMCT32` colour x2 + `PSMZ16S`** at 512x448.

| Format pair | Fixed VRAM NTSC | Left for textures, lightmaps, CLUTs, scratch | Gains | Costs |
| --- | --- | --- | --- | --- |
| `PSMCT32` + `Z16S` | 2,293,760 B (280 pages) | 1,900,544 B | 8-bit destination alpha: projected light textures and the flashlight in two passes, gloss masks, 8-bit shadow masks; no 5-bit banding in dark rooms | 917,504 B more VRAM than today; 2x frame-buffer bandwidth |
| `PSMCT16` + `Z16` (today) | 1,376,256 B (168 pages) | 2,818,048 B | More texture room; dither available | 1-bit alpha only: light textures and gloss become binary masks; every additive pass truncates to 5 bits |

The decision is taken at gate R1 with captures of a lit room in both formats. The device
already parameterises the split (`renderer::Config`, `gs::InitVram(begin, budget)`); both
profiles stay selectable, and the capture pixel model records which one a run used.

Implemented 2026-11-05: `gs::FrameFormat` (`Color16`, `Color32`) in the device config, and
`ps2_frameBufferBits 16|32` switching a running device between frames. The GS manual (2.5.4)
pairs a frame format only with depth formats of its group, so the 32-bit profile's depth is
`PSMZ16S`, never `PSMZ16`. A change restarts the GS rather than laying the buffers out again
under it, and costs a blank frame: PCSX2's hardware renderer otherwise kept the old-format
render targets and returned their pixels to the first readback over the new buffers. Textures
leave VRAM, keep their EE copies and upload again on their next draw; the texture range stays
the configured 2 MiB, capped by what the frame buffers leave (1,900,544 bytes NTSC, 1,572,864
PAL at 32 bits). On the vertex-coloured graybox both profiles match a reference rasterizer
exactly: the 32-bit captures to the 8-bit colour, the 16-bit ones to its five-bit store. Dark
colours shift hue in the 16-bit profile, since each channel loses up to seven levels
independently (`docs/images/renderer-world-3-room0-ntsc-x4.png`, brightened four times).

A third profile followed on 2026-11-06, when 640 wide became the default: **32/16** draws into one
`PSMCT32` buffer with `PSMZ16S` and presents a copy into one `PSMCT16S` display buffer (the depth
buffer's format group), made by textured sprites in 64-pixel columns during the vertical blank,
with the GS's ordered dither (`DTHE`, a hand-packed `DIMX`). Blending, destination alpha and every
pass stay 32-bit; only the picture on screen is 16-bit, dithered. At 640x448 it takes 2,293,760
bytes, as 512x448 at 32/32 does. The cvar names the in-game preference (`16/16`, `32/16`, `32/32`,
default `32/32`); the front end draws a `32/32` preference as `32/16`, and loading a map switches to
the preference. Captures read the draw buffer; `gs::CaptureDisplayTga` reads the display buffer.

---

## 5. The seam into id's renderer

### 5.1 What the game depends on

Measured over `src/neo/d3xp`, `framework`, `ui`, `swf`, `sound` (2026-11-02):

- `idRenderWorld` is the real contract: entity and light def lifecycle (about 117 calls),
  area and portal queries (`PointInArea`, `BoundsInAreas`, `NumPortalsInArea`, `GetPortal`,
  `SetPortalState`, `AreasAreConnected`; the sound system uses them too), traces
  (`ModelTrace`, `FastWorldTrace`, `GuiTrace`), decals and overlays, `RenderScene` (three
  game call sites plus `RenderWindow`).
- `idRenderModel`: joints and bounds (`NumJoints`, `GetJointHandle`, `Bounds`,
  `InstantiateDynamicModel`) and runtime surface building (`InitEmpty`, `AddSurface`,
  `AllocSurfaceTriangles`) for brittle fracture and similar.
- `idMaterial`: surface flags, contents, type, stage images for PDA video and the shell,
  `GetEntityGui`, sort.
- `idRenderSystem`: the 2D draw family (already served by `ps2/ui/draw.cpp`),
  `CaptureRenderToImage` (five game sites: heat haze and full-screen effects), `CropRenderSize`,
  `GetFrameCount`, the frame loop calls from `framework`; `Common_load.cpp` calls
  `GenerateAllInteractions` at every level load.
- The player view renders the **portal sky** as a second scene (`PlayerView.cpp`: the
  `portalSkyEnt` view, then `CaptureRenderToImage("_currentRender")`, then the main
  view), so `RenderScene` is re-entered once per frame on sky maps.
- `renderEntity_t.callback` (seven game sites) must still fire when an entity is visible,
  shadow-relevant or traced; decals and overlays are created lazily inside add-models.

### 5.2 The cut

```
                 id's code kept                              │          ps2::renderer (new)
  ─────────────────────────────────────────────────────────  │  ─────────────────────────────────────────
  idRenderWorldLocal: defs, areas, portals, nodes, refs,     │
    InitFromMap (areas/portals/nodes from the cooked world), │
    traces (CPU mirror geometry), decals, overlays,          │
    FindViewLightsAndEntities → viewEntity_t/viewLight_t     │
    lists with portal scissor rects                          │
  idRenderModel classes for CPU queries (bounds, joints,     │
    InstantiateDynamicModel for traces and callbacks)        │
  idMaterial parsing and register evaluation                 │
  R_RenderView:                                              │
    view/projection setup                                    │
    FindViewLightsAndEntities ──────────────────────────────▶│  scene::RenderView(viewDef)
    [R_AddLights, R_AddModels, Interaction, shadow jobs,     │    bind lights to batches, cull batches,
     R_SortDrawSurfs, vertexCache, drawSurf_t: REMOVED]      │    instantiate dynamic models (callbacks,
    R_AddInGameGuis → ps2 GUI surfaces                       │    decals, overlays on the same triggers),
    R_GenerateSubViews → bounded ps2 subviews                │    sort, build the display list
  idRenderSystemLocal: 2D calls → ui::draw (today)           │  world::, model::, light::, shadow::,
  RenderScene → FrameBegin/End → scene::RenderView           │  material::, vu::, dma::, tex::, gs::
```

- **Kept**: `RenderWorld*.cpp` (defs, areas, portals, load of portals and nodes, traces,
  decals, overlays), the model classes as CPU-query objects, `Material.cpp`, `tr_trace.cpp`,
  `tr_frontend_main.cpp` down to `FindViewLightsAndEntities`. `tr_frontend_guisurf.cpp`
  and `tr_frontend_subview.cpp` take `drawSurf_t` arrays today, so they are rewritten over
  a PS2 surface descriptor (material, `viewEntity_t`, geometry) iterating the PS2 batch
  list; their GUI redraw, precise cull and mirror/remote view math is kept.
- **Replaced**: `tr_frontend_addlights.cpp`, `tr_frontend_addmodels.cpp`, `Interaction.cpp`,
  the three shadow-volume jobs, `tr_frontend_deform.cpp` (its nine deforms become VU or EE
  generators in section 13), `GuiModel.cpp` (its surfaces are produced for the PS2 2D
  collector), `drawSurf_t`, `vertCacheHandle_t`, `idVertexCache`, the 2 x 64 MiB frame
  arena. Their units leave the campaign source list; each engine caller gets a tagged seam.
  Done 2026-11-07 for the light and model passes, `Interaction.cpp`, the shadow jobs,
  `tr_frontend_deform.cpp` and `GuiModel.cpp`; `VertexCache.cpp` was never compiled.

Symbols the kept units still need from the removed ones, and where they go:

| Symbol | Used by | Disposition |
| --- | --- | --- |
| `R_EntityDefDynamicModel`, `R_ClearEntityDefDynamicModel`, `R_IssueEntityDefCallback` | `RenderWorld.cpp` (traces, def updates) | move into a kept unit (`RenderEntity.cpp`), unchanged |
| `tr.guiModel->EmitFullScreen/Clear` in `RenderScene` | `RenderWorld.cpp` | tagged seam: the PS2 2D collector flushes instead |
| `GenerateAllInteractions`, `FreeInteractions`, `idInteraction` | `Common_load.cpp`, `RenderWorld.cpp` | tagged no-ops; interactions are cooked offline |
| `vertexCache.Alloc*`, `R_CreateStaticBuffersForTri` | `tr_trisurf.cpp`, `ModelDecal.cpp`, `ModelOverlay.cpp` | PS2 bodies that build batches or keep CPU geometry; no GPU buffers |
| `R_FrameAlloc`, `R_ClearedFrameAlloc` | `RenderWorld.cpp`, `RenderWorld_portals.cpp` | kept; `ps2` calls `R_InitFrameData` with a tagged, small size (see below) and `R_ToggleSmpFrame` once per renderer frame |
| `drawSurf_t` producers in decals/overlays | `ModelDecal.cpp`, `ModelOverlay.cpp` | keep the CPU generators, replace the surface emission |
- **`RenderScene` on the PS2**: `idRenderWorldLocal::RenderScene` keeps its entry (it
  flushes pending 2D, builds the `viewDef_t`, sets viewport and scissor) but calls
  `ps2::renderer::scene::RenderView` instead of `R_AddDrawViewCmd`. `CropRenderSize` and
  `PerformResolutionScaling` become no-ops that report full size. Implemented 2026-11-05:
  `R_RenderView` hands the view over right after `FindViewLightsAndEntities`; `RenderScene`
  skips the gui model (there is none; `scene::RenderView` flushes the PS2 2D collector) and
  `R_RenderPostProcess`; `GetCroppedViewport` reports the frame buffer and crops other than
  the full screen are an assertion.

Why this cut and not a deeper cut at `RenderScene`: the portal flow is cheap, already compiled
and tested, and it produces exactly the per-view entity and light lists with scissor
rectangles a PS2 renderer wants. A deeper cut would reimplement area linking that the sound
system and `SetPortalState` depend on, for a saving of a few hundred small frame
allocations. `R_InitFrameData` is called by `ps2` (today nothing calls it, so the first
`RenderScene` would use an uninitialised arena) with a frame size of
`sizeof(viewDef_t) + N x sizeof(viewEntity_t) + M x sizeof(viewLight_t)` plus the
`connectedAreas` array at the p99 counts of section 8.1, and with 16-byte rounding instead
of the desktop's 128-byte cache-line rounding. Implemented 2026-11-05 as one 128 KiB arena
(a view is consumed before `RenderScene` returns, so the second is unneeded) that
`scene::Init` allocates in visible mode and `scene::BeginFrame` resets once per renderer
frame; allocations are cleared with `memset`, since clearing whole cache lines would reach
a 16-byte neighbour. The graybox's views peak at 1,248 bytes.

### 5.3 What `scene::RenderView` does

```cpp
void scene::RenderView(const viewDef_t & view)
{
    // 1. Static world: for every visible area (view.renderWorld areas with a scissor),
    //    walk its cooked batches, frustum-test batch bounds, bind the dynamic lights that
    //    touch the batch (section 8.4), emit base + lightmap (+ layer) passes.
    // 2. Entities: for every viewEntity_t, instantiate the dynamic model if needed
    //    (callbacks run here as id does), pick the entity's light set, emit the model's
    //    batches through the model program (rigid or skinned).
    // 3. Shadows: planar/blob (default) or the counter stencil (stretch) per light.
    // 4. Translucent, particles, decals, fog and blend lights, in id's sort order.
    // 5. In-game GUI surfaces (R_AddInGameGuis output) and subviews, bounded.
    // Every step writes DMA tags and VIF/GIF payload into dma::DisplayList (scratchpad).
}
```

Implemented 2026-11-05 for step 1 without lights or batch frustum tests: the view entities
whose model is one of a cooked world's area models (non-empty scissor) draw that area's
batches in one world pass, with the view's clip space built from `renderView_t`.

`FindViewLightsAndEntities` only creates the `viewEntity_t`/`viewLight_t` records with their
portal scissors. `scene::RenderView` re-creates what `R_AddSingleLight` and
`R_AddSingleModel` did on top of them: light shader register evaluation and the dark-light
skip, the light scissor and depth range, `suppressLightInViewID`/`allowLightInViewID`,
the per-entity model and MVP matrices, `weaponDepthHack`/`modelDepthHack`,
`suppressSurfaceInViewID`/`allowSurfaceInViewID`, `noSelfShadow`, `noShadow`, `xrayIndex`,
`timeGroup`, skin and `customShader` remapping, and the dynamic-model cache
(`dynamicModelFrameCount == tr.frameCount`). Each is tested by the existing fixtures
before any retail map draws.

### 5.4 Model objects

Each cooked model has two faces:

- an `idRenderModel` for id's code (bounds, joints, surfaces with a CPU mirror for
  `ModelTrace`, decals, overlays and the collision fallback). The kept consumers read
  `srfTriangles_t` with `idDrawVert` (positions, UVs, joint indices and weights), so
  characters and props keep that mirror (32 B per vertex, 2 B per index); world areas keep
  a compact `s16` position and `u16` index mirror and the world decal code is adapted to it;
- a `ps2::renderer::model::Mesh`: the DMA-ready batch list (section 6), material pass
  table references and, for skinned models, the per-batch joint palettes.

The world's `_areaN` models are the same class; `FastWorldTrace` needs only the cooked
area nodes, while world decals and `ModelTrace` on world models use the compact mirror.
Implemented 2026-11-05 for the world (`ps2/renderer/world_map.cpp`): each area model is an
`idRenderModelStatic` with the area's bounds and one surface per cooked surface, whose
`srfTriangles_t` has no `verts`, points `indexes` into the D3WD (`referencedIndexes`, so
freeing the model leaves them) and carries the s16 positions with their offset and scale
in three tagged fields. `R_LocalTrace` decodes them in a scalar branch; `Trace` and
`ModelTrace` over world areas go through it. World decals followed on 2026-11-07:
`idRenderModelDecal::CreateDecal` culls and clips the decoded s16 positions
(`R_CompactPosition`, shared with the traces) and reads the borrowed indexes directly, and
`scene::RenderView` builds the pending decals of each visible entity, which the replaced model
pass did; the decals are not drawn yet (13.2).

---

## 6. Scene data on the PS2

### 6.1 Batches

A batch is the unit of VU1 work: one material, one program, at most `N` unique vertices
whose input half fits the VU1 double buffer (88, 68 or 40 by layout, section 7.2). The
cooked file holds, per batch, a raw VIF packet (VIFcodes and UNPACK data, qword padded
with NOP) exactly as the VIF consumes it, REF'd from the display list:

```
batch packet (REF'd from the display list, never copied by the EE)
  STCYCL cl=1 wl=1
  UNPACK V4-32 num=2  addr=0 +TOPS         ; qw0: pos offset xyz | index qwords ; qw1: pos scale, uv scale, uv offset st
  UNPACK V4-16 num=I/4 addr=2 +TOPS        ; strip index stream, four u16 entries per qword (vertex qword offset | ADC)
  STCYCL cl=S wl=1                         ; vertex stride S qwords (3 for lightmapped world)
  UNPACK V4-16 num=N  addr=2+I/4   +TOPS   ; position xyz (s16) + w: ADC flag 0x8000 (plain strips only)
  UNPACK V4-16 num=N  addr=3+I/4   +TOPS   ; uv0 (4.12) and lightmap uv (4.12)
  UNPACK V4-8  num=N  addr=4+I/4   +TOPS   ; rgba chroma (0x80 = 1.0)
  [UNPACK V3-8 num=N addr=5+I/4 +TOPS]     ; normal (lit variants)
  [UNPACK V4-8 ... joint indices, weights] ; skinned variants (no index stream, plain strips)
  ITOP N                                   ; count for xitop; the next tag's VIFcode MSCALs the program
```

Vertex layouts (bytes per vertex in the packet, qwords in VU memory):

| Layout | Streams | Bytes | VU qw | Used by |
| --- | --- | --- | --- | --- |
| **WA** world lightmapped | pos s16x4, uv0+uvlm 4.12, rgba | 20 | 3 | static world |
| **WB** world dynamic-lit | WA + normal s8x3 | 24 | 4 | world batches a dynamic light touches |
| **WC** prelit | pos, uv, rgba | 16 | 3 | static props with baked vertex colour, GUIs, decals |
| **SK-R** skinned rigid | pos, uv, normal, joint index | 20 | 4 | 57% of skinned vertices (one weight) |
| **SK-A** skinned blended | pos, uv, normal, palette offsets x4, weights x4 | 28 | 5 | two to four weights |
| **SK-B** skinned with tangent | SK-A + tangent s8x4 | 32 | 6 | only if a CLUT-relight stretch needs it |

Positions are `s16` with a per-batch offset and scale (a 4,096-unit batch box gives 1/16
unit precision; the worst retail surface, 14,272 units, gives 0.22 unit). 98.9% of retail
world vertices have UV magnitudes within ±8, so 4.12 fixed point covers them; the rest get
a per-batch UV offset in the header, as Black hides its position offset.

**Topology.** The GS has no index buffer. Four encodings were simulated on the mars_city1
world (50,332 triangles, 1,791 surfaces):

| Encoding | Vertices emitted per triangle | Whole-world bytes (WA) |
| --- | --- | --- |
| Triangle list | 3.00 | 3.02 MB |
| ADC strips (greedy stripper, 2.98 triangles per strip) | 1.67 | 1.76 MB |
| Unique vertices + 8-bit local index list (80 per batch) | 1.28 | 1.55 MB |
| **Unique vertices + 8-bit strip index stream** | 1.28 in, about 1.67 out | **1.52 MB** (64 B headers) |

The hybrid is the default: VU1 transforms each unique vertex once, then emits the GS packet
by walking a byte index stream of strips (`lq` by index), so output traffic is the strip
cost and input traffic the unique cost (about 1.3 emitted vertices per unique vertex).
Each index entry is a u16: the vertex's qword offset in the input half (bits 0-14) and the
GS ADC flag (bit 15), set on the first two entries of every strip, which close no triangle.
VU1 has no integer multiply or shift, so the program adds the entry to XTOP and writes the
flag into XYZ2 as they stand; the stream costs one byte per entry more on the wire, none in
VU memory. Strip triangle `k` is
`(k, k+1, k+2)` in id's winding for even `k` and `(k+1, k, k+2)` for odd `k`, so a later
culling path can recover each triangle's facing.
A better stripper (the greedy one averages three triangles per strip) improves it further.
The simulations ran at caps of 48 to 96 vertices (2,626 to 2,094 batches); the 88 cap of
section 7.2 lands near 2,150 batches for the whole level.

Measured at gate R1 (2026-11-07; plain strips, `--topology` and `world_strips` were removed on
2026-12-14, the hybrid being the only cooked topology since R1): the cook wrote either topology (`asset_reexport world
--topology hybrid|strips`, `make world-cook-retail WORLD_TOPOLOGY=strips`), `world_strips.vcl`
draws plain strips with the same two phases as `world_lm.vcl` (transform in place, then the strip
or the clipped list path, sequential instead of indexed), and both pass `make test-world-retail`
at 99.7 to 99.9 %. `src/tools/scripts/vu_cost.py` counts each program's strip-path cycles over the
cooked batches by running the scheduled `.vsm` on the integer side (PCSX2 reports no VU1 cycles;
openvcl's output is one instruction pair a cycle):

| mars_city1 | Hybrid, `world_lm` | Plain strips, `world_strips` |
| --- | --- | --- |
| Batches | 2,138 | 2,286 (+7 %) |
| Packet bytes (whole map) | 1,610,352 | 1,922,048 (+19 %) |
| Vertices transformed per triangle | 1.28 (unique) | 1.76 (every strip vertex) |
| VU1 cycles per triangle, whole map | 93.0 (0.32 µs) | 122.5 (0.42 µs, +32 %) |
| Area 2 view (1,788 triangles) | 181,323 cycles, 0.61 ms | 237,502 cycles, 0.81 ms |
| Areas 2, 50, 51 (the `north` view) | 104.8 per triangle | 132.2 per triangle |

Textures (2026-11-08) cost the hybrid program 99.5 cycles per triangle over the whole map (from
93.0): the transform also scales the UVs and stores STQ in a fourth vertex qword, and a vertex goes
out as three qwords (ST, RGBAQ, XYZ2). The fourth qword and the batch's 9-qword texture state at
the half's end cap a batch at 72 unique vertices in 298 qwords, so the map takes 2,302 batches
(1,634,704 bytes of packets) instead of 2,138.

Lightmaps (2026-11-08) keep the 4-qword vertex. Phase 1 also converts the lightmap UV (`itof12` of
the second pair in qword 1) and multiplies it by Q; it parks S x Q in the STQ qword's free `.w` and
T x Q in the clip position's `.w`, and the clipper rebuilds w as 1/Q (one DIV per seeded corner),
so the sixteen lanes hold both passes and the clipper's inputs. A lit batch walks its index stream
a second time for the lightmap pass (section 8.2). Chart seams split vertices: mars_city1 cooks into
2,572 batches (2,262 of them lit), 1.56 vertices transformed per triangle (from 1.28) and 1,933,536
bytes of packets. `vu_cost.py` counts 116.8 VU1 cycles a triangle for the base pass and 153.7 with
the lightmap pass (area 2: 271,100 cycles for 1,788 triangles, 0.92 ms); the second walk assembles
the lightmap ST from the two `.w` lanes and Q. Two fixes since (2026-11-08 and 2026-11-14): the
second walk sends RGBAQ too, because a PACKED ST's Q reaches the GS only with that write, and phase 1
adds 1e-20 to every clip w after the matrix, so a vertex in the eye's plane keeps a finite Q and the
clipper's rebuilt w (1/Q) does not flush to zero with the corner's UV. With the static `func_static`
models merged, the counts are 117.6 and 154.7 cycles a triangle.

Per vertex, the transform costs about 51 cycles in both programs (openvcl pads every latency
and overlaps no vertices), the hybrid's index walk 14.6 cycles per entry sent and the plain copy
about 13. The hybrid stays the cooked format (section 20.1). The comparison would turn once the
transform is software-pipelined and plain strips emit from the transform loop itself, with the
EE sending only batches wholly inside the guard band to that path: from issue counts, about 25
cycles per triangle for plain strips against 34 for the hybrid. That is an estimate, revisited
with R9's hand-scheduled programs and the hardware frame log.

Compiled by oxide-vcl (2026-11-16, oxide mode with every optimization, `vu_cost.py` charging the
stalls its listing marks), the transform loop is software-pipelined and the strip loops run a
window at a time, and the turn above happened: over mars_city1, 64.2 cycles a triangle for the
hybrid's base pass (from 117.6) and 92.4 with the lightmap pass (from 154.7), 55.5 for plain
strips (from 122.5). Plain strips now cost VU1 less than the hybrid, though `world_strips.vcl`
still draws no lightmap pass and sends 19 % more packet bytes; the hybrid stays the cooked format
until the comparison is redone with both counted.

### 6.2 Batch header and draw record

```cpp
// Cooked, 64 bytes; the EE reads only what it culls and binds with.
struct BatchHeader
{
    float boundsMin[3];
    u32   flags;              // layout, two-sided, has lightmap, has index stream, ...
    float boundsMax[3];
    u32   vertexCount;
    float posOffset[3];
    float posScale;           // the same values the VU header qwords carry
    u32   packetOffset;       // the REF target inside the level's DMA arena
    u32   packetQwords;
    u16   material;           // pass table index
    u16   lightmapPage;       // lightmap atlas page
    u16   indexCount;         // strip index bytes in the packet
    u16   reserved;
};

static_assert(sizeof(BatchHeader) == 64);
```

The level loader places every batch packet in a 64-byte-aligned DMA arena that is written
once (then `SyncDCache`d) and never touched by the EE again. The display list only `REF`s it.
Since 2026-11-30 that arena is per area: each area's packets stream into a copy of their own (10.5,
"Packets streamed by area").

Implemented in the host cook on 2026-11-04 (`src/tools/assets/world.{h,cpp}`, the `world`
command of `asset_reexport`): D3WD v1 holds this header per batch, the packets in one
64-byte-aligned section, the areas, surfaces, portals and nodes, and the compact CPU mirror
(5.4); `world.h` documents every field. Positions take a per-batch power-of-two step with
the offset snapped to it, so map-grid coordinates stay exact; UVs are 4.12 around a
whole-number offset and coarsen only when a batch's range needs it. The packet ends with
`ITOP N` and starts no program: the display list puts `MSCAL` in the VIFcode of the tag
after it (the next batch's REF, whose VIFcodes run before its data reaches the other half,
or a closing CNT), so packets stay valid wherever `vu::Init` places the program, at no cost
in qwords. The graybox map (two rooms, 1,516 triangles) cooks into 26 batches: 3.8
triangles per strip, 0.94 vertices transformed and 1.53 emitted per triangle, 34.9 KB of
packets in a 55 KB file.

First pixels (2026-11-04): `ps2::renderer::world` loads the whole file into one
64-byte-aligned `TAG_RENDER` allocation, validates it (`world_format.cpp`, every build,
VIFcodes included) and writes it back from the cache once; `world::Draw` emits the frame
block, the depth pass state, one bind and one REF per batch. `world_lm.vcl` (926
instructions) transforms each unique vertex once in place, then either walks the index
stream as triangle strips (every vertex inside the guard band) or, when a vertex left it,
walks the same stream as triangles, sending those wholly inside as they are and the rest
through quake2-ps2's Sutherland-Hodgman clipper as a fan, all as a triangle list. The GS
gate draws the graybox from four cameras in both standards
([room 0](../images/renderer-world-1-room0-ntsc.png), [room 1](../images/renderer-world-1-room1-ntsc.png),
[doorway](../images/renderer-world-1-doorway-ntsc.png), [clipped](../images/renderer-world-1-clip-ntsc.png));
99.4 to 99.9 % of pixels match a reference rasterizer within the PSMCT16 model, the rest
being polygon edges and the affine Gouraud interpolation of the smooth column. Untextured
vertex colour writes 0x80 as 128, so the images are at half brightness until R2's textured
pass, where 0x80 is 1.0.

### 6.3 Material pass tables

The cook compiles each material into a fixed list of GS passes (section 10.1): for each
pass the texture, CLUT, `TEX1`, `CLAMP`, `ALPHA`, `TEST`, `FBMSK`, `PRIM` flags and the VU
program variant. At run time the pass's state travels with each batch: since R2's first textured
pass (2026-11-08) the display list REFs a 10-qword VIF block per batch (`world_textures.cpp`) that
unpacks into the last 9 qwords of the batch's input half (`kVuBatchStateOffset`, 297): an A+D
packet (`TEX0`, `TEX1`, `MIPTBP1`, `MIPTBP2`, `CLAMP`, `TEST`) the program kicks before its first
window, then the batch's strip and list drawing tags (`PRIM` with `TME`). It is ordered with the
triangles by `XGKICK` (section 4.1); nothing per batch goes through `DIRECT`. The block is per
material and per drawing context, so a frame only rewrites blocks the chain in flight does not
read; `ALPHA` and the `FRAME` mask join it with the blend and layer passes. Materials with time-driven registers
(1,601 of 6,878 non-light materials use `time`, tables, parms or `sound`) keep
`EvaluateRegisters` on the EE and patch the affected words (UV matrix, colour, alpha test
reference, stage enable) per frame.

Since the lightmap pass (2026-11-08) the display list REFs a second, 3-qword block per batch, per
lightmap page and drawing context, which unpacks at qword 295: an A+D packet with the page's `TEX0`
for the other context (relocated, `TFX` DECAL), whose register qword's word 3 is the program's flag
for the pass (`world_textures.cpp`, `PageState`). The program kicks it only after the base pass's
windows, because the two contexts share the one CLUT buffer: a page's `TEX0` loads its CLUT, so
sent with the material's packet it would replace the diffuse palette before the base triangles
draw. A batch fits 295 qwords. Translucent materials have no base pass (`kD3txHidden`): since
2026-11-25 their stages draw as passes (below); untextured passes draw them as any surface.

As built for material passes (2026-11-21, D3TX v3): the cook compiles each material, under the
parms its surfaces draw with, into a base pass and a list of additive passes
(`src/tools/assets/material_passes.cpp`). The base pass's alpha test reference rides in `TEST`,
its diffuse stage's colour in the vertex colours. An opaque or alpha-tested material's `blend add`
and `gl_one, gl_one` stages (its glow maps) become passes: the world pass queues the batches of
such materials and, once its areas are drawn, sends each again per pass with the pass's state
block (its texture, the tags with ABE, the base context's ALPHA `(Cs - 0) x FIX + Cd` set once per
world pass) and, in the page block's place, its colour, which the program gives every vertex
(word 3 of qword 296 negative). Colours and conditions read through cooked expression nodes when
time drives them, else as constants; merged `func_static` surfaces keep their entity's parms as
material variants.

Translucent stages (2026-11-25, D3TX v5): a translucent material's stages are passes over the frame,
drawn after the opaque glows in phases, each opened by `gs::SetPassBlend` (the pending batch started,
a VIF FLUSH, then the base context's ALPHA and ZBUF: depth tested GEQUAL, no longer written). In id's
order: the lit diffuse first (id draws translucent surfaces' light interactions with ONE, ONE and
the depth mask before the shader passes): an add of the diffuse with the batch's own vertex colours,
the light the bake gives these surfaces per vertex (the program reads them when the pass hands it
the unlit page block). Then multiply stages (decals sort before the rest): `Cd x As`, the image's
luminance cooked into the texture's alpha over white and the stage colour's luminance in the vertex
alpha (`gl_zero, gl_one_minus_src_color` takes one minus the luminance), which loses a coloured
filter's hue. Then add stages, then alpha blends (`(Cs - Cd) x As + Cd`). The pass plan for mid-pass
eviction walks the same phases. Still to come: texture matrices on area surfaces (the in-world GUIs
apply theirs since 2026-12-08: D3TX v6 passes carry the matrix as six expression nodes the EE
evaluates per frame), cube-map and texgen stages, clamp,
deform materials (R7) and mirrors, heat haze (R7).

---

## 7. VU1 microprograms and their manager

### 7.1 Program suite

| Program | Input layout | Per-vertex work | Output | Est. instructions |
| --- | --- | --- | --- | --- |
| `kernel` (resident) | all | clipper (near + guard band, Sutherland-Hodgman, from quake2), output windows, GIF tag copy, ADC judgement, fan emit | | 750 |
| `world_lm` | WA | transform, two UV sets scaled by Q, chroma colour, fog F; emits base pass and lightmap pass packets (two contexts) | ST/RGBAQ/XYZF2 x2 | 350 |
| `world_lit` | WB | `world_lm` + up to 4 point lights per vertex (section 8.4), optional projected STQ for one textured light | + light pass | 450 |
| `model_rigid` | SK-R / WC | one matrix, up to 4 lights, per-vertex Blinn specular into alpha (HIGHLIGHT2), optional env ST | base (+ env pass) | 400 |
| `model_skin2` / `model_skin4` | SK-A | 2- or 4-joint blend of position and normal from the batch palette, then as `model_rigid` | | 450 / 520 |
| `shadow_volume` | positions + sil index pairs | extrude along the light, split front and back by screen winding, emit two ADC-patterned kicks | flat XYZ2 | 300 |
| `shadow_planar` | SK-R / WA positions | squash matrix, A-bit mask emit | flat | 150 |
| `particles` | centre, colour, size, rotation | billboard to a SPRITE or two triangles, soft fade by depth | 5 qw per particle | 120 (quake2's 90) |
| `ui_2d` | 16-byte packed 2D vertex | 640x480 to 1/16 px, UV page mapping, per-run tags | ST/RGBAQ/XYZ2 | 80 (Black's 47) |
| `passthrough` | GIF packet | `xgkick` of the input half, then `xgkick` of the null GIF tag at qword 8 so the program ends only once its packet has drained (an XGKICK stalls while the previous PATH1 transfer runs); for SIGNAL/LABEL fences and A+D blocks that must be ordered with PATH1 | | 6 (built) |

The kernel, `world_lm` and `passthrough` (about 1,110 instructions) stay resident during
gameplay. As built with both lightmap passes (2026-11-08), `world_lm` is 1,274 instructions with
its own clipper and `world_strips` 942, so only passthrough stays resident: the world programs swap,
and a level binds the same one every frame, so nothing uploads again. `world_strips` (851 instructions, built 2026-11-07) is gate R1's plain-strips
comparison program; it takes the swap region when a plain-strips cook is loaded. The remaining 940 slots are one swap region that holds one or two programs at a
time (`world_lit` + `model_rigid` = 850 fit together, as do `model_skin4` +
`shadow_volume` = 820); `vu::Init` reports the region size and a gate checks that every
program fits it alone. Draw lists are sorted by program so the region swaps a few times per
frame (world, then rigid models, then skinned, then effects), never per batch. Estimates come from quake2-ps2's measured 1,822-instruction program
(656 of them the clipper) and Black's program sizes (0x148 to 0x2aa0 bytes).

### 7.2 VU1 data memory

```
qword      world_lm (S = 3, N = 88, I = 1.3 N indices)        model_skin4 (K = 24 joints, N = 40, strips)
0..7       frame constants: MVP rows, GS scale/offset,        same
           clip scale, fog params
8..23      per-pass GIF tag and A+D templates (2 passes x 8); same
           qword 8 is a null GIF tag (NLOOP 0, EOP 1)
24..39     per-draw constants: lightmap and layer scales,     same
           material UV matrix, specular parameters,
           the projected light's four planes (4 qw)
40..345    input half A (BASE = 40, 306 qw): 2 header +       input half A: 96 palette + 2 header +
           29 index qw (1.3 x 88 / 4) + 88 x 3 = 295          40 x 5 = 298
346..651   input half B (OFFSET = 306): same                  same
652..802   output window A: 7 tags + 3 x 48 emitted = 151     same
803..953   output window B: 151                               same
954..1005  clipper scratch: walk state, buffers A and B       same
           (8 and 9 corners of 3 qw)
1006..1023 free (18 qw); the light block (4 lights, one per   same
           lane) fits in 14 of them
```

As built for R1 (2026-11-04, `vu1progs/vu_memory.h`): qwords 0-6 frame constants, 7 the
output window state (kept across batches), 8 the null tag, 9 and 10 the strip and triangle
drawing tags; the halves at 40 and 346; windows at 652 and 803 of one tag qword plus 75
vertices of RGBAQ and XYZ2 (151 qwords, absolute and shared by both halves); 954-956 the
list path's walk state; 957-990 the clipper's buffers (two qwords per corner); 991 its
survivor count. Consecutive batches keep alternating windows: the window a batch writes
first is the one kicked two kicks ago, which the last kick's stall has drained, so no
program needs a drain guard. Since 2026-11-16 the clip scratch is 954-1005: the walk state's
qword (the pass's drawing tag address and the pass), then the clipper's buffers of three qwords
per corner, A 24 and B 27 back to back; `#if` checks in `vu_memory.h` pin the layout, and
1006-1023 are free. Since 2026-11-21 the programs are VUSL and `vu1progs/vu_memory.vush` holds the
map, which `ps2/renderer/vu.h` reads back from the generated headers: 954-956 the world programs'
scratch, 957-1007 the clipper's buffers, 1008-1023 the clipper library's saved registers and work
area, and between the frame constants and the halves world_lm's work area (13-39; 15-39 since
2026-11-27, when qwords 13-14 became the frame constants' list-path counts).

The output windows hold a fixed 48 emitted vertices each, not `N`: the program kicks a
window when it fills and continues in the other (quake2-ps2's `OpenOutputWindow`), so the
strip walk (about 1.3 emitted vertices per unique vertex) and the second context pass only
add kicks. The input halves are what bound `N`: 1,024 less 40 constants, 54 scratch, 14
light block and 302 of windows leaves 614, or 307 per half. With the index stream
(`1.3 N / 4` qwords) that gives `N` 88 for 3-qword vertices (WA, WC), 68 for 4-qword
vertices (WB, SK-R) and, for the skinned layout with its 96-qword palette and plain strips
instead of an index stream, 40. Every layout is pinned by `static_assert`s as `vu1.h` does
in quake2-ps2, and sized from the program's **last write**, not its last input: VIF1 unpacks
the next batch into the other half while the program runs, so an overrun corrupts the next
batch's header and hangs the console while PCSX2 shows nothing (quake2-ps2 rule).

### 7.3 Program manager

`ps2::renderer::vu` is a namespace-scoped system (section 18) that owns micro memory:

```cpp
namespace ps2::renderer::vu
{
    enum class Program : u8
    {
        Kernel,
        WorldLightmapped,
        WorldLit,
        ModelRigid,
        ModelSkin2,
        ModelSkin4,
        ShadowVolume,
        ShadowPlanar,
        Particles,
        Ui2D,
        Passthrough,
        Count
    };

    PS2_COLD_FUNC void Init();          // measure every program, lay out the fixed kernel

    // Makes 'program' current: returns its MSCAL address and the MPG upload chain the
    // display list CALLs (DisplayList::SetProgram), or null when it is already resident.
    Binding Bind(Program program);

    // Draw lists are sorted by program before emission so swaps happen a few times per
    // frame, never per batch.
    u32 SwapsThisFrame();
}
```

Each program's assembled code is one pre-built MPG chain in main memory (REF tags of up to
256 instructions each, as Black's `.vutext` chains), so a swap costs one `CALL` into that
chain (MPG itself waits for the running program to end, so no FLUSH precedes it). The
kernel's entry addresses are fixed; programs call it with `bal`, and the checker's
`branches` check confirms every target. Implemented 2026-11-03 (`vu.{h,cpp}`): residents
upload on their first `Bind` after `Init` or `Invalidate`, swappable programs bump-allocate
the swap region and evict it whole when they do not fit, and `DisplayList::SetFrameConstants`
uploads the shared data memory constants once per frame (2026-11-04: `Bind` returns the chain
for `DisplayList::SetProgram` to CALL instead of writing to the list).

**Shared VU library (noted 2026-11-08, not built).** As built, no program calls a kernel: each
expands the clipper and window macros (`vu_clip.i`, `vu_window.i`) into its own code. The list
path with the clipper is 875 of `world_lm`'s 1,271 instructions and 777 of `world_strips`' 940, and
every model, shadow and particle program would carry its own copy, which is why the world programs
no longer fit beside each other. The plan's resident kernel returns as a **resident VU library**:
- The clipper, the fan emit and the window close and kick are uploaded once and stay resident.
- Programs reach the library with a call that returns to them, and its routines take their inputs
  in an agreed set of VF and VI registers and data memory qwords. The compiler allocates registers
  per program, so the library is hand-written VSM, or its registers are reserved in every caller.
- `bal`'s 11-bit offset is PC-relative, and a swapped program lands anywhere in the swap region.
  Calls are therefore either patched when `vu::Bind` places the program (the build emits a
  relocation list beside each `.vsm`, and `vu::Init` or `Bind` rewrites the offsets in the program's
  MPG image), or made through `jalr` to an absolute entry the frame constants hold, which needs
  no patching.
- The checker's `branches` check and `vu_cost.py` must follow calls across the boundary.
- Measure the call overhead on the list path (rare) against the code it frees in micro memory.

Built 2026-11-21 as a VUSL library (`vu1progs/clipper.vusl`, interface `clipper.vush`): the
clipper and its fan emit, 433 instructions resident at 1536, reached through `jalr` to that
absolute entry, so nothing is patched. Both world programs call it; `vu::Bind` uploads it with
the first program that does, and the swap region ends below it. The calling convention and what
a call costs the callers are in [vu-microprograms.md](../../.claude/rules/vu-microprograms.md#the-clipper-library);
`vu_cost.py` counts the strip path, which never calls it.

Build: oxide-vcl (`-G -I vu1progs --vcl-boilerplate --warn-undef --mode=oxide --opt=all
--warnings-as-errors`, preprocessing and compiling in one run), then `dvp-as`, with oxide-vcl a
submodule under `src/external/` built by cargo into `build/tools/oxide-vcl/` (since 2026-11-16;
before, quake2-ps2's vclpp, openvcl and vu-checker rule, adopted 2026-11-03).
`PS2_DECLARE_VU_MICROPROGRAM` and the instruction-count helper come from `vu1.h` into
`ps2/renderer/vu.h`; the code lands in `.vutext`, and `vu1progs/vu_memory.h` holds the
data memory map above, included by both the programs and `vu.h`. Since 2026-11-21 the programs
are VUSL, compiled by oxide-vusl from the same submodule, and each build writes a C++ header of
the program's layouts that `vu.h` includes (`VUSL_DECLARE_PROGRAM` replaces
`PS2_DECLARE_VU_MICROPROGRAM`).

### 7.4 Program skeleton

Every program follows one shape (Black §7.2, TimeSplitters' loaders), written in VCL with
the pseudo-code comment blocks the Quake rule requires:

```vcl
    ; Lightmapped world batch: transform the unique vertices once, then walk the strip
    ; index stream and emit both GS passes (base texture, lightmap) through the two
    ; output windows.
    ;
    ;   qword * batch = xtop(); int count = xitop();
    ;   vec4 offset = batch[0], scale = batch[1];
    ;   int i = 0;
    ;   do
    ;   {
    ;       vec4 p    = itof0(batch[2 + indexQwords + 3 * i]) * scale + offset;
    ;       vec4 clip = mvp * p;                          // clip flags from clipw
    ;       vec4 uv   = itof12(batch[... + 1]) * (1 / clip.w);
    ;       emitBothContexts(clip, uv, rgba(batch[... + 2]), fog(clip.z));
    ;   } while (++i < count);
    ;   walkStripIndices();                               // ADC on restarts, kicks on full windows
#vuprog world_lm
    ; init block, run once by MSCAL after the upload: window pointers, constants
    ...
    nop[E]
    nop
lMain:                                 ; MSCNT lands here for every batch
    xtop   iBase                       ; this batch's input half
    xitop  iCount                      ; vertex count from ITOP
    LoadFrameConstants{ }
    lq     fPosOffset, 0(iBase)        ; batch header
    lq     fPosScale,  1(iBase)
    OpenOutputWindow{ }
    iaddiu iVert, iBase, 2
lVertex:                               ; software pipelined 2 vertices per iteration
    lq.xyz fPos, 0(iVert)              ; s16 from V4-16, widened by the VIF
    itof0.xyz fPos, fPos
    mul.xyz   fPos, fPos, fPosScale
    add.xyz   fPos, fPos, fPosOffset
    Transform{ fClip, fPos }           ; mvp0*x + mvp1*y + mvp2*z + mvp3
    clipw.xyz fClip, fClip[w]          ; guard-band judgement (kernel macro)
    ...                                ; uv0, uvlm * Q, chroma, fog
    EmitVertexTwoContexts{ }           ; base pass qwords and lightmap pass qwords
    iaddiu iVert, iVert, 3
    ibne   iVert, iEnd, lVertex
    ; strip index walk and ADC patterning follow (section 6.1)
    CloseOutputWindowAndKick{ }
    nop[E]
    nop
    b lMain
    nop                                ; the branch delay slot executes
#endvuprog
```

As built (`world_lm.vcl`, 2026-11-04) the program has no init block and no `MSCNT` loop: each
batch is one `MSCAL` sent with the following tag (decision log), and the window state that would
have lived in registers across batches lives in data memory qword 7.

The two-context trick (Black shaders 4/7, TimeSplitters' second pass) lets one program
emit the base pass under `CTXT=0` and the lightmap or environment pass under `CTXT=1` with
different `TEX0`/`ALPHA`/`TEST`, so the vertices are transformed once for two passes.

### 7.5 Clipping policy

- The projection scales NDC so the visible half-extent is 256/2048 = 0.125 horizontally
  and 224/2048 (NTSC) or 256/2048 (PAL) vertically, and the GS 12.4 window (4,096 px) is
  the guard band; the kernel cuts only triangles beyond quake2-ps2's
  `kGuardBandNdcLimit` of 0.8 in clip space, so nearly every on-screen triangle needs no
  clipping.
- The kernel clips against the near plane and the guard band in clip space (about 2% of
  triangles), carrying every interpolated attribute (two UVs, colour, light sum) as three
  qwords per corner. The far plane is judged and rejected whole, never cut (never straddled
  in 606,931 clipped triangles).
- Shadow volumes extruded to the light's bounds (never to infinity, section 9) stay finite
  and clip with the same kernel.

---

## 8. Lighting

### 8.1 Doom's model and what survives

Per light and surface, id's interaction shader computes per pixel
`(diffuse * diffMod + spec * pow(N·H, 10) * specMod) * (N·L * lightProjection(s/q, t/q) * falloff(r)) * vertexColor`,
additively over lights, with `r_lightScale` (the player's brightness slider, 2.0 to 4.0,
default 3; the PS2 applies it as a per-frame global or drops the option) and specular
colour x2. `N` is the tangent-
space normal map; the light projection is a 2D texture; the falloff is a 1D texture; the
specular map is an RGB colour with a constant exponent.

Retail lighting in two maps (measured):

| | mars_city1 | alphalabs1 |
| --- | --- | --- |
| Lights | 486 (480 point, 6 projected) | 587 |
| Static, always on (category A) | 409 | 389 |
| Scalar-animated by table or `sin` (B) | 13 | 99 |
| Switchable, scripted, targeted or breakable (C) | 29 | 35 |
| Sound-driven (D) | 2 | 39 |
| Moving, projected, rotating texture (E) | 30 | 25 |
| Fog (F) | 3 | 0 |
| Shadow casters | 330 | 371 |
| Lights per lightable surface, all lights: mean / p99 / max | 5.0 / 20 / 26 | 6.1 / 25 / 52 |
| Runtime-dynamic lights (E+F) per surface: mean / p99 / max | 0.22 / 2 / 4 | 0.69 / 5 / 6 |

Five projection images (`biground1`, `squarelight1`, `squareishlight`, `spot01`,
`blamplight_cv`) cover 453 of mars_city1's 486 lights; the flashlight (`lights/flashlight5`,
about 512x512 judged from its file size, a 53° spot) is the only projected light the player carries, and it casts no
shadows in the retail defaults (`g_weaponShadows 0`).

### 8.2 World: baked lightmaps with layers

```
offline (cook)                                        runtime (per world batch)
  classify lights A..F per map                          pass 1  diffuse x chroma (vertex RGB), Z write
  A  → base intensity atlas + per-vertex chroma         pass 2  Light8 atlas through ramp CLUT,
  B,C,D → one Light8 layer per switch group / waveform           ALPHA 0x89 = (Cd - 0) x As, ZTST GEQUAL, ZMSK 1
  E,F → not baked                                       per active layer k (rare):
  occlusion for the 330 casters by ray casting                  pass a  layer_k through CLUT, vertex alpha = s_k(t),
    against the world and .bcm collision                                FBMSK = RGB masked (writes alpha only)
  charts: planar unions of surface triangles,                   pass b  diffuse x chroma_k, ALPHA 0x58 = (Cs - 0) x Ad + Cd
    16 units per luxel, 1-texel border, skyline packed
```

- The split follows quake2-ps2: luxel **intensity** in an 8-bit atlas sampled through a
  CLUT with `Cd x As`, luxel **chroma** per vertex. GS blending cannot multiply an RGB
  lightmap into the diffuse; this is the expressible form. Strongly coloured lights (24% of
  mars_city1's lights have saturation above 0.5) need the cook to subdivide large faces to
  about 64 units for chroma (about +7 k vertices on mars_city1).
- Layers use the destination alpha (`PSMCT32`): the layer's intensity, scaled per frame by
  the light shader's evaluated register through the vertex alpha (`Av = At x Af`), is
  written to alpha, then the diffuse is added weighted by it. Layers are rare per surface
  (mean 0.38 in mars_city1, 1.39 in alphalabs1). In the `PSMCT16` profile layers degrade
  to their vertex-colour average.
- Switch groups: the runtime evaluates the light shader's registers each frame (RGB from
  `shaderParms`, which `SetLightLevel`, fades and `target_entity_*` write; `MODE` and
  `TIMEOFFSET`, which `BecomeBroken` and `On` reset; tables and `sound`) and derives the
  layer scale from them, 0 skipping the layer. Lights whose scripts call `setShader`,
  `setLightParm(s)` or `setRadius` are cooked as runtime lights (class E) instead.
- Exposure: `r_lightScale 3` exceeds the 2x headroom of `Cd x As`. The cook brightens the
  diffuse CLUT by a per-level exposure and scales the intensity atlas by its inverse, as
  quake2-ps2's lit palette does.
- Size: mars_city1's lightable area is 27.9 M unit². Charts of at least 1,024 unit² hold
  94% of it and need 301 k texels at 16 units per luxel (about 300 KiB `PSMT8`, 150 KiB
  `PSMT4`), so about five 256x256 atlases per map, with only the visible areas' atlases
  resident in VRAM. The retail prelight shadow volumes (4.35 MB in memory for mars_city1)
  disappear.

Implemented for class A on 2026-11-08 (`assets/light.cpp`, `assets/lightmap.cpp`, `world_lm.vcl`):
- The cook classifies mars_city1's 486 lights as A 410, B 13, C 31, D 2, E 27, F 3 (`<map>.lights.json`
  names each rule). Static projected lights count as A, and lights a script switches as C unless it
  changes their shader, parms or radius (E).
- Charts are edge-connected triangles within 30 degrees of their seed's normal, projected onto it
  at 16 units a texel, with every texel bilinear filtering reads plus one more around. A chart under
  one texel, or whose texels stay within one step, collapses to a 3x3 block.
- Charts pack area by area, tallest first, by skyline into 256x256 `PSMT8` pages whose CLUT is the
  identity ramp in alpha. mars_city1 takes 8 pages (532,480 bytes of VRAM, 91% of texels used):
  10,081 charts, 4,186 of them points.
- Vertex colours carry the chroma (normalised, its brightest channel 1) times a per-chart exposure
  E = peak intensity / (255/128), at least 0.25. Texels hold the intensity over E, projected onto the
  interpolated chroma (`I = rgb.c / c.c`). Each factor therefore reaches 2x, and `Cd x As` restores
  the product up to 4x without touching the diffuse CLUTs.
- Alpha-tested surfaces (204 in mars_city1) take their light per vertex and have no lightmap pass.
  That pass cannot test the diffuse's alpha, and the GS has no EQUAL depth test, so it would darken
  what the holes show.
- The pass itself: the other context gets the frame with its alpha masked, depth GEQUAL unwritten,
  `ALPHA` (Cd - 0) x As + 0, bilinear at LOD 0 and clamped. These are set in `gs::BeginDepthPass`
  and restored in `EndDepthPass`.
- Chroma subdivision (2026-11-25): before the charts, a lightmapped triangle longer than
  `chroma_edge` (64 units) splits while the light on a grid across it (rows about 64 units apart)
  turns from the chroma its corners interpolate by more than `chroma_error` (a sine of 0.1). A split
  halves the longest edge after refining a neighbour whose longest edge is another (Rivara's
  longest-edge propagation), and every triangle sharing the edge, in any surface or area, splits at
  the same point, so no T-junction opens; the cook fails if one did. Slivers with two corners in one
  place never split. mars_city1 gains 15,364 triangles (118,427) and 9,146 vertices; VU1's
  transformed vertices rise 7%, and the lit texels whose rebuilt light misses its colour by more
  than 10% fall from 4.39% to 1.70%. Uniform 64-unit subdivision reaches 1.42% for 63,608
  triangles; the rest is colour that changes within 64 units (shadow edges).
- Layers (cooked 2026-12-06, R3's L1): each switch group of classes B to D bakes on
  copies of the base charts it reaches (same texel grid, its own exposure and chroma), packed onto
  pages after the static ones; a base batch it reaches gets a layer batch of the touched triangles,
  quantised with the base batch's position offset and scale so the GS finds the same depths. The
  layer batches end their area's batch range, and the D3WD's Layers section names each group's lights
  with the colours they were baked with, the reference their run-time level scales.
- Layers drawn (2026-12-06, L2): `idLight` binds its light def to its layer light by name (tagged),
  and each view sets every layer's level in 1/32 steps from its lights' shaders evaluated as id's front
  end does (`EvaluateRegisters` at the view's time with the light's `shaderParms`, each stage whose
  condition holds) over the colours they were baked with; animated and sound lights bake at their
  peak, so their level only falls. A pass's layer phase follows its batches: `gs::BeginLayerPhase`
  masks the lightmap context's colour (FBMSK) and sets this context to `(Cs - 0) x Ad + Cd` with depth
  writes off. A paged layer batch draws twice: its lightmap pass writes the layer page into the alpha
  (the base pass under the sky's alpha test, writing nothing), the page's CLUT first replaced by the
  layer's ramp at its level (33 precomputed uploads; only layers read layer pages), then its diffuse
  times the layer's chroma under blended tags (`BlendedTags`, two qwords over the material state's).
  A layer lit per vertex draws once at `(Cs - 0) x FIX + Cd`. 32-bit draw buffers only, lightmaps on.
- Classes E and F are not baked. mars_city1's start room is lit once its lights switch on, which in
  the first section the gate does by hand (the hangar cinematic that switches them lies in section 2).

### 8.3 Lightmap baker

A new host stage in `asset_reexport` (section 15). Per luxel: for each light in classes A
to D that touches the chart, `N_geo·L x P(s/q, t/q) x F(r)` with id's own projection and
falloff images decoded from the retail BIMAGEs, occluded by rays against the area models
and the `.bcm` collision model when the light casts shadows. Light materials are evaluated
with id's `idMaterial` register code compiled into the tool so tables, `colored` and
`zeroClamp` behave exactly as in the engine. Determinism follows the existing tool rules
(`-ffp-contract=off`, byte-identical output across hosts).

As built (2026-11-08): the tool parses id's expression grammar itself rather than compiling
`idMaterial` in (`assets/material.cpp`: the priorities and right associativity of
`ParseExpressionPriority`, `idDeclTable::TableLookup`, stage conditions and colour registers). Light
volumes follow `R_DeriveLightData` (box and spot projections, the old-style `lightProject`, bounds
through the inverse); `_noFalloff` is generated. A light reaches an area flooded through the portals
its bounds overlap. Occlusion is ray cast through a BVH of the area triangles whose materials cast
shadows (id's `SurfaceCastsShadow`, alpha-tested ones whole) and the `func_static` inline models
placed at their entity's origin and rotation, four rays a texel. Mesh models occlude as area geometry
since they merge into the areas (the props and the entities placed at rest, 2026-11-25); the `.bcm`
stays out, since id's shadows come from render surfaces and its clip brushes cast none. The bake is single threaded: mars_city1's 1.77 M rays take 0.65 s.

As built (2026-12-14, the job's `"alpha_shadows": true`): alpha-tested casters (grates, fences, perforated
panels, hanging wires) cast their pattern, `noShadows` aside (id marks them so because a shadow volume could
only cast them whole). The cook builds each one's mask from its coverage image and `alphaTest` reference
(`assets::BuildShadowMask`: 255 where the test discards, then box-averaged levels); a ray crossing such a
triangle multiplies its light by the mask at the hit's UV (repeating, bilinear), read at the level whose
texels span the ray's footprint there (the texel's sample spacing, narrowed toward the light), so a ray from
a far surface takes the share of light the pattern lets through and a near one its bars. Solid casters still
stop a ray. A stage with a texture matrix keeps id's whole shadow (`fanspin`, the one refused). Probes read
the same visibility. mars_city1: 44 masks, 2,569 masked triangles.

A pattern's bars are a few units wide, so 16-unit texels average them into an even dimming. id also paints
grates into some lights' projected images (`lights/newalphagrate3` over the corridor past Marine Command, area 50,
whose light sits under its ceiling grate, so no ray crosses the grate). A chart is a pattern candidate when a mask
filtered some of its rays or a patterned light reaches it (a projected image whose brightness differs from a blurred
copy by at least a tenth of its mean, `kPatternedLight`: 8 of mars_city1's 456 lights, its `grate8`, `dropship`,
`newalphagrate3` and `newalphagrate3b`). A candidate bakes again at `"pattern_luxel"` (4 units) and keeps the finer
texels when at least a tenth of them differ from the coarse bake by more than 0.08 of intensity
(`kPatternDetailShare`): 927 charts, 373,332 more texels, 18 lightmap pages instead of 10 (1,198,080 bytes of VRAM
over the map against 665,600), 6.1 M rays. The share is the knob that trades VRAM for detail: at 0.2 the masks alone
kept 63 % of their detail for half the texels (142,090, 12 pages), and left area 50's floor, at 0.166, blurred.

### 8.4 Dynamic lights on VU1

Decided 2026-12-14 (the survey in PORT_STATUS, "Dynamic lights through the projector"): the game's dynamic
lights draw through the flashlight's projector path below, a phase a light, not per vertex on VU1. The
cooked world has no vertex normals, VU1's swap region had 66 instructions free beside `world_lm` and
`model_skin`, and a Doom 3 point light is already a projected image over its box times a falloff along z,
which the projector draws. The per-vertex plan that follows is kept for reference.

The runtime light set per batch is small: categories E and F plus weapon, projectile and
`fx` lights, a p99 of 2 to 5 per surface. The budget is **4 lights per batch**, chosen by
the EE from the lights whose box touches the batch bounds, ranked by intensity x falloff
at the batch centre.

Per vertex and light on VU1, with the light block laid out one light per SIMD lane as
quake2-ps2 does:

```
d²      = Σ (L - P)²                           ; 3 lanes x 4 lights, 3 FMAC
falloff = max(1 - d²/r², 0)                    ; or the cooked polynomial for the light's image class
ndotl   = max(dot(N, L - P) x rsqrt(d²), 0)    ; one RSQRT per light, interleaved across vertices
colour += lightColour x falloff x ndotl        ; 4 FMAC
```

Smooth light images (`biground1`, `squarelight1`, `squareishlight`: 403 of mars_city1's
lights) are folded into the falloff polynomial, so the pass is one additive draw:
`Cs = diffuse x vertexLight` (MODULATE), `ALPHA 0x48 = (Cs - 0) x As + Cd`, ZTST GEQUAL,
ZMSK 1. Patterned or projected lights (`spot01`, grates, the flashlight) use the
destination alpha in two passes: pass a draws the light image with projective STQ from the
light's four planes (`lightProject[0..3]` is a 4x4 matrix: four FMAC per vertex give S, T,
Q and the falloff coordinate) into alpha only; pass b adds `diffuse x vertexColour x Ad`
(`ALPHA 0x58`). The flashlight is this path with the cone's `flashlight5` image reduced to
256x256 `PSMT8`; in the `PSMCT16` profile it becomes an analytic soft cone.

As built (2026-12-13, R5's first steps):

- **Cook.** A world job's `projected_lights` names the entity classes whose `mtr_flashShader` the
  game projects (mars_city1: `weapon_flashlight_new`). Each light material joins the world's
  materials (id's implicit material for `lights/flashlight5`, which no file declares), and the D3TX
  (v8) cooks its one image stage as a Light8 page flagged `kPackFlagProjector`: each texel's
  brightest channel at 128 = 1.0, a square power of two up to 256 (`flashlight5` is 256x256, 66,560
  bytes of VRAM with its CLUT), its outermost texels black so the clamped lookup outside the image
  is dark. Only id's default falloff for a projected light (`_noFalloff`) is cooked; the light's
  colour comes from its def at run time.
- **`world_lm`'s projector mode.** A batch whose page qword's word 3 is 2 draws only its second
  pass, with the light's image (`TFX` MODULATE) in the other context. Phase 1 multiplies the world
  position by the projector's rows (`Frame.projector`, five qwords after the list counts, which
  `DisplayList::SetProjector` replaces between batches) for S, T, Q and the falloff coordinate,
  stores the light's S x Q and T x Q in the lightmap pass's lanes and its Q x Q in the vertex's Q
  lane, so the lightmap pass's code draws it and the GS divides by the light's Q; the vertex's own
  Q goes to the unused base S lane, where the clipper (`pass` 2) rebuilds w from. The falloff
  (rising over id's first falloff texel, falling over its last) is the vertex alpha. The loop is
  `nopipeline`: pipelined beside the normal phase 1 neither allocated and the normal loop lost its
  pipelining (+23 cycles a vertex). `world_lm` is 782 instructions (702 before) and the clipper
  606 (612); the base and lightmap passes cost 91.3 cycles a triangle (`vu_cost.py`, 90.7 before).
- **The world pass.** `world::SetProjector` sets the light (rows, colour, material name); a pass
  plans and draws a projector phase after the layers, in the layers' blend
  (`gs::BeginLayerPhase`): each area batch whose bounds reach the light's lit volume (S and T
  between 0 and Q, the falloff between its ends: six planes from the rows) once into alpha through
  the light's image, then its diffuse times the light's colour added at `(Cs - 0) x Ad + Cd`. Only in
  32-bit draw buffers.
- **The game's light.** Each view, the scene picks the projected light def (not point or parallel)
  whose shader is one of the level's projected lights' materials and which the view may see
  (`allowLightInViewID`, `suppressLightInViewID`), the nearest to the eye: the player's view takes
  the flashlight's view light (`muzzleFlash`, allowed in the player's view), not the world light
  other views see. Its rows are its own `lightProject` planes (S, T, Q, and the falloff coordinate in
  the falloff image's 64 texels less half a texel) and its colour its shader parms (`flashColor`).
  At three spots in mars_city1's start the flashlight drew 75, 243 and 34 area batches twice and the
  lit volume left out 106, 134 and 44 (`ps2_world projector status`). The debug `ps2_world projector
  on` lights every view from the eye instead.
- **Models** (F4). `model_skin` has the projector mode too, with its base pass's code: phase 1 skins
  the vertex as ever, then stores the light's S x Q, T x Q and Q x Q in the base pass's lanes and the
  vertex's own Q in STQ .w, from which the clipper rebuilds w at `pass` -1; the batch kicks the
  light's TEX0 first and the EE gives the lightmap pass's drawing tags (`ProjectorTags`), so the pass
  draws in the other context. After the area batches the projector phase draws each opaque skinned
  batch twice (`DrawSkinnedBatch` takes drawing tags now), with the light's rows times the entity's
  transform (`SetProjector` per entity). The view weapon is one of them. The clipper picks a pass's
  vertex Q with exact 0/1 selectors: blended (`z + (x - z)`), a clipped corner's depth came out a
  rounding step off the base pass's, and at some camera angles clipped floor triangles failed the
  projector's GEQUAL and drew fully lit through stale alpha
  (`docs/images/renderer-projector-4-clipped-depth-before-after-ntsc.png`). `model_skin` is 560
  instructions (460) and the clipper 616: the swap region holds 1,342 of its 1,408, and the clipper
  ends at 2,024 of micro memory's 2,048. The skinned strip path keeps its pipelining (`vu_cost.py
  --skins` 131,269 cycles against 131,300 over the marine). Models are not culled to the light.
- **Dynamic lights** (DL1, 2026-12-14). A world job's `"dynamic_lights": true` cooks as projector textures
  every weapon's flash shader (`mtr_flashShader`) and the shader of each map light bound to a mover or joint
  (the bake's class E), leaving out and naming one the projector cannot draw (more than one image stage, its
  own falloff image, a texture matrix, a fog or blend light): mars_city1 cooks 7 (`muzzleflash`,
  `flashlight5`, `biground1`, `squareishlight`, `blamplight_still_cv`, `headlights`, `round_sin`, 171,008
  bytes of VRAM over the map) and refuses 5. Bound lights spawn now (`UnspawnedLights` kept them out as
  baked). `idLight` marks each light def it creates as baked unless it is bound (`world::MarkLightDef`,
  tagged), so the scene leaves the lightmaps' and layers' lights out; a light def no `idLight` owns (muzzle
  flashes, projectiles, fx) is never baked. Each view the scene takes the lights the portal flow reached
  (`viewCount`), not baked, with a projector material, allowed in the view, whose colour (every stage's
  registers through id's `EvaluateRegisters`, so the flash's flicker tables play) is above zero, and keeps
  the `world::kMaxProjectors` (3) with the most brightness over one plus the eye's distance squared in units
  of the light's reach. The pass draws a projector phase per light. A point light's rows are id's box
  projection with the falloff coordinate scaled to 0..2, so the programs' tent peaks at the light's height
  and fades to its top and bottom. In mars_city1's section 1 the swinging light by Central Access
  (`light_4738`) drew 90 area batches and 8 model batches, and the machine gun's muzzle flash 58 and about
  145 (`docs/images/renderer-dynamic-lights-dl1-ntsc.png`). Debug `ps2_world dynamic on|off` switches them
  for A/B captures.
- **Projectile, explosion and fx lights** (DL2, 2026-12-15). The cook adds every class's `mtr_light_shader`,
  `mtr_explode_light_shader` and `mtr_lightexplode` and the fx declarations' `light` actions (12 materials in
  mars_city1, 233,472 bytes of VRAM over the map); a light stage's texture matrix is baked into the projector's
  S and T rows by the scene, as id's backend does. A light's phase draws only the model batches whose entity's
  box reaches its volume. Measured on the world gate's tour, a light over the whole view adds 186 batches (34 %),
  about 2.5 ms of VU1 by the console's fit and 2.1 to 2.5 ms of debug EE; a fireball's 96-unit light among
  characters costs nearly as much through their batches. `kMaxProjectors` stays 3 under a budget of 384 projector
  batches a view (`kProjectorBatchBudget`): the first light always draws, a later one past the budget is left
  out of the plan and the draw. PORT_STATUS "Projectile, explosion and fx lights; the cost of a light".
- **The whole path** is explained in [flashlight.md](../reference/flashlight.md).
- **The reference** (F5). The projector phase draws lightmapped alone too: the light's image streams
  with the pages, and the second draw adds the untextured colour (128) weighted by the light, which
  `world_reference.py` models (`eye_projector`, `rasterize`'s `projector`: the cook's
  `<stem>.projectors.raw` sampled at the perspective-correct S / Q and T / Q, times the falloff
  interpolated on screen, added where each triangle won the depth test). The retail world gate's
  debug runs capture `east` and `corridor` under the eye light: 99.97 % and 99.58 % of their pixels
  match (NTSC). Runtime decals draw through id's decal path, which the projector does not light: the
  corridor's mismatches.

Lit and additive passes bind the diffuse with `TEX0.TCC` 0, so `MODULATE` gives `Av = Af`
and a gloss alpha in the CLUT never scales them; the base, alpha-test and environment passes
keep `TCC` 1 (section 10.4; a constant-alpha CLUT variant was the earlier plan).

**Destination alpha ownership.** One alpha channel serves several passes, so each batch's
pass sequence states what alpha holds:

| Pass | Alpha before | Alpha after |
| --- | --- | --- |
| base diffuse | anything | 0 (or the gloss mask for environment-pass materials) |
| lightmap `Cd x As` | gloss or 0 | unchanged (`FBMSK` alpha) |
| layer / projected light pass a | 0 | the layer or light image intensity |
| layer / projected light pass b (`Cs x Ad + Cd`) | intensity | unchanged; a following pass a overwrites it |
| environment pass (`Cs x Ad + Cd`) | gloss mask | unchanged |
| shadow resolve (L2) | anything | 0x80 where shadowed, 0 elsewhere; light passes test it with `DATE` and mask their alpha writes |

A shadow mask and a projected light image cannot share alpha in one sequence, so in L2 a
shadow-masked light is either a smooth (per-vertex) light or draws without the mask; the
environment pass runs before any shadow resolve.

The estimated VU1 cost is 12 to 16 cycles per vertex per light. 20,000 lit vertices at four
lights are about 1.2 M cycles, 12% of a 30 fps frame at 294.9 MHz; this is an estimate to
be measured at gate R5.

### 8.5 Entities

- **Static props and brush entities** (673 `func_static` in the mars_city1 map, 564 brush
  surfaces in its proc): cooked into `.d3md` with baked per-vertex colour from the same
  baker (with occlusion), drawn with layout WC; dynamic lights as above. Movers (doors,
  `func_mover`) take dynamic light sets like characters.
- **Characters and movers**: ambient from the baked light at the entity's position, blended
  from a cooked probe grid per area (decided 2026-12-11 over Quake's lightmap sample under the
  entity; reasons and format in [ENTITY_RENDERING.md](ENTITY_RENDERING.md), E6), plus
  the four strongest lights (static and dynamic) per entity evaluated per vertex, plus
  per-vertex Blinn specular for armour and metal (section 10.2). Static lights lighting a
  monster are therefore dynamic per vertex, which is what makes monsters read correctly
  against lightmapped rooms.
- **First-person weapons**: per-vertex lights, the gloss environment pass, the flashlight
  and muzzle flash through the projected path; `weaponDepthHack` scales Z in the VU.

### 8.6 Fog and blend lights

Fog lights (3 in mars_city1) draw as id does: the surfaces inside the fog volume
re-emitted with the fog texture coordinate from the fog plane and `ALPHA 0x44`. Blend lights
(6 materials in retail) are a projected texture pass with the light's blend. Both reuse the
`world_lit` projective STQ path. GS per-vertex fog (`XYZF2.F`, `FOGCOL`) handles distance
darkening in large rooms for one extra setup cycle per fogged triangle and is enabled per
level by the cook.

---

## 9. Shadows

### 9.1 What BFG does

BFG draws stencil volumes per light: precomputed `_prelight_*` volumes for static lights
(267 in mars_city1, 4.35 MB in memory), static per-interaction volumes, and per-frame
dynamic volumes for animated models from silhouette edges (an imp has 946 vertices, 1,346
triangles and 2,031 silhouette edge records; its worst-case volume is 6,754 triangles). The
default backend algorithm is "preload plus Z-pass", which is Z-fail written only with
depth-pass and always-pass stencil operations, and plain Z-pass when the CPU proves the
viewer is outside the volume. Interactions then draw with stencil EQUAL 128.

### 9.2 What the GS can do

- No stencil, no face culling, no depth bounds, no polygon offset, no EQUAL.
- The destination alpha bit can be **set** and tested (`DATE`) but never incremented, so a
  1-bit stencil is wrong for overlapping or concave volumes (a character's arm in front of
  its body) and order-dependent.
- A **counting stencil** works in the red channel of a scratch colour target that shares the
  scene Z buffer: increment `ALPHA 0x80_00000068` (`Cs x FIX + Cd`), decrement
  `0x80_000000A1` (`(Cd - Cs) x FIX`), saturating. In the `PSMCT16S` scratch the channel
  holds 5 bits, so the draws use `Cs.R = 0x08` (one fragment moves the counter by one), the
  count saturates at 31, dither stays off, and the clear writes A = 0. A `PSMCT24` scratch
  (688,128 B at 512x448) counts in 8 bits if 31 overlaps ever prove too few. BFG's preload
  scheme maps exactly onto the two available depth tests:

| BFG draw | Stencil op | GS pass |
| --- | --- | --- |
| preload, front faces | DECR always | DEC at `ZTST ALWAYS` |
| preload, back faces | INCR always | INC at `ZTST ALWAYS` |
| Z-pass, front faces | INCR on pass | INC at `ZTST GEQUAL` |
| Z-pass, back faces | DECR on pass | DEC at `ZTST GEQUAL` |

  All INC draws run before all DEC draws so the saturating counter never clips at zero. The
  VU splits front and back faces by screen winding (two kicks with complementary ADC
  patterns). The counter is converted to the scene's alpha by one sprite that reads the
  scratch as a `PSMCT24`/`PSMCT16S` texture with `TEXA.AEM=1`, `TA0 = 0x80`, `TA1 = 0`
  (black with A clear gives alpha 0, any other colour gives 0x80), `TFX DECAL`, writing alpha
  only; the light passes then use `DATE=1, DATM=0`
  and mask their own alpha writes. With the `PSMCT32 + Z16S` scene the scratch is `PSMCT16S`
  (same format group, 458,752 B at 512x448).

### 9.3 The ladder

| Rung | Content | GS cost per frame (estimate) | VRAM | Fidelity |
| --- | --- | --- | --- | --- |
| **L0 default** | Static shadows baked into the lightmaps (section 8.2); planar and blob shadows for monsters and props from the strongest nearby light, drawn through the A-bit mask so overlaps darken once | 0.05 to 0.3 ms | none | no shadows from dynamic lights; matches BFG's weapon-light default |
| L1 | Projected shadow texture for the flashlight when "Flashlight Shadows" is on: caster silhouettes into a 128x128 target, projected onto receivers with STQ, `ALPHA 0x44`; no self-shadowing | +0.1 to 0.4 ms | +32 KiB | the player's shadow play in the beam |
| L2 stretch | Counter stencil for at most two dynamic lights per frame, chosen by coverage x intensity, reusing BFG's silhouette and Z-fail decision code | +0.1 to 1.3 ms, +0.1 to 0.2 ms VU1 | +458,752 B | BFG-equal for those lights |
| L3 reference | Every light's volume, prelight volumes retained | 1.6 to 3.9 ms for six lights, plus 1.2 to 4.9 MB of volume data | | parity; the validation reference for the baker |

Costs assume 50% of the manual's peak fill and are not measurements. L0 ships first; L2 is
scheduled after the frame budget is measured on hardware (section 19). L0's characters are planned in
detail in [CHARACTER_SHADOWS.md](CHARACTER_SHADOWS.md): a blob shadow first, then planar.

### 9.4 Counter stencil in code

```cpp
void shadow::Counter::RenderLight(dma::DisplayList & list, const LightView & light,
                                  const VolumeList & volumes)
{
    list.Direct(ClearScratch(light.scissor));                       // R := 0, DTHE off
    list.Direct(SetAlpha(kAlphaIncrement));
    for (const Volume & v : volumes)                                 // all increments first
    {
        if (v.renderZFail)
        {
            Draw(list, v, Faces::Back, ZTest::Always);
        }

        Draw(list, v, Faces::Front, ZTest::GEqual);
    }

    list.Direct(SetAlpha(kAlphaDecrement));

    for (const Volume & v : volumes)
    {
        if (v.renderZFail)
        {
            Draw(list, v, Faces::Front, ZTest::Always);
        }

        Draw(list, v, Faces::Back, ZTest::GEqual);
    }

    list.Direct(TexFlush());
    list.Direct(ResolveToSceneAlpha(light.scissor));                 // A := (R != 0) ? 0x80 : 0
    // the caller now draws this light's passes with DATE=1, DATM=0, alpha masked
}
```

`Draw` binds `vu::Program::ShadowVolume`, whose per-vertex work is the light-space
extrusion to the light bounds (finite, so the kernel can clip it), the screen winding sign
and the two ADC-patterned kicks. Volumes are clipped to the light bounds on the VU, which
replaces BFG's depth-bounds test; the one-unit bias away from the viewer moves into the
VU's Z.

---

## 10. Materials, normal maps and textures

### 10.1 Compiling materials to passes

The cook evaluates every material's stage list with id's parser (built into the tool) and
emits a pass table:

| Material feature | Retail count | PS2 pass |
| --- | --- | --- |
| bump + diffuse + specular interaction | about 4,600 materials | base pass with the cavity-baked diffuse (10.2); specular per class (10.3) |
| `alphatest` | 743 | `ATE=1, ATST GEQUAL, AREF` from the register, `AFAIL KEEP`; the coverage image is the diffuse CLUT alpha |
| blend stages (`add`, `blend`, `filter`, `gl_*` pairs) | about 1,100 stages | one pass each with the equivalent `ALPHA` row; `gl_dst_color, gl_zero` (modulate by colour) becomes `Cd x As` with the stage image's luminance in alpha |
| texture matrix (`scroll`, `rotate`, `scale`, ...) | 840 | 2x3 UV matrix in the pass constants, patched per frame when register-driven |
| `if` conditions, `parm`-driven colour | 329 / 1,601 dynamic | `EvaluateRegisters` on the EE, pass enable and colour patched |
| `texgen reflect` | 121 materials, 52 cube maps | per-vertex sphere-map ST on VU1 from a cooked 2D map (10.3) |
| `texgen skybox` / `wobblesky` | 17 / 9 | sky program: six quads with cooked faces, drawn first with Z writes off |
| `videomap`, `cameracubemap`, mirrors, `_currentRender` | 119 dynamic-image materials | mirrors and remote cameras are bounded subviews (13.3); `_currentRender` reads the frame buffer as a texture; cube cameras degrade to a static sphere map; `videomap` (PDA videos, screens, intro) has no Bink or `idCinematic` on the PS2 and shows a cooked still frame until a converted-video path exists (decision in 20.1) |
| `portalSky` surfaces | portal-sky maps (not mars_city1, whose windows show `textures/skies/commoutside`, a `texgen skybox` camera cube) | the sky program draws the sky area's cooked skybox in place of the nested scene; no second `RenderScene` |
| custom `vertexProgram`/`fragmentProgram` (heat haze, blood orb, enviro suit) | 61 | heat haze: frame-buffer texture with a per-vertex UV wobble; the rest degrade to their fixed stages |
| deforms (sprite, tube, eyeball, particle, particle2, flare, expand, move, turbulent) | 275 | section 13 |

Built so far (2026-11-21): the `add` row (as additive passes of opaque and alpha-tested
materials), `alphatest` (its register as `AREF`), and the `if`/`parm` row (folded at the cook for
the world's and merged entities' parms; time-driven registers evaluated on the EE). Section 6.3
describes them. The blend stages of translucent materials (`add`, `filter` and the modulates as
`Cd x As`, `blend`, and their diffuse lit per vertex) since 2026-11-25, also in 6.3.

The `texgen skybox` / `wobblesky` row (2026-11-23, D3TX v4). The cook takes the first sky material
(no diffuse stage, a stage reading a cube map along the view ray) and decodes its cube image's six
faces, which id stores already in GL's cube order and orientation. Each face becomes a one-level
texture (`sky_extent`, 128 by default, 256 in mars_city1's job: the sky is magnified on every
screen). The stage's colour
(parms folded, time at 0) rides in the D3TX's sky record, and every sky material is marked as
drawing it. The textured pass, before `BeginDepthPass`, draws the box: per face, the quad of
directions `normal ± sAxis ± tAxis` through the view-projection without its translation, cut on
the EE to the guard band and before the eye's plane, then a DIRECT triangle fan with perspective
STQ (S, T and Q over w), bilinear, clamped, depth neither tested nor written. Each sky surface
then writes depth alone (an alpha test every pixel fails, `AFAIL ZB_ONLY`) before the other
batches, so the box shows through it and nothing behind it draws. Wobblesky's turning is left out,
and the faces give way to the frame's diffuse textures (10.5).

The box replaces the clear colour as the backdrop: a pixel no surface covers shows the sky, as a
doorway without its door model does until entities draw (R4). Drawing it only through sky surfaces
would need a stencil the GS lacks (a destination alpha mark collides with the alpha every opaque
texel writes), or clipping every sky triangle against the six face frusta on the EE. Fill is one
textured full-screen layer in frames that see the sky.

### 10.2 Normal maps

The GS cannot evaluate `N·L` against a normal map per pixel, and emboss (two shifted
height passes) cannot be multiplied by the albedo afterwards because the GS has no colour x
colour blend. Measured against the retail data: 1,963 bump images, usually the same size as
their diffuse, with model textures holding 63% of the bump texels.

**Default: bake the normal map into the diffuse.** For each material the cook computes a
light-independent term per texel from the decoded normal (`sqrt(1 - x² - y²)` from the
DXT5 `wy` channels):

```cpp
// cook, per texel; L0 is the material's key light in tangent space, a cook policy
// (default normalize(0.3, 0.3, 0.9): mostly along the normal, a little from above)
float shade  = Clamp(Dot(n, L0) / L0.z, 0.5f, 1.5f);
float cavity = 1.0f + amplitude * (shade - 1.0f);      // amplitude per material class
diffuse      = Clamp(diffuse * cavity);                // before palettisation
```

This keeps the surface detail Doom's look depends on under the baked key light, costs
nothing at run time, and is identical to a separate modulate pass unless the amplitude must
change at run time. Three orientation variants (wall, floor, ceiling) are available per
material where the key direction matters.

**Stretch: palette-indexed normal maps relit per draw** (TimeSplitters 2's unfinished bump
mapper): a `PSMT8` normal texture whose 256-entry CLUT is rebuilt per draw with
`alpha = N_i·L`, written into the destination alpha, followed by `diffuse x Ad`. It is
exact per pixel for one light direction per patch, so it fits rigid weapons, the flashlight
("headlight" case) and world patches under 128 units; it needs `PSMCT32`. It is a spike,
not a default (section 19, R5). Planned for weapons and characters (2026-12-17): in object space with one light
transform per batch, [BUMP_MAPPING.md](BUMP_MAPPING.md).

Built (2026-11-21): `BakeCavity` (`texture_pack.cpp`) with the key light (0.3, 0.3, 0.9) and one
amplitude per map (1.0 for mars_city1, `textures.cavity` in the job), sampling the normal map
bilinearly at the diffuse's size. The baked texture keeps the PSMT4 or PSMT8 its unbaked image
qualifies for: the shading's extra colours would otherwise promote some to PSMT8. Captures with
and without the bake: [cavity-bake-comparison.md](../reference/cavity-bake-comparison.md).
Since 2026-12-12 one factor per texture keeps its mean brightness (curved surfaces' normals tilt away
from the key light more than toward it, and faces came out darker), and the bump image of an
`addnormals( a.tga, heightmap( b.tga, N ) )` program is found: id names it with every `.tga` removed,
and the cook had removed only the last, scale and all, so 136 textures (most characters' heads and
bodies) were never baked.

### 10.3 Specular and gloss

- **Per-vertex Blinn** for characters, weapons and props: `c² = (N·S)² / (S·S)` with
  `S = normalize(L) + normalize(V)` needs one DIV, then `c^10 = (c²)^5` in three
  multiplies. Folded into the base pass as white through `TFX HIGHLIGHT2` with the specular
  scalar in the vertex alpha: zero extra passes. Tinted specular (`specularmap` colour) is
  one additive pass with the specular map as texture.
- **Gloss and environment** for metal classes (Black shaders 4/7/8): the cook derives a
  gloss mask from the specular map's luminance into the diffuse CLUT alpha; context 1 draws
  the base and writes that alpha, context 2 adds a view-space sphere-mapped environment
  (`ALPHA 0x58`, no Z write). The 52 retail cube maps convert to 64x64 or 128x128 `PSMT8`
  sphere maps (under 1 MB in total). In the `PSMCT16` profile the mask is binary.
- World surfaces get no specular by default; glossy world materials (specular luminance
  above a threshold) may opt into the environment pass.
- **As built (VX3, 2026-12-15): reflections as their cube's average.** A stage that adds a cube map
  reflected off the surface (`texgen reflect`, `add` or `gl_dst_alpha, gl_one`) cooks into one additive pass:
  its texture is the cube's average colour over its six faces, times the alpha of the `maskcolor` stage's
  image a `gl_dst_alpha` stage reads (that stage drawing nothing of its own), or flat without one; its colour
  is the stage's, Parm nodes kept on entity quads. Glass (`textures/glass/*`, the fridge and medical
  cabinets), the outside panels, `chiglass1blue`, the shattered glass and the posters draw it. The heat haze
  over glass stays out (`_currentRender`). The view-space environment pass above would replace it.

### 10.4 Texture format: GSTX version 2

**Retail census** (`src/tools/scripts/texture_census.py`, 2026-11-08). The usage is the
`#__UU` digits of the generated name (`textureUsage_t`):

| Usage | Encoding | Retail images | Retail Mtexels | mars_city1 images | mars_city1 Mtexels |
| --- | --- | --- | --- | --- | --- |
| diffuse | DXT5 YCoCg | 2,635 | 164.7 | 498 | 22.7 |
| bump | DXT5 normal map | 1,963 | 147.6 | 434 | 21.8 |
| specular | DXT1 | 2,035 | 130.2 | 418 | 19.0 |
| default (particles, GUIs, decals, blend stages) | DXT5 | 1,863 | 101.7 | 403 | 6.9 |
| coverage | DXT1 green-alpha | 261 | 11.8 | 56 | 0.9 |
| default cube maps | DXT5, six faces | 19 | 9.1 | 7 | 2.5 |
| font | DXT1 green-alpha | 6 | 5.5 | 0 | 0 |
| light (falloff and projection images) | RGB565 | 81 | 1.5 | 13 | 0.2 |

Five encodings and RGB565 cover all 8,863 retail images; `RGBA8`, `L8A8`, `LUM8`, `INT8` and
`ALPHA` never occur. The cook needs three decoders beyond the DXT1/DXT5 ones the UI already
has: YCoCg DXT5 (diffuse), normal-map DXT5 (bump, read only by the cavity bake) and RGB565
(light images). Coverage images exist because YCoCg spends the alpha channel on luminance:
an alpha-tested diffuse brings its coverage as a separate image, and the cook merges it into
the CLUT alpha. Bump and specular images never reach the GS (cavity and gloss bakes), so
the GS samples diffuse, default, light images, sphere maps converted from the cube maps, and
lightmaps. 150 retail images are not powers of two (143 of them `default` GUI art) and are
resampled to the next power of two.

**What the reference games ship.** Black's texture object carries a complete upload chain
(`BITBLTBUF`, `TRXPOS`, `TRXREG`, `TRXDIR`, `IMAGE`) and the `TEX0`/`TEX1`/`MIPTBP1`/`MIPTBP2`
values to sample it, all with block addresses relative to 0; the texture manager adds the
allocation's base. Its 4- and 8-bit textures are uploaded as `PSMCT16` and `PSMCT32` and
sampled as `PSMT4` and `PSMT8`: the two formats of each pair share a block layout, so the
bytes on disc are already in the order GS memory holds them, and the faster 16/32-bit
transfer does the swizzle. Mip levels sit beside level 0 in the same pages, each at its own
block address. TimeSplitters stores every texture as `PSMT8` with a 256-entry `PSMCT32` CLUT
in CSM1 order, levels pre-swizzled for a 32-bit upload, and uploads them inside the VIF1
chain with `FLUSHA; DIRECT` when a material needs one.

**Adopted: the file is the texture's GS memory image.** The cook lays out every mip level and
the CLUT in one run of N 256-byte blocks starting at block 0, writes the texels through an
emulation of the GS's own addressing for the format `TEX0` samples (`PSMT8`, `PSMT4`, or
`PSMCT32`/`PSMCT16` for direct colour), and stores those N blocks as the `PSMCT32` words a
transfer into a 64-wide (`DBW 1`) buffer writes. In a `DBW 1` `PSMCT32` buffer pages stack
vertically and the blocks of a page run in Morton order (`x0 y0 x1 y1 x2`), so blocks
`[0, N)` are at most seven rectangles: whole pages in runs of at most 32 (an `IMAGE` tag holds
32,767 qwords), then 32x32, 32x16, 16x16, 16x8 and 8x8 pixels for the set bits of `N mod 32`.
`TRXPOS` addresses 2,048 rows, which caps a footprint at 2,048 blocks (512 KiB): a 512x512
`PSMT8` texture with every mip and its CLUT takes 1,370. The upload is one `BITBLTBUF` (`DBP` = the allocation,
`DBW 1`, `PSMCT32`) the runtime writes into the display list, then a REF of the cooked GIF
stream (per rectangle an A+D tag with `TRXPOS`, `TRXREG`, `TRXDIR`, an `IMAGE` tag and the
words) under `DIRECT`, then `TEXFLUSH`. The EE never touches a texel: no swizzle, no
palette reorder, no decode, no RLE, no copy. The upload path does not depend on the format,
and every texture moves as a 32-bit transfer, the fastest one according to both games
(not measured here; R9 measures upload volume on hardware).

Because GS addresses are the base pointer plus page and block offsets, an image cooked at
block 0 is valid at any block. The register templates are cooked with relative addresses and
relocated once per upload into the residency record:

```cpp
tex0    = cooked.tex0    + base * (1ull | 1ull << 37);              // TBP0 and CBP
miptbp1 = cooked.miptbp1 + base * (1ull | 1ull << 20 | 1ull << 40); // TBP1..TBP3
miptbp2 = cooked.miptbp2 + base * (1ull | 1ull << 20 | 1ull << 40); // TBP4..TBP6
```

No field overflows, since every relocated address stays below block 16,384 (4 MiB). The
pass table ORs in what belongs to the pass: `TCC`, `TFX` and `TEX1`'s `L`/`K` LOD terms.

Layout rules:

- Power-of-two levels up to 512 (`TW`/`TH` up to 9), `MXL` up to 6; each level's `TBW` is the
  smallest width covering it, even for `PSMT8`/`PSMT4` (the GS manual's 128-texel rule).
- Each level and the CLUT take the lowest block address where every block they occupy is
  free, found by the same emulation, so small levels fill the holes larger ones leave (a
  64x16 `PSMT8` level occupies blocks 0, 1, 4 and 5). Square textures leave none: a 256x256
  `PSMT8` texture with mips down to 8x8 and its CLUT is 346 blocks (88,576 bytes against
  65,536 for level 0), a 128x128 `PSMT4` one 45 blocks, and a 64x64 `PSMT4` one with three mips
  lands exactly where Black's `bg1_asr_shl` has them (blocks 0, 8, 10, 11). A 256-entry CLUT is a 16x16 `PSMCT32`
  tile in four consecutive blocks, a 16-entry one an 8x2 tile in one block; CSM1, `CPSM
  PSMCT32`, `CSA 0`, and `CLD 1` on every bind as today.
- One CLUT per texture, inside its footprint. Texture and CLUT are one allocation, upload
  together and evict together; `tex::BindPair` and the shared CLUT pages are not needed for
  world textures.
- The constant-alpha CLUT variant (section 8.4) is dropped: lit and additive passes clear
  `TEX0.TCC`, so `MODULATE` takes the vertex alpha (`Av = Af`) and a gloss alpha in the CLUT
  never scales them. Alpha-tested materials keep `TCC 1`; their coverage is 0 or 0x80.

```cpp
struct GstxHeaderV2            // 96 bytes (static_assert), little-endian; the stream follows at 96
{
    u32 magic;                 // 'GSTX'
    u16 version;               // 2
    u16 headerBytes;           // 96
    u16 width, height;         // level 0, powers of two up to 512
    u8  psm;                   // TEX0.PSM: PSMT8, PSMT4 (PSMCT32, PSMCT16 admitted)
    u8  levels;                // 1..7 (MXL + 1)
    u8  usage;                 // diffuse, default, light image, sphere map, lightmap
    u8  rectangles;            // in the stream, 1..7
    u32 blocks;                // N, the GS footprint in 256-byte blocks
    u32 streamQwords;          // 5 tag qwords per rectangle + 16 x N data qwords
    u32 streamFnv;             // FNV-1a of the stream
    u32 headerFnv;             // FNV-1a of the header with this field read as zero
    u64 tex0, tex1;            // relative to block 0; CLD 1, CSM1, CPSM PSMCT32
    u64 miptbp1, miptbp2;      // levels 1..6, relative to block 0, unused fields zero
    u64 clamp;                 // REPEAT or CLAMP per axis
    u8  reserved[24];
};

static_assert(sizeof(GstxHeaderV2) == 96);
```

Every load, in every build, checks the header, its FNV and the registers: the formats, `TW`/`TH`
against the size, `MXL` against the levels, even `TBW`s, every level's last block
(`TBP` plus the block of its last texel, the maximum since GS block numbers grow with x and
y) and the CLUT inside `[0, N)`, and the stream's tags (each rectangle in Morton order, exactly
the shape above, together covering `[0, N)`). Corrupt tags could hang the GIF; corrupt texels
cannot. So the payload's FNV is checked by the cook's reader and on the target only in
assertion builds, which keeps a streamed area ring's load from hashing a megabyte of texels
in release. The loaded file is the upload source as it stands, 64-byte aligned and written
back once (`SyncDCache`) after the read. The EE copy is the VRAM footprint plus 96 header
bytes and at most 560 tag bytes.

The cook's emulation (`src/tools/assets/gs_memory.cpp`) reproduces TimeSplitters' published
`PSMT8` unswizzle for levels up to 256x128 across pages, and `texture_format_tests` holds the
cook's reader and the target's validator (`ps2/renderer/texture_format.cpp`) to each other.

The first cook (`asset_reexport world` with a `textures` section, 2026-11-08) takes each world
material's first diffuse stage, merges the coverage image into the palette alpha when the stage
alpha-tests, and packs the files by material into `<map>.d3tx`. mars_city1 at Q2: 258 textures for
261 of 287 materials, 186 `PSMT4`, 1,976,832 bytes of VRAM for the whole map, median RMSE 1.3.
Retail RGB565 light images are stored high byte first, unlike every other BIMAGE payload.

The UI keeps GSTX v1, whose placements and region clamp serve atlases; moving the UI pages
to memory images belongs with R8.

### 10.5 Residency and streaming

- VRAM texture arena: whatever the frame-buffer profile leaves after lightmap atlases,
  CLUT pages and the optional shadow scratch (1.18 to 1.64 MB in the `PSMCT32` profile at
  512x448, section 16.2), shared with the UI images and glyph sets. The current allocator (`vram.*`,
  page-granular first-fit with generations) grows a block-granular footprint
  (`TextureFootprintWords`, quake2-ps2) and LRU eviction with pinning of textures referenced
  by the chain in flight.
- The EE keeps decoded copies only for the **area ring** (the visible area and its portal
  neighbours): mars_city1's worst 1-ring is 0.88 MiB of colour textures at the balanced
  policy (halved, half of them `PSMT4`, with mips), 0.37 MiB on average. Textures outside
  the ring are loaded from the level package when an area becomes visible, prefetched one
  portal ahead. The budget per portal crossing is that worst ring against the measured
  read rate of each device (`host:`, USB, HDD; gate R2 records them). A miss draws without the
  texture; only a jump stalls the frame (as built, 2026-11-24: "Streaming as built" below).
- Uploads ride inside the VIF1 chain: `FLUSHA`, a `DIRECT` block with the texture's
  `BITBLTBUF`, a REF of its cooked stream under `DIRECT` (10.4), then `TEXFLUSH`, in the order
  the frame needs them (TimeSplitters). This keeps PATH2 and PATH1 ordered with no
  arbitration hazards. Moving uploads to PATH3 with `MSKPATH3` interleaving (Black) is an
  optimisation for gate R9 if upload volume ever stalls the chain.
- A world texture and its CLUT are one allocation of whole blocks (10.4); every textured
  `TEX0` writes `CLD 1`, as the GSTX path does today, until CBP caching is measured worth its
  hazards. The UI's GSTX v1 pages keep their separate CLUT textures and `BindPair`.
- Lightmap pages (2026-11-08) travel in the map's D3TX (version 2: a page table after the texture
  table, the pages GSTX v2 usage `Lightmap` flagged as such) and share the textures' arena and LRU;
  a batch whose page cannot become resident draws without its lightmap pass.
- **Residency is planned per pass (2026-11-23).** The scene names the areas a pass will draw before
  it begins; the pass makes their textures and pages resident first, in draw order, and never
  evicts them while it draws. A view whose new textures do not fit the free ranges evicts
  everything it does not need; if the rest still cannot be placed around the textures staying (a
  simulation on a copy of the free ranges decides), the arena empties and takes the planned set in
  draw order, which packs it without holes (a repack, counted). Placement is best fit. PAL's north
  view (99.8 % of a 640 KiB arena) fits only so: its first-fit history happened to pack before the
  sky's faces changed the order. At a pass's start no batch of its chain names a texture yet, and
  the chain in flight finishes before this one's uploads run, so any texture may move then.
- **Mid-pass eviction (2026-11-25).** A view whose planned textures exceed the arena even empty (an
  overflow) is not repacked each frame, which would upload the whole arena again. What the pass does
  not need leaves, the planned textures already resident stay, and the rest come in as their batches
  draw:
  - **The victim.** When nothing outside the pass can give way, a batch's diffuse or page evicts the
    resident texture whose next use in the pass's plan is furthest (Belady's choice: the plan lists
    every batch's two textures in draw order, and `AdvanceBatch` walks it, pinning the current
    batch's pair).
  - **Why no stall is needed.** The GS runs the chain in order, so the upload into the victim's blocks
    lands after every batch drawn with it (`UploadImage` FLUSHes PATH1 and PATH2 first). The EE never
    waits.
  - **State blocks.** The one hazard is a state block the pass already REF'd: the DMA reads it when
    the chain runs, so rewriting it would move earlier batches too. A texture reloaded elsewhere
    within the pass takes a moved block from a per-context pool of 128, shared by its later batches.
  - **Measured.** PAL's north, doorway and corridor views with mars_city1's merged props need about
    791 KB against a 655,360-byte arena. They now draw every diffuse texture and page: four passes
    of the north view uploaded 1.62 MB with 152 mid-pass evictions. The jump frame loads the whole
    set, so about 280 KB a frame in steady state, a few milliseconds of GIF time on hardware
    (unmeasured: PCSX2 charges no upload).
  - **Order and reach (2026-11-25):**
    - The pass draws its batches grouped by texture and page rather than area by area, in the same
      order every frame, so coplanar surfaces never trade places. Material passes follow, and the plan
      covers them.
    - Material passes and the sky box evict through the plan like the batches: every view draws its
      glows and sky again.
    - A texture the pass needs no more ranks by its first use in the plan, as if the next frame
      repeats it, so a frame ends holding what the next one needs first. That cut PAL's uploads by a
      fifth to a third.
  - **The budget this exposes.** With the GUI and skinned props merged too, PAL's views need about
    twice the arena (area 2 alone 898 KB before the sky, the north view 1.13 MB, against 655,360
    bytes). The gate's PAL views uploaded close to 1 MB a frame, which no ordering can bring far below
    the overflow.
  - **The whole texture range (2026-11-25).**
    - The arena no longer leaves 256 KiB to the UI; it takes every free page of the range.
    - A UI texture that finds no room fences first, then the arena gives back its end (`YieldVram`,
      registered with `tex::SetVramYield`), evicting the world textures there. That is never done
      while a world pass is being built.
    - UI textures not bound for 30 frames release their pages (`tex::ReleaseIdle`). The arena grows
      back over free pages after its end at each pass start (`GrowArena`, `gs::ResizeVram`). Their last
      readers were long-finished chains, so this needs no fence.
    - The arenas grow to 1,327,104 bytes in NTSC and 917,504 in PAL at 640 wide, 32/32. The gate's
      uploads per view fell by a third to a half.
    - The hardware frame log decides what PAL needs next: a tighter policy for prop textures, PAL in
      game at 32/16, or smaller copies past an upload budget.
- Give-way order: the sky's faces first (evicted even after the pass drew them, since their `TEX0`
  travels in the chain's own DIRECT data, not in a cached state block), then material pass
  textures, then the least recently drawn. Until 2026-11-25 the sky took only free space or textures
  the previous pass did not draw; it now evicts through the plan like a batch, so it always draws
  and what it displaces reloads later in the pass.
- **Texture dictionaries (noted 2026-11-08; measured and set aside 2026-11-24).** Black groups a
  file's textures into dictionaries (`docs/formats/textures.md` in black-re): GLOBDATA, LEVELDAT and
  per-unit ones, each read once and relocated in place (`ResDict_Relocate`). This plan meant to load
  the area ring the same way: one dictionary per segment of areas, plus a level-common one. Measured
  on mars_city1 (56 areas joined by 55 portals, nearly a tree, 295 textures, 3.03 MB of texture files),
  dictionaries lose to single textures, because the map reuses one wall set almost everywhere:
  - Segments that own their textures outright leave 2.36 MB of the 3.03 MB in the common dictionary
    at any segment size from 64 KB to 768 KB.
  - Segments that each copy their own textures (common = textures that at least K areas use, plus the
    pages and the sky) hold at least 2.2 MB for the worst area and its neighbours, against
    1.65 MB + the 0.33 MB sky for single textures (0.99 MB on average). The files also grow
    (3.3 MB at K = 3, 12 MB at K = 99).
  The level streams **one texture at a time** instead (below). A single VRAM layout per segment goes
  with the dictionaries; the arena's best fit and repack keep the VRAM side.
- **Streaming as built (2026-11-24).**
  - **What stays in EE memory.** The map's D3TX stays on the drive but for its header and tables
    (12,504 bytes for mars_city1). Each texture's GSTX file is read whole into its own 64-byte aligned
    copy, validated as it lands (`tex::ValidatePackTexture`; the payload hash only in assertion
    builds), and uploaded from there as before.
  - **The background loader** (`system/aio.h`, quake2-ps2's) reads 32 KB chunks on its own thread,
    one priority below the main thread. It runs while the main thread sleeps, which the present's
    vsync wait now does (a vblank interrupt semaphore, `gs.cpp`).
  - **What each pass asks for.** At its start (`world::BeginTextures`) the pass lands the reads that
    finished, then requests what it lacks:
    - the textures of the areas it draws (the cook's per-area list: diffuse, material passes, pages,
      and the sky's faces where a material shows it), at high priority;
    - then those of the view area and its portal neighbours, at low priority.
    The requests of one area go in file order. The cook lays the files out as the lightmap pages, the
    sky, then a portal walk from area 0 that places each area's new textures in batch order. 43% of
    an area's requests then start where the last one ended, so the loader skips their seek (9% in
    index order with the requests unsorted).
  - **A miss draws as a VRAM fallback.** A texture whose read has not landed is left out like one the
    arena cannot hold: untextured, unlit, or without its pass or sky face. The pass waits instead
    after a **jump**: the package's first pass, a view area that is neither the last one nor its
    neighbour (a teleport, a load), or textures or lightmaps switched on. The gate's views are all
    jumps and capture exactly what the whole-file load drew.
  - **The copy budget.** Copies beyond 2 MiB leave, least recently wanted first, but never one the
    pass wants, one being read, or one a chain still uploads from (`dma::ChainDone`; chains are
    numbered as they are kicked). A texture can stay in VRAM after its copy leaves, and is read
    again only if the arena evicts it.
  - **Measured.** The retail gate (PCSX2, `host:`, both standards) peaked at 1,213,888 bytes of
    copies, against 3,047,744 for the whole package, with no misses or refused reads. Three passes
    waited, 47 ms in all. Read rates on USB and HDD, and the prefetch's reach on a console
    (quake2-ps2 measured 41 ms per 32 KB chunk on a USB stick), are gate R2's hardware items.
  - **Gathered reads (2026-11-26).** The first console frame log showed the reads latency-bound: 8.4
    KB a read, almost each after a seek, 33 ms a read from USB and 12 ms from the HDD. A pass now
    gathers its missing textures (the drawn areas', then the view's and its neighbours'), sorts them
    by file offset, and sends each run of neighbouring files as one loader request:
    - **Limits.** A run is at most 128 KiB of the file and 32 textures, and it reads through gaps of up
      to 16 KiB (textures already in, or not wanted) rather than seek. At most 16 runs and 64
      textures are queued.
    - **On the loader thread.** A gathered request reads its range a 32 KB chunk at a time into the
      loader's own buffer and copies each texture's bytes into its copy there (`aio::Piece`), in time
      the main thread sleeps.
    - **Copies.** Each texture keeps its own copy, so the copy budget and its order are unchanged. A
      texture lands as soon as the chunks holding it have (`aio::Progress`), not when its whole run has.
    - **In PCSX2.** The retail gate's session took 168 read calls and 93 seeks for its textures,
      against 236 and 154, for 6% more bytes; its tour missed 156 draws against 159.
  - **Open:**
    - Prefetch one portal deeper if console runs show misses.
    - The lightmap pages are shared by nearly every area: per-segment pages would let them stream too.
- **Packets streamed by area (2026-11-30).** The world's batch packets follow the textures (the memory
  plan's step 8):
  - **The file.** D3WD v7 puts the packets last, each area's batches' packets together, with their FNV
    in the area record and each batch's area in its record (`world.h`). A map's world reads
    everything before them, 1,997,824 of mars_city1's 5,777,248 bytes (`world::Open`); each area's
    packets are read whole into a 64-byte aligned copy of their own and validated as they land
    (`ValidateAreaPackets`: the area's checksum, then each batch's VIFcodes against its header). The
    core test still reads a world whole (`world::Load`), its packets held in place.
  - **A miss stalls.** Geometry has no fallback: a pass waits for the areas it draws, as the textures
    wait after a jump. An area refused (a read error or bad packets) is left out of every pass.
  - **The read-ahead** starts from the areas the pass draws and the view's, then those one portal
    further, up to three, nearest first, while their copies fit a 1.5 MiB budget: an area becomes
    visible only through a portal of one already drawn. Around the view's area alone (two portals,
    1 MiB), mars_city1's tour waited in 50 passes, mostly for areas three to five portals away.
  - **Copies leave** least recently wanted first, never one this pass wants or a chain still REFs
    (`dma::ChainDone`). A read-ahead never takes a copy wanted in the last 60 passes, only an area a
    pass draws does: without it, a view turning back and forth read 24.8 MB for 3.8 MB of packets.
  - **Measured** (PCSX2, the whole tour): 91 areas read (6.04 MB), 84 of them ahead of the pass that
    drew them, two passes waited (33 ms), copies at 1.42 MB on average and 1,572,480 bytes at peak.
    The retail gate's views held 678,912 at most. A console's USB read of a large area (411 KB) would
    take about 0.4 s: R2's frame log will say whether the read-ahead keeps up there.

---

## 11. Animation and skinning

### 11.1 Data

Retail: 257 skinned meshes (mars_city1 ships 50 with up to 62 joints per model and 47 per
mesh; the campaign maximum is 131 joints and 115 per mesh), four weights per vertex with
byte joint indices, bind-pose model-space positions, and 2,681 animations at 24 Hz storing
only animated components (1.4 of 6 per joint and frame on average) as float32.

Cooked formats:

- **Skinned mesh** (`.d3sk`): batches of at most 40 vertices with a **joint palette** of at
  most 24 model-global joints (4 qwords each, column-major 3x4 for `mulax/madday/maddaz/maddw`),
  vertices re-indexed to palette slots. Triangles are sorted by joint set before batching:
  duplication is 1.41 to 1.51x at caps of 64 and 48 against 1.61x without the sort; palette
  size between 16 and 32 changes the result by under 3%, the vertex cap is the binding limit
  (the simulation at a 40 cap and a 12-joint palette gave 1.58x). Vertices are split into
  weight classes (one weight 57%, two 26.5%, three or four 16.7%) so the rigid kernel skips
  blending. The whole mars_city1 plus common set is about 1.7 MiB at 24 to 28 bytes per
  vertex, unverified at the 40 cap with the class split.
- **Animation** (`.d3an`): id's sparse structure with `s16` components (quaternion xyz over
  32767, translation through a per-channel range), `w` reconstructed as `CalcW` does. A
  62-joint monster costs about 174 bytes per frame; the mars_city1 manifest set is 8.24 MiB
  against 16.47 MiB of retail floats, of which 3.69 MiB are cinematics longer than 300
  frames that stream.

### 11.2 Joint pipeline per frame

```
EE (game, idAnimator)             VU0 macro mode                        VU1 (per batch)
 blend quats/translations  ───▶   quat → 3x4 matrix per joint         palette[k] x bindInverse
 (idAnimBlend, as today)          parent chain multiply               arrives in the batch's input half
                                  x inverse bind pose                 (double-buffered with the vertices)
                                  write palette qwords into the
                                  scratchpad display list (CNT payload)
```

The joint array stays game-owned (`renderEntity_t.joints`). The quaternion conversion and
parent chain are `SIMDProcessor->ConvertJointQuatsToJointMats` and `TransformJoints` in
the game's animator, so the PS2 SIMD processor implements them in VU0 macro-mode asm
(`vec_mat.h` patterns: `lqc2`, `vmulax/vmadday/vmaddaz/vmaddw`, `sqc2`). The renderer's
`joints x invertedDefaultPose` product stays on the EE as `jointsInverted`, which the CPU
traces read, and the batch palettes are gathered from that array. A 62-joint model is about
2 to 4 k FMAC operations per frame, cheap. Per-batch palettes are
gathered from the joint array by palette index and written into the display list, so the
VIF unpacks them into VU memory ahead of the vertices with no extra DMA tag.

### 11.3 Skinning kernels on VU1

```
model_skin4, per vertex (software pipelined, 2 vertices in flight):
  lq      fPos, 0(iVert)   ; s16 xyz widened, w = ADC
  lq      fNrm, 2(iVert)   ; s8 normal
  ilw.x   iJ0, 3(iVert) ... iJ3            ; palette offsets, cooked as slot x 4 (the VU has no shift)
  lq      fW,  4(iVert)                    ; weights as 0..256 integers, cooked to sum to 256: itof8 gives the fractions
  iaddiu  iM0, iBase, kPalette ; iadd iM0, iM0, iJ0   (4 qw per joint)
  mulax   ACC, m0c0, fPos[x] ; madday ACC, m0c1, fPos[y] ; maddaz ACC, m0c2, fPos[z] ; maddw fP0, m0c3, vf00[w]
  ... same for joints 1..3, each scaled by its weight: mulx.xyz fP0, fP0, fW[x] ... add
  normal: 3x3 part only, renormalised with one RSQRT per vertex (or per two vertices)
  then as model_rigid: transform, lights, specular, emit
```

The rigid kernel is one matrix and no weights; the two-weight kernel skips joints 2 and 3.
Kernel selection is per batch, so a monster is three programs' worth of batches sorted by
program (section 7.3). Skinned shadow volumes (L2) skin positions with the same palette in
`shadow_volume`.

### 11.4 Traces and gameplay

`ModelTrace` and hit-location joints keep id's CPU path over each mesh's `idDrawVert`
mirror, skinned with `jointsInverted` (game joints x inverted default pose) through
`staticModelWithJoints`, as `tr_trace.cpp` does today.

---

## 12. VU0 and the scratchpad

### 12.1 The display list lives in the scratchpad

Black builds every DMA tag and VIF/GIF payload in the 16 KiB scratchpad and drains 8 KiB
bursts to main RAM with `fromSPR` DMA. Adopted:

```cpp
namespace ps2::renderer::dma
{

class DisplayList                 // one per frame ring, reusable component
{
public:
    // Reserve 'qwords' of contiguous payload in the scratchpad half being filled.
    // When the half is full, start a fromSPR burst to the main-RAM ring and switch halves.
    qword_t * Reserve(u32 qwords);

    // Tag helpers: CNT (payload follows), REF (data elsewhere), CALL (sub-chain, depth <= 2),
    // each carrying two VIFcodes in the tag's upper half (TTE).
    void Cnt(u32 qwords, u32 vif0, u32 vif1);
    void Ref(const void * data, u32 qwords, u32 vif0, u32 vif1);
    void Call(const void * chain, u32 vif0, u32 vif1);
    void Direct(const GsRegisterBlock & block);        // DIRECT with an A+D GIF tag
    void End();                                        // END tag, final drain

private:
    qword_t * m_spr[2];        // 0x70000000 halves, 8 KiB each
    u32       m_ring;          // main-RAM ring write offset, uncached view
    ...
};

}
```

- CNT, REF and CALL carry the content, so the drained list is position-independent and
  needs no address patching; the chain ends with END and program sub-chains end with RET.
  Implemented 2026-11-03 (`dma_list.{h,cpp}`, `dma.cpp`): each frame's chain starts at
  offset 0 of its own ring and a ring that fills mid-frame kicks, waits and restarts at 0
  (the `drains` statistic) instead of wrapping through a NEXT tag, so the two rings need no
  wrap tag and an overflow is a counted restart rather than silent corruption.
- Since 2026-11-04 the tag helpers above are private: draw code calls named commands
  (`BeginDirect`/`EndDirect`, `FlushPaths`, `SetFrameConstants`, `SetProgram`, `DrawBatch`,
  `UnpackBatch`, `EndBatches`), each of which reserves its own ring room and writes its own
  tags and VIFcodes. The list holds the bound program and the pending batch's MSCAL, which
  rides in the next tag or in the chain's terminator. The `gs` draw functions take the list as an
  explicit parameter; the encodings (`dma::Store*Tag`, `PhysicalAddress`, `Uncached` in
  `dma.h`, VIFcodes in the host-safe `vif.h`) are shared with the VU program manager's
  prebuilt MPG chains and the D3WD packet validator.
- The ring is written by DMA, never by the EE, so no D-cache flush is needed per frame; the
  EE writes only to the scratchpad (uncached). Dynamic per-frame data (joint palettes,
  light blocks, particle vertices) is written into CNT payload in the scratchpad rather than
  into cached main memory, which removes the `FlushCache(0)` per kick the 2D path pays now.
- Two chain rings of 384 KiB each: quake2-ps2's heaviest frames reached 500 to 660 KiB at
  about 60 batches per frame because its vertices rode in the chain; here vertices are
  REF'd, so a world batch costs about 9 qwords (tags plus header) and a skinned batch adds
  its palette (up to 96 qwords). At about 900 batches with 250 skinned the list is roughly
  250 to 400 KiB; the rings are sized from the measured peak at R4 and palettes move to a
  separate REF'd buffer if they dominate.
- The `fromSPR` DMA alternates bus cycles with the EE; a burst of 8 KiB takes a few
  microseconds and the EE keeps filling the other half.

### 12.2 VU0 macro mode

Used for exactly the work it is good at and where quake2-ps2 has measured asm: 4x4 matrix
products (view, projection, per-entity MVP), frustum tests of batch bounds (eight corners
against the frustum matrix with one `Transform` each and a mask AND), joint matrix
composition (11.2), and the light-set ranking's dot products. Rules from
[vu-microprograms.md](../../.claude/rules/vu-microprograms.md) apply: `$vf` register
prefixes, `"f"` constraints for floats, fused blocks to hide FMAC latency, no host fallback,
proven with the scratchpad test-ELF recipe before replacing scalar code.

### 12.3 VU0 micro mode, optional

VU0's 4 KiB data memory holds 256 qwords. Candidates for a micro program started with
`VCALLMS` from the game thread: particle simulation for the heaviest effects, or blending
animation channels for several entities. Both are experiments after R7; the EE must use the
`.ni` COP2 forms around a running micro program or it stalls, so the win is not guaranteed.

---

## 13. Particles, decals, GUIs, subviews, fog and post-processing

### 13.1 Particles and deforms

id regenerates particle quads on the CPU every frame (`Model_prt.cpp`), four `idDrawVert`
per quad. On the PS2 the particle stage runs its RNG and age logic on the EE as today, but
emits **one 16-byte record per particle** (position, colour, size, rotation, UV frame) into
the display list; `vu::Program::Particles` billboards it into a SPRITE or two triangles. The
mars_city1 manifest's particles average 21 quads per declaration, 81 at most; the whole
pass is small. The particle and particle2 deforms feed the same program; sprite and tube
deforms are the same program with an axis; flare, expand,
move and eyeball deforms stay EE-side (few vertices); the four `turbulent` materials get a
VU UV wobble.

**As built (P1, 2026-12-14):** the EE draws the quads id already builds there, without the VU program
above. The world cook adds the stage materials of every particle system the map's entities and every
class name (a value ending `.prt`), and of the models and particles of the fx declarations those values
name (`func_fx`): 107 systems and 67 materials in mars_city1 (`particle_systems`, `particle_materials`
in the cook's report). `CollectModels` takes an entity whose model is an `idRenderModelPrt` (emitters,
`model_detonate`) or the smoke's snapshot model (`idSmokeParticles`: muzzle smoke, impact smoke, blood
puffs), runs `R_EntityDefDynamicModel` for its quads, and writes them as list packets of 12 quads a pass
of each material (`AddParticleSurface`, 32 KB of packets a drawing context) under the entity's matrix and
`modelDepthHack`, drawn in the translucent pass phases. The materials take id's quad colours through
`vertexColor`: an add or alpha pass multiplies its colour by them, a darken pass (blood) takes them as its
strength in the vertex alpha, as the decals do. A deformed material or one with no cooked pass (heat haze,
`_currentRender`) is left out and named. In PCSX2's debug build a view of 116 quads took 1.3 ms of id's
build and a view of 232 took 1.9 ms (`particle_us` on the `MODELS` line). The VU program stays the plan
if a console's frame log asks for it.

**As built (SP1, 2026-12-14): entity quads.** id colours some small translucent surfaces by their entity's
shader parms: light flares (`deform flare`, `colored`, `if ( parm7 == 0 )`), sprite flares and door lock
lights (red or green by `parm7`). The merge keeps them out of the world (`SurfaceStaysWithEntity`); the cook
now writes each as a quad in its entity's model space, named by the entity, into the map's `<map>.d3eq`
(`ps2/renderer/quad_format.h`, `RecordEntityQuads`): 488 in mars_city1, 51 KB, flares with their spread
(id's deform register, evaluated with the entity's spawn parms). Their materials join the D3TX with their
Parm nodes kept (D3TX v10, `kPackPassEntity`), and id's `_quadratic` image is cooked (`QuadraticImage`).
The PS2 reads the file with the world, gives an entity without a model a bounds-only one (as the GUIs'),
binds each game entity to its quads by name, and each view `CollectModels` builds them under the entity's
matrix (`AddEntityQuad`): id's flare deform (16 vertices, 18 triangles, faded by the angle to the eye), the
sprite deform's turn, or the quad as cooked; each pass that the entity's live parms let draw, its colour
from them in the vertex colours, as list packets in the particles' buffer. Glass (a heat haze and a mask of
the frame's alpha) has no pass and is left out.

### 13.2 Decals and overlays

Impact decals (world) keep id's generation over the world mirror (`MAX_DECALS 32`,
deferred 4, as the non-PC constants say) and draw as WC batches written into the display
list per frame: at most 18 vertices each. The generation runs since 2026-11-07 (5.4); the
renderer reads the live decals through `idRenderModelDecal::FirstDecal`/`NextDecal`/`Decal`. Blood overlays (`MAX_OVERLAYS 8` per model) copy
the base model's vertices, including the skinned path, so they are generated over the
`idDrawVert` mirror and drawn with the model's skinned layout and palette.

**As built (D1, 2026-12-13):** `MAX_DECALS` is 16 on the PS2 (an entity's store 13,232 bytes, 768 a
slot). The world cook adds every class's `mtr_detonate*`, `mtr_wound*` and `mtr_splat*` material to the
map's D3TX (12 in mars_city1), and D3TX v9 adds a darken pass blend, `Cd - Cd x As`: id's `gl_zero,
gl_one_minus_src_color` with the image's luminance in the alpha (the multiply by the inverse it replaced
went black as a decal faded), and `gl_zero, gl_one_minus_src_alpha` with its alpha (`kPackPassFadeAlpha`).
Each view builds the decals queued on its entities before `CollectModels`, which writes each live decal
as a list packet per pass of its material (24 KB of them a drawing context): the vertices in the
entity's space under its matrix, their colours id's fade (`decalInfo`'s colours over its fade time
times each vertex's depth fade), carried in the vertex alpha for a darken pass, drawn through the unlit
page block. The GS has no polygon offset: the entity's transform adds `kDecalDepthBias` (a quarter of a
window unit, four depth steps) to the window depth.

**As built (D2, 2026-12-13):** a darken stage over a coloured image (blood: its image is the inverse
colour) draws a pass a channel, each with that channel in its alpha (`kD3txPassChannelMask`) in its own
phase (`PassPhase::DarkenRed/Green/Blue`), the frame's other channels masked by `SetPassBlend`'s FRAME;
the cook splits only images whose channels differ (7 materials in mars_city1). id's non-PC render world
keeps 16 decal stores in a fixed pool (`MAX_DECAL_SURFACES`), 211,712 bytes with 16 decals each, so a
firefight adds no memory. `test-world-retail` holds a bullet hole and a blood splat to captures of the
same view without them. Details: [decals.md](../reference/decals.md).

### 13.3 In-game GUIs and subviews

The subviews and `CaptureRenderToImage` below are planned in detail, with what retail data really uses, in
[OFFSCREEN_RENDERING.md](OFFSCREEN_RENDERING.md) (VX4).

- In-world GUIs (101 entities in mars_city1 carry a `gui` key) run `idUserInterface::Redraw`
  on the EE as id does and draw through the 2D collector with the surface's model matrix,
  depth tested against the world. Recursion stays capped at 4.
- Mirrors (6 materials), remote cameras (3) and X-ray views render into a texture-sized
  region of the frame buffer first, then the main view samples it. One subview per frame,
  bounded in resolution (256x256), is the budget; more are skipped with a logged reason.
- The portal sky is not a nested scene on the PS2: the sky program draws the cooked skybox
  of the sky area behind the portal surfaces, and the `_currentRender` capture that follows
  it in `PlayerView.cpp` becomes a tagged no-op on sky maps.
- `CaptureRenderToImage` for heat haze and full-screen effects binds the frame buffer's
  own pages as a `TEX0` texture after a FINISH fence (Black and many PS2 titles do this);
  the effect draws a screen-aligned pass reading it.

### 13.4 Fog, blend lights and post-processing

Fog and blend lights draw as in 8.6. BFG's post-process pass is only a resolution-scale
copy and is not needed. The "bloom"-style `_accum` effects degrade to a vertex-alpha
screen quad.

---

## 14. The UI on PATH1

Today every UI triangle is an A+D block of 15 to 17 qwords written by the EE through
`DIRECT` (about 300 bytes per triangle), with CPU clipping and per-triangle `TEX0`
writes. The 3D renderer's PATH1 path makes a 2D program natural:

- `vu::Program::Ui2D` takes packed 16-byte vertices (x, y as s16 1/16 px; u, v as 4.12;
  rgba) in runs that share a page, CLUT, blend and mask state, with the run's A+D block
  in the batch header; it scales 640x480 to GS space, and applies the placement's UV map.
- The EE still owns SWF execution, mask classification and pass expansion (Screen = three
  channel passes, colour terms, replace-colour), placement lookup and residency; the
  collector groups triangles into runs and writes them into the display list.
- Convex CPU masks remain CPU clipping; the depth-mask scheme must change because the Z
  buffer now holds the world: UI depth masks run after the world with a Z clear of the mask
  rectangle (one sprite) or move to the destination-alpha bit with `DATE`.
- This unification is gate R8, after the world draws; its benefit is one submission path,
  no per-triangle EE register traffic, and the 2D test gates confirm pixel parity against
  today's captures. The current DIRECT path stays as the reference until then.

---

## 15. Asset re-export pipeline

### 15.1 Tools

`asset_reexport` grows from its `ui` subcommand into the level cooker; the shared
`src/tools/assets/` library keeps the resource reader, BIMAGE decoder (plus YCoCg and
normal-map DXT5 and RGB565, the census's needs), palettes, packing, RLE, GSTX and a GS local
memory emulation that writes GSTX v2's images. New stages:

```
retail .resources ──▶ resource catalog (later containers win)
     │
     ├─ materials (.mtr) ──▶ material compiler ──▶ pass tables (.d3mt) + texture job list
     ├─ textures (.bimage) ──▶ decode, bake cavity/gloss, palettise, mip, pack ──▶ .gstx v2
     ├─ world (.bproc or text .proc, .map, .bcm) ──▶ areas/portals/nodes copy, surface → chart → batch,
     │        light classification, lightmap bake, chroma subdivision ──▶ .d3wd (+ .gstx lightmaps)
     ├─ static models (.blwo/.base/.bma) ──▶ batches + CPU mirror + baked vertex colour ──▶ .d3md
     ├─ skinned models (.bmd5mesh) ──▶ weight classes, joint-set sort, palettes ──▶ .d3sk
     ├─ animations (.bmd5anim) ──▶ s16 sparse ──▶ .d3an
     ├─ particles, decls ──▶ unchanged text (engine parsers), referenced textures cooked
     └─ level manifest (.preload) ──▶ package index: per-area texture sets, prefetch order
```

Every format has magic, version, explicit little-endian integer widths, checked counts and
offsets, FNV-1a over tables and data, and the converter version. Output is byte-identical
across hosts (`-ffp-contract=off`, no `double` paths; id's `R_Dropsample` uses doubles and
is re-implemented in float with the same rounding rules where the cook needs it). Retail
inputs and cooked outputs stay ignored under `build/`.

### 15.2 Byte-order and layout traps already found

- id's binary writers mix endianness: `WriteVec3`, `WriteFloat`, string lengths and
  `idDrawVert.xyz` are little-endian; everything through `WriteBig` (counts, `st` halves,
  indices, portals, nodes, `.bmd5anim` counts, bounds, joint info and base-pose
  quaternions) is big-endian, while `.bmd5anim` base translations, component floats and
  `totaldelta` are little-endian. The scratch decoders used
  for this plan parse every retail model, animation and `.bproc` to the exact EOF.
- `.bproc` writes the type string `shadowmodel` for every model entry (`ParseModel` and
  `ParseShadowModel` both write it; portals and nodes keep their own strings); `_areaN` and
  `_prelight_*` are told apart by name. The entry's model name follows the type string, before
  the `BRM` magic (`ReadBinaryModel` reads it for `InitEmpty`), and the binary model repeats it
  at its end. Entity brush models (`func_static_*`, 424 in mars_city1) are entries too.
  `assets::ParseBinaryProc` (2026-11-07) reads this to the exact end.
- The `.bproc` `_area` vertices carry garbage in `color`/`color2`; honour only the
  material's vertex-colour flag.
- Diffuse BIMAGEs are YCoCg-scaled DXT5 (the Co/Cg scale is in `z`); bump maps store X in
  alpha and Y in green with Z reconstructed; `heightmap()` and `addnormals()` results are
  already evaluated in the shipped files.

### 15.3 Quality policies

Three cook policies are defined so gates can compare them (measured on mars_city1's
colour set of 518 images, the manifest's 630 animations and the world):

| | Q1 fidelity | **Q2 balanced (default)** | Q3 tight |
| --- | --- | --- | --- |
| Colour textures | retail size, `PSMT8`, mips | halved but never below 64 a side (smaller sources kept), `PSMT4` where the error allows (mars_city1's diffuse set: 72 %), mips; a world job's `full_resolution` image prefixes keep their retail size (mars_city1: the arcade cabinet and its game's sprites) | halved, all `PSMT4`, mips |
| Whole-level textures | 28.8 MiB | 5.6 MiB | 3.6 MiB |
| Worst area ring (1-ring) textures | 4.49 MiB | 0.88 MiB | 0.55 MiB |
| World vertex | 28 B float | 20 B (WA) | 20 B |
| World geometry (batches, 64 B headers) | 1.97 MiB | 1.45 MiB | 1.45 MiB |
| Static and brush models | 1.42 MiB | 1.02 MiB | 0.92 MiB |
| Skinned meshes (level + common) | 2.46 MiB | 1.67 MiB | 1.54 MiB |
| Lightmap luxel | 16 u | 16 u (`PSMT8`) | 32 u (`PSMT4`) |
| Lightmap atlases (charts of at least 1,024 u², with borders) | 0.29 MiB | 0.29 MiB | 0.12 MiB |
| Animations (manifest) | 16.5 MiB float | 8.2 MiB s16, cinematics streamed | 8.2 MiB |

Q1 does not fit VRAM even per ring. Q2 is the default and the baseline for the visual pass;
the user's review of `UI_PREVIEWS`-style side-by-side PNGs decides per-class exceptions
(characters and weapons at retail size, for instance).

---

## 16. Memory budgets

### 16.1 EE RAM (32 MiB)

Measured starting point (release, 2026-10-31): `PT_LOAD` 4.06 MB; the retail
`startup-game` ledger (declarations, scripts, containers, particles) 16.5 MB of heap
backing in 74,564 allocations; about 11 to 12 MB remain before stacks, arena slack and any
map. Backing adds up to 25% to the payload figures below. Proposed renderer envelope for one loaded level, to be rebalanced at
each gate:

| Owner | Budget | Notes |
| --- | --- | --- |
| World and brush batches | 2.5 MiB | Q2: 1.45 + 1.02 MiB; streamed by area since 2026-11-30, mars_city1's copies peak at 1.57 MB of its 3.78 MB (10.5) |
| World CPU mirror (`s16` positions, `u16` indices) | 0.7 MiB | 62,934 + 6,387 vertices, 168 k indices |
| Skinned meshes resident (level + common) | 1.7 MiB | all of mars_city1's; larger levels stream by manifest |
| `idDrawVert` mirrors for traces, decals and overlays (characters, props) | 1.1 MiB | 34,654 model vertices at 32 B plus indices |
| Map-resident game data (collision, AAS, entities, sound world) | measure at R2 | mars_city1's container holds 5.4 MB of binary collision and 2 MB of AAS as id stores them |
| Animations resident | 2.5 MiB | non-cinematic set of the level (4.55 MiB Q2 for mars_city1 needs pruning by use or streaming) |
| Textures, EE copies for the area ring | 1.5 MiB | Q2 worst 1-ring 0.88 MiB plus characters and weapons; streamed since 2026-11-24, the retail gate's copies peaked at 1.21 MB with the pages and the sky (10.5) |
| Lightmap atlases, EE copies | 0.5 MiB | 301 KiB at 16 u for mars_city1 |
| Display-list rings (2 x 384 KiB), frame arena, light blocks | 1.0 MiB | replaces the 2 x 64 MiB frame arena and 2 x 128 KiB DIRECT halves |
| VU program chains, CLUT images, material pass tables, manifest | 0.3 MiB | |
| Streaming buffers (two area loads in flight) | 0.5 MiB | |
| **Total without map game data** | **12.3 MiB** | already above the 11 to 12 MB headroom before collision, AAS and entities |

The envelope does not close as a whole-level residency: per-area streaming of textures,
animations and model batches is required, not optional. The declaration text lever was pulled
on 2026-11-24: declarations read their text from the containers when they parse, and the retail
`startup-game` heap fell from 9.81 MB to 5.39 MB of backing (debug). Level transitions unload the previous level first (`ExecuteMapChange`
ordering). Load and unload follow the owners in reverse `Init` order (movies, fonts, UI
images, then models, world, textures, lightmaps, the VRAM allocator, the VU programs, the
display list, the device); R2 runs three map load/unload cycles and one load-game and
requires the tagged ledger back at baseline each time.

### 16.2 VRAM (4 MiB)

```
PSMCT32 + Z16S profile, 512x448 NTSC            pages   bytes
  frame buffer 0                                 112    917,504
  frame buffer 1                                 112    917,504
  Z16S                                            56    458,752
  shadow counter scratch PSMCT16S (L2 only)       56    458,752
  lightmap atlases, visible areas (2-3 x 64 KiB)  24    196,608
  CLUT pages (UI CLUTs; world CLUTs sit in each    8     65,536
    texture's footprint, 10.4)
  texture arena, shared with UI images, glyph     144  1,179,648   (1,638,400 without the scratch;
    sets (136 KiB) and the L1 target (32 KiB)                       the UI's 2 MiB cap shrinks to fit)
                                                 512  4,194,304
PAL 512x512 loses another 48 pages to the taller buffers (16 per colour buffer, 8 for Z, 8 for the
scratch); the texture arena is then 96 pages (0.79 MB) with the scratch, 160 pages (1.31 MB)
without. The PSMCT16 + Z16 profile adds 112 pages to the arena.
```

PAL at `PSMCT32` with the L2 scratch is tight: the scratch is allocated only while L2 is
active, and PAL may run the `PSMCT16` profile if R1's captures show the difference is
acceptable.

Measured (2026-11-08): mars_city1's 8 lightmap pages take 532,480 bytes, 65 KiB each (a 256x256
`PSMT8` footprint plus its CLUT), and share the texture arena with the diffuse textures rather than
a reserved region; the area 2 and corridor views keep their pages resident beside their textures in
the 1,064,960-byte arena at 640x448 32/32 (1,327,104 since the arena shares the UI's 256 KiB,
2026-11-25).

### 16.3 VU1 memory

Section 7.2. The binding limits are 88 unique vertices for 3-qword layouts, 68 for 4, and
40 for skinned batches with a 24-joint palette and plain strips.

---

## 17. Performance budget and measurement

### 17.1 Frame budget (30 fps NTSC = 33.3 ms, 25 fps PAL = 40 ms)

| Stage | Budget | Basis |
| --- | --- | --- |
| Game simulation (two ticks: 60 Hz NTSC, 50 Hz PAL) | 12 ms NTSC, 14 ms PAL | unmeasured on the PS2; the headless retail boot runs but no map ticks yet |
| Renderer EE: portal flow, light binding, culling, display list | 6 ms | about 900 batches per frame (650 world at 23 triangles each, 250 model) at 3 to 5 µs each, plus flow and sort |
| VU1: transform, light, clip, emit | 20 ms in parallel | 15 k world triangles (the 1-ring max is 10.5 k; deeper portal views reach 15 k) plus 10 k model triangles in two passes. **This row does not close at quake2-ps2's static estimate of 1.2 µs per triangle pass** (30 ms per pass, 60 ms for two); it needs about 0.4 µs per triangle pass, which the two-context kernel (one transform for both passes) and the unique-vertex walk aim at. Gate R1 measured the vertex-colour pass at 93 cycles, 0.32 µs, per world triangle (`vu_cost.py`, mars_city1, section 6.1); the two-context lightmap pass adds UVs, Q and a second emit per vertex. |
| GS: fill, setup, uploads | in parallel | 3 to 6 passes over about 1.5x overdraw of 229 k pixels is under 10% of peak fill; setup at 30 M fogged textured triangles per second is 1.7 ms for 50 k emitted triangles |
| Fences and present | 1 ms | FINISH wait at the frame boundary only |

The EE budget is the reason for principle 1: quake2-ps2 spends about 1 µs of EE time per
triangle because its vertices travel through the chain; Doom's 25 k triangles would cost 25
ms that way. REF'd cooked batches make the EE cost per batch, not per vertex.

### 17.2 Measurement plan

- **PCSX2** gates function and regressions only: captures with pixel probes, the `[D3BFG] CHECK`
  markers, submitted qword, triangle, pass and program-swap counters printed per frame, and
  the frame log format from quake2-ps2 (`FLOG` rows with per-stage microseconds and
  counters, `summarize_flog.py`, `frame_budget.py`). PCSX2 charges roughly per EE
  instruction and nothing for the GS or the cache.
- **Hardware** decides timing: a fixed camera path through mars_city1 (`setviewpos`
  sequence) with the frame log written at the end of the run, in release, on a real console
  via USB or HDD. The first hardware capture is gate R2's exit criterion, before any
  stretch rung is scheduled.
- **VU1 cost** is counted by `src/tools/scripts/vu_cost.py`, which runs a program's scheduled
  `.vsm` over the cooked batches on the integer side, one cycle per instruction pair plus the
  DIV wait (section 6.1). XGKICK stalls and hardware effects are confirmed on the console.
- **VU1 against the GS on the console (2026-11-26).** The GPU sampler (`PS2_D3BFG_GPU_SAMPLER`,
  `dma.h`) reads VPU-STAT, VIF1_STAT and GIF_STAT every pass of `dma::WaitIdle`'s spin and charges
  the cycles since the last to what holds the chain up. VU1 running, the GS not taking more (VU1
  stalled on an XGKICK, VIF1 waiting for the GIF, PATH1 still feeding it), PATH2's DIRECT data
  (uploads, the sky box, state), VIF1 unpacking or waiting for the DMA, or the GS's last primitives.
  Serial frames (`ps2_pipelineFrames 0`) let it see every chain whole. `ps2_world fill off` draws
  each pass into a one-pixel scissor, so a serial run's chain time against it is the GS's pixel
  work. The split's VU1 time over the vertices drawn is VU1's cycles a vertex, against
  `vu_cost.py`'s 54.4 for mars_city1 (the clipper and XGKICK stalls are outside the model). The
  console perf package plays the three runs in one boot. None of it means anything in PCSX2.
- **The list path's work (2026-11-26).** In sampler builds world_lm counts its list batches, the
  entries their passes walk, the clipper's calls and the calls that sent nothing into the frame
  constants' last qword, which `dma::WaitIdle` reads and zeroes after each chain. PCSX2 gives exact
  counts for the tour, frame for frame; `frame_log.py --vu-fit` fits the console's VU1 time against
  them, and `vu_cost.py --list-path` models the list path's walk without the clipper.
- **GS cost** is approximated by submitted pixel and texture-page estimates in PCSX2 and
  confirmed only on hardware.

**The frame log as built (2026-11-25).** `ps2_framelog` (`src/ps2/system/frame_log.cpp`, every
build) keeps one row per Common frame in EE memory and writes the run once to the package's
`framelog.txt` (quake2-ps2's `FLOG` format, read by `src/tools/scripts/frame_log.py`); quake2-ps2
wrote a batch every 64 frames, but a console's USB write costs about 23 ms, and one write after the
measured frames costs none of them. The times come from COP0 Count stamps the presentation makes:
the game step, the 3D views, the screens and the submit (kick, waits, flip), and inside the frame the
cycles `dma::WaitIdle` spun for VU1 and the GS, those the present slept for the vertical blank
(`gs::GetPresentStats`) and those the loader thread spent in reads and seeks (`aio::Stats`, 64-bit
since 2026-11-25). The counters are the world passes' batches, lit and pass batches, vertices and
packet bytes (`world::GetDrawStats`), the chain bytes, kicks and ring drains, and the textures'
uploads, evictions, streamed reads, misses and fallbacks, the world's packet loads, their bytes, the
time passes waited for them and the bytes of copies resident (`area_loads`, `area_load_bytes`,
`area_wait_ms`, `area_bytes`, 2026-11-30), with the eye and yaw. The camera path is
`ps2_world path`: keyframes stepped once a Common frame, so every run draws the same frames, in place
of a `setviewpos` sequence (each of which would be a jump that waits for its textures, where a walk
reads ahead). mars_city1's tour (`config/world_mars_city1_tour.path`, `world_tour.py`) starts at the
player start, walks depth first through every area the open portals reach, doorway to a standing
point at eye height and on, and back, 7,244 frames. The first console run (2026-11-26) had serial
frames: the EE built the frame, kicked it, waited for VU1 and the GS, then for the vertical blank,
so the gpu column was the chain's whole time beyond the kick. Frames pipeline since the same day
(4.1): the gpu column is now the time the kick that sends frame N+1 waits for chain N, which the EE
spent building N+1 meanwhile, and the vsync column the wait to flip N before that kick.

---

## 18. Code design

### 18.1 Namespaces and systems

Following [ps2-backend-cpp.md](../../.claude/rules/ps2-backend-cpp.md): `ps2::module::subsystem`,
one namespace per subsystem spread over its files, namespace-scoped functions for global
singleton systems, classes for reusable components.

| Namespace | Kind | Owns |
| --- | --- | --- |
| `ps2::renderer::gs` | system (exists; owns the VRAM allocator and capture today) | device, present, register builders (grows `MakeTex0/Tex1/MipTbp/Alpha/Test/Zbuf`), VRAM pages and block footprints (`gs::VramArena`), capture |
| `ps2::renderer::dma` | system + `DisplayList` class | scratchpad builder, chain rings, fences, kick; `cmd_buffer.*` moved into it as `dma.{h,cpp}` on 2026-11-03 |
| `ps2::renderer::vu` | system | program table, residency, `Bind`, MPG chains |
| `ps2::renderer::tex` | system (exists) | textures, CLUTs, residency, streaming, GSTX v2 loading |
| `ps2::renderer::scene` | system | `RenderView`, draw list build, sort, per-frame bump allocator |
| `ps2::renderer::world` | system + `Area`, `Batch` classes | cooked world load, area ring, lightmap atlases, layers |
| `ps2::renderer::model` | `Mesh`, `SkinnedMesh`, `Palette` classes | cooked models, CPU mirrors, `idRenderModel` adapters |
| `ps2::renderer::light` | system + `LightSet` class | light classification at load, per-batch binding, light blocks, projected STQ setup |
| `ps2::renderer::shadow` | `Planar`, `Counter` classes | the ladder rungs |
| `ps2::renderer::material` | system | pass tables, register patching, state blocks |
| `ps2::renderer::anim` | system | `.d3an` decode, joint composition on VU0 |
| `ps2::ui` | exists | the 2D collector; later the `Ui2D` run builder |

### 18.2 Reusable components as classes

`dma::DisplayList`, `dma::ChainRing`, `gs::VramArena` (block-granular), `tex::Streamer`,
`world::Batch`, `model::Mesh`, `model::Palette`, `light::LightSet`, `shadow::Counter`,
`material::PassTable`, and in the host tools' existing `assets` namespace `GstxWriterV2`,
`LightmapBaker`, `Stripper`, `JointBatcher`. Each is a class with `m_` members,
constructed by its owning system, testable on the host where it has no hardware dependency
(the baker, stripper, batcher, GSTX v2, pass tables).

### 18.3 Files

```
src/ps2/renderer/
  dma.{h,cpp} dma_list.{h,cpp}  vu.{h,cpp}            scene.{h,cpp}
  world.{h,cpp}            world_format.{h,cpp}       lightmaps.{h,cpp}
  model.{h,cpp}            model_format.h             skinning.{h,cpp}
  lights.{h,cpp}           shadows.{h,cpp}            materials.{h,cpp}
  anim.{h,cpp}             texture_stream.{h,cpp}     gstx2_format.h
  vu1progs/ vu_memory.vush world.vush clipper.vush clipper.vusl world_lm.vusl model_skin.vusl
            passthrough.vusl (VUSL since 2026-11-21) world_lit model_rigid model_skin2 model_skin4
            shadow_volume shadow_planar particles ui_2d
src/ps2/math/ math.h vec_mat.{h,cpp}; src/ps2/qwords.h  (imported from quake2-ps2, 2026-11-03)
src/tools/asset_reexport/ main.cpp (ui, world) model.cpp anim.cpp lightmap.cpp materials.cpp
src/tools/assets/ proc.{h,cpp} world.{h,cpp} (D3WD, strips; 2026-11-04) bimage_ycocg.cpp bimage_normal.cpp gstx2.{h,cpp}
                  joint_batcher.{h,cpp} lightmap_baker.{h,cpp} material_compiler.{h,cpp}
src/external/oxide-vcl/ (submodule, oxide-vusl and the VCL compiler)
src/tests/smoketests/ renderer_world_tests.cpp ...   src/tests/host/ world_tests.cpp cook_*_tests.cpp
src/tests/data/graybox_map/ (generated by src/tests/host/scripts/graybox_fixture.py)
```

New units register in `config/sources.mk` (`RESIDENT_SUPPORT_CXX_SRC` and
`CORE_BACKEND_CXX_SRC` for shared units, `SIZE_OPT_CXX_SRC` for load-time units) and the
VU objects in a `VUSL_FILES` list with the imported rule; `make compiledb` after each list
change. Engine edits keep the `// [PS2_D3BFG]:` tag; the removed frontend units leave the
campaign list with their replacement named in `BUILD_INVENTORY.md`. R0's bookkeeping
checklist: retire the superseded stubs as their replacements land (`image_stubs.cpp` and
`vertex_stubs.cpp` were retired 2026-11-07: their unreferenced methods deleted, the rest moved
to `image_backend.cpp` and `logical_renderer.cpp`, which binds id's `tr` to the PS2 renderer
and was first named `null_render.cpp`; `model_import.cpp` remains), with the production
link still rejecting test inputs; `REUSE.md` rows for every imported quake2-ps2 file with
its commit; `CVARS.md` rows for the new cvars (frame-buffer profile, shadow rung, Flashlight
Shadows) with debug and release defaults; a check that the pinned CI ps2sdk image provides
`dvp-as` and the job installs Rust for oxide-vcl, or `make` breaks in CI; a `make test-<area>`
target and a `docs/testing/` entry per gate; debug builds draw the render world's debug
primitives as GS lines, release builds draw nothing.

### 18.4 Validation policy

As the backend rule states: load and init time validate fully in every build and fail by
name (cooked file tables, FNVs, batch bounds, palette indices, VU program sizes against the
micro memory map); render time asserts (packet reservations, VU memory bounds, state
transitions, light counts, window overruns) and release trusts it. Fatal branches are
`[[unlikely]]`, load-only functions `PS2_COLD_FUNC`.

---

## 19. Milestones and acceptance gates

Each gate is a PCSX2 run with captures and counters, debug first, release when asked; the
hardware gates need a console. Milestones are ordered so every step draws something the
previous one did not, and the budget decisions (frame-buffer format, batch topology, L2)
are taken on measurements.

| Gate | Work | Acceptance |
| --- | --- | --- |
| **R0 toolchain** | Import vclpp, parse-utils and vu-checker as submodules under `src/external/`; the Makefile VU rule; `vu::Init` uploads `kernel` + `passthrough`; `qwords.h`, `vec_mat.h` imported; `dma::DisplayList` in the scratchpad with `fromSPR` drains and chain rings; asynchronous frame (build N+1 while N runs) with the FINISH fence; the section 18.3 checklist | `make` builds and checks a VU object; a core test draws the existing 2D scene through the new chain with pixel parity; a VU0 asm test ELF passes in PCSX2; a chain-ring overflow and a VU window overrun are expected-fatal probes; hardware probes for `DATE` (PCSX2 software renderer too), large texture coordinates, DMA cache coherence and a `PSMCT16S` scratch sharing the `Z16S` buffer are written and run on the first console session |
| **R1 first world pixels** | `world_lm` with vertex colour only; cooked `.d3wd` of one authored room and of mars_city1 area 2; both frame-buffer profiles; strip index hybrid versus ADC strips measured by VU1 counter | Fixed-camera captures of the room in both profiles; mars_city1 area 2 draws with correct depth and portal culling; the format and topology decisions are recorded in section 20 |
| **R2 lightmapped world** | Lightmap baker (category A), chroma subdivision, Light8 atlases, `Cd x As` pass, area-ring texture streaming with GSTX v2 (Q2 policy), material pass tables for opaque and alpha-tested materials, sky | Walkthrough of mars_city1 on a fixed camera path; area, portal and node counts and sampled `PointInArea`/`AreasAreConnected` results match the proc loader, and a door portal toggle still gates sound; (the PC `screenshot` comparison, at the same `setviewpos` with `r_skipSpecular 1` within the eight-level pixel model and an SSIM floor of 0.9 per view, moved to R7's gate on 2026-11-24, once the frame draws models, lights and particles); three map load/unload cycles and one load-game return the tagged ledger to baseline; the per-device read rates (`host:`, USB, HDD) against the worst area ring are recorded; the first **hardware frame log** |
| **R3 layers and switches** | Categories B, C, D layers through destination alpha; `idLight` on/off/fade drive them; fog and blend lights | Scripted light switches in mars_city1 match the PC within the recorded tolerance; a 60-frame fade is monotonic in the captures |
| **R4 models and skinning** | `.d3md`, `.d3sk`, `.d3an`; `model_rigid`, `model_skin2/4`; VU0 joint pipeline; CPU mirrors for traces; static props with baked vertex colour; the existing `test-game`/`test-map` fixtures draw their entities | An imp idle and walk cycle matches the PC pose within one unit on sampled joints; `ModelTrace` results unchanged against the fixtures; ledgers exact across reloads |
| **R5 dynamic lights** | Four-light per-vertex path, projected two-pass path, the flashlight and muzzle flash, entity light sets, per-vertex specular; the CLUT-relight spike on one quad | Flashlight capture on the three-plane test room; a moving light over a lightmapped floor; the spike's result recorded as adopt or drop |
| **R6 shadows L0 and L1** | Planar and blob shadows through the A-bit mask; flashlight projected shadow texture behind the option | Overlapping shadow triangles darken once; the projected silhouette matches the analytic box within one texel |
| **R7 the rest of the draws** | Particles program, decals and overlays, in-world GUIs, one bounded subview, `_currentRender` heat haze, fog | mars_city1 start sequence captures (monitors, particles, the hallway heat haze) against PC references |
| **R8 UI on PATH1** | `ui_2d` runs, the collector writing into the display list, depth-mask rework | Every `make test-ui` capture matches the current DIRECT path within the pixel model |
| **R9 optimisation and hardware** | Batch merging per material and area, program-swap minimisation, PATH3 upload interleave if measured, LOD/mips tuning, PAL profile decision, L2 counter stencil if the budget allows; the 640-wide target check: the in-game texture working set per area against the 1.27 MB NTSC / 0.88 MB PAL two 32-bit buffers leave (1.81 / 1.5 MB in 32/16), and the fill and VU1 cost on the hardware frame log; the 512 fallback (`ps2_resolution 0`) only where they do not fit | Hardware frame log on the camera path: p95 frame time at most 33.3 ms NTSC and 40.0 ms PAL, no frame above 50 / 60 ms; the memory ledgers stay inside section 16 at every area transition; the 640 check records keep 640 or fall back to 512 in section 20 |

Before R1 can draw, the production frame must call the game's draw path: the existing
headless `Frame` gains a `RenderScene` step inside the presentation bracket, and `Common`
must own a loaded map, which is M3 work in [IMPLEMENTATION_PLAN.md](IMPLEMENTATION_PLAN.md).
R0 and R1 use the test executable's authored map until then: the graybox map
(`src/tests/data/graybox_map/`, two rooms with basic shapes joined by a doorway portal).

---

## 20. Decision log, risks and open questions

### 20.1 Decisions taken in this plan

| Decision | Choice | Alternative kept | Why |
| --- | --- | --- | --- |
| Seam altitude | After `FindViewLightsAndEntities`; replace add-lights/add-models/interactions/shadow jobs/vertex cache | Cut at `RenderScene` | Portal flow is cheap and gives the lists we want; area and portal state is shared with sound and doors |
| Geometry transport | Cooked REF'd packets, VIF-decompressed `s16`/4.12/`s8` streams, strip index hybrid | ADC strips | EE cost per batch, not per vertex; 1.48 MB world |
| Frame-buffer profile (decided 2026-11-05) | `PSMCT32 + Z16S`, production's default in both standards | `PSMCT16 + Z16`, selectable live | Destination alpha for projected lights, layers, gloss; no 5-bit banding or hue shift in dark colours (graybox captures). The user chose visual fidelity over the 0.8 to 1.0 MB of texture VRAM: NTSC still holds the whole retail UI, PAL's 1.5 MB does not, and its screens evict and upload textures again on changes (accepted; per-frame churn is gated) |
| World lighting | Baked intensity atlas + per-vertex chroma, layers per switch group | Dense per-vertex baking; three-channel RGB lightmap passes | Expressible on the GS; Quake-proven; layers keep scripted lights |
| Dynamic lights | Four per batch on VU1, additive; projected ones through destination alpha | Per-pixel through CLUT relight everywhere | Budget; CLUT relight is a spike for weapons and flashlight |
| Normal maps | Cavity bake into the diffuse | Emboss; CLUT relight | Zero run-time cost; keeps detail under the baked key light |
| Shadows | L0 baked + planar/blob; L1 flashlight texture; L2 counter stencil as stretch | Full parity | BFG's own default has no weapon-light shadows; counter cost unmeasured |
| Chain rings (2026-11-03) | Each frame's chain starts at offset 0 of its ring; a full ring kicks, waits and restarts at 0 | A continuous ring wrapped by one NEXT tag | Two full-size rings make the wrap pointless; a restart is a counted, debuggable event and the DIRECT path keeps its drain statistic |
| First level (2026-11-04) | An authored graybox map generated with its `.proc` (`graybox_fixture.py`) | The `headless_map` fixture's `.proc` | That one is two floor quads without walls or shapes, and its portal winding faces area 1, so the view flood would pass it from neither side; it stays as `make test-map`'s fixture |
| Strip restarts (2026-11-04) | u16 index entries: the vertex's qword offset in the input half with the GS ADC flag in bit 15 (first two entries of each strip) | u8 indices with a restart marker | VU1 has no integer multiply or shift: the program adds the entry to XTOP and writes the flag into XYZ2 as they stand; one byte per entry more on the wire, none in VU memory |
| Batch topology (decided 2026-11-07) | The unique-vertex strip index hybrid (`world_lm.vcl`) | Plain strips (`asset_reexport world --topology strips`, `world_strips.vcl` in the swap region), cooked and drawn live until 2026-12-14, when the topology and its program were removed | Measured on mars_city1 (section 6.1): 93.0 against 122.5 VU1 cycles per triangle, 1.61 against 1.92 MB of packets, 2,138 against 2,286 batches. Both programs' transform is openvcl's unpipelined 51 cycles per vertex, so transforming 1.28 rather than 1.76 vertices per triangle wins; a pipelined transform with plain strips emitting from it could reverse that (an estimate of 25 against 34 cycles), so R9 re-measures before batches are merged |
| Batch packet tail (2026-11-04) | `ITOP N` in the cooked packet; `MSCAL` in the next tag's VIFcode | `MSCNT` or a cooked `MSCAL` address | Packets stay valid whatever micro memory layout `vu::Init` measures, the program keeps openvcl's single exit, and the start costs no qword |
| Clipped batches (2026-11-04) | A batch with any vertex outside the guard band goes out as a triangle list, its outside triangles through the clipper's fan | Mark clipped triangles ADC inside the strips and append their fans | One extra path, chosen per batch, keeps the strip walk free of flag tests; batches touching the near plane or the band are a few per frame |
| Cooked map load (2026-11-05) | `InitFromMap` builds areas, portals, nodes and the `_areaN` models from `maps/<name>.d3wd` when it exists; a refused file fails the load; a map without one loads its `.proc` | Always parse the `.proc`, cook only the batches | The PS2 never holds the `.proc` geometry; `make test-map`'s authored map keeps its `.proc` path |
| Area models (2026-11-05) | Plain `idRenderModelStatic`s whose surfaces reference the D3WD mirror's u16 indexes (`referencedIndexes`) and carry its s16 positions in tagged `srfTriangles_t` fields; `R_LocalTrace` decodes them in a scalar branch | A PS2 model class; idDrawVerts built from the mirror | No id class changes and no 32-byte vertices; only traces read the geometry, and the mirror's per-surface indexes are not 16-byte aligned, so the branch walks them without id's streamed reads |
| Profile change (2026-11-05) | `ps2_frameBufferBits` applies before the next frame by restarting the GS in the new format; textures upload again; the 2 MiB texture range is capped by what the buffers leave | Lay the buffers out again under the running GS | The reset leaves no state of the old layout: PCSX2's hardware renderer returned stale old-format targets to the first readback after an in-place change; one blank frame for a rare, explicit action |
| Frame arena (2026-11-05) | One arena of 128 KiB with 16-byte rounding, owned by `scene::Init` in visible mode | id's two 64 MiB arenas with cache-line rounding | `scene::RenderView` consumes a view before `RenderScene` returns; the graybox peaks at 1,248 bytes per view |
| View clip space (2026-11-05) | `scene::RenderView` builds the world pass's matrix from `renderView_t` (id's axes, `fov_x`/`fov_y`, `r_znear`) with a far plane at 65,536 units (8,192 until 2026-11-07) | id's far-at-infinity projection | The VU1 clipper needs a finite far plane and skips a triangle with a corner past it; mars_city1's sky box around area 2 spans 14,000 units, and depth going as 1 / distance makes the plane's distance cost no precision near the eye |
| Area culling (2026-11-05) | Draw the areas whose model entity the portal flow put on the view entity list | Walk `areaScreenRect` or the connected areas | It is id's own culling, entity portal culling included, and needs no second walk; per-batch frustum tests and portal scissors are left for R2's measurements |
| Skinning | VU1 palettes of 24 joints, 40 vertices, three weight kernels | VU0 skinning streamed through SPR | Double-buffered palettes ride with the vertices; simulated duplication 1.4 to 1.6x, to be re-run at the 40 cap |
| Lightmap density | 16 units per luxel for Q1 and Q2 (lighting report's chart measurement), 32 for Q3 | the asset report's 16/32/64 | the measured charts give 0.29 MiB at 16 u, cheap enough to keep |
| Video materials | cooked still frames until a converted-video path exists | Bink or RoQ decode | no cinematic decoder is linked; the PDA and screens must not block the campaign |
| Portal sky | cooked skybox drawn by the sky program | nested second scene | removes a full second frontend pass and a frame-buffer capture |
| Sky box (2026-11-23) | Six cooked faces drawn under the whole textured pass, sky surfaces writing depth alone | The sky only through sky surfaces (each sky triangle clipped to the face frusta on the EE, or a destination-alpha stencil) | One full-screen layer, no per-triangle EE work; uncovered pixels show the sky instead of the clear colour until entities draw |
| Declaration text (2026-11-24) | Read again from the container when a declaration parses (`ReadFileRange`, the range alone), held to the scan's MD5 | id's resident Huffman-compressed text; a pruned declaration set; text cooked into a per-level pack | 4.42 MB of boot backing and 12,458 allocations back with the retail set unchanged; every read checked; a level's parses cost about 0.3 ms each scattered in PCSX2 (hardware unmeasured) |
| World texture residency (2026-11-23) | Planned per pass from its areas; best fit; a repack when the new set will not fit around the old | First-fit LRU on demand | A nearly full arena (PAL's 640 KiB) otherwise fails on fragmentation alone, by placement history |
| Texture uploads | Inside the VIF1 chain (`FLUSHA; DIRECT`) | PATH3 with `MSKPATH3` | Ordering safety first; interleave as an R9 optimisation |
| Batch texture state (2026-11-08) | A 10-qword VIF block per batch, REF'd from the material's per-context block, unpacked into the input half's last 9 qwords and kicked by the program before its first window | `DIRECT` register writes between batches (a `FLUSH` per texture change); the state in the cooked header | No stall per texture change and no per-batch EE writes; costs a 4-qword vertex (STQ) slot and 9 qwords of each half: mars_city1 rises from 2,138 to 2,302 batches and the world program from 93.0 to 99.5 VU1 cycles a triangle |
| World texture residency (2026-11-08) | One whole-page VRAM arena per textured world (the texture range less 256 KiB for the UI; the whole range, shared with the UI's textures, since 2026-11-25), block-granular first fit, least recently drawn evicted, never a texture this pass drew; uploads in the chain where a batch first needs them | Area-ring streaming from the package (still the plan for the EE copy, 10.5) | mars_city1's 69 textures for the area 2 and corridor views take 517 KB of a 1,064,960-byte arena at 640x448 32/32; the whole map's 1.98 MB would not fit |
| Texture format (2026-11-08) | GSTX v2 is the texture's GS memory image (all levels and its CLUT in N blocks from 0), stored as the `PSMCT32` words of at most six `DBW 1` rectangles; registers cooked relative to block 0 and relocated by one add | v1's index pages uploaded as `PSMT8`/`PSMT4`, CLUTs in shared pages; Black's per-level rectangles in the sampling buffer | No EE work per texel, one upload path for every format, one allocation per texture; Black's and TimeSplitters' pre-swizzled 32-bit uploads generalised to the CLUT and the mips |
| Lightmap pass (2026-11-08) | The frame's other GS context, set per world pass; a second walk of the batch's index stream after the base pass, the page's `TEX0` kicked between them | A fifth vertex qword with the lightmap STQ; the page's `TEX0` in the material's A+D packet | Sixteen lanes hold both passes (lightmap S x Q and T x Q in the two free `.w` lanes, w rebuilt as 1/Q in the clipper), so batches stay at 4 qwords a vertex (a fifth would cost about a quarter more batches); the contexts share one CLUT buffer, so the page's CLUT may load only after the base pass draws |
| Lightmap split (2026-11-08) | Per-vertex chroma x per-chart exposure, texel intensity over that exposure, `PSMT8` identity ramp | One exposure per level brightening the diffuse CLUTs; a non-linear ramp | No change to the diffuse textures; each factor keeps 2x headroom and dark charts keep 8-bit precision |
| Static brush models (2026-11-08) | The cook merges each static `func_static` inline model into the area models, in world space, each triangle into the area holding its centroid, before the bake: it draws, lights, shadows and traces as area geometry | An entity model drawn per view | No entity, interaction or batch of its own: mars_city1's 123 merged models (3,625 triangles) add 1 % to the world. Bound, hidden, GUI, skinned, targeted and scripted entities keep their models, and so do translucent surfaces their entity's parms colour (flares, glass, glow decals). When the game loads maps, a merged entity must not add its render model again |
| Translucent stages (2026-11-25) | Passes after the opaque glows in id's order (lit diffuse, multiply, add, alpha), each phase opened by one ALPHA and ZBUF write between batches; a multiply as `Cd x As` with the image's luminance in the alpha | A blend state per pass in the batch's A+D packet; three passes per coloured filter, one channel each through FBMSK | The packet has no free register (TEX0, TEX1, two MIPTBPs, CLAMP, TEST) and a qword more would move the VU layout; a phase switch costs one FLUSH a frame. Of mars_city1's 16 multiply images, 12 (shadows, stains, skid marks) average within 6 levels of grey; the red wall stain, the scanner square and two blood splats (10 to 30 levels) darken grey instead of red. Three passes would triple their fill for those four |
| Chroma subdivision (2026-11-25) | Split lightmapped triangles only where the light's colour turns from the interpolated chroma (a sine of 0.1, edges down to 64 units), longest edge first, conforming across surfaces and areas | Uniform 64-unit subdivision | Uniform: 63,608 triangles more for 1.42% of lit texels off colour; adaptive: 15,364 for 1.70% (4.39% before). 0.2: 8,959 for 2.40%; 0.05: 25,070 for 1.47% |
| Static mesh props (2026-11-25) | The same merge for static `func_static` mesh models (`.lwo`, `.ase`), read from the retail binary render models (`generated/rendermodels/*.blwo`, `.base`), into surfaces of their own lit per vertex. The D3WD (v4) lists every merged entity (name, model, placement, merged surface mask), for the game's spawn to skip their render models | Drawing them as entities | mars_city1's 234 static props (29,702 triangles) raise the world from 53,957 to 83,659 triangles and the worst area with its neighbours from 10,898 to 15,991, inside the plan's 15 k world plus 10 k model triangles a view. Collision is untouched: each entity keeps its own clip model (`generated/collision/*.bcmodel`, shipped for all 367 mesh entities); `FastWorldTrace` walks the area BSP alone, and `Trace` hits the props as id's does through their entity models. Per-vertex light keeps 30 k small triangles out of the lightmap charts |
| Streamed world packets (2026-11-30) | D3WD v7 puts the packets last, each area's together with their checksum; the world keeps everything before them resident and reads each area's packets into a copy of its own as passes need them, reading ahead the areas nearest those drawn under a 1.5 MiB budget | The whole file resident (3.78 MB of packets for mars_city1); per-batch or per-segment reads | 3.78 MB less at the spawn, 2.2 MB less in a drawn view; one request an area, validated as it lands; a missing drawn area stalls the pass (no geometry fallback), which mars_city1's tour did twice (33 ms in PCSX2) |
| Folded static models (2026-11-30) | The D3WD (v6) marks a merged entity folded when it merged whole and nothing names it (no other entity's value, no script string, only placement and drawing keys); the game's spawn leaves it unspawned and links its clip model to the world entity | Spawning every merged entity and skipping its render model | mars_city1 folds 328 entities: no entity object, render entity or render model (73 mesh models never load), 1.24 MB less at the spawn; the clip world answers the same (`ps2_mapspawn ... cliphash`). Partial and drawn merges still spawn and must skip the surfaces the areas draw (M3.5) |
| Texture overflow (2026-11-25) | Mid-pass eviction inside the chain: furthest next use in the pass's plan, moved state blocks for re-placed textures (10.5) | A display mode with more texture VRAM (PAL at 32/16 or 512 wide); smaller copies of each texture (a mip level less) when a view does not fit; a mid-frame kick and wait | Full texture quality in every profile, no EE stall (the GS keeps the chain's order), and graceful growth with later content; the cost is upload bandwidth on overflowing views (about 280 KB a frame in PAL's north view), to be measured on hardware. Smaller copies remain the fallback past an upload budget |
| Material passes (2026-11-21) | Additive stages drawn as the batch again per pass, queued to the end of the world pass, with a constant colour every vertex takes; time-driven registers cooked to expression nodes the EE evaluates; parm sets as material variants | Extra passes inside one MSCAL from more batch state; id's `idMaterial::EvaluateRegisters` at run time | The batch state has no room (a pass needs about 8 qwords, every batch would shrink); a re-sent packet costs only the glow surfaces. Cooked nodes fold parms at the cook and do not depend on id's stage order (it adds coverage and implicit stages). Queuing after the areas lets the diffuse textures hold the arena first |
| Alpha-tested world surfaces (2026-11-08) | Lit per vertex, no lightmap pass | Lightmap pass with destination-alpha masking | The lightmap pass cannot test the diffuse's alpha and the GS has no EQUAL depth test; 204 of mars_city1's surfaces |
| Display list | Scratchpad builder, `fromSPR` drains, CNT/REF/CALL only | Main-RAM builder with cache flushes | No per-frame flush, position-independent list (Black) |
| Resolution (decided 2026-11-06) | 640x448 / 640x512 FIELD mode in both standards | 512 wide, the fallback; FRAME mode half height | The user's fidelity target: ship at 640 if it fits, falling back to 512 makes everything else roomier; R9 confirms against the in-game working set |
| Front-end profile (2026-11-06) | Three profiles, draw/display: 16/16, 32/16, 32/32 (default). The front end draws a 32/32 preference as 32/16; a loaded map switches to the preference | 640 at 16 bits; PAL alone at 16 bits; smaller UI art | Two 640-wide 32-bit buffers leave 1,327,104 bytes NTSC / 917,504 PAL, and the retail menus thrash in both (the quit dialog over the shell evicted every frame). 32/16 keeps 32-bit blending and destination alpha and shows a dithered 16-bit copy made in the vertical blank, for the VRAM of 512 at 32/32. In game the preference applies, so a level that fits gets two 32-bit buffers |
| Display modes (2026-11-05) | `system::video`'s per-standard resolution table (512 and 640 wide) and interlace mode (FIELD, FRAME half height), one `renderer::DisplayMode` with the frame format, changed live by `ps2_resolution` and `ps2_interlace` through the same GS restart as the profile | Fixed 512 FIELD until R9; a width cvar alone | The settings menu will offer the list later; FRAME mode and 640 can be judged on the TV as soon as a console session runs; FRAME buffers pad to whole page rows (a 224-line 16-bit buffer takes 256) so the next buffer never shares a page row; FRAME flips on either field, since both show the whole buffer |

### 20.2 Risks

1. **Frame budget is unmeasured.** Every per-frame figure in sections 9, 17 and 8.4 is an
   estimate from manual peaks and quake2-ps2 ratios. R2's hardware frame log is the first
   real number; stretch rungs wait for it.
2. **EE RAM.** The envelope (16.1) closes only with per-area streaming and animation
   pruning; the 16.5 MB declaration and script footprint is the fallback lever.
3. **VU1 micro memory.** The suite estimate (about 3,600 instructions) exceeds 2,048, so
   the 940-slot swap region is structural; if swap counts per frame grow, programs merge by
   feature as quake2-ps2 did, and the largest program must stay under the region size.
   The VU1 time row of 17.1 does not close at quake2-ps2's per-triangle estimate, which
   makes R1's counter test the first budget decision.
4. **Z16S precision** in Doom's large rooms and the GEQUAL second passes; Z24 costs another
   458,752 B.
5. **Baked lighting loses bump response** on static light; the cavity bake is the mitigation
   and the visual pass decides amplitude.
6. **Hardware-only bugs**: VU window overruns, large-ST precision loss, DMA cache coherence,
   `DATE` differences between PCSX2 renderers. Each has a probe in R0 to R2.
7. **Cook correctness**: mixed endianness, `shadowmodel` naming, YCoCg decode. The scratch
   decoders parse every retail file to EOF; the tool tests fix that behaviour.

### 20.3 Open questions

- Whether the shared Z buffer across `PSMCT32` scene and `PSMCT16S` scratch behaves on
  hardware exactly as the group rule implies (R0 hardware probe).
- Whether a half-height FRAME-mode buffer is acceptable if interlace flicker on lit edges is
  visible at 30 fps (`ps2_interlace frame` shows it live since 2026-11-05; the judgement needs
  a TV).
- Whether the in-game texture working set fits beside 640-wide buffers (1.27 MB NTSC at 32
  bits; 917,504 PAL) once R2 measures it, whether in-game UI fits too, or the port falls back to
  32/16 in game or to 512 (R9).
- How many lights per view the real portal flow yields in the busiest rooms (areas 15 and 7
  of mars_city1 have 51 to 52 lights in reach), which sizes R5's light binding.
- Whether cinematics' animations (3.7 MiB) stream from disc fast enough on USB and HDD.
- The retail PC reference: `Doom3BFG.exe` under Wine on this Mac is unverified; a Windows
  machine may be needed for the reference captures, which wait for R7's gate (deferred
  2026-11-24: an R2 frame without models, lights or particles compares poorly).

---

## 21. References

- id source: `src/neo/renderer/` (`tr_frontend_*.cpp`, `RenderWorld*.cpp`, `Interaction.cpp`,
  `jobs/`, `Model_md5.cpp`, `Material.cpp`, `tr_backend_draw.cpp`), `base/renderprogs/`.
- Current backend: `src/ps2/renderer/`, `src/ps2/ui/`, `src/tools/assets/`,
  [RENDERER_2D_PLAN.md](RENDERER_2D_PLAN.md), [RETAIL_UI_PIPELINE.md](../RETAIL_UI_PIPELINE.md),
  [gs-renderer.md](../../.claude/rules/gs-renderer.md), [memory-budget.md](../../.claude/rules/memory-budget.md).
- Reference port: `~/Repos/GitHub/quake2-ps2` (`src/ps2/renderer/vu1.h`, `vu1progs/`,
  `lightmap.cpp`, `vram.cpp`, `math/vec_mat.h`, `qwords.h`, `Makefile` VU rule,
  `src/tools/oxide-vcl`), its rules `vu-microprograms.md`, `performance.md`.
- Black: `~/Experiments/black-re/docs/rendering.md`, `docs/vu/README.md`,
  `docs/vu/world-shader.md`.
- TimeSplitters Future Perfect: `~/Experiments/timesplitters-re/docs/16-rendering.md`,
  `docs/10-vu-microcode.md`.
- Manuals: `~/Repos/GitHub/PS2Docs/markdown/` GS User's Manual (§1.3, §2.5, §2.6, §2.7,
  §3.4, §3.7, §3.8, §3.9, §5.2, §8), GS Supplement (§1.2 to §1.4), EE User's Manual (§5
  DMAC, §6.3 VIF, §7 GIF), VU User's Manual (§1, §2, §3.4, §5).
