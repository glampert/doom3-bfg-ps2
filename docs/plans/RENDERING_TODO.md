# Rendering implementation TODO

Companion to [RENDERING_ARCHITECTURE.md](RENDERING_ARCHITECTURE.md): the same work as its
section 19 gates, broken into concrete steps in the proposed order. Opened **2026-11-03**;
status as of **2026-11-26**: R0 and R1 done but for the hardware probes, R2 in progress (the
lightmapped, textured world with material passes, the sky and chroma subdivision is done,
declarations read their text on demand, the world's textures stream and translucent stages draw;
the R2 gate's emulator checks, the frame log and its first console run are done, load-game remains).
Status as of **2026-12-10**: R3's switchable-light layers and R7's in-world GUIs are done; R4 is
under way in [ENTITY_RENDERING.md](ENTITY_RENDERING.md) (E0-E4 done: the reference scene, cooked skins,
VU1 skinning and animation with VU0 joint math); R5, R6, R8 and R9 not started.
Tick items as they land; move a step's measurements into the plan's decision log
(section 20) and its acceptance into [PORT_STATUS.md](../PORT_STATUS.md). Every step keeps
the headless and 2D gates green (`make test-headless`, `test-renderer`, `test-ui`) and the
production link free of test inputs. Section numbers in parentheses point into the plan.

## Prerequisites outside the renderer

- [x] Production `Frame` calls the game's draw path: a `RenderScene` step inside the
      presentation bracket, after the game tick and before the console draw (5.2, 19).
      The bracket's step exists since 2026-11-05 for the `ps2_world` viewer's fixed camera;
      the game's own views followed on 2026-12-04 (`Present` draws `idGameLocal::Draw`'s player
      view, cinematic cameras and id's screen fade with a map loaded).
- [x] Common owns a loaded map in production (M3 work in
      [IMPLEMENTATION_PLAN.md](IMPLEMENTATION_PLAN.md), steps in [M3_TODO.md](M3_TODO.md)): since
      2026-12-02 `map MAP` runs id's `ExecuteMapChange`. R0 and R1 used the game test image with the
      authored graybox map (`src/tests/data/graybox_map/`) before it.
- [ ] Decide and record the PC reference capture method (Wine on this Mac, or a Windows
      machine) (20.3). Deferred on 2026-11-24 until the frame is more complete: R2's gate no
      longer compares with the PC, and the first comparison is R7's start-sequence gate, once
      models, lights and particles draw.

## R0: toolchain, display list, frame model

- [x] Import `vclpp` (with nested `parse-utils`) and `vu-checker` as pinned submodules under
      `src/external/`; record both in `REUSE.md` and the pins in
      [vclpp-submodule.md](../../.claude/rules/vclpp-submodule.md); CI checks out submodules
      (2026-11-03).
- [x] Build the pinned vclpp into `build/tools/vclpp` from the Makefile (the reference's
      out-of-tree `BIN_TARGET` rule, rebuilt when the submodule's sources change)
      (2026-11-03).
- [x] Add the Makefile VU rule (`vclpp -I ... -Wundef -Werror -j`, `openvcl`, `openvcl -c`,
      `dvp-as`, `check_vu_code.py`, delete the object on failure), a `VCL_FILES` list and the
      `.vutext` link into every image; CI installs `g++` for vclpp, and the image's `openvcl`
      and `dvp-as` are proven by quake2-ps2's build on the same digest
      ([ci.md](../../.claude/rules/ci.md)). `passthrough.vcl` (6 instructions, with a
      null-tag drain guard) and `vu.h` are the first program and header; the core gate's
      `renderer/passthrough-microprogram` check reads them (2026-11-03).
- [x] Replace vclpp, openvcl and vu-checker with oxide-vcl (`src/external/oxide-vcl`, built
      by cargo, oxide mode with every optimization), CI installing Rust; tune the world
      programs for it: the transform pipelined, the strip loops a window at a time, the walk
      state in registers, no ordering barriers (2026-11-16).
- [x] Write the VU programs in VUSL and build them with oxide-vusl: `passthrough`, `world_lm`
      and `world_strips` from the VCL ones, the clipper a library resident at 1536 that both
      world programs call (`vu::Bind` uploads it once), and `vu.h` taking the data memory map
      from the generated headers; same kicks and vertices over mars_city1, 3-6% more VU1 cycles
      a triangle (2026-11-21).
- [x] Import `qwords.h`, `math/vec_mat.{h,cpp}` and `PS2_DECLARE_VU_MICROPROGRAM` from
      quake2-ps2 with `REUSE.md` rows; the VU0 asm and the qword copies are proven against
      scalar references by the core gate's `math/*` checks rather than a one-off test ELF
      (2026-11-03).
- [x] Mechanical move of `cmd_buffer.*` to `dma.{h,cpp}` under `ps2::renderer::dma`
      (`dma::Init/BeginFrame/BeginDirect/Kick/WaitIdle/GetStats`) (2026-11-03).
- [x] `ps2::renderer::dma`: `DisplayList` in the scratchpad (two 8 KiB halves, `fromSPR`
      drains, CNT/REF/CALL tags with TTE VIFcodes, END) and two per-frame chain rings
      (`renderer::Config::chainRingBytes`, 128 KiB today; a full ring restarts at 0 rather
      than wrapping through NEXT, see 20.1); the 2D DIRECT path runs on it with the GS scene
      captures unchanged and no `FlushCache` per kick (2026-11-03).
- [x] Asynchronous frame: `dma::EndFrame` kicks without waiting and `Kick` fences on the
      previous chain, `gs::Present(..., Pipelined)` flips at an EVEN field for 30/25 fps, and a
      PAL presentation sets `com_engineHz` 50; the GS gate's `pipelined-present` check drives
      the raw frame model (4.1, 4.2) (2026-11-03). The 2D path keeps its immediate present.
- [x] `DisplayList` is the one command interface: DIRECT blocks, `FlushPaths`,
      `SetFrameConstants` (with the VIF1 double buffer), `SetProgram`, `DrawBatch`,
      `UnpackBatch` and `EndBatches`, each reserving its own ring room; tag writers are
      private and `vu::Bind` only resolves residency. The `gs` draw functions take the list
      as a parameter, `dma.h` holds the DMA tag and address encoders and `vif.h` the VIFcodes
      (host-safe, shared with the D3WD validator), and `gs`
      supplies the window transform and `DrawingTag` (`Primitive`, `VertexFormat`) the
      world's frame constants use (2026-11-04).
- [x] `ps2::renderer::vu`: program table, resident region and swap region laid out from the
      measured programs, prebuilt MPG chains (REF pieces of 256 instructions plus RET), `Bind`
      emitting one CALL only on a change, `Invalidate`, frame constants, upload and
      eviction statistics; the GS gate's `vu-passthrough` draws the first PATH1 sprite
      (2026-11-03). `kernel.i` (quake2-ps2's clipper and window macros) is imported with its
      first consumer, `world_lm.vcl`, at R1, so nothing unverified sits in the tree.
- [x] Register new units in `config/sources.mk` (`RESIDENT_SUPPORT_CXX_SRC`,
      `CORE_BACKEND_CXX_SRC`, cold units in `SIZE_OPT_CXX_SRC`); `make compiledb`
      (2026-11-03).
- [x] Gate, emulator part: `make` builds and checks a VU object; the existing 2D scene draws
      through the new chain with pixel parity in `make test-renderer`; the chain ring
      overflow is an expected-fatal probe (`renderer-direct-overflow`) (2026-11-03).
- [x] VU window overrun: a batch past its input half is refused at load in every build
      (`world_format.cpp`, VIFcodes included), and the host tests unpack every graybox packet
      through an independent VIF model that fails any write past the half (2026-11-04).
- [ ] Gate, remaining: hardware probes written for `DATE` (also the PCSX2 software renderer),
      large texture coordinates, DMA cache coherence and a `PSMCT16S` scratch sharing the
      `Z16S` buffer, run at the first console session.
- [x] Docs: `docs/testing/core.md` lists the new markers and probe, `BUILD_INVENTORY.md`
      the moved and added units (2026-11-03). The profile cvar's `CVARS.md` row moves to R1,
      where the cvar is added.

## R1: first world pixels

- [x] Cook: `asset_reexport world` producing `.d3wd` (areas, portals, nodes copied; WA
      batches with s16 positions, 4.12 UVs, strip index stream or plain strips, 64-byte
      headers; the compact CPU mirror) from a text `.proc`, `make world-cook`; host tests
      (`world_tests`: parser, strips, round trips, corruption, every packet through an
      independent VIF model) (6.1, 6.2, 15.1) (2026-11-04).
- [x] The authored graybox map: two rooms with basic shapes and a doorway portal,
      `.map`/`.proc`/materials/cook job generated by `graybox_fixture.py` and checked by
      `test_graybox_fixture.py` (winding, areas, portal facing, nodes, T-junctions)
      (2026-11-04).
- [x] Cook mars_city1 area 2: a `.bproc` reader for the retail containers (15.2's byte
      order traps), then the same cook (2026-11-07). `assets::ParseBinaryProc` reads
      `generated/maps/game/mars_city1.bproc` to its exact end; the job
      (`config/world_mars_city1.json`, `make world-cook-retail`) names the container and cooks
      the whole map: 56 areas, 50,332 triangles in 2,138 batches, 2.7 MB. `make
      test-world-retail` draws area 2 from the player start and the corridor beyond its doorway,
      each capture matching a rasterization of the `.bproc` at 99.7 to 99.9 %
      (`docs/images/renderer-world-7-*`). Two findings: the world pass's far plane moved from
      8,192 to 65,536 units, since the sky box around area 2 spans 14,000 and `world_lm.vcl`
      skips a triangle with a corner past it (depth goes as 1 / distance, so the plane costs no
      precision); and the retail material names need declarations in a test package, or id's
      declaration manager makes implicit materials whose images the PS2 refuses.
- [x] `ps2::renderer::world`: load `.d3wd` whole into a 64-byte-aligned `TAG_RENDER`
      allocation, validated in every build (`world_format.cpp`, shared with the host tests)
      and written back once; `world::Draw` REFs every batch (2026-11-04).
- [x] The `_areaN` model adapters over the compact CPU mirror; `InitFromMap` takes portals and
      nodes from the D3WD behind a tagged seam (5.2, 5.4): `world_map.cpp` builds the areas,
      portals, nodes and one `idRenderModelStatic` per area whose surfaces reference the
      mirror's indexes and carry its s16 positions on `srfTriangles_t`, which `R_LocalTrace`
      decodes; a map without a `.d3wd` still loads its `.proc` (2026-11-05).
- [x] `ps2::renderer::scene::RenderView` consuming `viewDef_t` after
      `FindViewLightsAndEntities`, drawing the world areas the portal flow listed; frame
      arena initialised by `ps2` with a small tagged size (one 128 KiB arena, 16-byte
      rounding); `RenderScene` without a gui model or post-process pass (5.2 table, 5.3)
      (2026-11-05).
- [x] The removed frontend units leave the campaign list and the kept symbols move (5.2
      table): `tr_frontend_addlights`, `tr_frontend_addmodels`, `Interaction`, the four
      shadow-volume job units, `tr_frontend_deform` and `GuiModel` are PS2 replacements now (271
      campaign units). `R_EntityDefDynamicModel`, `R_IssueEntityDefCallback` and
      `R_ClearEntityDefDynamicModel` moved into `RenderEntity.cpp`; interaction creation and
      freeing are tagged out; the decal and overlay draw-surface emitters are tagged out until
      their PS2 replacements (13.2); `DeviceContext`'s glyph fast path uses
      `renderSystem->AllocTris`. Runnable `PT_LOAD` fell 95,424 bytes debug and 72,768 release
      (2026-11-07).
- [x] World decals over the compact mirror (`ModelDecal.cpp` reads `idDrawVert`s, which world
      area surfaces no longer have) before the game projects one on a loaded map (5.4):
      `CreateDecal` culls and clips the s16 positions (`R_CompactPosition`, shared with the traces)
      and reads the borrowed indexes directly; `scene::RenderView` builds a visible entity's pending
      decals, the step of the replaced model pass; `ps2_world decal`/`decals` project and report
      them, and `make test-world` / `test-world-retail` require a floor decal to cover its square
      exactly (2,304 and 1,024 units²) once a view sees its area, and none before or after the
      world. The stand-in materials take `forceOverlays`, since id refuses decals on materials
      without stages (2026-11-07). Drawing them is R7's decal pass.
- [x] Gate (production): `make test-world` loads the cooked graybox into Common's render
      world with `ps2_world` and draws it through `RenderScene` in both standards: the GS
      gate's four cameras at its reference pixels, area counts from portal culling (a view
      facing away and the doorway closed draw one area), the closed doorway changing only
      the opening, three traces through the mirror, unload and the startup ledger
      (2026-11-05).
- [x] `world_lm.vcl` with vertex colour only: in-place transform, the strip walk, and the
      triangle list path through the imported clipper (`vu_clip.i`) for batches leaving the
      guard band; the GS gate's `world-graybox` draws four cameras in both standards and the
      runner checks 32 pixels a standard against a reference rasterizer (2026-11-04).
- [x] A plain-strips program variant and the VU1 cost comparison of the two topologies
      (6.1, 7.4): `world_strips.vcl` (swap region) drawn for a level cooked with `--topology
      strips` (`make world-cook-retail WORLD_TOPOLOGY=strips`), the level validator refusing a
      world that mixes topologies, `make test-world-retail` passing on both cooks (view batches
      now taken from the cook report), and `vu_cost.py` counting strip-path cycles over the
      cooked batches: 93.0 cycles per triangle for the hybrid, 122.5 for plain strips, with 19 %
      more packet bytes. The hybrid stays; cycles on the console remain a hardware item
      (2026-11-07).
- [x] Both frame-buffer profiles selectable (`PSMCT32 + Z16S`, `PSMCT16 + Z16`); capture
      pixel model records the profile (4.3); the profile cvar gets its `CVARS.md` row:
      `gs::FrameFormat` in the device config, `renderer::SetFrameFormat` restarting the GS
      between frames (textures move above the new buffers and upload again, the texture range
      capped by what is left), 32-bit capture readback with `bits=` on capture lines, the
      runners' `stored()`/`tolerance()` model per profile, and the live `ps2_frameBufferBits`
      cvar; the GS gate's `world-graybox-32` and `frame-format-switch`, and `make test-world`
      redrawing its six views at 32 bits (2026-11-05).
- [x] Display modes selectable live (4.2): `system::video`'s resolution table (512 and 640
      wide per standard) and interlace mode (FIELD, FRAME with a half-height buffer),
      `renderer::DisplayMode`/`SetDisplayMode` replacing the profile-only setter, captures up
      to 640 wide, `ps2_resolution` and `ps2_interlace` with their `CVARS.md` rows; the GS
      gate's `display-mode-switch` and `make test-world`'s 640 and FRAME doorway views
      (2026-11-05). Defaults stay 512 wide, FIELD.
- [x] The world viewer's and the GS gate's horizontal field of view from the display's 4:3
      aspect instead of the buffer's width over height (`presentation.cpp` `ps2_world view`,
      `renderer_gs_tests.cpp` `WorldGraybox`, `system::video::kDisplayAspect`): every display
      mode now shows the same framing. `WORLD_SCENE_PIXELS` and `WORLD_SCENE_PIXELS_640`
      rasterized again, and `make test-world`'s FRAME doorway is checked against the references
      at half their rows (2026-11-07). Comparing whole captures with the new references found
      a culling defect: the PS2's `InitLogical` never set `tr.identitySpace`'s model matrix (id's
      `Init` does), so every portal's screen rectangle collapsed onto the projected world origin
      and the `clip` view listed room 1 with an empty scissor and skipped it; it now draws both
      areas. The rasterizer is `src/tools/scripts/world_reference.py` (tables in
      `graybox_map/scene_pixels.json`, staleness checked by `make test-host`; `--compare` for
      whole captures).
