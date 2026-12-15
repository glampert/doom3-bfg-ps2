# id's Doom 3 engine C++

The engine source is under `src/neo/`. The initial EE core uses the generic scalar
math path; PS2-specific math replacement headers are a later milestone. Detailed,
subsystem-specific findings live in
[docs/reference/doom3-engine-cpp.md](../../docs/reference/doom3-engine-cpp.md); this
file keeps only what most engine edits need.

## Editing rules

- Keep id's code as close to unchanged as possible. Platform work belongs in `ps2`
  behind a seam. When an engine change is unavoidable, keep it minimal and tag it:
  `// [PS2_D3BFG]: <why>`.
- id's code builds without warnings in every configuration. `LEGACY_SHARED_WARNFLAGS`
  turns off only reviewed categories (listed by reason in the Makefile, engine objects
  only). Treat any new engine warning as a possible defect: fix it in the source, and
  extend the list only for a category reviewed as style or a false positive.
- **No double FPU on the EE.** Unsuffixed constants in the legacy target are made float by
  `-fsingle-precision-constant`. Explicit upstream double arithmetic remains software
  floating point; its current units are listed in the
  [developer guide](../../docs/DEVELOPMENT.md#foundation-test-boundary). Don't introduce new double
  math in hot paths, or change precision without a target regression test.
- **Transcendentals go through `idMath`.** Under `ID_PS2`, `idMath::Sin/Cos/SinCos/Tan/ASin/ACos/
  ATan/Floor/Ceil` forward to the polynomial and `cvt.w.s` implementations in `ps2/math/math.h`,
  and `Rint`, `Frac`, the `*16` range reductions and `F16toF32` no longer call libm. Never call
  `sinf`, `floorf`, `atan2f` and friends directly in id's code (the 2026-11-03 sweep replaced
  113 such sites, tagged `idMath wrapper`); the core gate's `math/transcendentals` check
  bounds the polynomials against newlib on target. `Pow`, `Exp` and `Log` still call libm.
  Double-typed sites (`CollisionModel_rotate.cpp` solvers, `Model_lwo.cpp`) were left alone.

## Portability traps

- Include `idlib/precompiled.h` in its own first block before `Game_local.h`,
  `Common_local.h`, `UsercmdGen.h` and similar headers, with a comment so clang-format
  cannot reorder them. A formatter pass broke the script probe this way; CI builds neither
  test target, so build them after formatting.
- C++20 reserves `requires`: members and parameters use `requiredItem`; the map key stays
  `"requires"` and save-field order is unchanged.
