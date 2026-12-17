# The flashlight: a projected light in two passes

How the port draws id's projected lights, the player's flashlight first, on the GS (built
2026-12-13, R5). The design sits in [RENDERING_ARCHITECTURE.md](../plans/RENDERING_ARCHITECTURE.md)
section 8.4, whose "As built" paragraphs this expands; the acceptance record is PORT_STATUS's
"R5: the flashlight", and what is left is in [TODO.md](../TODO.md).

## The problem

A lit surface is `diffuse x (baked light + flashlight)`. The GS samples one texture per pass and its
blend cannot multiply two colours (`ALPHA` is `(A - B) x C + D` with C a scalar alpha). The flashlight
can therefore not be drawn as "its image times the wall's texture" in one pass, and adding its image
alone would paint a bright cone over every surface, dark ones included.

The port uses the trick the switchable lights' layers already use (RENDERING_ARCHITECTURE 8.2): the
frame buffer's alpha channel is a per-pixel light buffer.

1. **Light into alpha.** Draw the flashlight's image, times its falloff, into the frame's alpha only
   (`FBMSK` masks the colour).
2. **Diffuse times light.** Draw the surface's diffuse again with `ALPHA (Cs - 0) x Ad + Cd`: the frame
   gains `diffuse x light`.

This needs the destination alpha of 32-bit draw buffers (`PSMCT32`), which the in-game profile has;
16-bit profiles leave the flashlight out. Alpha 0x80 is 1.0, so the light can reach 2.0.

## The cook

- **Which lights.** A world job's `projected_lights` names the entity classes whose
  `mtr_flashShader` the game projects. mars_city1's job names `weapon_flashlight_new`, the
  shoulder flashlight, whose shader is `lights/flashlight5`. A point light (`flashPointLight 1`) is
  refused.
- **The light material.** It joins the world's materials (`WorldPolicy::extraMaterials`), so the D3WD
  and the D3TX carry it. No file declares `lights/flashlight5`: the cook scans id's implicit text for
  it (`blend blend`, `colored`, the image of the same name, `clamp`), as `idMaterial::SetDefaultText`
  makes it at run time.
- **The image.** `CookProjectorImage` (`src/tools/assets/texture_pack.cpp`) turns the material's one
  image stage into a Light8 page: each texel's brightest channel at 128 = 1.0, a square power of two
  up to 256, one level, clamped, `PSMT8` through an identity CLUT whose alpha is the index. Its
  outermost texels are black, so the clamped lookup outside the image gives no light. The flashlight
  is 256x256, 66,560 bytes of VRAM with its CLUT.
- **The format.** D3TX v8 flags the texture `kD3txFlagProjector`. Only its light material may name it
  (no pass, sky or page), and that material has no passes and no alpha test; the cook and the PS2
  (`texture_format.cpp`) refuse anything else.
- **Limits.** Only id's default falloff for a projected light (`_noFalloff`: full brightness from the
  light to its frustum's end) is cooked, and a light material with more than one image stage is
  refused. The light's colour is not cooked: it comes from the light def at run time.
- **For the reference.** The cook also writes `<map>.projectors.raw`: each light's image by material
  name, as the GS reads it back out of the D3TX.

## Projective texturing on VU1

The GS divides ST by Q at every pixel, which is what perspective-correct texturing needs and also
exactly what projecting a texture needs. Given a light's planes for S, T and Q (each a plane in world
space, so `S = plane_s . p`), the image coordinate at a point is `(S / Q, T / Q)`. Each vertex sends
`S x q`, `T x q` and `Q x q`, with `q` the vertex's own `1 / w`, so the three interpolate linearly on
screen, and the GS's division gives the light's coordinates exactly, per pixel, with no subdivision.

The light's four rows (`vu_memory.vush`'s `Projector`, five qwords at the end of the frame constants:
S, T, Q, the falloff coordinate F, and F's end) are what a world position is multiplied by.
`DisplayList::SetProjector` replaces them between batches, as `SetViewProjection` replaces the matrix.