- [x] 640 wide by default with a third frame-buffer profile (2026-11-06): 32/16 draws in one
      `PSMCT32` buffer and presents a dithered `PSMCT16S` copy made in the vertical blank;
      `ps2_frameBufferBits 16/16|32/16|32/32` (default 32/32) names the in-game preference and the
      front end draws 32/32 as 32/16; a loaded map or `ps2_world` render world switches to the
      preference. Glyph sets re-cooked for 640, world reference pixels at 640, the GS gate's
      32/16 step with a display-buffer capture, `make test-world` switching on load and unload.
- [x] Gate: fixed-camera captures of the room in both profiles (done for the graybox,
      2026-11-05: `docs/images/renderer-world-3-*`); area 2 draws with correct depth and
      portal culling (done 2026-11-07, `make test-world-retail`); decisions on profile, topology and FIELD versus FRAME mode written into
      section 20. The profile is decided: `PSMCT32 + Z16S` by default (2026-11-05); the topology
      is decided: the strip index hybrid (2026-11-07); FIELD is kept for now (FRAME stays live for
      a TV judgement). R1 is complete (2026-11-07).

## R2: lightmapped world and streaming

- [x] Cook: light classification A to F per map; lightmap baker for category A (id's light
      materials and projections evaluated in the tool, occlusion by rays against the area models
      and the `func_static` brush models); chart extraction, skyline packing, 1-texel borders;
      Light8 pages as GSTX v2 in the D3TX (8.2, 8.3, 15.1; 2026-11-08: mars_city1's 410 class A
      lights into 8 pages, alpha-tested surfaces lit per vertex).
