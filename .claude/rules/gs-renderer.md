# GS renderer facts (Doom 2D path, plus Quake II hardware findings)

Digest only. Dated acceptance details, measurements, the dialog/shell drawing history, the
format survey, console charset details, and the Quake II frame model and mipmap notes are in
[docs/reference/gs-renderer.md](../../docs/reference/gs-renderer.md). Hardware facts below
come from `quake2-ps2` and still need checking against Doom's renderer for each design.
Section index of the reference: Doom renderer interface boundary; Native atlas pages; CPU-only
device acceptance; RGBA and capture acceptance; native drawing adapters; production console
frame ownership; SWF draw scope; additive blending; convex masks; full retail dialog drawing;
paletted UI textures (GSTX); console charset; pre-rendered glyphs; outlines/color terms/screen/
depth masks; retail UI page format survey; Quake frame model; GS and libdraw; texture
coordinates; CLUTs; VRAM and mipmaps.

## GS hardware traps

- **Alpha 0x80 = 1.0.** 0xFF is ~2x overbright. Engine alpha converts with `(a*128+127)/255`
  (or `a >> 1`); vertex RGB 0x80 is identity in MODULATE.
- ALPHA computes `(A - B) * C + D` with **C a scalar alpha** (As/Ad/FIX), never a colour.
  Colour x colour is not expressible; check before promising any two-texture multiply.
- libdraw `draw_enable_blending()` is a static read at primitive emission (PRIM.ABE), not a
  register write. Set it per emission.
- `draw_setup_environment()` defaults to CLAMP and alpha test NOTEQUAL 0 (discards A==0 texels).
- **SCISSOR doesn't clip HOST->LOCAL uploads**; writes past the destination width wrap in VRAM.
- **One XGKICK with several GIF tags: only the last tag may set EOP** (PRE=1 on each tag).
- **TEST.ZTE must be 1** (ZTST ALWAYS, ZMSK 1 when not using depth); ZTE 0 is prohibited by the
  manual though PCSX2 tolerates it. Every primitive writes TEST.
- **PACKED ST's Q reaches the GS only with the next PACKED RGBAQ write** (the GS holds it until
  then). A vertex format of ST and XYZ2 alone draws every vertex with a stale Q: textures slide
  with the camera. Send RGBAQ after ST even when the colour is unused (DECAL).
- **Normalized ST spans the TEX0 TW/TH extent**, the image rounded up to a power of two, not the
  image. The 2D path uses texel (`PRIM_MAP_UV`) coordinates.
- **CLUT CSM1 reorder:** in each 32-entry group the two middle 8-entry blocks swap:
  `(i & ~0x18) | ((i & 0x08) << 1) | ((i & 0x10) >> 1)`. A CLUT uploads as 16x16 PSMCT32,
  4 blocks at CBP (blocks = word address >> 6), DBW=1. Scrambled-but-stable colours mean a missed reorder.
- **CLD:** the Quake backend binds indexed TEX0 with CLD=4 (compare CBP0) and never changes CLUT
  contents after Init. The Doom GSTX path instead writes **CLD 1** on every textured TEX0 (below).
- **TBW must be even for PSMT8/PSMT4** (128-px stride). Page sizes: PSMT8 128x64, PSMT4 128x128
  (64 rows of PSMT8 / 128 of PSMT4), PSMCT32 64x32, PSMCT16 64x64; `dest_width >= 64` for transfers.
- **VRAM is addressed in 256-byte blocks**, not pages. Size a texture by its far-corner block
  (`vram::TextureFootprintWords`), not whole pages.
- GS pixel centers sit at integer window coordinates, texel centers at +0.5.
- Framebuffer expected pixels: model **five-bit storage after every blend** (PSMCT16 truncates;
  capture expands 5 bits to 8) and keep the **eight-channel tolerance**; ideal float RGB needs a
  growing tolerance. FBMSK bits for the 32-bit pixel apply to PSMCT16 too: R 7:3, G 15:11, B 23:19, A 31.
- GS LINE draws its start pixel but not its end. COLCLAMP is on, so sums saturate.
- **Frame and depth formats pair by group** (GS manual 2.5.4): `PSMCT32/24/16S` only with
  `PSMZ32/24/16S`, `PSMCT16` only with `PSMZ16`. The 32-bit profile's depth is `PSMZ16S`.
- Do not trust PCSX2 for GS cost, cache coherence or hardware timing; captures gate regressions only.

## Doom 2D path invariants

- **Layers:** logical adapters in `src/ps2/renderer/` bind native `tr`/`renderSystem`; headless
  creates no GS setup or pixel arenas. Explicit visible `renderer`/`ui` activation adds the
  bounded 2D capabilities; world submission, general shaders, cinematics and vertex-cache buffers
  fail by method name. Only native `ui::Init` sets `R_IsInitialized`; OpenGL stays unavailable.
