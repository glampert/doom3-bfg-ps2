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

## 5. The design: the relit palette in object space, one light transform per batch

A tangent-space palette needs one tangent frame per CLUT. A batch of 40 vertices around an arm spans 90° of
curvature, so its lighting would come out faceted. An object-space palette bakes each texel's true direction,
with the mesh's shape and the detail together. One light direction then lights the whole batch exactly, but
for skinning. The mirroring found in section 4 is handled per batch.

### 5.1 Cook (per bumped material, over every mesh in the map's cook that draws it)

1. **Decode the normal map.** The cook decodes it already for `BakeCavity`. Use it at the diffuse's cooked
   size.
2. **Object-space normals.** Rasterise each triangle in UV space. Turn each texel's tangent-space normal into
   object space through the triangle's bind-pose tangent frame, interpolated from the mesh's vertex normals,
   tangents and bitangent signs.
3. **A reference per texel.** The first claimant fills each texel, in the order of the largest batches first.
4. **A transform per batch.** Every D3SK batch gets an orthogonal `M_b` (a Kabsch fit, reflections allowed)
   that maps its own normals at its texels onto the reference's.
   - This covers mirrored halves (a reflection), repeated parts (a rotation) and other meshes' bind poses
     sharing the texture.
   - The batch's fit residual (mean and worst angle) goes in the report.
5. **The palette.** k-means with 256 entries over the reference normals, weighted by texel. Each entry keeps:
   - its unit normal (s8 x 3);
   - the mean of its texels' cavity factor (the `BakeCavity` term, u8);
   - its texel count.
6. **The index texture.** PSMT8 with mips. Each mip texel is the entry nearest the renormalised average of the
   normals below it. The file holds no CLUT.
7. **Formats:**
   - **D3TX v11:** a pack flag for index textures and a table of their palettes, 1 KB each.
   - **D3SK v4:** `BatchRecord.pad` holds the batch's light joint (the palette slot with the largest weight
     sum) and its `M_b` (an index into a new section of 3 x 3 matrices). An unbumped batch holds 0xFF.
8. **The job:** a `bump` list of materials in `config/world_<map>.json` (the view weapons, `arm2`, then the
   characters).

### 5.2 Run time

- **The cvar:** `ps2_bump`. 0 is off, 1 the view weapon, 2 the view weapon and the N nearest characters (N
  first 4, as the planar shadows).
- **The light, per bumped batch:** `L_ref = M_b · R_jointᵀ · R_entityᵀ · L`.
  - `L` is `lean`'s unit direction.
  - `R_joint` is the rotation of the light joint's skinning matrix this frame.
  - `R_entity` is the entity's axis.
- **The CLUT:** for entry `i`, `alpha_i = 128 · shade(n_i · L_ref) / cavity_i`, capped at 255.
  - `shade(x) = (1 − s) + s · k · max(x, 0)`, where `s = |lean|`.
  - `k` makes the material's texel-weighted mean shade 1, so a model keeps today's mean brightness under its
    flat ambient. `k` is capped against degenerate lights.
  - Dividing by the cavity factor undoes the bake in the diffuse. One diffuse then serves both bumped and
    unbumped draws.
  - RGB is 0x80, and the CSM1 order applies.
  - Batches with the same material, light joint and `M_b` share a CLUT within a frame.
- **The ring:** each drawing context has a ring of CLUT slots, 32 slots or 32 KB in the texture range at first.
  A model's CLUTs go up in one upload before its bump passes, behind one FLUSH.
- **The bump phase:** after the models' opaque batches and before the layer phase.
  - `gs::SetPassBlend(Multiply)`, alpha writes masked.
  - Each bumped batch draws again through `DrawSkinnedBatch`, with the unlit 0x80 colour block.
  - Its state block holds:
    - TEX0: the index texture, PSMT8, CBP its slot, CLD 1, TCC 1, MODULATE;
    - TEX1: bilinear, with the diffuse's `K` moved by the two textures' size ratio;
    - CLAMP.
  - The view weapon's depth squeeze applies, as in its first pass (`UseMatrix`).
  - The projector phases still add the flashlight afterwards, unbumped.
