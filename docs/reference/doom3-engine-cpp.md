# id's Doom 3 engine C++: detailed findings

Subsystem-specific portability findings, fixture traces and retail UI/SWF notes moved
verbatim from the always-loaded rule [doom3-engine-cpp.md](../../.claude/rules/doom3-engine-cpp.md),
which keeps the editing rules and the broadly applicable traps. Read the matching section
before touching that subsystem.

## Core portability findings

- Engine headers such as `d3xp/Game_local.h` depend on type/platform declarations
  from `idlib/precompiled.h`. Keep that setup include in a separate first block;
  alphabetical include sorting otherwise moves Game_local ahead of it and breaks
  the EE type-query test build. The 2026-10-16 formatting pass broke the script
  probe's `script_boot.cpp` this way until 2026-10-19; CI builds neither test
  target, so build them after a formatter pass.
- `idCVar`'s old default-constructor RTTI assertion compared a pointer type with a value
  type and was always true. `idInternalCVar` needs this constructor. Portable builds keep
  it without RTTI; deleting the constructor would break real cvar registration.
- `FS_WriteFloatString` accepts no `l` length modifier. `%d`/`%c` consume promoted `int`
  and `%u`/`%x` consume `unsigned int`; reading `long` happens to share width on EE/Win32
  but is wrong on LP64 hosts. Parser integer directives actually store `long`, so they
  use `%ld` and `labs`.
- Upstream `jobs_numThreads=0` did not prevent worker creation in `Init`. The portable
  manager explicitly creates zero workers and uses the original `RunJobs` scalar path
  even for explicit parallelism requests. Preserve syncpoint bookkeeping and predecessor
  completion; a replacement that just calls registered functions misses this behavior.
- A failed plane/ray intersection leaves its scale output untouched. Surface ray tests
  must check the return value before reading scale. Empty trace models have zero silhouette
  edges; do not read `unsortedSilEdges[0]` in that case.
- The scalar SIMD processor (host test builds) and PS2 system adapter have virtual destructors on
  portable builds; the PS2's SIMD processor is a static instance, never deleted. Deleting a derived object through an abstract base with a nonvirtual destructor
  is not made safe by disabling RTTI.
- `idPolynomial` originally allocated coefficients without a destructor and used a
  shallow implicit copy constructor. Debug `idLib::Init`'s polynomial tests leaked
  eight allocations (160 requested bytes). The portable value type now has deep-copy
  construction and frees its coefficients; the smoke test verifies independent copies
  and ledger recovery after scope exit.
- `idFile_Memory::Seek(distance, FS_SEEK_END)` subtracts a positive distance from the
  end, unlike stdio's signed offset. Preserve this existing API in memory-file tests.
  The foundation's ordinary opens now return permanent streams; explicitly request
  `OpenFileReadMemory` for memory-file semantics. Metadata/stream opens do not inherit
  the fixture bulk-read size limit. Campaign bulk reads reject negative/overflow lengths
  and short reads before publishing ownership or incrementing their load ledger.
  Cvar direct commands enforce ROM/INIT flags; `set` and programmatic setters explicitly
  force writes. Test both paths instead of treating the forced setter as a restriction.

### Scalar transcendentals through `ps2::math` (2026-11-03)

- Inventory before the change (release ELF, after inlining): 267 libm call sites, of which
  `floorf` 60, `powf` 54, `cosf` 50, `sinf` 48, `atan2f` 14, `fabsf` 12, `tanf` 8, `acosf` 8,
  `ceilf` 6, `atanf` 5, double `sqrt` 4 (the `CollisionModel_rotate.cpp` solvers), `asinf` 1,
  `logf` 1. `sqrtf`, `fabsf` and `1/sqrtf` were already `sqrt.s`, `abs.s` and `rsqrt.s`. The
  `powf` sites were all `F16toF32` inlined into the tangent-space derivation and
  `idBrittleFracture::CreateFractures`.
- `ps2/math/math.h` replaced its turn-fraction cosine with the Cephes sinf/cosf scheme (octant
  reduction by a three-constant split of pi/4, degree-7/8 polynomials; `SinCosf` shares one
  reduction) and gained `Tanf` (sine over cosine), `ATanf`/`ATan2f` (Cephes atanf folds,
  degree-9 odd polynomial), `ASinf`/`ACosf` (Cephes asinf fold at 1/2) and `Floorf`/`Ceilf`
  (`cvt.w.s` truncation with a sign fix; values of magnitude 2^23 or more return unchanged,
  which also keeps the conversion in range). The turn-fraction version failed the game
  fixture: `Sinf(0)` was about 6e-8, and `idAngles::ToVectors` at yaw 0 then gave the player
  a nonzero sideways velocity where the check, like id's code, compares exactly. The octant
  reduction leaves r = 0 for x = 0 and libm's residue at the float values of pi/2 and pi.
  Measured on target against newlib under round-toward-zero: `Sinf` 1.2e-7 and `Cosf` 6e-8
  over [-8, 8), `Tanf` 4.8e-7 for |x| <= 1.2, `ATanf` 1.2e-7, `ATan2f` 2.4e-7, `ASinf` 1.2e-7,
  `ACosf` 2.4e-7; `Floorf`/`Ceilf` exact; sine and cosine exact at the cardinal angles.
- `idMath` forwards under `ID_PS2` (`Math.h` includes `ps2/math/math.h`; `ID_HOST_TEST`
  builds keep libm). `F16toF32` assembles the float's bits on the PS2 (same values as the
  `powf` expression). 113 direct call sites in 34 files were rewritten to the wrappers; the
  `idMath::ATan( y, x )` assertion on both arguments being tiny now covers those callers.

## Retail UI format findings

- Native binary fonts have a big-endian header, little-endian ten-byte glyph records
  and a little-endian codepoint array. Sorted duplicate codepoints occur in retail
  fonts; native lookup selects the last duplicate. Preserve the old 12/24/48-point
  layout metrics independently of modern glyph extrema or any future subset.
- The bounded English resource provider validates exact font length, checksum, glyph
  count/atlas bounds and ASCII indices before publishing an immutable memory file to
  native parsing. It supplies cooked oldInfo width/height triples without loading the
  legacy blobs on the target stack. Microgramma's modern advance differs from its
  legacy values; substituting modern extrema changes layout. Sarasori has no old
  files in the inspected package and retains native modern-extrema fallback.
- RegisterFont removes literal `fonts/` before each constructor/remap. Font aliases
  use the registered name before spaces/hyphens normalize, then retry registration.
  The default-font short circuit is exact `Arial_Narrow`. Case-folding it changes
  alias behavior. Native language indirection has a two-lookup limit.
- DeclManager::MakeNameCanonical lowercases, slash-converts and removes the last
  dot suffix, but preserves repeated internal separators. Keep material identities
  separate from normalized extraction filesystem paths (`gui//x` differs from `gui/x`).
- Resource container payloads are stored directly. Their header/table integers are
  big-endian; ReadString filename lengths are little-endian. Two retail sound names
  contain `generated//sound/`; extraction merges that filesystem alias deliberately.
  Host format validation/cooking is not native retail admission; see
  docs/RETAIL_UI_PIPELINE.md and the checked host readers for bounds.

## Inactive retail SWF resources

- Bounded retail resource snapshots use `idSWF(..., nullptr, true)`. Native dictionary
  allocation/loading is retained, but the constructor skips Run/RunActions/RunTo. Reject
  any doInitActions before construction: sprite Init otherwise executes them even before
  the first frame. Inactive inspection performs storage preflight only. `execute
  shell|dialog` adds placement/AVM1 preflight and explicit `EnableResourceExecution`
  permission under a checked execution scope, allowing native timeline advancement and
  minimal widget callbacks. Full Render needs the separate draw admission below, and
  HandleEvent the native menu's event admission. Never clear `resourceOnly` to bypass missing
  drawing/resource admission. See the scoped execution rules later in this file.
- The original BSWF timestamp refers to an unstaged source SWF. Resource-only loading
  uses its preflighted immutable identity, without requiring that source timestamp.
  PS2 admits no other movie: `LoadBinary` refuses a non-resource movie. Isolated text reuses the
  native edit-text record's metrics, alignment and color via RenderResourceText.
  GetTextLength caches an int even though it returns float; source oracles must retain
  native truncation rather than compare an unrounded floating glyph sum.
- The PS2 holds no `idLangDict`: `idLocalization` and `idStrId` read the cooked English dictionary
  on demand (below, "The English dictionary on demand"). The text loader, `ClearDictionary`,
  `LoadDictionary` and `InitLanguageDict`'s body are compiled out; the localize tools keep their
  own `idLangDict` instances.

## Retail containers and declaration residency

- The native filesystem mounts every `.resources` file in the base directory, but
  the port's directory listing skips symlinks: stage containers as hard links or
  copies. `fs_resourceLoadPriority` 1 serves container entries before loose files.
- `idResourceContainer::Init` reads `_ordered.resources` wholesale through
  `OpenFileReadMemory` (11.3 MB); on PS2 a tagged change opens it as a stream like
  the others. Each `idResourceCacheEntry` holds an `idStrStatic<256>` name, so the
  3,598 retail entries cost 1.08 MB of tables. Since 2026-11-29 the PS2's container keeps
  `idResourceTableEntry`s instead (tagged, `File_Resource.h`): a name pointer, offset and length,
  12 bytes, with the names lowercased with forward slashes in one block per container
  (175,540 bytes for the boot's two, 389,320 with mars_city1's). `idResourceTableName` reads as the
  `idStr` did (`Length`, `c_str`, `[]`, a `const char *`), so id's `ListFiles` and
  `GetResourceCacheEntry` are unchanged but their two `auto &` and one `c_str()`.
  `GetResourceCacheEntry` still fills a whole `idResourceCacheEntry`, and its container index is the
  search's, so the table keeps none. A malformed table is fatal by name at mount.
- `USE_COMPRESSED_DECLS` kept every declaration's Huffman-compressed text resident
  from `declManager->Init` onward, parsed or not: 4.25 MB requested for 11,947 retail
  declarations. `idGameLocal::Init` registers the `def`, `fx`, `particles`, `af` and
  `newpdas` folders, so most declaration text arrives during game startup.
- **Declaration text on demand (2026-11-24).** The PS2 defines no `USE_COMPRESSED_DECLS`: the
  scan keeps each file declaration's offset, length and MD5 (`textInSourceFile`), and `GetText`
  reads the span again through `fileSystem->ReadFileRange` and holds it to the MD5 (fatal on a
  mismatch). Generated and `SetText` text stays resident, uncompressed. A declaration a reload
  drops loses its source. The Huffman tree was the 511 `TAG_DECL` nodes (10,220 bytes).
