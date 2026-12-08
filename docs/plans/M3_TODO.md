# M3 implementation TODO: a game-loaded map in production

Companion to [IMPLEMENTATION_PLAN.md](IMPLEMENTATION_PLAN.md)'s M3 (section 12) and the
prerequisites at the top of [RENDERING_TODO.md](RENDERING_TODO.md). Opened **2026-11-27** from a
survey of the tree; M3.1 is done (2026-11-27). The goal: production loads
`game/mars_city1` through Common's own map change, the game spawns it from the retail data, draws
its player view, takes the pad's input, saves and loads, and unloads back to the ledger. It also
closes R2's remaining gate items (load-game, the game's door closing its portal for sound).

Tick items as they land and record their acceptance in [PORT_STATUS.md](../PORT_STATUS.md). Every
step keeps `test-headless`, `test-headless-retail`, `test-map`, `test-world`, `test-world-retail`
and `test-ui` green and the production link free of test inputs. AI animation and skinning (R4),
sound output, and everything the renderer does not draw yet (lights, particles, world GUIs) stay
out of scope: the game must run with them present and undrawn.

## Where production stands (2026-11-27)

- **Production never leaves `NOMAP`.** `idCommonLocal::Frame` calls `FrameProduction`
  (`common_frame.cpp:406-415`, `common_production.cpp:276`) instead of id's frame body, so the
  session's `LOADING` never reaches `ExecuteMapChange` (`common_frame.cpp:617-622`). A
  `sessionCommand` from the game is fatal (`common_production.cpp:291`). The `map` command calls
  `StartNewGame`, which puts the offline session in `LOADING` for good: only `ExecuteMapChange`
  calls `LoadingFinished` (`Common_load.cpp:556`).
- **`ExecuteMapChange` would stop at the renderer.** In call order (`Common_load.cpp:394-666`):
  `StartWipe` (`CaptureRenderToImage`), `renderSystem->BeginLevelLoad`, `LoadLoadingGui`
  (`new idSWF("loading/default")`, `LoadLevelImages`), `Preload`, then the render world and the
  game load, `usercmdGen->InitForNewMap`, `EndLevelLoad`, the autosave, and
  `BeginAutomaticBackgroundSwaps`. The renderer calls fail by method name
  (`logical_renderer.cpp:231-244`); `usercmdGen` is unsupported (`input/usercmd_stub.cpp`); the
  autosave reaches the save pipeline, whose every member is fatal (`system/filesystem.cpp:614-655`).
- **Only the test image has loaded a map in the game**, and only the authored `headless_map`:
  `map_boot.cpp:66-82` calls `InitFromMap` and `game->InitFromNewMap` directly, bypassing Common
  and the session, with no player, one idle AI without a mesh, and no models, sounds, images or
  GUIs. Its fixture branches are `PS2_D3BFG_TESTS` code in id's game (`Game_local.cpp:1248-1252`,
  `2358-2368`, `Player.cpp:1318-1830`).
- **The retail map's game data is in id's own forms**, in `maps/mars_city1.resources`: the text
  `.map` (5,475,467 bytes: 4.85 MB brushes and patches, 592 KB entities), `generated/maps/game/
  mars_city1.bcm` (5,378,192, 425 models, CRC `0x8B89B51C`), the text `mars_city1.aas48`
  (1,961,240, the same CRC) and `generated/guis/game/mars_city1.bgui`. The map scripts are in the
  cooked program (`map_marscity1::*`). None of these had been read on the PS2 (M3.1 has since).
  Opening a container entry under 8 MB reads it whole, so the `.map` and `.bcm` each sit in memory
  while they parse.
- **Models:** static binaries (`.blwo`, `.base`) load without the vertex cache; every `.bmd5mesh`
  reaches `vertexCache.AllocStaticVertex` (`Model_md5.cpp:760-762`, `tr_trisurf.cpp:1836-1838`),
  and `idVertexCache::ActuallyAlloc` fails by name (`logical_renderer.cpp:440`). Source model
  import (ASE, LWO, MA) is fatal (`model_import.cpp`). The cooked render world registers only the
  `_areaN` models, not the map's inline `func_static_N` brush models the game looks up.
- **Sounds:** `SoundSample::LoadResource` reads `<name>.wav` (`audio/sound_backend.cpp:73-100`)
  whatever `s_noSound` says, and the retail data has no `.wav`.
- **Cinematics:** a material with a `videomap` fails at load (`image_backend.cpp`, `idCinematic`).
- **Drawing:** `Present` draws only the `ps2_world` viewer's camera (`presentation.cpp:1239`);
  nothing calls `game->Draw`. `scene::RenderView` draws the `_areaN` entities alone
  (`scene.cpp:153-234`), so game render entities are linked into areas but never drawn. The D3WD v5
  entity records are validated and unused (`world_format.h:126-149`).
- **Saves:** `File_SaveGame.cpp` is not built (it needs zlib; the plan is miniz,
  [doom3-engine-cpp.md](../reference/doom3-engine-cpp.md)), the session's save and load are
  `OFFLINE_UNSUPPORTED` (`offline_session.cpp:729-737`), `GetSaveGameManager` fails by name, there
  is no memory card code, and `Sys_DefaultSavePath` is the package root (`sys.cpp:765-774`).
- **The menu:** `StartMenu`, `ExitMenu` and `MenuEvent` are fatal (`common_campaign.cpp:63-65`),
  so `LeaveGame` and `Stop` are too. The shell's new game issues `map game/mars_city1 0`
  (`MenuHandler_Shell.cpp:1227`).
- **Memory:** retail `startup-game` is 5,389,144 bytes of backing (debug), with a 21.6 MB heap gap.
  The D3WD is 5.78 MB whole; texture copies stream within 2 MiB. No figure exists for the game's
  side of a retail map (the parsed `.map`, collision, AAS, spawned entities, models).

## Decisions

- [x] **The `.map` on the PS2** (2026-11-27, the user's call after M3.1's first run): a host-cooked
      binary file of the map's entities, loaded straight into `idMapFile`'s types without the lexer
      (D3ME, `make map-cook-retail`), carrying the geometry CRC of the retail `.bcm`, which the cook
      checks against the `.aas48`. The text parse took 12 to 52 s of EE time at an 18.9 MB peak, and
      its CRC came out wrong (M3.1 below). `idGameLocal::GetLevelMap`, which parses the `.map` again
      with primitives, serves only `idGameEdit`'s editor calls.