- Start the logical renderer frame counter above zero (`R_EntityDefDynamicModel` compares to
  `tr.frameCount`). Stage-free materials are not drawn; CPU `ModelTrace` needs the `collision` flag.
- **Frame ownership:** package-root `presentation.cfg` (missing = headless) is read before Common
  startup. One Common frame = events/commands, clocks and NOMAP work, then movie/menu/console draw
  in one GS frame. `EndFrame` fences and presents immediately (`gs::PresentMode::Immediate`); no
  following frame is needed. `dma::EndFrame` itself only kicks: a chain runs while the EE builds the
  next frame, `Kick` waits for the previous chain before sending. Production's Common frames
  pipeline (2026-11-26, `ps2_pipelineFrames`): `renderer::EndFrame(PresentMode::Pipelined)` returns
  with the chain drawing, and the next kick waits for it and presents it first
  (`dma::BeforeNextSend`), flipping at the next vsync of either field. Memory the chain in flight
  reads must stay untouched until then: state blocks are per drawing context, texture copies wait
  for `dma::ChainDone`, and a VU program's chain is rewritten only after `WaitIdle`. Captures,
  redraws between frames and test images present immediately; `LastPresentedContext` asserts no
  present is pending. GS
  vsync paces visible mode (no headless sleep). The vsync wait **sleeps** (2026-11-24): an
  `INTC_VBLANK_S` handler signals a semaphore, then CSR's VSINT confirms the edge (the IMR still masks
  the GS interrupts, so CSR's events stay ours to poll). The background loader (`system/aio.h`) runs
  only while the main thread sleeps; never turn this wait back into a spin. `UpdateScreen` coalesces in-frame redraws, and an
  out-of-frame redraw never advances simulation; guard against recursive Begin/End. A queued
  `ps2_capture` finishes before shutdown.
- **Display modes:** `renderer::DisplayMode` is a resolution index into `system::video`'s
  per-standard table (512 or 640 wide at the standard's lines; production defaults to 640, test
  images to 512), the interlace mode and the frame-buffer profile: `gs::FrameFormat` `Color32`
  (32/32: two `PSMCT32` + `PSMZ16S`, production's in-game default), `Color32Display16` (32/16: one
  `PSMCT32` draw buffer + `PSMZ16S`, presented as a dithered copy into one `PSMCT16S` display buffer
  in the vertical blank; the front end draws a 32/32 preference this way, since two 640-wide 32-bit
  buffers leave too little texture VRAM for the menus) or `Color16` (16/16, `renderer::Config`'s
  default for test images). A loaded map (or `ps2_world` render world) switches to the preference. Live through `ps2_resolution`, `ps2_interlace` and `ps2_frameBufferBits`. A change
  restarts the GS (`renderer::SetDisplayMode`: shutdown, init, `vu::Invalidate`, `tex::MoveVram`);
  never lay the buffers out again under a running GS (PCSX2's hardware renderer then returned stale
  old-format targets to the first readback). FRAME mode (`SMODE2.FFMD` 1) draws a half-height buffer
  shown whole on every field: no flicker filter, both `DISPFB` circuits at line 0. Buffers pad to whole GS page rows (64 lines for 16-bit formats, 32 for
  `PSMCT32`) so a 224-line buffer never shares a page row with the next one. Pixel models use
  `renderer_capture.stored(rgb, bits)`, `frame_size` and `fixed_vram_bytes`.