- Casts of menu/GUI/file/model interfaces use `ps2::DynCast`; register each queried derived
  type with its own `PS2_TYPE_DERIVED` hook (a parent's alias is not enough).
- `idClass::operator new` returns the shared heap pointer directly (16-byte alignment kept,
  no size prefix); over-aligned classes use the explicit aligned overloads.
- Fatal-error policy: `Error`/`FatalError`, script errors and allocation failures
  terminate via the primitive log sink; no desktop dialogs, no unwinding of C++ locals,
  no recoverable loading yet. Release owned resources before the fatal call.
- Common is staged and one-shot: static CVar registration cannot be rerun after shutdown,
  so partial-boot tests use fresh processes. `PS2_D3BFG_FOUNDATION` selects method
  providers, never a different class layout.
- The offline session stays LOADING until an explicit `LoadingFinished`; never infer map
  completion from Pump/Frame.
- id's `idODSStreamedArray` (traces, culling) asserts 16-byte-aligned arrays. Data borrowed
  from a cooked file (the D3WD mirror's per-surface indexes) is not aligned: read it directly.
- There is no `tr.guiModel` on the PS2. `RenderScene`'s gui model calls are tagged out;
  any other id path reaching `tr.guiModel` (a null pointer) needs the same seam (`DeviceContext`'s
  glyph fast path goes through `renderSystem->AllocTris`).
- The replaced frontend units (light/model passes, `Interaction.cpp`, shadow jobs, deforms,
  `GuiModel.cpp`) are not compiled. `R_EntityDefDynamicModel` and its two helpers live in
  `RenderEntity.cpp`; the PS2 creates no interactions (their loops are tagged out). Before adding
  a caller of anything in those units, give it a kept home or a seam.
- **Opening a container entry reads it whole** (`GetResourceFile`, any entry under 8 MB). For a
  small part of a large file use `fileSystem->ReadFileRange` (PS2), which reads the range from
  the container's stream; declarations read their text on demand this way (no
  `USE_COMPRESSED_DECLS` on the PS2, details in the reference, "Retail containers").
- **`idDict` hashes grow with their pairs** (2026-11-29, `Dict.cpp`): add pairs only through
  `AppendHashed`, and after `idHashIndex::Clear` give `Add` unmasked keys (`idStr::IHash`): `Clear`
  keeps the old `hashMask` until the first `Add`, so `GenerateKey` there masks with the old size.
- Failed plane/ray intersections leave the scale output untouched: check the return value.
  `idPlane( normal, dist )` stores `d = -dist` (the plane is n.p - dist): pass the distance along the normal,
  not the equation's offset.
  `FS_WriteFloatString` takes no `l` modifier (parser integers are `long`: `%ld`, `labs`).
- Abstract bases with virtual destructors only; disabling RTTI does not make deleting
  through a nonvirtual base safe.
- **The EE's main stack is 256 KiB; id's frames are PC-sized.** `idMaterial::Parse` kept 110 KB of
  parse state on it and a spawn overflowed (the state is the heap's now); `idStr::snPrintf` takes
  32 KB and every `idClip` query 16 KB. Check a new deep path with `ps2_memory`'s `STACK` line.
- **`DeclByIndex( type, i, false )` allocates** every listed decl's object, parsed or not (9,000
  materials, 2.5 MB); walk a type with the PS2's `AllocatedDeclByIndex`.
- **Code no retail data reaches is not built** (2026-12-04, reference "Code no retail data
  reaches"): the old GUI's widget windows (edit, choice, slider, bind, list, field, render), list
  GUIs and arcade windows (a GUI naming one is a fatal error at load), md3 and liquid models
  (unknown types), `idGameEdit`'s editor calls and curves' second derivatives. Production parses
  no text model, animation, `.proc` or `.cm`, builds no collision from map brushes and writes no
  binary caches; the test images keep those for the authored maps (`#if !defined( ID_PS2 ) ||
  PS2_D3BFG_TESTS`). A text md5 mesh is a default model and a text animation refused, both with
  a warning. Check new data or code against these before relying on them.
- **No newlib `scanf`, `asctime` or `ctime`**: they link 10 KB of `scanf` and 6 KB of integer
  `sprintf` for a few calls. id's vector parsers use `ps2::ScanFloats` (`ps2/scan_floats.h`, the
  same values as `%f`); newlib's own asserts end in `FatalError` (`log.cpp`'s `__assert_func`).

## Cooked script program

- Production never compiles scripts: it loads `base/script/doom_main.d3sp`, which
  `make script-cook-retail` (retail) or `make script-cook` (the authored headless fixture)
  compiles on the host with id's own compiler (`src/tools/script_cook`). Staging copies it.
- `Script_Program.h` has two modes: `ID_SCRIPT_IMAGE` (the PS2 default: slim `idVarDef`,
  `statement_t`, `function_t`, `idTypeDef` read from the image) and `ID_SCRIPT_COMPILER` (id's
  structures, for the cook, the script probe, the game test images and `SCRIPT_CHECK=1`). All
  objects of one image must agree. Runtime code may use only what both modes declare.