- [x] **The loading screen** (2026-12-02, the user's call): a PS2 screen, not id's `loading/<map>`
      SWF: the map's own loading picture from the game's data (`guis/assets/loadscreens/<map>`, in
      every map's container), whole and letterboxed into the 4:3 screen, over a simple progress bar.
      The picture is game data the port does not distribute, so the map cook converts it
      (`<map>.loadscreen.gstx`). id's wipes capture the frame (`CaptureRenderToImage`), which the PS2
      skips.
- [ ] **Where saves go first:** the package folder (host, USB, HDD: works in every gate) before the
      memory card (libmc, rom0 MCMAN/MCSERV, [ps2-platform.md](../../.claude/rules/ps2-platform.md)).
- [x] **What `s_noSound` loads** (2026-11-28, the user's call): the default sample for every sound
      shader (no data read), until the sound milestone cooks the retail `.idwav` data.
- [x] **Where M3.2 runs** (2026-11-28, the user's call): in production, with the retail data and the
      cooked program, through the debug `ps2_mapspawn MAP [FRAMES [noworld]]`, not the game test
      image.

## M3.1: the retail map's game data, measured

Done 2026-11-27 in production rather than the game test image: production is where Common's map
load will run, with the retail declarations and containers and the cooked script program. The
debug command `ps2_mapdata MAP` (`src/ps2/game/map_data.cpp`) loads a map's game data step by
step as `LoadMap` does, prints the ledgers after each step, and frees it; the debug
`make test-headless-retail` runs it twice on mars_city1 (docs/testing/production.md). Figures in
the memory-budget reference, "Retail map game data"; findings in the engine reference, same title.

- [x] The `.map` parsed as text on the EE: 51.9 s cold, 12.0 s warm, an 18.9 MB peak, and a
      geometry CRC of 0x8876776c where the retail `.bcm` and `.aas48` carry 0x8b89b51c. The EE's
      lexer multiplies by the float 0.1 where id's PC build used the double (reproduced on the
      host), so the collision and AAS files refuse it. Replaced by the D3ME (decision above): the
      same entities, the same 8,095,507-byte ledger, in 0.15 to 0.38 s.
- [x] `collisionModelManager->LoadMap` from the retail `.bcm` (425 models, no rebuild) and the
      entities' `.bcmodel` preloads: 6.18 MB resident, 0.8 to 1.0 s. Its materials parse with their
      stages, which needed game images (stage images no UI catalog draws: a name and a sampler).
- [x] The text AAS: `aas48` loads (1.17 MB, 2.2 to 3.3 s); the other five types are not shipped.
- [x] Recorded: the game data holds 9.62 MB above the NOMAP ledger and peaks 14.33 MB above it
      while collision loads, on top of the D3WD's 5.78 MB when Common loads the render world first:
      about 25.9 MB of a 27.3 MB arena before any entity spawns.
- [x] The `.bcm` read in pieces (2026-11-28): `LoadCollisionModelFile` streams it through a 32 KiB
      window (`ps2::system::fs::OpenStreamed`); the collision step's peak falls from 20.15 MB to
      14.80 MB, `TAG_TEMP` from 5,378,192 bytes to 33,076.
- [x] The AAS cooked (2026-11-28, the user's call): `make map-cook-retail` writes
      `mars_city1.aas48.d3as` (D3AS), which `idAASFileLocal::LoadCooked` streams into its lists
      in 0.34 to 0.36 s (2.2 to 3.3 s as text), at a 69,744-byte `TAG_TEMP` peak (3.9 MB as text).
      The debug `ps2_verifyAAS` compares it with id's text parse on the target: no integer differs.
      The game data now peaks 9.69 MB above NOMAP (14.33), about 21.3 MB with the D3WD (25.9).
- [x] Collision measured with its preloads (2026-11-28): `ps2_mapdata` passed `Preload` the stripped
      map name, which found no `.preload` manifest, so the 183 `.bcmodel`s the game preloads were left
      out. With them collision is +9,998,684 bytes (6,177,984), 1.6 to 2.0 s, and the map's game data
      peaks 13.56 MB above NOMAP.
- [x] Where the 4.4 to 5.0 s of freeing goes (2026-11-28, `MAPDATA_FREE`): 3.85 s is
      `delete mapFile`, whose 16,334 pairs free their pooled strings through `idStrPool::FreeString`,
      which walks the whole pool for each one; the AAS takes 45 ms, the collision 0.2 to 0.3 s.
- [x] Freeing pooled strings made constant time (2026-11-28): `idStrPool::FreeString` moves the
      pool's last string into the freed slot and only its hash entry. Deleting mars_city1's
      `idMapFile` takes 52 ms (3,849); the map's game data frees in 0.3 to 0.4 s (4.1 to 4.2).
- [x] `idReachability` has a virtual destructor (2026-11-28): the AAS file deletes every
      reachability through the base, and a special one's dictionary leaked (undefined behaviour).
      Each reachability is 4 bytes larger: +44,156 bytes for mars_city1's 11,039.

## M3.2: mars_city1 spawned (production, `ps2_mapspawn`)

`InitFromNewMap` with the retail map and the cooked script program, still without Common's map
change: every entity spawns and the game runs frames with an empty usercmd. Fix what the spawn
reaches. The debug `ps2_mapspawn` follows `ExecuteMapChange`: the container, the map's GUIs
(`uiManager->Preload`, which `renderSystem->Preload` will call in M3.3), the cooked render world
into Common's, `InitFromNewMap`, the frames, `MapShutdown`, with the ledgers after each step.

- [ ] **The spawn does not fit in memory (2026-11-28 survey; the plan is the next section).** With the render world the heap runs
      out (26.78 MB live in the 27.2 MB arena) while the AAS loads, before any entity spawns. Without
      it (`noworld`) it runs out loading an md5 animation, at 25.44 MB live: collision 9.46 MB, md5
      animations 2.85 MB and counting (408 loaded), the containers' tables 1.90 MB, the script
      1.62 MB, the AAS 1.45 MB, declarations 1.39 MB, hashes and lists 1.95 MB. The render world adds
      7.67 MB (the D3WD 5.78 MB, its area models and surfaces). Measured whole with PCSX2's 128 MB
      (`ExtraMemory`, a 128 MB heap cap; since 2026-11-29 `make HEAP_ARENA_MB=128`): after `InitFromNewMap` the
      ledger is **65.7 MB**, against the console's 27.2 MB arena. md5 animations 16.98 MB (1,656
      loaded), collision 9.43, the render world 6.29, entity objects (`TAG_IDCLASS`) 4.64, window
      GUIs (`TAG_OLD_UI`) 4.47 in 49,183 allocations, md5 mesh geometry 4.6 (1.7 of it silhouette
      data for stencil shadows the PS2 never draws), hashes and lists 4.19, declarations 1.70, the
      script 1.64, the AAS 1.45. The spawn took 17.9 s of EE time; 60 frames ran at 16 ms each.
- [x] Static vertex and index caches that need no GPU (2026-11-28): the static set hands out id's
      handles for bytes it never stores, so `.bmd5mesh` models load; the frame sets stay unavailable.
- [x] `s_noSound` makes every sample the default one (2026-11-28), without reading a file; every
      default sample shares one static 512-byte square wave.
- [x] The map's window GUIs load (2026-11-28): from the retail `generated/guis/<map>.bgui`, id's
      tokenized GUIs (65 files the entities name, 73 in the file), which `uiManager->Preload` reads
      (432 KB, 72 ms); production now runs `uiManager->Init` and `Shutdown`. Their fonts (`an`,
      `micro`, the default) are the UI catalog's in visible packages and logical (a name and no glyphs)
      headless. The renderer draws in-world GUIs since
      2026-12-06 (RENDERING_TODO R7 G2), their text since 2026-12-07 with the fonts' atlases the world
      cook adds.
- [x] Material stage images load as game images (name and sampler, no pixels), headless too
      (M3.1, 2026-11-27: the collision load parses 558 materials).
- [x] Cinematic materials load a stand-in instead of failing (2026-11-28): `idCinematic::Alloc`
      returns id's base cinematic (loads nothing, no frames, length 0), and a `soundmap` stage's
      `idSndWindow` the same; the material keeps its stage.
- [x] Lights without a shader find their defaults (2026-11-28): `InitLogical` looks up
      `lights/defaultPointLight` and `lights/defaultProjectedLight` as `R_InitMaterials` does (a
      light entity's render light took its falloff from a null material).
- [ ] The cooked render world registers the map's inline brush models (`func_static_N` and the
      other `*_N` names the `.proc` defined) from the D3WD, so `FindModel` finds them: as empty
      models for the merged entities, with their own surfaces for the rigid ones (M3.5 draws them).
      Since 2026-11-30 the folded entities do not spawn (step 7 of the memory plan); 317 default boxes
      are left, for the partial and drawn merges and the inline models the cook kept.
- [ ] Every model, skin, particle, animation and GUI the spawn asks for is found in the retail
      binaries; list any that falls back to source import and cook or refuse it by name.
- [ ] The full player: `SyncPlayersWithLobbyUsers` spawns the real `idPlayer` (not the fixture's
      restricted one) at the map's `info_player_start`, with its weapons and HUD GUI loaded. The
      2026-11-28 survey spawned none: production's offline session has no lobby user.
- [ ] 60 frames of `RunFrame`, then `MapShutdown`; three cycles return the ledger exactly after a
      warm one. Record the spawn peak and the in-map ledger.

## The memory plan: mars_city1 in 27 MB (2026-11-28)

The user's call after the survey: plan the whole cut before changing code. The figures are the
debug survey's (`ps2_mapspawn` with 128 MB, memory-budget reference "The M3.2 spawn survey") and a
host estimate of each area's neighbourhood (below).

**The budget.** The debug arena is 27.2 MB (release about 0.7 MB more: a smaller `PT_LOAD`), and
NOMAP holds 5.84 MB of it. A visible game needs room the headless survey did not use: up to 2 MiB
of streamed texture copies, the HUD and PDA movies (not measured yet), the frame arena, load-time
peaks and fragmentation. Target: **at most 21 MB in a map**, about 15 MB above NOMAP, where the
spawn now needs 59.9 MB above it.

**Where it goes, and what each lever would leave** (MB, requested):

| Owner | Now | Lever | Left | Size |
| --- | --- | --- | --- | --- |
| md5 animations (1,656 allocations) | 17.0 | load each on first play, read through the streamed file, an LRU budget unloads the oldest; later 16-bit frames (done 2026-11-29: 1.05 after the spawn, 2.0 with 60 frames) | 2.5 | medium |
| Collision (`.bcm` 5.8, 183 entity `.bcmodel`s 3.8) | 9.4 | host-cooked compact models without id's per-trace scratch fields; entity models loaded with their entity, not the whole preload manifest | 4.5 | large |
| Render world (VU1 packets 3.8 of the D3WD) | 6.3 | packets streamed per area as the textures are (done 2026-11-30: 2.52 after the spawn, plus up to 1.57 of copies in a drawn view) | 3.0 | large |
| Window GUIs (149 instances, 49,183 allocations) | 4.5 | load an entity's GUI when its area is near (the game keeps the entity's state and named events) (done 2026-11-29: 96 instances, 0.83 after the spawn) | 1.0 | medium |
| Entity objects (2,111) | 4.6 | measure by class; fold unnamed, unscripted `func_static`s whose geometry the D3WD merged into the world's collision (done 2026-11-30: 328 folded, 4.27 after the spawn, and their 0.6 MB of render models never load) | 3.5 | medium |
| md5 mesh geometry | 4.6 | no silhouette edges, silhouette indexes or duplicate vertices (no stencil shadows on the PS2: 1.7; done 2026-11-29: −1.58) | 2.9 | small |
| Hash tables and lists | 4.2 | measure owners; `idDict` hashes sized to their pairs, lists sized exactly (done 2026-11-29: 2.81 after the spawn) | 2.2 | small |
| Container tables | 1.9 | entry names in one string block (done 2026-11-29: 0.39) | 0.4 | small |
| Smoke particles | 0.7 | the pool sized to what the map uses (done 2026-11-29: 2,048 smokes, 0.14) | 0.2 | small |
| Declarations, script, AAS, strings, anim tables, models, physics, the rest | 11.5 | purged at level load (M3.3); measured again after | 11.0 | — |
| **Total** | **65.7** | | **~31** | |

**Every lever above still leaves about 31 MB**, 10 MB over the target. The rest needs either more of
the map's data resident only near the player, or a smaller map.

**What is near the player** (host estimate from the retail `.bproc`'s area tree and portals, the
map's entities, and the retail entity and model declarations; it finds about half the animation
bytes, missing the NPCs' head models, which stand with their bodies):

| Within | Animations (median / most) | GUI instances (median / most) | Entities (median / most) |
| --- | --- | --- | --- |
| 1 portal hop | 0.13 / 1.97 MB | 2 / 18 | 69 / 333 |
| 2 portal hops | 0.39 / 2.17 MB | 6 / 28 | 139 / 579 |
| 3 portal hops | 1.00 / 2.82 MB | 11 / 30 | 168 / 599 |

The whole map references 8.5 MB of animations by this count and 149 GUIs; 420 entities, 6.2 MB of
their animations, have their origin outside every area (cinematic actors among them). So the heavy
per-entity media (animations, GUIs, entity collision models, md5 meshes) is local: resident within
two or three portal hops, it is a fifth to a tenth of the map's.

**Two ways to close the rest:**
- **One map, paged by area.** Every entity spawns (the game's logic needs them all), but its media
  is resident only while its area is within N portal hops of the player, loaded by the background
  loader like the world's textures and released under a budget. id's code holds pointers to these
  resources, so each kind needs a handle that can be empty: the most engine work, no change to the
  game.
- **The map in sections.** The host cooks mars_city1 into several smaller maps with load points,
  each with only its entities, and carries the game state across (as the map transitions of M3.7
  do). Less engine work, but it changes the level and needs its scripts, triggers and objectives
  split by hand or by rules.

**Two executables, explored (2026-11-28, the user's idea): about 0.2 MB, not worth it.** A front-end
ELF with the main menu and a game ELF without it, switched with `LoadExecPS2`, would remove only the
code and static data the game never runs. The release ELF loads 4.15 MB (3.19 MB of code, 0.26 MB
read-only, 0.66 MB of BSS); almost all of it is engine and game code both would need. The in-game
HUD, PDA and pause menu are SWF movies too, and the pause menu is the shell itself
(`Shell_CreateMenu( true )` in `ExecuteMapChange`), so the SWF runtime, `ps2/ui`, the shell handler,
its settings screen, the fonts and the catalog stay; the front end's heap (its movie and pages) is
freed before a map loads anyway, and the boot's 190 KB of IOP drivers already returns to the heap.
What only the main menu uses: the credits screen (189 KB, 184,635 of them its text in `.rodata`),
the press-start, root and single-player screens (about 12 KB). BSS belongs to the game (event
queue 152 KB, `idGameLocal` 151 KB, the loader's buffers 51 KB, the console 32 KB). A switch would
also cost a full restart each way (IOP reset, the declaration scan, the script program), about
5 s, and carry the session state across in arguments or a file.
- [x] Instead: the credits text read from a data file when the credits screen opens, for the same
      gain without a second executable (2026-11-29): `base/credits.txt`, read as the screen shows and
      freed as it hides. The release ELF loads 13,056 bytes less, not 185 KB: the text is 8,394
      bytes, and the table's pointers and types the rest.

**Order.** Every lever in the table is needed either way, so they come first, largest return
first; each is re-measured with `ps2_mapspawn`. The choice between paging and sections is made when
their remainder is known.

- [x] 0. A measurement build (2026-11-29): `make HEAP_ARENA_MB=128` builds `build/debug-heap128`
      (debug production only) with the heap's cap raised, and `src/tools/scripts/run_mapspawn.py
      --heap 128` stages it, sets PCSX2's `ExtraMemory` for the run and restores the ini, and prints
      each checkpoint's ledger, the animation cache and the spawn's largest tags (production.md,
      "Measuring a map that does not fit"). Until the map fits, the figures come from this build.
- [x] 1. md5 animations' frames on first use (2026-11-29): `GetAnim` reads a `.bMD5anim`'s header,
      joints and base frame through an 8 KB window; its bounds and frames are read the first time a
      pose, origin or bounds needs them, and the least recently used unload past `ps2_animCache`
      (2 MB). `TAG_MD5_ANIM` after the spawn: **17.01 → 1.05 MB** (13 animations' frames loaded);
      the spawn **65.68 → 49.75 MB** requested, its EE time 17.9 → 13.0 s; 60 frames load 55
      animations (0.95 MB), no unload. `ps2_mapspawn ... verifyanims` holds all 414 to id's whole
      read: no value differs, with a 256 KB cache that unloaded 689 times. Still open: the reads
      are synchronous (the background loader could take a hitch's read), and 16-bit frames.
- [x] 2. md5 meshes without shadow data (2026-11-29): the binary model loaders (`.bmd5mesh` and
      the static `.bmodel`s) skip the silhouette indexes, duplicate vertices and silhouette edges,
      which only stencil shadows read, and md5 meshes no longer build their shadow vertices to hand
      the static cache (it stores nothing). The spawn **49.75 → 48.18 MB** requested (−1,575,946,
      exactly those three tags' share of the binaries). The 425 surfaces that still carry them are
      default boxes: the inline brush models the D3WD does not register yet (M3.2's open item).
- [x] 3. Container tables in a string block (2026-11-29): a table entry is a name pointer, offset
      and length (12 bytes against 300), the names in one block per container. `TAG_RESOURCE` after
      the spawn **1,895,700 → 389,320**; the spawn **48.18 → 46.67 MB** requested, NOMAP 5.84 →
      4.94 MB (−0.90 MB at every boot).
- [x] 4. Window GUIs loaded when their area is near (2026-11-29): a GUI held by an entity more than
      three portal hops from the player frees its windows (`idUserInterfaceLocal::PageOut`) and keeps
      its state dict, and the windows' saved state if a window script ran; within two it is built
      again from the `.bgui`, one a frame, and any call that needs the windows builds them at once
      (`ps2/game/gui_residency.cpp`, `ps2_guiPaging`). GUIs far from the player start page out as
      their entities spawn. `TAG_OLD_UI` after the spawn **4.47 → 0.83 MB** (24 of 96 GUIs loaded);
      the spawn **46.67 → 42.79 MB** requested (−3.88 MB). Every GUI saves the same image after a round trip
      either way (`ps2_mapspawn ... guis`). A GUI's windows took 30 to 100 ms to build in PCSX2; each
      child window copied all 4,096 expression register flags around its parse, and copying only its
      parent's registers' cut the 69 sources from 1.89 to 1.35 s.
- [ ] A GUI still takes 20 ms of EE on average to build (`ParseRegEntry` and its expressions most of
      it): cooked windows (a binary image of the parsed tree, as the script program is) would make a
      page-in a read, and could replace the `.bgui` tokens (431 KB) id keeps for the whole map.
- [x] 5. Hash, list and pool sizing (2026-11-29): the owners after the spawn were dicts, 4,376 of
      them (2,111 entities' spawn args, 34 pairs on average; 2,026 map entities, most with 16 or fewer;
      239 entity definitions), each with id's 128-head hash (512 bytes; the map's entities asked for
      64). A dict's hash now grows with its pairs, 8 heads to 128 at two pairs a head, and the map's
      entities, the spawn args and the definitions are condensed when they are done (`idDict::Condense`:
      the pair list and the hash's index to the pairs, where both grew 16 at a time). The smoke pool
      holds 2,048 smokes (139 KB) instead of 10,000 (680 KB). After the spawn `TAG_IDLIB_HASH`
      **2,241,760 → 1,158,852**, `TAG_IDLIB_LIST` **1,813,534 → 1,649,542**; the spawn **42.79 →
      41.00 MB** requested (−1.79 MB) and NOMAP 4.94 → 4.40 MB (−0.54 MB at every boot). What is left
      of the lists is the dicts' exact pairs (0.84 MB) and the `.bgui` tokens (0.40 MB).
- [ ] 6. Cooked compact collision, entity models with their entities (−4.9 MB).
      Survey (2026-11-29, `run_mapspawn.py --collision`; memory-budget reference "The collision
      survey"): 9.43 MB in 608 models, the world 5.20 MB, 424 inline models 0.50, 183 model files
      3.59 (66 of them used by no spawned entity, three with over-split node trees taking 1.3 MB).
      A compact layout estimates 6.16 MB; with the trees rebuilt and model files loaded with their
      entities, about 5.5.
  - [x] Over-split trees collapsed (2026-11-29): a model file's subtrees of at most 32 polygons and
        brushes become leaves as it loads; `TAG_COLLISION` after the spawn **9.43 → 8.29 MB**, the spawn
        **41.00 → 39.87 MB**. The world keeps id's tree (0.24 MB for traces half again as slow). Checked
        against id's trees with `ps2_mapspawn ... verifycollision` (memory-budget and engine references,
        "Collision trees collapsed").
  - [x] Model files with their entities: measured and dropped (2026-11-29). Without the preload
        manifest 8 models (53 KB) wait for first use, and `CacheDictionaryMedia` loads 58 more (182 KB,
        dropped items and shrapnel); either would read a file mid-fight for 0.24 MB. Taken on
        2026-12-03 for M3.4's memory (M3.3, "Weapon view models and collision models on first use").
  - [x] Vertices and edges without their per-trace state (2026-11-29): `checkcount`, `side` and
        `sideSet` in the manager's arrays (sized by the world: 0.92 MB), edges with 16-bit vertex
        indexes; read straight from id's files, no cooked format needed. `TAG_COLLISION` **8.29 →
        7.40 MB**, the spawn **39.87 → 38.97 MB**; every model's answers to 370,200 tests hash the same.
  - [ ] Still possible, all exact: the per-trace arrays as a per-trace table (about −0.85 MB, a lookup
        on every access); polygons' contents and material as a 16-bit index and a 16-bit edge count
        (about −0.29 MB); node references as arrays (about −0.27 MB).
- [x] 7. Unscripted merged `func_static`s folded into the world (2026-11-30): the world cook marks
      the whole merges that no other entity's value and no string in the map's script names, and whose
      keys only place and draw their model (D3WD v6, `assets::MarkFoldedEntities`: 328 of mars_city1's
      330); `SpawnMapEntities` leaves those unspawned and links each one's clip model, placed as
      `idStaticEntity` would, to the world entity (`ps2/game/folded_statics.cpp`, `ps2_foldStatics`).
      The spawn **38.97 → 37.74 MB** requested (−1.24 MB; −1.41 after 60 frames): 1,698 entities spawn
      instead of 2,026, and the 73 mesh models only they used never load (`TAG_TRI_VERTS` −0.53 MB,
      `TAG_IDCLASS` −0.37). `ps2_mapspawn ... cliphash` hashes the clip world the same with and without
      folding, after the spawn and after the frames (31,488 tests). Not covered: the player, whose
      slide treats a world blocker differently (engine reference, "Static models folded into the
      world").
  - [x] The map file freed after the spawn and after a save load (2026-11-30): nothing reads
        `gameLocal.mapFile` during play, and `LoadMap` and `GetLevelMap` parse the `.d3me` again
        (168 ms). The spawn **37.74 → 37.28 MB** requested (−0.46 MB), and 0.70 MB less between
        `MapShutdown` and the next map's load (memory-budget reference, "The map file freed after the
        spawn").
- [x] 8. Render world packets streamed by area (2026-11-30). The D3WD (v7) puts the packets last, each
      area's together with its FNV in the area record and each batch's area in its record; a map's
      world reads everything before them (`world::Open`, 2.00 MB of mars_city1's 5.78) and the packets
      an area at a time on the background loader, validated as they land (`world_packets.cpp`). A
      pass waits for the areas it draws, then reads ahead the areas nearest them, up to three portals
      further, under a 1.5 MiB budget; a copy wanted in the last 60 passes is taken only by an area a
      pass draws, and none leaves while a chain REFs it. The spawn **37.28 → 33.50 MB** requested
      (−3.78 MB: a headless spawn draws nothing), `TAG_RENDER` after the world 2.52 MB, its load
      777 → 549 ms. A drawn view holds up to 1.57 MB of copies (whole-tour peak in PCSX2; 1.42 MB on
      average), so in game the world takes 2.2 MB less. The tour (7,244 frames) read 91 areas (6.0 MB),
      84 of them ahead of the pass that drew them, and waited in two passes, 33 ms in all (memory-budget
      reference, "World packets streamed by area").
- [ ] 9. Re-measure, then choose: paging by area, or sections.
  - [x] Re-measured (2026-11-30, `run_mapspawn.py --heap 128 --collision`, debug): mid-map, after the
        60 frames, the game holds **35.35 MB** requested (NOMAP 4.40; the spawn 33.50). By owner (MB):

        | Owner | After the frames | Pages by area? |
        | --- | --- | --- |
        | Collision (`TAG_COLLISION`) | 7.40: the world 4.08, 424 inline brush models 0.37, 183 model files 1.88, the per-trace arrays 0.92 | the model files and inline models, with their entities (2.25) |
        | Entity objects (`IDCLASS`, 2,006) | 4.26 | no: the game runs every entity |
        | Render models (`TRI_*`, `SRFTRIS`, the map's `MODEL`, `RENDER_STATIC`, `JOINTMAT`) | 3.87 | yes, with their entities |
        | Render world (`RENDER`) | 2.52 (the CPU mirror 1.25 of it) | the mirror (1.25) |
        | md5 animations and their tables (`MD5_ANIM`, `ANIM`) | 1.91 + 0.97 | already (LRU) |
        | Declarations, script program, strings (`DECL`, `SCRIPT`, `STRING`, `IDLIB_STRING`) | 1.70 + 1.64 + 0.82 + 0.30 | no (the script program is the game's) |
        | AAS | 1.47 | no |
        | Lists and hashes (`IDLIB_LIST`, `IDLIB_HASH`) | 1.47 + 0.98 | no (spawn args, mostly) |
        | Articulated figures (`PHYSICS_AF`, `PHYSICS_CLIP_AF`, `AF`) | 1.00 | yes, with their entities |
        | Window GUIs (`OLD_UI`) | 0.92 | already |
        | Render entities and lights | 0.67 | yes |
        | Clip models, math, container tables, materials, images, the rest | 3.44 | no |

        A drawn game adds the streamed copies (the whole tour's peaks: textures 3.39 MB, packets 1.57),
        the HUD and PDA movies (not measured yet) and the frame arena: about **40.5 MB against the 27.2 MB
        heap**, 13 MB over (release builds have about 0.7 MB more heap and no debug-only allocations).
  - **Paging by area cannot close it alone.** Everything above that could page totals about 9 MB
        (render models, entity collision, the mirror, articulated figures, render entities and lights);
        the areas near a worst-case view (three portals hold 37 % of the entities) keep about a third,
        so paging saves about **5.7 MB** at best, for the most engine work: every one of those kinds
        needs a handle id's code can find empty, and the background loader behind it.
  - **Sections can.** About 30 MB of the mid-map figure grows with the map's content. mars_city1's 56
        areas and 55 portals are nearly a tree (four loops, four isolated areas), and three portals
        split it almost evenly by entities and packets: portal 17 (areas 26 and 21: 35 areas, 791
        entities, 1.92 MB of packets against 21 areas, 814 and 1.86 MB), portal 23 (28 and 29, a door 147 units away) and portal 21 (28 and 27,
        a door 113 units away); 420 entities, brush models whose origin is the world's, are placed by
        their bounds, not their origin. Split in two, a section would need about **25.5 MB** in a drawn
        game (estimated in proportion; the whole world collision and AAS kept in each, 29 MB: they must
        be split too); in three, about 20.5 MB. Sections need the map change in production (M3.3) with
        id's purge between maps, the transitions that carry the player's state (M3.7), and a host cook
        that splits a map's D3WD and D3TX, entities, collision and AAS by a set of areas, its script
        refusing to name an entity of another section.
  - **Sections bounded by doors, loaded behind the door** (the user's idea, surveyed 2026-11-30 from the
        cooked D3WD and D3ME, a `func_door` placed in the portal whose bounds hold its origin): when the
        player opens a door into a section not yet resident, the game requests it, holds the door shut
        until it lands, then opens it. Doors already gate what the renderer sees, so the transition can
        be seamless.
    - **The doors.** mars_city1 has 42 `func_door` entities in 14 of its 55 portals; none of the
          balanced cuts above (17, 21, 23) has one. Two doors cut it in three: portal 6 (`recp_door1`)
          and portal 26 (`kitchen_door1`), 37/33/28 % of its content (by entities and packets, half each).
          alphalabs1 (a combat map: 73 areas, 83 portals, 12 loops, 2,179 entities, 75 monsters) has 71
          doors in 30 portals, and its loops defeat a few cuts: the best cut of two or three doors leaves
          81 % on one side.
    - **Memory needs door cells, not thirds.** Both sides must be resident from the hold until the
          door shuts behind the player. Two adjacent thirds of mars_city1 hold about 74 % of the content,
          about 32.7 MB. Every door as a boundary gives door cells: mars_city1's 17 (12 not empty, the
          largest 29 %, the largest adjacent pair 37 %, about 21.6 MB), alphalabs1's 22 (the largest
          14 %, the largest pair 19 %). Resident: the player's cell and the cell being entered.
    - **Time needs prefetch.** The whole spawn took 12.5 s (PCSX2 debug, host reads), so a 30 % cell
          is 3 to 4 s of EE before a console drive's reads: loading only when the door is touched holds
          the player for seconds. A cell must start loading as the player nears its door, its spawn
          spread over frames, and the reads inside id's spawns (models, animations, collision) moved to
          the background loader or their hitches hidden by the hold.
    - **The door is the easy part.** The player's touch reaches `idDoor::Event_Touch` → `Use`
          (`Mover.cpp`), and triggers and scripts open doors through `Use`, `Event_Activate` and `Open`:
          one tagged check can request the far cell and defer the `Use` until it lands.
    - **The hard parts** (most of them sections with load screens share, wherever the player can walk
          back):
      - An entity unloaded and spawned again keeps its state. id has no seam for it; every class's
            `Save`/`Restore` could serialize one cell, with references into other cells resolved by
            name, and `SpawnEntityDef`'s `spawn_entnum` keeps an entity's number.
      - Links across doors: 101 of mars_city1's 593 target and bind links cross a door (74 to a
            heavy entity, such as the relay that opens the basement doors and starts the Sarge
            cinematic), 72 of alphalabs1's 651 (28 heavy). Logic entities (triggers, relays, speakers,
            targets, paths) are small and can stay resident; the map scripts name 43 and 68 entities
            in 8 and 9 cells, 20 and 23 of them heavy (movers, emitters, doors), which a cook check
            would keep resident or refuse.
      - World collision per cell: the folded statics' seam already links clip models to the world
            entity, so a cell's world collision could be cooked as clip models linked in and out.
      - **Monsters.** alphalabs1 places 62 of its 75 monsters within 512 units of a door, and 22 are
            hidden until a trigger teleports them in. id's doors open for monsters (`AllowPlayerOnly`),
            which chase the player through them: a monster crossing a door must move to the other cell
            (keeping both resident while it is awake) or be stopped at the door, which changes combat.
  - [x] **A third measured** (2026-12-01, `run_mapspawn.py --heap 128 --collision`, debug, 60 frames): a
        D3ME of each door third (portals 6 and 26) keeping the section's entities, plus every entity
        with no area (74), the ones the map script names (26 to 30), the player start and bind
        masters, spawned against the whole map's collision, AAS and D3WD. After the frames (MB):

        | | Whole | 37 % third | 33 % | 28 % |
        | --- | --- | --- | --- | --- |
        | Requested | 35.35 | 27.65 | 25.14 | 23.75 |
        | Entity objects (`IDCLASS`) | 4.26 | 1.89 | 1.62 | 1.02 |
        | Collision, render world, AAS (whole in each) | 11.39 | 11.39 | 11.37 | 11.37 |

        About **20.6 MB is common to all three** (each tag's sum less the whole, halved): the whole
        map's collision 7.40 (the 183 model files the map's preload list names load whatever the
        entities), render world 2.52 and AAS 1.45, then declarations, the script program, strings,
        the container tables and the player's models and animations (about 9.2). A section's own
        entities add only 7.0, 4.5 and 3.1 MB. Kept whole, the largest third needs about **32.8 MB**
        in a drawn game (the copies +5.1): it does not fit. Split with the section (its share of the
        world collision, model files, AAS and D3WD tables, in proportion), the thirds would hold about
        20.5, 17.5 and 15.6 MB, **25.6, 22.6 and 20.7 MB drawn**, before the HUD and PDA: the largest
        with about 1.6 MB to spare (release has 0.7 MB more heap). Two halves would not fit (about 27
        MB drawn). The two runs without the player's area left out its window GUIs (0.9 MB), which
        the GUI residency pages by distance.
  - [x] Choose (2026-12-01, the user's call): **three sections at doors**, with a load at the door;
        planned in "Sections at doors" below. The recommendation it took: sections at doors, built
        in two steps: door boundaries with a short load at the door first (mars_city1's thirds at
        portals 6 and 26; the cook, the entity state and the links are the same work either way),
        then door cells loaded seamlessly (prefetch, spawns spread over frames, the cell budget,
        monsters crossing). A map whose loops defeat a few door cuts (alphalabs1) needs the door
        cells, or open portals as section boundaries. A section cook must split the world collision,
        the model preload list, the AAS and the D3WD with the entities, or a third does not fit.
        Paging only if a section still does not fit.

## Sections at doors (2026-12-01)

The user's choice after step 9: a map too large for the heap is cooked into sections that meet at
doors, and the game loads one section at a time, behind a loading screen when the player uses a door
into the next one. mars_city1 plays forward through three: it starts in the 37 % third (the player
start in area 2), `kitchen_door1` (portal 26) leads into the 33 % third, and `recp_door1` (portal 6)
into the 28 % one, which holds the exit to `game/mc_underground` (`tim_target_endlevel_1`). Door cells
loaded without a screen (step 9's survey) can follow once this works.

**What a section is.** The areas between its cut doors, every entity placed in them, and a
**fringe**: the areas just past each cut door, with their world collision but none of their
entities, so the player can stand at the door during the load and walk through once it opens. The
render geometry stays the whole map's: the packets stream by area and the textures by use, so the
far side of an open door draws as level geometry, merged statics included; only its entities are
missing. The map keeps its name (its script namespace, container, AAS and GUI files derive from it);
a PS2 section index picks the section's files.

**The transition.** The player uses a cut door into a section not loaded: the door stays shut, the
loading screen shows, the game unloads the section and loads the next through Common's map change,
carrying the player's persistent info (health, armour, weapons, ammo, inventory, objectives, the
PDA), pose, view angles and velocity in place of `info_player_start`; then the door opens. Both
sections share the map's coordinates, so the pose carries as it is.

**What id's map change does that a section change must not:** `InitFromNewMap` restarts the script
program (`program.Restart`, its globals and threads) and spawns the player at `info_player_start`. A
script event on an entity that did not spawn ends its thread with a warning ("Entity not found for
event"), and a target or bind master that did not spawn is dropped at the spawn (a warning for the
bind).

**Decisions** (2026-12-01, the user's calls):
- [x] Going back: **one-way** first. A cut door locks behind the player; mars_city1 plays forward,
      and a left section's items are lost. Revisit if another map's progress needs a way back
      (then S9: the state of every left section kept).
- [x] Links across a cut: **queued activations.** A target in a section not loaded is queued and
      activated when that section loads.
- [x] Script names of entities in another section: **the interpreter skips the call and warns**
      (a tagged change), instead of ending the thread.

**Steps** (each measured with `ps2_mapspawn` on the 128 MB build until a section fits):
- [x] S1. The section planner (2026-12-01, `assets/sections.cpp`, `make sections-retail`): the world
      job names its cut doors (`"sections": ["kitchen_door1", "recp_door1"]`); each door's model
      bounds find its portal as `idRenderWorld::FindPortal` does, the cuts must split the area graph,
      and the section holding the player start comes first. Every entity is placed by its model's
      bounds (738 in mars_city1), its origin's area (1,119), a box around its origin (109), or the
      sections of the entities it names and that name it (56: relays, conversation paths, the
      entities in detached areas); 3 lights in solid are placed by nothing. Report
      (`build/map/mars_city1.sections.json`):

      | Section | Areas | Fringe | Entities (shared) | Packets | |
      | --- | --- | --- | --- | --- | --- |
      | 0 | 25 | 31 | 790 (27) | 1.34 MB | the player start |
      | 1 | 19 | 10, 33 | 658 (31) | 1.25 MB | |
      | 2 | 8 | 7 | 540 (11) | 1.18 MB | the exit (`tim_target_endlevel_1`) |

      - The detached areas are closed boxes: 0, 3 and 4 hold the shuttles flying past outside (bound
        to movers of sections 2, 2 and 0), 6 the speakers and relays all three sections use.
      - **56 references cross a cut**: 39 targets, which the game queues (`trigger_relay_38` unlocks
        the basement doors of section 2 and starts the Sarge cinematic from section 0;
        `func_remove_9` removes props of sections 1 and 2), and 17 others: conversation paths whose
        `focus` is an NPC of another section, and two objectives whose `camshot` camera stands in
        another section. S2's rules removed the others (below).
      - **No script function names entities of more than one section** (15 name entities), so the
        interpreter's skip should seldom fire in mars_city1.
      - `build/tests/map_tests` plans a row of synthetic areas: each placement rule, the order, the
        fringes, the crossings, the script's names and callers, and each refusal (a missing,
        unbounded or repeated door, two doors at one portal, a loop of portals around a door).
- [x] S2. Section entities (2026-12-01): `make sections-retail` also cooks each section's entities
      into `mars_city1.sectionN.d3me` (worldspawn and the section's entities in map order, the whole
      map's geometry CRC), which staging copies beside the map's D3ME; `ps2_mapspawn MAP FRAMES
      section N` (`run_mapspawn.py --section N`) spawns one through `ps2::game::map::SelectSection`
      and a tagged `idMapFile::ParseCooked`. A later section drops the map's player start and gets
      `ps2_section_start`, past its entry door in the fringe area the player comes from, facing the
      door: section 1 at (-2560 -1744 145) facing 90 at `kitchen_door1`, section 2 at (-640 -1344
      129) facing 0 at `recp_door1` (host renders from them show the door ahead, on the corridor
      floor). Spawned on the 128 MB build with the whole map's collision, AAS and render world:

      | Section | D3ME entities | Bytes | Spawned | After the spawn | After 60 frames |
      | --- | --- | --- | --- | --- | --- |
      | 0 | 824 | 103,492 | 741 | 25.51 MB | 27.35 MB |
      | 1 | 674 | 88,244 | 570 | 24.76 MB | 25.23 MB |
      | 2 | 558 | 75,824 | 502 | 24.06 MB | 25.51 MB |

      - The planner's rules changed with what the data showed. The 48-unit box comes after links: it
        had put a conversation path chain stored in solid into section 1 through the floor, which
        made 15 of the 17 other crossings. A light in solid takes the areas its volume reaches (the
        3 lights placed by nothing). GUI parms name nothing (a door's `gui_parm1` spelt an
        `info_location`'s name). And the user's rule for the rest: an entity without a model that
        another names in a value other than a target or a bind is carried into the naming entity's
        sections, with what it names in turn: the two objectives' `camshot` cameras and their aim
        points. Which classes have a model comes from the containers' entityDefs
        (`assets/entity_defs.cpp`, which follows `idDeclFile::LoadAndParse`: the retail
        `ss_sawyer.def` leaves an export block open that swallows the rest of its file). **47
        references now cross a cut, all targets** (the queue's).
      - `ps2_mapspawn` spawns no player (no map change yet), so the start entity is first used by
        S7. The window GUI paging already reads it (without a player it measures from the map's
        `info_player_start`): section 2 keeps 1.8 MB more GUIs loaded than step 9's third did, whose
        start stood in section 0. That is the cost of a player entering at `recp_door1`.
      - A section spawned on its own runs the map's `main`, whose `cache_sounds` triggers
        `$speaker_mouse` (section 0): "Entity not found for event 'trigger'. Terminating thread." in
        sections 1 and 2. A transition keeps the script program and runs no `main` (S8), and the
        interpreter's skip covers the call.
- [x] S3. Section render world (2026-12-01): `make sections-retail` (now after `world-cook-retail`)
      also cuts each section's `mars_city1.sectionN.d3wd` from the map's D3WD (`SectionWorld` in
      `assets/sections.cpp`): every area, portal, node, batch and packet stays (byte-identical, so
      the far side of an open door draws as before), but only the areas the section plays in keep
      their surfaces and CPU mirror (its own, its detached areas, its fringe and its drawn entities'
      areas), and the entity records are its entities'. The D3WD rule became per area: an area's
      surfaces cover its batches, or it keeps none (both readers; no version change, whole-map files
      are unchanged). The section selection moved to `ps2/map_section.h` (`ps2::SelectMapSection`),
      since the renderer reads it too; `InitFromCookedMap` opens the section's D3WD with the map's
      D3TX and refuses, rather than falling back to the `.bproc`, when a section's world is missing.

      | Section | Surfaces | Mirror vertices | Entity records | Resident | After 60 frames | Saved |
      | --- | --- | --- | --- | --- | --- | --- |
      | 0 | 1,100 of 2,413 | 34,357 of 90,417 | 183 of 515 | 1,071,744 | 26.16 MB | 1.19 MB |
      | 1 | 1,046 | 34,492 | 219 | 1,099,776 | 24.06 MB | 1.17 MB |
      | 2 | 690 | 33,365 | 119 | 1,058,176 | 24.23 MB | 1.28 MB |

      The whole map's D3WD keeps 1,997,824 bytes resident. The saving is `RENDER` (0.90 to 0.94 MB)
      and `SRFTRIS` (0.21 to 0.28 MB: no `_areaN` surfaces for the other areas). `world_tests` cuts
      the graybox's world into sections and has both readers take them.
- [ ] S4. Section collision, in two parts.
  - [x] The collision preload (2026-12-02): `make sections-retail` writes
        `mars_city1.sectionN.preload` (id's manifest format, staged to `base/maps/`; a tagged
        `idCollisionModelManagerLocal::Preload` reads it for the selected section): the collision
        models of the map's recorded manifest that the section may load, through the model files its
        entities, worldspawn, the player's class and the map script's spawns name, following every
        entityDef their values name (`SectionModelFiles`). Of the manifest's 183 (3.03 MB of
        `.bcmodel` files) the sections keep 103, 110 and 93 (1.37, 0.97 and 1.20 MB);
        `powercell1_lo.lwo`, which nothing reaches, stays in all three. No section's spawn loads a
        model file its manifest leaves out; 81, 88 and 70 of those it preloads have no user after 60
        frames (the player's weapons and projectiles, gibs, debris: what play loads later), 0.25 to
        0.57 MB. Removed on 2026-12-03: nothing preloads collision now, each model loading with its
        first user (M3.3, "Weapon view models and collision models on first use").

        | Section | After 60 frames | Saved | Collision left: world, inline, files |
        | --- | --- | --- | --- |
        | 0 | 24.90 MB | 1.26 MB | 4.08, 0.37, 0.73 MB |
        | 1 | 22.78 MB | 1.28 MB | 4.08, 0.37, 0.70 MB |
        | 2 | 23.07 MB | 1.16 MB | 4.08, 0.37, 0.84 MB |

  - [x] The world collision (2026-12-02): `make sections-retail` cuts `mars_city1.sectionN.bcm`
        from the map's `generated/maps/game/mars_city1.bcm` in id's binary format
        (`assets/collision_file.cpp`, which writes the retail file back byte for byte; staged beside
        the section's D3ME, read by a tagged `LoadCollisionModelFile`, fatal when missing or refused):
        the world model's polygons and brushes whose bounds, grown by the largest box that moves
        through the section (aas48's 48 x 48 x 82 plus a unit), reach an area it plays in, and the
        few that reach no area at all; edges and vertices renumbered with their flags as written,
        subtrees left empty made leaves, unused materials dropped, the bounds and geometry CRC kept;
        and the inline brush models its entities name. The slack is needed: dmap fills some space the
        collision leaves open (clip brushes reach into it), and a box standing in an area reaches
        faces in it whose bounds touch only other areas. A map with larger monsters needs more.
        `ps2_mapspawn ... section N sectionhash` hashes the world model's answers to random
        translations, box rotations, contents and contacts from and to points in the section's open
        areas whose bounds touch only those; with `ps2_sectionCollision 0` (debug) the section loads
        the whole map's `.bcm` for the same tests. All three sections answer as the whole map
        (12,911 to 19,195 translations, 3,453 to 4,131 rotations, 7,038 to 8,211 contents, 3,465 to
        4,061 contact queries each).

        | Section | World polygons | Brushes | Nodes | Inline models | File | After 60 frames | Saved |
        | --- | --- | --- | --- | --- | --- | --- | --- |
        | 0 | 6,579 of 19,886 | 1,682 of 3,966 | 5,839 of 12,149 | 168 of 424 | 1.95 MB | 21.31 MB | 3.59 MB |
        | 1 | 8,860 | 1,824 | 6,429 | 142 | 2.33 MB | 19.62 MB | 3.16 MB |
        | 2 | 8,360 | 1,384 | 4,715 | 120 | 2.12 MB | 19.64 MB | 3.43 MB |

        The collision tag holds 2.77, 3.13 and 3.02 MB (6.2 MB with the whole map's). Section 0 is
        0.8 MB above S6's 20.5 MB; S5's AAS should take it under.
- [x] S5. Section AAS (2026-12-02): `make sections-retail` writes `mars_city1.sectionN.aas48.d3as`
      from the map's cooked AAS (`assets::ReadD3as` reads a D3AS back, and it must write again byte
      for byte; staged beside the map's, read by a tagged `idAASFileLocal::LoadCooked`, fatal where
      the map has the type and the section has none). Every area keeps its index, cluster and
      cluster number, and the planes, nodes, portals and clusters stay, so the routing keeps its
      structure. An area whose box, grown by the AAS box (48 x 48 x 82) and a unit, reaches no area
      the section plays in keeps no faces and no reachabilities and loses its reachable flags; a
      kept area loses its reachabilities into those. The faces, edges and vertices only dropped
      areas used go. An area's box comes from the AAS tree, not its faces: an AAS file keeps edges
      for its floor faces only (9,878 of mars_city1's 11,057 faces have none), so 686 of its areas
      have no face bounds.

      | Section | Areas kept | Reachabilities | Faces | File | AAS tag | After 60 frames |
      | --- | --- | --- | --- | --- | --- | --- |
      | 0 | 592 of 1,833 | 2,847 of 11,039 | 3,505 of 11,058 | 397 KB | 0.61 MB (1.47) | 20.45 MB |
      | 1 | 554 | 2,850 | 3,344 | 398 KB | 0.61 MB (1.45) | 18.77 MB |
      | 2 | 973 | 6,829 | 5,953 | 632 KB | 1.01 MB (1.45) | 19.20 MB |

      `ps2_mapspawn ... aashash` drops random points of the section's open areas to the floor with
      the AAS box and routes between them (the AI's travel flags, and more): whether each route and
      walk path exists, and their costs. With `ps2_sectionAAS 0` (debug) the section loads the whole
      map's AAS for the same tests. Every section finds the same routes (1,085, 1,226 and 847 pairs;
      1,926, 2,162 and 660 routes). Sections 1 and 2 also give the same costs; section 0 differs in
      9 of 2,170 results, all through area 1163, the cluster portal at `kitchen_door1`: its crossing
      time comes from the reachabilities it keeps, and the two into section 1 are gone (the whole
      map's route from it to area 1291 even went through area 1160, past the door).
- [x] S6. Measured (2026-12-02): each section after the spawn and 60 frames, the largest at most
      about 20.5 MB requested (about 25.6 drawn). With S2 to S5 and the lights left out the sections
      hold 19.97, 18.33 and 18.90 MB requested (20.13, 18.46 and 19.04 backing), the whole map's
      collision, AAS and render world no longer in any of them. The drawn figure comes with S7's
      visible run.
  - [x] More headroom for section 0 (2026-12-02): the map cook and the section cook leave out the
        lights the PS2 never spawns (`UnspawnedLights`: no model, no sound key, named by no other
        entity's value and no string or `$name` of the map script; their light is baked and the PS2
        draws no dynamic light): 432 of mars_city1's 486, 170 of section 0's 184. After 60 frames the
        sections hold 19.97, 18.33 and 18.90 MB (0.49, 0.44 and 0.30 MB less; `IDCLASS` 0.25 MB,
        `RENDER_LIGHT` 0.09 MB and the lights' dicts in section 0). Looked at and left: the window
        GUIs' paging distance (the 24 GUIs section 0 keeps all lie within a hop of its start), the
        render models of entities merged whole but named (two in section 0, 115 KB), and the CPU
        mirror (world decals need it). The rest cost a load hitch or a larger change: the view
        weapons' meshes cached for the weapon items lying in a section (0.25 MB in section 0, read
        at the pickup instead), the preloaded collision models play loads later (0.25 MB), and a
        script program cut to what a map uses. The first two were taken on 2026-12-03 with the
        player spawned, who caches every weapon: 1.33 MB (M3.3).
- [ ] S7. M3.3 to M3.5 run on a section (`map game/mars_city1` loads the first).
  - [x] Headless (2026-12-02): `map game/mars_city1` loads section 0 through Common with the player
        (587 entities, 580 spawned) in 8.2 s of debug EE time. After the spawn and 120 game frames
        it holds 22.85 MB requested (debug; 23.08 MB in the retail gate, whose `ps2_mapdata` steps
        warm a few caches first), against S6's 19.97 MB without a player: the player brings 1.50 MB
        of md5 animation (its anims and the frames its idle plays), 0.64 MB of mesh and about 0.7 MB
        of the rest. Leaving it keeps 1.84 MB of warm caches above the boot ledger (empty decl,
        model and image shells of the names the map used, lists that keep their capacity), the
        same on every later cycle. The arena peaked at 24.19 MB committed.
- [ ] S8. Transitions at doors (after M3.5): a tagged check in `idDoor::Use` starts the change for a
      cut door into another section (the render world and the collision must load again:
      `InitFromMap` and the collision manager's `LoadMap` keep a loaded map of the same name); the
      change keeps the script program (no `program.Restart`, no second `main`), places the player
      from the carried state and locks the door behind; the loading screen of M3.3. An activation of
      an entity of a section not loaded (the plan's crossing targets) is queued and replayed after
      the section spawns, and a script event on an entity of another section is skipped with a
      warning (a tagged interpreter change).
- [ ] The opening's hangar cinematic lies in section 2 (found 2026-12-06): `marscity_cinematic_cam_2`
      (the window camera, section 0) targets `fredrelay1`, and the hangar's cameras (`cam_1`, `cam_4` to
      `cam_15`, `cam_5` last) all stand in area 1, the hangar, which the plan puts in section 2. So the
      first section never plays the hangar cinematic, nor what its last camera fires:
      `trigger_remove_light` (the intro's fill lights off, `trigger_relay_41`'s start-room lights on,
      `light_5644` off), `info_player_teleport_1` and the hangar statics. The relays are carried into
      section 0, their trigger is not. Decide: carry the opening's camera chain (model-less, drawn from
      section 0's world, which keeps every area's batches) into section 0, move the cut, or queue it
      to S8. Until then `test-map-retail` fires `trigger_relay_41` itself.
- [ ] S9. Two-way, if one-way blocks another map: each left section's state kept (in memory or the
      package folder) and applied when it loads again.
- [ ] S10. Saves (M3.6) record the section, and the left sections' state when two-way.
- [ ] Gate: from the menu's New Game, the player walks from the start through `kitchen_door1` and
      `recp_door1` to the exit; every section's ledger holds, and each transition returns the heap
      to the same checkpoint.

## M3.3: Common's map change in production

The same load through Common, from the console and from the menu's New Game.

- [x] `FrameProduction` runs the session's map change (2026-12-02): it pumps the session as id's
      frame does, a `LOADING` session reaches `ExecuteMapChange` and a session that left the game
      while a map plays reaches `LeaveGame`; otherwise one game frame runs with the usercmd
      generator's command, and `ProcessGameReturn` handles the game's `sessionCommand`s (the
      `died` branch only prints until M3.7's death menu). `disconnect` ships in release. A map
      cooked into sections loads its first (`maps/<map>.section0.d3me` present); `UnloadMap` frees
      the render world's map and clears the selection, and a quit while a map plays stops it first.
- [x] The logical renderer's level-load calls do what the PS2 needs (headless 2026-12-02, visible
      2026-12-03): `BeginLevelLoad` and `EndLevelLoad` run the model manager's purge without its
      static buffers (the PS2's static cache keeps no bytes; each surface's shadow vertexes, built
      for them, took 0.5 MB), `Preload`'s manifest is skipped (models, animations, particles and
      samples load as the spawn names them; only the window GUIs' tokens load first), and
      `StartWipe` captures and draws nothing. A visible load releases the front end first
      (`ui::UnloadScreen`): the menu, its dialog and the pages of every retail image but the
      console's charset (`ReleaseRetailImages`, 1.7 MB); leaving the map reopens the menu, signed in,
      after the reload of exactly those pages (`ReturnToFrontEnd` in `CreateMainMenu`). id's purge makes
      every file declaration a load did not name default and unparsed (`parsedOutsideLevelLoad` holds
      only for implicit ones made outside a load), the menu's included: the 2D path's
      `MaterialProfile` parses a purged material again as id's backend does (`EnsureNotPurged`).
- [x] The loading screen (2026-12-02): `make map-cook-retail` cooks the map's loading picture
      (900x480 DXT5 for mars_city1) into `<map>.loadscreen.gstx`: scaled to 640x341, two page-wide
      columns sharing one 8-bit palette, 127,760 bytes (240 KiB of VRAM), RMSE 1.30. `ExecuteMapChange`
      opens it where id loaded its loading GUI (`ui/loading_screen.h`), and the load's redraws draw it
      with a bar of `ps2/load_progress.h`'s fraction: Common marks the stages, the spawn counts its
      entities and the settling frames count themselves, each stage a share measured from mars_city1's
      first section. Inside the Common frame that loads the map, `UpdateScreen` redraws at most every
      100 ms (id's pacifier asks every 50 ms; each redraw waits for a vsync): 54 to 58 redraws, 0.57 to
      0.62 s of a 10.2 s load. The load keeps the front end's display profile until the screen
      closes, which draws the full bar once. `make test-map-retail` checks it per standard.
- [x] `usercmdGen` gives empty commands until M3.4 (2026-12-02): `Init`, `InitForNewMap`,
      `InhibitUsercmd`, `BuildCurrentUsercmd` and `GetCurrentUsercmd` work; no button, key or mouse
      state is ever down.
- [x] The autosave is off until M3.6 (2026-12-02): `ExecuteMapChange`'s `SaveGame( "autosave" )`
      is tagged out in every build. So are checkpoints (2026-12-08): `g_checkpoints` defaults to 0 on
      the PS2, since a `target_checkpoint`'s `savegame autosave` opened the save indicator's dialog,
      which the game's package does not load, a fatal error (the gate's walk past the screens met one
      in section 0). M3.6 turns it back on.
- [x] The `ps2_world` viewer and Common share Common's render world (2026-12-03): the viewer refuses
      `load` and `unload` while the game holds a map (it still views and queries the game's world), a
      map load takes the world from it (its view, path and flight end), and `Present` takes the
      game's state for `InGame`.
- [x] Gate: `make test-headless-retail` grows a map step (2026-12-02, docs/testing/production.md):
      `map game/mars_city1`, 20 game frames, `ps2_memory`, `disconnect`, three cycles, the warm two
      exact. `make test-map-retail` (2026-12-02/03) loads the section visibly from a console command
      and, in a second session per standard, from the menu's New Game: sign in, Campaign, New Game,
      Doom 3, Marine; each loads under the loading screen, captured mid-load against the cooked
      picture, and leaves the map, after which the menu is back on its root, signed in.

The menu's New Game (2026-12-03):

- **The menu on the game's data.** With the retail containers mounted, names the cooked UI catalog
  draws are also file declarations (retail `guis.mtr`'s `guiSolid` is `colored`, more than the 2D
  path's one constant stage): `idMaterial::Parse` takes the catalog's text for them (a tag, as
  `SetDefaultText` already did for implicit ones). Staging takes `retail_data` and maps for a menu
  package (`stage_retail_ui.stage_retail`).
- **New Game and Difficulty** are bound (`MenuScreen_Shell_NewGame.cpp`, `_Difficulty.cpp` moved
  from the deferred sources to the campaign's, their casts `ps2::DynCast`). The intros, a typed text
  crawl over a cinematic in their own movie, are not admitted: each `Show*Intro` starts its game at
  once (`StartGame`, the `map` command the intro's end would append). The Resurrection of Evil and
  Lost Episodes choices start maps that are not cooked yet. The shell's `map` command runs after
  every command already queued in Common's buffer, so a script must not queue more behind the
  selection.
- **Memory** (debug, NTSC; PAL within 3 KB): the menu holds 14.09 MB; releasing it for the load
  leaves 8.17 MB, then about 6.5 MB once the image pages go (estimated, not logged apart): about
  1.4 MB above a console-only package, mostly the English dictionary the menu loaded (0.93 MB,
  which the game's strings need). The map loaded from the menu holds
  24.62 MB (peak 24.87, arena 25.55 MB committed with 1.68 MB of gap); leaving it and reopening
  the menu, 15.85 MB (1.76 MB of id's purge shells above the first menu, as headless). The load
  takes 11.5 to 13.0 s, against 10.2 s from the console: 0.7 to 0.9 s releasing the front end and
  1.3 to 2.2 s more in the spawn, whose cause is not measured (the dictionary is the only
  difference in what the load does; with it the window GUIs hold their real text). Found later that
  day: the debug heap refilled every merged free block whole, and the menu's release left a large
  one beside the spawn; with poisoning limited to what each release frees, the menu's load takes
  7.6 s and its spawn the console's time.
- **The drawn figure.** With the map loaded from the menu, the viewer drawing the game's own world
  from the player start looking north (textures and lightmaps on, 192 batches, 89 textures
  resident, 0.5 MB of packet copies) takes the heap to 26.54 MB and the arena to 27.23 MB
  committed with 448 bytes of gap: the capture's 80 KB scratch no longer fit
  (`20261203T013227Z_map_menu_60b5e61b4ec5`). The player's view (M3.4) starts at the arena's edge
  in debug: walking streams more texture and packet copies (up to 2 MiB and 1.5 MiB) and the HUD
  adds its movie. M3.4 needs about 3 MB found before it draws: candidates are the copy budgets,
  the dictionary while no screen shows text, and the levers S6's headroom survey left (above, "More
  headroom for section 0"). Release has about 1 MB more (its loaded image is 0.89 MB smaller and it
  keeps no tracking shadows).
- [x] **The English dictionary on demand** (2026-12-03, 0.91 MB of the 3 MB): staging cooks
  `strings/english.lang` into `retail/english.uilg` and `idLocalization`/`idStrId` read it through
  `ps2/ui/language.h`, a 72,784-byte hash index and an 8-page cache of 8 KB (1,051,732 bytes held
  before, 138,320 now). The map loaded from the menu holds 23.70 MB (peak 23.96, arena 24.64 MB
  committed). The menu's labels stay cached (9 page reads over its screens), and mars_city1's
  load reads 60 pages (engine reference, "The English dictionary on demand"). About 2.1 MB remain
  to find for M3.4.
- [x] **Weapon view models and collision models on first use** (2026-12-03, 1.33 MB): nothing
  preloads a collision model any more (no manifest; `CacheDictionaryMedia`, `idTarget_SetModel` and
  `CacheWeapon`'s brass skip theirs): a model file's loads when a clip model first names it. A
  weapon's view and world models load when the player selects it (`GetWeaponDef`): the player
  cached all 15 weapons of `player.def`'s `def_weapon*`, each an md5 mesh and its animations'
  headers. The headless map holds 21.75 MB (23.08): meshes and animations 0.99 MB less, collision
  0.13, their materials and declarations 0.21. The reads now come in play (below, "Reads in play").
  About 0.8 MB remain to find for M3.4. Debug loads first got slower (12.1 s against 9.3), from the
  debug heap's poisoning, not the loads: limited to what each release frees, a load takes 7.05 s
  (memory-budget reference, same title).
- [x] **A smaller loaded image** (2026-12-04, 1.04 MB debug, 0.26 MB release): debug builds compile
  all of id's code at `-Os` (0.79 MB), and code no retail data reaches left both (0.26 MB: the old
  GUI's widget and arcade windows, text loaders and binary-cache writers, unused event signatures,
  editor calls, newlib's `scanf` and integer `printf`). The heap gains the same: with the menu's map
  loaded its gap is 4.91 MB (3.87), which covers the 0.8 MB M3.4 still needed in debug (memory-budget
  reference, "Executable size: code no data reaches, debug at -Os"). Debug loads take 0.8 s more in
  PCSX2. Release `-Os` waits for a console A/B (IMPLEMENTATION_PLAN.md, "Release id code at -Os").
- [ ] **Ragdolls settle by layout** (found 2026-12-04): two identical loads of section 0 can end their
  20 frames with different ragdoll contacts (`PHYSICS_AF` and `MATH` ledgers: 1 to 4 contact
  constraints) depending on the build's code layout and the cycle, though each runs the same 120 game
  frames with the fixed seed; idlib's static temp matrices are not the cause. The retail gate tolerates
  those two tags now (production.md). Find the input that varies (uninitialized stack data in the
  physics, collision or animation path is the likeliest; `-Wmaybe-uninitialized` finds nothing there)
  and restore the exact check.

What the first loads through Common found (2026-12-02), each fixed:

- **The main stack overflowed in the spawn.** `idMaterial::Parse` kept its parse state (about
  110 KB: 4,096 expression ops and registers, 256 stages) on the stack, and a material parsed under
  an entity's spawn took the stack to 264 KB of its 256 KiB. The state is the heap's for the parse
  now (tagged; parses nest, so each takes its own): the deepest stack over three map changes is
  66 KB, and `startup-decls` reaches 39 KB (121 KB before).
- **Leaving a map allocated 2.5 MB.** `idUserInterfaceManagerLocal::EndLevelLoad` walks every
  material with `DeclByIndex( DECL_MATERIAL, i, false )`, which allocates the declaration's object
  for each of the thousands never parsed. A tagged `idDeclManager::AllocatedDeclByIndex` returns the
  object only if it exists. `idDeclLocal::Purge` also skips declarations never parsed (id made each
  a default object).
- **The map's AAS and animations outlived it.** id keeps the AAS file for a later load of the same
  map (matched by name and geometry CRC, which every section of a map shares) and frees unused md5
  animations only at the next spawn: `MapShutdown` frees the AAS (a tagged `idAAS::Shutdown`) and
  production's level purge, when leaving, flushes the animations (`FlushUnusedAnimations`).
- **The player:** its view's fullscreen effects pre-captured the screen (tagged out), its HUD and
  PDA movies are not admitted (production's player has neither handler, as the fixture's, until
  M3.4), `HideRespawnHudMessage` called the missing HUD (guarded), and `CalcFov` asked the renderer
  for its size: the PS2 takes the 4:3 picture's aspect (`kDisplayAspect`). Rumble and the working
  set hint are production no-ops, and the sound hardware's `Update` passes without a device.

## Reads in play, for the background loader (2026-12-03)

Loads that M3.4's memory moved out of the map load happen when play first needs them, on the main
thread, synchronously: a hitch of one file read each (a console's 8 KB reads took 12 ms from the HDD
and 33 ms from USB, 2026-11-26). Revisit them together on `system/aio.h`'s loader, which today
streams only world textures and packets:

- [ ] **A weapon's first selection.** `idWeapon::GetWeaponDef` sets the view model, whose modelDef's
      parse reads its text, its `.bmd5mesh` and every animation's header (5 to 12 animations per
      weapon), then the world model's: 10 to 20 reads, 0.15 to 0.6 s on a console, while the
      previous weapon lowers. A weapon is given before it is selected (`idInventory::Give`, a pickup or
      a script), so the reads could start there, the raise waiting for them.
- [ ] **A collision model's first user.** `idCollisionModelManagerLocal::LoadModel` reads a model
      file's `.bcmodel` when a clip model first names it: projectiles, brass, gibs, debris and dropped
      items, the first time one launches (one read each; section 0 preloaded 81 models no spawn used).
      A trace needs the model at once, so its read must start earlier, from the entityDefs a spawned
      or given entity names (a weapon's projectile and brass when it is given, a monster's gibs and
      debris when it wakes). The section cook's closure of what a section may load (`SectionModelFiles`,
      removed with the section preloads; `edf4b0b`) is one way to find those names.
- [ ] Already read in play, for the same loader: md5 animations' frames on first use (memory plan,
      step 1), the English dictionary's pages (above), and window GUIs paging back in (step 4).

## M3.4: the player's view and input

- [x] `Present` calls `game->Draw` while a map is loaded (`idGameLocal::Draw`, `RenderPlayerView`,
      `RenderScene`), in the bracket's place of the viewer's camera. `SingleView`'s capture for a
      portal sky and the fullscreen effects that capture are skipped (`CaptureRenderToImage`).
      (2026-12-04: `ps2_world view` still stands in until `ps2_world off`; the frame log takes the
      drawn view's pose. id's screen fade draws over it through the 2D path. Without a HUD handler
      `SingleView` stops after the world, so blobs, armor and tunnel effects wait for the HUD.)
- [x] The player view draws the world as the viewer does from the same pose: a capture at the
      player start against the viewer's start view (`world_reference.py --compare`).
      (2026-12-04: the console's `map` opens on mars_city1's arrival cinematic, whose first camera,
      `marscity_cinematic_cam_2`, holds one pose for 28 s at a 67.38-degree field of view; BFG has no
      cinematic skip. `test-map-retail` captures it after the fade-in, unlit and lit by its lightmaps
      alone, and holds both to the reference from the logged pose and field of view (`PLAYERVIEW`,
      `--fov-y`): 100 % in both standards. Drawing the view holds 1.98 MB of streamed copies, so the
      debug map holds 24.41 MB at `maploaded`, 3.2 MB of heap gap left. The player's own first-person
      view comes after the hangar cinematic, minutes in; the walk gate below starts there.)
- [x] **The opening camera's window draws black textured** (found 2026-12-04): the arrival camera
      looks through the hangar window at the landing pad, but with textures on the window is black,
      from the world viewer at the same eye too (its untextured and lightmap-only views match the
      reference). Find what lies beyond the window in the source map and whether section 0's cook or
      the translucent pass drops it. (2026-12-06: there is no window. `marscity_cinematic_cam_2`'s
      `window_camera.md5camera` holds for 38 s 20 units in front of the security console
      `tim_func_static_2337` (`modconsole4.lwo`), whose screen is an in-world GUI,
      `guis/marscity/transport_intro.gui`: a Mars map, a starfield, a ship scan and the dropship fly-by
      videos. The cook keeps the model's three `entitygui` surfaces off the drawn record, as it does
      every `guisurf`, and the PS2 draws no in-world GUI yet (RENDERING_TODO R7), so the console's body
      shows, dark. The pose is id's: `origin` less `old_origin` and `ToMat3` give the logged view.
      Separately, the player start's wall is dark because the room's lights start off: the hangar
      cinematic's last camera fires `trigger_remove_light`, whose `trigger_relay_41` turns on eight of
      them (`tim_light_3748`, `light_4750`, ...) before the player gets control, and the cook leaves
      `start_off` lights unbaked (class C, R3's switch layers). Both captures match their lightmap-only
      models, so nothing in the cook or the passes is wrong.)
- [x] The HUD: what the player's HUD SWF needs from the 2D path, drawn over the view, or left out
      by name until a later step. (2026-12-05: `hud.bswf` is the UI cook's third movie (the profile,
      `movies.uim`, is version 2 with three), staged in every visible game package; the player gets a
      HUD handler where it is (`ps2::ui::HudAvailable`). Its movie runs in its own execution scope
      through `idGameLocal::RunFrame` and `Draw`, advances on the game's clock and draws inside the
      player's view (`ps2/ui/hud.cpp`); its actions needed `GoToLabel`, now admitted. A map load's
      released images come back for the HUD alone: its atlas, prompt art and fonts. Left out by name:
      the screen blobs, armor pulse, tunnel and BFG vision (world materials) and any sprite material
      that is not a UI image (`SWF material left out`: the weapons' HUD icons, the objectives'
      screenshots, which the retail data lacks). `test-map-retail` captures the player start with the
      HUD and without it (`g_showHud`): what changed lies in the status panel and the crosshair. It
      holds 1.40 MB at `maploaded` (debug, 976 KB of it the movie's dictionary): 1.76 MB of heap gap.)
- [x] **The HUD's remaining art**: cook its text sizes as glyph sets (BankGothic at 0.25 x 0.2333
      with and without a 2-texel stroke, and 0.2292 x 0.2139 with 1.5, draw from the atlas now) and
      the weapons' `hudIcon` images (`guis/assets/hud/icons/*w`) as catalog images, so the weapon
      pills draw their icons. (2026-12-05: the ten base-game icons are catalog images (128 x 64, 8 KiB
      of VRAM each) and BankGothic has a glyph set: 0.25 with strokes 0 and 2, 0.2292 with 2 (the ammo
      counts; id's 1.5 draws as 2), each at NTSC's and PAL's heights, with Arial Narrow's 0.2083 for the
      pickup's ammo name. The catalog holds up to 48 images (32). `test-map-retail` gives the pistol
      at the end of its console session: the pickup's icon, the ammo's name and the weapon panel draw
      in their regions only, no text size falls back to the font's atlas and no HUD material is left
      out. mars_city1's script keeps the weapon lowered, so the ammo counts stay empty, as on the PC.
      The chainsaw's, soul cube's, grabber's and Resurrection of Evil's icons are not in the base
      game's data.)
- [x] **The HUD's memory**: its dictionary takes 976 KB for a 235 KB file; the multiplayer sprites
      (`mp_info`, `hitInfo`, `mpWeapons`, `mpChat`, `connectionMsg`) and the respawn message are never
      shown on the PS2. Measure what a cooked HUD without them saves. (2026-12-05, debug, measured with
      a temporary build that freed the 67 dictionary entries only those sprites reach and never placed
      them: 151 KB of the 977 KB (33 KB of dictionary, 119 KB of instances). The movie holds 437 KB
      once loaded, 158 KB of it id's 4,381 sprite commands at 36 bytes each (a bitstream object per
      command), and its activation adds 540 KB of sprite and text instances (144 and 564 bytes each,
      plus a 108-byte script object per sprite).)
- [x] **A smaller HUD** (choose): cook `hud.bswf` without the multiplayer sprites (151 KB), and/or
      keep id's sprite commands as offsets into the command buffer instead of a bitstream each (every
      movie: about 120 KB of the HUD's 158 KB, and the shell's while the menu is open).
      (2026-12-06, both: the UI cook leaves the six multiplayer instances out of `hud.bswf`
      (`strip_instances` in `config/ui_retail.json`, `ui_swf.strip_instances`): 418 commands go and
      the 67 dictionary entries only they reached become null, and the HUD's atlas loses their art
      (52 to 35.5 KB decoded). Every movie's sprite commands are a tag and a 24-bit offset, 4 bytes
      (`SWF_Sprites.h`, tagged). At `maploaded` (debug) `SWF` holds 680,605 bytes in 2,238
      allocations (977,060 in 2,805), 332 KB less requested in all; 1.76 MB of heap gap (1.42).)
- [x] `usercmdGen` from the pad (move, look, jump, crouch, attack, use) and the debug keyboard
      when `ps2_keyboard` is set, through `input/pad.cpp` and `input/keyboard.cpp`.
      (2026-12-04: id's `UsercmdGen.cpp` replaces the stub in production and the game images; its
      `Sys_Poll*` read the pad's joystick events and the keyboard's key changes (`devices.cpp`), and
      boot binds id's console layout and the PC's movement keys. Commands are timed by the game
      frame. `test-map-retail` waits out the cinematics (92 s), holds the player start's unlit view to
      the reference (99.91 %) and checks nine controls with `ps2_pad input` and `ps2_usercmd`. The
      debug keyboard's path is built but not run: no gate types into PCSX2's keyboard.)
- [x] Gate: a scripted usercmd path walks the player from the start through the first door; the
      captures along it match the viewer's at the same poses. (2026-12-04: `test-map-retail` walks
      from the start through the office's door, `tim_func_door_180`, the first one inside section 0;
      `kitchen_door1` is section 1's cut door, S8. Walking into the office starts Sarge's briefing,
      35 s, which teleports the player to `sargetele`; the route goes through it. Five captures along
      the walk match the reference at 99.34 % or more (NTSC and PAL). The door draws closed while the game opens it:
      M3.5's door step, since 2026-12-05.)

## M3.5: entities in the world

- [x] The D3WD entity records drive the game's render entities: a merged entity's model draws
      nothing (its triangles are area geometry), and a rigid one (doors, movers, items at rest)
      draws its own surface range with its entity's transform, the rest pose undone, instead of as
      area geometry. (2026-12-05: `idGameLocal::RegisterEntity` binds each entity by name to its
      drawn record (`world::BindEntity`); from the first bind no area draws those records, and a view
      entity in view draws its record at rest with the areas' batches or, moved, after them with its
      transform times the view-projection (`DisplayList::SetViewProjection`: FLUSHE, then the matrix
      rows). Records whose entity never spawned, was removed or hides draw nothing. Each capture logs
      `RIGID`/`RIGIDPOSE`, and the map gate's references draw the rigid entities as the view did.
      11,040 bytes for section 0's 28 drawn records.)
- [x] A door the game opens and closes moves on screen and sets its portal: `idMover_Binary`'s
      `FindPortal` and `SetPortalState` (`Mover.cpp:276`, `366`) against the cooked portals, and the
      sound world's walk through it (R2's "a door portal toggle still gates sound", now from the
      game). (2026-12-05: `test-map-retail`'s walk captures the office's door sliding open, drawn
      moved and matching the reference, and the sound walk from the start to the corridor is
      `s_doorDistanceAdd` longer before the walk (588.93 units, door closed) than at the door (438.93,
      open). id's portal code needed no change: the cooked world builds its `doublePortals`.)
- [x] Entities the cook does not place yet (moveables and items whose model comes from their
      entityDef) draw through the same rigid path, from their spawned model. (2026-12-06: the world
      cook reads the containers' `def/*.def` and places every entity whose class spawns an
      `idMoveable` or `idItem` (and their kin) with its class's model, skin and shader parms: 119 on
      mars_city1 (cans, cups, keyboards, chairs, carts, weapons, ammo, medkits, armor, PDAs), all but
      the hidden `player_pda`; 17,220 triangles more, the D3WD 6.14 MB. They bind and draw as the doors
      do; physics settles them at spawn (foam cups 3.4 units down, a trashcan 8.75), so they draw
      moved, and the walk's captures match the reference. A drawn entity's surfaces leave the CPU
      mirror (traces found them at rest; 123 KB of section 0's). Streamed copies now leave the heap a
      256 KB reserve: the debug heap's last bytes went to them and a capture could not allocate.
      Entities the game spawns later (a dropped item, a thrown weapon) and md5 models (characters,
      animated props, AF bodies) still draw nothing.)

## M3.6: saves and load-game

Deferred (the user's call, 2026-12-06): saves wait until the rendering work is done. Next are
RENDERING_TODO's switched-light layers (R3) and in-world GUIs (R7), then the rest of the rendering.

- [ ] miniz behind `idFile_SaveGamePipelined` (`File_SaveGame.cpp` built, its zlib calls mapped),
      on the background loader or synchronously with a bounded buffer: measure the save's size first.
- [ ] The offline session's `SaveGameSync`, `LoadGameSync`, enumeration and delete over the save
      folder (decision above), with `saveGame_enable` on.
- [ ] `idCommonLocal::SaveGame` and `LoadGame` round trip mars_city1: the restored game's entities,
      player and script state equal the saved ones (a checksum over the save stream read back).
- [ ] Gate: R2's "one load-game returns the ledger to baseline": save, unload, load the save, and
      the ledger after a warm cycle is exact. The autosave turns back on.

## M3.7: leaving and changing maps

- [ ] `StartMenu`, `ExitMenu` and `LeaveGame`: back to the native menu from a loaded map, the map
      unloaded and the UI's images back.
- [ ] Map transitions: mars_city1's exit to the next map through `ExecuteMapChange`, the previous
      map unloaded first (cooked worlds for the next map: `world-cook-retail`'s list grows).
- [ ] The player's death and the restart.
- [ ] Gate (M3): from the menu's New Game, mars_city1 loads, the player walks the start area,
      saves, loads the save, leaves to the menu and starts again; every ledger checkpoint holds.