- **Opening a container entry reads it whole.** `GetResourceFile` copies any entry under 8 MB
  into a memory file (or the resource buffer) on open, so `OpenFileRead` plus `Seek` plus a small
  `Read` costs the whole file: reading every retail declaration that way took 58 s in PCSX2
  (4.9 ms each, the `.mtr`/`.def` files are up to 430 KB). `ReadFileRange` reads only the range
  from the container's stream (`ReadFromBGL`): 1.1 s in scan order, 3.4 s scattered across the
  files, where newlib's 16 KB stream buffer still serves neighbours. Every declaration file is in
  both retail containers at the same length; containers are searched last to first, so the
  reads come from `_ordered.resources`, whose first 10.26 MB are the declarations and scripts
  back to back. The PS2 package will give them a container of their own, sorted for loading
  ([IMPLEMENTATION_PLAN.md](../plans/IMPLEMENTATION_PLAN.md#ps2-data-package-planned-2026-11-24)).
- Declarations with one name keep the first definition in folder listing order and
  warn for later ones. A loose authored `materials/*.mtr` beside the containers can
  silently replace a retail material (`_tracemodel`, `itemHighlightShell`); the retail
  boot package stages only the uniquely named `_headless_default`.
- `idParser` tries an include relative to the including file first, so the retail
  script compile logs failed HostFs opens such as `script/script/doom_defs.script`
  before the container lookup succeeds. They are expected.
- The retail `doom_main.script` compiled in 7.8 s in PCSX2 (95,386 statements and 3,070
  functions) until production started loading the host-cooked program (below, "Cooked script
  program"). `idGameLocal::Init` also preallocates `idSmokeParticles` (680 KB) before any map.

## Campaign portability findings

- `gameReturn_t`'s native constructor leaves `sessionCommand` uninitialized. Native
  `idGameLocal::RunFrame` returns immediately at `NOMAP` without filling it; production
  headless frames explicitly clear it before dispatch. The native script compiler also
  includes `script/doom_defs.script` before `doom_main.script`, even for a minimal program.
- `Game_local.h` includes `MenuScreen.h`, which previously pulled in `tr_local.h`
  and all its OpenGL state. Display mode declarations belong in public `RenderSystem.h`.
  The campaign target uses the full precompiled header; the reduced core header is
  not a substitute for resolving these dependencies.
- Texture/shader metadata headers now hide GL handles behind `ID_OPENGL`. The portable
  backend now supplies the retained state/residency/shader query contracts needed
  for the campaign link. Only scoped 2D image/material/font loading is implemented;
  the header split and successful link do not enable general resource loading.
- C++20 reserves `requires`. Door/trigger members and requirement parameters use
  `requiredItem`, while the map key remains `"requires"` and save-field order is unchanged.
- Missing generated `gamesys/TypeInfo.h` is variable/state-dump introspection, separate
  from the retained `idClass`/`idTypeInfo` hierarchy. Include it only for the corresponding
  `ID_DEBUG_MEMORY` / `ID_DEBUG_UNINITIALIZED_MEMORY` features, which are not enabled
  or supplied by this port.
- `idClass::operator new`'s four-byte size prefix lost the heap's 16-byte alignment.
  Portable class allocation now returns the shared heap pointer directly and reads its
  requested size for unsized delete. `memused` counts object bytes; backing/metadata
  remains in the heap ledger. Both signed class counters are checked before allocation.
  Explicit aligned new/delete overloads preserve over-aligned derived game classes.
- Portable class factories use required/fatal allocation and run `FindUninitializedMemory`
  after construction. `SpawnEntityType` preserves normal-return spawn-argument cleanup;
  allocation/spawn errors terminate at this stage. Script errors also use explicit fatal
  cleanup; recoverable game loading remains pending. Desktop factory exception handling
  remains in its own branch.
- `TestGameAPI` now zero-initializes its imports and sets `GAME_API_VERSION` before
  `GetGameAPI` checks it. Compilation alone does not validate game initialization.

- Portable script compilation uses the initial fatal-error policy, including console
  snippets. Error scopes explicitly release parser sources, partial program state and
  owned source files before termination; they do not unwind other C++ locals or return
  a recovered program. Transactional rollback remains required before gameplay/save use.
- `idCompiler` now receives its program and native-event queries explicitly. The isolated
  EE compiler fixture uses an empty event registry; it proves compilation/storage/reset,
  not native event execution, bytecode interpretation or game initialization.
- Reject global-storage overflow before pointer/counter mutation and bytecode source
  location truncation. Recursive descent currently permits 64 guarded calls; calibrate
  this bound against campaign scripts before treating it as a campaign acceptance limit.
- EOF inside an unfinished block and constant integer remainder by zero must report
  script errors. Parser-to-lexer diagnostics pass formatted strings via `"%s"`, with
  bounded buffers, so token percent signs cannot be interpreted a second time.
- Retained menu/GUI/file/model casts use `ps2::DynCast` on public single-inheritance
  interfaces. Register each queried derived type with its own `PS2_TYPE_DERIVED` hook;
  inheriting a parent's alias is intentionally insufficient. Null/rejected queries remain
  null, and const removal/cross casts are compile errors. Writable zero-initialized type
  tokens have one address across translation units without a static-init guard. Desktop
  builds keep `dynamic_cast`; the existing game `idTypeInfo` system is separate.
- Cached model type checks run in release before downcasts. A failed memory-file query
  in resource packaging closes the opened file before skipping it. Static hierarchy tests
  do not establish menu/model execution or renderer acceptance.
- Portable `idCommonLocal::Error`/`FatalError` use the primitive terminating log sink,
  including before CVar initialization. They do not run desktop dialogs, `Stop`,
  renderer/session shutdown or exception recovery. Recoverable loading remains pending.

## Native SWF and font loading

The first visible movie was a placeholder authored SWF/ASCII font (removed 2026-10-29;
its BSWF and font remain host-test stand-ins). These findings carry over to retail:

- Font and BSWF parsing consume an owned read-only `idFile_Memory` snapshot of the
  checked bytes, so a second mutable HostFs open cannot replace checked counts or strings.
- PS2 SWF construction has no source-SWF inflate/cache-write fallback and does not
  preload unused cursor media. `_white` remains the owned RGBA intrinsic:
  `R_ParseImageProgram_r` otherwise rewrites it to a desktop YCoCg disk path
  (`guis/assets/white`), outside this image profile. Do not add a permissive image alias
  to hide that remap or a missing material declaration.
- Call `idSWF::Activate(true)` before querying frame-one children or binding functions to
  shortcut keys. Activation frees/rebuilds the display list and runs its initialization
  actions; child pointers obtained beforehand can become invalid.
- Native `idSWF::Render` uses its caller's time on PS2. A Common frame advances the
  movie clock; a redraw uses the previous value and cannot tick the timeline again.
  Native `Pause`/`Resume` retain their timeline behavior.
- The English retail profile admits eight canonical font families at most, which bounds
  the font cache; its selected package has five. Literal `fonts/` stripping and catalog
  aliases precede canonical cache lookup. General localization/fallback remains
  unavailable. Native glyph records are 10 bytes with a zero byte before the
  little-endian 16-bit atlas coordinates. Validate the complete font before native
  allocation and the material's loaded first image before native glyph scaling
  dereferences it.
- Native `idFont` separately allocates `glyphData` and `charIndex`; deleting only its
  `fontInfo` leaks both. The PS2 destructor frees those arrays. Movie dictionaries
  borrow cached fonts, and fonts borrow material/image declarations: destroy the movie,
  then the font cache, then UI images/geometry and the GS device, before declarations
  and idlib disappear. A movie reload may retain the warm font/image cache; full
  Common shutdown must recover the pre-boot ledger.

## Staged Common and offline profiles

- The foundation instantiates real `idCommonLocal`. Portable Init/Shutdown track
  system, idlib, commands, cvars, fixture filesystem, jobs and offline session, and
  unwind only completed stages in reverse order. Filesystem initialization depends on
  registered commands/cvars. Static CVar registration cannot be rerun after shutdown;
  deliberately partial boot tests use separate processes.
- `PS2_D3BFG_FOUNDATION` selects Common method providers, never a different class
  layout. Full-header bridge units must include `idlib/precompiled.h` before
  `Common_local.h` or `UsercmdGen.h`. Use a separate commented include group so
  clang-format cannot move the dependent native header ahead of the precompiled header.
  All portable objects omit the Classic framebuffer/material; the `doomclassic/` tree has been removed and the source-list guards reject Classic inputs.
- Portable `com_smp` defaults to zero with ROM flags. Init creates no game worker and
  `RunGameAndDraw` calls `Run` synchronously regardless of forced cvar writes. The
  foundation test frame pumps commands and offline users only. Static game API
  import uses C linkage and validates `GAME_API_VERSION`/both exported interfaces, but
  is exercised by native `idGameLocal::Init` in the resident logic fixture and production
  headless console. Production adds native declarations, console/key/event services,
  CPU worlds and game startup after the foundation. Tests keep separate startup ownership.
- Offline profiles use native engine stats/128 achievement bits with no save processors
  or persistence. Default profile lookup shares the active profile without resetting it.
  Re-registration resets the transient lifetime; storage queries fail,
  profile serialization returns false and requested saves become ERR while preserving
  current data. Validate stat indices and both achievement bounds; use unsigned 64-bit
  shifts so IDs 63 and 127 do not invoke signed-shift undefined behavior.
- Native dictionary string pools retain capacity until idLib shutdown. Warm them before
  comparing repeated-match heap ledgers; then require exact requested/backing/count
  stability on each reload and exact pre-init baseline recovery at full shutdown.
  The offline session must stay LOADING until explicit `LoadingFinished`, never infer
  map completion from Pump/Frame. Native game achievement manager execution is deferred.


## Portable logical sound

- `snd_local.h` must gate both the SDK includes and `bufferContext_t`'s concrete XA2
  pointer types. Portable logical sound uses `ps2/audio/sound_backend.h`; desktop
  declarations remain in their original branch. The optional video-device query
  `GetIXAudio2` returns null on portable builds without importing an XAudio type.
- The backend classes are `ps2::audio::SoundSample`, `SoundVoice` and `SoundHardware`.
  The engine keeps its names as aliases: `sound.h` aliases `idSoundSample` (its plain
  `class idSoundSample;` forward declaration would conflict, so that line is tagged) and
  the backend header aliases `idSoundVoice` and `idSoundHardware`. Engine sources stay unchanged.
- Unloaded samples can retain names, reference/purge flags and last-played metadata;
  that does not establish resource loading. Do not invent zero durations or amplitudes
  to make gameplay proceed. Unloaded queries terminate with the method name. The
  M3 prerequisites supply actual PCM fixture data/timing/amplitude and explicitly
  selected headless voices. Native sound-world/channel integration and hardware output
  remain later work; direct adapter tests do not establish native game sound behavior.
- `snd_local.h::SamplesToMsec` divides the rate by 100 before converting: 11,025 frames
  at 11,025 Hz yield 1,002 ms. The backend derives duration from 64-bit `frames * 1000 / rate`
  instead. `NumSamples` is frames per channel, not interleaved scalar sample count.
  Native emitter looping takes modulo sample duration, so fixture WAVs shorter than
  1 ms must be rejected rather than exposing a zero divisor. Peak amplitude scans each
  60 Hz PCM window over all channels and handles -32768 without signed overflow.
- The fixture loader uses `OpenFileRead` and bounded header/payload reads, not whole-file
  `ReadFile`. Keep stream destruction outside the fatal call path and free any acquired
  payload before reporting a read/allocation failure: fatal logging does not unwind C++
  objects. No `.idwav`, ADPCM decoder or retail sample-cache budget is established yet.
- `InitHeadless` requires an explicit monotonic microsecond clock. Unconfigured native
  hardware `Init` still fails rather than selecting silence implicitly. Shutdown releases
  the pool synchronously without querying the clock; the selected clock persists for
  a later `Init`, which resets its monotonic epoch. Its context must remain valid while
  voices are used. No asynchronous DMA/zombie interval exists in this logical mode.
- Voice phase is bounded within its active segment in Q16 microseconds, with Q16 pitch
  in [0, 8]. Reduce large clock deltas before multiplying to avoid 64-bit overflow.
  Segment durations derive from frames/rate, not truncated integer milliseconds. Seek
  subtracts the lead-in before loop modulo; desktop `RestartAt` does not do this.
  Derived `SetPitch` charges the old rate up to the change instant; native callers use
  `idSoundVoice*` (the backend `SoundVoice`), avoiding the base class's inline
  metadata-only setter.
- Allocated voices retain their lead-in and loop samples, including while idle, stopped
  or complete, until `FreeVoice` or hardware shutdown. Purge/reload/rename/destruction
  rejects pinned samples. Native `StopVoicesWithSample` must free voices before sample
  mutation; completion alone does not release the slot or prevent a later restart.
  `GetAmplitude` supplies the active sample's pre-gain peak, zero while paused/stopped/
  complete and one for active `SSF_NO_FLICKER`; native callers apply gain separately.
  Surround output remains unavailable and native `SoundVoice.cpp`/`s_subFraction` are
  not imported by this slice.


## Resident link findings

- No JPEG or zlib is linked (removed 2026-10-29, saving 158,592 bytes of release
  `PT_LOAD`). PS2 loads only cooked BSWF movies and converted images, so the source-SWF
  JPEG tags, `idSWF::Inflate` and `LoadJPG` fail by name, and `idDecompressJPEG` holds no
  decoder state. `Zip.cpp`, `Unzip.cpp` and `idFile_InZip` are excluded (nothing opens
  ZIP files), and `ps2/system/filesystem.cpp` stubs the `idFile_SaveGamePipelined`
  members campaign code names; `File_SaveGame.cpp` and its `sgf_*` cvars are not built.
- id's project files still name the deleted `renderer/jpeg-6` and `framework/zlib`
  units; the inventory's `removed_upstream_trees` counts them without resolving them.
- Compressed resource packs will import miniz. Its zlib-compatible API (`z_stream`,
  `deflateInit2`/`inflateInit2` with raw `-15` window bits, `Z_SYNC_FLUSH`) covers what
  `File_SaveGame.cpp` and `SWF_Zlib.cpp` call, so both can return close to unchanged;
  check the allocator callback types against miniz's `size_t` signatures.
- The removed JPEG 6 was engine-modified (four-byte RGB rows, float DCT only, a C++
  ABI); a stock libjpeg is not a drop-in replacement for id's desktop decoder code.

- Campaign code embeds `idAchievementManager`; it is not solely an online service.
  Retain native `d3xp/Achievements.cpp` and gate only Classic header/evaluation on
  portable builds. Compilation does not establish player achievement execution.
- Whole-object campaign linking exposes excluded shell/multiplayer/save, renderer-demo
  and source-import calls even before game initialization. Keep the source manifest
  intact and report requestors; do not use GC or generic linker-symbol shims to hide them.
- Common's offline query providers are shared between foundation and campaign. Its
  private reset must clear native queued snapshots, interpolation values and usercmd
  storage despite having no network peers. Populated-state runtime acceptance remains
  an M3 check. Inactive demo cleanup can return safely; active demos fail explicitly.
- `renderSystem` and direct retained frontend callers must share native `tr` identity.
  Bind the full `idRenderSystemLocal` vtable and native image/cache globals with
  typed definitions; no generic symbol shims or desktop arenas. Desktop-only features
  (GLSL programs, resolution scaling, OpenGL/stereo/screenshot virtuals, `backEnd`,
  `glConfig`) are compiled out under `ID_PS2` in id's headers and callers, not stubbed. Inactive state is a
  valid query, while live dimensions, allocation and submission fail until implemented.
  Preserve referenced frontend cvar defaults/flags/bounds. Unloaded image metadata and
  empty buffer cleanup must not claim a loaded resource or mutate the heap ledger.

## Initial native game fixture

- Explicitly select `ps2::tests::fixture::Enable` before Common startup. Native filesystem
  Init then selects only `host:game-fixture`, with matching `fs_game`/search gamedir.
  This preserves native listing/permanent streams and correct relative script paths,
  without desktop default.cfg or retail container initialization. It is separate from
  the core fixture filesystem and from ordinary campaign startup.
- Native game Init needs an `aas_types` declaration even when no AAS instances are
  requested. `SCRIPT_DEFAULT` implicitly includes `SCRIPT_DEFAULTDEFS`; authored
  fixtures must provide both `script/doom_main.script` and `script/doom_defs.script`.
  Unlike the isolated compiler probe, game initialization installs the real event and
  class registries (535 event definitions and 160 classes, including the logic and
  player-physics probes).
- `InitHeadlessFixture` accepts only the bounded worldspawn map with five fixed axial
  collision brushes, validates every plane/material before collision conversion,
  rejects resource/physics keys and runs native `InitScriptForMap`/`SpawnMapEntities`.
  It does not call regular `InitFromNewMap`; the separate map fixture (`make test-map`) does, with a logical world, PVS and AAS. Full campaign player startup and general maps remain later gates. Only explicit fixture mode permits native `RunFrame` with a null
  render world and initially no clients, suppressing player synchronization/debug drawing while
  retaining native clocks, entity Think, interpreter and event service loops.
- Worldspawn's thread `DelayedStart(0)` at game time zero schedules execution for at
  least 1 ms, so map `main` starts on the first native frame. A script that increments
  before `sys.waitFrame` advances once per frame; placing the increment after the wait
  shifts its first effect to the second frame. Native wait events resume on later
  game frames, not wall-clock sleeps.
- Native `MapShutdown` cancels pending script/event work and resets map definitions.
  Three logic-map reloads recover the same warm ledger; full game/decl/Common shutdown
  recovers the pre-boot baseline. That initial slice leaves sound/render worlds,
  AAS/PVS and players uninitialized. Extend headless simulation before sound/render integration.
- `$name` script references bind when native `idEntity::SetName` calls `program.SetEntity`.
  If the reference is compiled after the entity was named, it stays null until rebound.
  In this fixture, worldspawn compiles the map script after its own base Spawn named it;
  the logic probe and native command target spawn afterward and bind their references.
  Use the probe as the `activate` argument: native `EV_Activate` requires a non-null
  entity (`e`), and the interpreter terminates the thread if that argument is missing.
- Native `idTarget_SessionCommand::Event_Activate` copies the `command` spawn key into
  `gameLocal.sessionCommand`. `BuildReturnValue` copies it into the frame return and
  clears the pending string in the same frame. The fixture requires returns on frame
  four (script activation) and six (queued activation), then checks target/map-binding
  removal and reload accounting. It does not dispatch that token through Common or
  load a new campaign map.
- Native `PostEventMS` schedules relative to the entity's time group. In the fixture,
  both clocks advance at 60 Hz: a 90 ms deadline is serviced on frame six at 100 ms,
  never frame five at 83 ms. `ServiceEvents` dispatches events whose deadline is at
  or before the current game time.
- Script `remove()` dispatches `EV_SafeRemove`, which queues `EV_Remove` at zero delay.
  The service loop removes the current event before invoking it, allowing deletion
  without double-free; `idClass` destruction cancels its remaining queued events.
  Frame-seven removal (116 ms) invalidates the cached generation-checked `idEntityPtr`
  and cancels the target's 120 ms activation, proven by the empty frame-eight return.
  Native entity teardown removes the name hash and invalidates the spawn slot. The
  script `$name` definition is a numeric entity slot, not an `idEntityPtr`; map program
  reset removes that definition. Do not infer generation safety for script references
  from the cached native handle check.

## Native collision fixture

- Native `idClip::Init` loads the model named `worldMap`. Collision conversion takes
  an entity's `model` or `name` before falling back to that name; the authored
  worldspawn uses `worldMap` to avoid an unintended model-loading fallback.
  `_tracemodel` must be explicitly declared. Both it and the fixed brush material
  use a stage-free `solid` definition, preserving collision bits without images.
- Native point `Contents` takes the fast point path and returns unmasked brush bits.
  A nonempty trace-model volume applies `contentMask`. Use volume queries to test
  contents filtering; retain the upstream distinction instead of assuming identical
  point/volume semantics.
- More than four brushes triggers native axial BSP construction. `R_FilterBrushIntoTree`
  keeps brushes spanning all descendants on ancestor nodes; upstream `PointContents`
  checked only the leaf, missing the floor after the step fixture added its fifth
  brush. The tagged fix checks leaf-to-root brush lists and preserves native bounds,
  plane tests and unmasked return semantics. Floor inside/outside and volume-mask
  checks run on conversion, text-cache and binary-cache reloads.
- Three reloads exercise brush conversion and `.cm` writing, text `.cm` parsing and
  generated `.bcm` writing, then binary loading. The binary loader used to retain
  serialized visitation/sidedness from another trace epoch: the first point trace
  on the third load missed the floor. Portable loading now resets vertex/edge,
  polygon and brush runtime query state. Allocation helpers also increment already
  restored counters; preserve the serialized counts/byte totals for correct statistics.
- Missing `.proc` is a native collision-optimization warning; brush conversion still
  succeeds without render-world topology. Portable Common shutdown must clear native
  warning/error lists before idlib teardown. The first fixture run exposed 608 requested
  bytes retained by its warning list/string; shutdown now recovers the exact baseline
  while preserving the diagnostic.
- Native `CM_CLIP_EPSILON` is 0.25 units. Downward point/2-unit box traces stop at
  z=0.25/2.25. The 2-unit physics probe runs `idEntity::RunPhysics` with native
  `idPhysics_Monster`, zero gravity and fly movement. It reaches x=8.192/16.896 on
  frames one/two and stops around x=21.741 before the wall at x=24. The small offset
  below 21.75 comes from native overclip; this establishes neither grounded movement
  nor AI/player simulation.
- The additional falling probe uses native monster gravity of 512 units/s², starting
  at z=4 with zero velocity. Airborne evaluation moves with the old velocity before
  adding gravity. It lands around z=2.251 on frame six; `CheckGround` runs before
  movement, so ground/rest begin on frame seven. `Rest` clears velocity and TH_PHYSICS,
  while the fixture's TH_THINK remains active. Frames seven/eight require native
  world floor identity, an upward solid contact and zero velocity.
- Grounded diagonal sliding uses velocity movement, zero maximum step height and
  velocity (512,64,0). Ground contacts persist, the world blocks from frame three,
  and `MM_SLIDING` preserves tangent velocity 64 while overclip leaves x velocity
  about -0.512. Native `SlideMove` projects the full delta after a partial collision,
  adding about 0.607 extra y units at the first wall contact; the fixture bounds this
  behavior rather than assuming displacement equals tangent speed times total time.
  This covers flat-floor sliding, not stairs, slopes or player/AI simulation.

## Native player-physics fixture

- A native fixture entity can own `idPhysics_Player` and call `SetPlayerInput` then
  `idEntity::RunPhysics` without spawning an `idPlayer`. Enable TH_PHYSICS explicitly:
  player physics inherits the empty base `Activate`, unlike monster physics. The
  fixture retains zero clients and null sound/render worlds, so normal player frame
  synchronization and presentation remain outside this acceptance.
- `idUserCmdMgr::GetUserCmdForPlayer` increments its read cursor only when an unread
  command exists, otherwise returning the previous command. Before any command was
  written its index is -1; guard `HasUserCmdForPlayer` before reading. The fixture
  queues one timestamped command per native frame, verifies exact cursors/consumption,
  then calls `ResetPlayer` between maps. This is explicit injection, not input sampling.
- The PM_NORMAL fixture uses speed 128, gravity 512, zero step height, a 4-unit box
  footprint and the native standing height. Forward input accelerates x velocity to
  20.48/32.04/43.60 on the first three frames. Frame four hits the wall around x=21.749,
  with overclip leaving about -0.054 x velocity. Reverse input gives -21.76 on frame
  five; neutral input then slows to -11.56/-1.96/0 through native ground friction.
  An upward solid world contact persists at z=0.25. Those initial movement checks
  do not establish stairs, full player entity or controller-input acceptance.
- The extended fixture runs 88 native frames per reload. `CheckJump` launches at
  sqrt(2 * 16 * 512) = 128 units/s; player `SlideMove` integrates the average old/new
  vertical velocity, unlike the monster probe's old-velocity integration. The apex is
  16 units above the floor and landing takes 500 ms. Compare the fixture's airborne
  deadline in integer milliseconds before converting to float; the boundary must not
  depend on rounding `elapsedMs * 0.001f` around 0.5.
- `PMF_JUMP_HELD` prevents another takeoff until a command releases jump, including
  after landing. `CheckDuck` runs before `WalkMove`/`CheckJump`; simultaneous crouch
  and jump therefore shrink the clip shape and reject takeoff. Native default heights
  are 74 standing / 38 crouched. Releasing crouch traces available headroom before
  restoring standing height. The fixture proves only the unobstructed restoration
  case and leaves movement cvars unchanged. Its script stops after eight increments;
  later frames verify that completed state, rather than inventing further script work.

## Bounded native player fixture

- `idPlayer` construction itself acquires HUD/PDA handlers and `idPlayerView` materials/
  fullscreen FX. The explicit process-wide fixture selection must precede factory
  construction, with those acquisitions gated only in that mode. Native campaign
  construction remains unchanged; a null render world alone is not fixture selection.
- Validate exact player type, all seven fixture keys, empty slot zero and zero clients
  before `SpawnEntityType` constructs/registers a player. Native entity registration
  trusts `spawn_entnum`; checking after base Spawn cannot protect an existing slot.
  The authored API uses `SpawnEntityType`, not general entityDef/map player loading.
- Native `CallSpawn` runs entity and actor setup before player Spawn. Actor setup
  allocates script storage and manual actor/animation threads, but queues its script
  constructor without executing it. The bounded player setup links all native AI
  variables, executes the constructor once, sets an authored `FixtureIdle` state and
  installs native player physics/empty inventory. Regular `Init`/`SpawnToPoint`,
  persistent inventory, weapons, model joints, HUD and achievements remain deferred.
- With a native `idPlayer` in slot zero and `numClients=1`, `RunEntityThink` selects
  `RunAllUserCmdsForPlayer` → `RunSingleUserCmd` → `HandleUserCmds` → player Think.
  The fixture retains that delivery and native speed adjustment, `Move`, condition
  updates and actor interpreter state. Neutral/full-forward, jump and crouch commands
  are accepted; other buttons, strafing, view-angle changes and impulses fail before simulation. AAS remains
  empty, and fixture-only `SetupPlayerPVS` acquires no render-world topology.
- `BecomeInactive(TH_PHYSICS)` reactivates `TH_UPDATEVISUALS`. Custom headless probes
  must respect TH_THINK and clear the pending visual flag separately, since they have
  no `Present` call to do so. Native active-list removal occurs at the end of the next
  frame. The initial extended posture probe did not fully deactivate the monster
  probes; the native-player slice fixes their continued Think/out-of-bounds warnings.
- The native-player checks run frames 89–99 after the earlier physics probe stops and
  its command cursors reset. Native walk speed 140 with ground acceleration/friction
  reaches 63.8 units/s after four commands, then stops at x=-26.192 on frame 99.
  Script globals reset per map: one constructor and eleven state increments. Three
  reloads invalidate the player handle and recover exact warm/full ledgers. This
  establishes restricted player simulation, not full campaign player behavior.
- Frames 100–195 add two jumps using native gravity 1066 and jump height 48, then
  crouch walking at speed 80 and native eye-height interpolation (rate 0.87, targets
  68/32). Native contacts mark the floor at z≈0.310/0.370 on frames 135/177 while
  velocity is still downward; the next WalkMove overclips it to about +0.289 before
  settling. `CrashLand` uses old vertical velocity, so `AI_SOFTLANDING` is true for
  two ticks per landing. Count grounded transitions separately from soft-flag ticks.
- Actor `setState` ends current script processing; native `UpdateScript` switches to
  the requested function within the same player tick. Authored Idle→Air→Idle→Air→
  Idle→Crouch→Idle states therefore increment the tick counter once per frame across
  seven state entries, two jumps and two landings. Query the native `getState` event
  as well as authored counters. A missing function must fail at `Event_SetState`;
  missing AI storage must fail at `LinkScriptVariables`, so that negative script
  deliberately avoids referencing the omitted field during compilation.
- The fixed roof box (-24,24,44)→(-16,56,52) is in a separate lane. At y=40 a
  standing 32×32×74 shape stops near x=-40.25, while height 38 passes beneath it.
  `CheckDuck` runs before movement: the upward crouched-shape sweep is blocked at
  fraction (44−0.25−38−0.25)/36≈0.15278 while the shape overlaps the roof. Releasing
  crouch keeps physics/AI/script crouch state and speed 80 until headroom clears.
  The post-move trace clears on frame 264; standing restores on frame 265. Eye
  interpolation follows physics posture rather than the crouch button alone.
- Native `UpdateConditions` clears `AI_FORWARD` when `xyspeed <= MIN_BOB_SPEED` (5),
  even with forward held against a collision. Headless checks must distinguish input
  from linked movement conditions. Completed probes still own linked collision bodies
  after Think stops; disable those bodies explicitly when isolating the ceiling lane.
- The step lane uses a 12-unit platform (-24,-56,0)→(0,-24,12) followed by a high
  box (0,-56,0)→(8,-24,36): the second rise is 24, above native `pm_stepsize=16`.
  `HasSteppedUp` includes both PMF_STEPPED_UP and PMF_STEPPED_DOWN. Check signed
  `GetStepUp` as well as the flag to distinguish climbing from stepping down.
  This fixture climbs at frame 283 and blocks near x=-16.25 on 293 while grounded;
  no jump or crouch is needed, and `PM_STEPSCALE=1` preserves horizontal velocity.

## Scoped retail execution

- Retail origin and permission to execute are separate: a resource-only `idSWF` still
  rejects HandleEvent until event admission, and Render until draw admission.
  Construction stays inactive; real widget callbacks must be installed before explicit
  activation. Advance once per Common frame before GS submission; synchronous redraws
  preserve movie time.
- Full drawing is a third admission, `EnableResourceRender`, after execution. The target
  preflight refuses only additive alpha terms now (outlines, screen blends, RGB color
  terms and masks have draw paths; see the GS notes). Native `Render` then only draws a
  retail movie, without running frames, inside a draw scope plus an execution scope that
  bounds any reachable script work. Both the dialog and the shell qualify.
- Key events are a fourth admission, `EnableResourceEvents`, after drawing; only the
  native menu enables it. `HandleEvent` then takes `SE_KEY` keyboard and pad keys inside
  the movie's execution scope and refuses pointer, text and axis events and any
  `useFunction`, `waitInput` or `focusWindow` global. Shortcut keys and the objects they
  name are script data, so a native handler a key reaches must be a `WrapWidgetSWFEvent`
  (checked query on the `idSWFScriptFunction` root) whose target is one of the menu
  handler's live widgets, compared as pointers before anything dereferences it (assertion
  builds); script handlers run under the scope's budgets there. Native `idMenuHandler::GetChildFromIndex`
  accepts `Num()` as an index, so the walk uses a tagged child count.
- Retail `guis.mtr` defines `guiSolid` as blend/colored/map `_white`/clamp, identical
  to the implicit `_white` definition. GUI surfaces evaluate `colored` with all-one
  shader parameters (`GuiModel.cpp`) and force vertex-color modulation
  (`tr_backend_draw.cpp`), so both reduce to one constant vertex-colored stage over the
  owned white image. The retail material hook supplies that text; no `_white` substitution.
- Outside the native menu, Common's dialog manager has no dialog movie: `common->Dialog()`
  returns it so queries and clears of its empty queue work, and adding a dialog fails
  explicitly instead of the native silent return, which would drop its callbacks and the
  player's choice. The `dialog quit` test owner reproduces `idCommonDialog::Init`
  constants and `ShowDialog` globals for GDM_QUIT_GAME / DIALOG_DYNAMIC. `GetDialogMsg`
  reads no manager state, so a zero-initialized local manager supplies the native
  title/text keys; that owner's choices fail explicitly. The movie positions itself
  through `calcNumLines`, `_y` writes and text `_stroke*` properties.
- The shell's first frame needs native `refreshCarousel` and `updateCredits` owners.
  Use their actual widgets, retain callback identity and detach the borrowed movie before
  the base menu handler cleans up. The port's minimal carousel selects Doom 3 only. The
  native shell handler (below) now provides these owners itself; the minimal one remains
  only for the timeline and full-draw test modes.
- Script lookup names are mutable. Native service authorization must compare the
  resolved function object and owner, not only its name/signature. Native widget updates
  can seek too; reject callbacks/seeks that could destroy an executing descendant.
  Check every active script source and receiver, not just the innermost caller: a
  descendant can call a function on root while its outer action is still running.
- Static command/action validation does not bound dynamic work. Assertion builds check
  instruction/call/stack/allocation work and cap native argument lists at `SWF_MAX_PARMS`
  (16); release builds keep only the execution scope and its work counters (2026-10-29). This selected profile is not general SWF execution support;
  copied text aliases and raw default-sprite references retain upstream lifetime limits.

## Native shell menu (reviewed subset)

- `idMenuHandler_Shell` and the press-start, root, campaign (`Singleplayer`) and
  settings screens are campaign units now; the other shell screens stay deferred. On PS2
  the handler's `Initialize` binds the start, root, campaign, settings and credits
  screens only, and skips the intro movie build touches, intro and Mars cinematics and
  menu sounds (empty sound names make `PlaySound` return early). The offline session has
  no save game manager (`GetSaveGameManager` fails by name), so the campaign screen's
  tags report no save to continue instead of enumerating, and `ContinueGame` fails by
  name; New Game and Load Game move into screens that are still unbound.
  The in-game menu fails explicitly. Handler paths that reach unlinked screens (lobbies,
  leaderboards, continue, key bindings, save enumeration) are compiled out or fail by
  method name. `shell_stub.cpp` keeps only the load and save screens' enumeration calls,
  which the retained save-information widget references.
- `idMenuHandler::Initialize` opens the movie through `ps2::ui::CreateMenuMovie`,
  which admits only the shell, and `ActivateMenu` starts it through `ActivateMenuMovie`
  once the handler installed `updateMenuDisplay` and `activateMenus`: the backend pins
  those, `closeMenu`, `refreshCarousel` and `updateCredits` by identity, then enables
  execution and drawing. `idMenuHandler::Update` skips `Render` on PS2: the presentation
  updates the handler, then advances the timeline, then draws in the GS frame.
- `ps2::ui::OpenMenu` follows `idCommonLocal::CreateMainMenu`, after native
  `PerformGameSwitch`'s move to press-start (the offline session signs in user 0 at
  startup, as the PC session does). A package whose policy says `menu` opens it from
  `InitPresentation`, at the end of `InitHeadless` and before the first frame executes
  `d3bfg.cfg`, as `Init` creates and starts the menu before `AddStartupCommands`; the
  menu closes the console, as `StartMenu` does, and runs on real time. Every frame mirrors `GuiFrameEvents`: sync with the
  session, then the handler's update. Signing in moves the session to IDLE and the next
  sync shows the root screen.
- Handlers and movies report platform 1, the PS3 face-button layout and prompt art (the
  prompt image sprites carry Xbox, PlayStation and PC frames). The root menu omits the
  development map list and multiplayer; the start screen's carousel holds Doom 3 alone,
  and pressing it signs in or opens the root screen.
- Common's PS2 `ProcessEvent` gives the console, then the menu each event; `ProcessMenuEvent` mirrors `MenuEvent` (the sign-in manager, then
  `Shell_HandleGuiEvent`) inside the shell's execution scope. The command bar binds
  ENTER/JOY1 to accept and ESCAPE/BACKSPACE/JOY2 to back; `UpdateCmds` binds the arrows
  and the native `shortcutKeys.clear` table aliases the D-pad to them. A released command
  bar button has no `onRelease`, so accept and back handle only their press; scroll
  buttons handle both halves. The root's back moves the session to press-start, which
  signs the user out; the next accept signs in again. `idMenuHandler_Shell::Update` fails
  `shell capability unavailable: screen N` for a transition into an unbound screen
  (Campaign 3, Settings 13) instead of leaving the menu empty.