- After adding, removing or changing an `idEventDef`, regenerate the cook's
  `src/tools/script_cook/events.txt` and `src/ps2/game/event_callbacks.inc`
  (`python3 src/tools/scripts/script_events.py`; `--from-table` rewrites the second from the
  first) and cook again; the loader refuses a program whose events differ from the game's.
  `idClass::ProcessEventArgPtr` dispatches only the argument signatures in that `.inc` (23 of
  id's 510, and calls without arguments), and `idEvent::Init` stops on an event outside them.
- The host compile must stay bit-identical to the EE's (`make test-script-image`). Script-visible
  constants in the lexer/compiler paths must not depend on `-fsingle-precision-constant` or
  pointer width; details in the reference, "Cooked script program". GCC, Clang and MSVC build
  the cook, and CI requires their images of `src/tools/script_cook/tests` to match.

## Cooked map data

- Production reads a map's entities from `maps/<map>.d3me` (`make map-cook-retail`,
  `src/ps2/game/map_format.h`), never the text `.map`: the tag in `idMapFile::Parse` (`ParseCooked`)
  builds each `idMapEntity` with `idDict::Set` in file order and takes the geometry CRC the cook
  read from the map's `.bcm` (and checked against its `.aas48`). Test images fall back to text for
  authored maps without one. A sectioned map's section reads `<map>.sectionN.d3me`, `.d3wd`, `.bcm`
  and `.aas48.d3as` instead (`make sections-retail`) while `ps2::SelectMapSection(N)` (`ps2/map_section.h`) holds: select it before the render world
  loads and keep it until the map is gone, since every load of the map must read the same section. A
  section's world keeps surfaces (traces) only in the areas it plays in.
- **The EE lexer's numbers are not the PC's.** `idToken::NumberValue` multiplies the fraction digits
  by the float 0.1 (0x3DCCCCCC, the Token.cpp tag that keeps the host script cook bit-exact) where
  id's PC build used the double, so a parsed float can differ in its last bit. Anything that hashes
  parsed floats differs: the text `.map`'s geometry CRC came out 0x8876776c against the retail
  files' 0x8b89b51c, and the collision and AAS loaders refused them (reproduced on the host,
  reference "Retail map game data").