- [x] Cook: chroma subdivision (2026-11-25, 8.2, 8.3): a lightmapped triangle longer than 64 units
      splits, longest edge first, while the light on a grid across it turns from the chroma its
      corners interpolate by more than a sine of 0.1 (`chroma_edge`, `chroma_error`); every triangle
      sharing a split edge splits alike, so no T-junction opens (the cook checks). mars_city1: 15,364
      triangles and 9,146 vertices added (103,063 to 118,427 triangles, 7% more transformed
      vertices, the D3WD 5.37 to 5.78 MB); lit texels whose rebuilt light misses its colour by more
      than 10% fall from 4.39% to 1.70% (uniform 64-unit subdivision: 1.42% for 63,608 triangles).
      Mesh models shadow as area geometry since they merged; the `.bcm` stays out of the BVH, since
      id's shadows come from render surfaces and its clip brushes cast none.
- [x] Gate: a pixel reference for the lightmap pass (2026-11-14): every lightmap-only capture of the
      retail gate against the cooked pages sampled at each pixel's lightmap UV; it rejects the
      stale-Q captures and found clipped corners in the eye's plane losing their UVs (fixed).
- [x] Cook: static `func_static` brush models merge into the area models before the bake
      (2026-11-08, `"static_models": true`): mars_city1's 108 whole and 15 partial models, 3,625
      triangles, drawn, lit, shadowed and traced as area geometry.
- [ ] The `func_static` models the cook leaves out: 35 with GUIs (GUI surfaces), 13 bound (R4),
      189 flares, glass and glow decals coloured by their entity (material passes, with the entity's
      parms), and 311 mesh models (`.lwo`/`.ase`, model import). Material passes also need per-surface
      parms for the 93 merged opaque surfaces whose glow stages read them.
- [x] Mesh model import and census (2026-11-24): the cook reads the retail binary render models
      (`generated/rendermodels/*.blwo`, `.base`; `ParseBinaryModel`, the `.bproc` model parser) of
      every map entity naming a `.lwo` or `.ase`, and reports them (`mesh_models`). mars_city1: 118
      files (24,048 triangles, 1.6 MB), none missing; 311 `func_static`s place 46,377 triangles, 42
      doors 2,446, 3 movers 624, 10 lights 116. The merge rules admit 234 `func_static`s with 30,376
      triangles (29,844 inside areas; 1,433 translucent, 288 reading parms). They keep 53 with GUIs
      (11,983 triangles), 17 with skins (2,406), 4 bound and 3 more. Merged, they would raise the world's
      53,957 triangles by 55% and the worst area with its neighbours from 10,898 to 15,991 (area 5);
      the start area 2 from 1,808 to 2,923.
- [x] Merge the static mesh props into the areas, lit per vertex rather than in lightmap charts
      (2026-11-25, `"mesh_models": true`): mars_city1's 211 whole and 23 partial props, 29,702
      triangles; the world from 53,957 to 83,659 triangles in 3,397 batches, the D3WD from 3.23 to
      4.49 MB, the D3TX from 295 to 382 textures. D3WD v4 lists the 357 merged entities (inline ones
      too) with their model, placement and merged surfaces, for the game's spawn to skip their models.
      The retail gate's westward trace now stops at a merged computer rack, as id's `Trace` would.
- [x] Merge the GUI props but for their GUI surfaces, and the skinned ones with the skin's materials
      (2026-11-25): materials read `guiSurf`, the cook scans `skins/*.skin` (`ScanSkins`, id's canonical
      names), and a skin naming no declaration keeps its entity out. mars_city1: 421 merged entities,
      94,805 triangles in 3,643 batches, the D3WD 4.96 MB, the D3TX 423 textures (4.65 MB).
- [x] Mid-pass texture eviction (2026-11-25, 10.5): a view whose textures exceed the arena loads the
      rest as its batches draw, evicting the texture whose next use in the pass's plan is furthest;
      a texture moved within a pass takes a moved state block. PAL's north, doorway and corridor
      views draw every texture again (about 791 KB against 655,360 bytes).
- [x] The pass draws its batches grouped by texture and page (`BatchOrderKey`, the same order every
      frame), material passes and the sky box evict through the plan too, and a texture this pass
      needs no more ranks by its first use in the next frame's (2026-11-25). Every view of both
      standards draws its sky and glows again.
- [x] The world arena shares the whole texture range with the UI's textures (2026-11-25): no 256 KiB
      reserve. A UI texture that finds no room fences, and the arena gives back its end (`YieldVram`,
      evicting the world textures there); UI textures idle for 30 frames release their pages and the
      arena grows back over them (`tex::ReleaseIdle`, `GrowArena`). Arenas at 640 wide, 32/32: NTSC
      1,327,104 (was 1,064,960), PAL 917,504 (was 655,360). The retail gate's uploads per view fell
      by a third to a half; its console step checks the yield and the regrowth.