- The menu initializes Common's dialog manager after the shell, as `idCommonLocal::Init`
  does, and shuts it down first. Retail admission is per movie, so the shell and the
  dialog are resident together; each preparation admits one construction. `Init` opens
  the dialog through `CreateDialogMovie`, with execution, drawing and events admitted
  but inactive (`EnableResourceExecution( false )`); showing a dialog activates it. No
  save indicator movie is opened: nothing in BFG activates it. The manager's `Render`
  keeps its state half (drop cleared dialogs, show the next) before the GS frame and
  returns before drawing; the presentation advances the dialog's timeline and draws it
  over the shell. Resource movies activate on the presentation's movie clock
  (`MovieClock`), so a dialog shown mid-run follows the fixed test step.
- An active dialog takes every event before the menu, inside its own execution scope.
  `ShowDialog` pins the choices it installs; the movie copies them into button
  properties (`func0`, `func1`) and calls them as methods without arguments, so the
  pinned object, not the name, authorizes the call. The root's Quit dialog is
  DIALOG_DYNAMIC: its three options take focus left to right and accept selects the
  focused one; neither Escape nor circle cancels it. Accept quits through Common at the
  frame's end. Its `<JOY1>` prompt is a button tag: native `FindTooltipIcons` replaces
  tags with controller art from `tooltipButtonImage` while drawing.
