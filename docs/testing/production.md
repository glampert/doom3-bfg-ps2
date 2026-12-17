# Production package procedures

Detailed acceptance for the production ELF's packages: `make test-headless`,
`test-headless-retail`, `test-map-retail`, `test-ui`, `test-world` and `test-world-retail`. The shared rules are in
[testing-pcsx2.md](../../.claude/rules/testing-pcsx2.md).

## Headless and retail boot

- `make test-headless` / `make BUILD=release test-headless` exercise the production ELF
  with authored `src/tests/data/headless/` data. One run completes exactly 120 frames; another
  continues past 120 until live HostFs commands request quit. Require active native
  console/NOMAP state, command history, rejection of partial/oversized/control-character
  input and exact startup ledger recovery after ordered shutdown. Archives include
  production link evidence, matched images, config/input hashes and both PCSX2 streams.
  PCSX2 mirrors IOP lines into stdout and emulog; count native markers from one stream
  while checking both for crashes. Host regressions in `test_headless_runner.py` reject
  false acceptance.
- `make test-headless-retail` runs the production ELF headless with the local retail
  `_common`/`_ordered` containers hard-linked into its package (`RETAIL_DATA_ROOT`,
  default `gamedata/d3_bfg`; symlinks are skipped by the native listing) and the cooked
  retail program (`make script-cook-retail`). It requires both container mounts, the
  `Loaded 'script/doom_main.d3sp'` line, the three startup memory checkpoints in order, 120
  `NOMAP` frames and exact startup-ledger recovery. `summary.json` records each checkpoint, the
  largest tags and the loaded program's size. Debug builds also run `ps2_verifyDeclText` before
  the frames: every file declaration's text is read back from its container and held to the MD5
  its scan took (a mismatch is fatal), and the gate requires its
  `[D3BFG] DECLTEXT verified=N bytes= largest= ms= scattered_ms=` line with N above zero
  (`summary.json`'s `decl_text`; 2026-11-24: 11,947 declarations, 6,615,438 bytes in about 1.1 s;
  `ps2_verifyDeclText scattered` adds a pass that jumps across the files, 3.4 s). Debug builds then
  stage mars_city1's container, cooked entities and cooked AAS (`make map-cook-retail`) and run
  `ps2_mapdata game/mars_city1` twice (M3.1): each `[D3BFG] MAPDATA` line must show the cooked CRC
  loading the retail collision (`collision=1`, equal CRCs) and at least one AAS, every step's
  `MEMORY mapdata-*` checkpoint must be there, and the warm cycle must free back to exactly the
  ledger it began with, which is where the cold one ended (`summary.json`'s `map_data`, with each
  cycle's `MAPDATA_FREE` split; 2026-11-27, memory-budget reference "Retail map game data"). Then
  `ps2_verifyAAS game/mars_city1` loads each cooked AAS file and id's text parse of its source and
  compares every table: each `[D3BFG] AAS_VERIFY file=` line must load both (`loaded=1/1`), and the
  summary line must name at least one file and no failure, a failure being any integer that differs
  or a float off by more than a relative 1e-4 (`summary.json`'s `aas_verify`; 2026-11-28: no integer
  differs, 1,601 floats differ in their last bits, the largest by 0.000305). Both builds then load
  mars_city1 through Common three times (M3.3; `make sections-retail`, which runs the map and world
  cooks first, is a prerequisite, and the package carries the map's cooked world and its sections'
  files): `map game/mars_city1`, 20 game frames, `ps2_memory maploadedN`, `disconnect`, `ps2_memory
  mapleftN`. Each `[D3BFG] MAP loaded` line must name section 0, `in_game=1` and `player=1`, each
  `[D3BFG] MAP left` line `game_nomap=1`, and the second and third cycles must hold exactly the same
  ledgers left. Loaded, debug's every tag must match but the ragdoll solver's (`PHYSICS_AF`, `MATH`),
  whose differences must account for the whole total's (`summary.json`'s `map_change` and
  `map_change_settling`); release keeps no tags, so its loaded totals are only logged. How the
  section's ragdolls settle in 20 frames varies between identical loads with the code's layout: at
  `-Os` in debug (2026-12-04) the third load holds 1 contact constraint and 9 solver matrices fewer
  than the second (496 bytes), a layout with the physics at `-O2` 4 and 36 fewer, while `HEAD` and
  the `-O2` build matched by chance; the same 120 game frames run each cycle and the random seed is
  fixed ([TODO.md](../TODO.md), "Correctness"). Figures: 2026-12-02, debug: 8.2 s a load, 23,078,432
  bytes requested loaded and 6,471,316 left, against 3,963,085 at `startup-game`; 2026-12-03, with
  weapons' view models and collision models on first use and the debug heap's lighter poisoning: 6.6
  to 6.8 s, 21,745,255 and 6,290,904; 2026-12-04, debug's id code at `-Os`: 7.5 to 7.7 s, 21,745,591
  and 6,290,616 (`20261204T033215Z_headless_aeaf13dd261f`). After a map the
  status lines keep its game frame count, the console id's map change closed and the menu's sound
  world. Startup takes 4.4 s from the
  filesystem's start to `startup-game` since the declarations read their text on demand (7.9 s
  before; the program loads in 0.13 s); `make run-headless-retail` stages and launches the same
  package until quit. Retail data never enters the repo. Every package on the authored data
  stages the cooked headless fixture (`make script-cook`) the same way.
- `make test-script-image` (debug; `BUILD=release` for release) cooks the retail program, builds
  the `SCRIPT_CHECK=1` production variant, which still compiles `doom_main.script` at boot with
  id's compiler, and runs the retail case on it. Beyond the retail checks (with the
  `Compiled 'script/doom_main.script'` line in place of the load line), it requires one
  `[D3BFG] SCRIPT_IMAGE bytes=N fnv=X` line whose size and FNV-1a equal the host-cooked file's:
  the image the cook's writer makes of the EE compile must be the host cook's byte for byte.
  2026-11-18: 1,531,584 bytes, `aca1421d` (`20261118T032312Z_headless_230e8d44faa6`).

## Visible map load (`make test-map-retail`)

- **Debug runs on the 128 MB heap** (2026-12-12): since R4 E6 the console session's walk no longer fits
  the 32 MB debug heap (with the cooked skins and probes it runs out at the pistol's model declaration
  after `give`, 27.3 MB live), so debug `make test-map-retail` builds `HEAP_ARENA_MB=128` and runs
  `--heap 128`, setting PCSX2's `ExtraMemory` for the run; release keeps 32 MB. It passes in the emulator
  only until a memory pass brings it back. On a heap above 32 MB the console session also captures the
  game's models (below); `--screens` adds the walk past the GUIs (`make test-map-retail-guis`).
- Two visible production sessions per standard (`run_map_retail.py`; `--standard ntsc|pal` and
  `--session console|menu` for one), the console's map command first. Every capture held to a reference
  runs with the game's md5 models off (`ps2_world models off`; the menu session turns them on again for
  its slice capture). The console session runs
  on the retail containers, the cooked retail program, mars_city1's cooked game data, sections and
  loading picture (`make sections-retail`, which runs the map cook) and the cooked retail UI for the
  console (`make ui-cook` first). HostFs commands run `ps2_capture loading_<standard>.tga 500`, `map
  game/mars_city1`, 20 game frames, `ps2_memory maploaded`, the player view's captures (below),
  `disconnect`, `ps2_memory mapleft` and `quit`. The capture's permille makes it the first loading
  redraw whose bar has reached 500.
- The player's view (M3.4, 2026-12-04): with the map loaded the screen draws `idGameLocal::Draw`. The
  map opens on its arrival cinematic, whose first camera (`marscity_cinematic_cam_2`, anim `window`)
  holds one pose for 28 s while id's screen fade brings it in from black over about two seconds
  (steady 180 frames after the load in PCSX2). After 200 more frames, `ps2_world textures off` and
  `lightmaps off`, `player_<standard>.tga`, `lightmaps on`, `player_light_<standard>.tga`, then
  `textures on`. Each capture logs `[D3BFG] PLAYERVIEW capture=... eye= forward= fov=X,Y area= areas=
  batches=`; both must be there, inside the world, with an area and batches drawn. Each must match
  `world_reference.py`'s rasterization of the staged `mars_city1.section0.d3wd` from the logged eye,
  forward axis and vertical field of view (99 % of pixels, the world viewer's threshold;
  `references/` holds the references and the differences): the unlit one its vertex colours, the
  other the lightmap pass's model with the whole map's pages (`build/world/mars_city1.lightmaps.raw`;
  the section shares the map's D3TX). Then textured with the in-world GUIs
  (`player_textured_<standard>.tga`) and, after `ps2_world guis off`, without them
  (`player_textured_noguis_<standard>.tga`; R7 G4, 2026-12-08): the camera looks at the
  traffic monitoring console's screen. Each player-view capture logs `[D3BFG] GUIS` (with the drawn
  GUIs' `entities=`) and a `[D3BFG] GUIVIEW` per drawn GUI with its four world corners; projected through
  the capture's pose, every pixel the GUIs change (by more than 24 in a channel) lies within 3 pixels of
  their rectangles, 100 or more of them (`verify_gui_views`).
- The player start and the pad (M3.4, 2026-12-04): the cinematics hand the player control 5,500
  game frames into the map (the window camera's 40 s, then the hangar's 51.5 s). After 5,560 more
  frames, `player_start_<standard>.tga` (unlit) must log the player's own field of view (fov_y
  50.534, id's `g_fov` 80; a camera's means the cinematic still runs) and match the reference as
  above.
- The HUD (M3.4, 2026-12-05): at the player start, `hud_textured_<standard>.tga` (for inspection),
  then untextured and unlit `hud_<standard>.tga` with the HUD and, after `g_showHud 0`,
  `player_start_<standard>.tga` without it, from the same pose. Each player-view capture logs `[D3BFG]
  HUD capture=... movie= active= opened= draws= steps= callbacks=`: the HUD opened once with the map
  (`HUD opened`), was active, drawn and advanced at the player start with three callbacks pinned, and
  drew no more while hidden (the walk's captures keep the hidden one's draws). Every pixel that
  differs between the two captures (by more than 8) lies in the HUD's regions (fractions of the
  screen: the status panel 0-0.47 x 0.88-1, the crosshair 0.46-0.54 x 0.44-0.56, the weapon panel
  0.55-1 x 0.80-1), with 2,000 or more in the status panel and 20 at the crosshair. The walk and the
  controls run with the HUD hidden; `g_showHud 1` after.