- Production reads a map's AAS from `<map>.aasN.d3as` (the same cook, `src/ps2/game/aas_format.h`):
  `idAASFileLocal::LoadCooked` streams the tables into the lists and checks every reference before
  building the reachabilities. `LoadText` (id's parse) exists only in test images, for authored
  maps, and in debug builds, where `ps2_verifyAAS` compares the two loads.
- A large file read once from start to end goes through `ps2::system::fs::OpenStreamed`
  (`streamed_file.h`, a 32 KiB window over `ReadFileRange`), not `OpenFileReadMemory`: the
  collision loader reads the 5.4 MB `.bcm` this way.
- `idStrPool::FreeString` moves the pool's last string into the freed slot (a tag: id's renumbered
  every later index, quadratic over a map's entity pairs, 3.85 s for mars_city1). Never read the
  pool by index expecting allocation order.
- **md5 animations read their frames on first use** (2026-11-29, tagged in `Anim.cpp`): `GetAnim`
  keeps a `.bMD5anim`'s header, joints and base frame; `UseFrames` reads the bounds and frames when a
  pose, origin or bounds needs them, and `ps2_animCache` (KB) unloads the least recently used. Only
  an `idMD5Anim` method may touch `bounds` or `componentFrames`, and none may keep a pointer into
  them past its call: the next load can unload them. A read the heap has no block for unloads the oldest
  frames first (2026-12-12, a probe allocation in `ReadFrames`). The file must still be mounted when a frame is
  read (a map's container holds its animations); `ps2_mapspawn MAP N verifyanims` compares them all
  with id's whole read. A cooked `.d3an` beside the generated file (2026-12-10, `ps2/game/anim_format.h`)
  is read instead: quantized frames, `componentFrames` empty, the samplers decoding each joint from
  `packedFrames` (`IsCooked()`). A new reader of an animation's frames needs a cooked branch too.
- **Collision models and weapons' models load on first use** (2026-12-03, tagged in
  `CollisionModel_load.cpp`, `Game_local.cpp`, `Target.cpp`, `Weapon.cpp`): nothing preloads a
  collision model (no `.preload` manifest, no precache in `CacheDictionaryMedia`, `idTarget_SetModel`
  or `CacheWeapon`'s brass), so a `.bcmodel` loads when a clip model first names it; a weapon's
  `model_view` and `model_world` modelDefs load when `GetWeaponDef` selects it. Both are synchronous
  reads in play ([TODO.md](../../docs/TODO.md), "Reads in play"). Reach these models through `LoadModel`/`TrmFromModel` and
  `SetModel`; never assume a preload made them resident.
- **Binary models load without silhouette data** (2026-11-29, tagged in `Model.cpp` and
  `Model_md5.cpp`): no silhouette indexes, duplicate vertices or silhouette edges, which only
  stencil shadows read. Code that needs them (a future shadow, run-time tangents) must not assume
  them on a binary surface. Model names `FindModel` cannot load become default boxes silently.
- **Model files' collision trees are collapsed** (2026-11-29, `CollapseTree` in
  `CollisionModel_load.cpp`): subtrees of at most 32 polygons and brushes become leaves as a
  `.bcmodel` loads; the map's `.bcm` keeps id's. id's trace results depend on the order polygons are
  tested in (shared edges, first contents, rotations' chord walk), so compare tree changes with
  `ps2_mapspawn ... verifycollision`, not for bit equality.
- **Collision vertices and edges carry no per-trace state** (2026-11-29): `checkcount`, `side` and
  `sideSet` live in the manager's arrays; reach them only through `CM_VERTEX_TRACE`/`CM_EDGE_TRACE`, and
  edges hold 16-bit vertex indexes. A change to collision code that should not change results is
  checked with `ps2_mapspawn ... collisionhash` in both builds (the hashes must match).
- **Window GUIs page out far from the player** (2026-11-29, `ps2/game/gui_residency.cpp`, tagged in
  `UserInterface.cpp`): past three portal hops a GUI frees its windows (`desktop` null) and keeps its
  state dict, and their `WriteToSaveGame` image if a window script ran. Any method that needs the
  windows pages them back in; new code that reads `desktop` or holds a window pointer across frames
  must do the same (`EnsureWindows`) or pin the GUI. A page-in parses the map's `.bgui` again, so the
  tokens must stay loaded for the map.
- **Static models nothing names are not spawned** (2026-11-30, `ps2/game/folded_statics.cpp`, tagged in
  `Game_local.cpp`): a func_static the D3WD marks folded (merged whole, named by no entity value or script
  string, only placement and drawing keys) keeps only its clip model, linked to the world entity, so
  `FindEntity` does not find it and nothing loads its model. New data or code that names one must be seen
  by the cook (`assets::MarkFoldedEntities`), which then keeps it; check with `ps2_mapspawn ... cliphash`
  against `ps2_foldStatics 0`.
- **Lights nothing names are not in the D3ME** (2026-12-02, `assets::UnspawnedLights`): a `light` with no
  model and no sound key, bound to no mover or joint, named by no other entity's value and no string or
  `$name` of the map script, is left out of the map's and its sections' D3MEs (its light is baked; a bound
  light moves and draws through the projector, so it spawns). Data or code that names a light must be seen
  by the cook, which then keeps it. `idLight` marks the light defs it creates baked unless bound
  (`world::MarkLightDef`, tagged in `Light.cpp`).
- **`map MAP` runs id's `ExecuteMapChange`** (2026-12-02, `FrameProduction`): a sectioned map
  loads section 0, `UnloadMap` frees the render world's map, `MapShutdown` the AAS, and leaving
  (`disconnect`, `LeaveGame`) runs id's level purge without the shell. No wipe, preload manifest,
  pause menu or autosave; the player has no HUD or PDA handler until their movies are admitted. The
  load draws the PS2's loading screen (the map's cooked `<map>.loadscreen.gstx` and a bar), redrawn
  from `UpdateScreen` inside the loading Common frame; its bar reads `ps2/load_progress.h`, whose
  stages Common and the spawn set: a new long step in a load should count itself there. A visible
  load releases the menu and every retail image's pages but the console charset; leaving reopens the
  menu signed in (`ReturnToFrontEnd`). Details in the reference, "Common's map change in production" and
  "The menu's New Game on the game's data".
- **The screen draws the player's view** (2026-12-04, `Present` in `ps2/system/presentation.cpp`):
  with a map loaded, `idGameLocal::Draw` (`RenderPlayerView`, `SingleView`, the fx manager's
  `RenderScene`), a cinematic's camera included, and id's screen fade over it. `PlayerView.cpp`'s
  portal sky view and fullscreen effects are tagged out (both need `CaptureRenderToImage`); without
  a HUD handler `SingleView` stops after the world. `ps2_world view` stands in until `ps2_world off`.
  mars_city1 opens on its arrival cinematic, and BFG has no cinematic skip.
- **The pad drives id's usercmd generator** (2026-12-04, `UsercmdGen.cpp` built; `Sys_Poll*` in
  `ps2/input/devices.cpp`): the pad reports id's joystick events (buttons as `J_ACTION`, L2/R2 as
  trigger axes, sticks as axes, y downwards) and boot binds id's console layout. A command's turning
  is timed by the game frame, not the wall clock. The console and `game->InhibitControls()` hold
  commands. The core images keep `usercmd_stub.cpp`; the game test images poll no device.
