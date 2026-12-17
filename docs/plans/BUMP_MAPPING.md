# Bump mapping for weapons and characters

This plan covers bump-mapped weapons and characters. It covers:

- what the PS2 draws on models today;
- the two PS2 techniques surveyed, and how each fits this renderer;
- the chosen design;
- the steps toward it.

It takes over the "Stretch" of [RENDERING_ARCHITECTURE.md](RENDERING_ARCHITECTURE.md) 10.2 and the R5 spike.
The first target is the view weapon. The N nearest characters follow once a proof of concept has been
profiled.

## 1. What the PS2 draws today

- **Models have no normals.** A D3SK vertex is four qwords: position, UV with weights, joints and colour.
  `model_skin.vusl` computes no lighting.
- **The light is flat.** Each entity draws its diffuse times one colour block, its ambient light from the
  D3WD's probes (`world::AmbientLight`).
- **The only surface detail is baked.** The cook's `BakeCavity` (texture_pack.cpp) shades the diffuse with
  the normal map under one fixed key light, `(0.3, 0.3, 0.9)`. The shading never follows the room's light.
  Without a light direction, curved shapes read as flat.
- **id's materials have the data.** Each weapon and character material has a tangent-space normal map
  (`addnormals( *_local.tga, heightmap( *_h.tga, N ) )`) and a specular map. The binary md5 meshes carry a
  normal and tangent per vertex.

## 2. The two techniques surveyed

### 2.1 The relit palette (maxsdk `examples/bump`)

<https://github.com/ps2max32/maxsdk/tree/master/examples/bump>

**Cook:**
- The normal map becomes an 8-bit indexed texture (PSMT8).
- Its 256 indices name k-means normals in tangent space.

**Each frame, on the EE:**
- The EE evaluates the light at the 256 normals of each visible face.
- It writes them into that face's CLUT, in CSM1 order: alpha is the diffuse light (with an ambient and fill
  term), and RGB is a Blinn highlight `(N·H)^p`.
- It uploads 1 KB per face.

**Three passes:**

| Pass | Texture | Blend |
| --- | --- | --- |
| Albedo | The colour map | None |
| Light | The index texture | `Cd x As` (ALPHA `(Cd - 0) x As + 0`) |
| Highlight | The index texture | `Cs + Cd` |

**How it fits here:**
- The GS filters the colours after the CLUT lookup, so bilinear filtering blends the lit values, not the
  indices.
- There is no VU work, and every blend is one this renderer already uses (section 3).
- It is exact for one light direction in one tangent frame per CLUT. The sample's cube faces are flat.

### 2.2 DOT3 on the GS (Mikkelsen, "DOT3 Normal Mapping on the PS2", IO Interactive, 2004)

**Inputs:**
- VU1 gives each vertex its light direction in tangent space, as vertex colours. The four-pass variant
  delivers it as sphere-map UVs, normalised per pixel by a 64 x 64 sphere map.

**Signed products:**
- Products are formed in a 32-bit dot-product buffer, with colour clamp off.
- The palettes hold the normal map's positive and negative halves (two passes), or one palette per axis with
  the channel masked (four passes).

**Summing R + G + B:**
- The buffer is read back as 8-bit textures through swizzled sprites, page by page (Breugelmans' channel
  shifting).
- An intensity palette turns the sum into light. That light is added to a light buffer, which multiplies the
  diffuse.

**How it fits here:**
- It is correct on curved, mirrored and skinned meshes, since the light varies per vertex in each vertex's own
  tangent frame. It supports point and spot lights and normalised highlights.
- Its costs here:
  - **VU1 code:** VU1 would skin and transform a tangent frame per vertex. The swap region has 66
    instructions free (vu-microprograms.md).
  - **Vertex size:** a vertex grows from 4 qwords to 5 or 6, so fewer vertices fit a batch.
  - **VRAM:** a 32-bit buffer over the model's screen rectangle. The texture arena is full on PAL already.
  - **Passes:** about three screen passes per light for the channel sums, besides the geometry passes.

## 3. What this renderer has to build on