### `world_lm`'s projector mode

A batch whose page block's word 3 is 2 (`ProjectorState`) draws only for the light:

- **Phase 1** transforms and judges each vertex as usual, then multiplies its world position by the
  projector rows. It stores the light's `S x q` and `T x q` in the lanes the lightmap pass reads, the
  light's `Q x q` in the vertex's Q lane, and the vertex's own `q` in the unused base-pass S lane. The
  falloff becomes the vertex's alpha: `clamp(min(F, end - F), 0, 1) x 128`, rising over id's first
  falloff texel and falling over its last, as `_noFalloff` samples.
- **Phase 2** runs only the lightmap pass's code, in the other GS context, after kicking the page
  block's `TEX0` (the light's image, `TFX` MODULATE, so the alpha written is the texel times the
  falloff). The base pass is skipped.

Reusing the lightmap pass's code is what keeps `world_lm` small: `world_lm` and `model_skin` share the
1,408 instructions of VU1's swap region. `world_lm` grew from 702 to 782.

The projector's phase 1 loop is `#pragma nopipeline`. Pipelined beside the normal phase 1, the region
no longer register-allocated and oxide-vcl pipelined neither loop: the normal one lost 23 cycles a
vertex. After any change to either loop, check that the `.vsm` still has `EXPL_world_lm_lloop`.

### The clipper

Triangles that leave the guard band go through the clipper library, which rebuilds each corner's clip
`w` as `1 / Q` from the vertex's Q lane, interpolates S, T and colour in clip space, and divides again.
For the projector the Q lane holds the light's Q, so the clipper takes a `pass` argument saying where
the vertex's own `q` is: STQ's z for the base (0) and lightmap (1) passes, x for `world_lm`'s projector
(2), w for `model_skin`'s (−1). It carries the GS Q lane through the interpolation as `Q x w`, which is
1 for the ordinary passes.

The lane is picked with exact 0/1 factors (`z x 1 + x x 0 + w x 0`), never blended (`z + (x - z)`): a
blend lands a rounding step off, the clipped corner's depth no longer equals the base pass's, the
projector's `GEQUAL` fails along the triangle, its alpha is left unwritten, and the diffuse draw adds
the full texture through stale alpha. That was the flickering, fully lit floor a manual session found
(`docs/images/renderer-projector-4-clipped-depth-before-after-ntsc.png`). Any pass drawn over another
must reproduce its depth bit for bit.

## The world pass

After the switchable lights' layers, a projector phase runs in the layers' blend
(`gs::BeginLayerPhase`: this context `(Cs - 0) x Ad + Cd`, the other writing alpha alone). For each area
batch the pass drew:

1. **Culling.** The batch's world bounds against the light's lit volume, six planes taken from the
   projector rows: `S >= 0`, `Q - S >= 0`, `T >= 0`, `Q - T >= 0`, `F >= 0` and `end - F >= 0`. A box
   wholly behind one plane is skipped, in the texture plan and the draw alike.
2. **Draw 1** through `world_lm`'s projector mode, its material state the sky's never-passing one
   (the base pass draws nothing).
3. **Draw 2**, the batch's diffuse with a colour block of the light's colour (every vertex takes it)
   and the blending tags (`BlendedTags`).

The light's image is planned and streamed like any texture (`PlanProjectorBatch`, read with the drawn
areas'); until its read lands the light is simply not drawn. The colour block is written for the
frame's own drawing context only: the chain in flight may still read the other's.

In a pass lightmapped without textures, the projector draws too, its second draw adding the
untextured colour (128) weighted by the light: that is what the reference models.

## The game's light

