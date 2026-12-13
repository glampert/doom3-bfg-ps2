# Asset re-export

`asset_reexport` is a standalone C++20 host tool that converts Doom 3 BFG assets into
forms the PS2 consumes directly. Its `world` command cooks a map's render geometry into a
**D3WD** world file ([below](#world-cook)), and its `map` command the same job's entities into a
**D3ME** map file and its AAS files into **D3AS** files ([below](#map-cook)). Its `ui` command turns the interface images a job
file lists into paletted **GSTX** textures: PSMT8/PSMT4 index pages, shared CLUTs, RLE
on disc, and placements that map each image's logical texels onto the pages. The format
is documented field by field in [`assets/gstx.h`](../assets/gstx.h); the retail UI cook
and its policy are described in the [retail pipeline guide](../../../docs/RETAIL_UI_PIPELINE.md#converted-textures-gstx).

The tool is built on the shared [`src/tools/assets`](../assets/) library (resource
containers, BIMAGE/DXT decoding, area resampling, palette building and sharing, GS index
and CLUT layouts, rectangle packing, RLE, GSTX, JSON and PNG), meant for every later
texture re-export as well. `resource_unpack` uses its container reader.

Build and run from the repository root:

```sh
make asset-reexport
build/tools/asset_reexport ui --data gamedata/d3_bfg --job job.json \
    --output build/reexport --previews build/reexport-previews
```

`make ui-cook` writes the job from `config/ui_retail.json`, runs the tool in a private
directory and publishes its output; its `conversion.texture_policies` map per-image
`policy` overrides onto the job (the console charset keeps `scale` 1.0). Run the tool
directly to try a different policy.
Like `resource_unpack`, it needs no SDK or engine, and any host with CMake 3.24 and a
C++20 compiler, Windows/MSVC included, can build it from
[`src/tools/CMakeLists.txt`](../CMakeLists.txt).

## Job file

```json
{
  "version": 1,
  "containers": ["_common.resources", "_ordered.resources"],
  "policy": { "scale": 0.5, "alpha_levels": 16 },
  "textures": [
    {
      "name": "generated/images/generated/swf/dialog#__0200.bimage",
      "source": "generated/images/generated/swf/dialog#__0200.bimage",
      "output": "generated_swf_dialog.gstx",
      "width": 1152, "height": 596,
      "placements": [{ "match": [17, 9, 120, 40], "source": [16, 8, 124, 44] }]
    }
  ]
}
```

- `containers` lists the `.resources` files under `--data`, later entries winning; it
  defaults to the two shown.
- `policy` overrides library defaults for every texture; a texture's own `policy`
  overrides that again. Unknown fields are refused.
- `source` names a BIMAGE resource; level zero is decoded (DXT1, DXT5, green-alpha font
  swizzle). `width`/`height`, when given, must match it.
- `rgba`, instead, names a plain file beside the job file holding `width` x `height` RGBA
  bytes (both then required), and `source` only names it: the UI cook's video frames.
- `output` is a plain file name in `--output`.
- `placements` are optional: without them the whole image is one placement. A `match`
  rectangle owns the triangles whose UV centroid falls inside it, and matches may not
  overlap; `source` (containing `match`, inside the image) is what the placement maps
  onto its page, including the border bilinear filtering reads. A placement may give its
  own `scale`, and a `color_gain` (1–4) that multiplies its premultiplied color after the
  downscale, capped at 1, raising alpha only as far as that color needs: thin bright lines
  the downscale dimmed regain their brightness, and dark translucent texels let through
  what they did.

| Policy field | Default | Meaning |
| --- | --- | --- |
| `scale` | 0.5 | Destination over source size, 0.01–1; never enlarges. |
| `max_page_extent` | 512 | Largest page side, a multiple of 128. |
| `t4_max_rmse`, `t4_max_error` | 3.0, 48 | A placement takes 4-bit indices when its own 16-color palette stays within both. |
| `share_palettes` | true | Merge palettes between placements of one format. |
| `group8_max_rmse`, `group8_max_increase` | 2.5, 0.5 | A shared 256-color palette must keep each member within this RMSE, or within its own palette's RMSE plus the increase. |
| `group4_max_rmse`, `group4_max_increase` | 3.5, 0.75 | The same for 16-color palettes. |
| `group_max_error` | 48 | Largest error a shared palette may give any member. |
| `alpha_levels` | 16 | Levels of the shared alpha ramp for white-RGB (font) images, 2–16. |

Errors are measured in 8-bit units on premultiplied RGB plus alpha, against the
resampled source: RMSE, the maximum, and the share of texels more than 8 off. Integer
fields accept integers only.

## Glyph sets

A texture with `glyphs` renders a font's glyphs at exact on-screen sizes instead of
converting its atlas, so the target can copy them texel for texel (see the
[retail pipeline guide](../../../docs/RETAIL_UI_PIPELINE.md#pre-rendered-glyphs)):

```json
{
  "name": "newfonts/sarasori_rg/48.dat#glyphs",
  "source": "generated/images/newfonts/sarasori_rg/48#__0400.bimage",
  "output": "newfonts_sarasori_rg_ps2_glyphs.gstx",
  "glyphs": {
    "glyphs": [{ "codepoint": 65, "s": 12, "t": 4, "width": 30, "height": 35, "left": 1, "top": 35 }],
    "sizes": [{ "scale": [0.175, 0.2042], "stroke_weight": 1.75 }]
  }
}
```

- `glyphs` lists 1–1,024 glyphs of the 48-point font in codepoint order: the atlas
  rectangle, the left bearing and the height above the baseline, in atlas texels.
- `sizes` lists 1–16 sizes: GS pixels per atlas texel on each axis (at most 4) and the
  outline's stroke weight in atlas texels (0–16; zero renders no outline).
- The texture takes no `width`, `height` or `placements`; of the policy only
  `max_page_extent` applies.

Each pixel is area-filtered from the full-resolution atlas, at the sub-pixel phase that
keeps the glyph sharpest. The bitmaps of every glyph with ink, its outline in the right
half when the size has one, are packed onto PSMT4 pages on one 16-level alpha CLUT. The
logical image stacks the pages, and each page is one band: a single placement mapping it
1:1, so the texture holds one placement per page however many glyphs it has. Every glyph
records its own rectangle in the logical image instead. `assets/glyph_set.h` describes
the results.

## Output

Each texture becomes one GSTX file, checked by re-reading it before it is written.
`report.json` records, per texture, its logical size, source/file/table/decoded/VRAM
bytes, conversion time, pages, CLUT sizes and every placement's rectangles, format and
errors; a glyph set adds `glyph_set`, each size's stroke weight with every glyph's
codepoint, rectangle `[x, y, width, height]` in the logical image (null without ink),
outline flag and ink origin (its left edge on the baseline, in 1/16 pixel from the
bitmap's corner). `--previews` adds
`<stem>.original.png` (the source inside the match rectangles; not for a glyph set) and
`<stem>.converted.png` (the converted texture as the target samples it) for review.
Existing output files are replaced.

Floating-point contraction is off (`/fp:precise` under MSVC), so output is byte-identical
on every host. Keep converted retail textures and previews under ignored `build/`; do
not commit them.

`make test-host` runs the library's sanitizer tests (`build/tests/asset_tests`), checks
the target's GSTX admission against this tool's output (`build/tests/gstx_format_tests`)
and runs Python tests that invoke the tool on synthetic containers.

## World cook

```sh
make world-cook          # the authored graybox map into build/world/
make world-cook-retail   # mars_city1 from the retail installation (RETAIL_DATA_ROOT)
build/tools/asset_reexport world --data src/tests/data/graybox_map \
    --job src/tests/data/graybox_map/graybox_world.json --output build/world
build/tools/asset_reexport world --data gamedata/d3_bfg \
    --job config/world_mars_city1.json --output build/world
# the same map in plain strips, for world_strips.vusl and the R1 topology comparison
make world-cook-retail WORLD_TOPOLOGY=strips WORLD_COOK_OUTPUT=build/world-strips
```

`--topology hybrid|strips` replaces the job's `topology`.

`world` reads `<data>/<map>.proc`, the text render geometry dmap writes (`mapProcFile003`),
or, when the job lists `containers`, `generated/<map>.bproc` from those `.resources`
containers: the binary cache id's loader reads first, the form retail maps ship. Both are
parsed by [`assets/proc.h`](../assets/proc.h) as strictly as id's loader would need, the
binary one to its exact end. It writes `<name>.d3wd` and `<name>.report.json` to `--output`.
The format is documented field by field in [`assets/world.h`](../assets/world.h); the design
is section 6 of the [rendering plan](../../../docs/plans/RENDERING_ARCHITECTURE.md#6-scene-data-on-the-ps2).

The `.bproc` layout (`idRenderWorldLocal::InitFromMap`, `idRenderModelStatic::WriteBinaryModel`)
mixes byte orders: `WriteBig` values (counts, flags, indexes, half texture coordinates,
portal points, node planes) are big-endian, while string lengths, `WriteVec3`/`WriteFloat`
values and `idDrawVert` positions are little-endian. Every model entry, area or prelight
shadow volume, has the type `shadowmodel`, then its name, then the `BRM` binary model; the
name tells them apart. Retail area vertices carry garbage in `color`/`color2`, which the
reader skips with tangents and the precomputed shadow and silhouette data.

```json
{
  "version": 1,
  "map": "maps/graybox",
  "topology": "hybrid",
  "shading": { "light": [0.35, 0.25, 0.9], "ambient": 0.45 },
  "default_color": [0.5, 0.5, 0.5],
  "materials": { "textures/graybox/red": [0.8, 0.22, 0.18] }
}
```

- `map` is the path below `--data` without `.proc`; with `containers` (paths below `--data`,
  later ones winning), the name of the `.bproc` inside them without `generated/` and `.bproc`.
- `topology` is `hybrid` (unique vertices plus a strip index stream, the default, drawn by
  `world_lm.vusl`) or `strips` (vertices repeated in strip order, drawn by `world_strips.vusl`).
  Gate R1 measured both on mars_city1: the hybrid takes 93 VU1 cycles a triangle and 1.61 MB of
  packets, plain strips 122.5 cycles and 1.92 MB (`src/tools/scripts/vu_cost.py`), so the hybrid
  is the default. A world is one topology; both readers refuse a mix.
- Without a `lighting` section, each vertex colour is the material's base colour (`materials`,
  else `default_color`, each channel 0–2 with 1.0 written as the GS's 0x80) times
  `ambient + (1 - ambient) * max(0, N.L)` for the `shading` light direction.
  `material_tint` (0–1, default 0) varies the materials without a colour around the default:
  each channel scales by `1 + tint * (2u - 1)`, `u` a byte of the name's FNV-1a hash over 255,
  so a retail map's hundreds of materials read apart (`config/world_mars_city1.json` uses 0.35).
- `proc` (optional) reads the map from that `.proc` file, relative to the job file, instead of
  `<data>/<map>.proc`: `config/world_models_scene.json` (`make world-cook-models`) cooks the authored
  graybox under the retail installation's `--data`, whose containers its textures read.
- `extra_materials` (optional) names declared materials no surface draws that the world's material
  table and its D3TX still carry. An undeclared name fails the cook.
- `models` (optional, needs `textures`) names md5 meshes (`models/md5/.../x.md5mesh`, read as
  `generated/rendermodels/.../x.bmd5mesh` from the material containers): each mesh's materials join the
  extra materials, and their UV density (which sets the mip LOD, TEX1.K) comes from the meshes'
  bind-pose triangles, as an area surface's does from the map. The model scene's job names its four
  meshes (R4 E1), whose batches find their materials by name. A material no surface or model gives
  area keeps density 1 UV unit a world unit, which draws a character's texture at its coarsest mips.
- `textures` (optional) also cooks the world's diffuse textures into `<name>.d3tx` and
  `<name>.textures.json` ([below](#world-textures)): `material_containers` (below `--data`) hold
  id's `materials/*.mtr`; `scale` (default 0.5), `min_extent` (64), `max_extent` (256) and
  `min_mip_extent` (8) set the policy; `cavity` (0 to 2, default 0: off) bakes each material's
  bump map into its diffuse at that amplitude, under `cavity_light` (a tangent-space key light,
  default `[0.3, 0.3, 0.9]`); `sky_extent` (a power of two from 8 to 256, default 128) sizes the
  sky box's faces.
- `lighting` (optional, needs `textures` and the map's containers) bakes the map's static lights
  ([below](#world-lighting)): `script` names the map script inside the containers (light classes
  read it); `light_scale` (r_lightScale, default 3), `luxel_size` (16 units a texel),
  `shadow_samples` (1 or 4), `chart_angle` (30 degrees), `ray_offset` (0.5 units), `min_exposure`
  (0.25), `flat_steps` (1) and `shadows` (true) set the bake; `chroma_edge` (units, default 0: off)
  and `chroma_error` (0.1) set its chroma subdivision.

### World textures

With a `textures` section the world command scans every `materials/*.mtr` in the material
containers (file-name order, the first definition of a name winning; `assets/material.cpp`
reads the stages, not id's whole grammar) and, for each material of the cooked world, takes its
first diffuse stage (`diffusemap X`, or a stage with `blend diffusemap` and `map X`). It reads the
BIMAGE id generated for that image (`generated/images/<name>#__0100.bimage`, the extension
stripped, image programs spelled as paths) from all the containers and decodes level 0; when
the stage alpha-tests, the coverage image (`#__1000`, DXT1 green-alpha) supplies the alpha,
otherwise alpha is opaque. Retail diffuse images are YCoCg DXT5, decoded as
`idColorSpace::ConvertCoCgSYToRGB` does; normal maps and RGB565 light images decode too.

Each image becomes a GSTX v2 file (`assets/gstx_v2.h`, plan 10.4): level 0 is the source times
`scale` rounded down to a power of two, at least `min(source, min_extent)` and at most
`max_extent` a side; every mip down to `min_mip_extent` is box-filtered from the source; one
palette serves every level, `PSMT4` when a 16-colour palette keeps RMSE within 3 and every
channel within 48 over all levels, else `PSMT8`. Materials sharing an image share the file.
`<name>.d3tx` (D3TX v4, `assets/texture_pack.h`) holds, per D3WD material in its order, a texture
index, log2 of the material's UV units per world unit (its UV area over its world area across the
`.bproc`'s area surfaces, from which the target sets the mip LOD), its alpha test reference and its
passes, bound to the world by the FNV-1a of the material names, the sky, then the files 64-byte
aligned (converter 5). The files follow in the order the target streams them, not their index
order: the lightmap pages, the sky's faces, then each area's new textures as a portal walk from
area 0 reaches them, its batches in order (`StreamingOrder`).
`--previews DIR` writes each texture's decoded source and cooked level 0 as PNGs.

Material passes (`assets/material_passes.cpp`) are compiled per material and parm set (a merged
`func_static` surface whose material reads parms keeps its entity's, making a material variant
of the same name): the diffuse stage's alpha test register becomes the reference and its colour
registers multiply the vertex colours; each `blend add` or `gl_one, gl_one` stage of an opaque or
alpha-tested material becomes an additive pass with its own texture (`#__0200`, else `#__0100`).
Parms, globals and sound fold into constants; a register time drives is kept as expression nodes
(id's ops and table lookup) the target evaluates each frame. A condition false under the parms, or
a constant black colour, drops the stage; stages with cube maps, texgen, programs, texture
matrices or an alpha test are listed as skipped. With `cavity`, the bump map (`#__0300`) is
sampled at the diffuse's size and each texel scales by `1 + cavity x (clamp(N.L / L.z, 0.5, 1.5)
- 1)`; the texture keeps the format its unbaked image qualifies for. `<name>.textures.json` lists
each material's passes, skipped stages, alpha reference and whether it was baked.

A material without a diffuse stage whose stage draws a cube map along the view ray (`texgen skybox`
or `wobblesky` with `cubeMap` or `cameraCubeMap`) is a sky: its surfaces are written as drawing
the sky (the target writes their depth alone and draws the sky box behind them). The first one
gives the map's sky: its cube image (`#__0202` for a camera cube, `#__0201` for a native one; id
stores the six faces already turned into GL's cube order) is decoded face by face and each face
cooked at `sky_extent` with one level, and its stage colour (parms folded, time at 0) is the
colour they draw with. A later sky material with another cube map or colour draws the first sky,
and the report's `sky_notes` names it. Wobblesky's turning is left out.

mars_city1 at the defaults (2026-11-08): 258 textures for 261 of 287 materials (the other 26 have no
diffuse stage: shadow and stain overlays, the entity GUI; the 25 of them that are translucent are
written as not drawn textured), 186 `PSMT4` and 72 `PSMT8`, 35 alpha-tested, 1,976,832 bytes of
VRAM for the whole map; median RMSE 1.3 against each level's resampled source, at most 3.04.
With material passes and `cavity` 1 (2026-11-21): 289 textures for 313 materials (26 parm
variants), 200 baked, 48 passes (5 driven by time), 2,063,616 bytes of VRAM. With the sky
(2026-11-23): `textures/skies/commoutside` (`cameraCubeMap env/cloudy`, colour 0.75) gives six
128x128 faces, five `PSMT8` and one `PSMT4`, 95,488 bytes of VRAM; 295 textures, 2,159,104 bytes
of VRAM, a 2,810,944-byte D3TX. The job sets `sky_extent` 256 (2026-11-24; the 128 faces looked
soft at 640 wide): four `PSMT8` faces and two `PSMT4`, 332,288 bytes of VRAM; 2,395,904 bytes of
VRAM in all, a 3,047,744-byte D3TX.

### World lighting

With a `lighting` section the world command reads `<map>.map` from the containers
(`assets/map_entities.cpp`), parses each `light` entity as `idGameEdit::ParseSpawnArgsToRenderLight`
does and derives its projection and bounds as `R_DeriveLightData` does (`assets/light.cpp`). The
material scan keeps every stage's image, clamp mode, condition and colour registers, parsed with
id's expression grammar and its tables, and decides `lit` (an interaction stage), `castsShadow`
and `translucent` as `idMaterial` does. Each light falls in class A to F (plan 8.1):
- F: fog and blend lights.
- E: bound to a mover or joint, a texture matrix, a cinematic, a script that changes its shader,
  parms or radius, or an undeclared material.
- D: an expression reading `sound`.
- C: `start_off`, health, `broken`, `break` or levels, targeted by an entity, or named in the script.
- B: an expression reading time.
- A: the rest.

`<name>.lights.json` lists every light with its class, the rule that decided it, and the bake's
counts.

The class A lights bake into Light8 pages (`assets/lightmap.cpp`, plan 8.2 and 8.3):
- With `chroma_edge` set, lightmapped triangles split first where the light's colour changes
  across them: the vertex colours carry the chroma, interpolated, so a triangle longer than
  `chroma_edge` splits while the light on a grid across it (rows about `chroma_edge` apart) turns
  from the interpolated chroma by more than `chroma_error` (the sine of the angle). Each split
  halves the triangle's longest edge after refining a neighbour whose longest edge is another
  (Rivara's longest-edge propagation), and every triangle sharing the edge, in any surface or area,
  splits at the same point, so no T-junction opens; the cook checks that none did. Drawn entities'
  surfaces stay whole. The lit surfaces carry the split triangles into the D3WD.
- Each lit area surface splits into charts: edge-connected triangles within `chart_angle` of the
  first one's normal, projected onto it at `luxel_size`.
- Every texel bilinear filtering reads, plus one more around, takes the light at the nearest point
  of the chart's triangles: per stage colour x projection x falloff x N.L.
- Shadows come from `shadow_samples` rays toward the light origin through a BVH. It holds the area
  triangles whose materials cast shadows (alpha-tested ones whole, as id's shadow volumes do; the
  merged props and the entities placed at rest among them) and the `func_static` inline models left
  out, placed at their entity. Only lights without `noshadows` cast them.
- Lights reach the areas flooded through portals their bounds overlap.
- Each chart vertex gets the chroma of the light around it, normalised to its brightest channel.
  It is multiplied by the chart's exposure E (its peak intensity over 255/128, at least
  `min_exposure`) into the vertex colour.
- Texels hold the intensity against that chroma over E (128 = 1.0). The report's `off_color_texels`
  counts the lit texels (of `lit_texels`) whose rebuilt light, intensity times interpolated chroma,
  misses the true one by more than 10%.
- Flat or sub-texel charts collapse to a 3x3 block.
- Charts pack area by area by skyline into 256x256 pages, each a `PSMT8` GSTX v2 file whose CLUT
  alpha is the index. They go into the D3TX's page table, and every batch names its page.
- Alpha-tested surfaces take their light per vertex, without a page.
- `--previews DIR` also writes `lightmap-<page>.png`.
- `<name>.lightmaps.raw` holds the pages read back out of the written D3TX through each one's
  registers (u32 page count, then per page u32 width and height and its texels' CLUT alpha, row by
  row): the retail gate's lightmap reference samples them.

With `"static_models": true` the brush models of static `func_static` entities join the area
models before the bake (`assets/static_models.cpp`), so they draw, light, shadow and trace as area
geometry. Each model is placed at its entity's `origin` and `rotation` (or `angle`), and each
triangle goes to the area holding its centroid (else a corner, else the origin), appended to an
area surface of its material while that has room. An entity keeps its model when it is bound, hidden,
carries a GUI or a skin, is targeted by another entity or named in the map script. A translucent
surface whose material reads parms the entity sets (`_color`, `shaderParmN`: flares, glass, glow
decals) stays in the model too; opaque ones merge, since the world pass draws only their diffuse.
The report's `static_models` counts them. Models left out shadow from their entity in the bake.

The same job takes a census of the map's mesh models (the report's `mesh_models`): every entity
whose `model` names a `.lwo` or `.ase` is imported from the binary render model the containers ship
for it (`generated/rendermodels/<path>.blwo` or `.base`, `ParseBinaryModel`). Imports are once per
file; a file that is malformed or names another source fails the cook. The census does not change
the world. It counts the entities per class, the `func_static`s the rules above would merge with
their triangles and those they keep by reason, translucent, parm-reading and solid-space triangles,
and the triangles each area would gain (`area_triangles`).

With `"mesh_models": true` as well, the static `func_static` mesh props merge by the same rules and
placement, into area surfaces of their own (one per material and parm set) that the bake lights per
vertex instead of giving their small triangles lightmap charts (`ProcSurface::vertexLit`). The
report's `static_models` adds `mesh_models`, `mesh_merged`, `mesh_partial`, `mesh_triangles`,
`mesh_solid_triangles` and `mesh_kept` by reason. Every entity whose model the areas now draw, inline
or mesh, whole or in part, is listed in the D3WD's Entities section (v4): its name, model, placement
and the mask of its model's surfaces the areas took, so the game's spawn can leave those surfaces
undrawn (`merged_entities` in the report). A GUI surface (a material with `guiSurf`) stays with
its entity, like a translucent surface its parms colour; an entity with a `skin` merges with the
skin's materials (the containers' `skins/*.skin`, by id's canonical name), and stays out when no skin
declares it. A model whose every surface stays is kept, by reason `surfaces`. mars_city1 merges 221
props whole and 71 in part, 40,786 triangles; 421 entities in all.

The rigid entities the merge leaves, which the game may move, are then placed whole at their rest
pose (`PlaceEntityModels`). These are doors, movers, lights and items with a model (an inline brush
or a mesh), and `func_static`s kept for a bind, a target or the script. Triggers and other classes
are left out, as are hidden entities and the surfaces that stay with their entity. Each goes into
the area holding its origin (else a vertex), in surfaces of its own (`ProcSurface::entity`) lit per
vertex, and its D3WD entity record (v5, 80 bytes) is marked drawn with that area and its surface
range. The report adds `drawn_entities`, `drawn_triangles` and `drawn_kept`. Moveables and items whose
class spawns them (`idMoveable`, `idItem` and their kin, by the class's `spawnclass` through
`inherit`) are placed the same way with their class's keys under their own (its model, skin and
shader parms: the containers' `def/*.def`), counted apart as `drawn_class_entities`. A drawn
entity's surfaces keep no CPU mirror (the game moves them; render-world traces would find them at
rest). mars_city1 draws 213 (119 of them moveables and items), 25,478 triangles; 634 entity records
in all.

A translucent material has no base pass (`kD3txHidden`), with or without a diffuse stage: its stages
draw over the frame as passes (D3TX v5). Its diffuse stage is an add of the diffuse with the vertex
colours (id lights a translucent surface's diffuse over the surface below; the bake lights these
surfaces per vertex, `SurfaceShading::vertexLit`, since a lightmap pass would darken what lies
beneath). A multiply stage (`filter`, `gl_dst_color, gl_zero`, `gl_zero, gl_src_color`) becomes the
frame times the texture's alpha, the image's luminance cooked there over white (one minus it for
`gl_zero, gl_one_minus_src_color`), its colour's luminance in the vertex alpha. An add stage adds, and
a `blend` stage mixes by the image's own alpha. Stages the GS cannot draw (cube maps, programs,
texture matrices, `gl_dst_alpha` blends, stages that replace the frame), deform materials and mirrors
are left out, each with its reason in the report's `material_passes`; a translucent material with no
pass is listed in `untextured`. The report counts `translucent_materials` and `translucent_passes`.

mars_city1: A 410, B 13, C 31, D 2, E 27, F 3. The 410 A lights (284 cast shadows) cover 1,716 lit
surfaces (204 alpha-tested, lit per vertex) with 10,683 charts in 8 pages: 532,480 bytes of VRAM
and 1.83 M rays, in about 1.4 s single threaded. The output is byte-identical across runs. Of its 362
inline `func_static` models, 108 merge whole and 15 in part (3,625 triangles; 93 opaque surfaces read
their entity's parms in a glow stage); 189 are only flares, glass or glow decals, 35 carry GUIs,
13 are bound and 2 targeted. Its 311 mesh models (`.lwo`, `.ase`) wait for model import.

Every `_areaN` model becomes an area of surfaces (in `.proc` order) and each surface a
run of batches, each the VIF packet one VU1 input half receives: at most 88 unique
vertices and 306 qwords including its two header qwords and the index stream. Batches
follow a breadth-first walk over shared edges, so each is a compact piece of the surface,
and greedy strips (the longest of the start triangle's three rotations) order the
triangles. Positions are `s16` with a per-batch power-of-two step and an offset snapped
to it, so map-grid coordinates stay exact; UVs are 4.12 around a whole-number offset,
coarser only when a batch's range needs it. The CPU mirror keeps every source triangle on
`s16` positions per area. Portals and area nodes are copied unchanged; other models
(entity brush models) are counted in the report and skipped. Since v7 (2026-11-30) the packets are
the file's last section, an area's batches' packets together, with their FNV in the area record and
each batch's area in its record: the PS2 reads the rest at load and each area's packets as passes
need them.

The report records the source (`<map>.proc` or `generated/<map>.bproc`), counts (areas,
surfaces, batches, strips, triangles), vertices transformed and emitted per triangle, packet
and file bytes, the largest position and UV quantization errors, each area's bounds and the
material names in file order (test packages declare them until the cook compiles material
passes). mars_city1: 56 areas, 1,791 surfaces, 287 materials, 50,332 triangles in 2,572
batches (2,262 lit across 8 pages), 3,055,840 bytes, position error at most 0.094 units. The file is re-read with the full validation
(`ReadD3wd`, packet VIFcodes included) before it is written. `build/tests/world_tests`
checks both parsers (the graybox written as id would cache it reads back as its text form;
every truncation of a small `.bproc` and targeted corruptions are refused), the strips, byte-exact round trips, corruption and, through an
independent VIF model, that every graybox batch unpacks inside one input half and draws
exactly its source triangles.

## Map cook

```sh
make map-cook-retail     # mars_city1's entities into build/map/mars_city1.d3me, its AAS into
                         # build/map/mars_city1.aas48.d3as, its loading picture into
                         # build/map/mars_city1.loadscreen.gstx
build/tools/asset_reexport map --data gamedata/d3_bfg \
    --job config/world_mars_city1.json --output build/map
```

The job's `map` and `containers` name the `.map`, its `generated/<map>.bcm` and its AAS files
(every `<map>.aas*` the containers hold). The D3ME
([`src/ps2/game/map_format.h`](../../ps2/game/map_format.h)) holds every entity's key/value
pairs as the file spells them, in order, with trailing whitespace stripped, and the geometry CRC
read from the `.bcm`'s header, which each AAS file must name too: the PS2's `idMapFile` loads it
without the lexer, whose number conversion gives the text another CRC. It leaves out the lights
the PS2 never spawns ([`UnspawnedLights`](../assets/sections.cpp)): a `light` with no model and
no sound key that no other entity's value and no string or `$name` of the job's map script names.
Their light is baked into the cooked world and the PS2 draws no dynamic light (mars_city1: 432 of
its 486 lights).

Each AAS file becomes a D3AS ([`src/ps2/game/aas_format.h`](../../ps2/game/aas_format.h),
[`assets/aas_cook.cpp`](../assets/aas_cook.cpp)): its settings and tables in the layouts of
`idAASFileLocal`'s lists, which the PS2 streams into them, and its reachabilities in file order.
The parse follows `idAASFileLocal::Load` token for token, each field narrowed as id's are, with
numbers read to the nearest float; it refuses forms id's lexer would read another way (a leading
zero, exponents) and unknown settings keys, and the cook checks what it writes with the target's
own validator (the assets library compiles `aas_format.cpp`). `build/tests/map_tests` round trips
a parsed map and the authored headless AAS through the target's validators and refuses each
corrupted field; the debug retail headless gate compares the cooked mars_city1 AAS with id's text
parse on the target (`ps2_verifyAAS`).

The map's loading picture (`generated/images/guis/assets/loadscreens/<map>#...`, in the map's
container; mars_city1's is 900x480 DXT5) becomes `<name>.loadscreen.gstx` for the PS2's loading
screen (`src/ps2/ui/loading_screen.h`): the GSTX v1 of the UI cook, the whole picture scaled to fit
the 640x480 screen (640x341), one placement per page-wide column (at most 512 texels each, so each
rectangle the screen draws samples one page) and one shared 8-bit palette, since columns with
palettes of their own, or a 4-bit column, meet in a colour step. mars_city1's is 127,760 bytes, two
pages taking 245,760 bytes of VRAM, RMSE 1.30. A map without a picture cooks none, and the PS2 then
draws the bar alone.

## Section plan

```sh
make sections-retail     # mars_city1's sections into build/map/mars_city1.sections.json, and
                         # each section's entities, render world, collision and AAS into build/map
                         # (runs map-cook-retail and world-cook-retail first):
                         # mars_city1.sectionN.d3me, .d3wd, .bcm and .aas48.d3as
build/tools/asset_reexport sections --data gamedata/d3_bfg \
    --job config/world_mars_city1.json --output build/map [--world build/world/mars_city1.d3wd]
```

A map too large for the PS2's heap is played a section at a time, the sections meeting at the doors
the job's `sections` names, each a door team or an entity's name (the M3 sections plan; [docs/TODO.md](../../../docs/TODO.md) has what remains).
The planner ([`assets/sections.cpp`](../assets/sections.cpp)) reads the `.bproc`, the `.map` and the
script the job's `lighting` names. Each door must have model bounds (an inline brush model of the
`.bproc` or a mesh model's binary file) and find one portal as `idRenderWorld::FindPortal` would,
and the portals it closes must split the area graph. The section holding the player start comes
first, then the others in the order the cuts reach them. Each section keeps the area past each of
its cut doors as its fringe.

Every entity is placed by its model's bounds, else its origin's area, else a box of 16 units
around its origin, else the sections of the entities it names and that name it (relays, paths,
entities in a detached area such as a closed cinematic set), else a box of 48 units, else, for a
light, its volume. The wider box comes after the links: it reaches through a wall or floor into the
next area, which may be another section's (an AI's path points stored in solid). A cut door stands
in both of its sections. An entity without a model (neither its `model` key nor its class's
entityDef, read from the containers' `def/` files) that another entity names in a value other than
a target or a bind is carried into the naming entity's sections, and so is what it names in turn (an
objective's `camshot` camera and the camera's aim point). GUI parms name nothing (a location's
string id spells its entity's name).

The report lists each section's areas, fringe, entities, area triangles and, with `--world`, packet
bytes; the detached areas and what stands in them; every entity's sections and those it was carried
into; every reference whose target does not spawn in every section its source does (targets the game
queues until their section loads, binds, and names of entities with a model); and the map script's
functions with the sections of the entities they name.

Each section's entities are cooked into `<name>.sectionN.d3me` (the D3ME format, with the whole
map's geometry CRC): worldspawn and every entity whose sections hold it, in map order, but the
lights the map cook leaves out too. A section
after the first drops the map's player starts and ends with its own, `ps2_section_start`: past its
entry door (the first cut that reaches it), in the fringe area the player comes from, its feet at
the portal's lowest point, 48 units out (64, 96 or 128 when the knees or head would leave the area),
facing the door. A door with no such point is refused.

With `--world` (the map's cooked D3WD), each section's render world is cut from it into
`<name>.sectionN.d3wd` ([`SectionWorld`](../assets/sections.cpp)): every area, portal, node, batch
and packet stays, so the far side of an open door still draws as level geometry, but only the areas
the section plays in keep their surfaces and CPU mirror (its own, the detached areas joined to it,
its fringe and the areas its drawn entities stand in; id's traces find nothing in the others), and
the entity records are those of the entities it spawns. Those areas' surfaces are a D3WD's only
per-area allowance: an area keeps every surface, covering its batches, or none. Each section loads
the map's D3TX.

Each section's collision, `<name>.sectionN.bcm`, is cut from the map's `generated/<map>.bcm`
([`collision_file.h`](../assets/collision_file.h) reads and writes id's binary format; the map's
file must write back byte for byte, and each cut file must read back) by
[`SectionCollision`](../assets/sections.cpp): the world model's polygons and brushes whose bounds,
grown by the largest box that moves through a section (48 x 48 x 82, aas48's, plus a unit), reach an
area the section plays in, and those that reach no area at all; their edges and vertices renumbered
with their flags as written, so traces inside the section answer as the whole map's; subtrees left
empty made leaves; unused materials dropped; the model's bounds and the geometry CRC kept. The
inline brush models are those the section's entities name. The growth matters: dmap fills some space
the collision leaves open, clip brushes reach into it, and a box standing in an area reaches faces
whose own bounds touch only other areas.

Each section's AAS, `<name>.sectionN.aas48.d3as` (one per AAS type the map ships), is cut by
[`SectionAas`](../assets/sections.cpp) from the map's, cooked as the `map` command cooks it and read
back with `ReadD3as` (it must write again byte for byte). Every area keeps its index, cluster and
cluster number, and the planes, nodes, portals and clusters stay, so the routing keeps its
structure. An area whose box, grown by the file's first bounding box and a unit, reaches no area
the section plays in keeps no faces and no reachabilities and loses its reachable flags, and the
kept areas lose their reachabilities into it; the faces, edges and vertices only those areas used
go. The boxes come from descending the AAS tree, since an AAS file keeps edges for its floor faces
only.

No section has a collision preload: the PS2 loads a model file's collision model when a clip model
first names it (2026-12-03). The per-section manifests of 2026-12-02 (`<name>.sectionN.preload`,
the map manifest's collision models a section's entities, player and script could reach through
their entityDefs) went with it; `edf4b0b` has their closure, should a background prefetch want it.

`ps2_mapspawn MAP FRAMES section N` spawns one (debug builds; the game selects it with
`ps2::SelectMapSection`, `src/ps2/map_section.h`, before the render world loads).
`build/tests/map_tests` plans a row of synthetic areas and checks each rule and refusal, and cooks a
section's entities for the target's validator, round trips a collision file and a D3AS file and
cuts a fixture's collision and AAS;
`build/tests/world_tests` cuts the graybox's world
into sections and has both readers take them.

## Model census

```sh
make model-census-retail     # build/models/models.census.txt and models.census.json
build/tools/asset_reexport models --data gamedata/d3_bfg --output build/models
```

R4's census ([ENTITY_RENDERING.md](../../../docs/plans/ENTITY_RENDERING.md), E0) reads every
`.bmd5mesh` and `.bmd5anim` of `_common`, `_ordered` and the campaign maps' containers (multiplayer
maps left out) with [`assets/md5.cpp`](../assets/md5.cpp): id's `LoadBinaryModel` and
`idMD5Anim::LoadBinary` layouts to their exact end, posed with id's own joint arithmetic
(`ConvertJointQuatsToJointMats`, `TransformJoints`). For the meshes it reports vertices, joints, the
weights per vertex and the batches a skinned cook would make at vertex caps of 32 to 64 and palettes
of 16 to 32 joints (grown from joint-sorted triangles through shared vertices; file order for
comparison), with the qwords a full batch takes in a VU1 input half. For the animations it reports
the bytes and the model-space joint errors of quantizing them (x, y, z with w rebuilt, or the
smallest three of each quaternion, at 16 to 8 bits; translations over each channel's range) and of
dropping every other frame, and for the scene's models (E1) the vertex error each scheme bounds.
`build/tests/asset_tests` parses hand-built mesh and anim files and checks the pose against id's
arithmetic.

## Skinned meshes

```sh
make skin-cook-models        # the model scene's meshes into build/skins/<mesh path>.d3sk
build/tools/asset_reexport skins --data gamedata/d3_bfg --job config/models_scene.json --output build/skins
```

R4's skinned meshes ([ENTITY_RENDERING.md](../../../docs/plans/ENTITY_RENDERING.md), E2). The job is a
model scene: its `containers` (searched in order) and its `entities`' `mesh`es. Each mesh's
`generated/rendermodels/<path>.bmd5mesh` is cut into batches one VU1 input half holds with their joint
palette (40 vertices, 16 joints, 113 triangles at most; [`assets/skin.cpp`](../assets/skin.cpp)) and
written as `<output>/<path>.d3sk`, laid out as
[`skin_format.h`](../../ps2/renderer/skin_format.h) documents and checked by its target reader before the
cook moves on. Positions and UVs are s16 over each batch's bounds and weights 1/4096, the fourth implied;
`skins.report.json` gives each mesh's batches, the vertices batching repeats, bytes, and the largest
position, UV and weight errors against id's. `build/tests/skin_tests` holds synthetic meshes' cooks to
id's skinning and the reader's refusals.


## Quantized animations

```sh
make anim-cook-models        # the model scene's animations into build/anims/generated/anim/<anim path>.d3an
build/tools/asset_reexport anims --data gamedata/d3_bfg --job config/models_scene.json --output build/anims
```

R4's quantized animations ([ENTITY_RENDERING.md](../../../docs/plans/ENTITY_RENDERING.md), E4). The job is
a model scene: every animation its entities' `pose`s and its `playback` sequences name, read from
`generated/anim/<path>.bmd5anim` in its `containers`, is written as
`<output>/generated/anim/<path>.d3an`, where the target looks for it beside the generated file. The
layout is [`anim_format.h`](../../ps2/game/anim_format.h)'s ([`assets/anim.cpp`](../assets/anim.cpp)
writes it): each rotating joint's quaternion as its smallest three components at 16 bits, each animated
translation channel at 16 bits over its range (a float when the step would pass 1/16 unit), the bounds at
16 bits rounded outward. The cook validates what it writes with the target's checks and decodes every
frame with the target's decoder; `anims.report.json` gives each animation's bytes against id's float
frames and the largest model-space joint and bounds errors. `build/tests/anim_tests` holds synthetic
animations' cooks to id's frames and the validator's refusals.