- On PS2 only retail movies get that table, with the PS3 art (platform 1), and the lookup
  takes `psImage`. A material found while drawing would load
  its image inside the GS frame, which the paletted loader refuses, so
  `EnableResourceRender` loads the eight prompt materials first (native PC preloads them in
  the constructor). The profile's `material_names` admit them; no pointer art is loaded.
- Native widget callbacks, carousel and credits refreshes included, run under the same
  execution scope and seek checks as timeline scripts. The carousel's buttons ask for a
  `sel_up` frame that the retail movie's carousel items do not have, so native code
  warns on each load and focus change; the warning comes from the original data, not the port.

## Native edit-text drawing

- `RenderEditText` scales glyphs by `glyphScale` = post-transform font height / 48:
  screen units per texel of the 48-point atlas. `GetScaledGlyph` grows the UVs by half a
  texel per side, but the quad grows by a fixed 1.0 unit (`glyph.width + 1.0f`), so at
  the PS2 dialog's 0.22–0.34 units per texel a small glyph is stretched noticeably.
- A stroke is four black copies at (±1, ±1) × `strokeWeight` × `glyphScale`, with alpha
  `strokeStrength` × the text alpha, drawn before the glyph. Layout adds
  `swf_textStrokeSizeGlyphSpacer` (1.5) × weight × `glyphScale` to each advance.
  `swf_textStrokeSize` defaults to 1.65; the dialog's scripts set 1.75 for the body and
  options and 2.0 for the title through `_stroke*` properties. A drop shadow is one black
  copy offset by 2 × `glyphScale`.
- The PS2 tag in `RenderEditText` hands a glyph to `ps2::ui::fonts::FindPrerenderedGlyph`
  when the text has no drop shadow and its matrix neither rotates nor shears. On a match,
  `DrawPrerenderedGlyph` draws the baked outline in the stroke color and then the glyph,
  replacing the four stroke copies and the quad. The pen, advances (stroke spacer
  included), alignment, selection highlight and cursor stay native.

## Native BSWF atlas records

BSWF16 image records interleave **width, atlas X offset, height, atlas Y offset**.
The writer/loader loops over axes; four consecutive integers are not a size pair
followed by an offset pair. The host SWF fixture's seam probe uses `(16,246,16,64)` for a
16×16 bitmap at (246,64). A wrong tuple can still render plausible pixels because
native size factors cancel, while never crossing the intended page boundary.
Check semantic dimensions/offsets in host readers and require actual page-load
counters plus seam pixels on EE; a visually familiar letter alone missed this error.

## Cooked script program (2026-11-18)

Production no longer compiles scripts. `make script-cook-retail` runs id's own compiler on the
host (`src/tools/script_cook`, CMake target `script_cook`) and writes `doom_main.d3sp`
(format: `src/ps2/game/script_image_format.h`); `idProgram::Startup` on the PS2 loads it
(`src/ps2/game/script_image.cpp`). Findings and rules:

- **Two program modes.** `Script_Program.h` defines `ID_SCRIPT_IMAGE` on the PS2 unless
  `ID_SCRIPT_COMPILER` is given. Image mode has slim same-named classes: an 8-byte `idVarDef`
  (value, storage, type index), an 8-byte `statement_t` whose operands are 16-bit def indices
  that convert to `idVarDef *` (so the interpreter's code is unchanged), a `function_t` whose
  name and argument sizes point into the image, and an `idTypeDef` without lists. Compiler mode
  keeps id's structures; the host cook, the script probe, the game test images (whose fixtures
  compile scripts at run time, map scripts and syntax-error cases included) and the
  `SCRIPT_CHECK=1` production variant build it. Every object of one image must agree on the mode:
  the Makefile passes `-DID_SCRIPT_COMPILER` to each test-image group.
- **What the image keeps.** The statements, the defs they name, and every def a namespace or
  object scope can reach by name (functions, `$entity` globals, `GAME_FPS`, object fields and
  methods), with their names sorted for a binary search and the scopes they walk out of.
  `GetDef`, `FindFunction` and `FindType` keep id's depth rules exactly, including a global
  found from inside an object. Locals, parameters, temporaries, immediates and their names are
  gone. Function types are shared by signature: 2,886 became 275, beside 73 object and 11
  field types. String constants are packed to their length, so the retail globals shrink from
  206,536 to 43,220 bytes; jump,
  argument-size and virtual-function immediates, namespaces and object types' own defs get no
  global bytes. Source lines and file names are a debug-only section release never reads.
- **The compiler retypes defs after use.** `program.returnDef` ends with the last call's return
  type (void in retail), and temporaries become `pointer` or a field's type. The interpreter
  reads the final types, so the image records them; storage must come from the allocation
  (the return def is a 12-byte vector), never from the final type.
- **The host compile must match the EE's bit for bit.** Pointer-sized script types are a fixed
  4 bytes (`SCRIPT_POINTER_SIZE`), and `idVarDef::SetObject`'s null store is 4 bytes in the cook.
  `idToken::NumberValue` builds fractions from `0.1` in double; the EE build's
  `-fsingle-precision-constant` makes that a float, which GCC rounds toward zero for the R5900
  (0x3DCCCCCC, so script `0.5` is 0x3EFFFFFF on the PS2). The constant is spelled as that exact
  hex float, so clang (no such flag) parses identically. Before that, one float immediate of
  1,260 differed. `make test-script-image` checks the whole image: the `SCRIPT_CHECK=1`
  production variant compiles at boot as production used to and logs the size and FNV-1a of the
  image the cook's writer makes of its compile, which must equal the host file's. Float folds in
  `OptimizeOpcode` use the host's rounding; the retail program has none that differ.
- **Every host cooks the same image.** MSVC builds the cook since 2026-11-18: idlib's host
  branch spells `ID_FORCE_INLINE`, `NO_RETURN`, `_alloca`, `NODEFAULT` and the compiler barrier
  for it, and `idHashTable::GetSpread`'s non-GNU twin finally declares `numItems` (no compiler
  had built it). The writer's output order never depends on pointers (its pointer-keyed maps are
  lookups, both sorts are total), and a CRLF checkout cooks the same bytes. CI holds the three
  hosts to one image of the authored fixtures (`src/tools/script_cook/tests`); that fixture's
  folds round to nearest, so its image is no EE reference.
- **Events.** The cook has no game classes. `src/tools/script_cook/events.txt` (name, format,
  return type, whether `idThread` responds) comes from the debug-only `ps2_scriptEvents`
  command through `src/tools/scripts/script_events.py`. The loader resolves each event the image
  uses with `idEventDef::FindEvent` and fails at boot, by name, when its format, return type or
  thread response differs: regenerate the table after changing an `idEventDef`.
- **Map scripts.** BFG's `doom_main.script` includes every retail map's script, and no
  `maps/*.script` exists in the containers. Image-mode `idWorldspawn::Spawn` fails by name if a
  map script appears; `reloadScript`, `script` and `disasmScript` are not registered.
- **Savegames.** The program checksum is the image's own; `Restore` checks global indexes and
  rejects compiled map files. `CalculateChecksum`'s 1.9 MB statement copy is gone.


## Retail map game data (2026-11-27)

M3.1 loaded mars_city1's game data on the PS2 as `idGameLocal::LoadMap` does (`ps2_mapdata`, debug;
ledgers in [memory-budget.md](memory-budget.md), "Retail map game data").

- **The text `.map`'s geometry CRC.** `idMapFile::GetGeometryCRC` XORs the bits of every brush
  plane and patch vertex as parsed, with each material name. The PS2 got 0x8876776c; the retail
  `.bcm` and `.aas48` carry 0x8b89b51c (the `.bcm` after its big-endian model count and an empty
  map name, the `.aas48` as a decimal after its `DewmAAS "1.07"` line). A host reimplementation of
  id's `idToken::NumberValue` gives 0x8b89b51c with the double 0.1 and 0x8876776c with the float
  0.1 the Token.cpp tag spells (0x3DCCCCCC), so the conversion is the whole difference. With a
  mismatch `LoadCollisionModelFile` falls back to a text `.cm`, then to the brushes and writes the
  result, and the AAS is "out of date".
- **The cooked entities (D3ME v1).** Header (magic `D3ME`, version, geometry CRC, entity and pair
  counts, string bytes, the FNV-1a of the rest), then a pair count per entity, the pairs as two
  string offsets, and a block of NUL-terminated strings stored once. Keys keep their spelling and
  repeated keys stay in file order, with trailing whitespace stripped as `idMapEntity::Parse` does;
  `ParseCooked` sets them in order, so a repeated key keeps its first spelling and takes the last
  value, as the text parse does. id's worldspawn post-processing (`removeEntities`,
  `overrideMaterial`) still runs after it. mars_city1: 2,026 entities, 16,334 pairs, 250,624 bytes,
  loaded in 0.15 to 0.38 s against 12 to 52 s for the text, to the same ledger.