- **Device:** reset/claim VIF1 and GIF along with the GS (CSR reset alone stalled PATH2 DIRECT).
  The display list (`dma::DisplayList`, `dma_list.h`) is the one command interface (DIRECT
  blocks, `FlushPaths`, VU1 frame constants, programs and batches; no client writes tags). It is built in the 16 KiB scratchpad and
  drained by channel 8 (fromSPR) into a per-frame chain ring the EE never writes, so a kick
  needs no `FlushCache`; a full ring kicks, waits and restarts at offset 0 (a `drains` stat).
  All packet reservations leave room for the final EOP and four-qword FINISH/END terminator;
  DMA, FINISH and VSYNC polls use wrap-safe COP0 Count deadlines in assertion builds; release
  spins. Packet bounds and state preflight are assertions too ([ps2-backend-cpp.md](ps2-backend-cpp.md#validation-and-error-handling)).
- **World pass:** `gs::BeginDepthPass`/`EndDepthPass` wrap the VU1 world draw with a VIF FLUSH and
  a DIRECT block (TEST GEQUAL with depth written, then depth writes masked again), so the state
  lands between whole PATH1 packets. ClearFrame leaves depth 1 (far); world depth is 0xFFFF at
  the near plane. A `GifWriter::SetRegister` costs two qwords (its own tag and the A+D data):
  size `BeginDirect` accordingly. Untextured vertex colour writes 0x80 as 128, half brightness,
  until a textured MODULATE pass makes 0x80 one.
- **Views:** id's `RenderScene` reaches `scene::RenderView` (`ps2/renderer/scene.cpp`) after the
  portal flow; it draws the areas whose `_areaN` entity is on the view entity list with a
  non-empty scissor (empty means shadows only), in one `world::BeginPass`/`DrawArea`/`EndPass`.
  The scissor is the portal winding's screen rectangle, projected through `tr.identitySpace`,
  which `InitLogical` must set as id's `Init` does (left zero, every rectangle collapsed onto
  the world origin and a portal at the screen edge culled its area). Cameras use a 4:3
  horizontal field of view (`system::video::kDisplayAspect`), never the buffer's width/height. The world pass's far
  plane is 65,536 units (`scene.cpp`): `world_lm.vusl` skips a triangle with a corner past it, and
  retail sky boxes reach 14,000 units from inside a level. `scene::BeginFrame` resets id's frame arena once
  per renderer frame (presentation does it). A cooked world's packets are freed only between
  renderer frames (`FreeCookedMap` waits for the DMA).
- **World textures (GSTX v2):** a file is the texture's GS memory image (levels and CLUT) plus the
  `PSMCT32` rectangles that write it; `DisplayList::UploadImage` sends it at any block (FLUSH,
  `BITBLTBUF` with `DBW 1`, REF under `DIRECT`, `TEXFLUSH`) and `RelocateTex0`/`RelocateMiptbp`
  move the cooked block addresses. Never reorder or copy its texels on the EE. Fixed-LOD draws:
  `TEX1.LCM` 1 with `K` = level << 4. `renderer::DrawingContext()` asserts an open frame.
- **Rigid entities (2026-12-05):** once the game binds its entities, a moved door's or mover's batches
  draw after the areas' with its own matrix (`DisplayList::SetViewProjection`: the pending batch
  starts, `FLUSHE`, the mvp rows unpack over the frame constants'); every other batch keeps the view's.
  Never unpack into the frame constants while a world program may run.
- **Streamed copies leave the heap 256 KB** (2026-12-06, `kStreamHeapReserveBytes`,
  `heap::LargeHeadroom`): texture copies and packet read-aheads refuse to cut into it (after freeing
  the copies no pass keeps); a planned area's packets ignore it. Without it a debug textured view's
  copies took the heap's last bytes and the next ordinary allocation failed. The headroom counts
  fragmented free blocks too, so a copy that is not a planned area's also goes back if it took the gap
  between the heap's tiers below the reserve (`TryAllocStreamCopy`, 2026-12-07): the reserve stays one
  block. Counted alone, a layout shift of 9 KB left no 80 KB block for a capture's strip.
- **Streamed world packets (2026-11-30):** a map's D3WD (v8, packets its last section) keeps everything
  before the packets resident (`world::Open`); each area's packets stream into a copy of their own
  (`world_packets.cpp`), checked against the area's checksum and batch headers as they land. A pass waits
  for its planned areas' packets (geometry has no fallback; an area refused is left out), then reads ahead
  the areas nearest the drawn ones, up to three portals further, under a 1.5 MiB budget. A copy leaves only
  once `dma::ChainDone` says no chain REFs it. A batch's packet is `BatchPacket` (its record names its
  area); never index `sections.packets`, null for a streamed world. The core test's `world::Load` still
  holds the whole file.
- **Streamed world textures (2026-11-24):** a map's D3TX keeps only its tables in EE memory; each
  texture's file streams into its own copy on the loader thread. A pass requests its drawn areas'
  textures first, then the view area's portal neighbours'. It waits for them only after a jump
  (first pass, teleport, a switch turned on); otherwise a missing copy draws as a VRAM fallback
  (`stream_misses`). Copies leave over a 2 MiB budget only once `dma::ChainDone` says no chain still
  uploads from them. Details: RENDERING_ARCHITECTURE.md 10.5, "Streaming as built".
- **Textured world pass:** a map's `.d3tx` stays resident in one VRAM arena (`world_textures.cpp`:
  best fit, LRU, first evicting what this pass neither drew nor planned). The arena shares the whole
  texture range with the UI's textures (2026-11-25): a UI texture that finds no room fences, then the
  arena gives back its end (`YieldVram`, never while a pass is built). UI textures idle 30 frames
  release their pages (`tex::ReleaseIdle`) and the arena grows back over them (`GrowArena`). Each batch's state block is per material and per drawing context: a frame
  rewrites only its own context's blocks, never one the chain in flight reads.