- **`PassBlend::Multiply`:** `(Cd - 0) x As + 0`, with the texture's alpha through TCC 1 and MODULATE at vertex
  alpha 0x80 (gs.cpp). This is the palette's light pass.
- **Per-frame CLUT rewrites:**
  - the layers' ramps (`WriteLayerClut` and `UploadImage`, world.cpp);
  - CLD 1 on every textured TEX0, so a CLUT loads with the TEX0 that names it;
  - an upload after a FLUSH, which lands after every earlier draw that read the block.
- **Redrawn skinned batches:** the death fade draws a model's batches again in a blended phase. It uses another
  state block through `DisplayList::DrawSkinnedBatch` (world.cpp). The projector mode and the planar shadows do
  the same. The vertices are the same, so GEQUAL lands each pass exactly on the first.
- **A light direction per entity:** `Ambient.lean` (D3WD v11) is the static lights' dominant direction times how
  much they agree (0 to 1). It is interpolated over the probes like the colour.
- **The joints on the EE:** the EE holds each draw's joints (`draw.joints`, id's `idJointMat` rows) before
  unpacking its palette.

## 4. The survey's measurements

**Mirrored and shared UVs.** A scratch survey rasterised each mesh's triangles in UV space at 256 x 256.

| Mesh and material | Mirrored triangles | Conflicting texels |
| --- | --- | --- |
| View pistol, `pistol` | 42% | 39% |
| View pistol, `arm2` (two arms) | 50% | 93% |
| View machine gun, `machinegun` | 37% | 50% |
| View machine gun, `arm2` | 50% | 73% |
| View shotgun, `arm2` (one arm) | 0% | 0% |
| Fists, `fist` | 50% | 80% |
| View flashlight, `flashlight2` | 31% | 2% |

- A mirrored triangle has a negative UV area.
- A conflicting texel is one where the triangles that cover it face more than 30° apart in object space.

**What this means.** Mirrored halves and repeated parts share texels, so one object-space normal texture per
mesh cannot be baked as is. `arm2` is drawn by every view weapon, each mesh with its own bind pose.

**Cooked sizes today (mars_city1's D3TX):**

| Diffuse | Format | Blocks | Size |
| --- | --- | --- | --- |
| Pistol | PSMT4 | 45 | 11.5 KB |
| `arm2` | PSMT4 | 173 | 44 KB |
| Machine gun | PSMT8 | 346 | 88 KB |

The view pistol draws 44 skinned batches (1,312 vertices, 2,024 triangles): 18 of the gun's, 24 of the arms',
and the two muzzle flashes.

## 5. BM0: the preview's measurements (2026-12-17)

`src/tools/scripts/bump_preview.py` builds on the host what the cook would, for:

- the view pistol and machine gun, `arm2` included;
- the scientist head `h1`;
- the player body `spplayer`.

It reads the retail data and mars_city1's cook. Then it measures the errors and renders each mesh posed (about
20 s; `--images DIR` writes the renders, `--json FILE` the numbers).

**Each render shows six panels:**

| | Left | Middle | Right |
| --- | --- | --- | --- |
| Top row | Today: flat ambient over the cavity bake | The palette, filtered as the GS filters it | The exact per-texel normal map |
| Bottom row | The palette's normal error (grey 0°, red 30° and up) | The palette's light alone | The exact light alone |

The weapons and the body are posed halfway through their fire and crouch-walk animations.

![Pistol](../images/bump-bm0-pistol.png)
![Machine gun](../images/bump-bm0-machinegun.png)
![Scientist head h1](../images/bump-bm0-h1.png)
![Player body spplayer](../images/bump-bm0-spplayer.png)

### 5.1 What the first design missed, and the fixes

1. **Fits alone fail on the arms.** The two arms' bind poses are not mirror images, so a rigid fit across a
   bending batch left a mean error of 17° and a 99th percentile of 82°. A fitted transform chained through
   other fits as well.
   - **Fix:** layers. A batch whose fit's 90th percentile is over 10° goes to the next layer where it fits, or a
     new one.
   - A layer is another index texture over the same palette.
   - Most materials need 1–2 layers. `arm2` needs 3 for the pistol alone, and 4 shared by the pistol and the
     machine gun.