- **Materials parse with their stages.** The collision load parses the 558 materials its surfaces
  name (contents and surface flags). Their stage images were fatal, since the image manager served
  only the console and UI catalog images (and none at all headless); they are now game images.
  Cinematic stages (`videomap`) still fail when they load.
- **The AAS** is id's text format (`idAASFileLocal::Load`, the lexer): 2.2 s warm, 3.3 s cold.
  Cooked since 2026-11-28 (below).
- **The `.bcm` streamed (2026-11-28).** `LoadCollisionModelFile` opened the generated file with
  `OpenFileReadMemory`, which reads a container entry whole (5,378,192 bytes of `TAG_TEMP`) before
  `LoadBinaryModelFromFile` reads it four bytes at a time from start to end. On the PS2 it opens a
  `ps2::system::fs::OpenStreamed` file instead (`src/ps2/system/streamed_file.h`): a read-only
  `idFile` over `ReadFileRange` with a 32 KiB window, which a read of a window or more bypasses.
  It reads, seeks and tells; anything else that reads a large file once in order can use it.
- **The cooked AAS (D3AS v1, 2026-11-28).** `make map-cook-retail` also cooks each `<map>.aasN` into
  `<map>.aasN.d3as` (`src/tools/assets/aas_cook.cpp`, layout in `src/ps2/game/aas_format.h`). The
  header (magic `D3AS`, version, geometry CRC, the FNV-1a of the rest, then thirteen counts and the
  string bytes) is followed by the settings, the strings, the special reachabilities' pairs, the
  tables in the layouts of idAASFileLocal's own lists (planes as idPlane's a, b, c, d with d the
  negated distance, `aasFace_t`, `aasNode_t`, `aasPortal_t`, `aasCluster_t`; `AASFile.cpp` asserts
  each), the areas' text fields with their reachability counts, and the reachabilities last.
  `idAASFileLocal::LoadCooked` streams the tables into the lists, checks every reference the game
  follows (`CheckTables`: areas into the face index, faces into the edge index and planes, edges
  into the vertices, the tree, portals and clusters; entry 0 of each table is a dummy retail files
  leave unset, such as face 0's 983,984,304 edges), then builds each reachability from its record
  and prepends it to its area's list as `ParseReachabilities` does, and checks the checksum last.
  `FinishAreas` still computes the areas' bounds and centres on the EE.
- **What the cook keeps of the text parse.** Each field narrows as id's does (a face's plane number
  to 16 bits, a reachability's travel time to 16: 70000 becomes 4464), settings the file leaves out
  keep the ctor's defaults, a repeated key in a special reachability stays in order for `idDict::Set`,
  and the portals' `maxAreaTravelTime`, which the text parse leaves unset, is 0. Numbers are read to
  the nearest float, as id's PC parse in doubles did; the EE's lexer is off in the last bit. The
  cook refuses what id's parser would read another way (a leading zero, which `idLexer` reads as
  octal, exponents) and settings keys it does not know, and checks its output with the target's
  validator before writing it.
- **Checked against the text on the target.** The debug `ps2_verifyAAS MAP` loads each cooked AAS
  and id's text parse of its source (`LoadText`, kept in test images and debug builds) and compares
  every table through `idAASFile`'s getters, reachability lists and reversed lists included.
  mars_city1's `aas48`: no integer differs, 1,601 floats differ in their last bits (the largest by
  0.000305), and the cooked load takes 319 ms against 2,132.
- **`idStrPool::FreeString` was quadratic.** Freeing a pooled string whose last user goes walked
  the pool's whole hash table and index chain (`idHashIndex::RemoveIndex` renumbers every index
  above it) and shifted the pool list. `idDict` keys and values are pooled, so deleting mars_city1's
  `idMapFile` (16,334 pairs) took 3.85 s of the 4.1 s the map's game data took to free. Since
  2026-11-28 (the `StrPool.h` tag) the pool's last string takes the freed slot and only its hash
  entry moves: 52 ms. Nothing reads the pool by index but its sizes (its listing code is commented
  out), and its strings are unique, so neither the list's nor a chain's order matters. The core
  gate's `idlib/string-pool-free-order` frees 300 strings in a scrambled order in both case modes
  and finds every remaining one after each 16 frees.
- **`idReachability` had no virtual destructor.** `~idAASFileLocal` and `DeleteReachabilities`
  delete every reachability through the base, so deleting a special one was undefined and leaked
  its `idDict`. The PS2 gives the base a virtual destructor (2026-11-28): 4 bytes more each,
  +44,156 bytes for mars_city1's 11,039 (`TAG_AAS` 1,163,916).

## The map's spawn (2026-11-28)

M3.2's survey (`ps2_mapspawn`, debug) found, in the order the spawn reaches them:
- **Collision preloads.** `idGameLocal::LoadMap` calls `collisionModelManager->Preload` with the full
  map name, which reads `maps/game/<map>.preload` and loads every `PRELOAD_COLLISION` model it lists:
  183 `.bcmodel`s for mars_city1, 3.8 MB. (The PS2 preloads none since 2026-12-03: "Weapon view
  models and collision models on first use".)
- **Sounds.** The map's sound shaders load their samples at spawn; with `s_noSound` the PS2 makes
  each the default sample (`ps2/audio/sound_backend.cpp`), sharing one static square wave.
- **Window GUIs.** `CacheDictionaryMedia` loads every `gui`/`guiN` key's GUI through
  `idUserInterfaceLocal::InitFromFile`, which reads it from `uiManager`'s binary parser when the
  map's `generated/guis/<map>.bgui` was preloaded (`uiManager->Preload`, from
  `renderSystem->Preload`), and from text otherwise; retail ships only the `.bgui`. id keeps the
  tokens until the next map's preload, and the GUIs until a level load purges them. The
  windows' device context (`uiManager->Init`) and every window register fonts: `an`, `micro` and the
  default for mars_city1, none of them in the cooked UI profile. They are logical fonts on the PS2
  (`idFont( name, logical_t )`, `font_backend.cpp`): every metric 0, nothing drawn.
- **Static vertex caches.** `idDeclModelDef::Parse` loads md5 meshes, whose static vertices and
  indexes go to `vertexCache.AllocStaticVertex`/`Index`. The PS2 hands out id's handles (static bit
  set) for bytes it never stores, and `FreeStaticData` resets the counters.
- **md5 animations** load whole and eagerly: `idDeclModelDef::ParseAnim` loads each model's anims
  as its declaration parses (`idAnimManager::GetAnim`), each file read whole into `TAG_TEMP` first
  (1.48 MB for the largest seen). Since 2026-11-29 the PS2 reads only their headers there (below).

## Binary models without silhouette data (2026-11-29)

A binary model's surfaces (`idRenderModelStatic::LoadBinaryModel`, and `idRenderModelMD5`'s mesh
deform infos) carry silhouette indexes, duplicate-vertex pairs and silhouette edges, which only the
stencil shadow volumes read (the shadow jobs, `tr_frontend_addmodels.cpp`, none compiled on the PS2).
The PS2 loaders seek past them and leave their counts zero (tagged). Tangent derivation reads the
duplicate vertices, but only at load from source (`R_CleanupTriangles`, `R_BuildDeformInfo`), and
binary surfaces arrive derived; the text paths keep id's data. md5 meshes hand the static vertex
cache a null shadow buffer instead of building one: the PS2's static set stores nothing.

## md5 animation frames on first use (2026-11-29)

A `.bMD5anim` is a big-endian header (magic, an 8-byte timestamp, frame count, rate, length, joint
and component counts), the per-frame bounds (big-endian, 24 bytes each), the joints (a name, parent,
bits and first component), the base frame (28 bytes each), the frames' floats (little-endian, one pad
float more than the count says) and the movement delta (three little-endian floats). Over the 380
animations in mars_city1's container the frames are 14.43 MB and the bounds 1.35 MB of 16.74 MB;
the joints and base frame 0.88 MB.

- `idMD5Anim::LoadBinaryHeader` reads what `LoadBinary` reads but the bounds, the frames and the
  delta, through an 8 KB streamed window (`OpenStreamed( name, windowBytes )`): 417 reads for the
  380 files and 2.99 MB read (a host count), against 388 reads and 7.79 MB with 32 KB windows and 16.74 MB whole. It checks the counts against the file's length, so a
  malformed file falls back to id's path and its refusal.
- `UseFrames` is called by `GetOrigin`, `GetOriginRotation` (each after its base-frame-only early
  return), `GetBounds`, `GetInterpolatedFrame` and `GetSingleFrame` (after theirs: a static anim and
  frame 0, the default pose, never load). The first use reads the bounds and the frames, with the
  delta after them, by two `ReadFileRange` calls straight into the lists; the delta alone is read
  when `TotalMovementDelta` is asked first (AI script events).
- Every loaded anim sits in one list, newest use first; a load unloads from the oldest end while the
  frames would pass `ps2_animCache` KB. Methods are const and read the frames only within their call,
  so unloading between calls is safe; `Free` unloads first.
- A text load (`parser.LoadFile`) keeps its frames resident, outside the cache.
- `ps2_mapspawn MAP N verifyanims` (debug) holds each anim's header, bounds, frames and delta to
  `LoadBinary`'s whole read of the same file, byte for byte. It must run before the map's container
  is unmounted: after `UnloadMapResources` 366 of mars_city1's 414 files are no longer readable, and
  the headers stay in `animationLib` until a level load flushes them.

## Window GUIs paged by distance (2026-11-29)