- [ ] PAL's texture budget: area 2 alone needs 898 KB of textures and pages before the sky, the
      north view 1.13 MB, against PAL's 917,504-byte arena: the retail gate's PAL views still upload
      1.3 to 3.1 MB per view's span of a few frames. Measure on hardware (R2's frame log); the levers left are a tighter policy for prop
      textures, PAL in-game at 32/16, or smaller copies past an upload budget.
- [x] Rigid entities at their rest pose (2026-11-25): the models of the entities the merge leaves that
      the game may move (42 doors, movers, lights and an item with models, func_statics kept for a
      bind, a target or the script) go whole into the area holding their origin, in surfaces of their
      own lit per vertex. mars_city1: 94 entities, 8,258 triangles; the world 103,063 triangles, the
      D3WD 5.37 MB. D3WD v5 entity records name a drawn entity's area and surface range: at M3 the
      renderer draws those surfaces with the entity's transform (its rest pose undone) instead of as
      area geometry. Doors show closed, as they spawn.
- [x] Rigid entities still missing: moveables and items whose model comes from their entityDef
      (cans, chairs, keyboards, weapons and ammo; M3.5). The per-entity matrix for when the game moves
      them is in (2026-12-05), and the cook places them from their `def/*.def` class (2026-12-06,
      M3_TODO M3.5: 119 on mars_city1). Entities spawned in play and md5 models wait for R3.
- [x] Translucent materials with a diffuse stage (decals, lettering: id adds the stage's light over the
      surface below) are hidden from the textured pass like those without one, instead of drawing
      their black background (2026-11-25; 8 on mars_city1). Their passes below draw them.
- [x] Debug free-flight camera (2026-11-08): `ps2_world fly` steers the viewer with the pad,
      `make run-world-retail` stages mars_city1 flying from the player start, and the retail gate
      flies a scripted path to a modelled pose and matches its capture (debug builds).
- [x] Retail `(format, colorFormat)` census (`texture_census.py`, 2026-11-08): five encodings
      plus RGB565 light images; the plan's 10.4 records it and the memory-image format.
- [x] Cook: GSTX v2 memory images (GS local memory emulation, level and CLUT placement, mips,
      wrap, usage) with their reader and a sampler through the cooked registers, and the
      target's validator (`texture_format.cpp`), held to each other by `texture_format_tests`
      (10.4, 2026-11-08).