2. **Batches holding both mirrored halves.** Where the halves meet (a face's nose and forehead), one batch held
   both. Texels can hold only one side's normals, so the other side was lit mirrored.
   - **Fix:** the cook splits a bumped batch by bitangent sign, 2–8 extra batches per material.
3. **Texels no triangle covers.** Around the eyes, the UVs are squeezed under a texel.
   - **Fix:** a batch also claims a one-texel border that nothing else covers.
4. **Banding.** 256 entries over every direction the mesh faces left visible steps on smooth curves.
   - **Fix:** error-diffused indices (Floyd–Steinberg). The GS's bilinear filter averages the lit values after
     the lookup, so the steps blend.
   - Each texel's error rises by about one degree, and the renders come out smooth.
5. **The cavity bake cannot be divided out per entry.** The bake depends on the tangent-space normal, but an
   entry groups texels by their object-space normal, across tangent frames. Some regions came out darker.
   Clustering the cavity with the normal halved the error, but didn't remove it.
   - **Fix:** a bumped material's diffuse is cooked without the bake, and the palette carries all the shading.
6. **A known artifact:** where two UV islands touch, a pixel at the edge can read the other island's texel. This
   shows as a one-texel line, as on the head's cheek.

### 5.2 Numbers, with the fixes

**Per material.** Errors are angles between normals.

- **Fit residual:** where a batch's normals land on what its layer had claimed.
- **Palette:** a claimed normal against its dithered entry.
- **Tangent-space palette:** what the sample's palette would make of the same texels, for comparison.
- **Texel error:** both of the above together, per texel.

| Material | Size | Meshes | Layers (VRAM) | Batches (split, reflected) | Fit residual mean / p99 | Palette mean / p99 | Tangent-space palette mean / p99 | Texel error mean / p99 / max |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| `models/characters/male_npc/marine/marine2` | 256 x 256 | spplayer | 1 (85 KB) | 7 (2, 4) | 1.5° / 11.1° | 4.3° / 12.3° | 1.8° / 4.2° | 4.5° / 14.8° / 38° |
| `models/characters/male_npc/soldier/soldier` | 256 x 256 | spplayer | 2 (170 KB) | 28 (4, 15) | 0.8° / 9.1° | 5.1° / 11.8° | 2.2° / 5.3° | 5.2° / 12.4° / 75° |
| `models/characters/player/arm2` | 256 x 256 | machinegun, pistol | 4 (320 KB) | 49 (4, 13) | 3.0° / 15.1° | 5.2° / 12.4° | 1.2° / 3.2° | 5.5° / 14.7° / 110° |
| `models/characters/player/body` | 256 x 256 | spplayer | 2 (170 KB) | 54 (8, 28) | 0.6° / 5.3° | 5.1° / 11.6° | 2.1° / 5.1° | 5.2° / 11.9° / 70° |
| `models/characters/scientist/head01/scihead01` | 256 x 256 | h1 | 1 (85 KB) | 8 (2, 6) | 0.3° / 2.1° | 4.4° / 12.9° | 1.3° / 3.8° | 4.3° / 12.8° / 42° |
| `models/weapons/machinegun/machinegun` | 256 x 256 | machinegun | 2 (170 KB) | 18 (7, 5) | 1.9° / 27.3° | 3.5° / 11.3° | 1.9° / 5.4° | 3.6° / 12.1° / 47° |
| `models/weapons/pistol/pistol` | 128 x 128 | pistol | 2 (32 KB) | 18 (7, 10) | 0.3° / 3.6° | 3.7° / 10.7° | 2.0° / 5.4° | 3.6° / 10.8° / 17° |

**Over the animations**, each bumped vertex's normal turned by one rotation for its batch, against id's
blended skinning:

- **Light joint:** the batch's main joint, as designed.
- **Batch average:** the batch's blended rotations averaged, for the same EE cost.
- **Cut by joint:** the cook cutting batches so that each holds one joint's triangles.

| Mesh | Anim | Light joint: mean / p99 / max | Batch average: mean / p99 / max | Cut by joint: mean / p99 / max |
| --- | --- | --- | --- | --- |
| pistol | idle | 0.1° / 1.9° / 4° | 0.1° / 1.2° / 3° | 0.0° / 0.8° / 4° |
| pistol | fire1 | 1.6° / 28.3° / 50° | 1.4° / 16.7° / 34° | 0.6° / 13.6° / 37° |
| machinegun | idle | 0.0° / 0.2° / 1° | 0.0° / 0.1° / 1° | 0.0° / 0.1° / 0° |
| machinegun | fire4 | 0.0° / 0.8° / 2° | 0.0° / 0.5° / 2° | 0.0° / 0.4° / 1° |
| spplayer | jog | 13.3° / 87.1° / 156° | 11.7° / 64.6° / 122° | 5.4° / 48.1° / 106° |
| spplayer | crouch_walk | 19.4° / 123.1° / 176° | 16.8° / 95.1° / 179° | 8.0° / 56.9° / 117° |

| Mesh | Bumped batches today | Cut by joint (estimate) |
| --- | --- | --- |
| pistol | 42 | 61 |
| machinegun | 43 | 64 |
| h1 | 8 | 25 |
| spplayer | 89 | 131 |

**Index-texture VRAM** (PSMT8 with mips, layers past the first trimmed to the page rows they use):

| Drawn | VRAM |
| --- | --- |
| View pistol | 266 KB (pistol 32 KB, `arm2` 234 KB) |
| View machine gun | 340 KB (machine gun 170 KB, `arm2` 170 KB) |
| `spplayer` body with the `h1` head | 510 KB |

### 5.3 Verdict

- **View weapons: go.**
  - Each texel is within 3.5–5.5° on average.
  - The animations turn the normals by 1.6° at most on average. The fire animations' fingers reach 28–50° on a
    few vertices.
  - The cost is VRAM, 266–340 KB a weapon. The levers:
    - no mips for the view weapon, which is always near (−25%);
    - index textures at half the diffuse's size where the detail allows (−75%).
- **Characters: not yet.**
  - Deep bends defeat one rotation per batch: 13–19° on average, 87–123° at the 99th percentile in a jog and a
    crouch walk.
  - Batches cut by joint halve that (5–8°, still 48–57° at the 99th percentile), for 1.5 times the batches (3
    times on a head).
  - The index textures take about 0.5 MB per character type.
  - Decide at BM3: half-size index textures and joint-cut batches, or DOT3 for the characters alone (section 7).
- **The weapons do not need DOT3.**

## 6. The design: the relit palette in object space, one light transform per batch

A tangent-space palette needs one tangent frame per CLUT. A batch of 40 vertices around an arm spans 90° of
curvature, so its lighting would come out faceted. An object-space palette bakes each texel's true direction,
with the mesh's shape and the detail together. One light direction then lights the whole batch exactly, but
for skinning. The mirroring found in section 4 is handled per batch and by layers (section 5.1).

### 6.1 Cook (per bumped material, over every mesh in the map's cook that draws it)

1. **Decode the normal map.** The cook decodes it already for `BakeCavity`. Use it at the diffuse's cooked
   size.
2. **Object-space normals.** Rasterise each triangle in UV space. Turn each texel's tangent-space normal into
   object space through the triangle's bind-pose tangent frame, interpolated from the mesh's vertex normals,
   tangents and bitangent signs.
3. **Split by sign.** The batcher splits a bumped batch whose triangles hold both bitangent signs.
4. **Layers and a transform per batch.** The largest batches go first. Each batch takes the first layer
   where an orthogonal `M_b` (a Kabsch fit, reflections allowed) maps its normals onto what the layer has
   claimed, within 10° at the 90th percentile. The identity is tried first, since neighbours share seam texels.
   Failing every layer, the batch opens a new one. It then claims the layer's free texels.
   - This covers mirrored halves (a reflection), repeated parts (a rotation) and other meshes' bind poses
     sharing the texture.
   - The batch's fit residual and its layer go in the report.
5. **The border.** After every batch is placed, each batch claims the free texels within one texel of its
   triangles.
6. **The palette.** Spherical k-means with 256 entries over all layers' claimed normals, stored as s8 x 3.
7. **The index textures.** One PSMT8 per layer, with indices diffused Floyd–Steinberg over each layer's claimed
   texels. Layers past the first are trimmed to the page rows they use. Mips hold the entry nearest each
   level's renormalised average, with no mips for the view weapons. The files hold no CLUT.
8. **The diffuse.** A bumped material's diffuse is cooked without the cavity bake.
9. **Formats:**
   - **D3TX v11:** a pack flag for index textures and a table of their palettes, 1 KB each.
   - **D3SK v4:** `BatchRecord.pad` holds the batch's light joint (the palette slot with the largest weight
     sum) and its fit (an index into a new section of 3 x 3 matrices, each with its layer). An unbumped batch
     holds 0xFF.