- **Mid-pass eviction (2026-11-25):** when a view's textures exceed the arena, a batch's diffuse or
  page may evict a texture the pass drew or still needs. The victim is the one whose next use in the
  pass's plan is furthest (`AdvanceBatch` walks the plan, pinning the current batch's two). This is
  safe because the GS runs the chain in order: an upload lands after every batch that drew from those
  blocks (`UploadImage` FLUSHes first). The pass's first victim links each planned use to its
  texture's next one (`LinkUses`), and `AdvanceBatch` keeps every texture's next use from there:
  never walk the plan per victim (it cost about 285 µs of EE each on a console, 2026-11-26). **Never rewrite a state block the pass already REF'd**: the
  DMA reads it later, so earlier batches would draw from the new address. A texture that moves
  within a pass takes a moved block from a per-context pool (`CurrentBlock`). The pass draws its
  batches grouped by texture (`BatchOrderKey`, fixed order every frame so coplanar surfaces never
  trade places), then their material passes, and the plan covers both; the sky box evicts through it
  too. A texture this pass needs no more ranks by its first use in the plan, as if it repeats. `world::PlanArea` names a pass's areas first; the pass makes their textures resident
  before drawing and repacks the arena when a view's new set will not fit around the old (PAL's
  north view needs it: first fit packed it by luck).
  `TEX1.K` = log2(UV per unit) + log2(texture size) - log2(GS pixels per unit at depth 1).
  `ps2_world textures on|off|status`; the untextured captures and the lightmap-only ones (below)
  are held to references, the textured ones are checked by eye.
- **Lightmap pass:** the frame's *other* GS context (contexts alternate per frame) is set for it
  by `gs::BeginDepthPass` (this frame's buffer with alpha masked, ZBUF masked, GEQUAL, ALPHA
  `(Cd - 0) x As + 0`, bilinear LOD 0, clamp) and handed back its own frame by `EndDepthPass`.
  Both contexts share **one CLUT buffer**: a page's `TEX0` (CLD 1) loads its CLUT, so the program
  kicks it only after the base pass's windows; never put it in the material's A+D packet. Pages
  are `PSMT8` ramps (alpha = index, 0x80 = 1.0, up to 0xFF), drawn with `TFX` DECAL OR'd in at
  run time. Alpha-tested surfaces get no lightmap pass (it cannot test the diffuse's alpha and the
  GS has no EQUAL depth test): the cook lights them per vertex. `ps2_world lightmaps on|off`.
  The retail gate holds every lightmap-only capture to `world_reference.py`'s model of the pass
  (`--lightmaps`): the cook's `<stem>.lightmaps.raw` (the pages read back out of the D3TX) sampled
  bilinearly at the perspective-correct lightmap UV, times the vertex colour, `>> 7`, saturated.
- **Material passes** (D3TX v3, 2026-11-21): a material's base pass takes its alpha test
  reference from the cook (`TEST.AREF`, 0x80 = 1.0) and its stage colour in the vertex colours;
  its additive stages (glow maps) are passes the world pass draws after its areas, each batch
  again with the pass's texture, ABE set (the base context's ALPHA is `(Cs - 0) x FIX + Cd`, FIX
  1.0, from `gs::BeginDepthPass`) and a constant colour every vertex takes. The same vertices give
  the same depth, so GEQUAL lands a pass only where its surface is nearest, in any order. Colours
  and conditions that time drives are cooked expression nodes the EE evaluates once a frame. Pass
  textures sit at the arena's top and are evicted first: a frame's diffuse textures never give
  way to them (`pass_fallbacks` counts the passes left out). Passes draw only textured.
- **Sky** (D3TX v4, 2026-11-23): the textured pass draws the map's sky box first (six cooked faces,
  DIRECT fans with STQ over w, cut on the EE to the guard band, depth untouched), then every sky
  surface into depth alone (`ATST NEVER`, `AFAIL ZB_ONLY`) before the other batches. The faces give
  way first, even after they drew: their `TEX0` is in the chain's DIRECT data, no state block. Any
  pixel no surface covers shows the sky (a doorway without its door model).
- **Switchable lights' layers** (2026-12-06, RENDERING_ARCHITECTURE 8.2): a D3WD v8 area's batch range
  ends with its layer batches (copies of base batches' triangles on their quantisation, so depths
  match). `idLight` binds each layer light's def by name; `world::UpdateLayers` sets each layer's level
  (1/32 steps) per view from its lights' shaders. The layer phase, after a pass's batches: a paged layer
  batch writes its page into the frame's alpha through the lightmap pass (FBMSK masks the colour; the
  base pass draws under the sky's never-passing alpha test), its page's CLUT first replaced by the
  layer's ramp at its level (layer pages are only ever read by layers), then adds its diffuse times
  its chroma at `(Cs - 0) x Ad + Cd` with blended tags over the material state's. Only in 32-bit draw
  buffers with lightmaps on; `EndLayerPhase` gives back `BeginDepthPass`'s registers.
