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

- **Overlays.** Wounds on characters (`idRenderModelOverlay`) are not generated: they need the skinned
  mesh's CPU vertices and a batch through `model_skin` per wound.
- **The flashlight** does not light decals: they draw in the material passes, after the projector phase.
- **Fade with vertex colours only for darken passes.** A decal's add stage (a scorch's glow) keeps its own
  colour, as id's stage without `vertexColor`; one that has `vertexColor` would not fade.
- **Coloured multiply stages** (`gl_dst_color, gl_zero` over a coloured image) still multiply by the
  luminance.
