# Character shadows: blob first, then planar and stencil-like

The plan for shadows under characters: what id draws, what the PS2 has to build on, the blob shadow that
comes first, and the rungs after it. It details rung L0 of
[RENDERING_ARCHITECTURE.md](RENDERING_ARCHITECTURE.md) 9.3 (planar and blob shadows); L1 (the flashlight's
projected shadow) and L2 (the counting stencil, 9.2 and 9.4) stay as planned there.

## 1. What id draws, and what the PS2 draws today

- **id:** every shadow is a stencil volume, per light. Animated models get a volume each frame from their
  silhouette edges; static ones have precomputed volumes. There is no blob or contact shadow anywhere in BFG.
- **The PS2 today:** the static world's shadows are baked into the lightmaps, grates included. Characters cast
  nothing, so they look pasted onto the floor, most of all in lit rooms (the mess hall, the start room).
  Binary models load without silhouette edges, and VU1's program memory has 66 instructions free, so volumes
  are a large job (L2).

## 2. What the PS2 has to build on

- **Every character in a view** passes through `world::CollectModels`: its render entity's origin (the feet,
  for id's actors), axis and bounds, and whether it is the view weapon (`weaponDepthHack`) or fading out
  (`parm7`). The characters' walk passes 18 of them in section 0.