- **Projected lights** (2026-12-13, [flashlight.md](../../docs/reference/flashlight.md)): the D3TX's projector
  textures (v8, `kPackFlagProjector`, Light8 with a black border) are named by their light material;
  `world::SetProjector` has a pass draw a projector phase after the layers, in their blend: each area
  batch into the frame's alpha through `world_lm`'s projector mode (`ProjectorState`, TFX MODULATE,
  word 3 = 2), then its diffuse times the light's colour block at `(Cs - 0) x Ad + Cd`. 32-bit draw
  buffers only. Write the colour block for the frame's own context only (the chain in flight reads the
  other's). The scene picks the projected light def this view may see whose shader is the level's
  (the player's flashlight: its view light) and passes its `lightProject` rows; batches outside its lit
  volume are left out of the plan and the draw alike. Skinned models draw in the same phase through
  `model_skin`'s projector mode, the rows times each entity's transform. Since DL1 (2026-12-14) up to
  `world::kMaxProjectors` (3) lights a view, a phase each (`SetProjector(slot, ...)`): any light def the portal
  flow reached that `idLight` did not mark baked (`world::MarkLightDef`: unbound map lights are the bake's),
  with a cooked projector material (the job's `dynamic_lights`: weapon flashes, bound map lights), point
  lights included (their falloff coordinate scaled 0..2 into a centred tent), its colour id's registers. DL2 (2026-12-15)
  adds projectile, explosion and fx lights, bakes a light stage's texture matrix into the rows' S and T (the scene,
  `LightProjector`), draws a light's models only where their entity's box (`ModelBounds`) reaches it, and leaves out a
  later light whose batches would take the view past `kProjectorBatchBudget` (384), decided in the plan and followed
  by the draw. Lightmapped alone, the phase
  adds the untextured colour, which the retail world gate holds to `world_reference.py`'s projector.
  Debug `ps2_world projector on|off|status`.
- **Subviews and mirrors** (2026-12-15, [OFFSCREEN_RENDERING.md](../../docs/plans/OFFSCREEN_RENDERING.md)): a frame may
  draw several world passes into one chain (`scene::DrawSubview` runs id's `R_RenderView` on a moved copy of the
  view, scissored to a rectangle). Anything a pass REFs must stay as written until the chain ran: model transforms
  count on across a frame's passes, texture state blocks are stamped with a chain serial (never a per-pass counter),
  and a view picks its lights from its own `viewLights`, since a view inside another moves `tr.viewCount` on. A
  mirror (`SS_SUBVIEW`, found at load, `ps2_subviews`) draws its reflection first under an oblique near plane on its
  plane, with the guard band narrowed to the screen; then its depth with the sky's and its multiply over it. It draws
  no lights: each projected light pointed at its camera (the flashlight) gets a glow quad of the cook's `_ps2/lightglow`.
- **Blob shadows** (2026-12-15, [CHARACTER_SHADOWS.md](../../docs/plans/CHARACTER_SHADOWS.md), `ps2_shadows`): the nearest 16
  drawn characters each get a flat decal-like quad of the cook's `_ps2/blobshadow` (an intrinsic image, as
  `_quadratic`) at their origin, written into the decals' buffer after the entities under one identity transform
  with the decal depth nudge. No floor trace: `FastWorldTrace` walks only the BSP's structure (it misses grate
  floors) and `Trace` over the cooked triangles cost 4.8 ms of debug EE time. **Planar shadows** (SH2, `ps2_shadows 2`):
  the nearest 4 characters whose probes' light leans one way (D3WD v11's per-probe direction) draw their skinned
  batches again under a flattening transform into the frame's alpha alone (`gs::BeginShadowMask`, `ShadowState`), and
  `gs::EndShadowMask` darkens where the alpha's top bit is set (DATE), once per pixel; after the projector phases,
  which leave their alpha behind (the mask clears it first). **Light shadows** (SH2b, `ps2_lightShadows`, off by default): a projector light reaching
  characters draws its image into alpha for every batch with a base pass and no alpha test first, then their flattened
  batches writing alpha 0 (`gs::BeginLightShadow`), then their diffuse, then the alpha-tested ones a batch at a time
  (an image covers a grate's holes): keep the walks planned alike (`WalkTakes`, `PlanProjectorBatch`).
- **Bump mapping** (2026-12-17, [BUMP_MAPPING.md](../../docs/plans/BUMP_MAPPING.md), `ps2_bump`): the view weapon's bumped
  batches (D3SK v4, their index textures in the D3TX v11) draw again after the opaque models. Each batch's relit CLUT is
  uploaded over its layer texture's own (CLD 1 loads it with the draw), then the frame's colour is multiplied by its
  alpha with the frame's alpha masked (`PassBlend::MultiplyColor`): a GUI drawn after reads that alpha, and PCSX2's
  hardware renderer darkened the whole frame while it was written. Keep `PlanBumpBatch` in step with `DrawBumps`.
- **In-world GUIs** (2026-12-06, R7 G2): the game binds each entity's cooked GUI records
  (`BindEntityGuis`); a view redraws its GUIs in reach (`world::CollectGuis`, before the pass) inside
  `ui::BeginWorldGui`, where the render system's 2D calls record GUI-space triangles instead of
  drawing (no flush while it is open). `world_gui.cpp` packs them into world batch packets of the
  cooked format, drawn by `world_lm` after the glows under the GUI's matrix (lifted off its surface by
  a depth-sized step), each run with its pass's blend, depth tested and unwritten. Passes of materials
  no area draws (GUIs, models' translucent surfaces, entity quads) take state blocks from a 128-slot pool that never hands out one this frame used; a pass past it is left out (`pass_fallbacks`), and at 64 a Marine HQ corridor's 83 lost a pane of glass (2026-12-16). Text
  (G3, 2026-12-07) draws with the fonts' atlases the world cook adds (`newfonts/<family>/48`); a view
  draws the nearest 8 GUIs and leaves out glyphs under 3 pixels tall, and when the 64 KB of a context's
  packets run out the farthest GUI loses its last batches (`full_passes` on the `GUIS` line). Texture
  matrices (G3, 2026-12-08, D3TX v6): the cook composes a stage's `scroll`/`scale`/`rotate`/`centerScale`/
  `shear` into six expression nodes of its pass (`kPackPassMatrix`); the GUI packer evaluates them per
  frame, drops whole periods from the offset (the textures repeat) and transforms each vertex's UVs,
  a batch's UV units shrinking when they would pass s16. Area batches never plan or draw a matrix
  pass (`AreaPass`): their UVs are in their packets. A capture's `GUIS` line names the GUIs drawn and
  `GUIVIEW` gives each one's world corners; `ps2_world guis list` logs every bound GUI's place and
  `ps2_world guis status` the last pass's line with `GUISKIPS` (candidates left out by reason). An
  entity reaches a view only through its area references, placed by its model's bounds: an inline
  model the cook keeps whole (a GUI-only `func_static`) has no model the game loads, so the cooked world
  registers a bounds-only one under the GUI's entity name (`GuiBoundsModel`, 2026-12-10). A GUI on an animated
  model's surface (the view weapons' ammo displays, 2026-12-15) has no cooked record: `CollectGuis` places it
  each view from the instantiated model's `guiSurf` surface through id's `R_SurfaceToTextureAxis`, its view
  taking the entity's depth squeeze (`GameGuis::depthScales`, `UseMatrix`); `GUIS` names it `model/1`. The cook
  gathers the weapons' GUI files (classes with `model_view` and `gui`) with the world's.