10. **The job:** a `bump` list of materials in `config/world_<map>.json` (the view weapons, `arm2`, then the
   characters).

### 6.1.1 As built (BM1, 2026-12-17)

- **The job:** `bump` in the world job, with `meshes` and `materials`, lowercase, and `mips` (false).
  - A surface is bumped when both lists name it.
  - mars_city1's job names the view pistol and machine gun, with `pistol`, `machinegun` and `arm2`.
  - `material_settings` (2026-12-17) gives a listed material its own bake: `dither` (true; false gives each texel
    its nearest entry) and `strength` (1; scales the normals' slopes before the palette, 0 flat). `arm2` takes
    `dither: false, strength: 0.5`, an attempt at the dotted hands below; the skins report records both.
- **The bake:** `src/tools/assets/bump.{h,cpp}` (`BakeBump`), called by `CookSkin` for each bumped surface.
  - Its numbers agree with `bump_preview.py`'s within a tenth of a degree on the weapons.
- **Batching:** a bumped surface's triangles are batched one bitangent sign at a time (`PlanBatches`, `skin.cpp`).
  The view pistol goes from 44 batches to 45, the machine gun from 48 to 49.
- **D3SK v4** (`skin_format.h`): three sections more:
  - bump surfaces: the surface, its first fit, its layers, and the index textures' size;
  - fits: a 3 x 3 orthogonal matrix and a layer, one per batch;
  - palettes: 256 s8 normals.

  A bumped batch's `pad` holds `kBatchBumped` and its light slot, and the surface carries `kSurfaceBumped`.
- **D3TX v11** (`texture_pack.h`, `texture_format.h`):
  - The header grows to 56 bytes, with a bump count.
  - Each bump record holds the mesh name's FNV-1a, the surface, the first index texture and the layers,
    ascending.
  - An index texture is flagged `kD3txFlagBumpIndex`: PSMT8, its own CLUT a flat light, named by no material,
    pass or sky.
- **The diffuse:** a bumped surface's material is cooked without the cavity bake (`arm2` with it, so every view
  weapon's arms lose the bake, bumped or not).
- **Reports:**
  - the skins report gives each bumped surface's size, layers, batches, reflections and errors;
  - the textures report lists the bump records and `bump_vram_bytes`.
- **mars_city1:**

  | Surface | Batches | Layers | Index textures |
  | --- | --- | --- | --- |
  | Pistol | 18 | 2 | 34 KB |
  | Machine gun | 19 | 2 | 133 KB |
  | `arm2` | 25 per weapon | 3 | 200 KB per weapon |

  With no mips, the view pistol takes 234 KB and the machine gun 333 KB. The D3TX grows by 582 KB, all of it
  streamed.

### 6.2 Run time

- **The cvar:** `ps2_bump`. 0 is off, 1 the view weapon, 2 the view weapon and the N nearest characters (N
  first 4, as the planar shadows).
- **The light, per bumped batch:** `L_ref = M_b · R_jointᵀ · R_entityᵀ · L`.
  - `L` is `lean`'s unit direction.
  - `R_joint` is the rotation of the light joint's skinning matrix this frame.
  - `R_entity` is the entity's axis.
- **The CLUT:** for entry `i`, `alpha_i = 128 · shade(n_i · L_ref)`, capped at 255.
  - `shade(x) = (1 − s) + s · k · max(x, 0)`, where `s = |lean|`.
  - `k` makes the material's texel-weighted mean shade 1, so a model keeps today's mean brightness under its
    flat ambient. `k` is capped against degenerate lights.
  - The diffuse holds no bake, so the palette carries all the shading. The same material drawn unbumped
    (`ps2_bump` 0, or a character past the N nearest) loses the bake's detail.
  - RGB is 0x80, and the CSM1 order applies.
  - Batches with the same material, light joint and `M_b` share a CLUT within a frame.
- **The ring:** each drawing context has a ring of CLUT slots, 32 slots or 32 KB in the texture range at first.
  A model's CLUTs go up in one upload before its bump passes, behind one FLUSH.
- **The bump phase:** after the models' opaque batches and before the layer phase.
  - `gs::SetPassBlend(Multiply)`, alpha writes masked.
  - Each bumped batch draws again through `DrawSkinnedBatch`, with the unlit 0x80 colour block.
  - Its state block holds:
    - TEX0: the batch's layer's index texture, PSMT8, CBP its slot, CLD 1, TCC 1, MODULATE;
    - TEX1: bilinear, with the diffuse's `K` moved by the two textures' size ratio;
    - CLAMP.
  - The view weapon's depth squeeze applies, as in its first pass (`UseMatrix`).
  - The projector phases still add the flashlight afterwards, unbumped.
- **The residency plan:** it takes the index textures where the bump phase draws them. Keep a new draw path's
  plan in step with its draw.
- **Stats:**
  - the `MODELS` line gains `bump_batches=` and `bump_cluts=`;
  - the frame log gains the CLUT builds' EE time and the uploaded qwords.

### 6.2.1 As built (BM2, 2026-12-17)

- **The cvar:** `ps2_bump`: 1 in debug builds, 0 in release until BM3. 2 is not built yet and draws as 1.
- **Listing** (`AddSkinnedSurface`, `world_models.cpp`):
  - A view weapon's surface (`weaponDepthHack`, not in a subview) takes its bump record when its skin has one
    and the D3TX holds its index textures (`BumpTextures`: the mesh name's FNV-1a, the surface, the same layer
    count).
  - Each batch keeps its fit, its layer's texture and the palette.
  - The entity's light is the probes' `lean` in its axes, or from straight above under 0.05. It gets strength
    `s = 0.35 + 0.5 x |lean|` (`SetModelBumpLight`).
- **The phase** (`DrawBumps`, `world.cpp`), after `DrawModels`:
  - Each bumped batch builds its CLUT (`WriteBumpClut`, `world_batch.cpp`: the light through its light joint's
    rotation and its fit, `alpha = 128 x ((1 - s) + 2 s max(n.L, 0))`, capped at 255, CSM1 order).
  - The CLUT goes up over its layer texture's own CLUT (`BumpClut`).
  - The batch draws again through `model_skin` with `BumpState` (TCC RGBA, MODULATE, CLD 1, the diffuse's
    LOD) and a constant 0x80 colour block.
  - The blend is `PassBlend::MultiplyColor`: `Cd x As` with the frame's alpha masked.
  - The CLUTs are 64 per drawing context, uploads the DMA reads in place (`BumpClutBuffer`, 141 KB, allocated
    at first use and freed with the models' store).
  - The index textures are planned after the models' batches (`PlanBumpBatch`).
- **Found on the way:**
  - With the frame's alpha written, the gun's ammo GUI (drawn later, reading the frame's alpha) changed colour.
  - On PCSX2's hardware renderer the whole frame also darkened by 20–30 %. The software renderer showed only
    the gun changing.
  - Keeping the alpha fixed both.
- **Seen** (PCSX2, debug 128 MB, the restroom: machine gun, then pistol, each with `ps2_bump` 0 then 1):
  - only the weapon's pixels change (14,857 and 11,871);
  - 43–44 batches are relit a frame.
  - `docs/images/renderer-bump-view-weapons-ntsc.png`.

### 6.3 Costs to measure

| Cost | Estimate |
| --- | --- |
| VU1 | One more skinning run per bumped batch: the pistol's 42 bumped batches, about 1,300 vertices at 49 cycles each, about 0.2 ms |
| EE | 256 entries per CLUT, at most one per batch, fewer when shared; worth moving to VU0 macro mode if C is slow |
| GS | One more pass over the model's pixels; 1 KB per CLUT through the chain |
| VRAM | Measured (section 5.2): 266 KB for the view pistol's index textures, 340 KB for the machine gun's, with mips; 32 KB of CLUT slots per context |
| EE memory | 1 KB per bumped material's palette; a few matrices per skin |

### 6.4 Known limits

- **One light direction per batch.** A batch blending several joints takes its light joint's rotation. That is
  fine for the weapons, and wrong at characters' deep bends (section 5.3).
- **Quantisation.** An object-space palette spreads its 256 entries over every direction the material faces:
  3.5–5° per texel against a tangent-space palette's 1–2°. The dithering hides the steps.
- **Seams.** A one-texel line where two UV islands touch.
- **One light.** The probes' dominant direction only. The flashlight's projector pass stays flat, and the light
  colour stays the colour block's.
- **No bumped highlights** until BM5.
- **The hands look dotted up close** (2026-12-17, open): the view arms (`arm2`, 256 x 256 from a 512 x 1024
  source) show a dotted pattern in the reload animation. Neither dithering (off for `arm2`, half strength) nor the
  normal map's sampling (the cooked grid's neighbours differ by 2.5° on average, point sampling against a box
  filter by 0.5°) explains it. Left to check: texels lit through another batch's fit (1 % of the arm's texels err
  by more than 9°, the worst by 65°) and the arm's 16-colour diffuse without its cavity bake. `ps2_bump 0` against
  1 in the reload tells them apart. Fixes then: a palette per layer and a stricter fit limit, or a PSMT8 diffuse
  for the arm; else the arm leaves the job's materials.

## 7. Not chosen: DOT3 on the GS

DOT3 is more correct on skinned and curved meshes, but it needs things this renderer does not have room for:

- VU1 code for a tangent frame per vertex, with 66 instructions free;
- larger vertices, so smaller batches;
- a 32-bit dot-product buffer, in a VRAM arena that is already full;
- page-by-page channel shuffles.

BM0 found the palette good enough for the view weapons. Characters' deep bends are where DOT3's per-vertex
light would win (section 5.3), so revisit it for the characters at BM3. Its two-pass form would be the first
try, with the dot product kept in the frame's alpha for one light, as the paper allows.

## 8. Steps

Each step is asked for separately.

| Step | Work | Acceptance |
| --- | --- | --- |
| BM0 (done, 2026-12-17) | `bump_preview.py` over the pistol, the machine gun, `arm2`, a head and a body: fits, palette, animation errors, renders | Section 5: go for the view weapons; characters decided at BM3 |
| BM1 (done, 2026-12-17) | The cook: split by sign, layered fits, the border, the dithered index textures, palettes, the unbaked diffuse, D3SK v4, D3TX v11, the job's `bump` list, report entries; `d3sk.py` and both formats' readers; host tests | Section 6.1.1 |
| BM2 (done, 2026-12-17) | Run time for the view weapon: `ps2_bump`, the CLUT builder and buffers, the bump phase, the plan, stats | Section 6.2.1; a hands-on session |
| BM3 | Profile: PCSX2 instruction counts, then a console frame log | Choose N, the CLUT sharing and the ring size |
| BM4 | The N nearest characters (heads and bodies), batches cut by joint, their index textures streamed like the D3TX's, or DOT3 for them | A characters gate capture, the memory ledger |
| BM5 (optional) | Highlights: k-means over normal and specular luminance together, CLUT RGB as `(N·H)^p` times the entry's specular, an add pass with the batch's half vector | Captures |

## 9. Decisions to confirm

- The first bumped materials: the view pistol, machine gun and `arm2`.
- `ps2_bump` defaults to 1 in debug while BM2 is tested.
- A bumped material's diffuse is cooked without the cavity bake (section 5.1). The view weapons then draw
  without the bake when `ps2_bump` is 0.
- The view weapons' index textures have no mips. The half-size index textures are tried at BM2 if VRAM is
  short.