- **Game time follows the clock** (2026-12-12, `GameTicks` in `common_production.cpp`): each Common frame
  runs the elapsed EE time's game ticks (1/60 s each, at most 50 ms a frame, as id's `Common_frame.cpp`),
  so animation and AI keep real speed at a low frame rate (one tick a frame played a 15 fps debug session
  at a quarter speed). `ps2_fixedTic 1` gives one tick a frame: every test runner that loads a map sets it,
  and a new runner must too, or its frame-counted waits land on varying game times.
- **The player's HUD draws over the view** (2026-12-05, `ps2/ui/hud.cpp`, reference "The player's
  HUD"): `hud.bswf` is the UI profile's third movie, staged in every visible game package; headless
  players have no HUD. `idGameLocal::RunFrame` and `Draw` run its frames and scripts in its execution
  scope (`HudScope`); it advances on `gameLocal.time` and draws in `idMenuHandler::Update`. Sprite
  materials that are not UI images are left out by name (`SetMaterial`), as are `SingleView`'s
  world-material overlays. New HUD work that calls the screen outside a game frame or the view needs
  a scope of its own. Its multiplayer sprites are cooked out (`strip_instances`, 2026-12-06): never
  rely on `mp_info`, `hitInfo`, `mpWeapons`, `mpChat`, `connectionMsg` or `respawnMessage` existing.
  Every movie's sprite commands are offsets into the sprite's buffer (no bitstream each).