- [x] Cook: YCoCg and normal-map DXT5 and RGB565 decoders; coverage merged into the CLUT
      alpha; each world material's diffuse texture cooked into `<map>.d3tx` (`asset_reexport
      world` with a `textures` section; mars_city1: 258 textures, 1.98 MB of VRAM; 2026-11-08)
      (10.4, 15.1).
- [x] Runtime: GSTX v2 validation, the in-chain upload (`DisplayList::UploadImage`: `BITBLTBUF`,
      REF of the stream, `TEXFLUSH`) and register relocation; the renderer gate's `gstx-images`
      draws every level of a `PSMT8` and a `PSMT4` fixture with fixed LOD at unaligned blocks
      and the runner matches every pixel with the fixture's formulas (2026-11-08).
- [x] Cook: material pass tables for opaque and alpha-tested materials, cavity bake into the
      diffuse, Q2 policy (10.1, 10.2, 15.3; 2026-11-21). D3TX v3: each material's alpha test
      reference from its register, its diffuse stage colour folded into the vertex colours, and
      its additive stages as passes whose colours and conditions fold the surface's parms and keep
      time as cooked expression nodes the EE evaluates once a frame; merged `func_static` surfaces
      keep their entity's parms as material variants (26 on mars_city1); bump maps baked into the
      diffuse as cavity shading at the format the unbaked texture qualifies for. Q2's halving and
      PSMT4 choice were in the texture cook since 2026-11-08.
- [x] Runtime: material passes (2026-11-21): after the world pass's areas, each batch of a material
      with passes is sent again per pass with the pass's texture, additive tags (ALPHA
      `(Cs - 0) x FIX + Cd` in the base context) and a constant colour every vertex takes; their
      textures take the arena's top end and are evicted first, so a frame's diffuse textures never
      give way to them (PAL's 640 KB arena drops the north view's glows instead).
- [x] Translucent stages (2026-11-25, D3TX v5, 10.1): a translucent material has no base pass; its
      stages draw over the frame as passes, after the opaque materials' glows, depth tested and no
      longer written, in four phases each opened by one ALPHA and ZBUF write (`gs::SetPassBlend`):
      its diffuse lit by the vertex colours (added, as id lights translucent surfaces; the bake lights
      them per vertex), its multiply stages (`filter`, `gl_dst_color, gl_zero`; `Cd x As` with the
      image's luminance cooked into the alpha, or one minus it for `gl_zero,
      gl_one_minus_src_color`), its add stages, and its alpha blends. mars_city1 draws 31 of its 49
      hidden materials this way: 16 multiply, 7 lit, 7 add, 1 alpha blend.
- [ ] Material stages still to come: texture matrices on area surfaces (the in-world GUIs apply theirs
      since 2026-12-08, R7 G3; constant ones foldable into the UVs; mars_city1 has two diffuse stages
      with `scale`, `chiglass1blue` among them), cube-map and texgen stages (the
      gloss and environment pass, 10.3: glass reflections), stage `clamp`, deform materials (sprites
      and flares, R7), heat-haze programs and mirrors (R7).
- [x] Runtime: textured world pass (2026-11-08): `world_lm.vcl`/`world_strips.vcl` send STQ, each
      batch carries its material's texture state, and `world_textures.cpp` keeps the map's D3TX
      resident in a block-granular VRAM arena with LRU eviction and in-chain uploads; the
      retail gate captures every view textured too (6.3, 10.5).
- [x] Runtime: lightmap pass (`Cd x As`, GEQUAL, ZMSK 1) through the second context
      (2026-11-08): `world_lm.vcl` walks a lit batch a second time after kicking the page's `TEX0`,
      the pages share the texture arena, `ps2_world lightmaps on|off`; the retail gate captures each
      view lit by its lightmaps alone and textured (6.1, 6.3, 8.2).
- [x] Sky (2026-11-23, D3TX v4): the cook turns the first sky material's cube map (`texgen skybox`
      or `wobblesky`) into six one-level faces with the stage's colour; the textured pass draws
      them as a box around the eye under everything it draws (DIRECT, STQ, clipped on the EE to
      the guard band), and every sky surface into depth alone before the other batches, so the box
      shows through them and hides what lies behind. The faces give way to the diffuse textures
      (PAL's north view leaves the sky out). mars_city1 has no portal sky: its windows use
      `textures/skies/commoutside`, a camera cube map (10.1, 13.3).
- [x] Runtime: residency planned per pass (2026-11-23): the scene names the areas a pass draws first,
      the pass makes their textures and pages resident before drawing and never evicts them, and a
      view whose new textures do not fit around the resident ones empties the arena and takes them
      in draw order (a repack); the PAL north view fits only with that packing (10.5).
- [x] Runtime: streaming the EE copies per area ring from the package (10.5, 2026-11-24). Measured
      first: per-segment dictionaries lose to single textures on mars_city1, whose wall set repeats
      across the whole portal tree (at least 2.2 MB for the worst area and its neighbours against
      1.65 MB plus the sky). The D3TX keeps only its tables resident (12,504 bytes); each texture's
      file streams into its own copy on the background loader thread (`system/aio.h`, one priority
      below the main thread, which the present's vsync wait now lets run: a vblank semaphore). The
      areas a pass draws are read first, then the view area's portal neighbours; a miss draws as a
      VRAM fallback, and only a jump (first pass, teleport, a switch turned on) waits. The cook lays
      the files out in a portal walk and the runtime requests each area's in file order (43% of
      reads skip their seek, 9% before). Copies beyond 2 MiB leave least recently wanted first,
      once no chain uploads from them. The retail gate's copies peaked at 1,213,888 bytes against
      the 3,047,744-byte package, with the same captures byte for byte.
- [x] Declaration text on demand (2026-11-24, 16.1): a file's declarations keep only where their
      text is and its checksum, and read it again from the container when they parse
      (`fileSystem->ReadFileRange`, the range alone: opening a container entry reads it whole).
      Retail `startup-game` backing 9,810,624 to 5,389,092 bytes (debug), 3.6 s less boot in
      PCSX2; the debug retail gate reads all 11,947 declarations back (1.1 s in order, 3.4 s
      scattered).
- [ ] Gate: mars_city1 camera path; area, portal and node counts and sampled
      `PointInArea`/`AreasAreConnected` match the proc loader; a door portal toggle still
      gates sound; three map load/unload cycles and one load-game
      return the ledger to baseline; per-device read rates recorded (the loader's `aio::GetStats`
      counts bytes, chunks and the cycles inside the reads), and the streaming's misses on a
      console's USB and HDD; first hardware frame log.
  - [x] Probes (2026-11-25, `make test-world-retail`, both standards): the load's area, portal and
        node counts equal the `.bproc`'s; 438 sampled `PointInArea` answers and the
        `AreasAreConnected` groups of every attribute (doorway open, closed as a door, reopened)
        equal `world_probes.py`'s walk over the `.bproc`'s nodes and portals; the sound world's
        own portal walk (`ResolveOrigin`) from the start to the corridor goes 438.93 units with the
        doorway open and 588.93 closed, `s_doorDistanceAdd` more. The game's door entity closing the
        portal waits for M3; the render and sound worlds it acts through are checked.
  - [x] Load/unload cycles: a warm cycle and three more, each streaming the start view's textures,
        return the ledger exactly (debug: 2,328,305 / 2,354,172 bytes, 3,398 allocations).
        Load-game waits for M3.
  - [x] Frame log (`ps2_framelog`, every build) and camera path (`ps2_world path`, the generated
        `config/world_mars_city1_tour.path`: 7,244 frames through 50 of the 56 areas); the gate
        plays 240 frames into it. `make BUILD=release stage-perf-world-retail` stages the console
        run. Read rates: `ps2_world loader` and the log's `FLOG#loader` (`host:` in PCSX2 only).
  - [x] Console run (2026-11-26, PORT_STATUS "First console frame log"): the whole tour from the HDD
        in 199.2 s and from USB in 193.4 s, 62% of frames at one field and 12% at three or more;
        the loader reads 706 KiB/s from the HDD and 248 KiB/s from USB (8.4 KB a read), and misses
        41,070 and 146,613 draws. Map load 4.6 s HDD, 27.4 s USB.
  - [ ] What the console run found, by the time each costs the tour:
    - [x] A mid-pass eviction costs about 285 µs of EE (`FurthestUse` rescans every texture and
          the rest of the plan per victim): about 30 s of the HDD tour's 57.7 s of view time.
          Done 2026-11-26: the pass's first victim links each use to its texture's next one, and
          `AdvanceBatch` keeps every texture's next use; the gate tour's uploads and evictions
          are identical frame for frame in both standards, PAL's views 28% faster in PCSX2.
          Console figures wait for the next run.
    - [x] Frames are serial: build the next frame while the GS draws this one
          (`gs::PresentMode::Pipelined` and the second chain ring are there; nothing uses them).
          Projected with the eviction fix: 199 to 143 s, 34 frames of three fields or more.
          Done 2026-11-26: Common frames end with `EndFrame(Pipelined)`, and the next kick waits
          for the chain and presents it (`ps2_pipelineFrames`, 0 for serial frames). The gate
          tour's counters are unchanged, its GPU wait 0 in PCSX2; console figures wait for the
          next run.
    - [x] The keyboard's 250 ms idle poll is a fileXio read on the main thread and waits behind
          the loader's read (USB up to 46 ms, HDD up to 265 ms). Done 2026-11-26: the keyboard is
          off unless `ps2_keyboard` is set (its driver then starts once), and an idle one is read
          once a second, never while the loader reads.
    - [x] Streaming reads one small range at a time: order the D3TX by area and merge adjacent
          requests, so a read brings in a whole area's textures (USB misses 3.6 times the HDD's).
          Done 2026-11-26: the D3TX was already in portal-walk order; a pass's missing textures now
          go in file order as gathered requests (runs of up to 128 KiB and 32 textures, through gaps
          of 16 KiB), read through the loader's chunk buffer into each texture's own copy, each
          landing once its chunks have. The retail gate: 168 read calls and 93 seeks against 236
          and 154. Console figures wait for the next run.
    - [x] Split VU1 from GS time in the chain (the log times it whole): a console A/B with an
          empty scissor, `textures off` and `lightmaps off` on the same tour. Tooling done
          2026-11-26: the GPU sampler (`vu_us`, `gs_us`, `direct_us`, `vif_us`, `tail_us`, adding up
          to `gpu_us`), `ps2_world fill off`, and a perf package that plays the tour pipelined,
          serial and serial without fill in one boot. Second console run (2026-11-26, PORT_STATUS
          "Second console frame log"): the tour takes 149 s pipelined; serial chains are 75.5% VU1
          and 22.5% GS, and the GS's pixel work is 1.5 ms a frame.
  - [ ] What the second console run found:
    - [x] VU1 runs 179 cycles a vertex drawn, against the 52 to 59 that `vu_cost.py` models on the
          strip path, and from 69 to 440 depending on the view. Count the batches that take the list
          path and the triangles the clipper cuts, then make that path cheaper. Counted 2026-11-27
          (PORT_STATUS "The list path counted and priced"):
          - 34% of the tour's batches take the list path;
          - 4,699 clipper calls a frame, 92% of which send nothing;
          - the fit prices a vertex at 54.8 cycles, a list entry at 35.8 more, a clip at 1,232 and a
            rejected one at 194.

          The clipper is 4.45 ms of VU1's 8.04 ms a frame, 2.84 ms of it on triangles wholly outside
          one plane. Next: keep each vertex's clip flags and reject those triangles before the call.
          Done 2026-11-27 (PORT_STATUS "The clipper's trivial reject", oxide-vcl `clipbits()`): the
          PCSX2 tour's clipper calls fall from 4,699 to 432 a frame (4,267 rejected), with the same
          calls that send a fan and byte-identical world captures; about 2.8 ms of VU1 a frame
          expected. The console measured 3.21 ms (PORT_STATUS "Third console frame log"): VU1 4.83
          ms a frame against 8.04, 107.8 cycles a vertex drawn, the pipelined tour 137.5 s (149.4).
    - [ ] VU1's 4.83 ms a frame by the third run's fit: the vertices about 2.3 ms, the clipper's
          calls that send a fan about 1.4 ms (1,008 cycles each), the list walk about 1.1 ms.
    - [ ] Every frame over two fields is limited by the EE's view build: about 10 µs a batch,
          36 µs an upload and 105 µs a mid-pass eviction. Split `view_us` into its stages; area 8's
          north views reach 1,486 batches and 250 uploads a frame.
    - [ ] USB's first map load takes 27 s (4.6 s from the HDD).

## R3: layers, switches, fog and blend lights