- The start room's lights (R3's layers, 2026-12-06): at the player start, before the walk, the view
  lit by its lightmaps alone (`layers_off_<std>.tga`), then `trigger trigger_relay_41` (the debug
  build's command: the hangar cinematic's last camera, which fires it on the PC, lies in section 2, so
  section 0 never does), the view again (`layers_on_<std>.tga`) and textured for inspection. Each
  capture's `LAYERS` line gives the batches the layer phase drew and every lit layer's level; the
  start room's layer (the one holding `tim_light_3748`) must be dark before and at its full level
  after, with more layer batches drawn, and both captures match `world_reference.py`'s model with
  those layers (`load_cooked_layers`) at 99 % or more, as does the cinematic's lightmap-only capture,
  where two layers that start on draw (2026-12-06: 99.97 / 99.70 % NTSC, 99.97 / 99.73 % PAL). Release builds lack
  `trigger`: there the session sends none, and the start room's layer must stay dark in both captures
  (2026-12-08; before, release failed here).
- The walk past the screens (`make test-map-retail-guis`, `--screens`, R7 G4, 2026-12-08): the console
  session alone, on the 128 MB debug heap (`make HEAP_ARENA_MB=128`; `run_map_retail.py --heap 128` sets
  PCSX2's `ExtraMemory` for the run and restores it), since through the walk the 32 MB debug heap keeps
  0-100 KB of gap and the GUIs' page-outs tip it over at varying stops. After the pistol, `ps2_world guis
  list` logs every bound GUI's place (`[D3BFG] GUIPLACE entity=NAME/N centre= normal= width=`); with the
  HUD hidden and `noclip`, `setviewpos` stands the player level with each GUI's centre in front of it
  (0.9 of its width away, at least 24 units), facing it, nearest stop first from the corridor
  (`walk_order`); after 20 frames `ps2_world guis status` logs its `GUIS` line, `GUISTATUS` (eye and
  area) and `GUISKIPS` (candidates left out by reason), and `ps2_memory guiwalk` its ledger. Every stop
  must draw its GUI with no draw left out; the stop nearest the corridor north of the office is captured
  with and without its GUI and checked as the arrival view's. All 57 of section 0's GUIs draw at their
  stop (2026-12-10; 44 before inline GUI-only entities had a model to cull by, R7 G4);
  requested bytes run 27.23-27.91 MB (debug) along the walk; the stop nearest the corridor is the
  office's console (`tim_func_static_2627`), 52,590 / 59,779 pixels changed (NTSC / PAL), none outside.
  On a heap above 32 MB, after the pistol (2026-12-12, ENTITY_RENDERING E6), the game's md5 models, which
  every other capture of the map gate leaves out (`ps2_world models off` at its start, since the
  references draw the world alone), are turned on, textured and lit: a camera from the player start on the security
  guards behind the reception window (`ps2_world view -3629 -3440 250 -3613 -3612 222`,
  `models_npcs_<standard>.tga`; it logs no `PLAYERVIEW`), then the player's view
  (`models_player_<standard>.tga`). In debug builds each `MODELS` line (`ps2_models status`) must count
  game entities, textured batches, none dropped, and entities lit by the probes; the player's view must
  draw one through the weapon depth hack (BFG's shoulder flashlight: mars_city1's `no_Weapons` keeps the
  pistol lowered). 2026-12-12: 5 entities and 91 textured batches from the camera, 3 entities and 78
  batches in the player's view.
- The vertical slice (2026-12-06), the menu session: after New Game loads the map, cinematics skipped
  (`ps2_skipCinematics`, on by default; the console session sets it to 0 to follow the arrival
  camera), the player plays within `SLICE_START_FRAMES` (240) and walks the console session's route
  (`walk_commands`, without the sound probes) untextured, unlit and with the HUD hidden; `check_walk`
  holds each leg to the route and every walk capture matches its reference at 99 % or more
  (`verify_walk_views`); the walk's end is captured textured with the HUD for inspection.
- The walk (M3.4's gate, 2026-12-04), untextured and unlit: from the start through the office's door
  (`tim_func_door_180`, the doorway x -3820 to -3730 at y -3120) into the corridor north of it, nine
  legs of `echo "leg NAME"`, `ps2_pad input` for a time in seconds of game time (frames at 60 NTSC,
  50 PAL) and a settle, then `ps2_usercmd` and, for seven, a capture: north (a quarter turn left,
  heading 90 within 5), forward (1.4 s: y -3260 or more, x within 20 of -3630), west (a quarter turn),
  briefing (1 s west into the office starts Sarge's briefing, 35 s of cameras; after 38 s the player
  stands at its teleport `sargetele` (-3824, -3240) within 1, facing 270, the capture with the
  player's own field of view), about (a half turn to 90), doorway (0.25 s strafe right: x -3800 to
  -3740, still south of the door), approach (0.25 s forward and 0.25 s to settle, into the door's
  trigger, 60 units off its faces), opening (0.2 s later; both in the doorway's x range, still south of
  the door, looking at the door as it slides open: once open it lies in its wall pocket, outside so
  near a view) and through (2.3 s forward: in the doorway's x range, y -2900 or more, the capture's
  area not the office's 2). Full right stick turns
  4 degrees a game frame NTSC and 4.8 PAL, so the quarter turns land on 88 and 91.2. Each capture
  must match the reference from its logged pose (99 %), the reference drawing the game's rigid
  entities as the capture's `RIGID` and `RIGIDPOSE` lines say (left out when the view did not draw
  them, moved by their transform).
- The door (M3.5, 2026-12-05): the player start's capture draws no rigid entity away from its rest
  pose, and the approach's or the opening's draws `tim_func_door_180` moved (opened by the game).
  `ps2_world sound` from the start (-3632, -3416, 260) to the corridor (-3772, -3000, 260), asked
  before the walk and after the opening's capture, finds the same two areas, and the walk with the door closed is
  `s_doorDistanceAdd` (within 1) longer than with it open: idDoor's portal on the cooked world gates
  the sound world.
- Then, in the corridor, nine controls, each `echo "step NAME"`, `ps2_pad input LX LY RX RY BUTTONS FRAMES`,
  `ps2_usercmd` mid-hold (but idle) and 30 frames after the hold: idle (nothing set, on the
  ground), forward (left stick up 30 frames: `forward=127`, the eye 20 units or more along the
  heading, within 2 across), strafe (left stick left: `right=-127`, 10 or more to the left), turn (right stick
  right 30 frames: the yaw angle changes, the view yaws 240 degrees a second over the hold's game
  time, within 1: 120 NTSC, 144 PAL), look (right stick down 20 frames: the pitch 100 a second, 33.3
  NTSC, 40 PAL), jump (cross: `BUTTON_JUMP`, off the ground 8 units up, landed after), crouch (R3 60
  frames: `BUTTON_CROUCH`, crouched 20 units lower, standing 20 higher after), attack and use (R2
  and triangle: both buttons) and the flashlight (L2, a trigger axis: impulse 16, its sequence up
  one). `test_map_retail_runner.py` rejects each control's failure.
- Last, the HUD's art (2026-12-05): `g_showHud 1`, one second, `hud_end_<standard>.tga`, then `give
  weapon_pistol` and 0.4 s later `hud_weapon_<standard>.tga` (and textured, for inspection), from the
  same pose. The pickup draws the pistol's HUD icon and the ammo's name for about a second; every
  changed pixel lies in the crosshair (it turns into the pistol's), the icon (0.40-0.60 x 0.50-0.74,
  500 or more), the pickup text (0-0.2 x 0.62-0.74, 100 or more) or the weapon panel (1,500 or more).
  The session logs no `UI glyph size ... prerendered=no` (every text size has a glyph set) and no
  `SWF material left out` under `guis/`. mars_city1 keeps the weapon lowered: no ammo count draws.
- 2026-12-05, debug, with the HUD: both standards pass; the HUD changed 3,268 / 3,719 status-panel
  and 205 / 246 crosshair pixels (NTSC / PAL) and nothing else, and the player-view captures match as
  on 2026-12-04. The menu sessions open the HUD after the menu's images were released.
- 2026-12-04, debug, with the pad: both standards pass every control; the player start matches at
  99.91 %. With the walk: its captures match at 99.95 / 99.87 (NTSC / PAL), 99.99 / 99.99, 99.71 /
  99.85 (after the briefing), 99.98 / 99.98 and 99.34 / 99.42 % (the corridor, two areas drawn);
  the strafe lines up at x -3772 / -3774 and the walk ends at (-3772, -2777) / (-3755, -2779), PAL's
  87.6-degree heading drifting it east, in area 50. Each
  console session takes about 4 min (the cinematics and the briefing); the runner's watchdogs default
  to 1.5 times.
- 2026-12-04, debug: both standards match both captures at 100.00 %. With the view drawn the map
  holds 24.41 MB at `maploaded` (22.43 before M3.4): `TAG_RENDER`'s streamed packet and texture
  copies for the drawn areas, 1.98 MB in 121 allocations; heap gap 3.22 MB NTSC, 3.18 MB in the menu
  session (24.43 MB). Loads 8.5 to 8.7 s.
- The log must show that capture once (`[D3BFG] LOADSCREEN capture=... permille=N picture=1`, N at
  least 500), the load's line (`[D3BFG] LOADSCREEN map=game/mars_city1 picture=1 presents=`) with at
  least 10 redraws and every stage timed (begin, world, game, spawn, player, settle), section 0
  played with its player and left, both ledger checkpoints, and the startup ledger recovered at
  shutdown.
- The capture (the front end's 640-wide buffer: 640x448 NTSC, 640x512 PAL) must hold the cooked
  picture where the loading screen places it, letterboxed into the 640x480 virtual screen: every
  third pixel two pixels inside its rectangle against `ui_gstx.py`'s GS sampling of the staged GSTX
  at the pixel's integer coordinate, 99.5 % within 8 levels and a mean difference of at most 2. The
  bands above and below are the black clear (within 8), the bar's fill grey 199 up to the logged
  fraction and its track grey 46 beyond (within 8, three pixels clear of each edge).
  `test_map_retail_runner.py` rejects false acceptance on the host.
- 2026-12-02, debug: both standards match the picture to a mean of 0.46 levels, every sampled pixel
  within 8; the load takes 10.2 s with 54 to 58 redraws (0.57 to 0.62 s of them); 23.68 MB requested
  loaded and 7.07 MB left, against the headless gate's 22.85 and 6.24 MB (what the visible package
  holds from boot). Captures: `docs/images/game-loading-1-mars_city1-{ntsc,pal}.png`.
- The menu session (2026-12-03) boots a menu package on the same data (`stage_retail` with the movies,
  the menu policy, the retail data and the map): it waits 90 frames on the root screen, then presses
  enter for each of Campaign, New Game and Doom 3 (60 frames each), logging
  `ps2_uiRetail status` and an echo barrier after each; the shell must be on screens 1, 3, 6 and
  23 (`IDLE`), `MenuHandler.h`'s root, Campaign, New Game and Difficulty (the menu opens on the
  root since 2026-12-07; it waited on the start screen and signed in before). New Game and Difficulty are captured for inspection. It then logs `ps2_memory
  menu`, queues `ps2_capture menu_loading_<standard>.tga 500` and presses enter on Marine, and sends
  nothing more until `[D3BFG] MAP loaded` (the shell's map command runs after every queued line).
  Then 20 frames, `ps2_memory maploaded`, `ps2_world load game/mars_city1` (which must log `WORLD load
  refused: the game holds a map` once), `disconnect`, 90 frames, `ps2_memory mapleft`, a status (the
  menu back on screen 1, `IDLE`), its capture, `ps2_memory menuback` and `quit`. The map must start
  once, from the menu (no console `map`, one `Execute Map Change`), play section 0 with its player
  and be left; the loading capture is checked as above; all four ledgers must be there and shutdown
  must recover the startup ledger. `test_map_retail_runner.py` covers it too.
- 2026-12-03, debug: the console sessions as before; the menu sessions load in 11.5 to 13.0 s, at
  24.62 MB requested (peak 24.87, arena 25.55 MB committed), 15.85 MB with the menu back; their
  loading captures match the picture as the console's (memory-budget reference, "The menu's New
  Game"). Later that day, with the dictionary, weapons' view models and collision models on first
  use and the debug heap's lighter poisoning: the console's load 7.7 to 7.8 s at 22.43 MB, the menu's
  7.6 s at 22.45 MB (arena 23.36 MB committed): the menu's spawn is no longer slower.
- 2026-12-04, debug with id's code at `-Os`: the same ledgers (the console's 22.43 MB, the menu's
  22.45 MB), loads of 8.3 to 8.7 s (PCSX2 charges `-Os`'s extra instructions), and 1.04 MB more heap
  gap with the map loaded (the menu's 4.91 MB against 3.87): the loaded image is that much smaller
  (memory-budget reference, "Executable size: code no data reaches, debug at -Os").
- By hand: `make run-game-menu` (after `make ui-cook`; `BUILD=release`, `CONSOLE_STANDARD=pal`)
  stages the same menu package under `build/<config>/game-menu/` and launches it
  (`stage_retail_ui.py --retail-data DIR --map game/mars_city1`). Staging empties its `console.txt`,
  so lines appended in an earlier run do not replay. With the map loaded the screen draws the
  player's view (the arrival cinematic's cameras first); `ps2_world view EYE TARGET` replaces it with
  the viewer's camera until `ps2_world off`, and `disconnect` reopens the menu.

## The characters' walk (`make test-map-characters-retail`)

`run_map_characters.py`, ENTITY_RENDERING E6 (2026-12-12): mars_city1's first section on the 128 MB debug
heap (`make HEAP_ARENA_MB=128`; the runner sets PCSX2's `ExtraMemory` for the run and restores it), the
cinematics skipped, the HUD hidden and the game's models on. About two minutes per standard.

- **Listing:** 140 frames after `map`, `ps2_models game` logs every spawned entity an md5 model draws
  (`[D3BFG] MODELPLACE entity= class= model= hidden= bounds= yaw= anims= pose= hands= time=`: its bounds in
  the world, the animation each channel plays, an FNV-1a hash of its joints, its hands' joints in the world). The walk stops at the shown
  `idAI` entities (heads, props and the player's weapons draw with them).
- **Stops:** sixteen candidates per character (eight ways round from the way it faces, at 1.3 times its
  size, at least 56 units, and at 0.6 of that), the eye at three quarters of its height; one
  `ps2_world trace` from the character to each picks the first unblocked (`choose_stops`). With `noclip`,
  `setviewpos` stands there facing it, nearest stop first from the player start; after 40 frames
  `ps2_models game NAME` and capture `character_NN_a`, `ps2_models status`, then 30 frames later the pose
  and capture `character_NN_b` again. Two close-ups follow, 12 frames each: `character_NN_face` 26 units
  in front of its head (its `NAME_head` attachment's bounds) and `character_NN_hands` 30 units in front of
  the hand nearer the stop (`hands=`, the `Rhand` and `Lhand` joints in the listing's pose). After each
  capture `ps2_world textures status` logs the arena, kept per stop in the summary (`textures`).
- **Flash stops:** after the characters, each shown prop with muzzle flashes (`FLASH_MODELS`, the
  machine guns) from its holder's stop (the nearest character): `flash_NN_off`, `ps2_models fire NAME`,
  two frames, `flash_NN_on`, then `ps2_models status`, whose `MODELS` line must count sprite batches
  (`sprites=`). A prop whose holder the listing shows walking is left out (`walking_holders`): the stop
  would find him gone. 2026-12-12: one prop per standard (the p90 marine's), the other's holder walks.
- **Blob shadows** (2026-12-15, [CHARACTER_SHADOWS.md](../plans/CHARACTER_SHADOWS.md) SH1): at the wound's stop,
  game time stopped, `blob_off` with `ps2_shadows 0`, then the wound's `wound_off` with blobs on. The stop's
  `MODELS` line must count a blob (`blobs=`), and between the two captures at least 100 pixels must darken by
  more than 2 levels and none brighten (`verify_blob`). Between them `planar_on` with `ps2_shadows 2` (SH2): the stop's
  `MODELS` lines must count a planar shadow (`planar_shadows=`), and against `blob_off` at least 100 pixels darken, none
  brighten. Then the light shadows (SH2b): the debug eye light on and held at the stop (`ps2_world projector hold`), the
  camera turned 45 degrees round the character, `light_off` with `ps2_lightShadows 0` and `light_on` with `1` (then `0` again):
  the `MODELS` line must count one (`light_shadows=`), at least 50 pixels darken and at most 256 brighten (where two
  surfaces tie in depth, a seam or a silhouette, the light's image walk lets the last one's light win).
- **`--lod auto|base|coarse`:** `ps2_world lod` (debug) for the run: `base` pins every area and model
  texture to its base level, `coarse` to its smallest (the check that the GS honours `TEX1`).
- **Pass:** every listed character's stop ran, with two pose lines and a `MODELS` line counting a game
  entity, textured batches and nothing dropped, and every flash stop drew its flash; production shutdown recovers the startup ledger. The
  summary lists the characters whose pose hash did not change (`still`) and the pixels changed between
  each pair; both are reported, not required.
- **2026-12-12, NTSC and PAL:** 18 characters, every stop unblocked, all drawn textured; 15 animate between
  their captures. The three still ones hold a pose: Sarge at the end of his skipped cinematic's
  `sargecin_start` and the two folded sentries. Each pair differs by 180-41,000 pixels (NTSC; the most where
  a walking character crosses the view). `docs/images/game-characters-walk-ntsc.png` is the walk's first
  captures.

## Measuring a map that does not fit (`run_mapspawn.py`)

Not a gate: a survey of what a retail map needs while it is larger than the console's heap (M3's
memory plan). `make HEAP_ARENA_MB=128` builds a debug production variant in `build/debug-heap128`
whose heap takes up to 128 MB (32 to 128; debug and production only, the normal trees untouched).
PCSX2 gives the EE 128 MB only with `[EmuCore] ExtraMemory = true`, which the shared `PCSX2.ini`
must not keep: `python3 src/tools/scripts/run_mapspawn.py --heap 128` refuses a running PCSX2, sets
it for the one run and writes the file back as it found it once the emulator is gone. It stages the
retail headless package with the map's cooked game data (`make map-cook-retail`) and, when they
exist, its D3WD and D3TX (`make world-cook-retail`), runs `ps2_mapspawn MAP FRAMES`, and prints
each checkpoint's `MEMORY` ledger with its time, the md5 animation cache (`ANIMS`) and the largest
tags after the spawn. `--noworld` skips the render world, `--verify-anims` holds every loaded
animation's frames, read on first use, to id's whole read of its file (`ANIM_VERIFY ... differences=0
failures=0`), `--guis` lists the window GUIs after the frames (`GUI_RESIDENCY`
loaded and paged-out counts, a `GUI` line each, each source's heap cost and build time) and pages
every one out and in both ways, which must leave its save image unchanged (`GUI_PAGING ...
differences=0`; it leaves them all loaded, so the shutdown checkpoints that follow count every GUI),
`--collision` lists the collision models after the frames (a `COLLISION_MODEL` line each: id's
structure counts, bytes and the spawned entities' clip models using it; inline brush models are
named after their entities, model files by path), `--verify-collision` loads the map with id's
collision trees (`ps2_cmLeafItems 0`) and runs translations, rotations and contents tests against
each model file's model before and after collapsing its tree (`COLLISION_VERIFY` a model,
`COLLISION_VERIFY_TOTAL`: differences by kind, hits gained or lost, the largest end position change
and the time of each set), `--collision-hash` hashes every collision model's answers to fixed
translations, rotations, contents and contacts tests (`COLLISION_HASH` a model, `COLLISION_HASH_TOTAL`)
to compare two builds of the collision code, `--clip-hash` hashes the game's clip world (the world
model and every linked clip model) around each of the cooked world's folded entities, after the spawn
and again after the frames (`CLIP_HASH step=spawn|frames` an entity, with its hits on other entities,
`CLIP_HASH_TOTAL`), and `--no-fold` spawns those entities as id does (`ps2_foldStatics 0`): the two
runs must give the same totals,
`--section N` spawns one section of a sectioned map (`ps2_mapspawn ... section N`, its
`<map>.sectionN.d3me`, `.bcm`, `.aas48.d3as` and `.d3wd` from `make sections-retail`),
`--section-hash` hashes its world model's answers to tests inside it (`SECTION_HASH`; run it again
with `--before "ps2_sectionCollision 0"` for the whole map's collision, and the hashes must match),
`--aas-hash` its AAS's routes there (`SECTION_AAS_HASH`; with `--before "ps2_sectionAAS 0"` the
routes must match, and the costs may differ through a cut door's cluster portal),
`--before`/`--after` add console lines (`--before "ps2_animCache 256"` makes the cache unload), and
`--summarise LOG` reads an earlier run's `stdout.txt`. Without `--heap` it runs
the ordinary debug build, where mars_city1 runs out of memory.

2026-11-29, mars_city1 with the render world and 60 frames: 49.75 MB requested after the spawn
(65.68 before the animations' frames waited for their first use), 13.0 s of spawn; the same 2,118
entities, 2,111 spawned, and the same warnings as the 2026-11-28 survey; `ANIM_VERIFY anims=414
differences=0 failures=0` with a 256 KB cache. With the window GUIs paged by distance (later the same
day): 42.79 MB, 24 of 96 GUIs loaded at the player start, `GUI_PAGING rebuilt=96 restored=96
differences=0`. 2026-11-30, with the cooked world's 328 folded func_statics: 37.74 MB after the
spawn, 1,698 entities spawned and 328 folded (301 clip models), and `CLIP_HASH_TOTAL` 9bfeb000 after
the spawn and 190d4528 after the frames with and without `--no-fold` (31,488 tests). With the map
file freed after the spawn (the same day): 37.28 MB after the spawn, the same hashes. With the
world's packets streamed by area (the same day): 33.50 MB after the spawn (the spawn draws nothing,
so no packet is read), 8.94 MB after the world's load, the same hashes.

## Input devices

- Every visible package brings up the pad at presentation startup and logs `[D3BFG] INPUT
  devices pad=N keyboard=off`, then an `INPUT` status line with `ps2_status`. The debug USB
  keyboard is off unless `ps2_keyboard` is set (2026-11-26), in a package's `d3bfg.cfg` or from
  the console: its driver then starts on the next frame, once per process (`[D3BFG] INPUT
  keyboard started=1`). In PCSX2 the emulated DualShock2 connects in analog mode and the `hidkbd`
  USB keyboard opens; the gates press nothing, so no device event reaches them. The idle keyboard
  is read about once a second, never while the loader reads. The keyboard's modules load from the
  package's `irx/` (staged from `$PS2SDK/iop/irx`) through the IOP boot (`iop_boot.cpp`),
  logged `[D3BFG] IOP started host:/irx/usbd.irx`; a module that fails only disables that
  device. The pad opens both ports and logs the one it connects on (`INPUT pad connected
  port=1 analog=1`). `make test-world` sets `ps2_keyboard` before its load and requires the
  driver to start and poll, then no more polls once it is cleared.

## Console storage boot

No gate covers it: the runners need HostFs, which takes the `host:` path. To run the USB path in
PCSX2 by hand:

1. Make a FAT32 image holding a visible package's `d3bfg.elf`, `base/`, `irx/` and
   `presentation.cfg` at its root: `hdiutil create -size 64m -fs 'MS-DOS FAT32' -layout
   MBRSPUD -volname D3BFGTEST -srcfolder <folder> -format UDTO -nospotlight usb.cdr`, then
   rename it to `usb.img` (the format gives raw MBR/FAT32 sectors).
2. With PCSX2 closed, back up `PCSX2.ini`, set `[EmuCore] HostFs = false` and `[USB2] Type =
   Msd`, `Msd_subtype = 0`, `Msd_ImagePathMsd = /absolute/usb.img` (USB1 can stay `hidkbd`).
   PCSX2 opens the image as raw 512-byte sectors, read/write. Leave `[DEV9/Hdd] HddEnable`
   off: a package on the hard disk wins over USB.
3. `PCSX2 -batch -logfile <log> -elf <any copy of the ELF>`, at normal priority. The `host:`
   probe misses, the boot resets the IOP, and HDD is skipped when DEV9 has no disk.
4. Close PCSX2, then restore the backup: PCSX2 rewrites the ini on exit.
5. A debug package leaves `d3bfg.log` on the image: `hdiutil attach -readonly -nomount -imagekey
   diskimage-class=CRawDiskImage usb.img`, then `mount -t msdos -o rdonly /dev/diskNs1 <dir>`.

PCSX2 launches the ELF from its host path, longer than a package folder may be, so the image holds
the package at its root; a console launch also searches the ELF's own folder first.

**The hard disk in PCSX2** (quake2-ps2's recipe; not yet run with Doom): set `[DEV9/Hdd]
HddEnable = true` and `HddFile` to a PCSX2 HDD image. Format a new image with uLaunchELF's HDD
Manager, create a main PFS partition (`+D3BFG`, say), copy the package folder into it, and with
`HostFs = false` launch the ELF from uLaunchELF. The game resets the IOP and mounts PFS itself (the
launcher's mount does not survive), and should log the package on `pfs0:` with its partition.
`hdd0:+PART:pfs:/dir/d3bfg.elf` and `hdd0:/+PART/dir/d3bfg.elf` launches keep the launch
partition; a bare `pfsN:` path falls back to enumerating the partitions. A debug build's
`d3bfg.log` there exercises the `fileXioSync` after each close. quake2-ps2's emulated PFS boot
(2026-10-07) loaded noticeably faster than its USB one.

**2026-11-17** (debug, NTSC console package): `reset the IOP in 63 ms; module loader patched to
load from EE memory`, the ten modules started, `ps2dev9 didn't start (id 27, result 1)` with no
disk attached, `package on mass0: after 600 ms of waiting for the drive`, 190,784 bytes of boot
data returned to the heap at 757 ms with 1,228 KB of IOP memory free, `ps2kbd` loaded from
`mass0:/irx/ps2kbd.irx`, `INPUT devices pad=1 keyboard=1`, the pad connected on port 1 in analog
mode and `Main loop ready; native game and visible console active`, with the boot report in the
engine console. The first try stopped at `logical renderer requires a stage-free default
material`: through fileXio, `closedir` returns the IOP's close result (2 for every bdmfs_fatfs
directory), which `fs::List` took for a failure, so no declaration file was listed; it now
fails only on -1. The hard disk path (from `quake2-ps2`, whose PFS boot ran in PCSX2 on
2026-10-07) has not run here.

