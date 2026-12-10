# Entity rendering and animation (R4)

Breakdown of [RENDERING_TODO.md](RENDERING_TODO.md)'s R4 (models, skinning, animation) into steps,
drafted **2026-12-10**. Design background is in [RENDERING_ARCHITECTURE.md](RENDERING_ARCHITECTURE.md)
sections 5.4 (model objects), 7 (VU1 programs and memory), 8.5 (entity lighting), 11 (animation and
skinning) and 12.2 (VU0 macro mode); this file decides the order, the references and the gates.
Tick items as they land and move their measurements into PORT_STATUS, as the other plans do.

The order follows the user's direction (2026-12-10): a synthetic scene first, with a few entity meshes
drawn as the reference and their captures recorded; then grow it with skinning and animation; and
only then put it together in the game with its entities and the player's view weapon.

## Where we start

- **id's md5 code runs on the PS2.** `.bmd5mesh` meshes load (without silhouette data, 2026-11-29),
  animations read their frames on first use under an LRU budget (`ps2_animCache`), and the game's
  `idAnimator` builds each entity's joints every frame, headless included. Nothing draws them: the
  PS2's `scene::RenderView` draws cooked areas, bound rigid records and GUIs only, and an md5 entity
  reaches `R_EntityDefDynamicModel` only for its decals.
- **id's two skinning paths are both there.** With `r_useGPUSkinning 1` (the default)
  `idRenderModelMD5::InstantiateDynamicModel` computes `jointsInverted` (the entity's joints times
  the inverted default pose, `TransformJoints`) and leaves the surfaces in the bind pose, with joint
  indices in `idDrawVert::color` and weights in `color2`: exactly what a VU1 skinning program needs.
  With `r_useGPUSkinning 0`, `idMD5Mesh::UpdateSurface` skins every vertex on the CPU
  (`TransformVertsAndTangents`). The second path is the reference this plan starts from: id's own
  code poses the mesh, so no port code can be wrong about the pose.
- **The EE can already pack triangles into world batches.** The in-world GUIs (`world_gui.cpp`) pack
  EE-built triangles into world batch packets each frame and draw them through `world_lm` under their
  own matrix (`DisplayList::SetViewProjection`, the rigid entities' path), clipped, depth tested and
  textured from the D3TX. A CPU-skinned mesh is the same kind of data.
- **The world cook already reads retail binary models** (`ParseBinaryModel`, `static_models.cpp`)
  and composes their materials into the D3TX; it does not read `.bmd5mesh`.
- **The scene's three models live in three containers:** the view pistol
  (`models/md5/weapons/pistol_view/viewpistol`, `def/weapon_pistol.def`) in `_common.resources`;
  the marine (`npc_marine`: `models/md5/chars/marine` with a separate head such as
  `characters/npcs/heads/mhelmet`) in `maps/mars_city1.resources`; the hellknight
  (`monster_demon_hellknight`: `models/md5/monsters/hellknight/hellknight`, `idle2`, `stand`, `walk7`)
  only in `maps/caverns1.resources` and `caverns2.resources`.

## References

Three references, from the cheapest to the strictest:

1. **id's pose on the target.** The scene's first draw path skins on the EE with id's CPU code, so its
   captures are the reference every later path is held to (same pose, same frame, `ps2_models skin
   cpu|vu`). Joint palettes are compared with id's `jointsInverted` bit for bit.
2. **A host model of the pose** (`src/tools/scripts/model_reference.py`): reads the retail
   `.bmd5mesh` and `.bmd5anim`, poses the joints as id does (quaternion to matrix, parent chain,
   inverted default pose, four weights), and rasterizes the skinned triangles with
   `world_reference.py`'s rasterizer (flat colour per material, the stage's triangles behind them).
   Untextured captures are held to it at 99.5 % like the world's; a debug dump of the target's
   `jointsInverted` checks the host pose within float tolerance before any pixel comparison.
3. **The PC.** Comparing against the PC game stays with RENDERING_TODO's open prerequisite (the PC
   capture method, 20.3). R4 does not wait for it; the start-sequence gate (R7) is where the PC
   comparison happens, characters included.

Textured captures are checked by eye and saved to `docs/images/` as the visual record, as the world's
are.

## The synthetic scene

A debug and test console command, `ps2_models`, beside `ps2_world` in `presentation.cpp`, that places
render entities in the loaded render world with no game entity behind them:

```
ps2_models add NAME MODELDEF X Y Z YAW        a render entity of the model def's mesh, bind pose
ps2_models attach NAME HEADDEF JOINT          a second entity posed at a joint of the first (heads)
ps2_models pose NAME ANIM TIME_MS             joints from an animation at a fixed time
ps2_models play NAME ANIM                     joints from an animation at the frame's game time
ps2_models skin cpu|vu                        which path draws (cpu: id's skinning, packed on the EE)
ps2_models clear | status | dump NAME         status logs a MODELS line; dump logs jointsInverted
```

Joints come from id's code: the bind pose from the model's default pose, a frame from
`idGameEdit::ANIM_CreateAnimFrame` (the same calls the game's `idAnimator` makes). The stage is the
graybox world (`ps2_world load graybox`), whose cooked D3WD, references and camera paths already
exist: its floor and walls give the depth test and the view weapon's depth hack something to fight.
The package (`make stage-models-retail`, gate `make test-models-retail`) mounts `_common`, mars_city1's
and caverns1's containers so id's loaders find the three meshes, their animations and declarations.
Every camera is a `ps2_world view` line; every capture logs a `MODELS` line (entities, batches,
triangles, the path, joints per palette) the runner checks.

## Steps

### E0: census and host tooling

- [ ] `asset_reexport models --census`: for every `.bmd5mesh` the retail data names (mars_city1 and
      `_common` first, then the campaign) report vertices, triangles, joints, joints per mesh,
      materials, and the weight classes (one, two, three or four weights); simulate the batcher at
      vertex caps of 32 to 64 and palettes of 16 to 32 joints and report duplication (11.1's
      estimates were 1.41 to 1.58x and were never checked against the retail files).
- [ ] `model_reference.py`: the binary mesh and anim readers, the pose (bind, or an anim at a time,
      as `idMD5Anim::GetInterpolatedFrame` and `ConvertJointQuatsToJointMats`/`TransformJoints` do),
      the skin, and `--compare` like `world_reference.py`'s; host tests against a hand-made two-joint
      mesh with known answers.
- [ ] Record the scene's three models in the census: vertices, joints, palettes, the batches they
      will need.

### E1: the reference scene (id's CPU skinning)

- [ ] `ps2_models` (debug and test builds) with `add`, `attach`, `pose`, `clear`, `status`, `dump`.
- [ ] A model path in `scene::RenderView`: each view entity whose model is dynamic and not a cooked
      record is instantiated (`R_EntityDefDynamicModel`), culled by its bounds, and drawn. The cpu path
      skins with id's code (`r_useGPUSkinning 0` for that entity's instantiation) and packs the skinned
      triangles into world batch packets on the EE, as the GUI packer does, drawn by `world_lm` under the
      entity's matrix. Untextured first: each material a fixed colour, as the untextured world.
- [ ] `make stage-models-retail` and `test-models-retail`: the pistol, the marine with its head
      attached, the hellknight, in bind pose and at one animation frame each, NTSC and PAL, each
      capture held to `model_reference.py` (99.5 %).
- [ ] Textured: the scene's materials go through the world cook's material compiler into a D3TX for
      the scene (the diffuse with its cavity-baked bump, as the world's; specular waits for R5), drawn
      unlit at a constant colour. Captures saved to `docs/images/` as the scene's reference.
- [ ] Measure the cpu path's EE time per vertex (the frame log), as the number the VU1 path must beat.

### E2: cooked skinned meshes (`.d3sk`)

- [ ] The cook reads `.bmd5mesh` and writes `.d3sk`: per surface, batches under the vertex cap with a
      joint palette (the cap and palette size from E0's census), triangles sorted by joint set,
      vertices re-indexed to palette slots and split by weight class, the batch packets in the format
      `world_lm` reads (index lists, the batch state's material block) plus the palette slot table.
      Magic, version, little-endian widths, FNV-1a, validated by the cook and the target.
- [ ] Positions keep id's bind pose in model space (as `deformInfo->verts`), so the skinned result is
      id's to the float; UVs and weights as the census allows (weights as 0 to 256 integers summing to
      256, 11.3).
- [ ] The scene's job (`config/models_scene.json`) names its models; the cook reports each mesh's
      batches, duplication and bytes. Host tests: a round trip of a synthetic mesh, every vertex's
      skin reproduced from the cooked batches against id's `TransformVerts`.

### E3: VU1 skinning

- [ ] `model_skin.vusl`: per batch, the palette (3 qwords a joint, the `idJointMat` rows) unpacked
      ahead of the vertices; each vertex skinned by its weights, transformed by the entity's MVP, and
      sent through the clipper library and the output windows exactly as `world_lm`'s are (same corner
      format, same window alternation, same batch state). One program first, with the weight class a
      per-batch branch; split into rigid, two- and four-weight programs only if `vu_cost.py` says so.
- [ ] VU1 memory: the input half holds the palette, the index list and the vertices under the
      program's last write (7.2's rule); `static_assert`s from the generated header. The program must
      share the swap region with `world_lm` (648 instructions) without a swap per entity.