- **The floor under a character:** the origin's height for a standing actor. `idRenderWorld::FastWorldTrace`
  traces the cooked world's CPU copy for the floor's height and slope (the areas' triangles, not the moved
  entities').
- **A darken blend** (`Cd - Cd x As`, D3TX v9, the decals') that fades back to the floor as the alpha goes to
  zero, and **EE-built list packets** drawn in the pass phases under a depth nudge (`kDecalDepthBias`): a decal
  is exactly a quad on a surface with a darken pass.
- **No blob image in id's data.** The soft round light image (`lights/round`, 128 x 128, already in mars_city1's
  cook as a light's) has the right shape.

## 3. The blob shadow (SH1)

A dark, soft disc on the floor under each character, drawn as a decal-like quad.

1. **Cook.** The world cook adds a material of its own, `_ps2/blobShadow`, with one darken pass. Its texture
   is a 32 x 32 radial falloff the cook generates (an alpha falling from about 0.55 in the middle to 0 at the
   rim, on a smooth curve), about 1 KB of VRAM, cooked in every map whose job has characters. Generating it
   keeps the curve ours to tune; `lights/round`'s image is the fallback if a generated texture costs the cook
   format a change.
2. **Which characters.** In `CollectModels`, each skinned entity that draws (VU path, joints), but not the view
   weapon, not one fully faded out, not in a subview (a mirror's view draws no decals), within 1,536 units of
   the eye. At most 16 a view, the nearest first.
3. **Where.** A horizontal quad centred under the entity's origin, its half-size the larger of the bounds'
   x and y half-extents times 1.2, lifted 0.5 units. With the floor trace (step 4) it lies on the traced floor
   instead, along its normal.
4. **The floor trace** (`FastWorldTrace` from 16 units above the origin to 64 below): finds the floor's height
   and slope, and fades the blob as the character rises off the floor (a jump, a stagger, a ragdoll), gone at
   48 units. The trace is cached per entity while its origin stays put; its cost is measured first, and the
   plain origin is the fallback if it proves expensive.
5. **Drawing.** Each blob is a list packet in the decals' buffer (two triangles, the darken pass's colour in
   the vertex alpha for the fade), drawn in the darken phase under the decal depth nudge. A character's feet,
   drawn before it into depth, hide the blob where they stand. Where a blob reaches into a wall, the wall hides
   it; where it hangs over a ledge, it floats, which is the blob's known flaw.
6. **The cvar.** `ps2_shadows`: `0` none, `1` blob (the default in both builds), and later `2` planar and `3`
   the stencil-like rung. A value not built yet falls back to the highest built below it, logged once.

**Overlaps:** two blobs that overlap darken twice. The A-bit mask of 9.3 would darken once; for soft blobs the
double darkening reads as contact shadow, so SH1 leaves it, and SH2's mask can take blobs too if it shows.

**Test:** captures of standing characters (the start room's Sarge, the mess hall's marines) with `ps2_shadows`
0 and 1; the characters' walk gate checks that each standing character's floor darkens under it and nowhere
far from it; the frame log prices the trace and the packets.

### As built (SH0 and SH1, 2026-12-15)

- **The cook** (SH0's question): `QuadraticImage` already made id's intrinsic `_quadratic`, so the blob's image is
  another intrinsic one, `_ps2blobshadow` (32 x 32, white, alpha 0.55 x (1 - r^2)^2), and the cook declares
  `_ps2/blobshadow` itself (`blend gl_zero, gl_one_minus_src_alpha`, `vertexColor`: a darken by the image's alpha,
  faded by the vertex alpha) whenever a job cooks entity meshes. mars_city1's D3TX gains one tiny texture.
- **The runtime** (`world_models.cpp`): `CollectModels` takes each drawn game character (a skinned game entity on
  the VU path whose bounds stand 32 units or more tall from within 16 of its origin, not the view weapon, not a
  subview's, not faded out) within 1,536 units as a candidate; after the entities the nearest 16 each get a flat
  quad at the origin (an actor's feet), its half-size 1.2 times the bounds' larger horizontal half-extent, lifted
  0.5 units, written into the decals' packet buffer under one identity transform with the decals' depth nudge,
  drawn in the darken phase, faded with a death fade. The bounds test keeps heads (entities of their own, their
  origin at the neck) and hand-held props out.
- **No floor trace** (SH0's question, settled the other way): `FastWorldTrace` walks only the BSP's structure and
  missed the start room's grate floor, which stands over a deeper pit, so every character there had no blob;
  `idRenderWorld::Trace` over the cooked triangles found it but took 4.8 ms of debug EE time a trace, too much for
  characters that move. So a blob neither tilts on a slope nor fades as its owner leaves the floor.
- **Seen** (`docs/images/renderer-blob-shadows-sh1-ntsc.png`, the mess hall's seated marines, off above on): a soft
  shadow under each, hidden by their feet and chairs where those stand, 55 % darker at its middle (about 80 %
  where two overlap).
- **Start room** (section 0, a hand session): Marine HQ's marine gets its blob on the grate floor.
- **The gate:** the characters' walk adds a blob check at its wound stop (docs/testing/production.md).

## 4. Planar shadows (SH2, later)

A character's silhouette flattened onto the floor along a light's direction.

- **The direction.** The baked lights are gone at run time, so the cook keeps a dominant direction per probe
  (the strongest light's direction from the bake, weighted by what it gives the probe), beside the probes'
  ambient colours (a D3WD change). Straight down is the fallback.
- **Drawing.** The character's skinned batches again through `model_skin`, under a matrix that flattens them
  onto the floor plane along the direction, writing only the frame's alpha (a constant, so overlapping
  triangles and characters mark once: the A-bit mask); then one darken sprite over the marked rectangle weighted
  by the alpha, and the alpha cleared after. The frame's alpha is shared with the layers and the projector
  phases, so this runs after them, in a phase of its own.
- **Cost:** each character's batches drawn once more, and a sprite. Limited to the few nearest characters, with
  the blob for the rest.

### As built (SH2, 2026-12-16)

- **The cook:** each probe keeps the static, non-ambient lights' dominant direction toward them and its strength
  (`ProbeLight` sums each light's direction weighted by the brightness it gives the probe; the strength is the length
  of that mean). The probe record grows from 12 to 16 bytes (D3WD v11), 21 KB more in mars_city1's whole world. Half
  its 5,361 probes have a strength over 0.875, most of the rest under 0.125.
- **Direction at run time:** `AmbientLight` interpolates the direction times its strength (`lean`) as it does the
  colour. With `ps2_shadows 2` the nearest 4 blob candidates whose lean reaches 0.2 get a planar shadow instead of a
  blob: a model transform, the character's times a matrix flattening points onto the plane at its feet along the
  direction (tilted up to z 0.5: a shadow at most about twice its caster's height long), with the decals' depth
  nudge, and the screen rectangle of its flattened box.
- **Drawing** (`EndPass`, after the projectors, before the material passes): `gs::BeginShadowMask` clears the frame's
  alpha over the rectangle and leaves it writing alpha alone; each shadow draws its caster's opaque skinned batches
  through `model_skin` under the flattening transform with `ShadowState` (untextured, depth tested GEQUAL) and a
  colour block of alpha 0x80; `gs::EndShadowMask` darkens the rectangle by `kPlanarShadowDarkness` (0.5) where the
  alpha's top bit is set (DATE): once, however many triangles marked a pixel. The mask's bit is read from any frame
  format, so 16-bit frames draw them too. No VU1 change.
- **Seen** (`docs/images/renderer-planar-shadows-sh2-ntsc.png`, the mess hall's marines: off, blob, planar): their
  legs' and chairs' sides flattened on the floor, hidden by their feet. At the walk's sentry stop, 3 planar shadows.
- **The gate:** the characters' walk captures its wound stop with `ps2_shadows 2` too: a planar shadow counted, at
  least 100 pixels darker than with none, none brighter.

### As built (SH2b, 2026-12-17): light shadows

- **What:** with `ps2_lightShadows 1` (off by default since the user's look on 2026-12-17: the flashlight's, the light
  seen most, are barely noticeable, so not worth their cost) and blobs or planar shadows on, characters a projected light reaches (the flashlight, a swinging lamp, a fireball's
  or a muzzle flash's light: any of the view's `kMaxProjectors`) cast a planar shadow away from it, which takes away
  that light alone, inside its beam and with its soft edge, instead of darkening the frame by a fixed amount.
- **Listing** (`CollectLightShadows`, after the scene picks its lights; the scene gives each light's place,
  `SetProjectorOrigin`): for each light, best first, the nearest blob candidates whose box its lit volume reaches
  (`ProjectorReaches`), at most 4 in a view (`kMaxLightShadows`). The direction is from the light to the caster's
  middle, tilted up to z 0.15 (a shadow at most about six and a half times its caster's height long); a light level
  with or below the middle casts none. A point light's exact flattening is projective, and the vertices above a
  flashlight held at eye height would pass through w = 0; one direction a caster keeps the matrix affine. The
  flattening transform is SH2's, its colour block alpha 0.
- **Drawing:** a light with shadows splits its projector phase into walks, planned alike (`PlanProjectorBatch` without
  the diffuse, then with): its image into the frame's alpha for every batch with a base pass (a translucent surface's
  would land over the floor behind it), then its casters' batches again under their flattening transforms writing
  alpha 0 (`gs::BeginLightShadow`/`EndLightShadow`: this context writes alpha alone), then every batch's diffuse
  weighted by that alpha. Alpha-tested batches (grates) draw last, image then diffuse a batch at a time as before
  (`WalkTakes`): an image covers its quad's holes too, and in the first walk it lit the surface seen through them (the
  characters' walk's first run brightened 4,369 pixels under a ceiling grid). Shadows therefore fall on the floor seen
  through a grate, not on its bars. A light without shadows draws as before, a batch at a time. Where two surfaces tie in depth
  (a seam, a silhouette's edge) the last image wins in the first walk: in the A/B below 83 of 1,375 changed pixels
  brightened, single pixels along a pillar's seam and a guard's outline.
- **Debug:** `ps2_world projector hold` keeps the eye light where the camera is (a light at the eye hides its shadows
  behind their casters); `ps2_lightShadows` for an A/B.
- **Seen** (mess hall, a guard spawned in front of the held eye light, the camera moved aside): the guard's legs'
  shadow across the floor beside the table, 1,292 pixels darker. At the characters' walk's sentry stop
  (`docs/images/renderer-light-shadows-sh2b-ntsc.png`, without and with): the sentry's shadow stretched across the
  floor away from the light, a marine's fainter behind it. The player's flashlight is mounted close to the eye,
  so as on PC its shadows show as slivers beside their casters; other lights' show more.
- **Not drawn:** in a mirror's view (no lights there), or under lights over `kProjectorBatchBudget`.

## 5. The stencil-like rung (SH3, later)

RENDERING_ARCHITECTURE.md 9.2's counting stencil in a scratch colour buffer, for at most two lights, with
volumes built on VU1 from silhouette data the cook would have to keep. It needs VRAM (458,752 bytes at 512 x
448), VU1 room (the programs uploaded on demand) and a measured frame budget first.

## 6. Steps

| Step | Work | Acceptance |
|---|---|---|
| **SH0** (done) | Checks: the trace's cost in PCSX2 for 16 characters; where the cook can add a generated texture; the characters `CollectModels` sees in each section | A plan note with the numbers |
| **SH1** (done) | The blob shadow and `ps2_shadows` | Captures with and without; the characters' walk checks the darkening; frame-log cost; debug map and characters gates |
| **SH2** (done) | Planar shadows | Captures; the characters' walk checks the darkening; debug gates |
| **SH2b** (done) | Planar shadows from projected lights | The characters' walk's A/B under a held eye light; debug gates |
| **SH3** | The stencil-like rung | After a console frame budget |

## 7. Decisions to confirm

1. The blob's texture generated by the cook (`lights/round` as the fallback).
2. The floor from a trace, cached per entity (the origin's height as the fallback).
3. `ps2_shadows` defaults to `1` (blob) in both builds.
4. At most 16 blobs a view, within 1,536 units; overlapping blobs darken twice.
