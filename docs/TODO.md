# Pending work

Every open item of the port in one list, by area (reviewed 2026-12-13). The plans in
[plans/](plans/) hold the designs and their reasoning; [PORT_STATUS.md](PORT_STATUS.md) records
what is done and how it was accepted. Remove an item when it is done, and record it there.

Section numbers like (8.4) point into [RENDERING_ARCHITECTURE.md](plans/RENDERING_ARCHITECTURE.md).

## Rendering

### World surfaces and materials

- [ ] Material stages the world does not draw yet: texture matrices on area surfaces (the in-world
      GUIs apply theirs; constant ones could fold into the UVs; mars_city1 has two diffuse stages with
      `scale`, `chiglass1blue` among them), cube-map and texgen stages other than reflections (a reflection
      adds its cube's average since VX3; a view-dependent one is the gloss and environment pass, 10.3), stage
      `clamp`, heat-haze programs (the glass's refraction) and mirrors.
- [ ] Shader-parm colours, the rest (the flares, sprite flares and lock lights draw since 2026-12-14, the
      map's D3EQ; glass draws its masked reflection since VX3, without the heat haze); the parm-coloured surfaces of entities the merge refuses
      (bound, hidden, targeted, scripted), which keep their inline models whole; and the 93 merged opaque
      surfaces whose glow stages read their surface's parms, folded at the spawn's parms. A dead body's burn-away (`parm7`) fades it
      instead (2026-12-14, `DeathFade`); its dissolve pattern and burning edge would take a pass that
      cuts the body by the dissolve image's alpha (the frame's alpha as a mask, the GS's destination
      alpha test), if the fade looks wrong.
- [ ] PAL's texture budget: area 2 alone needs 898 KB of textures and pages before the sky, the north
      view 1.13 MB, against PAL's 917,504-byte arena; the retail gate's PAL views upload 1.3 to 3.1 MB
      over a few frames. Measure on hardware; the levers are a tighter policy for prop textures, PAL
      in-game at 32/16, or smaller copies past an upload budget.

### Lights (R5, R3's rest)

- [ ] Grate patterns on large charts: a chart a pattern covers only in part keeps its 16-unit texels (the
      pattern luxel's share rule), so a big floor or ceiling under a perforated panel shows an even dimming
      (area 49's ceiling, area 35's floor). Splitting such a chart around the pattern, or refining the texels
      under it alone, would bring the bars there too.

- [ ] Lightmap VRAM for patterns: the patterns' finer charts take mars_city1's lightmaps from 10 pages (665,600
      bytes) to 18 (1,198,080). If the texture arena needs the room (PAL's already loads textures mid-pass), raise
      `kPatternDetailShare` (lightmap.cpp, 0.1; 0.2 halves the masks' texels and keeps 63 % of their detail) or
      coarsen `"pattern_luxel"`.

- [ ] Dynamic lights' rest (8.4; DL1 and DL2 draw weapon flashes, bound map lights, projectile, explosion and fx
      lights through the projector, three a view under `kProjectorBatchBudget`): DL3, the dynamic lights added
      into each entity's ambient colour; the light materials refused now (their own falloff image, as
      `lights/defaultpointlight` and `spectrumlight`; two image stages, as `squarelight_breakable_off`); a point
      light's falloff from its image rather than a tent; model batches culled to a light one by one (a
      character's box is all or nothing: a fireball's 96-unit light among characters drew 78 to 118 of their
      batches); the budget (384 batches a view) timed on a console.
      If VU1 room is ever needed, upload the programs on demand (the system was built for it).
- [ ] The flashlight's rest ([flashlight.md](reference/flashlight.md)): decals (runtime and cooked
      translucent ones) lit by the projector; destination-alpha ownership written down per pass
      sequence (10.3).
- [ ] Fog and blend lights through the projective path (8.6).
- [ ] Bump mapping for the nearest characters, and its profile: steps BM3-BM5 of
      [BUMP_MAPPING.md](plans/BUMP_MAPPING.md) (the view pistol and machine gun draw relit since BM2, `ps2_bump`,
      off in release until a console frame log; characters' deep bends undecided).
- [ ] The view hands look dotted with bump on (BUMP_MAPPING.md 6.4, "The hands look dotted up close"): find the
      cause with `ps2_bump 0`/`1` in the reload animation, then fix it or take `arm2` out of the bump job.
- [ ] The machine gun's ammo display changes colour with `ps2_bump 1` (its cyan ring reddish, the panel's blue
      57 to 47 in a capture): the relit panel under the GUI or the bump pass's blend; check.
- [ ] The core test image (`make build-core`) does not link: `world.cpp` calls `ModelPlanarShadows` and
      `ModelLightShadows` (`world_models.cpp`, not in the core images), and `ui/draw.cpp` calls
      `idMaterial::EvaluateRegisters`.
- [ ] Gate: a moving light over a lightmapped floor; VU1 cost per vertex per light measured; scripted
      switches and a 60-frame fade in mars_city1 match the PC within the recorded tolerance (the fade
      monotonic in the captures).

### Models and entities (R4)

- [ ] The test model scene (`ps2_models`) draws its models' translucent surfaces, as the game's do.
- [ ] `make test-game` and `test-map` draw their fixtures' entities (the authored maps have no cooked
      skins yet).