- **Rigid entities draw through their game entity** (2026-12-05, reference "Rigid entities drawn by the
  game"): `idGameLocal::RegisterEntity` binds each entity by name to the cooked world's drawn record
  (`world::BindEntity`), and from the first bind no area draws those records: an unspawned, removed or
  hidden one draws nothing, a moved one draws with its transform from the rest pose. A record draws
  only while its render entity's model is the record's. The cook places moveables and items from their
  `def/*.def` class (2026-12-06); entities spawned in play and md5 models draw nothing yet, and drawn
  records are not in the CPU mirror (render-world traces miss them).
- **Switchable lights draw through their light defs** (2026-12-06, tagged in `Light.cpp`): `idLight`
  binds its def to its cooked layer by name (`world::BindLight`) when it creates it and unbinds it when
  it frees it; a layer's level follows its lights' shader colours, so On/Off, levels and fades show
  with no other call. A light the game never spawns leaves its layer dark. mars_city1's start-room
  lights stay off in section 0: the hangar cinematic that switches them lies in section 2 ([TODO.md](../../docs/TODO.md), "Sections and transitions").
- **No `.skin` files on the PS2: a map's skins are cooked** (2026-12-12): production registers no
  `skins` folder (id's `Init2`, sound shaders too), and the world cook writes `<map>.d3ks`
  (`ps2/game/skin_table_format.h`), the skins the map's entities name with only the remaps of materials
  its meshes draw. `idGameLocal::LoadMap` loads it, `MapShutdown` frees it, and `idDeclSkin::Parse` fills
  a skin it names from it (tagged); any other skin parses from its text (the 20 declared in material
  files) or is id's default, every material to `_default`. Registering the 650 declarations cost 178 KB of
  debug heap after a spawn; the table costs 60. New data that names a skin must be seen by the cook's walk
  (`AddClassMeshes`: models' `skin`, every `skin*` key). The same walk finds the meshes a class may draw in
  play: `model_gib`, `model_tracer`, and the classes its `def_projectile*`, `def_drop*`, `def_debris*` and `def_ejectBrass`
  keys spawn; a new key that spawns a model must be added there, or it draws nothing. A class the map never places
  (a monster to spawn while testing) needs the world job's `extra_classes` (2026-12-15): it walks with the map's
  entities, and its meshes', rigid models' and animations' binaries from containers the map does not mount are
  staged loose (`<stem>.extra.json`).
- **id's level purge resets the UI's file-declared materials** (`guiSolid` from retail `guis.mtr`):
  a 2D draw parses a purged material again (`EnsureNotPurged` in `MaterialProfile`); new 2D code
  that reads a material's stages itself must do the same. Names the cooked catalog draws take the
  catalog's one-stage text even where a file declares them (tagged in `idMaterial::Parse`).
- **The map file is freed after each load** (2026-11-30, tagged in `Game_local.cpp`): `gameLocal.mapFile` is
  null during play. Read the map's entities through `GetLevelMap` (it parses the `.d3me` again) or keep what
  you need at the spawn; `LoadMap` parses it again even for the same map.
- Window GUIs (in-world screens) load from the map's retail `.bgui` (`uiManager->Preload`); their
  fonts are logical (`idFont( name, logical_t )`, no glyphs) outside the cooked UI profile or before a
  UI owner exists. With `s_noSound` every sample is the default one, read from no file. The static
  vertex cache hands out handles for bytes it never stores; the frame caches stay unavailable.
- A material stage's image that no UI catalog draws is a game image (`ImageFromFile`,
  `image_backend.cpp`): a name and a sampler, no pixels, in every presentation; the world pass
  draws the cooked D3TX by material name. They are freed after the declarations
  (`ShutdownGameImages`).

## No multiplayer on the PS2

- `common->IsMultiplayer()`/`IsServer()`/`IsClient()` are inline `false` and
  `idPlayer::IsLocallyControlled()` is `true` under `ID_PS2`; one local player, client 0.
- The network virtual families (`ClientThink`, `ClientPredictionThink`, `Write`/`ReadFromSnapshot`,
  `Client`/`ServerReceiveEvent`, `InterpolatePhysics`, physics `Interpolate`/snapshots), the
  `idGame` network virtuals, the session/lobby multiplayer methods, the CTF classes and the
  snapshot sources don't exist on PS2. Don't add callers; guard id code that needs them.
- id declares overrides without `override`: removing a base virtual leaves each override a
  new virtual that keeps its code. Guard a family completely (base, overrides, callers).
- Kept for saves and SP: `si_*` cvars (`serverInfo`), `FullscreenFX_Multiplayer`, CTF event
  definitions, entity snapshot members, the `idMultiplayerGame` stub. Details are in
  [memory-budget reference](../../docs/reference/memory-budget.md#multiplayer-code-compiled-out-2026-10-30).

## Debug-only code

- Developer support (debug drawing, test/edit tools, debug-cvar branches) goes under
  `#if !defined( ID_PS2 ) || PS2_D3BFG_DEBUG`; developer prints use `DEV_PRINT( common->DPrintf( ... ) )`
  (`Common.h`). Both compile out of PS2 release builds with their strings and arguments.
- Debug virtuals (AAS show/test, collision draw, physics `DebugDraw`) are guarded in the
  interface, every implementation and every caller; the render world's debug primitives
  stay in the interface and draw nothing in release.
- Developer cvars wrap their definition and every `extern` in `DEV_CVAR( ... )`
  (`CVarSystem.h`); every release reader goes under the debug guard, with an `#else` that
  folds in the default when the read is an expression. Release then behaves as the default.
  Archived cvars stay registered (readers still guarded) so a saved value survives a
  release run, as do cvars named in retail data, scripts, test runners or string lookups.

## Retail SWF admission model

- Retail movies construct resource-only: `idSWF(..., nullptr, true)` loads the dictionary
  but skips Run/RunActions/RunTo, and `LoadBinary` refuses any other movie. Never clear
  `resourceOnly` to bypass a missing admission.
- Admissions are separate and cumulative: `EnableResourceExecution` (placement/AVM1
  preflight, native timeline advance and minimal widget callbacks under a checked scope),
  `EnableResourceRender` (native `Render` draws without running frames, inside draw plus
  execution scopes), `EnableResourceEvents` (`SE_KEY` keyboard/pad only; pointer, text,
  axis, `useFunction`, `waitInput`, `focusWindow` refused; only the native menu enables it).
- Assertion builds authorize callbacks and seeks by identity: compare the resolved function
  object and owner, not a mutable name. A handler a key reaches must be a `WrapWidgetSWFEvent`
  whose target is one of the menu handler's live widgets. Reject callbacks/seeks that could
  destroy an executing descendant; check every active script source and receiver.
- Static validation does not bound dynamic work: assertion builds keep instruction, call,
  stack and allocation budgets and cap argument lists at `SWF_MAX_PARMS` (16). Release builds
  rely on the load-time preflight and debug runs of the same retail scripts, and accept UB.
- Install real widget callbacks before activation; call `Activate(true)` before querying
  frame-one children. Advance once per Common frame before GS submission; redraws reuse
  the previous movie time.
- Teardown order: movies, then the font cache, then UI images/geometry, then the GS device,
  before declarations and idlib. Fonts borrow materials/images and movies borrow fonts;
  a movie reload may keep the warm font/image cache, full shutdown must recover the ledger.
- **Localized strings are read on demand** (2026-12-03, `ps2/ui/language.h`): on the PS2
  `idLocalization::GetString`/`FindString` and `idStrId` read the UI's cooked dictionary through an
  8-page cache, so a returned string stays valid only until eight other pages have been read. Copy
  it (an `idStr`) before looking up more; never keep the pointer. Only a movie package opens the
  dictionary (a movie as it prepares, or a visible map load before its window GUIs parse: id
  localizes their text then, `ui::OpenEnglish`); without it a key comes back unchanged. No text dictionary loads (`LoadDictionary`,
  `InitLanguageDict` are compiled out); id's `idLangDict` class remains for the localize tools.

## Reference index

[docs/reference/doom3-engine-cpp.md](../../docs/reference/doom3-engine-cpp.md) sections:
Core portability findings (cvars, jobs, polynomial, memory files); Retail UI format findings
(fonts, DeclManager names, containers); Inactive retail SWF resources; Retail containers and
declaration residency; Campaign portability findings (headers, class factories, script
compiler, casts); Native SWF and font loading; Staged Common and offline profiles;
Portable logical sound; Resident link findings (removed JPEG/zlib, renderSystem binding); Initial
native game fixture; Native collision fixture; Native player-physics fixture; Bounded native
player fixture; Scoped retail execution; Native shell menu; Native edit-text drawing; Native
BSWF atlas records; Cooked script program; Retail map game data; The map's spawn; Binary models
without silhouette data; md5 animation frames on first use; Window GUIs paged by distance; Dicts
sized to their pairs; Collision trees collapsed; Collision per-trace state apart from the models; Static
models folded into the world; The map file freed after the spawn; Common's map change in production; The
menu's New Game on the game's data; The English dictionary on demand; Weapon view models and
collision models on first use; Code no retail data reaches; The player's view; The pad's user commands;
The player's HUD; Rigid entities drawn by the game.
