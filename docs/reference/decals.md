# Decals: impact marks drawn and faded

How the port draws id's runtime decals (bullet holes, scorch marks, blood splats) on the GS (built
2026-12-13, D1 and D2). The design sits in [RENDERING_ARCHITECTURE.md](../plans/RENDERING_ARCHITECTURE.md)
section 13.2, whose "As built" paragraph this expands; the acceptance records are PORT_STATUS's "Decals,
D1" and "Decals, D2", and what is left (wounds on characters) is in [TODO.md](../TODO.md).

## What id does

A projectile that hits a wall calls `idGameLocal::ProjectDecal` with its class's `mtr_detonate`
material; a hit character spills `mtr_splat_*` blood onto the floor around it. The decal is a square
winding projected along the impact's direction. `idRenderWorld::ProjectDecalOntoWorld` queues it on
every entity whose bounds it touches (the world's areas are entities too), and the next view that sees
the entity builds it: `idRenderModelDecal::CreateDecal` clips the winding against each of the model's
triangles it covers and keeps the pieces, at most 18 vertices each.

Each frame id copies the live decals into a draw surface (`CreateDecalDrawSurf`), setting every vertex's
colour to the material's fade: `decalInfo` gives a stay time, a fade time and a start and end colour (a
bullet hole: 10 seconds, then black to nothing over 1). Most decal materials blend
`gl_zero, gl_one_minus_src_color` with `vertexColor`: the frame darkens by the texture times that colour,
so as the colour falls to zero the decal fades back to the wall. `DECAL_MACRO` gives them
`polygonOffset`, which pulls their depth toward the eye so they never fight their surface.

## Generation on the PS2

id's generation runs unchanged over the cooked world's CPU mirror (s16 positions, since 2026-11-07, 5.4).
What the port adds:

- **When.** id built a seen entity's queued decals in its model pass, which the PS2 replaces.
  `scene::RenderView` (`ps2/renderer/scene.cpp`) builds them (`CreateDecals`) for every entity in view
  before the models are listed, so a decal draws in the frame that first sees it.
- **How many.** `MAX_DECALS` is 16 an entity on the PS2 (tagged in `ModelDecal.h`; id's consoles used
  32). id's non-PC render world keeps a fixed pool of 16 decal stores (`MAX_DECAL_SURFACES`), handed to the
  entities that take decals, the oldest first: 16 x 13,232 bytes (768 a decal), 196,608 bytes less than
  at 32. The pool is allocated with the render world, so a firefight costs no memory.

## The blend: darken

The GS's `ALPHA` is `(A - B) x C + D` with C an alpha. The cook used to draw `gl_zero,
gl_one_minus_src_color` as a multiply by one minus the image's luminance (`Cd x As`); that holds at full
strength but goes black as a decal fades, since the vertex alpha scales the whole factor. D3TX v9 adds a
**darken** blend (`kPackBlendDarken`):

    (0 - Cd) x As + Cd  =  Cd - Cd x As

with the image's luminance in the texture's alpha (TCC 1) and the fade in the vertex alpha (MODULATE).
At a fade of zero the frame is untouched. `gl_zero, gl_one_minus_src_alpha` (scorch marks' first stage)
darkens by the image's own alpha instead, flagged `kPackPassFadeAlpha`.

### Coloured decals: a pass a channel

Blood is red because its image is the inverse colour (cyan): `1 - src_color` darkens green and blue,
leaving red. One alpha a pixel cannot darken channels by different amounts, so a darken stage over a
coloured image draws three passes, one a channel, each with that channel in its alpha and the frame's
other channels masked (`FBMSK`), as the menu's screen blend does
([gs-renderer.md](../../.claude/rules/gs-renderer.md#swf-draw-scope)).

- **The cook** (`ColouredImage` in `asset_reexport/main.cpp`) splits a darken-by-luminance pass when more
  than 1 % of its image's texels have channels further apart than 24 levels (block compression's noise
  stays under that). Each copy takes its channel in the alpha (`PassImage::Red/Green/Blue`, cooked as
  `<image>#red` and so on), the stage's constant colour's channel as its alpha scale, and the channel in
  its flags (`kD3txPassChannelMask`, 1 red, 2 green, 3 blue). mars_city1 splits 7 materials (its blood
  splats and a dirt decal); grey ones (bullet holes) keep one pass.
- **The PS2** draws them in three phases after the darken one (`PassPhase::DarkenRed/Green/Blue`):
  `gs::SetPassBlend` writes the context's `FRAME` with the channel's mask (`0xFFFFFF00` for red), every
  other phase's with none, and `gs::EndDepthPass` restores it.