- **The residency plan:** it takes the index textures where the bump phase draws them. Keep a new draw path's
  plan in step with its draw.
- **Stats:**
  - the `MODELS` line gains `bump_batches=` and `bump_cluts=`;
  - the frame log gains the CLUT builds' EE time and the uploaded qwords.

### 5.3 Costs to measure

| Cost | Estimate |
| --- | --- |
| VU1 | One more skinning run per bumped batch: the pistol's 42 bumped batches, about 1,300 vertices at 49 cycles each, about 0.2 ms |
| EE | 256 entries per CLUT, at most one per batch, fewer when shared; worth moving to VU0 macro mode if C is slow |
| GS | One more pass over the model's pixels; 1 KB per CLUT through the chain |
| VRAM | The index texture, about twice a PSMT4 diffuse (the pistol's about 23 KB with mips, `arm2` about 88 KB); 32 KB of CLUT slots per context |
| EE memory | 1 KB per bumped material's palette; a few matrices per skin |

### 5.4 Known limits

- **One light direction per batch.** A batch blending several joints (fingers, elbows) takes its light joint's
  rotation. Step BM0 measures the error over the weapons' animations.
- **Quantisation.** An object-space palette spreads its 256 entries over every direction the material faces, so
  detail on smooth curves quantises more than a tangent-space palette's would. Step BM0 measures it.
- **One light.** The probes' dominant direction only. The flashlight's projector pass stays flat, and the light
  colour stays the colour block's.
- **No bumped highlights** until BM5.

## 6. Not chosen: DOT3 on the GS

DOT3 is more correct on skinned and curved meshes, but it needs things this renderer does not have room for:

- VU1 code for a tangent frame per vertex, with 66 instructions free;
- larger vertices, so smaller batches;
- a 32-bit dot-product buffer, in a VRAM arena that is already full;
- page-by-page channel shuffles.

Revisit it if BM0's numbers fail: batch fit residuals or light-joint errors that show on bending skin, or
quantisation banding on curved surfaces. Its two-pass form would be the first try, with the dot product kept
in the frame's alpha for one light, as the paper allows.

## 7. Steps

Each step is asked for separately.

| Step | Work | Acceptance |
| --- | --- | --- |
| BM0 | A host preview script over the pistol, `arm2`, the machine gun and one character's head and body: the palette's angular error (mean, 99th percentile), the batch fit residuals, the light joint against the true blend over the idle and fire animations; per-texel reference against palette renders under several lights | Numbers and images here; go or no-go for the palette (no-go means DOT3) |
| BM1 | The cook: index textures, palettes, D3SK v4, D3TX v11, the job's `bump` list, report entries; `d3sk.py` and the D3TX readers; host tests | `world-cook` on mars_city1, `test-host`, the script tests |
| BM2 | Run time for the view weapon: `ps2_bump`, the CLUT builder and ring, the bump phase, the plan, stats | PCSX2 captures with bump on and off, pistol and machine gun; `test-models-retail` and `test-map-characters-retail` pass; a hands-on session |
| BM3 | Profile: PCSX2 instruction counts, then a console frame log | Choose N, the CLUT sharing and the ring size |
| BM4 | The N nearest characters (heads and bodies), their index textures streamed like the D3TX's | A characters gate capture, the memory ledger |
| BM5 (optional) | Highlights: k-means over normal and specular luminance together, CLUT RGB as `(N·H)^p` times the entry's specular, an add pass with the batch's half vector | Captures |

## 8. Decisions to confirm

- The first bumped materials: the view pistol, machine gun and `arm2`.
- `ps2_bump` defaults to 1 in debug while BM2 is tested.
- The bake stays in the diffuse, divided out per palette entry, rather than a second unbaked diffuse.