Each view, `scene::ApplyProjector` looks through the render world's light defs for a projected light
(not point or parallel) whose shader is one of the level's projected lights' materials
(`world::IsProjectorMaterial`) and which this view may see (`allowLightInViewID`,
`suppressLightInViewID`), the nearest to the eye. The player's view takes the flashlight's view light
(`idWeapon::muzzleFlash`, allowed in the player's view), not its world light, which other views see.

- **The rows** are id's own `lightProject` planes, which `R_DeriveLightData` computes for the def:
  planes 0 to 2 are S, T and Q, plane 3 the falloff coordinate from 0 at the light's start to 1 at its
  end, scaled to the falloff image's 64 texels less half a texel.
- **The colour** is the def's shader parms (`flashColor`), 0x80 = 1.0, as id's `colored` stage reads
  them.

The flashlight itself is the game's: `idPlayer` toggles it on impulse 16 (L2, or `F` on the debug
keyboard), its battery drains over `flashlight_batteryDrainTimeMS`.

## Models

`model_skin` has the same projector mode, with its base pass's code instead of a lightmap pass (it has
none): phase 1 skins the vertex as ever, multiplies the skinned position by the projector rows, and
stores the light's `S x q`, `T x q` and `Q x q` in the base pass's lanes and the vertex's own `q` in
STQ's w (the clipper's `pass` −1). The EE hands the batch the lightmap pass's drawing tags
(`ProjectorTags`, `DrawSkinnedBatch`'s tag argument), so that pass draws in the other context into
alpha. `model_skin` grew from 460 to 560 instructions.

After the area batches the projector phase draws each opaque skinned batch twice, with the light's rows
times the entity's transform (`SetProjector` per entity), so the light lands in the model's own space.
Only the batches of entities whose world box (`ModelBounds`, the render entity's bounds through its
transform) reaches the light's volume draw (DL2); a character is in or out whole.
The view weapon is one of them; its depth hack changes only its window depth.

## Testing and debugging

- **Debug commands.** `ps2_world projector on|off|hold|status`: the flashlight's image projected from the
  eye along the view in its frustum (`hold` keeps it where the camera is, to see its light shadows from aside), in place of the game's lights (`on N` draws it in N phases, to
  measure what a light costs on the frame log's `proj_lights` and `proj_batches`); `status` logs a `PROJECTOR` line
  (the light, area and model batches drawn and culled, the lights drawn and those the batch budget left
  out) and every projected light def
  (`PROJLIGHT`). `ps2_models flashlight` presses the flashlight's button for scripted runs, after
  `ps2_models weapons` lifts mars_city1's `no_Weapons`. Set `flashlight_batteryDrainTimeMS -1` only
  after the spawn: set before it, the battery starts at -1, below what `FlashlightOn` needs.
- **The reference.** `world_reference.py` models the projector (`eye_projector`, `rasterize`'s
  `projector`): the cook's image sampled at the perspective-correct `S / Q` and `T / Q`, times the
  falloff interpolated on screen as a vertex colour, `>> 7`, added where each triangle won the depth
  test.
- **The gate.** `make test-world-retail`'s debug runs capture `east` and `corridor` lit by their
  lightmaps under the eye light, held to that reference at 99 % or more (99.6 to 99.97 % on both
  standards).

## Limits

- **No surface angle.** The cooked world has no normals, so N.L is left out: a surface seen edge-on near
  the light gets its full brightness. Cooking normals would cost 16 bytes a vertex across the map.
- **Decals** are not lit: the cooked translucent ones and the runtime ones (bullet holes, scorches) darken
  or add over the frame in the material passes, after the projector phase.
- **No shadows.** The light passes through walls inside its frustum. id's flashlight casts none in the
  retail defaults either (`g_weaponShadows 0`, `idWeapon` sets `muzzleFlash.noShadows`); a projected
  shadow texture behind a Flashlight Shadows option is R6's.
- **Three projected lights** a view at most (the flashlight with muzzle flashes, projectile and fx lights since
  DL1 and DL2), within 384 projector batches a view past the first light, and only in 32-bit draw buffers.