- [ ] `idDrawVert` mirrors of skinned meshes for traces, decals and overlays (11.2 to 11.4).
- [ ] `maploaded` ledgers with the meshes exact across three reloads; the display-list ring peak with
      palettes measured and the rings resized (12.1).
- [ ] Frame log columns for model batches, palette qwords and skinned vertices; a console run's fit
      prices a skinned vertex and a palette.
- [ ] Gate: a monster's idle and walk within one unit of id's pose on sampled joints, `ModelTrace`
      unchanged against the fixtures, exact ledgers, the ring peak recorded.
- [ ] Sarge's briefing (opening `tim_func_door_180` fires `trigger_relay_38`) shows its player stand-in,
      `marscity_cinematic_player_sarge`, as a head without its body in the corridor north of the office until
      the map's `remove_player` takes it away (2026-12-16, the showcase walk).

### Shadows (R6)

- [ ] Character shadows' rest ([CHARACTER_SHADOWS.md](plans/CHARACTER_SHADOWS.md); blobs since SH1, planar since SH2):
      soft edges; light shadows (SH2b, `ps2_lightShadows`, off: worth turning on only where lights other than the flashlight show them) as a direction from the light to the caster's middle, not a point light's
      projection, and none in a mirror's view (it draws no lights); `ps2_shadows 2` as the default once seen on a console; blobs and planar shadows lie flat at the feet
      (floating over ledges, no stairs) and blobs darken twice where they overlap; the stencil-like rung (SH3).
- [ ] The flashlight's projected shadow texture (a 128x128 target, STQ projection) behind the Flashlight
      Shadows option, with its `CVARS.md` row (9.3).
- [ ] Gate: overlapping shadow triangles darken once; a projected silhouette within one texel of the
      analytic box.
- [ ] Later, if the hardware frame log leaves room: L2 counting stencil for at most two lights (9.2,
      9.3), with a shadow-rung cvar.

### Particles, decals and the rest (R7)

- [ ] Particles draw from id's quads on the EE (P1, 13.1). Measure them on a console's frame log; if
      they cost, the VU program from 16-byte records, or fixed buffers for id's build, which allocates
      each system's surface every frame. The particle and particle2 deforms; flare, expand, move and
      turbulent deforms. Sprite, tube and eyeball deforms draw on models already.
- [ ] A hit's wound costs the EE a frame or so ([decals.md](reference/decals.md), O1): id's projection skins
      every vertex of the hit mesh (4.8 ms a body wound in PCSX2's debug build, 18 ms four at once); the PS2's
      batch build takes up to 1.3 ms more. Skin only the vertices the bounds test keeps, and sort the triangles
      by batch once. id's cull by the bind pose's bounds misses an actor a cinematic carried away.
- [ ] `_currentRender` heat haze (OS2, [OFFSCREEN_RENDERING.md](plans/OFFSCREEN_RENDERING.md); the washroom mirror draws
      since OS1); a gate for the mirror (section 1's washroom, the reflection against the reflected camera drawn
      plainly); a mirror's view without projected lights (its lights' glows draw since 2026-12-17, the room they light
      does not), decals, particles and moved entities, and its
      reflection's cost timed on a console; the portal sky as the cooked sky box; video
      materials as still frames (the UI cook's ffmpeg decode can serve the world cook). Five GUIs play a
      video and two mask through destination alpha (`gui/static`, `gui/mainmenu/star3`), which the GS
      cannot do as id does (13.3, 10.1).
- [ ] Gate: mars_city1's start sequence (monitors, particles, the hallway's heat haze) against PC
      references. First decide how the PC reference is captured (Wine on this Mac, or a Windows machine;
      20.3).