The cost is three draws of a small decal and three small textures. Map-placed decals with the same blend
(mars_city1's painted blood) take the same passes.

## The cook

- **Which materials.** The world cook adds every entity class's `mtr_detonate*`, `mtr_wound*` and
  `mtr_splat*` materials to the map's D3TX (`AddDecalMaterials`, 12 in mars_city1): any weapon or monster
  may reach the map. The report's `decal_materials` and `channel_split_passes` count them.
- **The passes** are a translucent material's: no base pass, one pass a stage the GS can draw.

## Drawing

`world::CollectModels` (`ps2/renderer/world_models.cpp`) walks the view's entities. For each one holding
live decals it adds a model transform (the entity's matrix) and calls `AddDecals`:

- **One batch a decal and pass.** The decal's vertices go into a list packet (`WriteListPacket`, the
  format `world_lm`'s list path reads), positions in the entity's space, UVs the decal's, through the
  pass's texture matrix if it has one. The packets live in the model store's decal buffer, 24 KB a
  drawing context (a decal's packet is about 550 bytes, a full entity's 16 about 9 KB); a decal that finds
  no room is counted in `decals_left_out`.
- **The fade.** `decalInfo`'s colour at the view's time, times each vertex's depth fade
  (`vertDepthFade`, oblique projections), as `R_CopyDecalSurface` computes it. A darken pass takes it in
  the vertex alpha: the colour's luminance, its channel for a channel pass, its alpha for
  `kPackPassFadeAlpha`. Other passes take their own colour, as id draws a stage without `vertexColor`.
  An expired decal is skipped.
- **The draw.** The batches join the models' translucent draws (`ModelDraw::sprite`, the muzzle flashes'
  path) and draw in their pass's phase with the areas' passes (`DrawModelPasses`), through the unlit page
  block so the program takes the vertex colours (`ModelDraw::vertexColors`).
- **Depth.** The GS has no polygon offset, and a decal's triangles are not its surface's, so their
  interpolated depths differ by rounding. The decal's transform carries `kDecalDepthBias` (`ModelDepth.bias`):
  a quarter of a window unit, four steps of the 16-bit depth buffer, added to the window depth's offset
  (`UseMatrix`). Depth stays tested GEQUAL and unwritten.

Only a textured pass draws decals (they are material passes), and `ps2_world models off` leaves them out
with the models.

## Testing and debugging

- **Debug commands.** `ps2_world decal OX OY OZ DX DY DZ SIZE DEPTH MATERIAL` projects one as
  `ProjectDecal` does (stamped with the clock of the views that will build it: the game's while the game
  draws the world; the viewer's stays at 0, so its decals never fade); `ps2_world decals` sums what the
  entities hold. The `MODELS` line counts `decals`, `decal_batches`, `decal_vertices` and
  `decals_left_out`.
- **The gate.** The reference renderer draws untextured and lightmap-only frames, and decals draw only
  textured, so `make test-world-retail` holds them to the view itself: its decal step projects a bullet hole
  and a blood splat onto the start room's grate and captures the view above with the decals left out and
  drawn (`verify_decal_captures`). Every pixel they change must lie inside their squares on the screen.
  Darken removes a share of each channel, so the check compares shares, not levels: the hole's must stay
  within a quarter of each other (65.1, 65.0 and 65.2 % of red, green and blue on NTSC), and the blood's
  green and blue at least 1.25 times its red (52, 74 and 77 %: a grey darken would take equal shares).
- **In play.** `ps2_mapSection 1` and the mess hall: `ps2_models weapons weapon_pistol` after `give all`,
  then shoot the floor (`docs/images/game-decals-mess-hall-ntsc.png`).

## Limits

- **A hit's wound costs a frame or so of EE** (id's projection, then the PS2's batches): see "As built (O1)".
- **The flashlight** does not light decals: they draw in the material passes, after the projector phase.
- **Fade with vertex colours only for darken passes.** A decal's add stage (a scorch's glow) keeps its own
  colour, as id's stage without `vertexColor`; one that has `vertexColor` would not fade.
- **Coloured stages cost three draws**: a darken or multiply stage over a coloured image draws a pass a
  channel, the map's painted blood and stains (37 materials in mars_city1) included.

## Overlays: wounds on characters (O1 and O2 built 2026-12-13)

The survey that preceded the work, then what O1 built and measured ("As built" below).

### What id does

- **The game.** A hit on an animated entity (`idAnimatedEntity::AddDamageEffect`, `Entity.cpp`) throws
  `mtr_splat_*` blood onto the world (the decals above) and, unless the entity is the single-player player,
  calls `ProjectOverlay` with its `mtr_wound_<surface type>` material and a size of 20 units. `idActor`
  passes it on to bound bleeding parts and `idAFEntity_WithAttachedHead` to the head, which is its own
  entity. `idEntity::ProjectOverlay` builds two texture planes in the entity's space (a randomly turned
  square facing the shot) and hands them to `idRenderWorld::ProjectOverlay`, for md5 models alone
  (`DM_CACHED`).