An `idUserInterfaceLocal` is its state dict, a few flags and strings, and `desktop`, the window tree
(`idWindow`, `idSimpleWindow`, their `idWinVar`s, scripts, expressions and events): mars_city1's 96
GUIs (69 sources, 24 interactive) are 4,469,984 bytes in 49,183 allocations, and the dicts and the
objects are a small part. Game code reaches a GUI only through `idUserInterface` (`SetState*`,
`GetState*`, `StateChanged`, `HandleNamedEvent`, `Trigger`, `Activate`, `HandleEvent`, `Redraw`, the
saves); scripts through the entity's events (`setGuiParm`, `guiNamedEvent`). So the PS2 frees the
tree and keeps the object (tagged in `UserInterface.cpp`):
- `PageOut` deletes the windows and remembers their interactivity; `StateChanged` keeps `interactive`
  right without them (the dict's `noninteractive` still wins). If a window script ran since the tree
  was built (`HandleEvent`, `HandleNamedEvent`, `Activate`, `Trigger`, a draw, a restore), it first
  keeps the windows' `WriteToSaveGame` image, which saves every window variable, transition and
  timeline (35 % of the tree's bytes for mars_city1's).
- `PageIn` runs `InitFromFile` on the source again (the map's `.bgui` tokens stay loaded until the
  next map's preload), puts back the dict the game left (parsing writes window defaults into it),
  reads the windows' image if there is one, and calls `StateChanged`. Every method that needs the
  windows pages in first; the state methods never do. `InitFromFile` (a reload, a purge's reuse)
  drops what was paged out.
- `ps2_mapspawn MAP N guis` (debug) pages every GUI out and in both ways and compares the GUI's whole
  save image before and after: 96 of 96 identical, rebuilt and restored.
- `ps2/game/gui_residency.cpp` decides, after the entities think each game frame. Hops are counted
  from the player's area over every portal, open or closed; an entity's hops are the fewest over the
  areas its bounds touch (a level-sized one counts as near; `BoundsInAreas` asserts below 10,000
  units). mars_city1's `info_player_start` lies outside every area, so a player box there stands in.
- Building a GUI's windows cost 30 to 100 ms of EE in PCSX2 (69 sources, 1.89 s). Most of it is the
  parse itself (`ParseRegEntry` and the expressions under it); a quarter was `SaveExpressionParseState`,
  which copied all 4,096 `registerIsTemporary` flags into a new 4 KB block around every child window's
  parse. A window reads only its own registers' flags and its count does not change while a child
  parses, so the PS2 saves those alone (tagged in `Window.cpp`): 1.35 s for the 69.
  The flags themselves are bits on the PS2 (`IsTemporaryRegister`/`SetTemporaryRegister` in
  `Window.h`): 512 bytes of BSS against 4,096, and mars_city1's GUIs parse to the same sizes and save
  images, with the same heap at every checkpoint.

## Dicts sized to their pairs (2026-11-29)

An `idDict` is a list of key/value pool pointers and an `idHashIndex` over the keys. id gave every
dict 128 heads (512 bytes, allocated with the first pair), and `idMapEntity` asked for 64; the list
and the hash's index grow 16 entries at a time. mars_city1 holds 4,376 dicts with pairs after the
spawn (memory-budget reference, "Hash, list and pool sizing"). On the PS2 (tagged in `Dict.h`,
`Dict.cpp`):
- A dict starts with 8 heads, and `AppendHashed` (every path that adds a pair: `Set`, `Copy`,
  `SetDefaults`) doubles them and hashes every pair again once there are more than two pairs a
  head, up to id's 128. `operator=` and `TransferKeyValues` copy the hash as it is, so a copy starts
  at the source's size.
- `idHashIndex::Clear` sets the new size but leaves `hashMask` until the first `Add` allocates, and
  `GenerateKey` masks with it. A rebuild after `Clear` must give `Add` the unmasked `idStr::IHash`
  (`Add` and `First` mask again with the current size); keys from `GenerateKey` there would land in
  the wrong head.
- `Condense` sizes the list and the index to the pairs. It runs where a dict stops growing: each
  cooked map entity after its pairs (`idMapFile::ParseCooked`), each map entity's spawn args after its
  spawn (`SpawnMapEntities`), and each entity definition after its inherited keys
  (`idDeclEntityDef::Parse`). A later `Set` grows them again as before.
- `idSmokeParticles` holds 2,048 smokes instead of 10,000 (tagged in `SmokeParticles.h`): a full pool
  drops new particles with `EmitSmoke`'s warning.

## Collision trees collapsed (2026-11-29)

- **id splits every collision node wider than `MIN_NODE_SIZE` (64 units) whatever it holds**
  (`CM_FindSplitter` forces nothing below `MAX_NODE_POLYGONS` and stops only on size), so a large
  model gets a node or two a polygon: `mc_outside.lwo` had 25,863 nodes and 20,192 polygon references
  for 2,327 polygons. A polygon or brush is linked at the node closest to the root whose children all
  hold it, and a trace tests the polygons at every node it visits; so moving a subtree's distinct
  items into its root tests a superset. `CollapseTree` (tagged in `CollisionModel_load.cpp`) does
  that for every model file's tree as it loads (`LoadBinaryModel`), stamping with negative
  `checkcount`s (traces stamp with `checkCount`, which grows from 0) and resetting them to 0 after.
- **id's results depend on the order polygons are tested in**, so no tree change is bit-exact:
  - an edge shared by two polygons is tested once a trace, by the first polygon that reaches it
    (`checkcount`), and a contents test returns the first contents it is stuck in;
  - a rotation walks the tree along straight chords and prunes a node when the rotation's fraction
    is below the segment's (`TraceThroughAxialBSPTree_r`, mixed units), and its step count is inverted
    (`CIRCLE_APPROXIMATION_LENGTH / d` in `TraceThroughModel`), so it walks one chord from start to end.
  `ps2_mapspawn ... verifycollision` measured mars_city1's 93 model files with id's trees and then
  collapsed: translations 1 of 37,200 differ (0.00002 units, no hit gained or lost; 669 exact ties pick
  another contact), contents 70 of 9,300 (none between empty and not), rotations 21 of 4,650 (5 gain or
  lose a hit). Rebuilding a one-leaf tree with only its references' order reversed produced
  differences too (a first run of the check, before trees with nothing to collapse were left alone).

## Collision per-trace state apart from the models (2026-11-29)

- A model vertex's and edge's `checkcount`, `side` and `sideSet` are per-trace state: a trace stamps
  what it touches with `checkCount` (which grows from 0 and restarts at a map change) and caches
  sidedness only for that trace. On the PS2 they live in `idCollisionModelManagerLocal::vertexTraceCaches`
  and `edgeTraceCaches`, indexed by element; id's code reaches them through `CM_VERTEX_TRACE( model, v )`
  and `CM_EDGE_TRACE( model, e )` (the element itself on the PC), in translate, rotate, contents and
  debug drawing (tagged). `Translation`, `Rotation`, `ContentsTrm` and `DrawModel` grow the arrays to the
  model's `maxVertices`/`maxEdges` before a trace; `Clear` frees them with the map.
- Edges index vertices in 16 bits: the binary loader refuses a model past 65,535 vertices or an edge
  whose vertex is out of range (edge 0, the dummy, is 0, 0 even in a model without vertices), and
  `GetVertex` stops a conversion at 65,535. The binary writer writes id's layout with zeros for the state.
- `ps2_mapspawn ... collisionhash` (`run_mapspawn.py --collision-hash`) hashes every model's answers to
  fixed tests; a material counts by name and a polygon feature (`modelFeature` holds the polygon's
  address) by its offset in its model's polygon block, so two builds compare model for model.


## Static models folded into the world (2026-11-30)

- **Which entities fold.** The world cook marks a merged entity record folded (D3WD v6,
  `kEntityFolded`) when its model merged whole into the areas, no other entity's value names it (any
  key, word by word; an inline model's `model` key naming its own entity does not count), no string in
  the map's script names it (`$name` already keeps it out of the merge, `"name"` keeps it from folding),
  and its keys are only `classname`, `name`, `model`, `origin`, `rotation`, `angle`, `_color`,
  `shaderparmN`, `skin`, `solid`, `type` (the editor's patch kind, never read) and the shadow flags
  (`assets::MarkFoldedEntities`). mars_city1: 328 of 330 whole merges (the other two have GUIs).
- **What the game does instead of spawning.** `idGameLocal::SpawnMapEntities` (tagged) asks
  `ps2::game::statics::Fold` first, after `InhibitEntitySpawn`: it builds the spawn args
  `SpawnEntityDef` would (the map's pairs over the class's), refuses any that `idStaticEntity` would
  spawn otherwise (another `spawnclass`, `inline` or the world's `inlineAllStatics`, `hide`, a `not_`
  key, `clipmodel`, `mins`/`maxs`/`size`), then makes the clip model `InitDefaultPhysics` would
  (`noclipmodel`, the `model` key through `idClipModel::CheckModel`), places it as
  `ParseSpawnArgsToRenderEntity` does (`origin`, then `rotation` or a yaw of `angle`), links it to
  `gameLocal.world` with id 0 and gives it `CONTENTS_SOLID`; an entity that is not solid gets none (its
  contents would be 0, which no query returns). `CacheDictionaryMedia` is skipped, so nothing loads
  its render model. The clip models are freed at the top of `MapClear`, before the clip sectors go,
  and `InitFromSaveGame` folds again from the map file after restoring the objects (a save holds no
  folded entity; saves are not built yet, M3.6).
- **Why the world entity is safe.** A hit on a folded model reports `ENTITYNUM_WORLD` with id 0,
  where a static entity's reported its own number with id 0. Every special case of the world in the
  game reads the same for a static entity: neither has mass (`idPhysics_Monster`'s impulse to a floor
  entity, `RadiusPush`), takes damage (`KillBox`, `RadiusDamage`), is pushable (`idPush`), or binds.
  AI obstacle avoidance looks only at trace models. Folded models link at the same point of the spawn
  as the entities' did, so each clip sector lists them in the same order. One path differs: the
  player's `SlideMove` tries a push (`ClipTranslationalPush`) against any blocker but the world, which
  moves nothing for a static entity but re-traces from the contact and keeps that trace; against a
  folded model the player slides as against a world brush, which can differ by the clip epsilon. The
  map's spawn has no player yet (M3.2), so `cliphash` does not cover it.
- **What this means for new code.** A folded entity does not exist: `gameLocal.FindEntity` does not
  find its name, and its spawn args, render entity and model are gone. Anything that comes to name
  one (a script, a target, a GUI command) must be in the data the cook reads, or the cook must refuse
  the fold; re-cook the world after changing the map's entities or script.
- `ps2_mapspawn ... cliphash` (`run_mapspawn.py --clip-hash`, with `--no-fold` for
  `ps2_foldStatics 0`) hashes `gameLocal.clip`'s answers around every folded entity, after the spawn
  and after the frames; it counts a hit's entity by its map name, a folded one's as the world's, and
  an entity spawned without a name by its class, since its name holds its entity number and folding
  shifts those.

## The map file freed after the spawn (2026-11-30)

- id's game keeps `gameLocal.mapFile`, the parsed map (every entity's dict), until the next map's
  `LoadMap` or the game's shutdown, though only the spawn and level editing read it. The PS2 frees it
  at the end of each load (tagged in `Game_local.cpp`): in `InitFromNewMap` after `MapPopulate`, and in
  `InitFromSaveGame` after the folded entities relink from it. mars_city1: 0.46 MB during play, 0.70 MB
  between `MapShutdown` and the next map's `LoadMap` (memory-budget reference, "The map file freed
  after the spawn").
- Who reads it later, and how they get it: `LoadMap` parses it again for any map, the same one
  included (its `sameMap` reuse needs a kept file; the cooked `.d3me` takes 168 ms), which a save of the
  current map or a checkpoint reload goes through. `GetLevelMap` parses it again already: the map
  editing console commands (`popLight`, `clearLights`, `saveSelected`, `saveMoveables`,
  `saveRagdolls`, `saveLights`, `saveParticles`), registered in debug builds only, and `idGameEdit`'s
  `Map*` functions, which only id's editor called. The `died` session command only opens the shell.
- `gameLocal.mapFile` is null during play: new code reads the map's entities through `GetLevelMap`
  (a parse each time) or keeps what it needs at the spawn, as `ps2::game::guis::BeginSpawn` copies the
  player start's origin.

## Common's map change in production (2026-12-02)

- `map MAP` takes id's path: `StartNewGame` walks the offline session to `LOADING`, and
  `FrameProduction` (`common_production.cpp`), which pumps the session as id's frame does, reaches
  `ExecuteMapChange` in the same frame; `LoadingFinished` makes the session `INGAME`. A session that
  leaves the game (`disconnect` calls `QuitMatch`) reaches `LeaveGame` the next frame: `Stop`
  (`UnloadMap`, which on the PS2 also frees the render world's map and clears the section) and
  `CreateMainMenu`'s level-load bracket, which purges what the map parsed, without the shell. Game
  frames run one per Common frame with the usercmd generator's command, and `ProcessGameReturn`
  handles the game's session commands.
- Tagged in `ExecuteMapChange`: the wipe captures and draws nothing, the PS2's loading screen opens
  where id loaded its loading GUI (below), the preload manifest is not read (only `uiManager->Preload`'s
  window GUI tokens load first: the manifest names what folded statics and other sections use), a
  map with `maps/<map>.section0.d3me` selects section 0 before the render world loads, the pause
  menu is not created and the autosave does not run.
- **The EE's 256 KiB main stack against id's frames.** `idMaterial::Parse` kept its parse state
  (`mtrParsingData_t`, about 110 KB) on the stack, and a material parsed under an entity's spawn went
  past the stack's bottom (264 KB deep; `heap::CheckStack` stopped the next frame). The state is a heap
  block for the parse on the PS2. Other large frames remain: `idStr::snPrintf` 32 KB, `idStr::Format`,
  `idFile::Printf` and `VPrintf` 16 KB, every `idClip` query, `TouchTriggers` and `RadiusDamage` 16 KB
  (`clipModelList[MAX_GENTITIES]`), `idCommonLocal::VPrintf` 12 KB. A frame's size is in its prologue
  (`addiu sp,sp,-N`, with a register subtract after it past 32 KB); `ps2_memory`'s `STACK` line gives
  the deepest so far. Three map changes reach 66 KB.
- **`DeclByIndex( type, i, false )` allocates** the declaration's object for every decl it is asked
  for, parsed or not: `idUserInterfaceManagerLocal::EndLevelLoad`'s walk of every material for a
  global GUI made 9,000 `idMaterial` objects (2.5 MB). The PS2's `AllocatedDeclByIndex` returns the
  object only if it exists; use it to walk a type. `idDeclLocal::Purge` also skips declarations never
  parsed, which id turned into default objects.
- id's level purge leaves shells: a purged declaration keeps its object (made default), a purged model
  its `idRenderModel`, an image its `idImage`, and lists their capacity. Leaving mars_city1 keeps
  1.84 MB above the boot ledger, the same on every later cycle.
- id kept the map's AAS file until the next `Init` of a map with another name or CRC, and unused md5
  animations until the next spawn's `FlushUnusedAnims`. `MapShutdown` frees the AAS on the PS2 (a
  tagged `idAAS::Shutdown`; every section of a map shares its name and CRC), and production's level
  purge flushes the animations after the decls' purge drops their references.
- The player in production: no HUD or PDA handler until their movies are admitted (as the fixture's
  player), no screen pre-capture in `FullscreenFXManager::Initialize`, and `CalcFov` takes the 4:3
  picture's aspect (`system::video::kDisplayAspect`) instead of the renderer's size, which a headless
  game does not have. id guards most `hud` calls; `HideRespawnHudMessage` needed one.
- `idRenderModelManagerLocal::EndLevelLoad` built static vertex and index buffers, with each
  surface's shadow vertexes, for every loaded model; the PS2's static cache keeps no bytes and nothing
  compiled reads the handles, so the loop is tagged out (0.5 MB of `TAG_TEMP` that stayed).
- **The loading screen** (`ui/loading_screen.cpp`): the map's loading picture from its container
  (`guis/assets/loadscreens/<map>`), cooked by the map cook to `maps/<map>.loadscreen.gstx` and
  admitted by its own tables (`PalettedImage::Open` validates them whole), letterboxed into id's
  640x480 virtual screen with a bar under it. A map load runs inside the Common frame that asked for
  it, where `UpdateScreen` coalesces redraws into the frame's present; while the screen is open it
  presents instead, at most every 100 ms, as a redraw (no frame log mark, no screen advance). The bar
  is `ps2/load_progress.h`'s fraction: Common sets the stages (begin, render world, game data), the
  spawn loop counts its entities, the end of the spawn starts the player stage, and the 100 settling
  frames, which call no load pacifier, count themselves and ask for a redraw. Each stage holds a fixed
  share measured from mars_city1's first section (PCSX2, debug, visible: begin 0.16 s, world 0.59,
  game 1.77, spawn 5.39, player 0.91, settle 1.41 of 10.2). The end logs each stage's time
  (`[D3BFG] LOADSCREEN map=`), in headless packages too, which only time the load.
- `game->IsInGame()` turns true during the settling frames: the display profile then switched to the
  in-game one under the loading screen (a GS restart). The load keeps the front end's until the
  screen closes.

## The menu's New Game on the game's data (2026-12-03)

- **Catalog materials that the game's data also declares.** A menu package used to run on the
  authored data, where every UI material the cooked catalog names is implicit: `SetDefaultText`
  gives it the catalog's one constant stage (`ps2::ui::MaterialText`). With the retail containers
  mounted, some of those names are file declarations too: retail `guis.mtr`'s `guiSolid` is
  `colored`, whose registers are not constant, and the 2D path stopped on "native UI requires one
  constant material stage". `idMaterial::Parse` now loads the catalog's text in place of the file's
  for those names (tagged). Headless packages have no catalog and parse the file's.
- **id's purge and the 2D path.** `idDeclManagerLocal::BeginLevelLoad` purges every declaration
  whose `parsedOutsideLevelLoad` is false, and only implicit declarations made outside a level load
  set it: every file-declared material the menu drew is unparsed after a map load. id's backend
  parses a material it is about to draw (`EnsureNotPurged` in `tr_backend_draw.cpp`, as `Font.cpp`
  does for glyph materials); the PS2's `MaterialProfile` (`ui/draw.cpp`), which every 2D draw goes
  through, does the same, so the reopened menu parses them again on its first frame.
- **The shell's map command is queued last.** `idMenuHandler_Shell::StartGame` appends `map MAP N`
  to Common's command buffer, after every command already there: a boot config or a HostFs batch
  that queues lines behind the key that starts a game runs them first.
- **The intros.** Difficulty's choice calls `ShowDoomIntro` (or `ShowROEIntro`, `ShowLEIntro`),
  which loads the `doomIntro` movie, types its text over a cinematic and calls `StartGame` when it
  ends. The PS2 admits neither: each starts its game at once (tagged), and `showingIntro` stays
  false.
- **The front end around a map** (`presentation.cpp`, `ui/movie.cpp`, `image_backend.cpp`): the
  loading screen's start releases the menu (`UnloadScreen`: the shell and its handler's widgets, the
  dialog manager's movie) and the pages of every retail image but the console's charset
  (`ReleaseRetailImages`; the materials keep their `idImage`s, purged). Leaving the map, the PS2's
  `CreateMainMenu` calls `ReturnToFrontEnd` after its level-load bracket, so the menu's implicit
  materials are made outside a load as at boot: the released pages load again (in every visible
  package, since a resource screen opened later draws them too), then a menu the load closed opens
  on the root screen, the offline session's user still signed in (at boot too since 2026-12-07: the
  PS2 has no start screen). The
  fonts stay registered throughout, and the English dictionary the menu opened stays for the game
  (read on demand since 2026-12-03, below).

## The English dictionary on demand (2026-12-03)

The menu loaded id's whole `idLangDict` (9,097 keys, 563,876 bytes of text) into 1,051,732 bytes:
925,708 of `BLOCKALLOC` (its `idDynamicBlockAlloc` pools of keys and values), 72,776 of key-value
list and 53,248 of hash, kept for the game's `#str_` strings. The PS2 now cooks it at staging into
`retail/english.uilg` (`ui_language.py`, layout in `ps2/ui/language_format.h`) and reads it through
`ps2/ui/language.h`: a 72,784-byte hash index and an 8-page cache of 8 KB stay resident (`STRING`,
138,320 bytes), 913,412 bytes less. `idLocalization::GetString`/`FindString` and
`idStrId::Set`/`GetKey`/`GetLocalizedString` are tagged in `LangDict.cpp` to use it.

- **Who looks strings up, and when.** Every frame: the SWF render path resolves each edit text
  (`SWF_Render.cpp`), and text bound to a variable or an `idStrId` script value comes back from the
  dictionary each frame. At a map load: `idEntity::FixupLocalizedStrings` (every spawnArg value
  starting `#str_`), the window GUIs' parse (`RegExp.cpp` localizes every string register; a page-in
  parses again), the PDA declarations' parse. On events: a weapon's name, the HUD's location and
  cursor text, key names, dialogs. Text already English is no key: every key starts with `#`, so
  other text reads nothing.