### The UI on PATH1 (R8)

- [ ] `ui_2d` VU1 program and run building in the collector; the depth-mask rework (a Z clear per mask
      rectangle, or the A bit with `DATE`) (14).
- [ ] Gate: every `make test-ui` capture matches the DIRECT path within the pixel model.

### Optimisation and hardware (R9)

- [ ] Batch merging per material and area; fewer program swaps; PATH3 upload interleave if uploads
      measure as a stall; LOD and mip tuning; the PAL profile decision.
- [ ] Confirm the 640-wide default on hardware: the in-game texture working set per area against the
      1,327,104 bytes NTSC (32 bits) and 2,097,152 PAL (16 bits) leave, and the fill and VU1 cost on the
      frame log; fall back to 512 only where 640 does not fit (4.2, record in section 20).
- [ ] 480p progressive output (`GRAPH_MODE_HDTV_480P`) as another resolution-table entry, judged on the
      same working set (3,072,000 bytes of fixed VRAM at 32 bits).
- [ ] Idea: lend the depth buffer's VRAM to 2D textures while no 3D draws (573,440 bytes NTSC, 655,360
      PAL). Needs R8's mask rework, the arena giving the range back before the next world pass, and a
      measurement of what the menus' evictions and the HUD's working set would gain.
- [ ] Idea: texture LOD residency, keeping only the mip levels a texture's nearest batch samples (TEX0 and
      MIPTBP at the base level, MXL and K adjusted). Needs per-level rectangles in GSTX; measure the
      evictions and mid-pass uploads it would save first.
- [ ] Devirtualise the per-frame `idRenderSystem`/`idRenderWorld` methods (an `ID_RENDERER_VIRTUAL`
      spelling, empty under `ID_PS2`); measure call counts and the instruction delta first.
- [ ] Gate: the hardware frame log on the camera path, p95 at most 33.3 ms NTSC and 40.0 ms PAL, no frame
      above 50 / 60 ms; memory ledgers within budget at every area transition.

## The game in production (M3)

### Sections and transitions

- [ ] The opening's hangar cinematic lies in section 2: section 0 never plays it, nor what its last
      camera fires (`trigger_remove_light`: `trigger_relay_41`'s start-room lights on, `light_5644` off,
      `info_player_teleport_1`). Decide: carry the camera chain into section 0, move the cut, or queue it
      to the transitions. `test-map-retail` fires `trigger_relay_41` itself meanwhile.
- [ ] Transitions at doors: a tagged check in `idDoor::Use` starts the change for a cut door into another
      section (the render world and collision must load again, though their map name is the same); the
      change keeps the script program (no restart, no second `main`), places the player from the carried
      state and locks the door behind, under the loading screen. Activations of entities in an unloaded
      section are queued and replayed after it spawns; script events on another section's entities are
      skipped with a warning.
- [ ] Until the transitions exist, a section loaded directly (`ps2_mapSection N`) can be walked past its
      edge: its D3WD keeps CPU surfaces only for its own areas and the fringe, so beyond them decals do
      not form and render-world traces hit nothing (section 1 past area 33 into section 0's area 34,
      2026-12-13). The transitions close it; the cook keeps no surfaces further out meanwhile.
- [ ] Two-way sections, if one-way blocks another map: each left section's state kept and reapplied.
- [ ] Gate: from the menu's New Game, the player walks from the start through `kitchen_door1` and
      `recp_door1` to the exit; every section's ledger holds, and each transition returns the heap to the
      same checkpoint.

### Saves, leaving and changing maps

- [ ] Decide where saves go first: the package folder (host, USB, HDD; works in every gate) before the
      memory card (rom0 MCMAN/MCSERV).
- [ ] miniz behind `idFile_SaveGamePipelined`, on the background loader or with a bounded buffer: measure
      a save's size first.
