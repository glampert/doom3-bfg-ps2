# Entity rendering and animation (R4)

Breakdown of R4 (models, skinning, animation; [RENDERING_ARCHITECTURE.md](RENDERING_ARCHITECTURE.md) section 19) into steps,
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
  the marine (`npc_marine`: `models/md5/chars/marine` with Sarge's head, `models/md5/heads/sarge/sarge`,
  the user's choice of 2026-12-10) in `maps/mars_city1.resources`; the hellknight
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
3. **The PC.** Comparing against the PC game stays with the open prerequisite in [TODO.md](../TODO.md) (the PC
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
ps2_models play NAME ANIM                     joints from an animation on the scene clock, origin in place
ps2_models clock run|stop|MS                  the scene clock: 16 ms a frame while it runs
ps2_models weapon NAME 0|1                    weaponDepthHack, as idWeapon sets the view weapon's
ps2_models viewids NAME ALLOW SUPPRESS        allowSurfaceInViewID and suppressSurfaceInViewID
ps2_models skin cpu|vu                        which path draws (cpu: id's skinning, packed on the EE)
ps2_models clear | status | dump NAME         status logs a MODELS line; dump logs jointsInverted
ps2_models game [NAME]                        the game's md5 entities: place, anims, pose hash, hands (MODELPLACE)
ps2_models fire NAME                          a game entity's parm4 at the game time, as firing sets it
ps2_models weapons [WEAPON]                   clears the map's no_Weapons, enables the player's weapon, selects WEAPON
ps2_models flashlight                         presses the flashlight's button (impulse 16): on after weapons, off again
ps2_models focus [KEY]                        the GUI the player looks at: entity, file, cursor, and with KEY a state value
ps2_models wound NAME [MATERIAL [SIZE]]       a wound (id's overlay) on a game entity as a hit makes, without the damage
ps2_models lightshadows on|off                whether projected lights' planar shadows draw (ps2_shadows 2; CHARACTER_SHADOWS.md SH2b)
ps2_models lightglows on|off                  whether a mirror's view draws its lights' glows (OFFSCREEN_RENDERING.md)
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

- [x] `asset_reexport models` (`make model-census-retail`, 2026-12-10): every `.bmd5mesh` and
      `.bmd5anim` of `_common`, `_ordered` and the 47 campaign maps' containers, parsed to their exact
      end by `assets/md5.cpp` and posed with id's own joint arithmetic; vertices, triangles, joints,
      weight classes and the batcher simulated at vertex caps of 32 to 64 and palettes of 16 to 32
      joints. Results below.
- [x] The census measures compression too: the meshes' extents and UV ranges; each animation's bytes
      and model-space joint errors quantized (x, y, z with w rebuilt, or each quaternion's smallest
      three, at 16 to 8 bits; translations over each channel's range) and at half rate, and for the
      scene's models the vertex error each scheme bounds (joint error plus rotation error times the
      mesh's `maxJointVertDist`). `asset_tests` checks the parsers, the pose against id's arithmetic
      and the error measures on hand-built files.
- [x] The scene's models recorded (below).
- [x] `model_reference.py` (2026-12-10): the binary mesh and anim readers, the pose (bind, or an anim at a time,
      as `idMD5Anim::GetInterpolatedFrame` and `ConvertJointQuatsToJointMats`/`TransformJoints` do),
      the skin, and `--compare` like `world_reference.py`'s; host tests against a hand-made two-joint
      mesh with known answers. (Its pose can be checked against `assets/md5.cpp`'s, which follows
      id's operation for operation.) As built: `test_model_reference.py` poses the same arm and hand as
      `asset_tests`, and a seeded sign error in the joint chain fails both.

#### Census results (2026-12-10)

`build/models/models.census.txt`; 256 meshes and 2,680 animations.

- **Meshes:** 266,838 vertices and 369,612 triangles over the campaign; id's `idDrawVert` copies are
  10.26 MiB (mars_city1's own 1.03 MiB, `_common`'s 0.73). Up to 131 joints a model and 115 a
  surface. Weights per vertex: one 56.8 %, two 26.6 %, three 9.4 %, four 7.2 %.
- **Batches:** grown through shared vertices from joint-sorted triangles, duplication is 1.20x at 40
  vertices and 1.17x at 48 (11.1's estimate was 1.41 to 1.58x; file order gives 1.88x). A batch uses
  5 to 6 joints on average, so the palette cap barely matters: 16 joints cost 48 qwords at most and
  usually 15 to 18. At 48 vertices and 16 joints a full batch takes 245 of the input half's 295
  qwords at 3 qwords a vertex (197 at 2); 56 or 64 vertices overflow it at 3 qwords. 7,165 batches
  over the campaign at 48/16.
- **Mesh vertices:** UVs reach +-400 in a few meshes (tiling), so s16 UVs need a per-batch offset or
  coarser units, as the GUI batches take; one cinematic mesh spans 6,724 units (an s16 step over it is
  0.10), so positions quantize over each batch's bounds, not the mesh's.
- **Animations:** 86.33 MiB of frames and bounds as float (mars_city1's own 15.04 MiB, mostly
  cinematics). Quantizing x, y and z and rebuilding w loses precision where w nears zero (1.64
  degrees at the 99th percentile at 16 bits); the smallest three of each quaternion at 16 bits keep
  the joints within 0.022 degrees and 0.065 units (99th percentile) for **47.99 MiB (-44 %)**, mars_city1
  8.53 MiB. 12 bits (37.13 MiB) keeps 0.36 degrees and 1.03 units, outside the tolerances. Half rate
  is not worth it: only 613 animations keep their dropped frames within 0.1 units and 0.25 degrees,
  saving 1.3 MiB. One animation (`chars/ian_d2a/ianpart4_stand`) has a translation channel spanning
  millions of units (143 units of error at 16 bits): a channel whose step exceeds the tolerance keeps
  its floats.
- **The scene** (vertex error bounds under smallest-three 16 bits, across each model's animations):

  | Model | Container | Vertices | Triangles | Joints (a surface) | Batches 48/16 | Animations | Error |
  | --- | --- | --- | --- | --- | --- | --- | --- |
  | view pistol | `_common` | 1,312 | 2,024 | 46 (37) | 37 | 7 | 0.006 |
  | marine | mars_city1, admin, cpu | 1,000 | 1,528 | 62 (47) | 25 | 78 (`chars/`) | 0.018 |
  | Sarge's head | mars_city1 | 320 | 470 | 43 (33) | 11 | - | - |
  | hellknight | caverns1, caverns2 | 1,804 | 2,742 | 110 (85) | 48 | 17 | 0.028 |

  The errors are well inside the tolerances (1/32 unit for the view weapon, 1/8 for characters); 12
  bits would give 0.09, 0.28 and 0.44.

### E1: the reference scene (id's CPU skinning)

- [x] `ps2_models` (debug builds, `ps2/game/model_scene.cpp`, 2026-12-10) with `add`, `attach`, `pose`,
      `bind`, `clear`, `status`, `dump`.
- [x] A model path in `scene::RenderView` (2026-12-10): each view entity the scene registered
      (`world::SetSceneModel`) is instantiated (`R_EntityDefDynamicModel`) and its surfaces packed into
      world batch packets on the EE (`world_models.cpp`, 48 vertices and 400 entries a batch, positions
      over each batch's bounds), drawn by `world_lm` after the areas' batches under the entity's matrix.
      `ps2_models` sets `r_useGPUSkinning 0` while it holds a model, so id's `TransformVertsAndTangents`
      skins them. The packet writer is shared with the GUIs (`world_batch.cpp`, which also holds the
      store, so the core images link `world.cpp` without id's renderer). Untextured: each vertex takes
      the colour of the joint it weights most (`ModelJointColor`), which shows every limb where its
      joints put it. Surfaces whose material deforms or is translucent are left out and logged.
- [x] `make test-models-retail` (2026-12-10, production.md "Model scene"): the pistol, the marine with
      Sarge's head attached, the hellknight, in bind pose and at one animation frame each, four views,
      NTSC and PAL, each capture held to `model_reference.py` (99.5 %): 99.78-99.91 %. The scene's
      `skipped_materials` (the pistol's muzzle flashes, Sarge's eyes, the hellknight's drool) must be
      exactly what the target left out. Captures: `docs/images/models-scene-lineup-posed-ntsc.png`,
      `models-scene-hellknight-posed-ntsc.png`. No staging target yet: the runner stages its package.
- [x] Textured (2026-12-10): `config/world_models_scene.json` (`make world-cook-models`) cooks the graybox
      with the scene's four meshes as `models`: their 14 materials join the world's, under mars_city1's
      texture policy (half scale, 256 at most): 8 opaque ones take textures (290,560 bytes of VRAM), the
      graybox's triangles unchanged. Each material's UV density, which sets its mip LOD, comes from the
      meshes' bind-pose triangles (the hellknight's 2^-6.9 UV units a unit): listed without them, the
      materials kept density 1 and drew at their coarsest mips, faint and stretched (the first captures). A model surface finds its world material by name; a textured pass draws it with the
      material's state at vertex colour 0x80 (unlit diffuse; lighting is R5), its texture planned with
      the pass (`PlanModelBatch`) and streamed with the drawn areas' though no area names it. The gate
      captures each view posed and textured (checked by eye) and requires no texture fallback during those
      views. Captures: `docs/images/models-scene-{lineup,marine,pistol}-textured-ntsc.png`.
- [x] The cpu path's EE cost (2026-12-10, PCSX2's COP0 count, debug build, `MODELS` line `skin_us` and
      `pack_us`). The scene skins every pass, as an animating entity would (each pass drops id's cached
      snapshot): id's skinning (`InstantiateDynamicModel`'s joints and `TransformVertsAndTangents`, normals
      and tangents included) takes 17.40 ms for the scene's 4,436 vertices, about 1,160 EE cycles a vertex;
      packing them takes 18.29 ms untextured (15.85 ms textured: the joint colours' divisions cost the
      rest) for the 9,378 vertices it sends, about 575 cycles each. The packer sends 2.1x the vertices
      because a 48-vertex batch takes the file's triangle order (the census's grown batches duplicate
      1.17x). Together 35.7 ms a frame for four characters, more than an NTSC frame: the VU1 path leaves
      the EE only the palettes (E3). PCSX2 charges roughly per instruction and models no cache; a console
      run would price it for real.

### E2: cooked skinned meshes (`.d3sk`)

- [x] The cook (`asset_reexport skins`, `make skin-cook-models`, `assets/skin.cpp`, 2026-12-10) reads
      `.bmd5mesh` and writes `.d3sk` (layout and VU1 half in `src/ps2/renderer/skin_format.h`): per surface,
      batches of at most 40 vertices, 16 joints and 113 triangles, grown through shared vertices from
      joint-sorted triangles (`BuildMd5Batches`, which the census now shares), the palette (model joints,
      ascending) after the vertices in the input half so entries start at qword 2 and vertices follow them
      as in a world batch. The census's 48-vertex cap assumed 3 qwords a vertex; the VU transforms in place
      in 4-qword slots, as `world_lm` does, so 40 vertices fit with a full palette (2 + 85 + 160 + 48 = 295).
      Magic, version, little-endian widths, an FNV-1a per section; `skin::Validate` walks every packet
      VIFcode for VIFcode and the cook runs it on what it writes. Weight classes stay in one layout: a
      vertex always names four joints (an unused one repeats the first at weight 0), so one program draws
      every batch; E3 splits classes only if `vu_cost.py` says so.
- [x] A vertex is three packet qwords in its 4-qword slot (20 bytes in the packet): s16 positions over
      the batch's bounds (id's bind pose in model space, `deformInfo->verts`) with weight 0, s16 UVs over the
      batch's UV bounds with weights 1 and 2, and four palette offsets (slot x 3) as bytes; weights in
      1/4096 (`itof12`), the fourth 1 less the other three (id's bytes sum to 255; a sum past 1 comes off
      the heaviest). Over the scene: positions within 0.0005 units, UVs within 1e-5, weights within 0.08
      of id's byte scale.
- [x] `config/models_scene.json` is the job; `skins.report.json` gives each mesh's batches, duplication,
      bytes and errors. The scene's four meshes: hellknight 59 batches (1.26x batched), 69,552 bytes;
      marine 31 (1.23x), 37,840; Sarge's head 13 (1.27x), 13,056; view pistol 44 (1.28x), 51,440: 171,888
      bytes for 4,436 vertices, about 29 packet bytes a batched vertex with its entries (id's `idDrawVert`
      copies of the same meshes are about 182 KB). `skin_tests` cooks three synthetic tubes (one with UVs
      tiling 40 times, one of 40 joints) and holds them to the original: every triangle once, the caps, and
      every vertex skinned by animation-like joints within 0.03 units of id's `TransformVertsAndTangents`
      (a seeded weight-scale error fails it); and the reader refuses a tampered packet, a record that
      disagrees with its packet, trailing and truncated files, and 257 joints.

### E3: VU1 skinning

- [x] `model_skin.vusl` (2026-12-10, 460 instructions): per batch, the palette (3 qwords a joint, the
      `idJointMat` rows) unpacked after the vertices; each vertex's four joints' rows blended by its
      weights, multiplied lane by lane by (position, 1), and the view-projection rows weighted by the
      lanes (the frame constants hold the entity's transform times the view-projection), then judged,
      projected and written in place as `world_lm`'s `Projected`. Phase 2 and the clipper are
      `world_lm`'s: its strip and list passes moved into `batch_passes.vush`, which both include
      (`world_lm`'s listing byte for byte the same). The colour comes from the vertex's fourth qword:
      the EE's stream of joint colours (untextured debug view), or the batch's colour block, which the
      program writes to every vertex first (word 3 negative: a textured batch's 0x80). One program and
      one layout: no weight-class branch, since the cook writes four joints a vertex.
- [x] VU1 memory: the input half holds the header, the stream, the vertices and the palette, the batch
      state at 295 as the world programs'; `vu.h`'s `static_assert`s hold the generated header to
      `skin_format.h`'s layout (`BatchPalette` is `PaletteBase`), and the work area, scratch and windows
      to `world_lm`'s. The swap region holds `world_lm` (702 instructions with the sampler) and
      `model_skin` together, so a frame binds both and uploads neither again.
- [x] The EE side (`world_models.cpp`, `DrawModels`, `DisplayList::DrawSkinnedBatch`): per entity the
      snapshot's `jointsInverted` (`r_useGPUSkinning 1`: id builds the joints and leaves the surfaces in
      the bind pose), per surface its D3SK surface (by mesh), per batch REFs of the colour block, the
      material state and the cooked packet, then a CNT whose payload is the palette, each joint copied
      from `jointsInverted` three qwords at a time into the list; the model batches bind `model_skin`
      once and give `world_lm` back after them.
- [x] `ps2_models skin cpu|vu`: in `make test-models-retail` the VU path's captures equal the CPU path's
      (100.00 % untextured, 99.97-100 % textured: single texels off where the cooked UVs round), match
      `model_reference.py` at 99.78-99.91 % (NTSC and PAL), and draw the same 6,688 triangles. The palette is
      `jointsInverted` itself, copied qword for qword. The EE's cost falls from 35.8 ms a frame (id's
      skinning 17.4 ms, the packing 18.4 ms) to 0.58 ms (`jointsInverted` 0.37 ms, the batch listing
      0.21 ms; the palette copies, 2,925 qwords, are in the pass). `vu_cost.py --skins`: 49 cycles a
      vertex in phase 1 (its loop is the upper pipe's: 12 FMACs blend the rows, 16 transform), about 105
      a batched vertex with phase 2 (a triangle list sends 3.7 entries a vertex), 2.0 ms of VU1 a frame
      for the scene's 5,489 batched vertices. Ways down, should a frame need them: a rigid program for
      one-weight batches (57 % of the campaign's vertices) and strips in the cook.
- [x] Release builds leave out the CPU skinning path (Decisions): `idMD5Mesh::UpdateSurface` takes the
      bind pose's vertices whatever `r_useGPUSkinning` says (tagged), and `world_models.cpp`'s packer
      compiles only into debug and test builds.

### E4: animation

- [x] `ps2_models play NAME ANIM` and `ps2_models clock run|stop|MS` (2026-12-10): a playing entity is
      posed every Common frame at its animation on the scene clock, which advances a game frame's 16 ms a
      frame while it runs, wrapped by the animation's length (looping, as a cycling animation plays); its
      origin joint keeps no translation, as an actor's animator removes it, so it walks in place. The steps
      are `ANIM_CreateAnimFrame`'s, each timed. `config/models_scene.json` has two playback sequences:
      `walk` (the hellknight's `walk7`, the marine's `walk_normal`, Sarge's `sargeidle`, the pistol's
      `fire1`; six stops 15 frames apart) and `idle` (`idle2`, `chars/stand`, `sargeidle`, the pistol's
      `idle`; three stops 40 frames apart). The gate stops the clock at each stop and holds every view's
      capture to `model_reference.py` at the clock the stop logged, each anim wrapped as the target wraps
      it, so it samples between frames: 99.78-99.88 % on NTSC and PAL. Strip:
      `docs/images/models-scene-hellknight-walk-strip-ntsc.png`.
- [x] The joint pipeline measured (2026-12-10, PCSX2, debug: id's code at `-Os`), per joint over the
      scene's 261: the frames decoded and blended 1.07 µs (1.4 µs from the `.d3an`), quaternions to
      matrices 0.46 µs, the parent chain 1.02 µs. The last two are now VU0 macro mode (2026-12-11,
      `ps2/math/joints.h`): id's SIMD processor on the PS2 (`idSIMD_PS2`, tagged in `Simd.h`, the one static
      instance `SIMDProcessor` names, a final class so its calls are direct) overrides `ConvertJointQuatsToJointMats` and `TransformJoints`, which the game's
      animator calls, following id's arithmetic operation for operation; `make VU0_JOINTS=0` builds id's
      scalar code (`build/<config>-scalarjoints`) for the A/B. The core gate's `math/vu0-joint-quats` and
      `math/vu0-joint-chain` hold them to id's scalar code (a seeded sign error fails the first). The scene,
      same stops on both builds: the conversion 120 to 42 µs a frame (2.9x), the chain 263 to 37 µs (7.1x),
      posing 0.60-0.77 to 0.30-0.47 ms for 261 joints, captures identical against the reference
      (99.80-99.85 %). Decoding the cooked frames is now four fifths of what is left. The debug scalar code
      is id's at `-Os`: a release A/B on a console would price it against `-O2`.
- [x] `.d3an` (2026-12-10, `ps2/game/anim_format.h`, `asset_reexport anims`, `make anim-cook-models`): the
      cook quantizes every animation a scene names, beside its generated file
      (`generated/anim/<anim>.d3an`): each rotating joint's whole quaternion as its smallest three at 16
      bits and the largest's index in 2 bits, each animated translation channel at 16 bits over its range
      (a float when a step would pass 1/16 unit), the bounds at 16 bits rounded outward. Its head (header,
      joints, base frame, decode tables) loads and validates whole in place of the `.bMD5anim`'s header
      (`idMD5Anim::LoadCookedHeader`, tagged); its tail (bounds and frame records) is what the
      frames-on-first-use cache reads, and the samplers decode each joint they need from it
      (`GetInterpolatedFrame`, `GetSingleFrame`, `GetOrigin`, `GetOriginRotation`, `GetBounds`). The scene's
      seven animations: tails 52-66 % of id's float frames (the walk set's cache 43,304 bytes against
      71,364), joints within 0.0054 units and 0.0082 degrees in model space, bounds outward within 0.003.
      Every capture of the gate reads them, the poses and the playback, and still matches the float
      reference (99.78-99.90 %). `anim_tests` holds synthetic chains to the original (rotations through
      w = 0, one animated component, a root too far for 16 bits; a seeded scale error fails it) and the
      validator's refusals.

### E5: the view weapon

- [x] `weaponDepthHack`/`modelDepthHack` (2026-12-11): a view weapon's window depth squeezed into the
      quarter of the range nearest the eye (`z / w` to `0.25 z / w + 0.75`, 1 still at the near plane)
      through `gsScale.z`/`gsOffset.z`, which `DisplayList::SetViewProjection` now unpacks with every
      matrix (`ModelDepth`, `UseMatrix`): only walls nearer than 4/3 of the near plane cut it. Not in its
      MVP: VU1's CLIP judges z against |w|, and a vertex behind the eye is outside only because its z
      exceeds |w|; id's scale of z, or a blend toward w, let the pistol's arms behind the eye through,
      drawn through a negative w (the first run's 93 % weapon captures). `modelDepthHack` (particles, not
      drawn yet) adds its offset to clip z. `suppressSurfaceInViewID`/`allowSurfaceInViewID` needed
      nothing: id's portal walk (`RenderWorld_portals.cpp`, compiled) leaves those entities off the view's
      list before the model path sees it; `ps2_world viewid` sets the debug view's ID to test it.
- [x] In the scene (2026-12-11): `viewpistol` 7 units from room 1's +x wall, its barrel and hand
      reaching 8 units past it, `weapon 1` and allowed only in view 1 as idWeapon sets the view weapon;
      the marine and its head suppressed in view 1 as idPlayer suppresses its body. The `weapon` view
      (view 1) draws it whole over the wall (99.99 % of the reference, which tests its depth through the
      hack), and without the hack (`vu_nohack`) the barrel past the wall is cut (99.99-100 %); the `player`
      view leaves the marine out (99.81-99.87 %), and every view 0 capture leaves the view pistol out. Its
      `fire1` plays in the walk sequence: `docs/images/models-scene-view-pistol-wall-ntsc.png` and
      `models-scene-view-pistol-fire-strip-ntsc.png`.

### E6: entities in the game

- [x] The map cook writes the `.d3sk` of every md5 mesh the map's entities draw (2026-12-12, world job key
      `entity_meshes`, `CookEntityMeshes`): each entity's model over its class's, the head its `def_head`
      names (a model declaration, as `idActor::SetupHead` reads it), the classes in its `def_attach*` and
      `def_weapon*` keys, and the player's (worldspawn's `def_player`, else `player_doommarine`) with its
      weapons' view and world models; model declarations are read with their `mesh`, `inherit` and
      `skin` (`ParseModelDefs`). mars_city1: 71 meshes, 1,497 batches, 1,636,208 bytes under
      `build/world/skins/`, staged beside each mesh's name under `base/` (`<stem>.skins.json` lists them).
      Their materials and those their skins swap in (52 skins, 51 materials) join the world's table, so
      the D3TX cooks them (1,027 materials, 902 textures, streamed by area as the rest). Materials no
      file declares are reported and left out (the flashlight's beams and flares); so are six flashlight
      skins declared inside material files, which the cook's skin scan does not read. Residency: each
      skin loads at its model's first draw (`world::GameSkin`) and stays until the map unloads
      (`FreeGameModels`); one refused for want of memory is read again 60 frames later.
- [x] md5 entities the game spawns draw through the VU path (2026-12-12): every view entity whose model is
      an md5 one with a cooked skin, the scene's `ps2_models` entities beside them (a pass on the scene's
      CPU path leaves the game's out). id's snapshot is kept until the game changes the entity. The entity's
      `customSkin`/`customShader` remap its materials as id draws them; a surface the D3TX has no base
      texture for draws nothing in a textured pass. Up to 64 entities and 1,024 batches a pass. In
      mars_city1 the security guards behind the reception window draw textured, seated and standing
      (`docs/images/game-models-window-guards-ntsc.png`). The view weapon: BFG's shoulder flashlight draws
      in the player's view through its weapon depth hack; mars_city1's `no_Weapons` keeps the pistol
      lowered (it shows only while it lowers after `give`), so a held view weapon waits for a map that
      allows weapons (the E5 scene covers its drawing).
- [x] Ambient probes (decided 2026-12-11, Decisions; built 2026-12-11, D3WD v10): the world cook bakes a
      probe grid per area (`BakeProbes`, inside the lightmap bake, sharing its BVH and the areas' light
      lists). Probes stand on a 64-unit grid in the cells up to 96 units above a floor (an upward-facing
      lit or shadowing triangle, oriented by its vertex normals) that lie in their area; under the open
      sky (nothing overhead within 1,024 units) only every fourth column across stands, since the exterior's
      terrain would otherwise hold most of the map's probes. Each holds the light a body receives there
      from the class A lights (projection, falloff, stage colours, the surface's N·L taken as 1, times
      `probe_facing` 0.5 unless the light is ambient), seen by four shadow rays from points 12 units around
      it, in 128 = 1.0 like the entity's vertex colour; a probe a switch group reaches lists that layer's
      share. An area without probes keeps the light at its centre as its fallback, one with probes their
      mean. mars_city1: 5,351 probes (263 layer shares; 366 outdoor columns kept, 22,639 left out; 7 areas
      without), the D3WD 66 KB larger, resident with its tables. Format in `assets/world.h` (Probes section).
- [x] Shading by the probes (2026-12-11): each entity's colour block is its ambient light, from the probes
      around the centre of its bounds in its area (`PointInArea`, else the first area it is in), blended
      trilinearly over the corners that have a probe, each with its layers' shares at their levels this
      view; with no corner, the area's nearest probe; in an area without probes, its fallback; in a world
      without probes, 1.0. Debug `ps2_world ambient X Y Z` logs the light at a point (`AMBIENT`), and each
      `MODELS` line counts the entities lit by probes and by fallbacks. `d3wd.World.ambient_light` is the
      host's twin; the retail world gate holds 138 points to it (production.md).
- [x] Eyes, hair and lenses (2026-12-12): a game entity's surface whose material is translucent draws its
      cooked passes after the opaque models, in the world's pass phases (`DrawModelPasses`: each batch again
      per pass of the phase through `model_skin`, depth tested and unwritten, a lit diffuse with the
      entity's ambient block), its state and colour blocks from the GUIs' pool. Eyes deform (`deform
      eyeBall`): the entity mesh cook bakes id's `R_EyeballDeform` at the bind pose (`BakeEyeballDeform`:
      the eye's UVs projected from its origin triangle towards its focus, the two mark triangles dropped,
      28 eye surfaces in mars_city1) and flags the D3SK surface (v2, `kSurfaceEyeball`); the runtime draws
      an eyeball deform only on a flagged surface. An eye stage's texture matrix (`centerScale`, `translate`,
      constant or moving with time) is evaluated per frame and folded into each batch's UV dequantisation:
      `DrawSkinnedBatch` sends the header's second qword again (position scale, UV scale and offset), so a
      matrix that scales both axes alike without turning draws; any other is left out. The `MODELS` line
      counts the surfaces drawn so (`translucent=`). Teeth already drew (alpha-tested diffuse).
- [x] Muzzle flashes (2026-12-12): a translucent material with `deform sprite` or `deform tube` cooks its
      passes flagged for the EE (D3TX v7, `kD3txPassSprite`/`kD3txPassTube`), which area batches never
      draw, and keeps their parm references as `Parm` nodes. Each view, a game entity's such surface is
      skinned on the EE (id's `GetSkinnedDrawVert`, a few quads) and rebuilt as id's `R_AutospriteDeform`
      or `R_TubeDeform` does in the entity's space; each pass whose condition holds for the entity's
      `shaderParms` (a flash's `(time + parm4) * 7 < 1`) becomes a list packet (`WriteListPacket`, UVs
      through the pass's matrix: the strip's frame, `rotate90[parm5]`) that `world_lm` draws in the pass's
      phase under the entity's matrix. 8 KB of packets per drawing context. Debug `ps2_models fire NAME`
      sets an entity's `parm4` as firing does; the characters' walk fires the standing marine's machine gun
      and captures it before and after (`docs/images/game-muzzle-flash-ntsc.png`).
- [x] `test-map-retail-guis` (the 128 MB heap: on 32 MB the debug heap's edge refuses the characters'
      skins late in the session) captures the game's models textured and lit after the walk: the window
      guards from a fixed camera, and the player's view with the flashlight's depth hack; each `MODELS`
      line must count game entities, textured batches and probe-lit entities. Everywhere else the gate's
      reference-held captures run with `ps2_world models off`.
- [x] The characters' walk (2026-12-12, `make test-map-characters-retail`, production.md): on the 128 MB
      heap, a stop in front of each of section 0's 18 shown characters (`ps2_models game` lists them, a
      world trace picks a stop with the character in sight), captured twice 30 frames apart with its pose
      hashed at each: all draw textured, 15 animate (Sarge's held cinematic pose and the two folded
      sentries stand still). It found the characters' textures drawn at their smallest mips: a material's
      LOD comes from its UV density, which the cook measured only on the areas' surfaces and the scene's
      models, so every entity material had the default 0, about six levels too coarse. The cook now
      measures the entity meshes' bind-pose triangles too, a skin's replacement at the density of the
      surfaces it replaces; a material the areas draw keeps their density.
- [x] Faces and hands (2026-12-12): close up they read flat and blurred. Cooking the characters' textures
      at retail size (twice the world's) changed the walk's close-ups little for three to four times the
      texture uploads (NTSC 0.15 to 0.58 MB a frame, PAL 0.37 to 1.0), and pinning every texture to its
      base level (`ps2_world lod base`) changed nothing: the LOD already samples it. What was missing
      was the cavity bake: the cook never found most characters' normal maps (`addnormals` programs,
      named without any `.tga` by id), so heads, hands and clothing had no relief; with them found and the
      bake keeping each texture's mean brightness, fingers, faces and folds show (33 of the 68 character
      materials baked; eyes, teeth, glasses and hair have no normal map or no base pass).

Found on the way (2026-12-12): the PS2's staged startup never registered the `skins` declaration folder
(id's `Init2`), so every skin an entity names was an implicit default that put `_default` on all its
surfaces; production now registers it (sound shaders stay out with `s_noSound`). A game material that
samples an intrinsic (`_white`) with another sampler than the UI's is a game image now, not a fatal
error. The cook's GUI material gathering replaced the world's extra materials (it now adds to them), and
its skin scan kept backslashes in skin names, so no backslash-declared skin ever matched (static models
included). The skins' declarations cost 95 KB at startup and 178 KB after the spawn (debug), so E6b
(2026-12-12) cooks each map's skins into a table of its own instead (`<map>.d3ks`,
`ps2/game/skin_table_format.h`): 45 skins for mars_city1, keeping only the 121 remaps of materials its
meshes draw (64 left out), 6,120 bytes; loaded with the map, freed at its shutdown, read by a tagged
`idDeclSkin::Parse`. Startup is back to its old ledger and the spawn costs 60 KB more than without
skins. The 32 MB debug `test-map-retail` walk still runs out (at the pistol's model declaration after
`give`, 27.3 MB live): its debug runs moved to the 128 MB heap until a memory pass.

- [x] Gibs and the rigid models the game spawns in play (2026-12-14). The mesh walk follows `model_gib`
      (the skeleton a gibbed body draws beside it, `idAFEntity_Gibbable::Present`) and the classes a
      class spawns: `def_projectile*`, `def_drop*` (gib pieces, dropped items and articulated figures),
      `def_debris*` and `def_ejectBrass`. Their mesh models (.lwo, .ase) the map places none of are cooked
      as one-joint skins, every vertex on the joint (`CookEntityMeshes`, `"rigid": true` in the skins
      report): 23 in mars_city1 (the 8 gib pieces, shells, rockets, world weapons, the flashlight), 105 KB.
      `CollectModels` draws a static model whose `.d3sk` exists and that no cooked record draws through
      `model_skin` with an identity joint and the entity's probe light (`RigidModelCooked`, which
      remembers the models it found uncooked). id removes a gibbed body and its pieces 4 seconds after
      the hit; its materials burn them away meanwhile through `parm7` (time of death).
- [x] Dead bodies and gib pieces fade (2026-12-14). id's burn-away stage writes nothing and alpha-tests a
      dissolve image against a rising reference (`if parm7`, `blend gl_zero, gl_one`, `alphaTest 0.05 +
      1.7 * (time - parm7)` on the NPC bodies, `0.2` on the pieces). The GS cannot cut a texture by
      another's alpha, so `DeathFade` evaluates the material's registers with id's `EvaluateRegisters`
      (the entity's parms, its time group's time) and fades the entity by one minus the largest such
      reference: its colour block's alpha, its opaque batches drawn after the alpha phase's passes with
      their material's state and blended tags (`(Cs - Cd) x As + Cd`, depth tested and unwritten), its
      translucent surfaces left out; at zero it draws nothing. A body goes in about half a second,
      showing the skeleton `model_gib` draws with it; the pieces fade until id removes them at 4 seconds.

### E7: memory, cost and the R4 gate


R4's open items (shader-parm colours, the scene's translucent surfaces, the fixtures' entities, the
ledgers and ring peak, the frame log's model columns and the R4 gate) are in [TODO.md](../TODO.md).

## Decisions

- **Skinned batches hold 40 vertices and 16 joints** (E2, 2026-12-10): 4-qword vertex slots, as the VU
  transforms in place, and 3-qword joints leave 85 qwords of entries (113 triangles).

- **Playback keeps the origin in place and loops** (E4, 2026-12-10): `ps2_models play` removes the origin
  joint's translation, as an actor's animator does, and wraps the scene clock by the animation's length.
- **VU0 joint arithmetic** (E4, 2026-12-11): `PS2_D3BFG_VU0_JOINTS` (on; `make VU0_JOINTS=0` for an A/B)
  gives id's SIMD processor VU0 macro-mode joint conversion and chains.
- **Cooked animations** (E4): a translation channel whose 16-bit step would pass 1/16 unit stays a float;
  the tail's checksum is checked only in assertion builds (the head bounds every offset the samplers read,
  so a damaged tail can only bend a pose).

- **A view weapon's depth hack is in its window depth, not its matrix** (E5, 2026-12-11): the clip
  space stays the view's so VU1's |w| clip test keeps everything behind the eye outside.
- **Entities take their ambient light from a cooked probe grid** (E6, 2026-12-11), not from the
  lightmap under their origin as Quake does:
  - **No data on the EE.** The EE no longer holds the lightmap pages (655 KB for mars_city1's 10, past
    the section walk's heap headroom). The streamed copies are in the GS's PSMT8 layout, and the chroma
    is only in the streamed packets' vertex colours.
  - **Grates have no lightmap.** The 204 alpha-tested surfaces are lit per vertex.
  - **The trace fails where monsters are.** A trace down misses flying monsters and jumps, and jumps
    at steps and shadow edges.
  - **The floor isn't the body.** A floor's light, horizontal and with its N·L, is not what lights a
    body 70 units tall.
  - **A texel can't be split by light,** which R5 needs to take out the lights it evaluates per
    vertex.

  Probes measure light where the body is, in colour, anywhere in the area, and blend without jumps;
  layers come with each switch group's contribution per probe. They cost a cook stage, probes placed
  sparsely and dropped in solid space, and they can miss pools of light smaller than the grid.

- **The marine wears Sarge's head** (`heads/sarge/sarge`, 2026-12-10).
- **Release builds strip the CPU skinning path** once the VU1 path is settled (2026-12-10): id's
  `TransformVertsAndTangents` call in `idMD5Mesh::UpdateSurface` and the EE packer of skinned triangles
  compile only into debug and test builds (`#if !defined( ID_PS2 ) || PS2_D3BFG_DEBUG ||
  PS2_D3BFG_TESTS`, tagged), and release forces `r_useGPUSkinning 1`. Debug keeps
  `ps2_models skin cpu` as the reference.
- **Compress at cook time, accepting some precision loss** (2026-12-10): mesh vertices and animations
  are quantized by the cook within the tolerances below, measured by E0's census before E2 and E4
  pick their formats.

## Compression

Every scheme is chosen from E0's census numbers (bytes saved against the error it introduces) and
checked by the scene's captures against the float reference (the error must not show at the scene's
distances). Tolerances to start from: a skinned vertex within 1/8 unit of its float position for a
character at arm's length (the view weapon tighter, 1/32), which is under a pixel at those distances.

- **Mesh vertices** (`.d3sk`): positions as s16 over each batch's bounds (a batch spans a limb, so a
  step is far under a hundredth of a unit) or over the mesh's; UVs as s16 in 1/4096 units; joint slots
  as bytes, weights as id's bytes (they sum to 255 already) and only as many as the vertex's weight
  class needs (a one-weight vertex carries its slot alone); indices as bytes within a batch (a batch
  holds at most 64 vertices); normals and tangents left out until R5 needs them.
- **id's CPU mirror of each mesh.** id keeps every md5 mesh's `idDrawVert`s (32 bytes a vertex) for
  bounds, traces, decals and overlays. Once the VU path draws from the `.d3sk`, measure whether those
  readers can take a compact copy (s16 positions, the joints and weights) as the world's area surfaces
  did, and drop the UVs' halves, normals and tangents the PS2 never reads.
- **Animations** (`.d3an`): each rotating joint's quaternion as its smallest three components at 16
  bits with the largest one's index (E0: x, y and z with w rebuilt lose up to 1.6 degrees where w nears
  zero), each translation as 16 bits over its channel's range (a channel whose step would exceed the
  tolerance keeps its floats), the per-frame bounds as s16: 48 MiB of the campaign's 86 MiB. 12 bits
  and half rate fail the tolerances on most animations (E0's results). idMD5Anim decodes a frame's
  components as it reads them, so the frames-on-first-use LRU keeps working and holds about half
  as many bytes.

## Open questions

- **Probes and R5.** R5 lights an entity per vertex from its four strongest lights, so the ambient
  must then leave those out. Whether the probes keep their strongest lights' contributions apart, so
  R5 can subtract them, and a dominant direction for its shading by normal, is decided with R5. E6's
  format leaves room for both.
- **Normals.** Nothing in R4 shades by normal; the vertex format leaves them out until R5's lights
  need them, which changes the batch layout then.