- **Measured** (mars_city1's menu session, `ps2_memory`'s `[D3BFG] LANGUAGE` line): the menu asked
  2,148 times for 30 distinct strings over its screens, the map load 1,070 times for 367 (the
  section's GUIs alone name 527 keys of the map's .bgui over 31 of the 4 KB pages), leaving and the
  reopened menu 676 more. A trace of the record reads, replayed for other caches:

  | Cache | Menu | Map load | Leave and reopen |
  | --- | --- | --- | --- |
  | 8 x 4 KB (32 KB) | 10 | 86 | 17 |
  | 8 x 8 KB (64 KB), chosen | 9 | 60 | 15 |
  | 8 x 16 KB (128 KB) | 7 | 39 | 10 |
  | 16 x 16 KB (256 KB) | 7 | 18 | 6 |

  Four slots of any size thrash on the menu's labels alone (300 to 600 reads). A console read costs
  about 12 ms from the HDD and 33 ms from USB (`aio.h` notes), so the load's 60 add roughly 0.7 to
  2 s there; PCSX2's load time did not move (13.07 s against 12.99). The load's keys are scattered
  through the file's order: grouping each map's GUI and entity keys at the cook would make its
  reads a few, should a console load show them.
- **Pointer lifetime.** A returned string points into a cached page and stays valid until eight
  other pages have been read. id's callers copy it at once (into an `idStr`, `va`, a dict); a
  redirection's value is the most recently used page, so the lookup it starts cannot evict it.
- **Validation.** Opening reads the file once in 64 KB chunks: header, index (sorted, every
  record inside its page), every page's records (a `#` key of printable ASCII, NUL-terminated
  strings, zero padding, each record named by exactly one entry with its key's hash) and the file's
  FNV-1a against the movie profile, in every build. Page reads later trust it; a failed read is
  fatal.

## Weapon view models and collision models on first use (2026-12-03)

M3.4 needed memory, and two of id's caches held models the map's opening never uses (memory-budget
reference, same title: 1.33 MB). Both now load with their first user, a synchronous file read in
play ([TODO.md](../TODO.md), "Reads in play", lists them for the background loader).

- **No collision model is preloaded.** id loads every model of the map's `.preload` manifest in
  `idCollisionModelManagerLocal::Preload`, and `idGameLocal::CacheDictionaryMedia` calls `LoadModel`
  for each `model*` key of every dict it caches (map entities, entityDefs as they parse),
  `idTarget_SetModel::Spawn` for its `newmodel` and `idWeapon::CacheWeapon` for the brass's trace
  model. On the PS2 all four are tagged out (`preLoad_Collision` too): a model file's `.bcmodel`
  loads when a clip model first names it (`idClipModel::CheckModel`, `LoadModel`, `TrmFromModel`),
  during the spawn for the entities that have one and in play for projectiles, brass, gibs, debris
  and dropped items. The section cook's `.preload` manifests of 2026-12-02 went too (`edf4b0b` has
  their closure), and `ps2_mapdata`'s collision step loads the map's own models alone.
- **A weapon's view and world models wait for its selection.** `idPlayer::Init` calls `CacheWeapon`
  for every `def_weapon*` of `player.def` (15 weapons), whose entityDef's parse caches its media:
  `model_view` and `model_world` name modelDefs (`viewmodel_shotgun`), whose parse loads an md5
  mesh and every animation's header. `CacheDictionaryMedia` skips those two keys on the PS2 (only
  weapon defs carry them, and only `idWeapon` reads them); `idWeapon::GetWeaponDef` parses them when
  the player selects the weapon, as id's code already did for a weapon nothing cached. The held
  weapon's loads at the spawn (the fists' in mars_city1, where weapons are disabled).
- **Still cached:** each weapon def's other media (its pickup mesh, `w_*.lwo`, its projectile defs,
  particles, materials and GUI), through the player's `CacheWeapon` of all 15.
- New code that needs a collision model or a weapon's models must load them through these paths
  (`LoadModel`, `SetModel`), never assume a preload put them there.

## Code no retail data reaches (2026-12-04)

A survey of the linked release ELF (its calls, address constructions and data words as a graph, with
the code each function alone keeps alive) found code that production links but no retail data or
caller reaches. What left, and how the PS2 answers the data that would have reached it:

- **The old GUI's widget and arcade windows.** No `.gui` or `.bgui` in any retail container names
  `editDef`, `choiceDef`, `sliderDef`, `bindDef`, `listDef`, `fieldDef`, `renderDef`, `gameSSDDef`,
  `gameBearShootDef` or `gameBustOutDef` (mars_city1's GUIs alone hold 4,348 `windowDef`s); the arcade
  cabinets draw ordinary windows. `idWindow::Parse` makes each of those tokens a fatal error naming
  the GUI. `AllocListGUI`/`FreeListGUI` had no caller. 11 units left the campaign (`config/
  source_inventory.json`'s `unused_by_retail_data`).
- **md3 and liquid models.** No retail data names one (idLiquid's use of its model is commented out
  in id's code): `GetModel` treats both extensions as unknown types, a warning and a default model.
- **Editor calls.** `idGameEdit` keeps the six methods the game calls (`ParseSpawnArgsTo*`,
  `ANIM_GetAnimFromEntityDef`, `ANIM_GetLength`, `ANIM_CreateAnimFrame`); the AF editor, selection,
  entity, player and map-editing calls are compiled out with their interface entries. Nothing
  evaluates a curve's second derivative (`idCurve*::GetCurrentSecondDerivative`, virtual, so kept by
  every curve's vtable).
- **Event dispatch.** id's generated `Callbacks.cpp` has a case for each of 510 argument signatures
  (37 KB of `idClass::ProcessEventArgPtr`); the 535 events use 23 of them, and calls without arguments. `src/ps2/game/event_callbacks.inc`
  lists those, generated by `script_events.py` with `events.txt`, and `idEvent::Init` stops on an
  event whose signature it lacks (2.3 KB of code now).
- **Text formats and binary caches.** The retail containers hold no text `.md5mesh`, `.md5anim`,
  `.lwo`, `.ase`, `.ma`, `.cm` or `.proc`, only their binary versions. On the PS2 a text md5 mesh
  loads as a default model and a text animation is refused, both with a warning (the parsers are
  compiled out); the static models' converters behind the already-stubbed ASE/LWO/MA parsers are
  gone. Production (`PS2_D3BFG_TESTS` 0) parses no text `.proc` (a map without a cooked world or a
  `.bproc` fails as a missing `.proc` did), no text `.cm`, builds no collision from map brushes (a
  map without its binary collision file is a fatal error) and writes no binary cache: no
  `.bproc`, `.bmd5mesh`, `.blwo`, `.bMD5anim`, `.bcm` or `.bcmodel` lands in the package. A model
  file without its `.bcmodel` is still converted from its render model, in memory. The test images
  keep id's paths: the authored headless and graybox maps are text `.map`, `.proc` and brushes.
- **newlib's `scanf` and integer `printf`.** id's vector, angle, matrix and GUI value parsers used
  `sscanf`; on the PS2 they use `ps2::ScanFloats` (`ps2/scan_floats.h`), which converts as `%f` does
  (`strtod`, then `float`) and stops at the first field that fails. `asctime` (the log file's
  header) and `ctime` (the parser's `__DATE__`/`__TIME__`) linked newlib's integer `sprintf`; the
  header has no date on the PS2 and the builtins format `localtime_r`'s fields with `snPrintf`.
  newlib's own asserts (in its float conversion) reach `FatalError` through the port's
  `__assert_func` instead of `fiprintf`. Still linked: the stream `vfprintf` (the log sink's
  `vprintf`, and libcdvd's `printf` through libcglue's clock read at boot) and the integer `scanf`
  newlib's time zone parsing needs for `mktime`, which the SDK's `stat` reaches.

## The player's view (2026-12-04)

M3.4's first step: the screen draws what the game draws, not the world viewer's camera.

- **The path.** `Present` (`ps2/system/presentation.cpp`), once the loading screen has closed, calls
  `game->Draw( GetLocalClientNum() )` while a game map is loaded and the viewer has no view and no
  world of its own: `idGameLocal::Draw` → `idPlayerView::RenderPlayerView` → `SingleView`, whose fx
  manager's `Process` renders the scene (`RenderScene` → `scene::RenderView`), then id's
  `ScreenFade` draws over it through the 2D path. A redraw between Common frames draws the last game
  frame's pose. `ps2_world view` takes the screen until `ps2_world off`. The frame log's pose is the
  drawn view's (`scene::Stats` keeps the last view's eye, forward axis and fields of view).
- **What `PlayerView.cpp` leaves out** (tagged): the portal sky view, which rendered the sky
  entity's view and captured it into `_currentRender` (the world pass draws the cooked sky box),
  and the fullscreen effects' drawing (helltime, warp, enviro suit, double vision, influence,
  bloom), each a capture of the frame; their trigger states still advance. The constructor's
  pre-capture was tagged out with M3.3. With no HUD handler (M3.4's HUD step) `SingleView` returns
  after the world: the screen effects after it waited for it (only the armor pulse draws, since VX2).
- **Cinematics are views too.** `CalculateRenderView` takes a camera's origin, axis and field of view
  while `gameLocal.GetCamera()` is set. mars_city1 starts its arrival cinematic at the spawn
  (`startcamera1`): `marscity_cinematic_cam_2`, an `idCameraAnim` playing `window_camera.md5camera`
  (965 frames at 24 fps, 40 s, its first 672 frames one pose) offset by its `origin` less its
  `old_origin` (8, -192, 0), at a 67.38-degree field of view (53.13 by 41.11 on the 4:3 picture).
  When it ends it triggers the hangar cinematic and teleports the player (`fredteleport3`). BFG has
  no cinematic skip. The view fades in from black over about two seconds.
- **The check.** `test-map-retail`'s console session captures that camera's view after the fade,
  unlit and lit by its lightmaps alone, and holds both to `world_reference.py`'s rasterization of the
  section's cooked world from the pose and field of view the `PLAYERVIEW` line logs (`--fov-y`): the
  game's view math (CalcFov on the 4:3 picture, the camera's offset, `RenderScene`) against the
  viewer's. Both match at 100 % in NTSC and PAL. Textured, the camera's whole view is the hangar
  window, black from the viewer at the same eye too.
- **Memory.** A drawn view streams its areas' packets and textures into EE copies (1.5 MiB and
  2 MiB budgets): at the camera's pose 1.98 MB of `TAG_RENDER` in 121 allocations, so the debug map
  holds 24.41 MB at `test-map-retail`'s `maploaded` (22.43 MB undrawn), 3.2 MB of heap gap left.

## The pad's user commands (2026-12-04)

M3.4's input step: the player moves with the pad through id's own usercmd generator.

- **id's generator, built.** `neo/framework/UsercmdGen.cpp` replaces `ps2/input/usercmd_stub.cpp` in
  production and the game test images (the core images keep the stub and its `input/` checks). It
  polls three device calls a frame, as on the PC: `Sys_PollMouseInputEvents` (none on the PS2),
  `Sys_PollKeyboardInputEvents` and `Sys_PollJoystickInputEvents`. Production's are in
  `ps2/input/devices.cpp`; the game test images' (`tests/smoketests/no_input_devices.cpp`) report
  nothing. The menus and the console still take the pad's and keyboard's queued key events; the
  generator reads the devices apart from them, as id's PC layer does.
- **The pad's joystick events** (`pad::ReadJoystick`): every button changed since the generator's
  last read, as id's `J_ACTION1` to `J_ACTION10` (cross, circle, square, triangle, L1, R1, L3, R3,
  start, select: the `K_JOY` keys the pad already posted) and `J_DPAD_*`; L2 and R2 as the trigger
  axes (0 or 32767: id's generator turns an axis past `joy_triggerThreshold` into `K_JOY_TRIGGER1`
  and 2); and the four stick axes every read (deflection × 32767 / 127, y downwards as on the pad
  and id's PC layer). id's `JoystickMove2` moves from the left stick and turns from the right one
  with its dead zone and curve; the stick keys the pad posts for the menus are not involved.
- **The keyboard's key changes** (`keyboard::ReadKeys`): each engine key whose held state changed
  since the last read; a tap shorter than the keyboard's polling interval is missed.
- **Bindings.** The PS2 runs no desktop `default.cfg`, and the offline profile runs no
  `ExecConfig`: boot queues id's console layout (`joy_360_0.cfg` and `joy_righty.cfg` from the
  retail data, the PS3's, whose JOY numbering the pad uses) and the PC's movement and weapon keys as
  `bind` commands (`ps2::input::DefaultBindings`), before `d3bfg.cfg`, which may rebind them.
- **Timing** (tagged in `BuildCurrentUsercmd`). id timed a command's turning by
  `Sys_Milliseconds()` between polls. Production builds one command per game frame and advances the
  game one frame per Common frame whatever it took, so a command's turning is the game frame's
  milliseconds (`FRAME_TO_MSEC`: 16.7 NTSC, 20 PAL, where `com_engineHz` is 50). Turning follows the
  simulation, and a scripted pad gives the same angles every run: 30 frames of full right stick turn
  exactly 120 degrees NTSC and 144 PAL (`joy_yawSpeed` 240).
- **Inhibition** (`RunGameFrame`): `InhibitUsercmd( INHIBIT_SESSION, console->Active() ||
  game->InhibitControls() )`, as id's frame. Production opens the console at boot; the map change
  closes it.
- **Cvars.** `in_useJoystick` defaults to 1 on the PS2 (the menus run as the PS3, platform 1, so its
  prompts do not change); `in_joystickRumble` is read-only 0.
- **Checking it.** `ps2_pad input LX LY RX RY BUTTONS FRAMES` stands in for the pad (the same key
  events and joystick events), and `ps2_usercmd` logs the last command and the player it drove.
  `test-map-retail` waits out mars_city1's cinematics (5,500 game frames; the player gets control at
  (-3632, -3416), facing the start room's wall, dark until R3 bakes the lights the hangar cinematic
  switches on) and checks nine controls (production.md).