- [ ] Cook: layers for categories B, C, D per switch group and waveform (8.2, 8.3).
      mars_city1's start room shows why (2026-12-06): the hangar cinematic switches on eight `start_off`
      lights (`trigger_relay_41`) before the player gets control, so until they are a layer the start
      view is lit only by the one orange light that starts on.
- [ ] Runtime: layer passes through destination alpha with the light shader registers
      evaluated per frame; `r_lightScale` as a per-frame global or dropped (8.1, 8.2).
- Layers as built, in steps (planned 2026-12-06, the user's order: layers, then in-world GUIs; saves
  after the rendering):
    - [x] L1, cook: lights of classes B, C and D grouped by what switches them (the same targeters,
          script mentions and shader); each group's light baked on the base charts it reaches, with
          the same texel grid, its touched charts packed into layer pages (more Light8 pages in the
          D3TX) and the layer's chroma per vertex times the chart exposure. Each base batch a layer
          touches gets a layer batch: a copy of its packet (same quantised positions and index
          stream, so depth matches the base exactly) with the layer's UVs and colours; an untouched
          chart's vertices sample one zero texel. Vertex-lit surfaces get the layer's light in
          their colours and no page. D3WD v8: a layers section (each group's light names and baked
          colours), layer batches flagged in the area's batch range. Report each layer's batches,
          texels and bytes. (2026-12-06: mars_city1's 42 lights of classes B to D make 27 layers, a
          switched group keyed by its targeters and start state alone (its shader does not move its
          light), so `trigger_relay_41`'s start-room lights are one layer of seven; 23 layers light
          something. 1,146 layer charts (71,003 texels) on 2 more pages; 651 layer batches, 359,328
          bytes of packets; drawn entities' surfaces get no layer (they move). The D3WD is 6,539,040
          bytes (6,136,384), the D3TX 5,876,992 (5,743,296), section 0's resident part 1,137,408
          (1,094,080). The runtime validates the layers and leaves their batches out of every pass
          until L2 draws them.)
    - [x] L2, runtime: `idLight` binds its light def to its layer by name (tagged, as
          `RegisterEntity` binds drawn records); each frame the light's colour is evaluated from its
          shader's registers and `shaderParms` as id's backend does, and a group's scale is that over
          the baked colour. A layer phase after the base world: per layer batch, the alpha draw (the
          lightmap pass with RGB write-masked, its page's CLUT the layer's ramp times the scale, one
          CLUT a drawing context) then the diffuse draw (base pass only, `(Cs - 0) x Ad + Cd`);
          vertex-lit layer batches draw once with `(Cs - 0) x FIX + Cd`, FIX the scale. 32-bit draw
          buffers only; 16-bit profiles leave layers out. (2026-12-06: as planned, the CLUT a ramp of 33
          precomputed uploads (39,379 bytes with the tables) put over the layer page's own CLUT,
          which only layers read; animated and sound lights bake at their peak (their tables over 8 s,
          sound at full), and the baked colours leave out `r_lightScale` as the runtime does.
          RENDERING_ARCHITECTURE 8.2.)
    - [x] L3, gate: the start room after the hangar cinematic lit by `trigger_relay_41`'s lights, a
          switch toggled off and on, captures held to `world_reference.py` with the layers each
          capture logs; classes B (tables in time) and D (sound: on at their baked level until sound
          plays) checked by name. (2026-12-06: `test-map-retail` captures the start view lit by its
          lightmaps before and after switching `trigger_relay_41` (the debug `trigger`: the hangar
          cinematic that fires it lies in section 2, M3_TODO), held to `world_reference.py`'s layer
          model at the logged levels: 99.97 / 99.70 % NTSC; the cinematic's capture, with two layers
          that start on, 100 %. Switching off is the same level path (`light_5644` goes dark at the
          switch); B and D draw at their evaluated levels, not yet checked against a timed reference.)
- [ ] Fog and blend lights through the projective STQ path (8.6).
- [ ] Gate: scripted switches and a 60-frame fade in mars_city1 match the PC within the
      recorded tolerance; the fade is monotonic in the captures.

## R4: models, skinning, animation

Broken into steps E0 to E7 in [ENTITY_RENDERING.md](ENTITY_RENDERING.md) (2026-12-10): a synthetic
scene drawn with id's CPU skinning as the reference first, then cooked meshes, VU1 skinning,
animation, the view weapon and the game's entities.

- [ ] Cook: `.d3md` (static and brush entity models with baked vertex colour, CPU mirror),
      `.d3sk` (weight classes, joint-set sort, 24-joint palettes, 40-vertex strips),
      `.d3an` (s16 sparse); re-run the batcher at the 40 cap and record duplication (11.1,
      15.1).
- [x] Shared resident VU library first (7.3): the clipper is a VUSL library resident at micro
      address 1536 (474 instructions), uploaded once by `vu::Bind` and called with `jalr` from both
      world programs (2026-11-21). Fan emit and the window kicks are still inlined per program;
      move them into the library if the model programs repeat them.
- [ ] Runtime: `model_rigid.vcl`, `model_skin2.vcl`, `model_skin4.vcl`; PS2 SIMD processor
      joint conversion in VU0 macro mode; `jointsInverted` on the EE; palettes written into
      the display list; `idDrawVert` mirrors for traces, decals and overlays (11.2 to 11.4).
- [ ] Existing `make test-game` and `test-map` fixtures draw their entities.
- [ ] Gate: imp idle and walk cycles within one unit of the PC pose on sampled joints;
      `ModelTrace` unchanged against the fixtures; exact ledgers across reloads; display-list
      ring peak measured and the rings resized (12.1).

## R5: dynamic lights

- [ ] Runtime: four-light per-vertex path in `world_lit.vcl` and the model programs; light
      binding per batch by intensity x falloff; the projected two-pass path; flashlight and
      muzzle flash; entity light sets over the probe grid's ambient (R4 E6); per-vertex Blinn
      specular through `HIGHLIGHT2`; alpha ownership per pass sequence (8.4, 8.5, 10.3).
- [ ] Cook: smooth light images folded into falloff polynomials; patterned images and
      `flashlight5` as `PSMT8` cookies (8.4). `flashlight5` done (2026-12-13): a world job's
      `projected_lights`, D3TX v8's projector textures.
- [x] Projector mode in `world_lm` (light rows in the frame constants, the clipper's Q lane) and
      the world pass's projector phase in the layers' blend, driven by debug `ps2_world projector`
      (2026-12-13, 8.4 "As built").
- [x] The flashlight: the player's light def drives the projector (its `lightProject` rows, its
      colour), batches culled to its lit volume (2026-12-13, 8.4 "As built").
