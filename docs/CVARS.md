
# PS2 backend cvars

The production loop registers the backend cvars below using Doom's
native command and cvar system. Test executables do not register production controls.

| Name | Debug default | Release default | Flags | Behavior and registration |
| --- | --- | --- | --- | --- |
| `ps2_maxFrames` | `0` | `0` | `CVAR_SYSTEM`, `CVAR_INTEGER` | Live, unarchived completed-frame limit, clamped to 0–1,000,000. Zero runs until quit; a positive value requests shutdown once reached. Registered in `src/ps2/system/common_production.cpp`. |
| `ps2_fixedTic` | `0` | `0` | `CVAR_SYSTEM`, `CVAR_BOOL` | Live, unarchived (2026-12-12): set, a map runs one game tick (1/60 s) each Common frame, so game time follows the frame count and every run plays the same ticks; the test runners set it (`run_world.run_session`, `run_headless.py`, `run_mapspawn.py`). Cleared (play), each frame runs the elapsed EE time's ticks as id's frame does: at most 50 ms (`com_deltaTimeClamp`'s default) a frame, the remainder carried, none when a frame came sooner than a tick, one after a map change or a game's sync request. Registered in `src/ps2/system/common_production.cpp`. |
| `ps2_resolution` | `1` | `1` | `CVAR_SYSTEM`, `CVAR_INTEGER` | Live, unarchived frame-buffer resolution of the visible modes, an index into the standard's table (`system::video::ResolutionAt`): `1`, the default since 2026-11-06 and the fidelity target production ships with, is 640x448 (NTSC) or 640x512 (PAL); `0` is the 512-wide fallback at the same lines. Both widths fill the screen (a TV line is 2560 video clocks, magnified 4x at 640 and 5x at 512), so 640 shows 25% more horizontal detail for 25% more frame-buffer VRAM and fill: at 32 bits the buffers take 2,867,200 bytes NTSC / 3,276,800 PAL and leave 1,327,104 / 917,504 for textures; neither holds the retail menus, which is why the front end draws the default 32/32 preference as 32/16 (`ps2_frameBufferBits`). A change applies before the next frame, as a GS restart that blanks one frame (textures leave VRAM and upload again on their next draw); the UI maps its 640x480 space onto the new frame. The menu's pre-rendered glyphs are cooked for 640 wide, so at 512 menu text falls back to native quads. An index outside the table is refused with a warning and reset. Headless mode ignores it. Registered in `src/ps2/system/presentation.cpp`. |
| `ps2_interlace` | `field` | `field` | `CVAR_SYSTEM` | Live, unarchived interlace mode of the visible modes (`SMODE2.FFMD`): `field` shows every other line of the full-height buffer each field with the flicker filter (the full 448 / 512 lines, 30 / 25 fps pipelined presents), `frame` a half-height buffer (224 / 256 lines) whole on every field, without the filter and without interlace flicker, flipping on any field. In FRAME mode the frame buffers are padded to whole GS page rows (224 lines of `PSMCT16` or `Z16` take 256), so NTSC's 16-bit fixed VRAM is 786,432 bytes and its 32-bit one 1,179,648. A change applies before the next frame as a GS restart. Other values are refused with a warning and reset. Headless mode ignores it. Registered in `src/ps2/system/presentation.cpp`. |
| `ps2_frameBufferBits` | `32/32` | `32/32` | `CVAR_SYSTEM` | Live, unarchived frame-buffer profile, as draw/display bits (2026-11-06): `16/16` is two `PSMCT16` buffers + `PSMZ16`; `32/32` two `PSMCT32` buffers + `PSMZ16S` (8-bit channels and destination alpha; the GS pairs a 32-bit frame only with a depth format of its own group); `32/16` one `PSMCT32` draw buffer + `PSMZ16S`, presented as a dithered copy into one `PSMCT16S` display buffer, made in the vertical blank: 32-bit blending and destination alpha for two thirds of 32/32's VRAM, with a 16-bit picture on screen. The value is the in-game preference. The front end (no map loaded) draws a `32/32` preference as `32/16`, since two 640-wide 32-bit buffers leave too little texture VRAM for the retail menus (the quit dialog over the shell evicted every frame in NTSC's 1,327,104 bytes); loading a map (the game's, or a `ps2_world` render world) switches to the preference and unloading it switches back. The console tokenizes `32/16` into three words, so the value is compared without spaces. Texture VRAM left at 640 wide: 1,327,104 NTSC / 917,504 PAL in `32/32`, 1,900,544 / 1,572,864 in `32/16`, 2 MiB in `16/16`; where the range is below the retail UI's texture set, screens evict and upload textures again when they change. A change applies before the next frame, as a GS restart that blanks one frame; textures leave VRAM and upload again on their next draw. Other values are refused with a warning and reset. Headless mode ignores it. Every change of the display mode logs one `[D3BFG] GS display WxH FIELD|FRAME bits=D/S NAME fixed_vram= texture_vram=` line; capture lines' `bits=` name the draw buffer a capture reads (32 in `32/16`). Registered in `src/ps2/system/presentation.cpp`. |
| `ps2_pipelineFrames` | `1` | `1` | `CVAR_SYSTEM`, `CVAR_BOOL` | Live, unarchived (2026-11-26): a Common frame ends with its chain still drawing (`renderer::EndFrame(gs::PresentMode::Pipelined)`), and the next frame's kick waits for it and presents it before sending: the EE builds frame N+1 while VU1 and the GS draw N, so a frame takes the longer of the two rather than their sum, shown one frame later. The flip lands on the next vsync of either field. Frames with a queued `ps2_capture` and redraws between Common frames present at once; mode changes and shutdown show a pending frame first. `0` presents each frame before the next begins (the serial frames of the first console frame log), for A/B runs. Visible mode only. Registered in `src/ps2/system/presentation.cpp`. |
| `ps2_shadows` | `1` | `1` | `CVAR_SYSTEM`, `CVAR_INTEGER` | Live, unarchived (2026-12-15, [CHARACTER_SHADOWS.md](plans/CHARACTER_SHADOWS.md)), clamped to 0–3: the shadow under characters. `0` none; `1` a blob shadow, a soft dark disc (the cook's `_ps2/blobshadow`: a darken by a generated falloff, 55 % at its middle) on the floor under each game character a textured view draws, the nearest 16 within 1,536 units, sized from its bounds, laid on the floor a trace of the cooked world finds (kept while the character stands still) and faded as it rises 48 units off it; not in a mirror's view, not under the view weapon. `2` (planar) and `3` (stencil-like) are not built yet and draw blobs, logged once. The `MODELS` line counts them (`blobs=`, `blobs_left_out=`, `blob_traces=`, `blob_trace_us=`). Registered in `src/ps2/renderer/world_models.cpp`. |
| `ps2_subviews` | `1` | `1` | `CVAR_SYSTEM`, `CVAR_BOOL` | Live, unarchived (2026-12-15, [OFFSCREEN_RENDERING.md](plans/OFFSCREEN_RENDERING.md) OS1): a player's view first draws the reflection of the mirror it shows most of (a `mirror` material's surface, facing the eye, in a drawn area, covering at least 2,000 pixels), one a view: the view reflected through the mirror's plane, inside the mirror's screen rectangle, under an oblique near plane on the mirror. Textured passes only. `0` draws no reflection: the mirror's multiply then darkens whatever lies behind it, as before mirrors drew. Debug `ps2_world subview status` logs the last view's mirror (`SUBVIEW`). Registered in `src/ps2/renderer/scene.cpp`. |
| `ps2_keyboard` | `0` | `0` | `CVAR_SYSTEM`, `CVAR_BOOL` | Live, unarchived (2026-11-26): reads the debug USB keyboard. Off, the keyboard costs nothing: no driver starts and nothing polls. Set in a package's `d3bfg.cfg` (`set ps2_keyboard 1`) or from the console, the IOP boot starts `usbd` and `ps2kbd` from the package's `irx/` on the next frame (the loader drained first), once per process, and logs `[D3BFG] INPUT keyboard started=N`; a driver that fails leaves it off. Every read is a fileXio call, which waits behind the loader's read in flight (up to 46 ms from USB and 265 ms from the HDD on a console, 2026-11-26), so an idle keyboard is read once a second and never while the loader reads; one in use (a key held, or one within 10 s) every frame. Clearing it posts a key up for every held key and stops the reads. Visible mode only. Registered in `src/ps2/input/devices.cpp`. |
| `ps2_animCache` | `2048` | `2048` | `CVAR_GAME`, `CVAR_INTEGER` | Live, unarchived (2026-11-29): the KB of md5 animation frames kept loaded, clamped to 0–65,536. A binary animation (`.bMD5anim`) keeps only its header, joints and base frame resident from `GetAnim` on; its bounds and frames (nine tenths of its bytes) are read with two `ReadFileRange` calls the first time a pose, an origin or the bounds need them, and the least recently used frames unload while a load would pass the budget. A single animation larger than the budget still loads. Spawning mars_city1 and running 60 frames loads 55 animations, 952,624 bytes, at the default; 256 loads 289 times and unloads 260 in the same frames. `ps2_mapspawn` logs `[D3BFG] ANIMS` (frames resident, bytes, loads, unloads) at each checkpoint. Registered in `src/neo/d3xp/anim/Anim.cpp`. |
| `ps2_cookedAnims` | `0` | `0` | `CVAR_GAME`, `CVAR_BOOL` | Read as an animation loads (2026-12-10): an animation with a cooked `.d3an` beside its generated `.bMD5anim` (`make anim-cook-models`, `ps2/game/anim_format.h`) loads it instead, its frames quantized to about half the bytes the frame cache (`ps2_animCache`) holds, and every sampler decodes each joint from them. Off by default until the map cook writes them into the maps' containers: every other animation's lookup misses through the loose directories, a drive call each. An animation already loaded keeps its source. The model scene's gate sets it (`make test-models-retail`). Registered in `src/neo/d3xp/anim/Anim.cpp`. |
| `ps2_cmLeafItems` | `32` | not registered (32) | `CVAR_SYSTEM`, `CVAR_INTEGER` | Read as a model file's collision model loads (2026-11-29): every subtree of its tree holding at most this many distinct polygons and brushes becomes one leaf (`idCollisionModelManagerLocal::CollapseTree`), built in exact-size blocks before id's are freed. id splits every node wider than 64 units whatever it holds, so large meshes got a node or two a polygon (mars_city1's `mc_outside.lwo`: 25,863 nodes for 2,327 polygons, 706 after). The map's own `.bcm` (the world and its inline models) keeps id's trees: the world's collapse saved 0.24 MB and made its traces half again as slow in PCSX2. mars_city1's collision after the spawn: 8,292,540 bytes instead of 9,426,908. `0` keeps id's trees, which `ps2_mapspawn ... verifycollision` needs. Release builds collapse to 32 with no cvar. Registered in `src/neo/cm/CollisionModel_load.cpp`. |
| `ps2_guiPaging` | `1` | `1` | `CVAR_GAME`, `CVAR_BOOL` | Live, unarchived (2026-11-29): an entity's window GUI keeps its windows only while the entity is within two portal hops of the player (every portal counts, open or closed); past three it frees them and keeps its state dict, and a GUI that ran a window script since it was built also keeps its windows' saved state (`WriteToSaveGame`). GUIs far from the player start page out as their entities spawn. A pass runs when the player enters another area and every 15 frames, and loads at most one GUI a frame (one takes 20 ms of EE time on average in PCSX2); any call that needs a paged-out GUI's windows (a named event, a trigger, input, a draw, a save) loads them at once. GUIs no entity holds (the PDA, the HUD, the cursor) stay. mars_city1 keeps 24 of its 96 GUIs loaded at the start: 0.83 MB of window GUIs after the spawn instead of 4.47. `0` pages every GUI back in. `ps2_mapspawn ... guis` lists them and checks the round trip. Registered in `src/ps2/game/gui_residency.cpp`. |
| `ps2_mapSection` | `0` | not registered | `CVAR_SYSTEM`, `CVAR_INTEGER` | Debug only, live, unarchived (2026-12-13): the section a sectioned map's next load reads (0-15; `<map>.sectionN.d3me` must exist, else the whole map's files). A later section's cooked D3ME places its `info_player_start` (`ps2_section_start`) at the door its section entry crosses, so `ps2_mapSection 1` then `map game/mars_city1` plays the mess hall before the transitions reach it. Release always loads section 0. Registered in `src/neo/framework/Common_load.cpp`. |
| `ps2_skipCinematics` | `1` | `1` | `CVAR_GAME`, `CVAR_BOOL` | Live, unarchived (2026-12-06): a cinematic camera (`idCameraAnim`) ends on the frame after it starts, firing its targets as at its end (the next camera, teleports, removals), so a map's cutscenes take a frame each and the player plays at once (mars_city1's arrival cinematic held control 92 s). A script waiting on the camera still gets its callback. Characters' cinematic animations still play, unseen until animated models draw. `0` plays them as id does; the map gate's console session sets it to follow the arrival camera. Registered in `src/neo/d3xp/Camera.cpp`. |
| `ps2_foldStatics` | `1` | not registered (on) | `CVAR_GAME`, `CVAR_BOOL` | Read as a map's entities spawn (2026-11-30): a func_static the cooked world's D3WD marks folded (merged whole into the areas, and named by no other entity's value and no string in the map's script; `assets::MarkFoldedEntities`) is not spawned. Its clip model is placed as `idStaticEntity` would place it, given `CONTENTS_SOLID` (none when it is not solid) and linked to the world entity with id 0, so a trace hits it as world geometry (`ps2/game/folded_statics.cpp`). No entity object, spawn args, render entity or render model is made: mars_city1 folds 328 entities into 301 clip models, and the 73 mesh models only they used never load; the spawn takes 37.74 MB instead of 38.97. An entity whose spawn args `idStaticEntity` would spawn otherwise (another spawn class, `inline`, `hide`, a `not_` skill key, its own clip model keys) spawns as usual, with a warning. `0` spawns them all, for `ps2_mapspawn ... cliphash` (the clip world's answers must hash the same) and the ledgers' A/B. Release builds always fold. Registered in `src/ps2/game/folded_statics.cpp`. |
| `ps2_sectionCollision` | `1` | not registered (on) | `CVAR_SYSTEM`, `CVAR_BOOL` | Read as a map's collision loads (2026-12-02): a sectioned map's selected section (`ps2::SelectMapSection`) loads its own collision, `maps/<map>.sectionN.bcm` (the host's section cook: the world model's polygons and brushes near the areas the section plays in, and its entities' inline brush models); `0` loads the whole map's `generated/<map>.bcm` instead, so `ps2_mapspawn ... section N sectionhash` can compare the two over the same tests (`run_mapspawn.py --section N --section-hash --before "ps2_sectionCollision 0"`). A missing or refused section file is fatal. Release builds always load the section's. Registered in `src/neo/cm/CollisionModel_files.cpp`. |
| `ps2_sectionAAS` | `1` | not registered (on) | `CVAR_SYSTEM`, `CVAR_BOOL` | Read as a map's AAS loads (2026-12-02): a sectioned map's selected section loads its own cooked AAS, `maps/<map>.sectionN.aas48.d3as` (the host's section cook: the areas past the section emptied and unroutable, the routing's structure kept); `0` loads the whole map's instead, so `ps2_mapspawn ... section N aashash` can compare their routes over the same tests (`run_mapspawn.py --section N --aas-hash --before "ps2_sectionAAS 0"`). A section without the AAS type the map has cooked is fatal. Release builds always load the section's. Registered in `src/neo/aas/AASFile.cpp`. |

Presentation is an early package policy, not a cvar: `presentation.cfg` beside the
ELF contains `headless`, `ntsc` or `pal`, the visible modes optionally followed by
`menu`, which opens the native shell menu at startup. A missing file selects headless.
The policy is read before Common startup and device allocation; `d3bfg.cfg` runs
afterward, after the menu has opened.
Production registers `ps2_status` in both modes. Visible mode additionally registers
the other `CMD_FL_SYSTEM` commands below. These commands have no debug/release
default or archive behavior:

| Command | Arguments and behavior |
| --- | --- |
| `ps2_status` | No arguments; reports startup state and completed frames in headless or visible production. Registered in `src/ps2/system/common_production.cpp`. |
| `ps2_crash` | Assertion builds only, both modes: `fatal`, `assert`, `trap` (`teq`) or `null` (a store to address 0) raises that failure, to check the crash report. PCSX2 skips the null store; a console faults. Registered in `src/ps2/system/common_production.cpp`. |
| `ps2_verifyDeclText` | Debug builds only, both modes: reads every file declaration's text back from its source file without parsing it, each read held to the MD5 its scan took (a mismatch is fatal), and prints `[D3BFG] DECLTEXT verified= bytes= largest= ms= scattered_ms=`; `scattered` reads them all a second time in an order that jumps across the files. The retail headless gate runs it. Registered in `src/neo/framework/DeclManager.cpp`. |
| `ps2_consoleText` | One quoted printable ASCII argument, delivered to the active native console edit field. |
| `ps2_consoleKey` | One named native console key; `toggle` opens/closes the console over an active movie. |
| `ps2_capture` | One checked `.tga` basename; capture the next completed presentation, including before queued quit. |
| `ps2_uiRetail` | `load`, `unload`, `reload`, `status`, `font INDEX`, `movie shell\|dialog\|none`, `execute shell\|dialog`, `dialog quit`, `draw shell`, `menu`, `key NAME`, `clock fixed\|real` or `logo on\|off`; opt-in native English font/movie resource screen. The local catalog must be staged before loading, using a fresh visible process. Font indices 0–4 select the cooked English families. Movie inspection/execution requires `make stage-ui-movies` staging and a loaded resource screen. `movie` keeps timelines inactive; `execute` enables checked native timeline/AVM1 work with minimal widget owners. `dialog quit` and `draw shell` draw the original dialog and shell in full. `menu` opens the native shell handler's menu; `key` then posts a keyboard key (`enter`, `escape`, `up`, `down`, `left`, `right`) or pad button (`cross`, `circle`, `dpad_up`, `dpad_down`, `dpad_left`, `dpad_right`) through Common's event loop while the console is closed. `clock fixed` (before a load) advances executing movies 1/60 s per frame; `logo` plays the drawn shell's logo transition. |

`ps2_uiRetail` is registered in `src/ps2/ui/movie.cpp` and the console/capture
controls in `src/ps2/system/presentation.cpp`. Native console input takes priority over
SWF input. Package-root `presentation.cfg` selects visible startup and the startup menu;
there is no UI-enable cvar. See
[developer guide](DEVELOPMENT.md#production-packages-and-controls) for complete argument limits and usage.

The following engine cvars have PS2-specific policies:

| Name | Debug default | Release default | Flags | Behavior and registration |
| --- | --- | --- | --- | --- |
| `jobs_numThreads` | `0` | `0` | `CVAR_INTEGER`, `CVAR_NOCHEAT`, `CVAR_INIT` | Initial synchronous scheduler; worker creation is disabled and explicit parallelism requests still execute on the caller. Registered in `src/neo/idlib/ParallelJobList.cpp`. |
| `com_smp` | `0` | `0` | `CVAR_BOOL`, `CVAR_SYSTEM`, `CVAR_NOCHEAT`, `CVAR_ROM` | Synchronous game/draw dispatch; portable startup creates no game worker. Registered in `src/neo/framework/Common.cpp`, including the foundation. Production calls native `RunFrame` on the caller and stays in `NOMAP`. |
| `sys_lang` | `english` | `english` | `CVAR_SYSTEM`, `CVAR_INIT` | Resource language identifier; English is the only language `Sys_Lang` lists, and the UI resource provider admits English only. Restart policy follows `CVAR_INIT`. Registered in `src/ps2/system/sys.cpp`. |
| `saveGame_enable` | `0` | `0` | `CVAR_BOOL`, `CVAR_ROM` | Read-only disabled save policy in both core and campaign builds; neither live nor restart changes enable storage. Forced internal writes still encounter the unavailable session save manager. Registered in `src/ps2/system/filesystem.cpp`. |
| `in_useJoystick` | `1` | `1` | `CVAR_ARCHIVE`, `CVAR_BOOL` | id's own (2026-12-04, M3.4; tagged in `UsercmdGen.cpp`, default 1 on the PS2): the usercmd generator reads the pad's joystick events (`Sys_PollJoystickInputEvents`, `src/ps2/input/devices.cpp`) while it is set. The pad and the debug keyboard post menu and console key events regardless. The menus run as the PS3 (platform 1), so their prompts do not follow it. Game test images poll no device. |
| `in_joystickRumble` | `0` | `0` | `CVAR_SYSTEM`, `CVAR_ARCHIVE`, `CVAR_BOOL`, `CVAR_ROM` | Read-only disabled rumble preference (tagged in `UsercmdGen.cpp` on the PS2, `usercmd_stub.cpp` in the core images); forced writes cannot enable `Sys_SetRumble`, which drives no motor. |

`jobs_numThreads` is not archived. Its init flag rejects direct cvar console commands;
even a forced internal change cannot enable workers in this milestone. `com_smp` is
not archived, and forced writes cannot change the portable synchronous dispatch path.
The input preferences retain their native archive flags and add ROM while unavailable;
rumble changes its native default from one to zero. Forced values may be archived but
do not enable a service. Other imported engine cvars retain their upstream defaults.
Production console startup forces `com_allowConsole=1`, `s_noSound=1` and
`g_xp_bind_run_once=1` before game initialization; these are startup policy overrides,
not changed declarations/defaults. They open the native console, keep playback inactive
and avoid executing desktop control bindings. The retail screens are explicit visible-mode
commands, and the native menu opens at startup only under a `menu` presentation policy.
The test bootstrap may register temporary fixture cvars; those are test inputs rather than user-facing backend controls.

When a cvar is added to `src/ps2/`, record its name, debug and release defaults, flags,
whether it changes live or needs a restart, and the source that registers it. Keep
archived cvars registered in both configurations so an alternate build does not discard
the saved value. Proposed controls remain in [IMPLEMENTATION_PLAN.md](plans/IMPLEMENTATION_PLAN.md)
until implemented and tested.

## Retained renderer frontend controls

The 41 controls below are registered by [render_cvars.cpp](../src/ps2/renderer/render_cvars.cpp)
in both core and campaign builds. The 24 developer controls (isolation, skip, show and joint-name
toggles) are `DEV_CVAR`s: PS2 release builds compile them out with every reader, behaving as
their defaults, so their release default reads "absent". The archived `r_debugArrowStep`
stays registered in release so a saved value survives, but release code never reads it. Native defaults, declared flags, numeric bounds and
completion handlers are preserved. They remain live cvars under the engine's cheat
policy; neither changing them nor setting a skip flag initializes the renderer.
World drawing, general image/shader loading and native vertex-cache allocation remain
unavailable. The separate console and retail UI paths use their bounded 2D providers;
these retained frontend cvar registrations do not initialize a GS device or select UI presentation.

| Name | Debug default | Release default | Declaration flags | Bounds / metadata |
| --- | --- | --- | --- | --- |
| `r_useLightPortalFlow` | `1` | `1` | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_checkBounds` | `0` | absent | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_useConstantMaterials` | `1` | `1` | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_useSilRemap` | `1` | `1` | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_useNodeCommonChildren` | `1` | `1` | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_useShadowSurfaceScissor` | `1` | `1` | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_useCachedDynamicModels` | `1` | `1` | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_znear` | `3` | `3` | `CVAR_RENDERER`, `CVAR_FLOAT` | Clamped to 0.001–200. The world pass draws from at least 0.125 units (`vu::kClipMinNear`, after `cramZNear`'s quarter): release raises a nearer plane to it, assertion builds stop. |
| `r_jitter` | `0` | absent | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_skipSuppress` | `0` | absent | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_skipDeforms` | `0` | `0` | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_skipFrontEnd` | `0` | absent | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_skipUpdates` | `0` | absent | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_skipDecals` | `0` | absent | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_skipOverlays` | `0` | absent | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_skipSubviews` | `0` | absent | `CVAR_RENDERER`, `CVAR_INTEGER` | Native frontend control. |
| `r_skipGuiShaders` | `0` | absent | `CVAR_RENDERER`, `CVAR_INTEGER` | Clamped to 0–3; integer completion. |
| `r_skipParticles` | `0` | absent | `CVAR_RENDERER`, `CVAR_INTEGER` | Clamped to 0–1; integer completion. |
| `r_useLightPortalCulling` | `1` | `1` | `CVAR_RENDERER`, `CVAR_INTEGER` | Clamped to 0–2; integer completion. |
| `r_useLightAreaCulling` | `1` | `1` | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_useLightScissors` | `3` | `3` | `CVAR_RENDERER`, `CVAR_INTEGER` | Clamped to 0–3; integer completion. |
| `r_useEntityPortalCulling` | `1` | `1` | `CVAR_RENDERER`, `CVAR_INTEGER` | Clamped to 0–2; integer completion. |
| `r_subviewOnly` | `0` | absent | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_flareSize` | `1` | `1` | `CVAR_RENDERER`, `CVAR_FLOAT` | Native frontend control. |
| `r_skipPrelightShadows` | `0` | absent | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_useShadowDepthBounds` | `1` | `1` | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_screenFraction` | `100` | absent | `CVAR_RENDERER`, `CVAR_INTEGER` | Native frontend control. |
| `r_usePortals` | `1` | `1` | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_singleLight` | `-1` | absent | `CVAR_RENDERER`, `CVAR_INTEGER` | Native frontend control. |
| `r_singleEntity` | `-1` | absent | `CVAR_RENDERER`, `CVAR_INTEGER` | Native frontend control. |
| `r_singleSurface` | `-1` | absent | `CVAR_RENDERER`, `CVAR_INTEGER` | Native frontend control. |
| `r_singleArea` | `0` | absent | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_lightAllBackFaces` | `0` | absent | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_showUpdates` | `0` | absent | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_showLightScissors` | `0` | absent | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_useEntityCallbacks` | `1` | `1` | `CVAR_RENDERER`, `CVAR_BOOL` | Native frontend control. |
| `r_showSkel` | `0` | absent | `CVAR_RENDERER`, `CVAR_INTEGER` | Clamped to 0–2; integer completion. |
| `r_jointNameScale` | `0.02` | absent | `CVAR_RENDERER`, `CVAR_FLOAT` | Native frontend control. |
| `r_jointNameOffset` | `0.5` | absent | `CVAR_RENDERER`, `CVAR_FLOAT` | Native frontend control. |
| `r_debugArrowStep` | `120` | `120` | `CVAR_RENDERER`, `CVAR_ARCHIVE`, `CVAR_INTEGER` | Clamped to 0–120. |
| `r_materialOverride` | empty string | absent | `CVAR_RENDERER` | Native material-name completion; world-material override drawing remains unavailable. |