- **Size.** The generator adds 16,080 bytes to debug's loaded image and 18,128 to release's.
- **The walk** (M3.4's gate). The first door inside section 0 is the office's, `tim_func_door_180`
  (the cut door `kitchen_door1` waits for S8). The room around the player start is Sarge's office:
  walking west toward the door fires `trigger_relay_38`, Sarge's briefing (`sargecam` to `sargecam7`,
  `sargecin_cam1` to `7`, 841 frames at 24 a second), which teleports the player to `sargetele`
  (-3824, -3240) facing south and, through `sentrytrig`, arms the door's checkpoint
  (`trigger_once_40`). From there a half turn, a short strafe to the doorway's middle and a walk
  north take the player through. Turns by full stick are whole game frames (4 degrees NTSC, 4.8 PAL),
  so a route's headings drift a few degrees; leave doorways their width. Since M3.5 the door draws
  where the game holds it (below, "Rigid entities drawn by the game").

## The player's HUD (2026-12-05)

M3.4's HUD step: id's `idMenuHandler_HUD` opens the retail `hud.bswf` and draws it over the player's
view, through the same admission as the shell.

- **The cook.** `config/ui_retail.json` roots the HUD beside the shell and the dialog (its atlas,
  `generated/swf/hud.tga`, and its three fonts come with it; the screen's 31 single-player paths are
  path contracts). The movie profile `retail/movies.uim` is version 2: an eight-word header, then
  four words for each of three movies, the HUD index 2 (`ps2::ui::kHudMovie`). Every visible game
  package stages the movies (`stage_retail_ui.stage_movies`), since its player has a HUD; headless
  packages have no catalog and the player none (`ps2::ui::HudAvailable`, tagged in `idPlayer`).
- **The preflight.** The HUD's 272 actions seek by label (`GoToLabel`, which neither earlier movie
  used): admitted with a terminated, nonempty label, and in assertion builds the interpreter checks
  the seek as it does `gotoAndPlay` (an ancestor's seek refused, the label one of the target's
  frames). Its blend modes are normal and add, and its 8 masks stay within the 2D path's.
- **Opening and callbacks** (`ps2/ui/hud.cpp`, reached through `menu.cpp`'s seams).
  `idMenuHandler::Initialize("hud")` opens the movie; `ActivateMenu` pins `updateMenuDisplay` and
  `activateMenus` and starts the timeline; the HUD screen installs `toggleNewNotification` on the
  handler's first update, and the first draw pins it. `idMenuHandler::Cleanup` lets go of them
  before the movie is deleted (`ReleaseMenuMovie`, tagged).
- **Execution scope.** id's game code drives the HUD through its screen's methods from the player's
  thinking and from `DrawHUD`; `idGameLocal::RunFrame` and `Draw` open the HUD's scope
  (`ps2::ui::HudScope`, tagged), so its frames and scripts run under the same budgets and identity
  checks as the menus'. The player spawns outside both, and the activation opens its own.
- **Time and drawing.** The timeline starts and advances on `gameLocal.time`: a redraw between game
  frames advances nothing, and the HUD stands still while the game does. `idMenuHandler::Update`'s
  drawing half (tagged) advances and draws it inside the player's view, after the world; `g_showHud
  0` hides it, as on the PC.
- **Images.** A visible map load releases every retail image the front end loaded. The HUD's
  materials and fonts keep their images, so the HUD loads its own again as it opens
  (`renderer::RestoreRetailImage`): its atlas, the prompt art under `guis/assets/hud/`, and its fonts'
  atlases and glyph sets. A material parsed again reloads its image itself and clears its released
  mark.
- **Left out by name.** `SingleView`'s screen blobs, tunnel vision and BFG vision are tagged out: none of
  them draws on PC BFG either (2026-12-15, PORT_STATUS "The armor pulse (VX2)"). The armor pulse draws, its
  image in the UI catalog. A sprite's material override that is
  not a UI image is left out in `idSWFSpriteInstance::SetMaterial` (logged once per name, `SWF material
  left out`) and the sprite keeps its own art: the objectives' screenshots, which the retail data
  does not have (`maps/game/mars_city1/textures/
  objective2` is a default material; id's debug build would assert on it as the PS2's did).
- **Art** (2026-12-05). The weapons' `hudIcon` images of the base game are catalog images, so the
  pickup and weapon-change animations draw them (the chainsaw's, soul cube's and grabber's are not in
  its data and stay left out). Every text size the HUD draws in mars_city1 has a glyph set: BankGothic
  at 0.25 (strokes 0 and 2) and 0.2292 (stroke 2: id asks for 1.5), Arial Narrow at 0.2083, each at
  NTSC's and PAL's heights. A size without one logs `UI glyph size ... prerendered=no` and draws from
  the font's atlas.
- **Memory of the movie** (2026-12-05, debug): 437 KB once loaded (158 KB of it the 4,381 sprite
  commands, a 36-byte bitstream each), 540 KB more once activated (sprite instances 144 bytes and a
  108-byte script object each, text instances 564). The multiplayer sprites account for 151 KB of it,
  measured by a temporary build that never placed them and freed the 67 entries only they reach.
- **A smaller HUD** (2026-12-06). Both levers measured above are in:
  - *The cook leaves the multiplayer instances out.* `config/ui_retail.json`'s `strip_instances`
    names `_top/mp_info`, `_bottom/hitInfo`, `_bottom/mpWeapons`, `_left/mpChat` (two sprites by that
    name), `_center/connectionMsg` and `_center/respawnMessage` (the respawn message is multiplayer on
    the PS2, tagged in `idPlayer`). `ui_swf.strip_instances` drops every command on each one's depth in
    its parent (placements, moves, removal; the depth must hold that character alone) and turns the
    dictionary entries only they reached into null entries: 67 entries, 418 commands, 13,916 bytes of
    the 235,195-byte file. It runs before the inventory reads the movie, so the manifest, the staged
    movie and the atlas placements all see the stripped HUD: the atlas loses their art (52,096 to 35,520
    bytes decoded). id's `idMenuScreen_HUD` looks each one up and checks for null already.
  - *Sprite commands are offsets* (`SWF_Sprites.h`/`.cpp`, `SWF_SpriteInstance.cpp`, tagged): a
    command is its tag (8 bits) and its offset into `commandBuffer` (24 bits), its length running to
    the next command's offset (`CommandLength`); `RunTo` builds the bitstream on the stack. The
    movie preflight requires each sprite's buffer below 2^24 bytes. Parsing a source SWF's sprites is
    a fatal error on the PS2 (never reached: the PS2 loads only cooked BSWFs). This applies to every
    movie, the shell and the dialog included.
  - At `maploaded` (debug, section 0): `SWF` 680,605 bytes requested in 2,238 allocations (977,060 in
    2,805), 25,819,824 in all (332 KB less with the smaller atlas pages), the heap's gap 1.76 MB (1.42).
- **Memory** (debug, mars_city1's section 0 at `maploaded`): 1.40 MB more requested (976 KB `SWF`, the
  movie's dictionary and instances; 205 KB `RENDER`, the image pages; 140 KB `STRING`), 3,001
  allocations; the heap's gap is 1.76 MB (3.21). After leaving, 352 KB more stays than before: the
  fonts, image pages and the dictionary's index stay warm, as after the menu. Production's loaded
  image grows by 10,752 bytes (debug).

## Rigid entities drawn by the game (2026-12-05)

M3.5's first two steps. The world cook places each rigid entity the merge leaves (doors, movers,
lights and items with models, `func_static`s kept for a bind, a target or the script) whole in the
area holding its origin, in surfaces of its own, and its D3WD record marks it drawn with its rest
pose and surface range (`kEntityDrawn`). The game now draws those records where it holds them.
- **Binding** (`world::BindEntity`, `world_map.cpp`, tagged in `idGameLocal::RegisterEntity` and
  `UnregisterEntity`). Each registered entity looks its name up among the drawn records (sorted by
  name, a binary search); the cooked world keeps a table of 4,096 entity numbers
  (`MAX_GENTITIES`, a `static_assert`) holding each one's record. The first bind makes the game own
  them: no area draws a drawn record's batches from then on, so a record whose entity never spawned,
  was removed or hides draws nothing. Without a game (the world viewer's own map, `test-world-retail`)
  they still draw at rest with their areas.
- **Drawing** (`scene.cpp`, `world.cpp`). A view entity in view (a non-empty scissor) whose game
  entity is bound draws its record when its model is the record's (`BoundRecord`: a second render
  entity of the same game entity, or a changed model, does not). Within 0.01 units and 1e-4 of its
  rest pose it draws with the areas' batches, in their texture order. Away from it, its batches draw
  after the areas', with the transform from the rest pose (rest axis transposed times the axis now,
  and the origin's offset) times the view-projection; so do its material passes, after each phase's
  area passes. `DisplayList::SetViewProjection` starts the pending batch, waits for it (`FLUSHE`) and
  unpacks the four matrix rows over the frame constants'; the windows and the double buffer carry on.
  Only a moved entity costs a switch, and the pass switches back once. The entity's area's packets
  are planned even when the area itself does not draw (an entity seen through another area).
- **What stays at rest.** The baked vertex lighting moves with the surface. Since 2026-12-06 a drawn
  record's surfaces have no CPU mirror and no area-model surface, so the render world's traces and
  decals miss them (they found a closed door where the game had opened it).
- **Portals and sound.** idDoor's `FindPortal` and `SetPortalState` already run on the cooked portals
  (`InitFromCookedMap` builds id's `doublePortals`); the sound world walks them as before. The gate's
  sound walk from the player start to the corridor is `s_doorDistanceAdd` longer while the office's
  door is closed than once it opens.
- **Logging.** Each player-view capture logs `[D3BFG] RIGID capture= drawn= records=` (the last
  pass's records) and a `RIGIDPOSE` line for each moved one (its 4x3 transform). The map gate's
  references (`world_reference.load_cooked_triangles(rigid=...)`) leave out the records the view did
  not draw and move the moved ones.
- **Memory.** One `TAG_RENDER` block at the first bind: 11,040 bytes for section 0's 28 drawn records
  (the entity-number table is 8 KB of it).
- **Moveables and items** (2026-12-06). The world cook reads the containers' `def/*.def` and places
  every entity whose class spawns an `idMoveable`, `idBarrel`, `idExplodingBarrel`, `idItem`,
  `idItemPowerup`, `idObjective`, `idVideoCDItem`, `idPDAItem`, `idMoveableItem` or
  `idMoveablePDAItem` with its class's keys under its own (model, skin, shader parms through
  `inherit`), as `SpawnEntityDef` gives them. mars_city1: 119 (all but the hidden `player_pda`),
  17,220 triangles. Their records hold the class's model, which is the spawned render entity's, so
  they bind and draw like the doors; physics settles them at spawn (foam cups 3.4 units, a trashcan
  8.75), so they draw moved. A picked-up item's entity is removed and its record draws no more.
- **The heap's reserve** (2026-12-06). Within their budgets (1.5 MiB of packets, 2 MiB of textures)
  the streamed copies took the debug heap's last bytes in the textured views, and the capture's
  80 KB strip could not allocate. Copies now leave `kStreamHeapReserveBytes` (256 KB) of
  `heap::LargeHeadroom` (the tiers' gap and the large tier's free blocks, constant time): a texture
  copy or a read-ahead that would cut into it first frees the copies no pass keeps, then is refused (a
  texture draws its VRAM fallback). A planned area's packets ignore it: geometry has no fallback.
- **Not yet.** Entities the game spawns in play (a dropped weapon, a thrown item) have no record and
  draw nothing, nor do md5 models (characters, animated props, AF bodies): both need models drawn
  at run time (R3).