- **Scene models** (R4 E1 and E3, 2026-12-10, `world_models.cpp`): `ps2_models` (debug) registers render
  entities drawn after the areas' batches under each entity's matrix, through one of two paths (`ps2_models
  skin cpu|vu`). The CPU path (debug and test builds only) instantiates them through id's CPU skinning and
  packs them on the EE into world batch packets (`WriteListPacket`, `world_batch.cpp`, shared with the
  GUIs) for `world_lm`; the VU path draws each surface's cooked D3SK batches through `model_skin.vusl`,
  the EE writing only each batch's palette from id's `jointsInverted` (`DisplayList::DrawSkinnedBatch`: a
  CNT after the packet's REF). A game entity's translucent surface draws its cooked passes in the world's pass
  phases (`DrawModelPasses`, blocks from the GUIs' pool; eyes through the cook's baked eyeball deform, a
  flagged D3SK v2 surface, their texture matrix folded into a per-draw UV header qword; sprite and tube
  deforms (muzzle flashes) as EE-built list packets per view, their D3TX v7 passes' `Parm` nodes read from
  the entity's `shaderParms`, 2026-12-12); other deforms and the scene's translucent surfaces are left out and
  named on the `MODELS` line. **The pool's colour blocks hold VIF codes:** size and write them for every
  slot a pass can take (an unsized pool overran its table and sent `VIFcode 0xffffffff`).
  `world_batch.cpp` holds the store so the core images link `world.cpp` without id's renderer: keep engine
  calls out of it. **Depth hacks** (E5, 2026-12-11): a model's `weaponDepthHack` squeezes its window depth
  into the quarter of the range nearest the eye through `gsScale.z`/`gsOffset.z`, which
  `DisplayList::SetViewProjection` unpacks with every matrix (`ModelDepth`, `UseMatrix`); its clip space
  stays the view's. **Never change a matrix's z row to move depth:** VU1's CLIP judges z against |w|, and
  a vertex behind the eye is outside only because z exceeds |w| there; id's scale of z (and any blend
  toward w) let the view pistol's arms behind the eye through, drawn through a negative w.
  `modelDepthHack` adds its offset to clip z (nearer is larger here), which keeps that. id's portal walk
  already drops entities by `suppressSurfaceInViewID`/`allowSurfaceInViewID`; `ps2_world viewid` sets the
  debug view's ID. **The game's md5 entities** (E6, 2026-12-12) draw through the VU path too: each skin
  (`<mesh>.d3sk`, the map cook's `entity_meshes`) loads at its model's first draw (`world::GameSkin`) and is
  freed at the map's unload; the entity's `customSkin` remaps its materials, and a surface the D3TX has no
  base texture for is left out. Each entity's colour block is its ambient light from the D3WD's probes
  (v10, `world::AmbientLight`, `ps2_world ambient`). `ps2_world models off` leaves them out (the map gate's
  reference-held captures). Their materials' LOD (`TEX1.K`) comes from the cooked UV density, which the cook
  measures on the meshes' bind-pose triangles for a material no area draws: without it (density 0) a
  character drew its smallest mips (2026-12-12). At 640x448 their LOD samples the base level wherever the
  characters' walk looks (`ps2_world lod base`, debug, changed no capture); faces and fingers owe their
  shape to the cavity bake of their normal maps (RENDERING_ARCHITECTURE 10.2).
- **Translucent materials** (`kPackHidden` in the D3TX, 2026-11-25) have no base pass: their stages
  are passes drawn after the opaque glows, phase by phase (`PassPhase`: lit diffuse, multiply, darken,
  add, alpha). Each phase opens with `gs::SetPassBlend` (it starts the pending batch, FLUSHes, then writes
  ALPHA and ZBUF): depth stays tested GEQUAL and is no longer written. Multiply is `Cd x As` with the
  image's luminance cooked into the texture's alpha (TCC 1, MODULATE with vertex alpha 0x80); darken
  (D3TX v9) is `Cd - Cd x As`, id's `gl_zero, gl_one_minus_src_*`, which fades back to the frame as the
  alpha goes to zero (a multiply by one minus it goes black); over a coloured image (blood) it draws a
  pass a channel in its own phase, `SetPassBlend` masking the frame's other channels (FBMSK) and
  `EndDepthPass` restoring them; the lit diffuse takes the batch's vertex
  colours (the unlit page block). Untextured passes draw them as any surface. A translucent material's surface is
  other triangles than the one it lies on, so its area batches draw with the window depth nudged toward the eye
  (`kDecalDepthBias`, `kViewMatrixBiased`, 2026-12-15): without it a vending machine's lit front lost triangles. **Runtime decals**
  (2026-12-13, RENDERING_ARCHITECTURE 13.2 "As built") are EE list packets a pass (`AddDecals`), their
  fade in the vertex colours through the unlit block; the GS has no polygon offset, so their transform's
  `ModelDepth.bias` adds `kDecalDepthBias` to the window depth ([decals.md](../../docs/reference/decals.md)).
  **Rigid models spawned in play** (2026-12-14: gib pieces, dropped items, brass, projectiles): the world
  cook makes each mesh model the classes spawn (and the map places none of) a one-joint `.d3sk`;
  `CollectModels` draws a static model with one and no cooked record through `model_skin` with an
  identity joint (`RigidModelCooked`).
  **Entity quads** (SP1, 2026-12-14, the map's `.d3eq`): flares, sprite flares, lock lights and glass the merge
  keeps with their entity, built per view in `AddEntityQuad` (id's flare deform; plain quads of one material
  in runs of 12 a packet, VX3), their passes' Parm nodes the entity's live parms (`kPackPassEntity`,
  `PassColorAt`'s `parms`). They share the particles' 64 KB per context.
  **Death fades** (2026-12-14): an entity with a time of death (parm7) whose materials burn away
  (`DeathFade`, id's registers) draws its opaque batches after the alpha phase's passes, blended by its
  colour block's alpha, planned there too (`ModelDraw::fading`); keep a new model draw path's plan in
  step with where it draws.
  **Particles** (P1, 2026-12-14, RENDERING_ARCHITECTURE 13.1 "As built"): an entity whose model is an
  `idRenderModelPrt` or the smoke's snapshot (`_SmokeParticle_Snapshot_`) draws id's EE-built quads as list
  packets of 12 quads a pass (`AddParticleSurface`), their colours id's through the materials' `vertexColor`.
  **Wounds** (id's overlays, O1) are copies of the cooked batches holding their triangles, built once and
  REF'd in place: id frees one through `RetireOverlayBatches`, which waits for the chain that last drew it.
  The retail gate's
  reference rasterizes the cooked D3WD's own triangles (`world_reference.load_cooked_triangles`),
  since a lit cook's vertex colours are the baked chroma.
- **Texture hazards:** queued TEX0 references are hazards even before a kick. Dirty reupload,
  eviction, destruction and image close drain/FINISH (flush queued UI references) before
  overwriting or releasing VRAM. Uploads retire PATH2 before synchronous PATH3 chains.
- **Shutdown order:** movies, then fonts, then UI images/geometry, then the caller-owned device.
- **UI collection** owns 4,096 vertices, 6,144 indices and 128 runs; fill each returned span before
  the next allocation; invalid requests are asserted before flushing. Half UVs are decoded from bits
  (assert exponent below 31). `color2` must be exactly 128 outside the SWF scope. Assertion builds
  reject unsupported blend/mask/depth state instead of normalizing it. Console coordinates map once from 640x480 to GS 1/16.
- Textured triangles reserve 30 qwords and write TEX1/TEX0/CLAMP/ALPHA/TEST/PRIM every time, so
  command-half drains cannot inherit state. Degenerate triangles are skipped.
- **Native atlas pages / `idImage`:** native `idImage` keeps the full logical atlas dimensions;
  `SWF_Render` derives UVs from the atlas material and `GetScaledGlyph` expands UVs by half a
  texel. Preserve UVs; never clamp them or rescale the texture. Canonical page-intersection
  rules are in the reference.

## Native atlas pages

Retail UI draws only resident GSTX images (`PalettedImage`); the streamed UIPG page cache was
removed. The surviving rules: split geometry at page boundaries from the canonical original
triangle and shared constraints (chaining clips gave a 1/16-pixel seam mismatch), keep that math
single precision on the EE, and (assertion builds) validate the whole queued collection before emitting packets under
the collector's reentry guard. Full text: reference, "Native atlas pages".

## Paletted GSTX images

- PSMT8/PSMT4 pages without padding (widths multiples of 128, heights whole GS pages, max
  512x512); PSMT4 stores the even texel in the low nibble. CLUTs share a 64-wide PSMCT32 texture
  of 16x16 tiles; its alpha goes through the RGBA `(a*128+127)/255` path.
- A page and its CLUT bind together (`tex::BindPair`): neither may evict the other, and both
  addresses are final before either upload. `gs::Upload` checks only layout/address; draws add
  the CLUT block and clamp region.
- Every textured primitive writes TEX0 with CPSM PSMCT32, CSM1, CSA 0 and **CLD 1**.
- A triangle picks its placement by **UV centroid** (nearest within one texel as fallback;
  empty glyph quads included) and samples with **region clamp** on the placement rectangle.
- Load checks tables and every CLUT/page FNV before publication; the owner keeps the EE copy for
  re-upload after eviction.

## SWF draw scope

- Native SWF draws inside a bounded scope: flush before entering/leaving, restore saved native
  state/color, never cross a frame or shutdown boundary. Inside it, zero additive color may be 127
  or 128 (treated as zero); do not premultiply vertex RGB twice.
- **Additive (mode 8):** ALPHA `(Cs - 0) * As + Cd`, ABE on; straight RGBA input.
- **Color terms:** second pass with PRIM.FGE, fog coefficient 0, FOGCOL = term + 1 adds
  `add x alpha`; negative terms use `(0 - Cs) * As + Cd`. Additive alpha terms stay refused.
- **Screen (mode 4):** the PC result is `Cd + Cd x S`; one channel per pass with FBMSK and channel
  CLUTs; RGBA pages cannot do it.
- **Masks:** convex masks (<= 64 triangles, 16 boundary points, four active, 64 planes) clip on
  the CPU; every other mask goes to the Z16 depth mask (depth 0 written, masked content tests
  GEQUAL, removal rewrites 1). Only one depth mask at a time; two are refused. Flush before every
  mask mutation; key masks by display entry; empty masks clip everything.
- **Outlines:** line records draw in both directions as GS lines, one pixel wide.

## Pre-rendered glyphs

Menu text draws baked glyph bitmaps at the exact on-screen size. Texel-exact copies under bilinear
need rectangles spanning whole texels, starting half a pixel above/left of a whole pixel (1/16 fixed
point makes that exact); sample texel centers so region clamp never reaches a neighbor. Glyph and
outline share a rectangle in equal halves, drawn as two rectangles. The console instead draws the
catalog's `bigchars` at full resolution through the paged triangle path.

## Quake II reference (labeled)

The Quake frame model (2D->3D->2D interleave, deferred present, TEST register layout), mipmap/LOD
and VRAM-heap notes are Quake-only; see the reference file before reusing them.
