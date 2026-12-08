# Agent handover

Reviewed **2026-11-02**, after the pad and debug USB keyboard, the Campaign and
Settings screens, the merged UI gates, the removal of the authored placeholder UI, the
target rename, and the memory and release-stripping work of 2026-10-30/31 (release ELF
3.48 MB), each against the current source manifests.
This is a continuation guide; [AGENTS.md](../AGENTS.md) supplies the coding, build and
Git rules. Runtime evidence remains in [PORT_STATUS.md](PORT_STATUS.md).

## Read first

1. [Current status](PORT_STATUS.md#current-snapshot--2026-10-31), the latest
   [console charset acceptance](PORT_STATUS.md#retail-console-charset-2026-10-22), the
   [pre-rendered glyph acceptance](PORT_STATUS.md#pre-rendered-menu-glyphs-2026-10-22), the
   [paletted UI acceptance](PORT_STATUS.md#paletted-retail-ui-textures-2026-10-21) and the
   [full-dialog acceptance](PORT_STATUS.md#original-dialog-drawn-in-full-2d-6-third-slice).
2. [2D renderer roadmap](plans/RENDERER_2D_PLAN.md), especially implementation progress,
   next selected work and required mask/blend gates, and the
   [3D rendering architecture plan](plans/RENDERING_ARCHITECTURE.md), which owns the
   world renderer, VU1 programs, lighting, shadows, skinning and the asset re-export.
3. [Retail UI pipeline](RETAIL_UI_PIPELINE.md#scoped-retail-timeline-execution) and
   [developer controls](DEVELOPMENT.md#production-packages-and-controls).
4. Applicable [.claude rules](../AGENTS.md#rules-index-clauderules),
   [build inventory](BUILD_INVENTORY.md) and [reuse inventory](REUSE.md).

Dated sections in PORT_STATUS, BUILD_INVENTORY and the original inspection tables
are historical records. Do not repeat completed header/RTTI/exception/link work or
use an old source count/limitation as current guidance. Quake measurements are
reference observations until reproduced here. CLAUDE.md redirects to AGENTS.md.

## Starting state

The port is not playable. M0–M2 and the retained campaign compile/link gate M2b are
complete. M3 is partial: the separate game fixture exercises native initialization,
scripts/events and a restricted player over 331-frame reloads; the authored map
fixture covers logical models/world/PVS, collision, AAS and one idle native AI.
Production loads retail mars_city1 through Common's map change (2026-12-02, headless): `map
game/mars_city1` plays the first of the three sections the map is cooked into (M3_TODO.md,
"Sections at doors") with the player, and `disconnect` leaves it.

The user's milestones are: main menu with full 2D drawing, then pad/keyboard input,
then a level boot without the 3D view but with in-game UI, then 3D rendering. The
original dialog and the shell's start screen now draw in full. Before the shell, the user selected asset
recompression/re-export and fitting the game into 32 MiB; its first measurements are
recorded, and its first lever, paletted UI textures, is implemented (see below). Preserve the
headless/game fixtures. English is the only initial UI language. Sound playback, world
rendering, save/load and animated campaign AI remain later work. Extend existing native
renderer/UI fixtures; the user has asked to avoid adding standalone fixture programs
for each feature.

| Profile | Working behavior | Explicit limit |
| --- | --- | --- |
| Production headless | Common, native console commands, NOMAP ticks, bounded/live quit and complete shutdown; `map game/mars_city1` loads section 0 with the player through `ExecuteMapChange` and runs it, `disconnect` leaves it (exact ledgers from the second cycle, but for the ragdoll solver's tags since 2026-12-04, `make test-headless-retail`) | No input devices headless (the usercmd generator builds empty commands), no view or HUD (no catalog), no saves (M3.6), the other sections not reached yet (S8) |
| Visible map load | `map game/mars_city1`, or the menu's New Game (sign in, Campaign, New Game, Doom 3, a difficulty), draws the loading screen (the map's cooked picture letterboxed, a progress bar of the load's stages) and loads section 0, then draws the player's view through `idGameLocal::Draw` (the arrival cinematic's camera first; 2026-12-04, its unlit and lightmap-only captures match the reference), and after the cinematics (92 s) the pad drives the player through id's usercmd generator and console bindings (`ps2_pad input` scripts it, `ps2_usercmd` logs it): the gate walks through Sarge's briefing and the office's door into the corridor, its captures matching the reference; the player's HUD (the retail `hud.bswf`) draws over the view on the game's clock, its weapon icons and every text size it draws cooked (2026-12-05); doors, movers, moveables and items draw where the game holds them, the office's door caught sliding open and gating the sound walk (2026-12-05, 2026-12-06); leaving reopens the menu, signed in (`make test-map-retail`); the vertical slice (2026-12-06): `make run-game-menu` boots into the menu, New Game loads the map with its cinematics skipped (`ps2_skipCinematics`, on by default) and the pad walks the player at once, through the office's door into the corridor (the gate's menu session) | The HUD's objective screenshots (absent from the retail data) and the view's damage and tunnel overlays left out by name; entities spawned in play (a dropped weapon) and md5 models (characters, animated props) draw nothing yet; the debug keyboard's usercmd path unrun in a gate; no fullscreen effects or portal sky (they capture the frame); the in-world GUIs draw with their text and texture matrices (RENDERING_TODO R7 G2 and G3, 2026-12-06 to 2026-12-08) but for the five that play a video and two that mask through destination alpha, G4's gate next; the start room's switchable lights draw as layers (2026-12-06) but stay off in section 0, whose cut leaves out the hangar cinematic that switches them (M3_TODO; the gate switches them by hand); with the view and the HUD drawn the debug map holds 25.82 MB, 1.76 MB of heap gap left (the HUD's multiplayer sprites cooked out and id's sprite commands kept as offsets, 2026-12-06) (the reads in play wait for the background loader, M3_TODO "Reads in play"); no intro movie; Resurrection of Evil and the Lost Mission not cooked |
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

Recent implementation: the 2026-10-24 menu and device slices (`ea039bf`, `75b25f7`,
`b3ec5e3`), the UI gate merge (`76ca5bf`), the placeholder-UI removal (`1559a2a`) and the
2026-10-30/31 size work (`e49b7bb`, `8a2ce5b`, `7fe5df0`, `862e439`, `6565ac7`). Earlier:
`dd04ab0` (scoped native timelines/widget owners), `ec0df7a` (additive blending),
`ac9de81` (convex masks) and `1f045d8` (fixture consolidation). Later README cleanup is preserved. `6843948`
removed the copied Quake II Makefile; do not restore or link to
`docs/reference/quake2.Makefile`. The build does not require a sibling checkout. The
external Quake II repository remains a reuse/reference source when available.

## Next implementation sequence

Since 2026-11-03 the selected work is 3D rendering, in
[RENDERING_TODO.md](plans/RENDERING_TODO.md). R2's work items are done (the sky, the
declaration-text lever, the world texture streaming, the static mesh props merged into the world and
mid-pass texture eviction, the GUI and skinned props, the rigid entities at rest (doors, movers),
chroma subdivision and the translucent stages); the moveables and items whose models come from .def
files, texture matrices on area surfaces (the in-world GUIs apply theirs since 2026-12-08, R7 G3) and
cube-map stages are what mars_city1 still lacks; the PC reference
captures wait for R7's draws (the user's call on 2026-11-24). The R2 gate's emulator checks are in
`make test-world-retail` since 2026-11-25 (probes against the `.bproc`, the door gating sound,
exact load cycles, a frame-logged tour). Its console run came back on 2026-11-26 (PORT_STATUS,
"First console frame log": the tour from the HDD and USB, `make BUILD=release
stage-perf-world-retail`, summarised by `src/tools/scripts/frame_log.py`): mid-pass evictions and
serial frames cost the most, and RENDERING_TODO lists the fixes by what they cost the tour. Four
are in (2026-11-26): mid-pass victims no longer walk the plan, the debug keyboard is off unless
`ps2_keyboard` is set, Common frames pipeline (`ps2_pipelineFrames`) and streaming reads gather
neighbouring files; splitting VU1 from GS time remains. A later console run compares with
`frame_log.py --compare`. Load-game waits for M3, which the user chose to do before R3
(2026-11-25): Common owning a game-loaded map in production. M3 is under way as three sections
cut at doors (M3_TODO.md, "Sections at doors"): S1 to S6 are done (each section within its memory
target) and S7's headless part (M3.3's map change through Common) since 2026-12-02. Streaming (2026-11-24) loads textures
one at a time on the background loader thread, not as the planned dictionaries, which mars_city1's
measurements ruled out (RENDERING_ARCHITECTURE.md 10.5). Planned, not
scheduled: the PS2 data package repacks every asset, with no PC, Xbox 360 or PS3 data and the
declaration text in its own container sorted for loading
([IMPLEMENTATION_PLAN.md](plans/IMPLEMENTATION_PLAN.md#ps2-data-package-planned-2026-11-24)). The numbered sections below are the earlier UI
sequence, kept for its open items (screens below Campaign and Settings other than New Game and
Difficulty, hardware validation).

### 1. Asset recompression and the 32 MiB budget

Selected by the user on 2026-10-20, after the first full UI picture. The first
measurements are in
[PORT_STATUS](PORT_STATUS.md#memory-budget-investigation-ui-formats-and-the-retail-boot-2026-10-20):

- **UI pages.** PSMT8 with one CLUT per atlas image is near-lossless (47.5–55.6 dB),
  while per-page palettes band smooth gradients. Halving images never drawn above
  about 1.25× is free at the 1280×960 stage's on-screen scale (85–96% of menu and HUD
  texels). PSMT4 suits only the alpha-only fonts, which need 98 English glyphs each.
  Candidate per-screen sets are 0.1–1.2 MB and fit GS memory beside the framebuffers,
  against 1.6–15.7 MB of RGBA32 pages now. Facts and method:
  [gs-renderer.md](reference/gs-renderer.md#retail-ui-page-format-survey-2026-10-20).
- **Retail boot.** At 2026-10-20: `make test-headless-retail` reaches `NOMAP` with every retail
  declaration and the full `doom_main.script`: 13.5 MB of heap backing (14.5 MB arena)
  before any map, leaving 6.4–6.8 MB. The owners are declaration text (4.76 MB), script
  (2.83 MB), declaration objects and names (3.0 MB), container tables (1.08 MB) and
  smoke particles (0.68 MB). Per-allocation overhead accounts for 3.32 MB of the backing.
  Current ledgers (the cooked script program, multiplayer and developer code compiled out)
  are in [memory-budget.md](../.claude/rules/memory-budget.md).
- **Cooked script program (2026-11-18).** Production loads the retail program compiled on the
  host (`src/tools/script_cook`): 3.62 MB less debug heap backing at `startup-game`, 39,838
  fewer allocations and about nine seconds less boot. `make test-script-image` proves the host
  cook equals an EE compile byte for byte. Open: no production gate executes script code yet
  (production loads no map), and the game test images keep compiling scripts (compiler mode),
  so the image-mode interpreter structures run only once a production map loads; converting
  the game fixtures to cooked programs would cover them. Script threads (7,072 bytes each,
  `LOCALSTACK_SIZE` 6,144) are the next script-memory lever.

Proposed order; the user chose lever 1 first:

1. **Paletted UI textures — accepted in debug on 2026-10-21.** The user asked
   for a host C++ re-export suite with a shared texture library, everything halved for
   a first pass (PDA and pause included), English-only fonts, aggressively shared
   palettes, PSMT4 where it holds and RLE on disc. `asset_reexport` and
   `src/tools/assets/` convert the UI to GSTX ([pipeline](RETAIL_UI_PIPELINE.md#converted-textures-gstx)):
   763 KB on disc, 1.98 MB decoded for all 16 textures. The target's `PalettedImage`
   keeps pages resident. The debug emulator gates pass in NTSC and PAL; the dialog
   draws a frame in about 60 ms in debug PCSX2 (1.6 s before) with a 1.46 MB smaller
   loaded heap. Next: the user's visual pass over `build/ui-previews` (halved thin
   fonts lost their solid stroke interior), and the release gates when asked.
   **The console** draws the original `textures/bigchars` charset from the catalog since
   2026-10-22 (full resolution through `texture_policies`); the 5×7 generator is now only
   the core renderer test's fixture, and every visible package stages the cook.
   **Menu text** draws from pre-rendered glyphs since 2026-10-22, at the user's choice
   after the dialog's labels aliased ([pipeline](RETAIL_UI_PIPELINE.md#pre-rendered-glyphs)):
   `conversion.glyph_sets` lists Sarasori's six dialog sizes and four start-screen sizes,
   and four Arial Narrow sizes for the start screen. Each screen that draws more text
   logs its sizes once (`UI glyph size ... prerendered=no`); add them to the profile as
   the shell's screens come up. Since 2026-10-23 a set image holds one 1:1 band
   placement per page and each catalog entry carries its glyph's rectangle (UICT4), so a
   set grows by 20 catalog bytes per glyph and size, up to sixteen 512×512 pages.
2. Partly done on 2026-10-30/31 (smaller buffers, 16-bit event maps, BSS cuts; see
   [memory-budget.md](../.claude/rules/memory-budget.md)). Remaining, measured by
   `test-headless-retail`: a smaller tagged header or
   small-block pools, heap-string container names, a PS2-sized smoke pool and script
   limits sized to the retail program.
3. Done 2026-11-24: declarations read their text on demand from the containers
   ([PORT_STATUS](PORT_STATUS.md#declaration-text-on-demand-2026-11-24)), 4.4 MB of boot heap.
4. A retail level's logic state (entities, collision, AAS, PVS topology) beside the
   in-game movies, with `.map` brush/patch text stripped at cook time.

Record measurements for each lever before and after; prune content only with the
user's agreement.

### 2. Shell drawing: start screen drawn in full (2026-10-23)

The shell's draw features have GS paths since 2026-10-23
([GS notes](reference/gs-renderer.md#doom-swf-outlines-color-terms-screen-and-depth-masks-2026-10-23)):
line records draw as GS lines; RGB additive color terms in a fog-colored second pass;
screen (mode 4, the PC's `Cd + Cd × S`) one channel per pass with channel CLUTs; masks the
convex CPU bridge refuses go into the depth buffer, one at a time. Every primitive writes
TEST with ZTE 1. `ps2_uiRetail draw shell` draws the original shell's start screen in full
and its gate (now the `shell` step of `make test-ui`) accepts it in NTSC and PAL
([record](PORT_STATUS.md#original-shell-drawn-in-full-2d-6-fourth-slice)).

Open items, roughly in order:

- **The native screens.** Done for the start and root screens on 2026-10-23: the native
  handler fills the prompts and the carousel (item 3 below). The minimal owner's
  `draw shell` mode borrows only the admitted carousel cover and the Credits callback.
- **Text sizes.** The start and root screens' text draws from pre-rendered glyphs since
  2026-10-23 (Sarasori at heights 10, 13 and, outlined, 10 and 18; Arial Narrow at 2.5
  and 3; per standard). Later screens log their missing sizes once
  (`UI glyph size ... prerendered=no`); add them to `conversion.glyph_sets` as they come
  up. A set holds at most 32 sizes (raised from 16 on 2026-10-24, before the next
  screens; Sarasori has 14) and its image at most 16 page bands.
- **Frame cost.** A debug PCSX2 shell frame takes 100–140 ms with one timeline step per
  frame and about 330 ms on the real-time clock (up to ten steps per frame); it draws about
  1,070 triangles and a dozen masks. Every triangle writes its full state and CLUT load,
  masked content clips on the EE, and outlines draw twice as GL does. Measure release,
  then batch state.
- **Limits kept.** Two non-convex masks at once, additive alpha terms and blend modes
  other than add and screen stay refused; `runtime_ready=false` until the complete
  feature/resource contract holds.

### 3. Connect the offline native menu

Started 2026-10-23: the native `idMenuHandler_Shell`, with its press-start, root and
credits screens, owns the admitted shell (`ps2_uiRetail menu`, the `menu` step of `make test-ui`;
[record](PORT_STATUS.md#native-shell-menu-start-and-root-screens-2026-10-23)). Handlers
and movies use platform 1, the PS3 layout. Key events reach it through Common's event
loop (`ps2_uiRetail key NAME`; [record](PORT_STATUS.md#native-shell-menu-key-input-2026-10-23)):
accept signs in, the arrows move the root's focus and back returns to press-start.
The root's Quit opens Common's native confirmation through its dialog manager
([record](PORT_STATUS.md#native-quit-dialog-through-commons-dialog-manager-2026-10-24)),
and its pad button tags draw as the PS3 prompt art
([record](PORT_STATUS.md#pad-prompt-icons-in-retail-text-2026-10-24)). A `menu` package
policy boots into the menu (`make stage-ui-menu`;
[record](PORT_STATUS.md#booting-into-the-native-menu-2026-10-24)). Next, in order:

- **Other screens.** Credits, Campaign and Settings are bound
  ([record](PORT_STATUS.md#campaign-and-settings-screens-2026-10-24)), and New Game and
  Difficulty (2026-12-03, which start the campaign); the other screens below them (Load, Controls,
  Game Options, System Options) come next, each as a
  reviewed subset with its text sizes cooked. A move into an unbound screen fails by
  name until then. Entering Credits (its list read from `base/credits.txt` as it opens) draws and
  scrolls in release builds (PCSX2, 2026-11-29), but debug builds stop on the owner's
  "ancestor widget refresh unavailable" check: `updateCredits` rewrites `menuCredits` from
  a script running inside it, which the admission does not allow yet. Its text sizes
  are not cooked either (`prerendered=no`).
- **Keyboard and pad.** Done on 2026-10-24 (`src/ps2/input/`): the pad posts `K_JOY*` and
  stick keys, the debug USB keyboard posts keys and characters; polled as `quake2-ps2`'s
  keyboard is. Verified by bring-up logs in the console gate; typing and pad presses in
  PCSX2 still need a hands-on check ([record](PORT_STATUS.md#pad-and-debug-keyboard-devices-2026-10-24)).
  The original plan: ps2kbd raw non-blocking reads, polled
  every 250 ms while idle and every frame only while a key is held or within 10 s of the
  last key, with capped reads per frame. Each read is an IOP file round trip, so polling
  every frame has a real cost on hardware. Since 2026-11-26 the keyboard is off unless
  `ps2_keyboard` is set, and an idle one is read once a second, never while the loader reads
  (a console's frame log showed its reads waiting behind the loader's).

The minimal owner of the older harness modes borrows a five-slot carousel with only the
admitted Doom 3 cover and the native Credits callback. Avoid enabling all deferred
menu/online/save/video paths to satisfy one screen.

2D-7 requires a recognizable original root, at least 600 responsive frames, menu and
console transitions, quit/confirmation, stable warm ledgers and full shutdown.
Unavailable campaign/network/save/video actions must be explicit. Physical
keyboard/pad hands-on verification and real PS2 acceptance remain 2D-8.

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