**2026-11-22** (debug, the mars_city1 viewer as a USB package, `d3bfg.cfg` carrying the viewer's
commands): the first console run stayed on a black screen with no drive activity, a hang before
the drive's driver mounted it, with nothing to say where. Debug builds now print the log on screen
during the boot and write `d3bfg.log` to the package folder (`ps2/debug/log_mirror`). In PCSX2 the
package booted from the image, loaded the map and started the fly camera, and its `d3bfg.log`
(164 lines) held the whole boot from the exception handlers' line; an image with no package
showed the IOP report on screen through the drive wait, then the red fatal screen. The second console run's
`d3bfg.log` stopped after `RETAIL catalog ready`, in the input bring-up; PCSX2 then logged
`Thread (thid=..., #3) stack overflow ... Stack size = 800 ... Module Name = Moldule_File_loader`
as LOADFILE read `mass0:/irx/ps2kbd.irx` and hung there too, which an earlier emulated run had
survived. Loose modules now start from EE memory: two emulated USB boots reached the fly camera
with `pad=1 keyboard=1` and no overflow.

**2026-11-23** (debug, the same package with 6d845c8's ELF): the third console run booted from USB,
loaded mars_city1 and flew through it with the pad, the first run on hardware. Its `d3bfg.log`
(170 lines): `reset the IOP in 171 ms`, the package on `mass0:/d3bfg` after 600 ms of waiting
for the drive, PADMAN's RPC server up at once, `ps2kbd` started from EE memory in 49 ms,
`INPUT devices pad=1 keyboard=1`, `Main loop ready` at 6.5 s (each logged line costs about 30 ms
on the drive, so most of that is the log), the D3WD (3,234,032 bytes) loaded in about 5.0 s and the
D3TX (2,713,792 bytes) in 4.3 s (about 0.65 MB/s, the load's own work included), and `GS claim GIF_STAT=00000000` at both claims.

## UI session (`make test-ui`)

- `make test-ui` / `make BUILD=release test-ui` run every UI screen in two emulator
  sessions plus the invalid-resource processes. `run_ui_session.py` launches one
  production session per standard from a package whose `presentation.cfg` reads `ntsc menu`
  or `pal menu`, and drives ten steps through HostFs: `boot` (the menu the policy opened),
  `console`, `fonts`, `inactive` and `execution` (the movies), `dialog`, `shell`, `menu`
  (three handler loads), `screens` (Campaign and Settings) and `quit`, whose dialog accept
  ends the session right after the final capture. Each step opens with an
  `echo <id>_<step>_begin` barrier and ends with `_end`; its checks read only its slice of
  the log (boot from the log's start, quit to its end), and each step has its own watchdog.
  Images a step opens stay warm for the rest of the session, so later steps'
  `RETAIL textures` counters include them: after the boot, every step sees the menu's
  images. Session checks span the slices: the boot policy, barrier order, one presentation
  per Common frame, no unreviewed screen, no unrendered glyph size outside the
  `inactive`/`execution` steps (their isolated English labels draw at the movie's largest
  text height through native quads, and a size logs once per session), the final capture
  drained by the dialog's quit and exact startup-ledger recovery. Sessions run in the front end's
  display mode: 640 wide, FIELD, the default 32/32 preference drawn as 32/16 (`GS ready NTSC
  640x448 FIELD PSMCT32+PSMCT16S/Z16S fixed_vram=2293760`), with captures 640 wide and the menu's
  glyph sets cooked for that width. The texture range the first `GS ready` line leaves decides the
  eviction policy (`run_ui_session.texture_range`): below 1,900,544 bytes, the smallest measured to
  hold the whole session (PAL's 1,572,864), screens evict and upload textures again when they
  change, and the step classifiers accept evictions and uploads across screens and reloads (the
  held dialog between its two captures still uploads nothing), and the session allows at most
  `EVICTION_LIMIT` (48) evictions in all (PAL 23 at 640, 2026-11-06; 33 with the menu's Mars frame, 2026-12-07, all on screen changes; none since the start screen's sprite and covers left the cook, the same day; 9 with the shell's logo at full resolution, 2026-12-08, all in the harness's movie reloads, none on the menu's screens); NTSC must evict nothing. A debug NTSC session
  takes about 470 s: boot 93, console 5, fonts 15, inactive 11, execution 62, dialog 8,
  shell 40, menu 107, screens 63 and quit 53. `summary.json` records
  each step's verdict, captures and duration. Then `run_retail_ui.py` and
  `run_retail_movies.py` run their 5 and 13 invalid-resource cases, each ending in its
  expected fatal in a fresh process. Release runs 11 movie cases: `movie-budget` and
  `movie-native-alias` fail through run-time script checks, which only assertion builds
  have, and release logs no `SWF dependency` traces, so the steps skip those checks. (The placeholder authored SWF session and its 12
  cases were removed with the authored UI on 2026-10-29.)
- The console step exercises the production ELF visibly in NTSC and PAL. Startup policy is selected by package-root
  `presentation.cfg`; `make stage-console` defaults to NTSC and `CONSOLE_STANDARD=pal`
  stages PAL (`ntsc menu`/`pal menu` boot into the native menu; `make stage-ui-menu`). Every visible package stages the cooked retail catalog from
  `UI_COOK_OUTPUT` (`make ui-cook` first); the console draws the original charset from
  it. Once the boot step has released the menu, the step submits and replays native edit
  history, closes/reopens the real console and checks an edited input line, with
  redraw-only requests for each Enter. The edit capture checks the translucent/uncovered
  background, the cyan border and 24 input-line probes derived from the cooked charset
  (`console_capture.expected_probes`): the strongest ink and one hole per character of
  `]echo pending`, each accepting the colors the converted texture can produce within
  half a texel of its projection, plus the gap between the words. The TGA,
  input/config/data hashes and matched production evidence are archived. Inspect
  images as well as logs; this proves console presentation, not SWF/menu or hardware
  acceptance. Run all emulator targets sequentially in isolated sessions.
- The `inactive` and `execution` steps check inactive dictionaries and executable
  native shell/dialog timelines. Each has four phases, which each run at least 120
  frames: shell, dialog, shell return and another shell load; captures are named
  `movie-<step>-<phase>.tga`. Check native dictionary/
  font/text counts, all 9,097 English entries, source-derived integer text widths and
  at least two glyph/color probes per label. Each probe accepts the colors the converted
  font can produce within one texel of its projected position (sound bilinear bounds,
  strongest first), plus the existing channel tolerance of eight within one projected
  pixel for GS raster rounding. Inspect both styles and
  standards. Shell reload captures must match; warm dialog captures must match. Only
  the documented NTSC cold/warm final-T bottom edge admits four changed pixels with
  channel delta at most 25, within the source-derived glyph row/bounds. Source probes
  stay unchanged. Inactive loaded ledgers remain exact after lazy binding. Executable
  movie ledgers can vary with animation frames: compare exact post-release warm ledgers,
  retain the 16 MiB loaded-heap ceiling and require full startup recovery at shutdown.
  HostFs adds every non-ps2 command to history before executing the batch: clear history
  before the final unload, or the future long echo identity contributes a transient
  64-byte string to its release checkpoint.
  The `RETAIL textures` counters must equal the open converted images exactly (images,
  pages, CLUTs, pixel and metadata bytes, computed from the cooked GSTX files): fonts
  and their glyph sets (a font's set opens with it), plus each movie atlas loaded so
  far, plus the Doom 3 cover once the shell executes, plus what earlier steps left warm.
  Triangles rise, evictions stay zero and uploads stay fixed after the first phase. Executable
  phases require fresh real callback/owner traces and bounded hierarchy/work counters.
  Twelve fresh processes reject bad profile, missing movie, corrupt movie/English bytes (one
  character of the cooked dictionary's first value, which only the profile's checksum refuses),
  oversized counts and init actions. Count/init cases recompute FNV to reach storage
  preflight. Placement/opcode/branch/operand cases reach execution preflight; a valid
  infinite loop and an alias to a different native service reach their runtime guards.
  The minimal owner uses
  the real Credits callback (the start screen's carousel left with its sprite); shell navigation is
  covered by the `menu`, `screens` and `quit` steps below and New Game's path by
  `make test-map-retail`, while the other screens below Campaign and Settings and physical PS2
  acceptance remain pending.
- The `dialog` step draws the original dialog in full with Common's quit message: one 120-frame load and
  two 30-frame warm reloads. Each load needs exactly one draw admission matching the
  inventory (ten masks; no outlines, screen blends or additive color), the native quit
  owner state and English options, dialog script dependencies, rising draw/mask/texture
  triangle counters, texture counters equal to the fonts, their glyph sets and the
  dialog atlas (with what earlier steps left warm), zero
  evictions, the same upload count at every capture of all three loads,
  identical warm release ledgers. Two captures ten frames apart locate the looping focus highlight;
  every other pixel must match across all loads, and frames must show textured detail.
  The `dialog-alpha-add` negative re-places the first root character with an additive
  alpha term, the one color term without a draw path, and requires the specific
  draw-admission fatal. Resident paletted textures draw a frame in about
  55–60 ms in debug PCSX2 (streamed RGBA pages took about 1.6 s); since the dialog's text
  draws from pre-rendered glyphs, frames take about 40 ms. Closing the window (local settings skip the
  shutdown confirmation) ends the VM cleanly; the runner reports "emulator exited with
  status 0 after N s" as the session end. That is an interrupted run, not a target fault.
- The `shell` step draws the original shell in full through `ps2_uiRetail draw shell`: one 120-frame load and two
  30-frame warm reloads on the fixed-step clock (`ps2_uiRetail clock fixed`: 1/60 s per
  Common frame from the native activation time), so both warm reloads reach identical
  frames and their captures must match exactly. Each load needs a draw admission equal
  to the inventory (masks, outlines, screen placements, additive placements), the minimal
  Credits owner, rising triangle, mask, depth-mask, line, screen and color-term
  counters, textures equal to the fonts, glyph sets, charset and shell atlas,
  three channel CLUTs per atlas CLUT, zero evictions, fixed uploads and identical warm
  release ledgers. A debug PCSX2 frame takes 100–140 ms on the fixed clock. Every text size the
  shell draws is cooked, so its runs log no `UI glyph size` line. The owner does not run the native
  screens, so placeholder prompts and labels show: compare captures with the menu's
  expected state, not the PC's interactive one.
- The `menu` step opens the menu through the native shell handler (`ps2_uiRetail menu`) on the fixed clock and drives
  it with key events (`ps2_uiRetail key NAME`): one 120-frame load and two 30-frame warm
  reloads. Each load captures the root screen (a), presses down and captures Settings
  focused 30 frames later (b), presses accept and captures the Settings screen 60 frames
  later (c), then presses back and captures the root 60 frames later (d). The
  first load uses keyboard keys (enter, down, escape), the warm reloads pad buttons
  (cross, dpad_down, circle). Each capture needs the handler's screen, session and root
  focus (1/IDLE/0, 1/IDLE/1, 13/IDLE/1, 1/IDLE/1), platform 1, four admitted
  callbacks and exact menu event counts (0/0, 2/2, 4/3, 6/4 received/handled: a released
  button has no handler, a scroll handles both halves), plus the shell's draw admission,
  textures and channel CLUTs, rising draw counters, zero evictions and fixed uploads. No
  `UI glyph size` line may appear. Warm releases must match and both warm reloads'
  captures must match pixel for pixel. A key issued in the frame of a `ps2_capture` runs
  before that frame draws, so `wait 1` separates each capture from the next key. The last step, `quit`, is one load that ends the
  session through the native quit dialog: on the root (a), dpad_up wraps its focus to Quit
  (b), cross opens Common's confirmation (c, Accept and Cancel), dpad_right focuses
  Cancel (d) and cross closes it (e), cross reopens it (f) and a final cross accepts,
  quitting the game right after the queued final capture; the runner sends no `quit`.
  Each capture needs the screen, session and focus plus the event counts and dialog
  state (`dialog=1 quit=2` while shown); a dialog takes both halves of every key until a
  choice closes it. Require one shell and one dialog draw admission, the shell, dialog
  atlas, fonts, glyph sets and charset resident with the channel CLUTs, the
  dialog's layout services after it opens, one copied choice call each for Cancel and
  Accept and one release after the final capture. The dynamic
  dialog binds neither Escape nor circle to cancel; its options take focus left to
  right. Its `<JOY1>` prompt draws as the PS3 cross art, and no `UI glyph size` line may
  appear; the dialog and shell steps require none either, and their textures
  include the eight prompt images a drawn movie loads. The first step, `boot`, drives the
  menu the package's `menu` policy opened at startup on real time, with no load or menu
  command sent: it captures the root screen 120 frames after the startup echo, Campaign
  60 frames after enter and the root 60 frames after escape, then unloads. It
  requires `BOOT presentation=<std> menu=1`, both draw admissions before the startup
  echo, the startup status with the console closed, `clock=real`, the handler's screen,
  session, focus and event counts, the resident textures, no unrendered size and one
  release after its last capture. The `screens` step opens the menu on the fixed clock
  and, from the root (a), enters Campaign (b),
  moves its focus (c), returns (d), moves the root's focus to Settings (e), enters it (f),
  moves its focus (g) and returns (h), capturing each: it requires screens 3 and 13 with the
  expected focus and event counts, no `shell capability unavailable` line, no unrendered
  size, rising draw counters, the resident textures and one release. The menu is warm by
  the `screens` and `quit` steps, so their roots wait 30 frames, not 120.
- The `fonts` step (after `make ui-cook`) and five fresh-process resource failures
  check the retail fonts. Seven phases draw five native English fonts, return to the first and reload it, each for
  at least 120 frames. Check all three legacy metric pairs, glyph ink/hole probes bounded
  by what the converted font can produce within one texel, stable reload captures, the
  `RETAIL textures` counters (the five converted fonts with their glyph sets plus what
  earlier steps left warm, rising triangles, zero evictions, no uploads on the warm
  reload); the retail cycle counts every load of the session, so the step's are relative
  to its first. Reject bad
  catalog headers, missing/mutated font data, a texture whose tables differ from the
  catalog and a corrupt page block; paletted images verify every page at load, so all
  five fail before any loaded state or presentation. A corrupt catalog header fails at
  presentation startup, when the catalog opens for the console charset, before the
  package config echoes the run identity.
  Inspect all five fonts in both standards; proprietary captures and cooked files
  remain under ignored `build/`. This proves the resource screen, not a retail SWF,
  Shell navigation or physical PS2 performance. `make run-ui-fonts` launches it;
  append `ps2_uiRetail font 0` through `font 4`, `status` or `quit` to its console.txt.

## World session (`make test-world`)

- `make test-world` / `make BUILD=release test-world` (after `make world-cook` and
  `make ui-cook`, which the target runs or needs) run `run_world.py`: one production
  session per standard from a visible console package on the authored headless data, with
  `src/tests/data/graybox_map/materials/graybox.mtr` and the cooked
  `build/world/graybox.d3wd` staged under `base/`. No `.proc` is staged: the render world
  must take the D3WD.
- HostFs commands close the console, set `r_znear 4` (the GS gate's near plane), run
  `ps2_world load maps/graybox` (the `[D3BFG] world maps/graybox.d3wd: areas=2 surfaces=18
  batches=30 portals=1 nodes=11` line and `WORLD loaded areas=2 portals=1`), then three
  `ps2_world trace`s through the area models' s16 mirror (room 0's floor at fraction 0.5
  facing up, the divider's post at 0.46 facing -x with `trim`, the open doorway a miss,
  each within 0.002), and two `ps2_world decal`s: a 48-unit square straight down onto room 0's
  floor at (-100, 300, 0) and one into the open doorway at (-100, 0, 64) facing +x, where no
  surface lies within its 8-unit depth. `ps2_world decals` must then report none: a decal is
  queued until a view sees its entity (`scene::RenderView` builds it, as id's model pass did).
  The graybox materials are `{ solid collision forceOverlays }`: without stages id refuses them
  decals.
- Six views, each `ps2_world portal 1 open|closed`, `ps2_world view EYE TARGET`, a capture
  two frames later and a `ps2_world status` two frames after that, between echo barriers.
  The status must report the view still drawing, the start area and the areas and batches
  the portal flow let it draw: `room0`, `room1`, `doorway` and `clip` (the doorway at the
  screen's right edge, partly behind the camera) 2 areas and 30 batches, `away` (facing room
  0's far wall) and `closed` (the doorway camera with the portal closed) 1 area and 16 batches.
- Captures: `room0`, `room1`, `doorway` and `clip` are the GS gate's cameras and must
  show its reference pixels at the capture's width (`renderer_capture.WORLD_SCENE_PIXELS_640`
  for production's default, `WORLD_SCENE_PIXELS` at 512, both written by
  `src/tools/scripts/world_reference.py` and 8-bit colours stored as each profile keeps them;
  its `--compare` matches a whole capture, which the point checks cannot, and a capture with
  room 1 missing behind the doorway scores 98.7 %, good ones 99.5 to 99.9 %); `closed` must equal `doorway` everywhere
  outside the doorway's screen rectangle (the opening seen from 436 units plus 3 pixels,
  centred on the frame), differ on at least half of it and show the clear colour (16, 24, 40)
  at the centre.
- Frame-buffer profiles: the package boots in the front end, whose `GS ready ... 640x448 FIELD
  PSMCT32+PSMCT16S/Z16S fixed_vram=2293760` (PAL `640x512`, 2,621,440) is the default 32/32
  preference drawn as 32/16. The load switches to the preference by itself: the `ingame` step must
  log one `[D3BFG] GS display 640x448 FIELD bits=32/32 PSMCT32/Z16S fixed_vram=2867200
  texture_vram=1327104` (PAL 3,276,800 and 917,504). The six views run there, then
  `ps2_frameBufferBits 16/16` switches live (`bits=16/16 PSMCT16/Z16`, NTSC 1,720,320, PAL
  1,966,080) and they run again as `<view>-16`; `ps2_frameBufferBits 32/16` (`bits=32/16`) draws
  `doorway-32-16`, and `ps2_frameBufferBits 32/32` back draws `doorway-32`. Every capture line
  carries the draw buffer's `bits=` (32 in 32/16, whose capture reads the 32-bit draw buffer).
  32-bit captures are checked against the exact reference colours within 2 levels (PSMCT16's model
  allows 8), the closed doorway against the exact clear colour; `doorway-32-16` and `doorway-32`
  must be byte-identical to the first `doorway`.
- Display modes: `ps2_resolution 0` must log one `GS display 512x448 FIELD` line (`512x512`
  PAL) and `doorway-512` must show the GS gate's 512-wide reference pixels; `ps2_resolution 1`
  back, and `doorway-640` must be byte-identical to the first `doorway`. Then `ps2_interlace
  frame` (`GS display 640x224 FRAME`, `640x256` PAL; fixed VRAM 1,474,560 / 1,638,400 at 32/32)
  and `doorway-frame` is captured at the half height and must show the 640-wide reference pixels,
  each at half its row (the camera's 4:3 field of view makes it the same picture at half the
  lines); `ps2_interlace field` back, and `doorway-field` must match the first `doorway`. Then
  `doorway-nofill` draws the same view with `ps2_world fill off` (2026-11-26): every pixel but the
  first must keep the clear colour, since the GS draws into a one-pixel scissor. Each
  step changes one cvar (`run_world.switch_command`); the expected line comes from
  `renderer_capture.frame_size` and `fixed_vram_bytes` for the session's standard. Every view
  keeps its culling counts. After `ps2_world unload` the session is back in the front end: the
  `frontend` barrier's span must hold one switch back to 32/16, and no display change may happen
  outside these steps.
- Decals: after the views, `ps2_world decals` must report one entity (area 0's model) whose
  decals cover the floor square exactly, built over the s16 mirror: 2,304 units² within 0.5 % and
  bounds (-124, 276, 0) to (-76, 324, 0) within 0.05 (two decals, split across a floor tile
  seam); after the unload it must report none.
- `ps2_world unload` must leave the empty single-area world (`areas=1 portals=0`), and the
  session quits with the exact startup ledger, decals included. A session takes about 9 s of
  emulation in debug. `test_world_runner.py` rejects a floor decal with the wrong area, bounds or
  entity count, a decal before any view or after the unload, a missing or refused cooked load, wrong traces,
  broken culling counts, missing, stale or misnamed captures and statuses, a capture in the
  wrong profile, a profile change that is missing, doubled, outside its step or with the
  wrong buffers, out-of-order barriers, an unfinished unload or ledger, and a closed doorway
  that changes pixels outside the opening or none.

## Retail world session (`make test-world-retail`)

- `make test-world-retail` / `make BUILD=release test-world-retail` (after `make ui-cook`;
  the target runs `make world-cook-retail`, which cooks `config/world_mars_city1.json`: the
  binary `generated/maps/game/mars_city1.bproc` in `RETAIL_DATA_ROOT`'s
  `maps/mars_city1.resources` into `build/world/mars_city1.d3wd` and its report, baking the
  class A lights of `maps/game/mars_city1.map` into the D3TX's lightmap pages) run
  `run_world_retail.py`: one production session per standard from a visible console package
  on the authored headless data, with the D3WD staged as `base/maps/game/mars_city1.d3wd`, its
  texture package (`mars_city1.d3tx`, the job's `textures` section) beside it, and
  every material the cook report lists declared `{ solid collision forceOverlays }` in
  `base/materials/world_stand_in.mtr`. Without that file id's declaration manager makes
  implicit materials for the retail names and loads their images, which the image backend
  refuses; the world pass draws the package's textures and vertex colours and never reads the
  materials.
- HostFs commands close the console, set `r_znear 4`, run `ps2_world load maps/game/mars_city1`
  (the `[D3BFG] world maps/game/mars_city1.d3wd:` line must carry the cook report's areas,
  surfaces, batches, portals and nodes (56 areas, 55 portals and 9,783 nodes today, the rest from the
  cook report, with the static brush models and mesh props merged into the areas and the rigid
  entities placed at rest), and its `merged_entities`, 515; since 2026-11-30 also its `packets`,
  `bytes` and `resident` bytes, the resident part and the packets within the file;
  and a
  `[D3BFG] world textures maps/game/mars_city1.d3tx:` line with its pages, areas, file and table
  bytes, ending `streamed`, must follow),
  `ps2_world textures off`, `ps2_world lightmaps off`, and two
  `ps2_world trace`s from the player's eye at the start (`info_player_start_2`, 68 units
  above (-3632, -3416, 192)): straight down onto `textures/base_floor/sflgrate2` at fraction
  0.148 facing up, and west into the computer rack merged into area 2 (`tim_func_static_2650`,
  `models/mapobjects/cpu/comrack2`) at 0.049 facing (0.999, 0.047, 0.001), each within 0.002 and
  with the exact material. A Python ray cast gives the same fractions and materials, over the
  `.bproc`'s triangles for the grate and the cooked D3WD's for the rack. Until the mesh props merged
  (2026-11-24) the west trace reached the hall's wall, `textures/mcity/stewall3b` at 0.383. A 32-unit `ps2_world decal` goes straight down
  onto the grate under the start, where one flat `.bproc` triangle at z = 192 holds the whole
  square; `ps2_world decals` must report none until a view has seen area 2.
- Loading the map leaves the front end: the `ingame` barrier's span must hold one switch to
  32/32, as in `make test-world`.
- Seven views in area 2, where the player starts, each a capture two frames after
  `ps2_world view` and a status two frames later: `east`, `west` and `south` from the start
  draw area 2 alone; `north` from the start and `doorway`, nearer the doorway,
  draw areas 2, 50 and 51 through portal 55, which joins area 2 to the corridor
  (area 50); `corridor`, from inside area 50 looking back through the doorway, starts in area 50
  and draws areas 50 and 2; `closed` repeats `north` with `ps2_world portal 55
  closed` (as a door closes it: every attribute blocked) and must draw area 2 alone; the portal is
  reopened after its status. Each
  view is then drawn lit by its lightmaps alone (`ps2_world lightmaps on`, `world-<view>-light.tga`
  two frames later); in debug builds `east` and `corridor` again under the flashlight from the eye
  (`ps2_world projector on`, `world-<view>-flash.tga` six frames later, the light's image streaming
  in), whose `PROJECTOR` line must name `lights/flashlight5` with batches drawn, and whose capture is
  held at 99 % or more to the lightmap reference with the projected light added (`world_reference.py`'s
  `eye_projector`, the cook's `<stem>.projectors.raw`; the gate's runtime decals, which the projector
  does not light, are the corridor's 0.4 % of mismatches); then textured and lit (`ps2_world textures on`, `world-<view>-lit.tga`), and
  `ps2_world textures status` must report textures and lightmaps enabled, textures and pages
  resident and uploaded, with no batch fallen back to untextured or unlit; its `passes` and `pass_fallbacks` (material
  passes drawn, and left out because the arena could not hold their texture: PAL's north view leaves
  its glows out), `sky_faces` and `sky_fallbacks` (the sky box's faces, which give way the same way)
  and `repacks` (passes that emptied the arena to place their textures without holes) are recorded;
  some view must have drawn the sky. Streaming (2026-11-24): every view's status must show no
  refused read (`stream_failures`), no draw left out for a read that had not landed
  (`stream_misses`; each view's camera move and switch is a jump, which waits), at least one
  pass that waited (`stream_waits`), and no batch left out for want of a moved state block
  (`moved_fallbacks`). `overflows`, `pass_evictions`, `moved_states` and `upload_bytes` record how
  PAL's north, doorway and corridor views, whose textures exceed the arena, load the rest mid-pass. The copies' peak (`copy_peak`) must stay below the package's
  file bytes. The runner records the peak, and `stream_loads`, `stream_bytes` and
  `stream_wait_ms` per view. The status's `WORLD packets` line (2026-11-30: the world's packets,
  streamed by area) must show areas resident, no refused read (`failures`) and no planned area drawn
  without its packets (`misses`); the copies' largest `peak` must stay below the file's packet
  bytes (678,912 of 3,779,424 in both standards).
- Then the console step (`share` barrier):
  - It opens the console in game and captures `world-console.tga`. Its texture status must show the
    world's arena gave pages back (`vram_yields` up, the arena smaller than the views' largest): the
    console's character page finds no room in the shared texture range otherwise.
  - It closes the console and waits 45 frames, past the 30 a UI texture stays idle before releasing
    its pages. A second status must show the arena grown back (`regrows` up) to its full size. Both go off again
  before the next view. Each lightmap capture must match the reference with the lightmap pass
  modelled (below); the textured captures are checked by eye: no reference models the diffuse
  textures yet. The
  runner names each view's areas and takes their batches from the cook report's `area_list`.
- Debug builds then fly (`fly` barrier): from the `east` view, `ps2_world fly on` must log the
  start's pose (yaw 0, pitch 0), and `ps2_world fly input 0 -63 -119 34 0 30` (96 units forward
  while turning 110 degrees left and looking 11.5 degrees down, 30 frames of 1/30 s) must end, by
  `ps2_world fly status` four frames after the last scripted frame, within 0.25 units and 0.05
  degrees of the pose `run_world_retail.fly_pose` steps the same way (-3586.95, -3348.12, 250.05;
  yaw 109.62, pitch 11.54). `world-fly.tga` is captured there and must match the reference from that
  pose; the status must start in area 2. `world-fly-light.tga` follows, lit by the lightmaps alone
  and held to the lightmap reference, then `world-fly-lit.tga`, textured and lit, checked by eye.
  Release builds have no flight camera and skip the step.
- Captures: each untextured, unlit one must match a software rasterization of the cooked D3WD's
  own triangles from the same camera (`world_reference.load_cooked_triangles`, decoded from the
  batch packets with their vertex colour bytes, which are the baked chroma: the reference renders
  what the cook wrote, and the cook's geometry is held to the `.bproc` by its reported
  `max_position_error` and `world_tests`), with `world_reference.compare_image`, the near plane at 4
  and the world pass's far plane, on at least 99 % of its pixels within the profile's
  tolerance, where a pixel matches any surface the 16-bit depth buffer cannot order against
  the nearest (within two levels of `65535 x near / distance`: coplanar decals over walls and
  ceilings). `closed` is compared with a rasterization of area 2 alone. Good captures score 99.8
  to 99.9 %; with a missing area they drop to 39 to 96 % (the `north`, `doorway` and `corridor`
  captures against area 2 alone). The runner writes `references/ref-<view>-WxH.png` and
  `references/diff-world-<view>.png` (mismatches in magenta) beside the captures.
- The probes (`probes` barrier, 2026-11-25; after the console step, before the flight), each held to
  the `.bproc` as id's proc loader reads it (`world_probes.py`, apart from the cook): the load
  line's areas, portals and nodes must equal the `.bproc`'s declared area count, portals and nodes
  (56, 55, 9,783). `ps2_world area` asks
  `PointInArea` for 438 points (six inside each area's bounds, both sides of every portal 4 units off
  its centre, the map bounds' corners 512 units out), each away from every plane its walk tests by
  0.05 units; every answer must equal the walk over the `.bproc`'s nodes (75 land in solid, every
  area gets some). `ps2_world ambient` (2026-12-11, ENTITY_RENDERING E6) asks the light an entity takes
  from the cooked world's probes at points inside the cells of every 97th probe (offset 17.25, 29.5,
  21.75 into the cell) and at every fourth of the samples above that lies in an area; each `AMBIENT`
  line must give the area, the corners blended and whether it took the nearest probe or the area's
  fallback as `d3wd.World.ambient_light` works them out from the D3WD, and its RGB within one level
  (the EE blends in single precision); all three paths must appear (no layer has a level here: the
  viewer binds no light). `ps2_world connected` must give each area the group the open portals join it to,
  for the view, location and air attributes alike (five groups); with portal 55 closed
  (`blocking=7`) area 2 must stand alone, and reopened (`blocking=0`) the groups come back.
  `ps2_world sound` from the start's eye to a sound in the corridor (-3772, -3000, 260), 4,096 units
  at most, must find areas 2 and 50 and the distance `world_probes.sound_distance` works out the way
  `idSoundWorldLocal::ResolveOrigin` does, within one unit: 438.93 open, 588.93 closed (the doorway
  is area 2's only portal, so the closed door adds `s_doorDistanceAdd`, 150, exactly), 438.93
  reopened. The step ends with `ps2_world loader`, whose totals the runner records (`host:` in
  PCSX2: about 1.8 MB in 199 reads and 129 seeks by then).
- The tour (`tour` barrier): textured and lit, with serial frames (`ps2_pipelineFrames 0`, back to
  1 after), `ps2_framelog start 241 "framelog_tour.txt"` and `ps2_world path
  maps/game/mars_city1_tour.path 240` play the first 240 frames of the frame log's camera tour; the
  path must log its start and `done ... frames=240`, the frame log `written ... rows=240`, and the
  texture status after it no refused read and no batch without a moved state block. The runner
  checks `framelog_tour.txt` (240 rows in order, each with a frame time, ending `FLOG#end,240`, a
  `pipeline=0` label, the GPU sampler's five columns adding up to each frame's `gpu_us` within their
  rounding, and some wait in all; the list path's five columns, never more list batches than batches
  drawn or empty clipper calls than calls, and over the tour some list batch, some clipper call and
  some triangle rejected before it)
  and writes `framelog-summary.txt` (`frame_log.py`). In PCSX2 the
  whole split lands in `vif_us`: its VU1 finishes at once and its GIF reports no path. The tour's misses and fallbacks are recorded, not
  limited: the walk does not wait for its reads (159 misses and 45 untextured fallbacks in both
  standards in PCSX2, with 31 MB of texture uploads in NTSC and 90 MB in PAL over the 240 frames).
- After the views `ps2_world decals` must report area 2's model holding the square: 1,024 units²
  within 0.5 % and bounds (-3648, -3432, 192) to (-3616, -3400, 192); after the unload, none.
- `ps2_world unload` must leave the empty single-area world and the `frontend` barrier one switch
  back to 32/16.
- Load cycles (`cycle0` to `cycle3` barriers): four times, `ps2_world load`, the `east` view
  textured and lit for six frames (its textures stream in), `ps2_world unload`, `clearHistory` (the
  console history keeps a buffer per HostFs line) and `ps2_memory cycleN`. Each cycle switches the
  display in and out of the map once. The first warms what a first load leaves resident; cycles 1
  to 3 must each leave the requested bytes, backing bytes and allocations exactly where it did
  (debug, 2026-11-25: 2,328,305 / 2,354,172 / 3,398 in both standards). The session then quits
  with the exact startup ledger. A session takes about 25 s. `test_world_retail_runner.py`
  rejects a load that differs from the cook report or the `.bproc`, broken culling counts (the
  closed doorway drawing past area 2, the open one stopping at it, a wrong start area), wrong
  traces, a probe that differs from the model (a sample's area, a group, a doorway that does not
  block everything, a sound the closed doorway does not lengthen, missing loader totals), a tour
  or frame log short of its frames, a cycle ledger that drifts, a missing display change, capture
  or ledger, a textured pass with a fallback or no upload, and checks that the closed view
  brackets its portal and that the package declares every cooked material; it also checks the
  probe models, the tour's keyframes, the frame log reader and the reference's depth-tie and
  far-plane rules.

## Model scene (`make test-models-retail`)

R4's reference scene ([ENTITY_RENDERING.md](../plans/ENTITY_RENDERING.md), E1, E3 to E5), debug builds
only (`ps2_models` is debug-only); about three minutes per standard, NTSC then PAL, and as long again
for the host's reference comparisons (longer since E5's two views).

- **Package:** a visible package on the retail containers (so id's loaders take binary md5 meshes and
  animations in production mode), with the graybox's materials and cooked world, and the meshes and
  animations `config/models_scene.json` names extracted from its containers as loose files under
  `base/generated/` (id's file system searches them after the containers), and each mesh's cooked skin
  (`make skin-cook-models`) beside its mesh name (`base/models/.../<mesh>.d3sk`), which `ps2_models add`
  loads and validates once per mesh (a `MODELS skin` line each), and each animation's cooked D3AN
  (`make anim-cook-models`) beside its generated file (`base/generated/anim/.../<anim>.d3an`), which the
  target reads in place of id's floats for every pose and playback.
- **Session:** `ps2_world load maps/graybox`, then `ps2_models add`/`attach` places the scene in room 1:
  the hellknight, the marine with Sarge's head on its `Shoulders` joint, and the view pistol. Each of
  the scene's four views (`lineup`, `hellknight`, `marine`, `pistol`, the last from the pistol's own
  origin, as a player sees it) is captured with every model in its default pose, then again after
  `ps2_models pose` puts each at its animation's time (`ANIM_CreateAnimFrame`; times on whole 24 Hz
  frames). Each view's `MODELS` line (`ps2_models status`) must report the four scene models, at least
  one batch and none dropped (`dropped=0`; the packets are 256 KB a drawing context, where 192 KB ran
  out), and the
  surfaces left out must be the scene's `skipped_materials` (deforms and translucent stages: the pistol's
  two muzzle flashes, Sarge's eyes, the hellknight's drool), across the views exactly.
- **Textured:** the package's graybox is `make world-cook-models`' (the scene's md5 materials in its
  world and D3TX); the reference states run with `ps2_world textures off`. After them, `ps2_world
  textures on`, half a second for the textures to stream, then every view again posed and textured,
  checked by eye: each `MODELS` line must count textured batches (and the untextured states none), and
  the world's texture fallbacks (cumulative) must not grow during those views.
- **EE cost:** each `MODELS` line reports `skinned` (vertices id's CPU skinning transformed), `skin_us`
  and `pack_us` (COP0 Count); the scene re-skins every pass, as an animating entity would.
- **Pixels:** the models draw through id's CPU skinning, untextured, each vertex coloured by the joint
  it weights most (`ModelJointColor`, `joint_color` in the reference). Every capture must match
  `model_reference.py`'s rasterization of the same pose over the graybox at 99.5 % or more within the
  profile's tolerance; `references/` holds each reference and difference image.
- **VU path:** `ps2_models skin vu` then draws the same scene from the cooked skins through
  `model_skin.vusl`: every view textured and posed, then untextured posed (textures off), then untextured
  in the default pose (`ps2_models bind`). Each `MODELS` line must say `path=vu`, count palette qwords
  and no packet bytes, and the triangles the CPU path drew in the same view; each capture must match
  the CPU path's capture of the same view and state at 99.5 % or more within the profile's tolerance
  (`references/diff-<capture>-cpu.png`), and the untextured ones `model_reference.py` too. The textured
  views' fallback check spans both paths' textured views.
- **Playback:** after the VU states, each of the scene's `playback` sequences: `ps2_models play` on every
  entity it names (each `MODELS playing` line must say `cooked=1`), `ps2_models clock 0` and `run`, then
  at each stop `wait FRAMES` and `clock stop` before the stop's views are captured (untextured, and a
  sequence's `textured_views` with the textures on while the clock stands). Every capture of a stop must
  log one clock, past 0, and every entity animated (`animated=`); each untextured capture must match
  `model_reference.py` at that clock (each anim at the clock wrapped by its length, its origin joint in
  place) at 99.5 % or more. The textured stops make `references/strip-<view>-<sequence>.png`. The `MODELS`
  line also reports the posing's EE cost (`anim_us`, split into `decode_us`, `convert_us`, `chain_us`
  over `anim_joints`), the frame cache's bytes (`anim_cache_bytes`) and whether id's SIMD processor is
  the PS2's VU0 one (`vu0_joints`; `--build debug-scalarjoints` runs `make VU0_JOINTS=0`'s build for an
  A/B).
- **View weapon (E5):** a second view pistol (`viewpistol`) stands 7 units from room 1's +x wall, its
  barrel and hand reaching up to 8 units past it, set as idWeapon sets the player's view weapon:
  `ps2_models weapon viewpistol 1` (`weaponDepthHack`) and `ps2_models viewids viewpistol 1 0`
  (`allowSurfaceInViewID` 1); the marine and Sarge's head are suppressed in view 1 as idPlayer suppresses
  its own body (`viewids marine 0 1`). Each view first sets its ID (`ps2_world viewid`, 0 unless the view
  names one): `weapon` looks at the wall from the view pistol's origin and `player` from the lineup's
  camera, both as view 1 (`player` captured posed only, on both paths). Every `MODELS` line must count the
  view weapons its ID lets it draw through the depth hack (`depth_hacks=`), and every capture must match
  the reference, which leaves out what id's portal walk leaves out of that view and tests the weapon's
  depth through the hack (`world_reference.weapon_depth`). After the VU states the views a view weapon
  draws in are captured once more with its hack off (`vu_nohack`, the default pose) against a reference
  drawing it as any model: the barrel past the wall disappears. The walk sequence plays the view pistol's
  `fire1` in the `weapon` view (`references/strip-weapon-walk.png`).
- **Results (2026-12-10):** 99.78-99.91 % on both standards; a frame's model packets are 242,064 bytes.
  The VU path (2026-12-10): 100.00 % of the CPU path's untextured captures, 99.97-100 % of its
  textured ones, 99.78-99.91 % of the reference; 141 batches, 5,489 vertices and 2,925 palette qwords a
  frame, `skin_us` 365 and `pack_us` 211 against the CPU path's 17,400 and 18,400. Playback (cooked
  animations): 99.78-99.88 % at every stop; posing the four entities' 261 joints takes 0.70-0.77 ms a
  frame (decode 0.32-0.39, conversion 0.12, chain 0.27). The view weapon (2026-12-11): 99.99 % in the
  `weapon` view with the hack and at every walk stop, 99.99-100 % without it, the `player` view
  99.81-99.87 %.
  `test_model_reference.py` pins the reference's readers, pose, interpolation and skin to hand-built
  files with known answers (the same arm and hand `asset_tests` poses with the C++ census).

## Package and UI gate overview

Summary of the production packages, their controls and the UI screens `make test-ui` covers.

- `make stage-headless` packages production with authored data under `build/<config>/headless/`;
  `make run` / `make run-headless` launch it. The native game stays in `NOMAP` while Common
  pumps console commands and native frames. `console.txt` accepts append-only lines via
  HostFs; `ps2_maxFrames=0` runs until quit. `make test-headless` checks 120 frames,
  live command input and full shutdown without linking fixtures into production.
  `make stage-headless-retail` / `make run-headless-retail` stage/run the same ELF with the local retail
  `_common`/`_ordered` containers hard-linked from `RETAIL_DATA_ROOT` (symlinks are not
  listed). `make test-headless-retail` checks every retail declaration and the cooked retail
  program reaching `NOMAP`, and records the tagged `[D3BFG] MEMORY startup-*`
  ledgers production prints after foundation, declaration and game startup.
  `make stage-console` / `make run-console` stage/run the same ELF visibly under
  `build/<config>/console/`; `CONSOLE_STANDARD=ntsc` (default) or `pal` selects the mode. A PAL
  presentation sets `com_engineHz` 50 at startup (two ticks per 40 ms frame).
  Every visible package also stages the cooked retail catalog and assets from
  `UI_COOK_OUTPUT` (run `make ui-cook` first): the presentation opens the catalog at
  startup and the console draws the original `textures/bigchars` charset from it.
  Package-root `presentation.cfg` selects `headless`/`ntsc`/`pal` before Common startup;
  a missing file defaults to headless, and `ntsc menu`/`pal menu` also open the native
  menu at startup. The console step of `make test-ui` checks native console drawing,
  edit/history events and close/reopen in both standards.
  HostFs `ps2_consoleText`, `ps2_consoleKey` and `ps2_capture` are visible-mode controls.
  Common frames own exactly one native console presentation; `UpdateScreen` coalesces
  redraw requests during a frame and never advances simulation. Finish queued capture
  and final presentation before UI/device shutdown; visible vsync adds no headless sleep.
  Every native movie is a retail resource: `idSWF::LoadBinary` refuses any other movie
  by name. The placeholder authored SWF and its streamed UIPG pages that brought the
  native SWF up were removed on 2026-10-29; their BSWF and font remain host-test
  stand-ins only (`src/tests/data/ui/`, generated by `src/tests/host/scripts/swf_fixture.py`).
  `make stage-ui-fonts` / `make run-ui-fonts` stage/run the opt-in English retail font
  screen from the local `make ui-cook` output, using `CONSOLE_STANDARD` and `BUILD`.
  The font step of `make test-ui` checks five real native fonts at 12/24/48-point scales,
  full legacy layout metrics, source-derived pixels, 120 frames per family and
  return/reload; five corrupt-resource cases run in fresh processes. HostFs `ps2_uiRetail`
  accepts load/unload/reload/status or `font INDEX` (0–4). Retail images stay warm after
  their screens unload, under one 2 MiB texture budget. No retail SWF or Shell is
  loaded by that font-only mode. The separate movie profile below admits bounded
  dictionaries, English text and timeline execution; full drawing and offline Shell
  integration remain pending.
  `make stage-ui-movies` / `make run-ui-movies` stage/run original shell/dialog BSWFs
  and the complete English dictionary, cooked (`retail/english.uilg`, read on demand), under
  `build/<config>/ui-movies/`.
  `ps2_uiRetail movie shell|dialog|none` selects inactive native dictionaries and
  isolated English text layout. The session's inactive step checks native storage/layout,
  warm reloads and resident textures; malformed resources fail in fresh processes.
  Resource-only constructors never run imported AVM1/placements; inactive inspection
  rejects Activate (and, in assertion builds, timeline advancement); only the native menu
  admits key events. Native
  dictionary shutdown releases retained localization keys/pools after movies/fonts.
  `ps2_uiRetail execute shell|dialog` separately admits placement/AVM1 operands and
  executes native timelines before presentation, without full movie drawing or event routing.
  The shell borrows a minimal native widget owner: the original Credits screen owns its
  callback.
  Assertion builds check callback identity, signatures, destructive ancestor seeks and the
  script work budgets; release builds trust the load-time preflight and only count work.
  The session's execution step checks executable movies. `ps2_uiRetail dialog quit` draws the
  original dialog in full through native `Render`, showing Common's quit message, and
  `ps2_uiRetail draw shell` draws the original shell; full drawing is a
  third admission, refusing only additive alpha terms. `ps2_uiRetail logo on|off` plays the
  native shell's logo transition and `ps2_uiRetail clock fixed` advances executing movies
  1/60 s per Common frame. The session's dialog and shell steps check them.
  `ps2_uiRetail menu` opens the menu through the native `idMenuHandler_Shell`
  (root, Campaign, New Game, Difficulty, Settings and credits screens bound, opening on the root; PS3 platform layout). Common routes events the
  console leaves to it, as `MenuEvent` does; key events are a fourth
  admission, and each native handler a key reaches must be a widget event of the menu's
  own live widgets. `ps2_uiRetail key NAME` posts a keyboard key (enter, escape, arrows)
  or pad button (cross, circle, dpad_*) through the event loop: the arrows move the root's
  focus, accept opens the focused screen and back returns to the root (the root has no back). The
  Campaign (New Game, Load Game; no save to continue) and Settings (Controls, Game
  Options, System) screens open from the root and return to it. Campaign's New Game and its
  Difficulty screen are bound too (`make test-map-retail` walks them to the map); a move into any
  other screen below them fails by name. The menu also initializes Common's
  dialog manager, which opens the admitted dialog movie inactive beside the shell (retail
  admission is per movie): the root's Quit shows the native confirmation, an active dialog
  takes events first, its choices are pinned by identity, and accept quits through
  Common. `make stage-ui-menu` / `make run-ui-menu` stage/run a package whose policy
  boots into the menu, before the startup commands, on real time. `make test-ui` runs
  every UI screen in few launches: one session per standard boots such a package into
  the menu and drives, step by step, the console, the fonts, inactive and executing
  movies, the drawn dialog and shell, the menu's reloads, the Campaign and Settings
  screens and last the quit dialog, whose accept ends the session. Each step is checked on
  its slice of the log between echo barriers; images earlier steps opened stay warm in
  later steps' counters. Each invalid-resource case (5 font, 13 movie) runs in its own
  process; release skips the two movie cases that fail at run time (budget, native alias).
  Retail text draws pad button tags (`<JOY1>`) as the cooked PS3 prompt art, which a
  drawn movie loads when admitted. A visible package also brings up the DualShock pad
  (the ROM's SIO2MAN/PADMAN through libpad) and a debug USB keyboard (usbd and ps2kbd,
  staged from the SDK under `irx/`), both posting key events into Common's queue: cross
  is `K_JOY1`, the keyboard's grave key toggles the console and typed characters reach its
  edit field. The idle keyboard is read every 250 ms, every frame only while in use. Converted pages stay resident: a debug PCSX2 frame
  takes about 60 ms for the dialog and 100–140 ms for the shell on the fixed clock. The
  screens below Campaign and Settings other than New Game and Difficulty, dynamic resources and
  artwork residency remain pending.