- [x] The projector over models and the view weapon (`model_skin`'s projector mode, 2026-12-13).
- [x] Flashlight captures held to a reference (the projected image and falloff in `world_reference.py`;
      the retail world gate's `world-east-flash` and `world-corridor-flash`, debug, 2026-12-13).
- [ ] The projector over runtime decals; models culled to the light's volume.
- [ ] Spike: CLUT-relight normal mapping on one brick quad (10.2); adopt or drop in 20.1.
- [ ] Gate: flashlight capture on the three-plane test room; a moving light over a
      lightmapped floor; VU1 cost per vertex per light measured.

## R6: shadows L0 and L1

- [ ] `shadow_planar.vcl` and the A-bit mask pass for planar and blob shadows (9.3, 9.4).
- [ ] Flashlight projected shadow texture (128x128 target, STQ projection) behind the
      Flashlight Shadows option; `CVARS.md` row (9.3).
- [ ] Gate: overlapping shadow triangles darken once; projected silhouette within one texel
      of the analytic box.

## R7: the rest of the draws

- [ ] `particles.vcl` from 16-byte records (particle and particle2 deforms); sprite, tube,
      flare, expand, move, eyeball and turbulent deforms (13.1).
- [ ] Decals drawn as WC batches (generated over the world mirror since 2026-11-07); overlays
      over the `idDrawVert` mirror with the skinned layout (13.2).
- [ ] In-world GUIs through the 2D collector with the surface matrix; one bounded subview;
      `_currentRender` heat haze; portal sky as the cooked skybox; `videomap` still frames
      (13.3, 10.1). The UI cook decodes a video's frame with ffmpeg for the menu's Mars since
      2026-12-07 (RETAIL_UI_PIPELINE "Video frames"); the world cook can reuse that decode.
      mars_city1 opens on one (2026-12-06): its arrival camera holds 38 s on the security console's
      `transport_intro.gui`, which the cook leaves off the console's drawn record (`entitygui`).
      The user's direction (2026-12-06): investigate drawing GUIs through the surface matrix with a
      VU1 program transforming and clipping their vertices (the clipper library), against
      rendering each GUI into a texture. Section 0: 41 GUI entities, 37 GUI files, 187 materials (121
      images, 2.16 MB of BIMAGE; 69 declared, 5 of them videos), fonts `micro`, `bank` and `an`.
      The investigation (2026-12-06): the VU1 path needs no program of its own. id places a GUI with
      one matrix (`R_SurfaceToTextureAxis`: the GUI's 640x480 to the surface, from its first triangle
      and UV bounds) and draws it through the ordinary 2D calls. A GUI's triangles, packed on the EE
      into world batch packets (s16 GUI-space positions, normalized ST, RGBA) written into the chain
      (`DisplayList::Cnt`, as `DrawBatch` REFs a cooked one), draw through `world_lm` itself under
      `SetViewProjection(GUI matrix x view-projection)`, the rigid entities' path: the same transform,
      clipper, perspective-correct STQ and depth test as the world, the material state's TEX0 and
      blended tags (`BlendedTags`). Rendering into a texture would cost a VRAM target per GUI and blur
      a screen that fills the view (the arrival shot); projecting on the EE would duplicate the
      clipper. Steps:
    - [x] G1, cook: each GUI surface of a drawn or kept entity (its `entitygui` surface index, the
          GUI-space to model matrix `R_SurfaceToTextureAxis` gives) as a D3WD record beside its
          entity's; the map's GUI materials, their images and the GUIs' fonts' atlases as D3TX
          textures and materials (image, colour, blend, the stage's texture matrix), sized and
          paletted like the world's; videos as their material's first frame or black. (2026-12-06:
          the merge and the placement record each `guiSurf entity`/`entity2`/`entity3` surface they
          skip with id's placement (`GuiPlacement`, R_SurfaceToTextureAxis over 640 and 480) in the
          D3WD v9 Guis section, by entity name: 173 on mars_city1, 70 in section 0; the arrival
          console's lands where the arrival camera looks. The world cook scans the GUI files those
          entities name and their includes (`gui_refs.h`: 64 files) and names the 301 strings that
          are materials or images as world materials no surface draws (`WorldPolicy::extraMaterials`),
          undeclared images with id's implicit text (`blend blend`, `colored`, clamped); the D3TX cooks
          them as translucent materials with passes, a material up to 32 passes (`gui/commSpin`'s
          flipbook has 18). The D3TX: 764 textures, 6,278,144 bytes of VRAM over the map (4,997,376),
          7,262,016 bytes (5,876,992); the D3WD 6,622,912, section 0's resident part 1,158,528. Fonts
          wait for G3; videos cook nothing (their stage draws nothing yet). Material stages' texture
          matrices (scroll, rotate, scale) are G3's too. Material state blocks are now only for
          materials with a base pass (a slot table): 153 KB less; the GUI passes' blocks, 131 KB, wait
          for G2 to allocate them as screens draw. `maploaded` is 201 KB above the cook before.)
    - [x] G2, runtime: the view's GUI surfaces (bound entities in drawn areas, within a distance and
          facing the eye, a few a frame) redraw (`idUserInterface::Redraw`) into a world-GUI collector
          the 2D calls reach while it is open, which packs runs of one material and blend into world
          batches; their textures are planned with the pass, and a GUI phase after the layers draws
          them depth-tested GEQUAL without writes, the blend set per run. (2026-12-06: the game's
          `RegisterEntity` binds each entity's GUI records by entity number (`BindEntityGuis`); a view
          redraws up to 8 GUIs facing the eye within 1,024 units and inside the guard band
          (`world::CollectGuis`, before the pass). `ui::BeginWorldGui` turns the render system's
          `DrawStretchPic`, `DrawStretchTri` and `AllocTris` into GUI-space triangles with their
          material and id's colours (solid fills and pre-rendered glyphs draw nothing there; text is
          G3's); `world_gui.cpp` packs a run of one material's pass into packets of the cooked format
          (64 vertices, 96 entries a batch) in a 32 KB buffer per drawing context, colours times the
          pass's colour at the view's time. The GUI phase follows the glows: each run takes its pass's
          blend (`SetPassBlend`, depth tested, unwritten) and the GUI's matrix lifted off its surface by
          a depth-sized step (`UseMatrix`), its textures in the pass's plan and streamed with the drawn
          areas'. A pass of a material no area batch draws takes its state block from a pool of 64
          (LRU, never one this frame used): the 131 KB of blocks G1 kept went, and `maploaded` holds 11 KB
          more than G1's. The arrival view draws `transport_intro.gui` in 21 batches, 12 KB of packets;
          `ps2_world guis on|off`.)
    - [x] G3, fonts and material stages: GUI text through the cooked font atlases (id's glyph quads),
          scrolling and rotating stages, additive and filtered blends. Text done (2026-12-07): the
          world cook follows each `fonts/...` string of the GUI files, and the default font, through
          `english.lang`'s `#font_` aliases as `idFont::RemapFont` does (`GuiFontMaterial`) and cooks
          `newfonts/<family>/48` over the font's atlas (usage 4): four fonts, 256x256 PSMT4 with mips,
          44 KB of VRAM each. The game's glyph quads reach the collector already; it merges a string's
          consecutive draws of one material into one of up to 64 vertices (the 128 draws ran out on a
          line of text), which the packer shares. A view weighs up to 32 GUIs in reach and draws the
          nearest 8, and leaves out a font draw whose glyphs would be under 3 pixels tall
          (`kMinTextPixels`). The packets are 64 KB a drawing context: the arrival cinematic's pan
          across the control room's screens peaks at 66,688 bytes with that cut (17 passes drop the
          farthest GUI's last batches), past 128 KB without it. A visible load opens the English
          dictionary (`ui::OpenEnglish`) before the map's GUIs parse, since id localizes their text
          then: the console's `map` showed keys, the menu's New Game already had it open. `maploaded`
          holds 120 KB more (64 KB of it the packets).
          Texture matrices done (2026-12-08): section 0's 35 GUI files reach 162 cooked materials, 42
          with a texture matrix, none of which drew (the cook refused the stage, leaving the translucent
          material none); 32 of the files use one (scan lines, spinners, scrollers, arrows). The
          material parser composes a stage's `translate`/`scroll`, `scale`, `centerScale`, `shear` and
          `rotate` (id's `sinTable`/`cosTable`) as `idMaterial::MultiplyTextureMatrix` does, and the
          planner folds the six entries into the pass's nodes (shared subexpressions once, x*1, x*0,
          x+0 and x-0 simplified; an identity cooks as none). D3TX v6's 40-byte passes carry the flag
          and the six nodes. The GUI packer evaluates them per frame, drops whole periods from the
          offset and transforms each vertex's UVs; a batch takes coarser UV units when its UVs pass
          16. Area batches never plan or draw a matrix pass (`AreaPass`), so areas draw as before.
          mars_city1: 61 matrix passes (up to 21 nodes), GUI materials drawing nothing 56 to 5, D3TX
          180 KB and 146 KB of VRAM more over the map (streamed), `maploaded` 29 KB more. The blends
          were already passes (add, alpha, filter as multiply); left out: the five GUIs that play a
          video (`gui/marscity/dropship` and the like, a still frame as the menu's Mars would stand in)
          and two that mask through destination alpha (`gui/static`, `gui/mainmenu/star3`), which the
          GS cannot do as id does.
    - [x] G4, gate: the arrival console's `transport_intro.gui` and a corridor screen drawn (the
          GUI's projected rectangle changes against the GUI-less capture, nothing outside it), and the
          ledgers of a walk past every screen in section 0. Begun (2026-12-08): `make test-map-retail`
          checks the arrival view's GUI against its GUI-less capture in every build (the GUIs'
          `GUIVIEW` corners projected through the pose); `make test-map-retail-guis` walks past all 57
          bound GUIs of section 0 on the 128 MB debug heap (the 32 MB one runs out: 0-100 KB of gap
          along the walk, page-outs tipping it over), ledgers 27.28-27.87 MB requested. 44 drew at
          their stop at first; the walk also found a `target_checkpoint` in section 0 whose autosave
          was a fatal error (`g_checkpoints` is off on the PS2 until M3.6). Done (2026-12-10): the 13
          others carried inline brush models only a GUI surface (`mal_func_static_2579`-`2582` and the
          like) that the merge keeps whole, so the game gave them id's default model, whose bounds are
          cleared on the PS2: `R_CreateEntityRefs` linked them into no area and no view reached them.
          The cooked world now registers a bounds-only model under each GUI record's entity name that
          has none (`GuiBoundsModel`: the box of its GUIs' quads, a unit thick; nothing draws it). The
          same entities reached the drawn entities' pass too and their GUI was recorded twice (each
          drew twice and overran the packets): `RecordGuiSurface` records it once (mars_city1 144 GUI
          records, 173 before; section 0 58, 70). All 57 GUIs draw at their stop, NTSC and PAL,
          27.23-27.91 MB requested along the walk, the packets' peak 65,456 bytes.
- [ ] Gate: mars_city1 start sequence captures (monitors, particles, hallway heat haze)
      against PC references.

## R8: UI on PATH1

- [ ] `ui_2d.vcl` and run building in the collector; depth-mask rework (Z clear per mask
      rectangle or the A bit with `DATE`) (14).
- [ ] Gate: every `make test-ui` capture matches the DIRECT path within the pixel model.

## R9: optimisation and hardware

- [ ] Batch merging per material and area; program-swap minimisation; PATH3 upload
      interleave if uploads measure as a stall; LOD and mip tuning; PAL profile decision.
- [ ] Confirm the 640-wide default (`ps2_resolution 1`, 4.2, default since 2026-11-06): measure
      the in-game texture working set per area against the 1,327,104 bytes NTSC (32 bits) and
      2,097,152 PAL (16 bits) the buffers leave, and the fill and VU1 cost on the hardware frame
      log; fall back to 512 (`ps2_resolution 0`, glyph sets re-cooked for it) only where 640 does
      not fit, and record the outcome in section 20. Two 32-bit 640-wide buffers thrash the retail
      menus, which is why the front end draws in 32/16 and a map switches to the preference.
- [ ] Follow-up: 480p progressive output (`GRAPH_MODE_HDTV_480P`, 4.2) as another entry in the
      resolution table, for component cables: 640x480 with no interlace flicker, presented
      every second vsync. 3,072,000 bytes of fixed VRAM at 32 bits (about 1.1 MB left for
      textures), about 1.84 MB at 16 bits; judge it against the same texture working set as
      the 640 experiment.
- [ ] Idea (recorded 2026-12-06): lend the depth buffer's VRAM to 2D textures while no 3D draws.
      The front end's 32/16 profile and every UI draw after the world pass leave the `PSMZ16S`
      buffer idle (573,440 bytes at 640x448 NTSC, 655,360 at 640x512 PAL): the menus could hold
      that much more texture, or the in-game HUD the bytes between the world pass and the present.
      Before relying on it: the SWF depth masks write and test that buffer (gs-renderer.md, "Masks"),
      so masks need R8's rework (the A bit with `DATE`, or a mask drawn into the borrowed range only
      after its textures are done); the arena must give the range back (fence, `YieldVram`) before
      the next frame's world pass clears depth; and a texture there must never be bound across that
      clear. Measure what the menus' evictions (11 in PAL's UI session) and the HUD's working set
      would gain first.
- [ ] Idea (recorded 2026-12-07, the user's): a texture LOD system for VRAM. A texture whose
      batches all draw far from the eye samples only its coarser levels, yet the arena holds its
      whole chain (a level 0 is three quarters of it). Per pass, give each planned texture a base
      level from the nearest distance its batches draw at (the area's or batch's bounds against
      the eye, and the K the pass already computes) and keep only levels from that base resident:
      TEX0 points at the base level's blocks and size, MIPTBP1/2 at the next ones, TEX1's MXL
      drops by the base and K by the base times 16, so the GS's LOD clamps at what is resident and
      draws exactly what it would have chosen past that distance. Upload a finer level when the
      eye nears (one level a texture a frame, coarse first);
      give levels back when it leaves, under the arena's LRU. Questions before relying on it:
      GSTX v2 stores the levels as one GS memory image, so a partial upload needs per-level
      rectangles in the file (and the streamed EE copy could skip the fine levels too, a RAM
      saving); a batch spanning near and far takes the nearest; magnified textures (`TEX1.MMAG`)
      at the base level may look softer than the PC up close. Measure first what the views'
      evictions and mid-pass uploads (PAL's in particular) would gain with mars_city1's census.
- [ ] Devirtualise the hot renderer interfaces: the PS2 links exactly one renderer backend, so
      id's `virtual` on per-frame `idRenderSystem`/`idRenderWorld` methods (2D draws such as
      `DrawStretchPic`/`SetColor`/`AllocTris`, entity and light updates, `RenderScene`) only
      buys an indirect call and blocks inlining. Spell those `ID_RENDERER_VIRTUAL` in id's
      headers (`virtual` off the PS2, empty under `ID_PS2`), keeping the classes and callers
      unchanged. Callers see only the interface header, so the interface's own declarations
      must be the ones the backend defines: the pure `= 0` needs a companion macro (empty under
      `ID_PS2`), and the PS2 backend then defines `idRenderSystem::DrawStretchPic` and friends
      (or the override in `tr_local.h` drops out). Measure call counts and the static
      instruction delta first ([performance.md](../../.claude/rules/performance.md)); PCSX2
      charges per instruction, so the win shows only as a net instruction cut.
- [ ] L2 counting stencil for at most two lights if the hardware frame log leaves room
      (9.2, 9.3); shadow-rung cvar in `CVARS.md`.
- [ ] Gate: hardware frame log on the camera path, p95 at most 33.3 ms NTSC and 40.0 ms
      PAL, no frame above 50 / 60 ms; memory ledgers inside section 16 at every area
      transition.