- **The render world** takes an `idRenderModelOverlay` from a fixed pool of 16 (`MAX_DECAL_SURFACES`, as
  the decals') and queues the projection (`AddDeferredOverlay`, at most 4, dropped if no view sees the
  entity within 200 ms).
- **Building it** (`CreateOverlay`, `ModelOverlay.cpp`, from the model pass the PS2 replaces): for each
  base surface whose material allows overlays and whose bounds the square reaches, every vertex is skinned
  with the entity's current joints (`R_OverlayPointCullSkinned`) and given S and T from the two planes; a
  triangle is kept whole when its corners are not all off one side of the square. **Nothing is clipped**: an
  overlay is a list of the surface's own triangles, each vertex its index in the surface (`vertexNum`) and
  its new UV (half floats). Up to 8 overlays an entity (`MAX_OVERLAYS`), a ring; each holds its triangles
  in two heap blocks.
- **Drawing it** (`CreateOverlayDrawSurf`): each frame the kept vertices are copied from the base surface
  with the overlay's UVs and skinned with the surface's joints, so the wound moves with the body and lies
  exactly on it (same vertices, same skinning: no depth offset). Overlays never fade; the ring replaces
  the oldest.
- **The wounds' materials.** Flesh is `textures/decals/hurt02` in 26 classes (`blend gl_dst_color,
  gl_zero`, the frame times the image's colour, under `if ( parm7 == 0 )`); metal is `hurtmetal` (the same
  blend) or `bullethurt`; a few classes name `nodraw`. All are clamped and drawn without `vertexColor`.

### What the PS2 already has

- `ModelOverlay.cpp` is compiled, the pool exists and the game projects overlays: they queue and time out,
  since no view builds them (id's `R_AddSingleModel` did).
- The VU path's model snapshot (`R_EntityDefDynamicModel`) keeps the bind-pose vertices
  (`deformInfo->verts`) and `jointsInverted`: exactly what id's skinned builder reads. The build can run
  unchanged on the EE.
- `hurt02` and `hurtmetal` are cooked into mars_city1's D3TX (the decal materials, D1) as multiply passes,
  by the image's luminance.
- Translucent passes of skinned surfaces already draw through `model_skin` in the pass phases (eyes, hair:
  `DrawModelPasses`), with the entity's palette written per draw.

### What is missing

1. **Matching id's vertices to the cooked batches.** A D3SK surface is cut into batches of at most 40
   vertices, each with its own palette, and keeps no record of which of id's vertices it holds. The cook
   reads the same `.bmd5mesh` id loads (`Md5Mesh::vertices`, deformInfo's output order), so it can: D3SK v3
   adds each batch vertex's id vertex number (2 bytes a vertex, about 3 % of a mesh's packets: 50 KB over
   mars_city1's 71 meshes). An overlay triangle draws from any batch of its surface holding all three of its
   vertices (the triangle's own batch does): their positions, weights and palette slots are the same.
2. **Building the overlay's batches** once, when id creates the overlay: its triangles grouped by the batch
   found for each, each group a copy of that batch's packet with the overlay's entries and the vertices'
   UVs replaced by the overlay's (quantized with a header of their own), the palette the batch's. Kept until
   id reuses the overlay slot: a tagged pointer in `overlay_t` and a free seam in `FreeOverlay` (the PS2's
   memory, freed when id frees the overlay or the render world).
3. **Generation.** `CollectModels` builds a visible game entity's deferred overlays
   (`CreateDeferredOverlays`) from its snapshot, after `R_EntityDefDynamicModel`, as `scene.cpp` builds the
   decals.
4. **Drawing.** Each overlay batch draws as a translucent skinned batch of the overlay's material in its
   pass phases, under the entity's matrix and palette (the eyes' path). The same quantized vertices and the
   same palette give the base surface's depth bit for bit, so GEQUAL passes with no bias.
5. **Colour.** `hurt02` multiplies by a colour (a red wound); a luminance multiply draws it grey. D2's
   channel split extends to multiply: three passes, each the frame's channel times the image's channel
   (`Cd x As` with that channel in the alpha), the others masked.

### Costs and risks to measure

- **The EE's build:** `R_OverlayPointCullSkinned` skins every vertex of each surface the square's planes
  do not cull by bounds (a character's body is a few thousand), and the batch search walks the surface's
  batches. Once a hit, in the frame after; measure a shotgun blast (several overlays at once).
- **Memory:** id's per-overlay blocks (8 bytes a vertex, 2 an index) plus the PS2's batch copies, at most 8
  overlays an entity and 16 entities: a 20-unit wound's triangle count decides it.
- **Draws:** each overlay is one batch per source batch it touches, per pass (three for a coloured
  multiply).
- **Bounds culling uses the bind pose** (`tri->bounds`), as id's does: a posed limb far from its bind
  position may cull a surface the shot hit. id lives with it.

### Steps

- **O1:** D3SK v3's vertex numbers; the build hook; the overlay batches and their lifetime; drawing in the
  pass phases (grey wounds); EE time and memory measured on a shot character.
- **O2:** the coloured multiply (red wounds); a gate: a debug overlay projected onto a scene model
  (`ps2_models`), captured without and with it, every change inside the model and redder than the skin
  around it.

### As built (O1)

- **D3SK v3** (`skin_format.h`): a sixth section, each batch vertex's index in id's surface (`u16`), its
  first named by the batch record (`firstVertex`, the old reserved word); the validator checks the run and
  the cook's host test that every mesh triangle lies in a batch holding its three corners. mars_city1's 71
  skins take 104,888 bytes more (1,738,528 in all, 6 %: vertices repeat across batches).
- **id's hooks** (tagged): `overlay_t::ps2Batches`, `idRenderModelOverlay::FirstOverlay`/`NextOverlay`/
  `Overlay`, and `FreeOverlay` handing the block to `ps2::renderer::world::RetireOverlayBatches`
  (`world_overlays.h`).
- **The build** (`world_models.cpp`): `CollectModels` runs `CreateDeferredOverlays` on a visible game
  entity's snapshot (VU path), then `AddOverlays` builds each new wound's block (`BuildOverlay`): its
  triangles assigned to the first batch of the surface holding all three corners (a byte table of slots,
  filled a batch at a time), each batch's group (split when it outgrows the input half) a packet in the
  cooked layout: the source's positions, weights and joints copied, the wound's entries, its UVs over its own
  range. The block is written back from the data cache once.
- **The draw:** the packets are REF'd in place as translucent skinned batches of the wound's material, with
  the source batch's palette and the entity's joints (`DrawModelPasses`). Copying them each frame would not
  fit (a 20-unit wound is 6 to 10 KB). The block records the chain that last drew it; `RetireOverlayBatches`
  frees it at once if that chain is done, else after `dma::WaitIdle` (a wound replaced while drawn, rare).
- **Debug:** `ps2_models wound NAME [MATERIAL [SIZE]]` projects one as a hit does, with no damage; debug
  builds log each id build (`overlays created`) and each PS2 build (`overlay built`); the `MODELS` line counts
  `overlays`, `overlay_batches`, `overlays_left_out`, `overlay_builds` and their EE time.
- **Measured** (debug, PCSX2, the mess hall's seated marines): a 20-unit wound on a body takes 136 to 376
  triangles, 6 to 10 KB and 0.6 to 1.3 ms of the PS2's build; a 40-unit one 912 triangles, 26 KB and 5.5 ms;
  a head's 40 to 64 triangles, 2 to 4 KB. id's projection (skinning every vertex of the hit mesh) takes 4.8 ms
  a body wound and 1.7 to 6 ms a head; four at once 18 ms. Both run once, in the frame after the hit: a
  shotgun blast's several wounds cost a frame. 14 wounds drew as 150 batches.
- **Not yet:** red wounds (O2), a gate, and the build's cost (id's projection could skin only the vertices
  the bounds test keeps; the PS2's batch assignment could sort the triangles once).

### As built (O2)

- **Red wounds:** D2's channel split extends to multiply. The cook splits a multiply-by-luminance pass over a
  coloured image as it splits a darken (`kD3txPassChannelMask` now allowed on either), and the PS2 draws the
  copies in three phases after the multiply one (`PassPhase::MultiplyRed/Green/Blue`, `SetPassBlend` masking
  the frame's other channels): the frame's channel times the image's. `hurt02` draws in three passes;
  mars_city1 splits 37 materials in all (7 before), the map's coloured multiply stages among them.
- **The gate:** `make test-map-characters-retail` ends at the first standing character of its walk, stops game
  time (`g_stopTime 1`) so nothing else moves, captures, projects a 20-unit flesh wound
  (`ps2_models wound`), captures again: the `MODELS` line must count the wound drawn and none left out, at
  least 30 pixels must change, and they must lose a larger share of green and blue than of red (1.25 times).
  Cinematic actors are passed over: a skipped cinematic leaves its actor posed far from its entity, where the
  bind-pose bounds id culls by miss the wound (Sarge's first try drew none). On NTSC the wound lands on the
  folded sentry (`sentry_leader`): 23 batches, 4,987 pixels, 31 % of their red, 46 % of green and 54 % of blue
  taken (`docs/images/game-wound-o2-sentry-ntsc.png`).
- **The verb** centres the wound on the posed model's render bounds, which follow the animation, rather than
  the physics bounds.