- [ ] The EE side: per entity and surface, gather each batch's palette from `jointsInverted` into the
      display list (CNT payload), then REF the cooked packet; entities sorted by program so the region
      swaps a few times a frame.
- [ ] `ps2_models skin vu` matches `skin cpu`'s captures within seams and depth ties; `vu_cost.py`
      extended to the program; the palette check against id's `jointsInverted` exact.

### E4: animation

- [ ] `ps2_models play`: the hellknight's `idle2` and `walk7`, the marine's idle, the pistol's idle and
      fire, at game time; the gate steps time by fixed frames and holds sampled frames to
      `model_reference.py` at the same time; a strip of frames saved to `docs/images/`.
- [ ] The joint pipeline stays id's (`idAnimator`, `idMD5Anim` frames on first use) and is measured
      first: EE time per entity a frame in the frame log. Then the PS2 SIMD processor's
      `ConvertJointQuatsToJointMats` and `TransformJoints` in VU0 macro mode (12.2), proven against
      the scalar ones by the core gate's math checks, if the measurement says they matter.
- [ ] `.d3an` (11.1's s16 animations) only if the memory budget needs it: id's binary animations
      already load their frames on first use (about 1 MB after mars_city1's spawn).

### E5: the view weapon

- [ ] `weaponDepthHack`/`modelDepthHack`: the weapon's depth scaled into the range nearest the eye in
      its MVP so walls never cut it; `suppressSurfaceInViewID`/`allowSurfaceInViewID` respected.
- [ ] In the scene: the pistol in front of the graybox wall closer than its barrel, drawn whole over
      it; the pistol's fire animation.

### E6: entities in the game

- [ ] The map cook writes the `.d3sk` of every md5 mesh the map's entities and their defs name (heads,
      attachments and the player's weapons from `_common` included) and puts their materials in the
      map's D3TX, streamed with the rest. Residency from the census: the whole map's set at load if it
      fits (11.1 estimated 1.7 MiB for mars_city1 and `_common`), otherwise on first use as collision
      models are.
- [ ] md5 entities the game spawns draw through the model path: characters, attachments (heads,
      held weapons), cinematic models (the arrival's hangar ship, Campbell, the receptionist), animated
      props and AF bodies; the player's view weapon in the player view. Entities spawned in play too
      (a dropped item, a thrown weapon), which no cooked record covers.
- [ ] Shading: each entity's diffuse times an ambient colour sampled from the baked light at its
      origin (8.5); per-vertex dynamic lights are R5. `customSkin`, `shaderParms` colours and the
      material's translucent and additive stages as passes, as the world draws them.
- [ ] `make test-game` and `test-map` draw their fixtures' entities; `test-map-retail` captures
      mars_city1's arrival with its characters and the view weapon (`give weapon_pistol` in debug, as
      the player has none in section 0).

### E7: memory, cost and the R4 gate

- [ ] `maploaded` ledgers with the meshes, exact across three reloads; the display-list ring peak with
      palettes measured and the rings resized (12.1).
- [ ] Frame log columns for model batches, palette qwords and skinned vertices; a console run's fit
      prices a skinned vertex and a palette.
- [ ] The R4 gate as RENDERING_TODO words it, with the references above: the hellknight's idle and walk
      within one unit of id's pose on sampled joints, `ModelTrace` unchanged, exact ledgers, the ring
      peak recorded.

## Open questions

- **The marine's head.** `npc_marine` takes its head from the spawning def (`def_head`); the scene
  needs one fixed choice (the helmeted head mars_city1's marines wear, or `sarge`).
- **The vertex cap and palette size.** 7.2 and 16.3 put a skinned batch at 40 vertices and 24 joints
  of 4 qwords; with 3-qword `idJointMat` rows a palette costs 72 qwords and the cap may rise. E0's
  census decides.
- **Ambient light at an entity.** The lightmap sample under the origin (Quake's way) needs a CPU
  lookup into the pages the EE no longer keeps whole; a cooked probe grid per area is the alternative.
  Decide at E6.
- **The cpu path after E3.** Keep it in debug builds as the reference (`ps2_models skin cpu`), or
  drop it once the gate holds the VU path to `model_reference.py` alone.
- **Normals.** Nothing in R4 shades by normal; the vertex format leaves them out until R5's lights
  need them, which changes the batch layout then.