- [ ] The offline session's save, load, enumeration and delete over the save folder, `saveGame_enable`
      on; saves record the section (and left sections' state when two-way).
- [ ] Save and load round trip mars_city1: restored entities, player and script state equal the saved
      ones (a checksum of the stream read back). Gate: save, unload, load, and the ledger after a warm
      cycle is exact; the autosave (`g_checkpoints`) turns back on.
- [ ] `StartMenu`, `ExitMenu` and `LeaveGame` from a loaded map back to the menu, the UI's images back.
- [ ] Map transitions: mars_city1's exit to the next map through `ExecuteMapChange`, the previous map
      unloaded first (the cooked maps' list grows).
- [ ] The player's death and the restart.
- [ ] Gate (M3): from New Game, mars_city1 loads, the player walks the start area, saves, loads the save,
      leaves to the menu and starts again; every ledger checkpoint holds.

### Correctness

- [ ] Ragdolls settle differently with code layout: two identical loads of section 0 can end with 1 to 4
      different contact constraints (`PHYSICS_AF`, `MATH` ledgers), which the retail gate tolerates. Find
      the varying input (uninitialized stack data in physics, collision or animation is likeliest) and
      restore the exact check.
- [ ] The inline brush models the cook keeps (317 default boxes in mars_city1) registered from the D3WD
      so `FindModel` finds them.
- [ ] Every model, skin, particle, animation and GUI a spawn asks for is found in the cooked or retail
      binaries; list anything that falls back to source import, and cook or refuse it by name.

### Reads in play

- [ ] A weapon's first selection reads its view and world models (10 to 20 reads, 0.15 to 0.6 s on a
      console): start them when the weapon is given, the raise waiting for them.
- [ ] A collision model's first user reads its `.bcmodel` (projectiles, brass, gibs, debris): start the
      read from the entityDefs a spawned or given entity names.

## Memory

- [ ] The debug build's map gates fit the 32 MB heap again: `test-map-retail` and `test-map-retail-guis`
      run on the 128 MB heap in debug since R4 E6 (release keeps 32 MB); the walk was within 100 KB of the
      edge before. See [memory-budget.md](../.claude/rules/memory-budget.md).
- [ ] Cooked window GUIs: a binary image of the parsed tree, so a page-in is a read rather than a 20 ms
      parse, replacing the `.bgui` tokens (431 KB) kept for the whole map.
- [ ] Collision, all exact: the per-trace arrays as a per-trace table (about −0.85 MB), polygons' contents
      and material as 16-bit fields (−0.29 MB), node references as arrays (−0.27 MB).
- [ ] Script threads (7,072 bytes each, `LOCALSTACK_SIZE` 6,144).

## UI

- [ ] The menu screens below Campaign and Settings other than New Game and Difficulty; the PDA and the
      pause menu.
- [ ] The UI cook's `runtime_ready`: additive alpha colour terms and a second simultaneous non-convex mask
      are refused; the full menu's resource closure and working set are open
      ([RETAIL_UI_PIPELINE.md](RETAIL_UI_PIPELINE.md)).
- [ ] A gate for the in-world GUIs' interactive screens, which work (2026-12-13, the mess hall's arcade): a
      `ps2_mapSection 1` session that punches the turkey and checks `ps2_models focus score`.
- [ ] The visual pass over the halved, paletted UI textures: which need their resolution or colour depth
      back (the cook's previews), changing only the conversion policy.

## Sound

- [ ] Playback: production runs with `s_noSound` and only the logical sound backend exists (samples,
      voices, timing); SPU2 output, compressed retail samples and music are open (IMPLEMENTATION_PLAN
      section 10).

## Build, data and tooling

- [ ] A Profile configuration (`BUILD=profile`): release's optimization with the frame log and GPU sampler
      on, and Release without them; the VU programs built per sampler setting
      ([plan](plans/IMPLEMENTATION_PLAN.md#profile-build-todo-2026-11-26)).
- [ ] Release's id code at `-Os`: A/B the frame log's `game_us` of all-`-Os` against `-O2` on a console's
      play path, then adopt it wholesale or per unit
      ([plan](plans/IMPLEMENTATION_PLAN.md#release-id-code-at--os-todo-2026-12-04)).
- [ ] The PS2 data package: every asset repacked, no retail containers or PC/Xbox/PS3 data, the
      declaration text in its own container sorted for loading
      ([plan](plans/IMPLEMENTATION_PLAN.md#ps2-data-package-planned-2026-11-24)).

## Hardware

- [ ] The next console session: the R0 probes written for `DATE` (also in PCSX2's software renderer),
      large texture coordinates, DMA cache coherence and a `PSMCT16S` scratch sharing the `Z16S` buffer;
      a frame log of the tour with today's renderer against the 2026-11-29 baselines.
- [ ] The HDD boot path (USB runs on a console since 2026-11-23); release's fatal screen.
