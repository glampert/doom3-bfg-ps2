# Agent handover

Reviewed **2026-12-13**. This is a continuation guide; [AGENTS.md](../AGENTS.md) supplies the
coding, build and Git rules, [TODO.md](TODO.md) every pending item, and
[PORT_STATUS.md](PORT_STATUS.md) the runtime evidence of what is done.

## Read first

1. [TODO.md](TODO.md), and the [current snapshot](PORT_STATUS.md#current-snapshot--2026-12-13).
2. The plans: the [3D rendering architecture](plans/RENDERING_ARCHITECTURE.md) (world renderer, VU1
   programs, lighting, shadows, skinning; "As built" paragraphs for what exists), R4's
   [entity rendering](plans/ENTITY_RENDERING.md), the [implementation plan](plans/IMPLEMENTATION_PLAN.md)
   (milestones) and the [2D roadmap](plans/RENDERER_2D_PLAN.md).
3. The [developer guide](DEVELOPMENT.md) (packages, console controls, debug commands) and the
   [retail UI pipeline](RETAIL_UI_PIPELINE.md).
4. The applicable [.claude rules](../AGENTS.md#rules-index-clauderules) and their long forms in
   [reference/](reference/), the [build inventory](BUILD_INVENTORY.md) and the [reuse inventory](REUSE.md).

Dated sections in PORT_STATUS, BUILD_INVENTORY and the original inspection tables are historical
records: do not use an old count or limitation as current guidance. Quake measurements are
reference observations until reproduced here. CLAUDE.md redirects to AGENTS.md.

## Starting state

The port boots to the original main menu, and its New Game (or `map game/mars_city1`) loads
mars_city1's first section through Common, the player's view drawn by the VU1 world renderer:
lightmapped and textured areas streamed by area, switchable lights' layers, in-world GUI screens,
animated md5 characters lit by ambient probes, the HUD, the pad's commands and the flashlight. The
map is cooked into three sections cut at doors; moving between them, saves, sound playback and
the rest of the campaign are pending ([TODO.md](TODO.md)). English is the only UI language. Extend
existing fixtures and gates rather than adding standalone fixture programs.

| Profile | Working behavior | Explicit limit |
| --- | --- | --- |
| Production headless | Common, native console commands, NOMAP ticks, bounded/live quit and complete shutdown; `map game/mars_city1` loads section 0 with the player through `ExecuteMapChange` and runs it, `disconnect` leaves it (exact ledgers from the second cycle, but for the ragdoll solver's tags since 2026-12-04, `make test-headless-retail`) | No input devices headless (the usercmd generator builds empty commands), no view or HUD (no catalog), no saves (M3.6), the other sections not reached yet (S8) |
| Visible map load | `map game/mars_city1`, or the menu's New Game (sign in, Campaign, New Game, Doom 3, a difficulty), draws the loading screen (the map's cooked picture letterboxed, a progress bar of the load's stages) and loads section 0, then draws the player's view through `idGameLocal::Draw` (the arrival cinematic's camera first; 2026-12-04, its unlit and lightmap-only captures match the reference), and after the cinematics (92 s) the pad drives the player through id's usercmd generator and console bindings (`ps2_pad input` scripts it, `ps2_usercmd` logs it): the gate walks through Sarge's briefing and the office's door into the corridor, its captures matching the reference; the player's HUD (the retail `hud.bswf`) draws over the view on the game's clock, its weapon icons and every text size it draws cooked (2026-12-05); doors, movers, moveables and items draw where the game holds them, the office's door caught sliding open and gating the sound walk (2026-12-05, 2026-12-06); leaving reopens the menu, signed in (`make test-map-retail`); the vertical slice (2026-12-06): `make run-game-menu` boots into the menu, New Game loads the map with its cinematics skipped (`ps2_skipCinematics`, on by default) and the pad walks the player at once, through the office's door into the corridor (the gate's menu session) | The HUD's objective screenshots (absent from the retail data) and the view's damage and tunnel overlays left out by name; no fullscreen effects or portal sky (they capture the frame); five in-world GUIs that play a video and two that mask through destination alpha draw nothing; section 0's cut leaves out the hangar cinematic that switches the start room's lights (the gate switches them by hand); the debug map gates need the 128 MB heap; no intro movie; Resurrection of Evil and the Lost Mission not cooked |
| Visible console | Native console edit/history, close/reopen, capture/final presentation in NTSC/PAL, drawn with the original `textures/bigchars` charset from the cooked catalog | HostFs injection, the DualShock pad and the debug USB keyboard (hands-on check pending); visible packages need `make ui-cook` |
| Retail fonts | Five English families, native legacy metrics and resident paletted textures | Font/resource screen only |
| Retail movie inspection | Original shell/dialog dictionaries, full English dictionary and isolated native edit-text layout | Inactive imported timelines |
| Retail timeline execution | Checked placement/AVM1 work; minimal Credits owner | Draws isolated labels; no events |
| Retail dialog drawing | Native `Render` of the original dialog with Common's quit message from resident paletted textures, its text from pre-rendered glyphs | About 60 ms per debug PCSX2 frame; choices fail explicitly |
| Retail shell drawing | Native `Render` of the original shell (its start screen stripped by the cook): outlines, color terms, screen blends, depth masks; the native logo transition on request | 100–140 ms per debug PCSX2 frame on the fixed clock; placeholder prompts and labels; no navigation |
| Native shell menu | `idMenuHandler_Shell` with its root, campaign, new game, difficulty, settings and credits screens, opening on the root signed in (the start screen, which chose between Doom 3 and the Classic games, is stripped), driven by HostFs keyboard keys and pad buttons through Common's event loop; Quit opens Common's native confirmation (Accept, Cancel), whose Cancel returns and Accept quits; pad button tags draw as PS3 prompt art; a `menu` package policy boots into it | The other screens below Campaign and Settings; a hands-on pad/keyboard check in PCSX2 |
| World viewer | `ps2_world` loads a cooked `.d3wd` into Common's render world through `InitFromMap` (areas, portals, nodes, `_areaN` models over the s16 mirror) and draws it from a fixed camera through `RenderScene`, the portal flow choosing the areas; traces read the mirror. The authored graybox and retail mars_city1, cooked from its binary `.bproc` (`make world-cook-retail`, `make test-world-retail`). Gate R1 is complete: the strip index hybrid (`world_lm.vusl`) is the cooked topology, plain strips (`--topology strips`, `world_strips.vusl`) stay selectable, and `vu_cost.py` counts VU1 cycles over cooked batches. Decals projected onto world areas are built over the s16 mirror (`ps2_world decal`) but not drawn. mars_city1 draws textured (2026-11-08): the world cook packs each material's diffuse into `mars_city1.d3tx` (GSTX v2 memory images uploaded with no work per texel), the world programs send STQ with each batch's texture state, and `world_textures.cpp` keeps them resident in an LRU VRAM arena; `ps2_world textures on|off|status`. Lit by its class A lights (2026-11-08): the cook classifies the map's lights (A to F), bakes the static ones into 8 Light8 pages in the D3TX (chroma per vertex, intensity per texel) and `world_lm.vusl` draws a second, lightmap pass in the other GS context; `ps2_world lightmaps on|off`. Debug builds fly through it with the pad (`ps2_world fly`, `make run-world-retail`). Material passes (2026-11-21, D3TX v3): alpha test references and stage colours from each material, its glow stages as additive passes (time-driven ones evaluated on the EE), merged entities' parms as material variants, and bump maps baked into the diffuse as cavity shading. The sky (2026-11-23, D3TX v4): the first sky material's cube map cooked into six faces, drawn as a box under the textured pass, sky surfaces writing depth alone; a pass's textures are planned and made resident before it draws, repacking a fragmented arena. The D3TX streams (2026-11-24): only its tables stay resident, each texture read in on the background loader thread (`system/aio.h`) when an area the pass draws or the view's neighbour needs it. The world's packets stream too (2026-11-30, D3WD v7): everything before them stays resident, and each area's packets are read when a pass draws it or one near it (`world_packets.cpp`) | Only class A lights: switchable, animated, sound and moving lights (R3, R5), texture matrices and cube-map stages (glass reflections), deform materials (flares), entities (the static `func_static` brushes merge into the areas; GUI, bound and effect `func_static`s and mesh models do not) and batch culling are missing, so mars_city1's start room is dark; streaming is unmeasured on a console's USB and HDD; retail materials need collision-only stand-in declarations in the package; no game map |
| Frame-buffer profiles | `ps2_frameBufferBits 16/16\|32/16\|32/32` (default 32/32) is the in-game profile: two `PSMCT16` + `PSMZ16`, one `PSMCT32` draw buffer + `PSMZ16S` presented through a dithered `PSMCT16S` copy made in the vertical blank, or two `PSMCT32` + `PSMZ16S`. The front end (no map loaded) draws 32/32 as 32/16; a loaded map or `ps2_world` render world switches to the preference, each change a GS restart; captures read the draw buffer, `gs::CaptureDisplayTga` the display copy; test images choose theirs in `renderer::Config::display` (16/16 unless set) | At 640 wide 32/32 leaves 1.27 MB (NTSC) / 0.88 MB (PAL) for textures, 32/16 1.81 / 1.5 MB; NTSC's front end holds the whole retail UI, PAL's evicts on screen changes, which `test-ui` admits (capped at 32 evictions) |
| Display modes | `system::video`'s per-standard resolution table (640 wide, the default since 2026-11-06, and 512) and interlace mode; `ps2_resolution 0\|1` and `ps2_interlace field\|frame` change a running device through the same restart (`renderer::SetDisplayMode`); the menu's glyph sets are cooked for 640; the GS gate's `display-mode-switch` and `test-world`'s 512 and FRAME doorway views | Menu text at 512 falls back to native quads |
| Retail data boot | Production mounts `_common`/`_ordered`, loads every retail declaration and the host-cooked retail script program (`make script-cook-retail`, 2026-11-18) into `NOMAP` | 9.81 MB debug / 9.54 MB release heap backing before any map (see memory-budget.md); no retail map or in-game UI yet |
| Console boot | `iop_boot.cpp` finds the package on `host:`, or resets the IOP and searches the HDD then USB with embedded storage drivers the heap reclaims; later drivers load from `irx/`. The pad takes either port (2026-11-17) | The USB path ran on a console (2026-11-23: a debug mars_city1 viewer package, pad and keyboard up); HDD untested; only debug builds show a fatal error on screen |

## Next implementation sequence

The selected work is the rendering features (the user's direction, 2026-12-12: finish them before a
memory pass for the debug build's 32 MB map gates). Pick from [TODO.md](TODO.md) with the user, one
feature at a time; mid-feature run only the debug gates it touches, the full debug set at its end.

## Code entry points and ownership

| Work | Entry points |
| --- | --- |
| Production loop/presentation | `src/ps2/system/main.cpp`, `common_production.cpp`, `presentation.cpp`, `common_campaign.cpp` |
| Retail resources and execution | `src/ps2/ui/movie.cpp`, `assets.cpp`, `materials.cpp`, `catalog.cpp`, `owner.cpp`, `menu.cpp` |
| Storage/script guards | `src/ps2/ui/swf_format.*`, `swf_execution.*`, `swf_runtime.*` |
| Native SWF integration | `src/neo/swf/SWF_Main.cpp`, `SWF_Render.cpp`, `SWF_SpriteInstance.cpp`, native menu/widget sources |
| CPU geometry/masks | `src/ps2/ui/draw.*`, `masks.*`, `triangles.*`, `geometry.*` |
| Images/fonts/pages | `src/ps2/renderer/image_backend.cpp`; `src/ps2/ui/font_backend.cpp`, `page_image.h`, `page_geometry.*`, `paletted_image.*`, `gstx_format.*` |
| GS device and fences | `src/ps2/renderer/gs.*`, `render_system.*`, `dma.*`, `texture.*`, `vram.*`, `capture.*` |
| Reference/oracles | `src/tests/host/scripts/swf_fixture.py` (host BSWF/font stand-ins), `src/tools/scripts/renderer_capture.py`, `retail_ui_capture.py` |
| Native/host regressions | `src/tests/smoketests/renderer_gs_tests.cpp`, `src/tests/host/ui_triangles_tests.cpp`, `src/tests/host/scripts/` |
| Build manifests | `config/sources.mk`, `config/source_inventory.json`, root Makefile |

Backend namespaces follow `ps2::module::subsystem` (for example `ps2::renderer::gs`,
`ps2::ui::swf`); the [backend rule](../.claude/rules/ps2-backend-cpp.md#naming) has the details.

Native SWF files retain upstream style around minimal tagged PS2 edits. New backend
and host C++ uses Allman braces, spaced blocks, explicit `static` file variables,
shared logging, load-time validation in every build and assertion-only render-time checks
(see the backend rules' Validation section). Register new units explicitly and
regenerate the compile database. Third-party code belongs in `src/external/`.

## Invariants to preserve

- One Common frame owns one presentation. `UpdateScreen` coalesces redraws and never
  advances simulation or scripts. Complete queued capture/final draw before teardown.
- Fill returned GUI spans before another allocation/draw. Flush before mask changes,
  image/cache mutation or span recycling. Scope/frame/shutdown ownership checks are
  render-time assertions; load-time validation stays in every build.
- Masks currently admit 64 input triangles, sixteen convex boundary points, four
  keyed active masks and 64 clip planes. Empty masks clip everything. Removal is not
  stack-only; simultaneous expiry revisits swapped entries. Direct glyphs clip too.
- Preserve original triangle/clip-plane provenance and interpolate UV/RGBA before
  rounding. A page boundary and a rounded interior UV are not equivalent constraints.
  Native image dimensions remain logical atlas dimensions, not tile dimensions.
- SWF zero-additive color accepts biased 127/128 only in its scope. Mode 8 uses
  straight RGBA with alpha-weighted GS addition. Nonzero color transforms still fail.
  Expected pixels include each PSMCT16 storage round (`renderer_capture.stored(rgb, bits)` for
  the 32-bit profile); do not widen tolerances to hide errors.
- Scripts/callbacks need storage, operand, work, hierarchy and destructive-ancestor
  checks. `resourceExecution` is a separate permission from `resourceOnly`, and
  `resourceRender` a third one: drawing requires no outlines, screen blends or additive
  color in the preflight counts, and retail `Render` never runs frames. `resourceEvents` is a
  fourth admission (SE_KEY only; pointer, text and axis events refused) that only the
  native menu enables. Shutdown widget borrowers before movies,
  movies before fonts/localization, images before caches, caches/UI before the device.
- Retail images are converted GSTX textures whose pages stay resident once opened (the
  shell atlas is 860 KB of texels). The placeholder authored SWF and its streamed UIPG
  pages were removed on 2026-10-29; every native movie is a retail resource.
- EE float math has no IEEE Inf/NaN and no hardware double. Preserve checked float
  encodings and single-precision geometry. PCSX2 does not establish EE cache or GS cost.

## Data and commands

All commands run from the repository root. Tracked authored inputs are
`src/tests/data/headless/`, `headless_map/`, `graybox_map/` and `ui/`; Python tests are under
`src/tests/host/scripts/`. Update the generators (`swf_fixture.py`, `graybox_fixture.py`, and
`src/tools/scripts/world_reference.py` for the world gates' reference pixels), never only
their generated files.
Retail data is local/ignored under `base/` or `gamedata/`. Make defaults to
`UI_DATA_ROOT=gamedata/d3_bfg`; override it to the directory containing the expected
containers and English language file. Cooked output must stay under `build/`.
Do not commit proprietary data, captures or extraction output; public captures must
contain only redistributable authored assets.

```sh
make
make release
make audit-sources
make compiledb
python3 src/tests/host/scripts/swf_fixture.py --check
python3 src/tests/host/scripts/graybox_fixture.py --check
python3 src/tools/scripts/world_reference.py --check
make test-host
make ui-cook
make run-ui-movies
make test-headless-retail
```

GitHub Actions builds production debug/release on Linux in the pinned ps2sdk image
(`.github/workflows/ps2.yml`) and the C++ host tools with GCC, Apple clang and MSVC
(`tools.yml`). Both are compile/link checks; host tests and emulator gates stay local.
Linux file names are case-sensitive: [ci.md](../.claude/rules/ci.md) has the Mac reproduction.

To draw the original quit dialog in full in the retail movies package, while it is running with the resource screen loaded:

```sh
printf 'ps2_uiRetail dialog quit\n' >> build/debug/ui-movies/console.txt
```

A new retail-movies package auto-loads the screen. Existing packaged configs are
preserved: check status and issue `ps2_uiRetail load` only if not loaded; a duplicate
load is fatal. Use `execute shell|dialog` for scoped timelines with label inspection,
`movie shell|dialog|none` for inactive inspection, and `ps2_uiRetail status` for native
counters. The dialog (about 60 ms per debug PCSX2 frame) and the shell start
screen (100-140 ms) draw in full. HostFs commands and, in visible packages, the pad and
debug USB keyboard provide input.

## Verification and recorded baseline

Run emulator gates sequentially with no unrelated PCSX2 session. The runner checks
configuration and owns only the process it starts. Do not change the user's ini or
terminate their unrelated emulator. Preserve failed archives and triage EE versus
host-emulator crashes; a fresh retry is new evidence, not a passing crashed run.

| Change | Relevant existing gates |
| --- | --- |
| Geometry/GS/mask work | `make test-host`, `make test-renderer`, `make test-ui`; repeat target gates with `BUILD=release` |
| World renderer, render world seam, cooked maps | `make test-host`, `make test-renderer`, `make test-world`, `make test-map`, `make test-ui` |
| Retail resources/timelines/menu | Host guards plus `make test-ui` (one retail session per standard and every invalid-resource case), debug/release |
| Common/frame/presentation ownership | `make test-headless`, `make test-ui`, debug/release |
| Heap, declarations, scripts or containers | `make test-headless-retail` (its startup ledgers), plus `make test-headless` |
| Map loads through Common, the loading screen | `make test-headless-retail` and `make test-map-retail` |
| Game/map behavior | Existing `make test-game` / `make test-map`, debug/release; not a reason to resume standalone movement-fixture expansion |
| Documentation/path-only changes | Local links/targets, source inventory, fixture `--check`; fixture moves also use host tests and package staging |
| Include/Makefile paths, toolchain or CI | `make`, `make release`, plus the case-sensitive Linux check in [ci.md](../.claude/rules/ci.md) |

Current gates: `make test-ui`, `test-world`, `test-headless-retail`, `test-map-retail`, `test-renderer`, `test-core`,
`test-platform`, `test-common`, `test-game`, `test-map`, `test-script` and `test-host`.
Run IDs are in PORT_STATUS "Current snapshot". The 2026-10-30/31 size work has build and
ledger checks and no emulator-gate sweep recorded here.

Open (2026-12-02): release `make test-ui` fails its NTSC dialog step at HEAD too: one pixel of the
pulsing focus highlight (`x=170 y=387`) lies a column outside the region `verify_dialog_render_captures`
estimates from its frame pairs, so the reload comparison counts it. The check needs a margin or a
region that covers the pulse's full extent. The release PAL session can also stop on the HostFs
`_request_end` flake at a fixed startup read for a given ELF layout (PORT_STATUS, "The loading screen").

Previous (2026-10-20, debug only by the user's direction): the retail boot and its
startup ledgers, with host, core smoke, headless and console gates. Last feature
acceptance (2026-10-20): the original dialog drawn in full in debug/release NTSC/PAL
(then `test-retail-dialog`, now the `dialog` step of `make test-ui`), plus the font step,
renderer, console, headless and host regressions. Previous (2026-10-18): 77
authored pixel checks, three reload/input cycles, twelve malformed-resource cases,
nineteen core renderer cases per configuration and two headless cases per configuration.
On 2026-10-19 every regular target gate (smoke variants, renderer, Common, headless,
console, UI, retail fonts/movies, game, map and the script probe) passed again in both
configurations on the rebuilt toolchain, with unchanged tagged ledgers. Host regression
count is 354 plus C++ sanitizer harnesses (2026-10-21). Run IDs and screenshots are
linked from PORT_STATUS; ignored `build/test-results/` archives may not exist on another
machine.

Production has 341 direct inputs (340 objects and the VU object) and no fixture inputs/symbols; since 2026-10-30 the
whole-object link (no GC) is the gate and the runnable is a `--gc-sections` relink. The source audit
classifies 393 upstream units (271 campaign units since 2026-11-07); compile database 368 entries. Production
PT_LOAD is 4,779,884 debug / 4,063,468 release bytes (runnable link, 2026-10-31; see
[memory-budget.md](../.claude/rules/memory-budget.md)). Earlier (2026-10-20) it was about 11.2 MB. The removed authored UI peaked at 3,885,330 requested /
3,992,352 backing; full shutdown then recovered 7,424 / 7,600 bytes / four allocations (0 / 0 / 0
since 2026-11-17, when the last allocations before `main` were removed). These are
separate fixed/runtime measurements; do not sum tagged backing and committed arena
twice. Retail timeline heap acceptance uses its own 16 MiB loaded ceiling and exact warm
release baselines. The fully drawn dialog peaks at 4,412,335 requested / 4,516,500
backing bytes (debug); the shell's drawn working set is not measured yet. The retail
boot ledger is now in memory-budget.md (startup-game 13,240,094 / 16,541,204 debug).

No native target or hardware test is newly claimed by the 2026-11-02 docs audit.
Before another implementation commit, fetch, inspect the worktree and check divergence.
Commit directly on `main`, use a sentence ending in a period, and push only when asked.
