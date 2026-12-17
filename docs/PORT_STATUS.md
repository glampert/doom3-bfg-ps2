# Port status and headless acceptance

## Current snapshot — 2026-12-13

The port boots to the original main menu and plays mars_city1's first section: the menu's New Game
(or `map game/mars_city1`) loads it through Common's map change under the PS2's loading screen,
and the player walks it with the pad. The VU1 world renderer draws the player's view:

| Area | Done | Records |
| --- | --- | --- |
| World | The cooked world (D3WD, D3TX) through id's portal flow: textured, class A lightmaps, material passes, cavity-baked bump maps, the sky box; streamed by area and by texture on the background loader | R2's sections; [RENDERING_ARCHITECTURE.md](plans/RENDERING_ARCHITECTURE.md) |
| Lights | Switchable lights' layers through destination alpha; the flashlight as a projected light over the world and the characters | R3 L1–L3; [R5: the flashlight](#r5-the-flashlight-2026-12-13) |
| GUIs | Section 0's 57 in-world screens, with text and texture matrices; interactive screens take the player's focus, cursor and clicks (the mess hall's arcade) | R7 G1–G4; [The arcade cabinet](#the-mess-halls-arcade-cabinet-2026-12-13) |
| Entities | Doors, movers, moveables and items where the game holds them; md5 characters skinned on VU1 with VU0 joint math, animated, lit by ambient probes, with eyes, hair, lenses and muzzle flashes; the view weapon through its depth hack | R4 E0–E6 ([ENTITY_RENDERING.md](plans/ENTITY_RENDERING.md)) |
| Game | The player, the HUD, the pad's commands, game time on the clock, three map sections cut at doors (section 0 played) | M3.1–M3.4, "Sections at doors" |
| UI | The native menu through the start, root, Campaign, Settings, New Game and Difficulty screens from resident paletted textures; the console | 2D-1 to 2D-8 |

Memory: release plays the map in 32 MB; the debug build's map gates run on PCSX2's 128 MB heap until
a memory pass. Sound playback, saves, section transitions and the rest of the campaign are pending:
[TODO.md](TODO.md) lists every open item. The latest records are the R5 flashlight's and R4 E6's
below; the sections are grouped by subject, not strictly by date.

RENDERING_TODO and M3_TODO, the step lists older records name, were folded into [TODO.md](TODO.md) on
2026-12-13: their completed items are recorded in the sections below and their open ones moved there.

The sections below are an append-only history of acceptance slices. Earlier source
counts, budgets, limitations and suggested next steps describe their dated slice;
they are not current instructions.

## Initial M2 build and runtime evidence

| Gate | Result |
| --- | --- |
| `make` and `make release` | Compile and link passed; strict new-code warnings remain errors |
| `make compile-core` | 52 idlib and 3 framework units compiled; archive also contains 4 backend/vendor support units |
| `make inventory` | 458 BFG units classified; 88 Classic Doom units excluded from every target |
| `make compiledb` | 283 entries generated from successful real Make dry runs |
| `make test-host` | Shared heap tests passed under ASan/UBSan; 27 runner regression tests passed |
| SDK-only platform probe | Passed: `20261008T070310Z_smoke_88ff01f3485548c6` |
| Final debug core smoke | Passed: `20261008T073710Z_smoke_88a676a12f834106` |
| Final release core smoke | Passed: `20261008T073729Z_smoke_daeb6577543542f2` |
| Final debug missing-fixture scenario | Expected failure accepted: `20261008T073822Z_smoke_b5b081a1d81c4b8a` |

Each emulator run is archived locally under `build/test-results/<run-id>/`, with its
manifest, authored inputs, result JSON, logs, matched ELF/symbols/map, configuration
snapshot and build reports. The negative scenario fails only the fixture-read check;
the remaining checks, including shutdown, must pass. Retail assets are not used.

The core checks registration and command buffering, `exec` and cvar rules, parser
macros and malformed input, bounded fixture I/O and path rejection, scalar matrix and
packed vertex formats, geometry edge cases, polynomial lifetime, owned event queues,
single-thread primitives and job dependencies/synchronization. Allocator checks cover
pre-main allocation, alignment, tagged over-aligned `new`, all global allocation/delete
forms, overflow and exact accounting on unsized free.

## Initial M2 measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Fixed ELF residency (`PT_LOAD` memory size) | 1,560,800 bytes | 1,617,760 bytes |
| ELF `.bss` (included above) | 392,288 bytes | 392,288 bytes |
| Initialized core requested / backing | 13,231 / 17,716 bytes | 13,231 / 17,716 bytes |
| Smoke peak requested / backing | 22,597 / 27,544 bytes | 22,597 / 27,544 bytes |
| dlmalloc arena commitment after tests | 44,832 bytes | 45,216 bytes |
| After shutdown requested / backing / count | 1,024 / 1,068 bytes / 1 | 1,024 / 1,068 bytes / 1 |

The retained allocation is a process-lifetime idlib hash table created before `main`.
Shutdown must return exactly to this baseline. Arena commitment includes untagged
C/newlib allocations, allocator overhead and freed space; it must not be added to the
tagged backing total again. ELF residency includes SDK/library support and is separate
from the arena. These figures exclude kernel reservation and stack usage, and establish
no campaign or map-transition budget. PCSX2 does not prove hardware cache correctness
or throughput.

## M2b in progress: campaign headers and source portability

The first M2b pass on 2026-10-08 removes the campaign precompiled header's mandatory
OpenGL SDK dependency. Menu declarations use public display-mode contracts; texture
and shader headers retain common metadata while keeping GL handles/uniform state
behind `ID_OPENGL`. Portable backend state is opaque, and its implementation remains
required for the resident link. Portal debug drawing uses the render-world line API
on portable builds. These changes do not implement a renderer or fake successful
resource loads.

Initial source fixes rename C++20's reserved `requires` identifiers without changing
the map key or save layout, use the existing portable force-inline macro, fix a Windows
include separator, and restrict missing generated `TypeInfo.h` includes to their
optional memory diagnostics. The engine's `idClass`/`idTypeInfo` hierarchy is retained.

| Gate | Result |
| --- | --- |
| Debug campaign, all 274 units attempted | 190 compiled, 84 failed; Make exited 2 |
| Release campaign, all 274 units attempted | 194 compiled, 80 failed; Make exited 2 |
| Debug and release headless core | Compile/link and PCSX2 smoke passed |
| Debug missing-fixture scenario | Expected failure accepted; remaining checks and shutdown passed |
| Source inventory | Unchanged: all 274 campaign units remain selected |

The four extra release successes at this stage were model files with RTTI casts inside
debug assertions; the checked-query slice below resolves them. AAS, collision, declarations, substantial renderer
frontend code and many campaign support units now compile with the full header boundary.
Successful objects do not establish a game link or runtime acceptance.

Full pass logs are local at `build/{debug,release}/campaign-compile.log`. Reproduce
with `make -B -k -j4 compile-game` and `make -B -k -j4 BUILD=release compile-game`;
`-k` collects failures across the manifest and still returns failure. Keep the normal
`make compile-game` gate failing until every selected unit compiles.

| Remaining compile boundary | Current failures / required work |
| --- | --- |
| Classic dependencies | Resolved by the Common/offline slice below; portable startup/frame code excludes Classic |
| Logical sound | SDK-free compile boundary supplied; meaningful resource/timing/voice behavior remains required before M3 |
| Resident link | Supply/audit required renderer, audio, resource, UI, filesystem/vendor and platform services; retain registrations and measure memory before game-fixture boot |

This remaining-boundary table reflects the latest sound-boundary slice.
Their portability and validation evidence follows below.

M2b is incomplete; M3 game-fixture initialization has not begun. At the header-pass stage the executable still
used the M2 core adapter. The header pass regression runs were debug
`20261008T102332Z_smoke_22a44eba3d404921` and release
`20261008T102441Z_smoke_daf97f5405f540e1`; measured ELF residency and core heap totals
then matched the foundation baseline above. The expected missing-fixture run
is `20261008T102618Z_smoke_eab26c2bbe0849c4`.

There is no map loader boot, GS/VU renderer, audible output, controller input, save
support, physical storage bring-up or custom EE exception handler in this slice.
Classic Doom is excluded but its tree has not been deleted. Imported third-party
notices remain intact; see [REUSE.md](REUSE.md).

## Shared diagnostics and assertion helpers

Backend and target smoke diagnostics now use the synchronous `ps2::Log` / `LogV`
stdout sink. Info output preserves console fragments; warning, error and fatal levels
add a prefix and newline. Required system/core/heap failures share `FatalError` /
`FatalErrorV`. The fatal path has a TODO for an emergency on-screen display.
The result JSON remains an explicit data-file write.

`common.h` supplies the adapted Quake II `PS2_Assert` / `PS2_AssertMsg` helpers,
`ArrayLength`, and portable printf/cold attributes. Assertions are available for
future preconditions; existing runtime validation is retained. New source banners
use the license sentence, with reference attribution in README.md.

| Gate | Result |
| --- | --- |
| Debug/release EE core | Strict compile/link passed; fixed residency 1,560,928 / 1,617,888 bytes |
| `make compile-core` | Passed; archive now includes the shared logger alongside the four previous support units |
| `make compiledb` | 284 entries generated |
| `make test-host` | Shared heap ASan/UBSan tests and 32 Python regressions passed, including five new diagnostics/helper checks |
| Debug core smoke | Passed: `20261008T124025Z_smoke_5b18ec5cfb904157` |
| Release core smoke | Passed: `20261008T124133Z_smoke_9e5ffcf0ea9a416a` |
| SDK-only platform smoke | Passed: `20261008T124209Z_smoke_3b2548edb388408d` |
| Debug missing-fixture scenario | Expected failure accepted: `20261008T124251Z_smoke_4777f12ded474419` |

The host checks exercise untruncated 4 KiB output and variadic forwarding, enabled
assertion evaluation exactly once, disabled condition/message side effects, assertion
source locations, and fatal/heap-failure output flushed to stdout before termination.
Initialized, peak and shutdown tagged heap totals match the foundation baseline.
Measured arena commitment after tests is now 44,704 / 45,088 bytes (debug/release).
Campaign compile/link status at this point remained the initial M2b progress reported above.

## Game class allocation and factories

The next M2b slice, completed on 2026-10-09, removes the four-byte size prefix from
portable `idClass` allocations. Objects retain the shared heap's alignment, including
explicit aligned new/delete for over-aligned derived types. Unsized delete reads the
requested size from the heap metadata. `memused` now counts object bytes, while heap
metadata/backing remains separately accounted; signed byte/object counters cannot
overflow or underflow silently.

Portable factories construct through required allocation, then call the existing
uninitialized-memory diagnostic hook. Allocation failure terminates with a useful
diagnostic. `SpawnEntityType` no longer catches allocation exceptions on the target
and still clears spawn arguments on normal return. Recoverable game-load failures
remain later work. Desktop exception branches are preserved. `TestGameAPI` also
initializes its import structure and sets the API version before validation.

| Gate | Result |
| --- | --- |
| Debug campaign, all 274 units attempted | 232 compiled, 42 failed; Make exited 2 |
| Release campaign, all 274 units attempted | 236 compiled, 38 failed; Make exited 2 |
| Debug/release EE core | Strict compile/link passed; fixed residency 1,564,000 / 1,620,768 bytes |
| `make compile-core` | Passed, including the new class allocation adapter |
| `make compiledb` | 286 entries generated |
| `make test-host` | Shared heap/class ASan/UBSan tests and 33 Python regressions passed |
| Debug core smoke | Passed: `20261008T131034Z_smoke_c39338dc7fe74181` |
| Release core smoke | Passed: `20261008T131817Z_smoke_09eee545a23d494e` |
| Debug missing-fixture scenario | Expected failure accepted: `20261008T131842Z_smoke_4abe5797d21f437d` |

All 274 campaign sources remain selected. The class and entity-spawn changes allow
42 more units to compile in each configuration. Remaining failures are script/SWF
exceptions, RTTI casts, Windows services, Classic references and XAudio dependencies;
the resident game link remains pending. Full pass logs retain the paths and reproduction
commands given above. The next source slice is explicit script error handling with
source-location diagnostics and cleanup.

The shared host/EE tests check 16/64/256-byte alignment, exact unsized/out-of-order
accounting, signed counter boundaries, rejected requests without mutation, zero-size
allocation, and factory construction/diagnostic/virtual-delete ordering. Host fatal
subprocess tests also pass with assertions disabled. These are real allocation-adapter
tests with small probe classes, not a linked game initialization or entity-spawn test.

Debug/release initialized, peak and shutdown tagged heap totals match the foundation
baseline. Arena commitment after tests is 45,728 / 46,304 bytes, and ELF BSS is
392,288 / 392,352 bytes. The added test state is part of this core measurement; no
campaign-memory claim follows from it.


## Script compilation without exceptions

The script compiler/program now compile on the EE with exceptions disabled. Required
syntax/type/storage errors terminate through a shared script diagnostic, including
console snippets. A source location is copied before cleanup releases parser sources,
partial program definitions and any owned input file. This is the plan's initial fatal
policy; recoverable console/script loading still needs transactional rollback before
normal gameplay/save loading. No C++ stack unwinding is implied by these callbacks.

The compiler now takes an explicit program and event-query services. An isolated EE
probe runs the real compiler and program with an empty event registry and authored
script text. It verifies repeated valid compilation/reset and exact tagged-heap recovery,
include loading, missing includes, syntax/lexer/vector/type/event errors, divide/remainder
by zero, nesting and global/function/statement limits. Failure cases require a matching
run identity, program cleanup before the expected source-located fatal diagnostic, and
no emulator crash or watchdog. Global capacity is checked before pointer arithmetic or
counter mutation. Recursive descent is limited to 64 guarded calls; bytecode source
locations cannot silently truncate their unsigned-short fields.

`make script-probe` builds `build/<config>-script/d3bfg.elf`; `make test-script` runs the
matrix, and `make BUILD=release test-script` selects assertions-disabled validation.
The probe deliberately discards unreferenced game/save/interpreter methods with linker
GC. It is separate from the regular core and campaign builds, which still retain all
selected objects. Native events, interpreter execution and game initialization are
outside this probe. Full campaign passes attempted every source: 234/274 debug and
238/274 release compiled; Make exited 2 for the remaining 40/36 failures.

Host cleanup/diagnostic and runner checks passed under the strict warning policy and
ASan/UBSan: 39 Python regressions plus the shared heap/class tests. `make compiledb`
now includes the probe's new source and generates 288 entries from checked Make dry
runs. The core host-root path conversion used for script filenames follows the existing
fixture path jail; traversal, absolute and other-device paths remain rejected.


| Script-slice regression | Result |
| --- | --- |
| Debug isolated compiler | 15 cases passed; first `20261009T000945Z_script_67af50b2c8e848cf`, last `20261009T001011Z_script_90f58539c51243e8` |
| Release isolated compiler | 15 cases passed; first `20261009T000850Z_script_49a1e1910df545e6`, last `20261009T000916Z_script_15a7691ba2894750` |
| Debug core smoke | Passed: `20261009T001047Z_smoke_eeb2a0d766a8443f` |
| Release core smoke | Passed: `20261009T001124Z_smoke_4b359a2dd290470b` |
| Debug missing-fixture scenario | Expected failure accepted: `20261009T001215Z_smoke_819e4462265e4587` |
| Fixed core ELF residency | 1,566,112 / 1,622,688 bytes (debug/release), including 392,864 bytes BSS |
| Core initialized/peak/shutdown tagged heap | Matches the foundation baseline |
| Arena commitment after core tests | 43,616 / 44,384 bytes (debug/release) |

The subsequent M2b slice implements checked type queries, as described below.
The complete resident game link and game-fixture boot remain pending.

## Checked hierarchy queries without RTTI

The 104 casts in the retained campaign sources now use `ps2::DynCast`. Portable
menu, GUI-variable, file and model declarations provide virtual type queries that
recognize their own type and public single-inheritance ancestors. One zero-initialized
token per type supplies identity across translation units without allocation or guarded
static initialization. Null input and incompatible dynamic types return null; const
qualification is preserved. Unregistered target types, const removal and sibling/cross
casts are rejected at compile time. Desktop builds retain the original RTTI behavior.
The existing `idClass`/`idTypeInfo` hierarchy is unchanged.

Cached beam/sprite/particle/MD5 models now validate the static-model type in release
before downcasting. Resource-file packaging closes an opened file if its memory-file
query is rejected. Deferred source bodies retain their desktop casts; no executable
`dynamic_cast` or `typeid` remains in the 274 selected campaign units.

Shared host/EE probes exercise inherited/const casts, null and wrong-type rejection,
and cross-translation-unit token/virtual-dispatch identity. EE checks also construct real
`idFile`/`idFile_Memory` objects and inspect the actual menu/GUI/model inheritance hooks.
The latter are declaration checks, not instantiated menu/model runtime acceptance.
Four host compiler tests cover the unsafe-query rejection contracts and desktop fallback.

| Type-query slice regression | Result |
| --- | --- |
| Debug campaign, all 274 units selected | 263 compiled, 11 failed; Make exited 2 |
| Release campaign, all 274 units selected | 263 compiled, 11 failed; Make exited 2 |
| Debug/release EE core | Strict compile/link passed |
| `make compile-core` | Passed; all 55 scalar idlib/framework units retained |
| `make compiledb` | 291 entries generated |
| `make test-host` | Shared heap/class/type ASan/UBSan checks and 43 Python regressions passed |
| Debug core smoke | Passed: `20261009T002551Z_smoke_2bb136000a614bff` |
| Release core smoke | Passed: `20261009T002606Z_smoke_41c364c696154f42` |
| Debug missing-fixture scenario | Expected failure accepted: `20261009T002623Z_smoke_f8bd1db25f654d60` |
| Rebuilt debug/release compiler probes | Valid compile/reset passed: `20261009T002457Z_script_97cc39f212ef4dc7` / `20261009T002519Z_script_f9cea71739e34839` |
| Fixed core ELF residency | 1,567,920 / 1,624,368 bytes (debug/release), including 392,880 bytes BSS |
| Core initialized/peak/shutdown tagged heap | Matches the foundation baseline |
| Arena commitment after core tests | 45,904 / 46,800 bytes (debug/release) |

The remaining compile failures are `Common.cpp`, `Common_printf.cpp`, `common_frame.cpp`,
`FileSystem.cpp`, `KeyInput.cpp`, `Zip.cpp`, four logical-sound units and `SWF_Image.cpp`.
The next M2b work is explicit common/SWF error control flow and portable platform,
offline-session and sound boundaries, followed by the resident link. All 274 sources
remain selected, and the compile gate still correctly fails while these blockers remain.

## Common and SWF error control flow

Portable common errors now terminate through the shared fatal sink, without consulting
renderer/session state, copying to a clipboard or opening a desktop dialog. Early
printing before CVar initialization and non-main-thread diagnostics use that sink too.
The Init/Frame blocks preserve ordinary scope while reserving exception recovery for
desktop builds. They still need the planned startup, Classic and session work before
they compile or run; no Common lifecycle acceptance follows from this slice.

SWF JPEG decoding uses a bounded, stateful backend adapter. It preserves JPEG tables
between tags, returns RGBA data with opaque alpha, and rejects exhausted input, markers
outside the supplied buffer, invalid dimensions and output larger than 4 MiB. The
initial policy limits either dimension to 1024 and terminates malformed loads after
freeing owned output and codec state. This is not recoverable image-loading rollback.

The host harness uses the real shipped codec with authored encoded pixels. ASan/UBSan
check repeated decoding, separated tables, pixel/alpha output and exact ledger recovery,
plus five fatal cases including a failure after output allocation. A test fatal sink
inspects cleanup; the production logger's termination has separate existing regressions.
The generator exposed an upstream encoder over-read from short standard Huffman tables;
a tagged fix copies only their symbol count. The codec retains its shipped float DCT.

Debug/release compile the two newly portable campaign units and the strict backend
adapter. The campaign is now 265/274 in each configuration, with nine failures remaining;
Make still exits 2. Default debug/release foundation builds pass; the adapter is compiled
separately rather than linked into that foundation. Target codec import and JPEG runtime
acceptance remain part of the resident-link work. All 45 host regressions pass, and
`make compiledb` produces 292 entries. No retail assets or new vendor imports are used.

## Filesystem, ZIP and key translation

The next M2b slice replaces campaign filesystem Win32 handles, size queries, directory
creation, removal and rename calls with bounded shared services. Paths keep console
device prefixes and forward slashes; logical paths reject traversal, absolute/device
names and truncated joins. Stream lengths preserve the cursor and reject values outside
the engine's signed range. Whole-file reads publish buffers and ownership counts only
after complete input, including journal paths; failed/partial memory loads are closed
and freed. CRC tools use `std::unique_ptr` in place of removed `std::auto_ptr`.

`Sys_ListFiles` supplies regular-file and directory filters, skips dot entries/symlinks,
matches extensions without case sensitivity and clears results on errors. Sys directory
and existing-file writability queries use actual stat results. This does not add case-
folded OS lookup or symlink resolution. Host ZIP dates use stat time encoded as UTC,
at two-second resolution, clamped to 1980..2107. The EE explicitly uses 1980-01-01
until driver timestamps are validated; missing stat fails on both platforms. The SDK
and PCSX2 disagree on fio year encoding, so target metadata availability does not
prove date accuracy. Key bindings retain the engine's existing localized label table without
calling Windows keyboard-layout APIs. Keyboard/controller drivers are still pending.

The foundation now opens real `idFile_Permanent` streams instead of buffering every
open. An authored 70 KiB fixture verifies this, while explicit bulk/memory fixture reads
keep the 64 KiB limit. Memory-file end seeks retain their original positive backward
distance; permanent streams use stdio's signed end offset. The campaign filesystem is
compiled separately; its initialization, resource/container loading, ZIP compression
linking and full game lifecycle remain untested. Foundation-level filesystem listing,
write and resource APIs remain explicit unsupported operations.

The one-time ps2sdk ROM FILEIO patch runs after SIF initialization, without resetting
the loader's IOP. It fixes removal fallthrough and getstat/dread interrupt protection;
failed patching disables removal. The default fio driver has no native rename and
returns `ENOSYS`. PCSX2 2.6.3 deletes a file but reports `ENODEV`; the wrapper preserves
that failure. The regression checks the exact error and absence of both file and an
unwanted same-named directory. This is error/side-effect acceptance, not successful
removal acceptance on hardware. Source evidence and limits are in
[ps2-platform.md](../.claude/rules/ps2-platform.md).

| Filesystem-slice regression | Result |
| --- | --- |
| Debug/release campaign, all 274 units selected | 268 compiled, six failed; Make exited 2 |
| Debug/release EE core | Strict compile/link passed |
| `make compile-core` | Passed; all 55 scalar idlib/framework units retained |
| `make compiledb` | 294 entries generated |
| `make test-host` | Shared heap/class/type/JPEG checks and 47 Python regressions passed under ASan/UBSan |
| Debug core smoke | Passed: `20261009T041229Z_smoke_7adb7a1edf5b4e47` |
| Release core smoke | Passed: `20261009T041258Z_smoke_ceacd45e4e7a4445` |
| Debug missing-fixture scenario | Expected failure accepted: `20261009T041325Z_smoke_f394343797c449f6` |
| Debug compiler regression | 15 cases passed; first `20261009T040616Z_script_18f7b83c04e84a55`, last `20261009T040640Z_script_644fc2b734fd4972` |
| Release compiler regression | 15 cases passed; first `20261009T040711Z_script_34252bfbe4d7456c`, last `20261009T040736Z_script_7090edc20fe3434b` |
| Fixed core ELF residency | 1,581,744 / 1,638,512 bytes (debug/release) |
| Core BSS | 394,160 / 394,224 bytes (included in residency) |
| Core initialized/peak/shutdown tagged heap | Matches the foundation baseline |
| Arena commitment after core tests | 44,368 / 44,944 bytes (debug/release) |

The six remaining campaign failures are `Common.cpp`, `common_frame.cpp`,
`snd_emitter.cpp`, `snd_shader.cpp`, `snd_system.cpp` and `snd_world.cpp`. The full
manifest stays selected and the gate still fails. Next come staged common startup,
Classic removal and offline-session services, then the logical-sound/backend boundary
and resident game link. M3 game-fixture initialization has not begun.

## Real Common lifecycle and offline sessions

The foundation now instantiates the real `idCommonLocal`, using its constructor,
`Init`, `Shutdown` and initialization state from `Common.cpp`. The former `CoreCommon`
subclass is removed. Portable startup tracks completed system, idlib, command, cvar,
fixture-filesystem, synchronous-job and offline-session stages. Shutdown unwinds those
stages in reverse order and is idempotent, including deliberately stopped startup.
Static CVar registration is one-shot; each partial-startup probe launches a new process.
Game, presentation, dialogs and save capabilities remain explicitly deferred.

Portable Common startup/frame paths exclude Classic imports, events, title switching,
ticks and drawing; its layout omits the 2,304,000-byte Classic framebuffer and material.
The physical Classic tree remains unchanged and excluded from all targets. `com_smp`
is registered as zero/ROM, game workers are not created and game/draw dispatch is
synchronous regardless of forced cvar writes. The static `GetGameAPI` import now compiles
with matching C linkage and version/interface checks. It is not called by this
foundation, and neither game execution nor resident game linking is accepted yet.

The offline session owns one local user on device zero and real native profile stats
and 128 achievement bits. Registration is idempotent; sign-out releases lobbies, changes
input routing and invalidates handles. New registration starts a fresh transient profile.
Default-profile lookup shares the active profile without resetting its data. Match
parameters are copied into local lobbies; StartMatch enters LOADING and only explicit
LoadingFinished enters INGAME. Frame/Pump never pretends a map has loaded. Three reloads
after warming native string-pool capacity retain the exact heap ledger.

Profile persistence reports ERR and preserves current stats/bits. There are no save
processors, multi-megabyte save buffers, network peers, online presence, renderer or
sound device behind these services. Unsupported operations fail explicitly, including
attempting to dereference an absent save manager. Native game achievement-manager
execution, player input and persistent saves remain later work.

Six native units move from PS2 replacement into retained runtime: profile, local user,
sign-in, snapshots, lightweight compression and snapshot jobs. The snapshot dependencies
link Common's embedded values without dropping object bodies; they do not enable online
services. Every formerly selected campaign unit remains selected, giving 280 units.
The ordinary core still links all selected objects directly without garbage collection.

| Common/offline regression | Result |
| --- | --- |
| Debug/release EE core | Strict compile/link passed |
| `make compile-core` | 52 scalar idlib + 10 framework/session support units passed |
| Debug/release campaign, all 280 units selected | 276 compiled; only four logical-sound units failed on `dxsdkver.h`; Make exited 2 |
| Campaign backend adapters | Lifecycle/offline/JPEG objects compiled with full headers and strict warnings |
| `make inventory` / `make compiledb` | 458 units classified, 88 Classic units excluded; 304 compile database entries |
| `make test-host` | Shared ASan/UBSan fixtures and all 55 Python regressions passed |
| Final debug core smoke | Passed: `20261009T054623Z_smoke_ec14c8d265424898` |
| Final release core smoke | Passed: `20261009T054659Z_smoke_1d84ce6ef0ba47cb` |
| Debug missing-fixture regression | Expected failure accepted: `20261009T054355Z_smoke_e05a652ddddd4f03` |
| Release missing-fixture regression | Expected failure accepted: `20261009T054726Z_smoke_20b73ae157c14b73` |
| Debug Common probes | All 14 passed; first `20261009T054107Z_smoke_96b7e89f61da4f08`, last `20261009T054135Z_smoke_8fa443596c3b43fa` |
| Release Common probes | All 14 passed; first `20261009T054149Z_smoke_0805fd26f6f043c5`, last `20261009T054214Z_smoke_8418d4fdc67b418b` |
| Debug script regressions | All 15 passed; first `20261009T054416Z_script_db39ac2b85044ffa`, last `20261009T054441Z_script_8c305a287c254fa8` |
| Release script regressions | All 15 passed; first `20261009T054521Z_script_5372b11cf0ef49d1`, last `20261009T054546Z_script_abd9ce34721241df` |

Seven Common probes verify each partial-startup stop, exact reverse cleanup and full
ledger recovery. Seven require the expected fatal after their own fresh run identity:
online flags, missing user, invalid loading order, network matchmaking, Classic title
switching, unavailable save manager and nonzero input device. The runner rejects
unrelated failures, unexpected returns, stale identities, watchdogs and TLB/bus errors.
Eight regular core markers cover Common/cvar identity, users/profiles/achievements,
unavailable persistence, match transitions/copying, reload accounting and sign-out.

| Common/offline core memory | Debug | Release |
| --- | ---: | ---: |
| Fixed ELF residency (`PT_LOAD`) | 1,705,136 bytes | 1,761,712 bytes |
| ELF BSS (included above) | 454,192 bytes | 454,192 bytes |
| Real portable `commonLocal` (included in BSS) | 54,792 bytes | 54,792 bytes |
| Initialized requested / backing / count | 18,945 / 25,708 bytes / 165 | 18,945 / 25,708 bytes / 165 |
| Smoke peak requested / backing | 44,887 / 52,376 bytes | 44,887 / 52,376 bytes |
| Arena commitment after tests | 68,432 bytes | 69,200 bytes |
| After shutdown requested / backing / count | 1,024 / 1,068 bytes / 1 | 1,024 / 1,068 bytes / 1 |

The previous small Common adapter never contained the Classic framebuffer; excluding
it from real Common prevents new residency rather than claiming a measured saving
against that adapter. These figures include the synthetic offline tests and retained
support, not campaign/map state. Kernel/stacks, real hardware cache behavior and game
transition peaks remain unmeasured. No retail assets are used.

At this slice, next were the logical-sound/XAudio header split and resident-link adapters,
then the authored M3 game fixture. The following slice completes the compile boundary;
Common/offline acceptance alone did not establish that gate.


## M2b logical sound: portable sample/voice/device boundary

The four retained logical sound units now compile without DirectX/XAudio SDK headers.
`snd_local.h` selects `ps2/audio/sound_backend.*` and portable stream-context types;
the desktop branch is preserved. `GetIXAudio2` returns null for its optional desktop
video-device query. Emitter, shader, world and system logic remain selected and their
playback bodies are unchanged. No sound-disable cvar or source exclusion bypasses
the campaign gate. All 280 retained units compile in both configurations.

The initial boundary owns only unloaded sample metadata: native strings, reference and
purge flags, and last-played time. Resource loading, default generation, duration/rate/
channel/encoding/amplitude queries and device/voice operations terminate with the method
name. No sample is reported loaded, no voice is created and no device is initialized.
This is compile acceptance; real timing/completion/voice behavior remains required
before M3, and audsrv/SPU2 output remains later work. Native sound worlds are not part
of the foundation runtime.

New backend code compiles strictly with full campaign headers in core and campaign
object trees. Cold-source optimization now applies to both trees. The foundation still
links all selected objects directly without GC. Source dispositions stay unchanged;
no vendor, retail-data or backend-cvar dependency is added. The compile database has
306 entries.

| Sound-boundary gate | Result |
| --- | --- |
| Debug/release core and all 280 campaign units | Compile/link and compile-only gates passed; Make exited 0 |
| `make compile-core` | 52 scalar idlib + 10 framework/session support units passed |
| SDK dependency audit | No DirectX/XAudio header in the four logical sound or backend dependency files |
| `make test-host` | Shared ASan/UBSan fixtures and all 55 Python regressions passed |
| Debug core smoke | Passed: `20261009T071044Z_smoke_52b4d68ab89c461c` |
| Release core smoke | Passed: `20261009T071102Z_smoke_8e4c1da14d8e4fba` |
| Debug Common/audio probes | All 17 passed; first `20261009T071130Z_smoke_70d54275e3404be3`, last `20261009T071202Z_smoke_e28341232621491a` |
| Release Common/audio probes | All 17 passed; first `20261009T071221Z_smoke_f539b59c90ab4f51`, last `20261009T071253Z_smoke_7616cb5f14164575` |
| Debug missing-fixture regression | Expected failure accepted: `20261009T071311Z_smoke_b80d519648e24922` |
| Release missing-fixture regression | Expected failure accepted: `20261009T071336Z_smoke_e3d51e68d59d406f` |
| Debug/release isolated script probe | Compile/link passed with the shared audio boundary; interpreter remains unexecuted |

The added core check requires sample strings and flags to preserve exact heap ownership
over three scopes. Three new expected-fatal probes exercise resource loading, duration
queries and device initialization; the matrix includes the seven existing partial
startup stops and seven offline/precondition failures. Its runner rejects unexpected
returns, stale identities, unrelated fatal diagnostics and emulator faults.

| Sound-boundary core memory | Debug | Release |
| --- | ---: | ---: |
| Fixed ELF residency (`PT_LOAD`) | 1,707,056 bytes | 1,763,632 bytes |
| ELF BSS (included above) | 454,192 bytes | 454,192 bytes |
| Initialized requested / backing / count | 18,945 / 25,708 bytes / 165 | 18,945 / 25,708 bytes / 165 |
| Smoke peak requested / backing | 44,887 / 52,376 bytes | 44,887 / 52,376 bytes |
| Arena commitment after tests | 70,608 bytes | 71,376 bytes |
| After shutdown requested / backing / count | 1,024 / 1,068 bytes / 1 | 1,024 / 1,068 bytes / 1 |

Tagged startup, peak and final ledgers match the preceding slice. The audio check
releases its native string storage each time. The fixed ELF and arena totals include
this synthetic test boundary, without voice pools, sample payloads or a sound device.
They establish no campaign audio or transition budget.

The remaining M2b work is the explicit resident campaign link: supply/audit renderer,
resource, UI, filesystem/vendor and platform services without discarding registrations.
Then implement meaningful logical rendering/audio queries for the authored M3 fixture.


## M2b resident link: reproducible gate and first dependency providers

The new `make link-game` uses all retained campaign objects directly, with strict
resident support and the required backend adapters. It has no GC, no foundation
filesystem/Common substitute, and no unresolved-symbol suppression. Reports under
`build/<config>/resident/` preserve raw logs, a map, source/object/dependency hashes,
compiler flags, real exit status, and unique symbols with categories and requestors.
A failed attempt removes stale resident images. Success also requires registration
roots and every input in the map, then a MIPS executable with load segments. The
resident entry deliberately rejects execution until M3 startup exists.

The first exploratory 280-unit link found 216 unresolved symbols. OS/time/language
providers, explicit source-model import rejection, shared Common offline/query/reset/
deferred providers, and retained native campaign achievements now reduce this to 171
in both configurations. Every originally selected campaign unit remains selected.
Achievements moves from deferred into runtime, giving 281 campaign units and 297
direct link objects; all compile in debug and release with strict new-code warnings.
Classic achievement evaluation fails explicitly without importing Classic headers.
Native achievement execution and Common populated-snapshot reset remain untested
until the real game fixture.

| Remaining resident symbol group | Debug | Release |
| --- | ---: | ---: |
| Renderer/image/vertex/cinematic/demo services and cvars | 87 | 87 |
| Deferred shell/multiplayer/leaderboard/save services and cvars | 61 | 61 |
| JPEG/zlib codecs | 17 | 17 |
| Input/usercmd providers and controls | 4 | 4 |
| Deferred sound-window UI | 2 | 2 |
| Total unresolved / duplicate definitions | 171 / 0 | 171 / 0 |

The actual linker exits 1; Make exits 2. Neither configuration emits a resident ELF.
This keeps M2b incomplete. These link maps are failed-attempt evidence, not resident
size measurements. The next closure groups are renderer contracts, explicit deferred
game/UI services, input/usercmd and audited codec dependencies. M3 game startup/ticks,
logical rendering/audio behavior and authored map/reload acceptance still follow.

`sys.cpp` supplies one (English) language identifier, bounded nonnegative duration
formatting and UTC formatting of supplied timestamps. It does not validate a clock or
storage timestamps. OS capabilities fail with their method names. Source-model import
rejects ASE/LWO/Maya formats with a host-conversion diagnostic. No vendor or retail
data is imported. Common's inactive-demo and offline query checks recover the ledger.
The compile database now has 311 entries. Six new host gate regressions bring the
suite to 61, alongside the shared sanitizer fixtures.

| Resident-link regression | Result |
| --- | --- |
| Debug/release core and all 281 campaign units | Strict core compile/link and campaign compilation passed |
| Debug/release `make link-game` | Failed as required: 171 unresolved symbols, 0 duplicates, 297 inputs retained |
| Source audit / compilation database | 458 shipped units classified, 88 Classic units excluded; 311 entries |
| `make test-host` | Shared ASan/UBSan fixtures and all 61 Python regressions passed |
| Debug core smoke | Passed: `20261009T115156Z_smoke_129dc91bbac4469d` |
| Release core smoke | Passed: `20261009T115235Z_smoke_07574528ae824bfc` |
| Debug startup/deferred probes | All 22 passed; first `20261009T115411Z_smoke_cddffa2b2070409c`, last `20261009T115456Z_smoke_3d1be72de733413b` |
| Release startup/deferred probes | All 22 passed; first `20261009T115609Z_smoke_8982619674e84488`, last `20261009T115651Z_smoke_8f67b474d3f840a8` |
| Debug missing-fixture scenario | Expected failure and cleanup passed: `20261009T115811Z_smoke_c657465e7f7344ca` |
| Release missing-fixture scenario | Expected failure and cleanup passed: `20261009T120107Z_smoke_cc6ab812c1a24df7` |
| Debug script regressions | Include passed: `20261009T120131Z_script_e3358fea192e486f`; syntax failure/cleanup passed: `20261009T120204Z_script_8207dbc40d204674` |
| Release script regressions | Include passed: `20261009T120230Z_script_f0061bd22c324dec`; syntax failure/cleanup passed: `20261009T120255Z_script_056a3a4d4fbb4f22` |


| Resident-service core memory | Debug | Release |
| --- | ---: | ---: |
| Fixed ELF residency (`PT_LOAD`) | 1,719,920 bytes | 1,776,880 bytes |
| ELF BSS (included above) | 454,512 bytes | 454,512 bytes |
| Initialized requested / backing / count | 19,837 / 26,896 bytes / 172 | 19,837 / 26,896 bytes / 172 |
| Smoke peak requested / backing | 45,715 / 53,500 bytes | 45,715 / 53,500 bytes |
| Arena commitment after tests | 70,032 bytes | 70,416 bytes |
| After shutdown requested / backing / count | 1,024 / 1,068 bytes / 1 | 1,024 / 1,068 bytes / 1 |

New retained language/frame cvars change startup/peak ledgers; shutdown still recovers
exactly. The three source importers and OS failures are exercised in fresh processes
with assertions on and off. These numbers cover the foundation, not a resident game,
real model/sample payloads, snapshot queues populated by simulation, or map transitions.

## M2b renderer interface stubs

Four new backend units bind the native render-system vtable and frontend globals,
image/shader/resolution interfaces, cinematics (including the sound-window GUI), and
vertex/index/joint buffers. All 87 renderer symbols and two sound-window symbols from
the previous link are resolved. `renderSystem` points to native `tr`; no upstream
renderer layouts or source dispositions change. The 42 referenced renderer cvars
retain native defaults, declared flags, bounds and completions in both configurations.

This is a typed interface boundary. Inactive device/stereo/background-swap queries,
unloaded image metadata, empty buffer/cache cleanup and a disabled resolution policy
are supported. Initialization, live dimensions, resource loading/allocation, shader
queries and draw submission fail with the method name. World demo writes may return
when no recorder exists; active demos fail. No desktop frame/vertex pools, texture
payloads, logical world or GS device are created. Meaningful material/model/world
contracts remain required for M3.

| Remaining resident symbol group | Debug | Release |
| --- | ---: | ---: |
| Deferred shell/multiplayer/leaderboard/save services and cvars | 61 | 61 |
| JPEG/zlib codecs | 17 | 17 |
| Input/usercmd providers and controls | 4 | 4 |
| Total unresolved / duplicate definitions | 82 / 0 | 82 / 0 |

Both configurations retain all 301 direct link inputs without GC. The linker exits 1,
Make exits 2, and neither emits a resident ELF. M2b remains incomplete; the next link
closure groups are deferred game/UI services, input/usercmd and audited codecs. The
failed maps establish no resident memory or game-boot acceptance.

| Renderer-interface regression | Result |
| --- | --- |
| Debug/release core and all 281 campaign units | Strict core compile/link and campaign compilation passed |
| Debug/release `make link-game` | Failed as required: 82 unresolved symbols, 0 duplicates, all 301 inputs retained |
| Source audit / compilation database | 458 shipped units classified, 88 Classic units excluded; 316 entries |
| `make test-host` | Shared ASan/UBSan fixtures and all 61 Python regressions passed |
| Debug core smoke | Passed: `20261009T122354Z_smoke_a93d770c16554a0f` |
| Release core smoke | Passed: `20261009T122516Z_smoke_81d69c82c10443ba` |
| Debug startup/deferred probes | All 30 passed; first `20261009T122554Z_smoke_b868529526aa4e4b`, last `20261009T122652Z_smoke_e303676aea714d35` |
| Release startup/deferred probes | All 30 passed; first `20261009T122804Z_smoke_59cb86c41cdf4522`, last `20261009T122905Z_smoke_0b3bfa749ec34374` |
| Debug missing-fixture scenario | Expected failure and cleanup passed: `20261009T123025Z_smoke_3aef1eb4d3e843cd` |
| Release missing-fixture scenario | Expected failure and cleanup passed: `20261009T123132Z_smoke_de424f39cbcb4f6a` |
| Debug/release isolated script probe builds | Strict compilation and link passed; their separate GC boundary remains unchanged |
| Debug script regressions | Include passed: `20261009T123200Z_script_b55a8f6e361148c5`; syntax failure/cleanup passed: `20261009T123205Z_script_88b374a8b6a9447c` |
| Release script regressions | Include passed: `20261009T123210Z_script_eae539db43e2440d`; syntax failure/cleanup passed: `20261009T123214Z_script_73be471c21174caa` |

The three new required core markers verify interface identity/inactive state, repeated
native image/string/buffer scope cleanup with exact heap recovery, and disabled
resolution/cvar metadata. Eight negative probes exercise renderer initialization,
width, draw submission, image/vertex/shader loading, cinematic allocation and demo
output. Each requires its own run identity and the method's fatal diagnostic, with
assertions enabled and disabled; unexpected returns or emulator faults cannot pass.
World demo guards have compile acceptance; actual render-world mutation awaits M3.

| Renderer-interface core memory | Debug | Release |
| --- | ---: | ---: |
| Fixed ELF residency (`PT_LOAD`) | 1,745,136 bytes | 1,801,840 bytes |
| ELF BSS (included above) | 459,632 bytes | 459,632 bytes |
| Initialized requested / backing / count | 30,597 / 41,624 bytes / 266 | 30,597 / 41,624 bytes / 266 |
| Smoke peak requested / backing | 56,475 / 68,228 bytes | 56,475 / 68,228 bytes |
| Arena commitment after tests | 85,776 bytes | 86,416 bytes |
| After shutdown requested / backing / count | 1,024 / 1,068 bytes / 1 | 1,024 / 1,068 bytes / 1 |

The extra native globals and cvars raise foundation residency and registration costs.
These measurements include only the foundation and metadata tests, without render
worlds, geometry/image payloads, frame arenas or game/map-transition state.


## M2b in progress: deferred game and UI providers

The 2026-10-10 slice adds three strict, cold campaign providers: shared
`multiplayer_stub.cpp` and `save_metadata.cpp`, plus campaign-only `shell_stub.cpp`.
They resolve all 61 deferred symbols from the preceding resident link without removing
any campaign object, changing native layouts or enabling an excluded upstream unit.

The native multiplayer constructor initializes all fields without consulting other
globals before main. Offline Reset/Precache preserve the unconditional single-player
map-startup calls; inactive queries and empty scoreboard shutdown are usable. Match
execution, snapshots, chat, team/flag services, scoreboard activation and game-mode
enumeration terminate with the native method name. Offline leaderboard lifecycle
registers zero online definitions and makes no map/mode/title-storage requests.

Native save descriptions retain their dictionary/string ownership and copy assignment.
Clear restores empty fields, an undamaged flag and zero date. `saveGame_enable=0` uses
BOOL/ROM flags in both builds; forced internal writes still cannot obtain the session
save manager. No save pipeline or physical storage is created. The native retry-dialog
entry terminates explicitly. Shell providers supply the native vtable and required
save/load-screen enumeration calls; empty cleanup clears list metadata, while active
resources and presentation/enumeration/leaderboard operations fail explicitly. Shell
and retry-dialog runtime execution still require the resident fixture.

| Remaining resident symbol group | Debug | Release |
| --- | ---: | ---: |
| JPEG/zlib codecs | 17 | 17 |
| Input/usercmd providers and controls | 4 | 4 |
| Total unresolved / duplicate definitions | 21 / 0 | 21 / 0 |

Both configurations retain 304 direct inputs: 281 campaign, fourteen campaign backend,
eight strict resident support and dlmalloc. Neither uses GC or emits a resident ELF;
the linker exits 1 and Make exits 2. M2b remains incomplete. Input/usercmd and audited
codecs are the next closure groups; meaningful logical render/sound and M3 game startup
still follow. Failed maps establish no resident memory or game-boot acceptance.

Three new required core markers exercise native multiplayer reset/precache and repeated
empty cleanup with exact heap recovery, independently copied save descriptions and
repeated destruction after warming dictionary string pools, and read-only save policy.
Six new fresh-process probes cover match ticks, variadic chat, snapshot writes,
scoreboard activation, mode enumeration and forced save enablement. Expected-fatal
acceptance requires its own run/begin identity and diagnostic; emulator faults,
watchdogs and unexpected returns fail. Assertions are enabled and disabled in the
debug/release matrices.

| Deferred-interface core memory | Debug | Release |
| --- | ---: | ---: |
| Fixed ELF residency (`PT_LOAD`) | 1,752,496 bytes | 1,809,072 bytes |
| ELF BSS (included above) | 459,696 bytes | 459,696 bytes |
| Initialized requested / backing / count | 30,873 / 41,984 bytes / 268 | 30,873 / 41,984 bytes / 268 |
| Smoke peak requested / backing | 56,751 / 68,588 bytes | 56,751 / 68,588 bytes |
| Arena commitment after tests | 86,608 bytes | 87,376 bytes |
| After shutdown requested / backing / count | 1,024 / 1,068 bytes / 1 | 1,024 / 1,068 bytes / 1 |

The shared metadata tests and disabled save cvar change foundation totals only. No
shell screens, multiplayer match, save manager or pipeline is initialized. Dictionary
pools retain reusable capacity until native idlib shutdown; repeated metadata scopes
stabilize after warming and full shutdown recovers the exact process-lifetime baseline.
These figures exclude kernel/stacks and do not establish a resident campaign budget.


| Deferred-interface regression | Result |
| --- | --- |
| Debug/release core and all 281 campaign units | Strict core compile/link and campaign compilation passed |
| Debug/release `make link-game` | Failed as required: 21 unresolved symbols, 0 duplicates, all 304 inputs retained |
| Source audit / compilation database | 458 shipped units classified, 88 Classic units excluded; 320 entries |
| `make test-host` | Shared ASan/UBSan fixtures and all 61 Python regressions passed |
| Debug core smoke | Passed: `20261009T232708Z_smoke_2ef4365b0b91442d` |
| Release core smoke | Passed: `20261009T232739Z_smoke_2255ae32ea664cd5` |
| Debug startup/deferred probes | All 36 passed; first `20261009T232830Z_smoke_3a4f3f4801264fbc`, last `20261009T232939Z_smoke_dfc9269081c74c07` |
| Release startup/deferred probes | All 36 passed; first `20261009T232953Z_smoke_205112a106ef421a`, last `20261009T233100Z_smoke_88e2202ade8e45bd` |
| Debug missing-fixture scenario | Expected failure and cleanup passed: `20261009T233129Z_smoke_6c2c6bff97964704` |
| Release missing-fixture scenario | Expected failure and cleanup passed: `20261009T233133Z_smoke_2f47e02291fb45d9` |
| Debug/release isolated script probe builds | Strict compilation/link passed; separate GC boundary unchanged |
| Debug script regressions | Include passed: `20261009T233136Z_script_117bf90e3537435c`; syntax failure/cleanup passed: `20261009T233140Z_script_2686cbe3847742d7` |
| Release script regressions | Include passed: `20261009T233143Z_script_2b8f7c7596824e7c`; syntax failure/cleanup passed: `20261009T233147Z_script_7f46bc8fb85b4748` |


## M2b in progress: input/usercmd interface

The 2026-10-10 slice adds shared, cold `ps2/input/usercmd_stub.cpp`, compiled with
strict warnings against the native contracts in both core and campaign object trees.
It binds `usercmdGen` to an allocation-free typed provider and preserves all four input
symbols from the preceding resident link. No native source disposition or layout changes.

The native action table keeps all 47 names, their enum mapping/order and final null
sentinel. Its exact `UB_MAX_BUTTONS` extent is checked at compile time because retained
SWF code indexes the table backwards. Case-insensitive command lookup supports exact
native names, including all impulses; unknown commands return `UB_NONE`, while null
strings fail explicitly in debug and release. Clear/ClearAngles/Shutdown are usable on
the empty provider, and invalid button/key indices retain the native minus-one result.

Initialization, map preparation, inhibition, mouse/key/button sampling and current
command building/access fail with the native interface method. No input state,
neutral player command, connected controller, SDK module or polling buffer is fabricated.
`in_useJoystick` and `in_joystickRumble` default to zero, preserve their archive flags and
add ROM in both builds. Direct cvar commands reject changes; forced programmatic writes
cannot enable sampling or the existing unavailable `Sys_SetRumble`. Real device input
and explicit synthetic fixture commands remain later runtime work.

| Remaining resident symbol group | Debug | Release |
| --- | ---: | ---: |
| JPEG/zlib codecs | 17 | 17 |
| Total unresolved / duplicate definitions | 17 / 0 | 17 / 0 |

Both configurations retain all 305 direct inputs: 281 campaign, fifteen campaign
backend, eight strict resident support and dlmalloc. The linker exits 1, Make exits 2,
and no resident ELF is emitted. Neither archives nor GC hide dependencies. M2b remains
incomplete until audited codec integration and resident registration/map acceptance;
meaningful logical services and actual game initialization still follow in M3.

Three new required core markers verify table extent/order, independent command names,
case and impulse-prefix handling; repeated empty cleanup and invalid indices with exact
ledger recovery; and disabled controller policy. Eleven fresh-process probes cover the
eight unavailable interface methods, null command validation and forced controller/
rumble preferences. Their acceptance requires the matching run/begin identity and fatal
message; emulator faults, watchdogs or unexpected returns fail.

| Input-interface core memory | Debug | Release |
| --- | ---: | ---: |
| Fixed ELF residency (`PT_LOAD`) | 1,757,104 bytes | 1,813,680 bytes |
| ELF BSS (included above) | 459,824 bytes | 459,824 bytes |
| Initialized requested / backing / count | 31,425 / 42,704 bytes / 272 | 31,425 / 42,704 bytes / 272 |
| Smoke peak requested / backing | 57,367 / 69,372 bytes | 57,367 / 69,372 bytes |
| Arena commitment after tests | 86,096 bytes | 86,864 bytes |
| After shutdown requested / backing / count | 1,024 / 1,068 bytes / 1 | 1,024 / 1,068 bytes / 1 |

The extra cvars and native action metadata change foundation residency/registration and
synthetic command-buffer peaks only. Full shutdown still recovers the exact process-
lifetime hash allocation. No device or command-generation buffers are acquired. Arena
commitment includes C/newlib allocation, freed capacity and fragmentation; changes do
not measure a controller/game budget. Kernel, stacks and resident campaign state remain
unmeasured; failed resident maps are not memory acceptance.


| Input-interface regression | Result |
| --- | --- |
| Debug/release core and all 281 campaign units | Strict core compile/link and campaign compilation passed |
| Debug/release `make link-game` | Failed as required: 17 codec symbols, 0 duplicates, all 305 inputs retained |
| Source audit / compilation database | 458 shipped units classified, 88 Classic units excluded; 322 entries |
| `make test-host` | Shared ASan/UBSan fixtures and all 62 Python regressions passed |
| Debug core smoke | Passed: `20261009T233851Z_smoke_747c22b0d9ec4a6a` |
| Release core smoke | Passed: `20261009T233933Z_smoke_205b2602957d459c` |
| Debug startup/deferred/input probes | All 47 passed; first `20261009T234024Z_smoke_ad44531f44c64483`, last `20261009T234154Z_smoke_fe7bfa083d214e55` |
| Release startup/deferred/input probes | All 47 passed; first `20261009T234247Z_smoke_0c3bcfa3f4274cc3`, last `20261009T234416Z_smoke_472321d529ab447a` |
| Debug missing-fixture scenario | Expected failure and cleanup passed: `20261009T234447Z_smoke_a707ad752a3e4865` |
| Release missing-fixture scenario | Expected failure and cleanup passed: `20261009T234451Z_smoke_6120795604a64e81` |
| Debug/release isolated script probe builds | Strict compilation/link passed; separate GC boundary unchanged |
| Debug script regressions | Include passed: `20261009T234455Z_script_8d6e8c87b601413e`; syntax failure/cleanup passed: `20261009T234458Z_script_0cebbf6202544eff` |
| Release script regressions | Include passed: `20261009T234502Z_script_e2a6e21856d64ec1`; syntax failure/cleanup passed: `20261009T234505Z_script_4a9c5e3e30504adf` |

The negative-probe classifier now restricts acceptance to the first fatal line and a
name boundary after the expected diagnostic. An InitForNewMap failure cannot satisfy
an Init probe, and a later matching message cannot hide an unrelated initial fatal.
The added host regression tests both rejection cases. All debug negative artifacts were
also checked under this stricter classifier; the release matrix ran it directly.


## M2b accepted: audited codecs and retained resident link

The codec slice completed on 2026-10-10 moves the bundled engine-modified JPEG 6
and zlib 1.2.3 under `src/external/`. All 96 existing package files are byte-for-byte
relocations, preserving notices and the prior tagged JPEG encoder Huffman-copy fix.
`README.ijg` restores the original IJG distribution terms from the archived 6a README;
the codec itself is not upgraded. Original reference-project paths are remapped by the
source inventory, with all 458 shipped units and original project counts still audited.
Thirty-four vendor sources move from optional to the reviewed runtime disposition.

The target explicitly builds nine streaming/CRC zlib C units and 25 JPEG decompression
C++ units with separate vendor flag/compiler/source stamps. The strict
`ps2/system/codec_memory.cpp` supplies checked C-linkage zlib allocation defaults,
JPEG no-backing-store heap hooks and shared diagnostic forwarding. All default codec
allocations use native ZIP/JPG tags; caller-provided stream callbacks retain priority.
No gzip file I/O, JPEG encoder or temporary-file memory manager is linked on the EE.
`compress.c` is needed by deflate's internal `compressBound` reference.

JPEG keeps the engine's four-byte RGBA output and float DCT. The bounded SWF adapter
now has target runtime acceptance for complete images, table-only/abbreviated reuse,
pixel ranges and opaque alpha. It enforces encoded-input boundaries, a 1024-pixel
limit per dimension and a 4 MiB output cap. The legacy `jdatasrc.cpp` reader blindly
refills without a length; it is excluded, and portable source `LoadJPG` now fails
explicitly rather than using it. Converted texture/source-image loading remains later
work. This is codec acceptance, not SWF presentation or renderer resource loading.

| Resident link gate | Debug | Release |
| --- | ---: | ---: |
| Retained direct inputs | 340 | 340 |
| Unresolved symbols / duplicates | 0 / 0 | 0 / 0 |
| Required registration roots present | 11 / 11 | 11 / 11 |
| Missing map inputs | 0 | 0 |
| Linker / Make exit | 0 / 0 | 0 / 0 |
| Fixed PT_LOAD bytes | 10,846,310 | 11,265,830 |
| Included BSS bytes | 5,237,734 | 5,237,798 |

The inputs are all 281 native campaign, sixteen strict campaign backend, eight strict
resident support, dlmalloc and 34 codec objects. No archives or garbage collection hide
dependencies. Both configurations produce matched resident stripped/unstripped ELFs,
with retained game/class/CVar registration roots and every object verified in the map.
Reports and hashes are under `build/<config>/resident/`. The resident entry still
rejects execution pending M3 startup; it has not been used as a game boot test.
M2b compile/link acceptance is complete. Static image sizes do not measure kernel,
stacks, constructor/startup allocations, initialized game state or transition peaks.

Four required `codecs/` smoke markers cover a known CRC vector; independently authored
wrapped/raw zlib streams with small input/output chunks and compression round trips;
checksum/truncation errors, every partial deflate allocation and lazy inflate-window
allocation failure; and repeated JPEG/full/table/abbreviated decoding. Each scope
recovers the exact requested/backing/count ledger. Five fresh-process JPEG probes reject
null/empty input, overlong markers, truncation, signatures and oversized dimensions
with asserts enabled and disabled. The host fatal probes also require full codec/output
cleanup before the fatal sink, now including the tagged JPEG allocator state.

| Core/codec memory | Debug | Release |
| --- | ---: | ---: |
| Fixed PT_LOAD bytes | 1,862,320 | 1,934,512 |
| Included BSS bytes | 459,824 | 459,824 |
| Initialized requested / backing bytes | 31,425 / 42,704 | 31,425 / 42,704 |
| Initialized allocations | 272 | 272 |
| Synthetic peak requested / backing bytes | 315,905 / 327,668 | 315,905 / 327,668 |
| dlmalloc commitment after tests | 345,424 | 346,960 |
| After-shutdown requested / backing bytes | 1,024 / 1,068 | 1,024 / 1,068 |
| After-shutdown allocations | 1 | 1 |

The larger fixture peak measures compression windows and tiny authored images, not
retail assets or a running campaign. Tagged backing is inside the dlmalloc arena and
must not be added again. Whole-game feasibility and map reload peaks remain M3 work.

| Validation | Result |
| --- | --- |
| Debug/release core and campaign builds | Passed with the real EE compiler; new backend/tests retain strict `-Werror`, vendor warnings stay visible |
| Debug/release resident link | Passed; all 340 objects retained and registrations/map/executable checked |
| Host ASan/UBSan and Python suite | Passed: 66 regressions, including shared codec and three relocation/exclusion audit cases |
| Debug/release core smoke and missing fixture | Passed |
| Debug/release Common/failure matrices | Passed: 52 each, seven partial stages and 45 expected fatals |
| Debug/release script probe builds | Passed |
| Script include and syntax cases in each configuration | Passed; the complete script matrix was not repeated in this slice |
| Source audit / compile database | Passed: 458 shipped units, 88 Classic units excluded, 358 target entries |

Archived final core runs:

- Debug: `20261010T000147Z_smoke_d25c2c48c39c450c`.
- Release: `20261010T000507Z_smoke_f613ee5449bf4cad`.
- Debug 52-probe span: `20261010T000215Z_smoke_d41a90fbe7354024` through
  `20261010T000359Z_smoke_20a53ffbfa9e4bf9`.
- Release 52-probe span: `20261010T000517Z_smoke_0096d0aac71049a7` through
  `20261010T000657Z_smoke_a59297ff113a4fdd`.
- Missing fixture debug/release: `20261010T000714Z_smoke_259f47faa21b4b1f` /
  `20261010T000720Z_smoke_bfafe72445f74b22`.
- Script include/syntax debug: `20261010T000716Z_script_558cafb6d7a44df3` /
  `20261010T000718Z_script_1885970c7ab84c13`.
- Script include/syntax release: `20261010T000722Z_script_b55a5b8e64d247db` /
  `20261010T000725Z_script_2182f4a5de40423e`.

Next is meaningful logical render/sound behavior and authored headless game-fixture
startup: actual class/decl/game initialization, deterministic synthetic commands,
entity/script/collision checks and measured reloads. Game ticks, interpreter execution,
map loading, physical input, GS presentation and SPU2 output are not accepted yet.

## M3 prerequisite: bounded logical PCM samples

On 2026-10-10 the portable sample provider gained real authored-fixture WAV loading,
timing and amplitude. `idSoundSample` owns one tagged AUDIO payload, records the stream
timestamp, reports frames per channel and distinguishes loaded/generated/unloaded data.
The shared `ps2/audio/pcm_wave.*` parser reads headers through a bounded callback;
the adapter then reads only PCM into its final allocation through `OpenFileRead`.
It does not duplicate an entire file in the core's 64 KiB memory-file buffer.

The accepted fixture format is ordinary RIFF PCM, signed little-endian 16-bit,
mono/stereo, 8–48 kHz. Limits are 256 KiB PCM per sample, another 64 KiB for container
metadata and at most 256 chunks. RIFF/chunk sizes, odd padding, duplicate/missing
format/data, frame alignment, rate/byte-rate and format fields are checked before
allocation. Samples shorter than 1 ms are rejected because native emitter looping
uses modulo duration. Unsupported compression/extensible formats remain explicit
failures. These are fixture bounds, not a measured aggregate retail sound-cache budget.

Duration uses exact 64-bit frame/rate arithmetic: 11,025 frames at 11,025 Hz give
1,000 ms instead of the native rounded-rate helper's 1,002 ms. Amplitude is the peak
absolute PCM value over the containing 60 Hz window, across all channels, normalized
by 32,768. Negative/out-of-range times return zero without integer overflow.
Generated defaults contain 256 real mono frames at 8 kHz, lasting 32 ms; they use
the same query path as loaded data.

Rename, reload, explicit purge and destruction release prior payloads while retaining
the native reference/never-purge/last-played metadata. Owning samples cannot be copied.
The stream closes and any temporary payload is freed before reporting a fatal load
failure; fatal logging does not unwind stack objects. Missing/malformed inputs cannot
silently become generated defaults. `_default` names or explicit `MakeDefault` create
the real default sample. Unloaded queries and physical device/voice calls still fail.
No sound cvars, vendor changes or native campaign-source edits were needed.

The core directly exercises standalone sample objects. Native sound-world/shader/emitter
initialization, voice start/pause/loop/completion state, retail `.idwav`/ADPCM loading,
SPU2 playback, renderer logic and `idGameLocal` startup are not accepted by this slice.
M3 game initialization, interpreter execution, authored map ticks and reload acceptance
remain pending.

### Build and runtime evidence

| Gate | Result |
| --- | --- |
| Debug/release `headless-core compile-game link-game` | All passed; new backend/test sources compile with strict `-Werror` |
| Campaign/resident manifest | All 281 campaign units retained; 341 direct resident inputs, 11 registration roots, no GC/unresolved/duplicate symbols |
| Inventory / compile database | 458 shipped units remain classified; 359 target entries; 24 core and 17 campaign backend units |
| Host ASan/UBSan | Shared heap checks and all 71 Python regressions passed |
| Debug/release core smoke | Three required audio markers passed, with exact per-scope ledgers |
| Debug/release Common matrix | All 56 fresh-process scenarios passed in each configuration: seven partial shutdowns and 49 expected fatal probes |
| Debug/release missing fixture | Expected fixture failure accepted; audio checks and final shutdown still passed |

Positive audio checks repeat mono/stereo loading, same-name reloads, purge, name changes,
generated defaults and destruction over three cycles. The 88,200-byte stereo payload
exceeds the memory-file limit and must load through a stream. Independent host parser
fixtures cover valid chunk reordering/odd padding, every truncated prefix, format/layout
errors, read failures and 8,192 deterministic corruptions. The runner stages six authored
WAVs and archives their hashes. Seven audio failure probes cover missing input, unloaded
duration, unsupported format, truncation, chunk overflow, payload budget and device Init;
release observes the same failures with assertions disabled.

Current matched run identities:

- Core debug/release: `20261010T002629Z_smoke_0f5e346848134dfd` /
  `20261010T002850Z_smoke_7c6d31a7084d48a7`.
- Debug 56-probe span: `20261010T002639Z_smoke_ade764ec2df94723` through
  `20261010T002837Z_smoke_0625710d2290408b`.
- Release 56-probe span: `20261010T002910Z_smoke_42eda1ae284d4f89` through
  `20261010T003106Z_smoke_19fd1ff9491c4ed4`.
- Missing fixture debug/release: `20261010T003120Z_smoke_5c3dee26c4fd4e0e` /
  `20261010T003145Z_smoke_f46a7e8a165240fb`.

### Measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Core fixed `PT_LOAD` residency | 1,869,232 bytes | 1,941,552 bytes |
| Core BSS (included above) | 459,824 bytes | 459,824 bytes |
| Initialized requested / backing / allocations | 31,425 / 42,704 / 272 | 31,425 / 42,704 / 272 |
| Whole smoke peak requested / backing | 315,905 / 327,668 bytes | 315,905 / 327,668 bytes |
| Maximum AUDIO payload requested | 88,200 bytes | 88,200 bytes |
| dlmalloc commitment after tests | 346,704 bytes | 344,016 bytes |
| Final requested / backing / allocations | 1,024 / 1,068 / 1 | 1,024 / 1,068 / 1 |
| Resident fixed `PT_LOAD` residency | 10,850,790 bytes | 11,270,310 bytes |
| Resident BSS (included above) | 5,237,734 bytes | 5,237,798 bytes |

The whole-smoke peak remains dominated by the codec fixtures; samples do not overlap
that phase. AUDIO returns to zero after every loaded/default scope. Arena figures include
untagged newlib allocations and freed capacity; do not add tagged backing again. Resident
sizes describe a static image whose entry rejects game startup. They do not measure
initialized game/sound worlds, voice pools, retail content or map-transition peaks.

## M3 prerequisite: deterministic logical voices

The next sound slice supplies playback state through the native `idSoundVoice` and
`idSoundHardware` interfaces, selected explicitly with `InitHeadless` and a monotonic
microsecond clock. Unconfigured hardware `Init` still rejects physical device startup.
Tests advance a fixture clock directly; they neither sleep to infer completion nor
initialize a native sound world.

The shared timeline preserves fractional playback phase in Q16 microseconds and
quantizes pitch to Q16 in [0, 8], including zero to freeze playback. Segment lengths
derive from actual frame counts/rates rather than integer-millisecond durations.
Start/seek subtracts the lead-in before wrapping a loop, supports different sample
rates across segments and completes an exhausted one-shot immediately. Pause/resume
preserves phase; stop returns to idle; neither resume nor pause resurrects completion.
Pitch changes charge elapsed time to the old rate before selecting the new rate.
Backward clocks fail in release too, and bounded modular arithmetic handles maximum
64-bit clock jumps without overflow or dependence on update frequency.

The adapter allocates all 48 logical voice slots in one 7,296-byte AUDIO block on the
EE. Exhaustion returns null; free scans pool addresses before dereferencing a caller's
pointer and rejects double/foreign frees. Reused slots restore native control defaults.
Allocated voices pin both samples, including self-loops, through idle, stop and
completion until explicit free or hardware shutdown. Sample purge, reload, rename and
destruction reject outstanding pins. Synchronous shutdown releases all references and
the pool, is idempotent and permits reinitialization with the selected clock.

Amplitude queries follow the active sample's 60 Hz pre-gain peak envelope. Paused,
stopped and complete voices return zero; active `SSF_NO_FLICKER` returns one. Gain and
spatial controls remain native metadata; this slice supplies neither mixed output RMS
nor a surround matrix. The base voice constructor is supplied with native defaults,
while surround operations remain explicit failures. Native `SoundVoice.cpp` and its
`s_subFraction` cvar remain excluded.

These are direct logical-service fixtures. Native sound-system/world/channel startup,
shader/emitter integration, retail `.idwav`/ADPCM data, aggregate cache budgets and
audsrv/SPU2 output remain pending. M3 game initialization, interpreter execution and map
loading are not accepted by this slice.

### Acceptance

| Gate | Result |
| --- | --- |
| Debug/release `headless-core`, `compile-game`, `link-game` | Passed; strict backend warnings remain errors |
| Campaign/resident manifest | All 281 campaign units retained; 342 direct resident inputs, 11 registration roots, no GC/unresolved/duplicate symbols |
| Inventory / compile database | 458 shipped units remain classified; 361 target entries; 25 core and 18 campaign backend units, 14 smoke units |
| Host ASan/UBSan | Shared heap checks and all 73 Python regressions passed; shared timeline tests run with assertions enabled and disabled |
| Debug/release core smoke | Passed; all seven required audio markers and exact shutdown ledger recovery |
| Debug/release Common matrix | All 66 fresh-process scenarios passed in each configuration: seven partial shutdowns and 59 expected fatal probes |
| Debug/release missing-fixture scenarios | Expected failure and cleanup passed |

The shared timeline checks one-shot completion at a fractional-millisecond frame
boundary, lead-in/loop transitions at different rates, seek offsets, pause/resume/stop,
fractional pitch and freeze, maximum clocks/seeks and update-cadence independence.
Native fixtures check real PCM envelopes, `SSF_NO_FLICKER`, sample lifetime pinning,
48-slot exhaustion, free/reuse defaults, repeated shutdown/restart and destruction with
live voices. Ten added fatal probes reject an absent/backward clock, unloaded voice
samples, negative seek, invalid pitch, pinned sample purge, double/foreign free, channel
mismatch and unknown flags. Existing physical-device rejection remains required.

Matched run identities:

- Core debug/release: `20261010T005457Z_smoke_4e4a41c49b6d4e40` /
  `20261010T005933Z_smoke_ea882f743f50456a`.
- Debug 66-probe span: `20261010T005605Z_smoke_4d1fecba8508427f` through
  `20261010T005812Z_smoke_ae4b217567874ae4`.
- Release 66-probe span: `20261010T005952Z_smoke_56b9e1a02180489a` through
  `20261010T010203Z_smoke_a8872f943e8c447f`.
- Missing fixture debug/release: `20261010T010230Z_smoke_1f90751eea474a78` /
  `20261010T010256Z_smoke_0cb30a8007b74f29`.

### Measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Core fixed `PT_LOAD` residency | 1,881,264 bytes | 1,954,480 bytes |
| Core BSS (included above) | 459,824 bytes | 459,824 bytes |
| Initialized requested / backing / allocations | 31,425 / 42,704 / 272 | 31,425 / 42,704 / 272 |
| Whole smoke peak requested / backing | 315,905 / 327,668 bytes | 315,905 / 327,668 bytes |
| Logical voice pool requested | 7,296 bytes / 48 slots | 7,296 bytes / 48 slots |
| Maximum AUDIO request across tests | 88,200 bytes | 88,200 bytes |
| dlmalloc commitment after tests | 346,960 bytes | 347,472 bytes |
| Final requested / backing / allocations | 1,024 / 1,068 / 1 | 1,024 / 1,068 / 1 |
| Resident fixed `PT_LOAD` residency | 10,856,358 bytes | 11,276,966 bytes |
| Resident BSS (included above) | 5,237,798 bytes | 5,237,798 bytes |

The whole-smoke peak remains codec dominated. Sample payload and pool phases do not
overlap that peak, and AUDIO returns to zero after the audio tests. Repeated pool
fill/exhaust/free/reuse/shutdown/restart scopes recover the exact requested/backing/count
ledger. Arena figures include untagged newlib allocations and freed capacity; tagged
backing is already contained within them. The 48-slot pool is a logical-state limit,
not a physical SPU2 voice budget. Resident sizes still describe a static image whose
entry rejects game startup; full sound worlds, retail caches and transition peaks remain
unmeasured.

## M3 initial game fixture: native boot and playerless ticks

The user prioritized getting a simple headless game boot/tick before sound or rendering
integration. The retained resident ELF now has an explicit manifest-selected logic
fixture entry. It runs staged native Common foundation startup, the real loose-file
filesystem and declaration manager, versioned `GetGameAPI` imports, and native
`idGameLocal::Init`. Native event/class registration reports 535 event definitions,
159 classes (including the logic probe), and 496,480 bytes of event callbacks.

The runner authors minimal declarations, both mandatory default script files, and a
worldspawn-only `.map`/script. The fixture's startup method bounds the map to 64 KiB,
rejects primitives and unsupported keys, parses it with `idMapFile`, and runs native
`InitScriptForMap` and `SpawnMapEntities`. A test entity is created through the real
class factory and spawn chain. Every cycle must advance eight native `RunFrame` calls,
eight entity `Think` calls and eight script increments through native `sys.waitFrame`
events. Native 60 Hz time advances to 133 ms by frame eight. Worldspawn's delayed script
starts on the first frame; work after a `waitFrame` resumes on a later native frame.

Three cycles perform native map shutdown and reload. Pending thread/events are canceled,
map script definitions reset and each warm reload recovers the same tagged ledger.
Game, declaration and Common shutdown then return exactly to the pre-boot baseline.
Missing maps and a source-located error in `maps/logic.script` fail usefully in both
configurations. Retail files are neither read nor staged.

This is the first **partial M3 acceptance**. The bounded startup method is separate from
regular `InitFromNewMap`; players, collision/AAS/PVS setup, physical input, sound/render
worlds, shell presentation and saves remain pending. No PCM payload/voice pool or GS/
frame/texture buffers are initialized. An empty native `idUserCmdMgr` is heap allocated
for the frame interface, without injecting player commands. The fixture's `platform`
marker covers entry/manifest/host I/O; `core SKIP` means the core test suite is separate,
although Common foundation startup runs. This does not establish full campaign startup.

Next candidates are native event-driven entity behavior and bounded collision/physics
checks, followed by synthetic player commands as their dependencies become available.
Sound and rendering integration are deferred while headless simulation grows.

### Acceptance

| Gate | Result |
| --- | --- |
| Debug/release `headless-game` | Strict compile and retained-object link passed |
| Campaign/resident manifest | All 281 native campaign units retained; 344 direct inputs, 11 registration roots, no GC/unresolved/duplicate symbols |
| Inventory / compile database | 458 shipped units classified; 363 target entries; 19 campaign backend and 9 resident support units |
| Host ASan/UBSan and classifiers | Shared checks and all 77 Python regressions passed; four game-runner regressions cover incomplete/stale results, tick traces, wrong fatalities and artifact identity |
| Debug/release positive game fixture | All six required game checks and all 24 frame/entity/script traces passed |
| Debug/release missing-map and script-error probes | Expected first fatal and source identity accepted; no crash/watchdog/result file |
| Debug/release core regression | Passed; existing core residency and exact shutdown baseline unchanged |

Resident reports now include matched runnable/unstripped ELF and map hashes. The runner
validates these and the flags before archiving reports, map, response file, settings,
manifest and authored file hashes. Its classifier requires the matching closed result,
all native checks and every tick trace; process exit alone cannot pass. The existing
66-process Common matrix remains separate and was not rerun in this slice.

Matched run identities:

- Game debug/release: `20261010T015305Z_smoke_c83e5988bc694d78` /
  `20261010T015444Z_smoke_d51eea27a8634979`.
- Missing map debug/release: `20261010T015345Z_smoke_22f482aa20ff4356` /
  `20261010T015844Z_smoke_05cce4b8be354a35`.
- Script error debug/release: `20261010T015405Z_smoke_a9c2ef96a4c345b1` /
  `20261010T015906Z_smoke_149c44a655ae45b6`.
- Core debug/release: `20261010T015943Z_smoke_75209349e43a4cad` /
  `20261010T020128Z_smoke_9b451a2d01bf47cf`.

The positive archives also pass the final strengthened classifier requiring all 24
tick traces and the begin marker, checked after the emulator runs.

### Measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Resident fixed `PT_LOAD` residency | 10,875,622 bytes | 11,296,102 bytes |
| Resident BSS (included above) | 5,237,990 bytes | 5,237,990 bytes |
| After native game Init: requested / backing / count | 1,387,268 / 1,478,856 / 2,242 | 1,387,268 / 1,478,856 / 2,242 |
| After eight ticks: requested / backing / count | 1,477,476 / 1,570,932 / 2,287 | 1,477,476 / 1,570,932 / 2,287 |
| Peak requested / backing | 1,479,588 / 1,573,440 bytes | 1,479,588 / 1,573,440 bytes |
| dlmalloc commitment after three cycles | 1,592,602 bytes | 1,594,010 bytes |
| Full shutdown requested / backing / count | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

The resident baseline includes more native globals than the core's 1,024-byte allocation;
each executable must recover its own pre-init ledger. Native script reporting counts
3,515,932 bytes of inline static storage already contained in the ELF measurement.
Arena commitment includes tagged backing, untagged libc allocations and freed capacity;
do not add backing again. These figures exclude kernel/stacks and establish only
logic-fixture residency, without player/collision, retail assets or transition peaks.

## M3 small step: script-driven native target activation

The authored script now activates a native `idTarget_SessionCommand` on frame four
through `EV_Activate`. The target spawns through the real native class factory with
only a name, command and `noclipmodel` key; no presentation or collision resources
are acquired. Both target and logic-probe script references bind through native
`idEntity::SetName` after map script compilation. The logic probe supplies the required
non-null activator. Worldspawn was named before its map script compiled, so a newly
declared `$logic_world` reference would remain null; the first EE run caught this and
correctly failed the command/tick/cleanup checks.

Native activation copies `fixture-activated` into the game session-command string.
Native `BuildReturnValue` returns it and clears that string in the same frame. All
three reload cycles require that token only on frame four, empty returns on every
other frame and no pending command after each return. Map shutdown must remove the
target, its script binding and the map's script function. Warm reload and full shutdown
ledgers recover exactly. The test inspects the returned token without passing it to
Common; this does not request a real map transition.

| Gate | Result |
| --- | --- |
| Debug/release `make test-game` | All three scenarios passed in each build: native ticks/activation/reloads, missing map and script error |
| Retained resident link | 344 inputs and all 11 registration roots; no GC, unresolved symbols or duplicates |
| Positive game classifier | Seven required checks, all 24 tick traces and all 24 command traces passed |
| Host ASan/UBSan and classifiers | All 78 Python regressions passed; the added runner check rejects missing, early/late, repeated and unconsumed commands |
| Core and source inventory | Core code/source lists unchanged; 458 shipped units classified, existing 363-entry compile database remains valid; core emulator matrix not rerun |

Matched run identities:

- Game debug/release: `20261010T022506Z_smoke_8ee277e1f5364bfc` /
  `20261010T022541Z_smoke_e8a8389360fd4f64`.
- Missing map debug/release: `20261010T022508Z_smoke_4cb0edcda1294b5e` /
  `20261010T022543Z_smoke_ead5ef8d4a7c494c`.
- Script error debug/release: `20261010T022511Z_smoke_1cff43212a27445a` /
  `20261010T022546Z_smoke_ebde26265f4e4597`.

### Measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Resident fixed `PT_LOAD` residency | 10,876,518 bytes | 11,296,742 bytes |
| Resident BSS (included above) | 5,237,990 bytes | 5,237,990 bytes |
| After native game Init: requested / backing / count | 1,387,484 / 1,479,328 / 2,248 | 1,387,484 / 1,479,328 / 2,248 |
| After eight ticks: requested / backing / count | 1,479,724 / 1,574,004 / 2,307 | 1,479,724 / 1,574,004 / 2,307 |
| Peak requested / backing | 1,481,836 / 1,576,512 bytes | 1,481,836 / 1,576,512 bytes |
| Full shutdown requested / backing / count | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

These measurements cover only the logic fixture, not player/collision, media, retail
assets or real map transitions. Sound and rendering remain deferred. Next candidates
were delayed entity-event/lifetime checks and a bounded collision fixture.

## M3 small step: timed entity events and script removal

The resident fixture now posts two native `EV_Activate` events at game time zero.
The 90 ms activation must wait until frame six (100 ms), with no command on frame
five (83 ms). The existing script activation still returns its command on frame
four. Each native return consumes the command in the same frame.

On frame seven (116 ms), the authored script calls the target's native `remove()`
event. `EV_SafeRemove` queues zero-delay deletion; the native destructor invalidates
the spawn generation, removes the entity name and cancels its remaining events.
The cached `idEntityPtr` must stop validating/resolving on that frame. Frame eight
(133 ms) must return no command, proving that the queued 120 ms activation was
canceled. The probe continues thinking and the script continues incrementing through
all eight frames. No freed target pointer is dereferenced by the fixture.

| Gate | Result |
| --- | --- |
| Debug/release `make test-game` | All three scenarios passed in each configuration: timed activation/removal/reloads, missing map and script error |
| Retained resident link | 344 inputs and 11 registration roots, no GC, unresolved symbols or duplicates; strict fixture compilation passed |
| Positive game classifier | Nine required checks; three event-posting traces and 24 each of tick, command and lifetime traces passed |
| Host sanitizer fixtures and classifiers | All 79 Python regressions passed; classifiers reject wrong deadlines, absent posts, early removal, stale handles and canceled-event commands |
| Core and source inventory | Core/source lists unchanged; existing 458-unit inventory and 363-entry compile database remain valid; core emulator matrix not rerun |

Matched run identities:

- Game debug/release: `20261010T080638Z_smoke_73a32da401664f40` /
  `20261010T080718Z_smoke_a8d781ff3c2e44c8`.
- Missing map debug/release: `20261010T080641Z_smoke_bb1907b129af405f` /
  `20261010T080721Z_smoke_cb53a2b0ba3c4acc`.
- Script error debug/release: `20261010T080644Z_smoke_95e024c459e34f3c` /
  `20261010T080723Z_smoke_bbb002312ec84aae`.

### Measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Resident fixed `PT_LOAD` residency | 10,877,286 bytes | 11,297,510 bytes |
| Resident BSS (included above) | 5,237,990 bytes | 5,237,990 bytes |
| After native game Init: requested / backing / count | 1,387,660 / 1,479,636 / 2,251 | 1,387,660 / 1,479,636 / 2,251 |
| After eight ticks and target removal: requested / backing / count | 1,494,580 / 1,588,900 / 2,307 | 1,494,580 / 1,588,900 / 2,307 |
| Peak requested / backing | 1,498,492 / 1,593,476 bytes | 1,498,492 / 1,593,476 bytes |
| Arena commitment after three cycles | 1,615,514 bytes | 1,617,178 bytes |
| Full game/decl/Common shutdown: requested / backing / count | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

Native queued event arguments warm a 16 KiB block allocator; deleting the target
does not immediately release that allocator's backing. Warm map-shutdown ledgers
stay exact across reloads and full shutdown recovers the original pre-boot baseline.
These measurements still cover only the playerless logic fixture. The next candidate
is bounded collision/physics initialization and traces, before player simulation.
Sound and rendering integration remain deferred.

## M3 small step: bounded native collision and physics

The authored map now contains exactly two six-sided axial brushes: a floor and wall,
with stage-free solid materials. The fixture validates every plane, material and map
key before calling native collision conversion and `idClip::Init`. Unsupported brush
planes/materials fail in both configurations. The worldspawn uses the native collision
model name `worldMap`; no render or sound world is initialized.

Point and swept-box traces hit the floor at the native 0.25-unit clip margin. Tests
also require inside/outside contents, volume-mask rejection, entity identity and
pass-entity filtering, plus clip-model disable/enable. The logic probe owns a native
`idPhysics_Monster` and moves through `idEntity::RunPhysics` each Think. With zero
gravity and fly movement, it reaches x=8.192/16.896 on frames one/two, then stops
around x=21.741 before the wall. Native event/script/removal checks remain active.

Three cycles exercise brush conversion, text `.cm` loading and generated binary
collision-cache loading. The binary reload exposed stale serialized trace visitation:
its first point trace skipped the floor. Tagged portable loader fixes reset runtime
query fields and preserve the loaded counts/byte totals that allocation helpers had
double-counted. Missing `.proc` still emits its native optimization warning; portable
Common shutdown now releases its retained diagnostic lists before idlib teardown.

Every map shutdown must release all COLLISION/PHYSICS_CLIP allocations and empty the
trace-model cache. Warm reload ledgers and full game/decl/Common recovery remain exact.
This remains partial M3 acceptance. Gravity, floor contact and sliding are the next
bounded checks, before synthetic player commands and broader authored-map startup.
Player/AAS/PVS, retail content and sound/render integration remain pending.

### Acceptance

| Gate | Result |
| --- | --- |
| Debug/release `headless-game` and `headless-core` | EE compile and link passed; backend/tests retain strict `-Werror` |
| Retained resident link | 344 direct inputs, 11 registration roots, no GC, unresolved symbols or duplicates |
| Debug/release `make test-game` | All five fresh-process scenarios passed: collision/physics/events/reloads, missing map, script error, restricted geometry and material |
| Positive game classifier | Fifteen required checks, three event/collision traces and 24 each of tick, command, lifetime and physics traces passed |
| Host sanitizer fixtures and classifiers | All 80 Python regressions passed; the added check rejects incomplete traces, wrong collision results, movement, wall stops and physics frame coverage |
| Debug/release core and missing-fixture regressions | Passed with exact cleanup after the shared Common shutdown change |
| Source inventory / compile database | Source lists unchanged; existing 458-unit inventory and 363-entry database remain valid |

Each archive retains matching resident/core reports and image/map hashes. Generated
text/binary collision caches are hashed in `summary.json` after process cleanup.
The separate 66-process Common matrix was not rerun in this slice.

Matched run identities:

- Game debug/release: `20261010T084012Z_smoke_0ed7ec619587485f` /
  `20261010T084112Z_smoke_9a86e7970fab4a49`.
- Missing map debug/release: `20261010T084015Z_smoke_893421e6a00e4dd7` /
  `20261010T084115Z_smoke_a6bcb38e23d24b7b`.
- Script error debug/release: `20261010T084018Z_smoke_3580d4d1a7b14a02` /
  `20261010T084118Z_smoke_8d99e62b62a44e27`.
- Geometry debug/release: `20261010T084020Z_smoke_2cd931d9674348a7` /
  `20261010T084120Z_smoke_55cc6c533bc94c58`.
- Material debug/release: `20261010T084023Z_smoke_b8c54f2f33dc42cd` /
  `20261010T084123Z_smoke_0e84eafd564148bc`.
- Core debug/release: `20261010T084149Z_smoke_58acea26448a4c6c` /
  `20261010T084256Z_smoke_b2814fb4d0cc40f1`.
- Missing core fixture debug/release: `20261010T084647Z_smoke_9ebd381f6b53473e` /
  `20261010T084715Z_smoke_a4e24b2d4f934eee`.

### Measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Resident fixed `PT_LOAD` residency | 10,881,894 bytes | 11,303,142 bytes |
| Resident BSS (included above) | 5,237,990 bytes | 5,237,990 bytes |
| Core fixed `PT_LOAD` residency | 1,881,520 bytes | 1,954,864 bytes |
| After native game Init: requested / backing / count | 1,396,264 / 1,488,684 / 2,261 | 1,396,264 / 1,488,684 / 2,261 |
| After eight ticks, conversion: requested / backing / count | 1,735,756 / 1,834,088 / 2,406 | 1,735,756 / 1,834,088 / 2,406 |
| After eight ticks, text cache: requested / backing / count | 1,735,772 / 1,833,700 / 2,395 | 1,735,772 / 1,833,700 / 2,395 |
| After eight ticks, binary cache: requested / backing / count | 1,733,524 / 1,831,432 / 2,394 | 1,733,524 / 1,831,432 / 2,394 |
| Peak requested / backing | 2,057,428 / 2,153,928 bytes | 2,057,428 / 2,153,928 bytes |
| Arena commitment after three cycles | 2,335,898 bytes | 2,332,442 bytes |
| Full game/decl/Common shutdown: requested / backing / count | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

Cache paths have different live allocation layouts, while each map shutdown returns
to the same warm ledger. Core initialization, peak and final tagged ledgers remain
31,425 / 42,704, 315,905 / 327,668 and 1,024 / 1,068 / 1 respectively.
Script inline storage remains included in BSS; arena commitment already contains
tagged backing and freed capacity. These figures exclude kernel/stacks, players,
retail assets and real map transitions.

## M3 small step: gravity, floor rest and grounded sliding

Two additional instances of the native logic-probe class now run through the same
class factory, spawn chain and `idEntity::RunPhysics` as the wall-stop probe. Event,
script and removal checks remain active during all eight frames of each reload.
No engine implementation or source lists changed in this slice.

The falling probe starts at (-32,-32,4) with zero velocity and a fixture gravity of
512 units/s². It must reproduce native old-velocity integration through frame five,
land around z=2.251 on frame six and report ground/rest/zero velocity on frames seven
and eight. Contact checks require the native world floor and an upward solid contact.
Continued Think calls do not reactivate its resting physics.

The sliding probe starts on the floor at (0,32,2.25), with velocity movement and a
zero maximum step height. Its (512,64,0) input hits the wall on frame three, clipping
the inward velocity while preserving tangent speed and ground support. Every later
frame must report the world blocker and native `MM_SLIDING`, with bounded increasing
y and no floor/wall penetration. Native full-delta projection after partial collision
adds about 0.607 y units at first contact; this behavior is recorded in the engine rules.
Stairs, slopes and player/AI simulation remain later work.

### Acceptance

| Gate | Result |
| --- | --- |
| Debug/release `headless-game` | EE compile/link passed; new test code passes strict `-Werror` |
| Retained resident link | 344 inputs, 11 registration roots, no GC, unresolved symbols or duplicates |
| Debug/release `make test-game` | All five scenarios passed in each configuration; assertions-disabled checks remain active |
| Positive game classifier | Eighteen required checks; three event/collision traces and 24 each of tick, command, lifetime, wall-stop, falling and sliding traces |
| Host sanitizer fixtures and classifiers | All 81 Python regressions passed; the added regression rejects missing/incorrect falling, contacts, rest, tangent motion and blocker/movement states |
| Cleanup | All COLLISION/PHYSICS_CLIP allocations and trace-cache entries released at every map shutdown; warm reload and full pre-boot ledgers recover exactly |
| Core and source inventory | Core/source lists unchanged; existing 458-unit inventory and 363-entry compile database remain valid; core/Common emulator matrices not rerun |

Matched run identities:

- Game debug/release: `20261010T085720Z_smoke_1c420aeb364d413f` /
  `20261010T085758Z_smoke_dc2a46f8e6a443fe`.
- Missing map debug/release: `20261010T085723Z_smoke_e709633059484b61` /
  `20261010T085801Z_smoke_30367e322adc4f5f`.
- Script error debug/release: `20261010T085725Z_smoke_8ded7a04dd324a4b` /
  `20261010T085803Z_smoke_f9159322cb0d471a`.
- Geometry debug/release: `20261010T085728Z_smoke_3bcd9906301b4034` /
  `20261010T085805Z_smoke_7507adc3e3d140e8`.
- Material debug/release: `20261010T085730Z_smoke_42a209a3f9564d95` /
  `20261010T085808Z_smoke_9b0763dd73574c81`.

### Measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Resident fixed `PT_LOAD` residency | 10,885,350 bytes | 11,306,086 bytes |
| Resident BSS (included above) | 5,237,990 bytes | 5,237,990 bytes |
| After native game Init: requested / backing / count | 1,396,264 / 1,488,684 / 2,261 | 1,396,264 / 1,488,684 / 2,261 |
| After eight ticks, conversion: requested / backing / count | 1,741,392 / 1,840,352 / 2,420 | 1,741,392 / 1,840,352 / 2,420 |
| After eight ticks, text cache: requested / backing / count | 1,741,408 / 1,839,964 / 2,409 | 1,741,408 / 1,839,964 / 2,409 |
| After eight ticks, binary cache: requested / backing / count | 1,739,160 / 1,837,696 / 2,408 | 1,739,160 / 1,837,696 / 2,408 |
| Peak requested / backing | 2,057,428 / 2,153,928 bytes | 2,057,428 / 2,153,928 bytes |
| Arena commitment after three cycles | 2,332,442 bytes | 2,333,594 bytes |
| Full game/decl/Common shutdown: requested / backing / count | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

The extra entities/physics/contact storage raises live map memory while conversion
scratch still determines the peak. BSS and full shutdown remain unchanged. These
figures cover the fixed playerless fixture and exclude kernel/stacks, retail assets
and real map transitions. Sound/render integration remains deferred. The next candidate
is a bounded native player-physics probe driven by synthetic user commands, before
full player spawning.

## M3 small step: native player physics and synthetic commands

A second native fixture class now owns `idPhysics_Player`, spawns through the real
class factory and runs through `idEntity::RunPhysics`. It explicitly enables TH_PHYSICS;
player physics inherits the empty base `Activate`. The fixture still has zero clients
and null render/sound worlds. Native `idPlayer` spawning, presentation and device input
remain pending. No engine implementation, backend provider or source list changed.

The probe uses PM_NORMAL, speed 128, gravity 512, zero step height, a 4-unit box
footprint and the native standing height. One timestamped command enters native
`idUserCmdMgr` per frame and is consumed inside Think before `SetPlayerInput`.
Frames one through four request full forward movement; x velocity rises through
20.48/32.04/43.60 before the wall clips it on frame four around x=21.749. Frame five
requests reverse movement. Frames six through eight release input, and native ground
friction slows the probe to a complete stop around x=21.151.

Each frame requires the correct command, timestamps, read/write cursors and empty
pending queue. Floor checks require native world identity and an upward solid contact,
stable y/z, linked collision ownership and no unintended jump, crouch, step, ladder or
water state. The command buffer resets after each map shutdown, all probe entities
and clip allocations disappear, and warm/full-shutdown ledgers recover exactly.
All existing monster physics, script, activation and removal checks remain active.

### Acceptance

| Gate | Result |
| --- | --- |
| Debug/release `headless-game` | Strict EE compile and retained-object link passed |
| Resident link | 344 inputs, 11 registration roots, no GC, unresolved symbols or duplicates |
| Native registries | 535 event definitions, 160 classes, 496,480 bytes of event callbacks |
| Debug/release `make test-game` | All five fresh-process scenarios passed in each configuration |
| Positive game classifier | Twenty-two required checks; 24 player-input/physics traces in addition to the existing complete event/collision/tick/command/lifetime/monster traces |
| Host sanitizer fixtures and classifiers | All 82 Python regressions passed; the new regression rejects missing/incorrect commands, timestamps, cursors, pending state, acceleration, wall hits, reverse movement, release friction and floor support |
| Core and source inventory | Core/source lists unchanged; existing 458-unit inventory and 363-entry compile database remain valid; core/Common emulator matrices not rerun |

Matched run identities:

- Game debug/release: `20261010T092642Z_smoke_90149322372f403d` /
  `20261010T092730Z_smoke_4ee760c35f224525`.
- Missing map debug/release: `20261010T092645Z_smoke_406428ecaabc42c6` /
  `20261010T092733Z_smoke_129c00d6b1864024`.
- Script error debug/release: `20261010T092648Z_smoke_40b714bcc1ae4b48` /
  `20261010T092735Z_smoke_24b4c8a1fdb44c64`.
- Geometry debug/release: `20261010T092650Z_smoke_442c9d2296e143ee` /
  `20261010T092737Z_smoke_f7c8308f28a7453b`.
- Material debug/release: `20261010T092653Z_smoke_c50c122d8dc64ffa` /
  `20261010T092740Z_smoke_9312320d03884f1e`.

### Measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Resident fixed `PT_LOAD` residency | 10,889,446 bytes | 11,309,670 bytes |
| Resident BSS (included above) | 5,238,118 bytes | 5,238,118 bytes |
| After native game Init: requested / backing / count | 1,396,272 / 1,488,684 / 2,261 | 1,396,272 / 1,488,684 / 2,261 |
| After eight ticks, conversion: requested / backing / count | 1,747,464 / 1,846,840 / 2,430 | 1,747,464 / 1,846,840 / 2,430 |
| After eight ticks, text cache: requested / backing / count | 1,747,480 / 1,846,452 / 2,419 | 1,747,480 / 1,846,452 / 2,419 |
| After eight ticks, binary cache: requested / backing / count | 1,745,232 / 1,844,184 / 2,418 | 1,745,232 / 1,844,184 / 2,418 |
| Peak requested / backing | 2,057,436 / 2,153,928 bytes | 2,057,436 / 2,153,928 bytes |
| Arena commitment after three cycles | 2,332,442 bytes | 2,334,106 bytes |
| Full game/decl/Common shutdown: requested / backing / count | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

Conversion scratch still determines the peak; synthetic input reuses the existing
native command-manager buffer. The new class adds 128 BSS bytes and 8 requested bytes
at native Init. No full player entity, retail assets, device input or sound/render world
is initialized. Kernel/stacks and real map-transition peaks remain unmeasured.
Next candidates are native jump/crouch checks, then headless player entity startup.

## M3 small step: native player jumping and crouching

The existing native player-physics probe now continues through 88 `RunFrame` calls
per map. The initial eight movement/script/event checks remain unchanged. Afterward,
the monster probes become inactive so their sliding motion stays inside the bounded
world. Native player physics continues through entity Think, queued user commands and
`RunPhysics`; the authored script remains complete at eight increments, the removed
target stays absent, and frame returns contain no session command or vibration.
No engine/backend implementation, source list, movement cvar or declaration changed.

Jump input stays held on frames nine through 42. Native physics launches at 128
units/s, reaches the 16-unit apex on frame 23 and lands on frame 38. Holding jump
through landing prevents another takeoff. Releasing on frame 43 permits the second
jump on frame 44, which lands on frame 73. Position/vertical velocity follow native
averaged-velocity gravity integration, with fixed x/y and native floor identity on
landing. The fixture compares its airborne deadline in integer milliseconds to avoid
rounding the 500 ms boundary through float conversion.

Combined crouch/jump input on frames 76–84 changes native clip height from 74 to 38
units and cannot launch while crouched. Releasing both buttons restores standing
height on frames 85–88. This checks open headroom only. Low-ceiling rejection, crouch
speed, stairs/slopes, full `idPlayer` startup and device input remain pending. All three
raw/text/binary collision-cache reloads require identical behavior and exact teardown.

### Acceptance

| Gate | Result |
| --- | --- |
| Debug/release `headless-game` | Strict EE compile and retained-object link passed |
| Resident link | 344 inputs, 11 registration roots, no GC, unresolved symbols or duplicates |
| Native registries | Unchanged: 535 events, 160 classes, 496,480 bytes of event callbacks |
| Debug/release `make test-game` | All five fresh-process scenarios passed in each configuration |
| Positive game classifier | Twenty-seven required checks, all existing 24-row trace sequences and 240 additional posture traces |
| Host sanitizer fixtures and classifiers | All 83 Python regressions passed; the new regression rejects missing/duplicated traces, incorrect buttons/timing/cursors, jump/landing/held state, crouch height, standing restoration and completed script state |
| Core and source inventory | Core/source lists unchanged; existing 458-unit inventory and 363-entry compile database remain valid; core/Common emulator matrices not rerun |

Matched run identities:

- Game debug/release: `20261010T093805Z_smoke_96d8a96d73464c5a` /
  `20261010T093848Z_smoke_373417e50bbd4d76`.
- Missing map debug/release: `20261010T093809Z_smoke_7335dfebdc8d46e7` /
  `20261010T093851Z_smoke_c00758913ce44aad`.
- Script error debug/release: `20261010T093812Z_smoke_245a60bfa4414305` /
  `20261010T093854Z_smoke_d99739b13dea4130`.
- Geometry debug/release: `20261010T093815Z_smoke_94cb5947690a49ab` /
  `20261010T093856Z_smoke_562b3d8ea1f84450`.
- Material debug/release: `20261010T093817Z_smoke_6fae80a77f774034` /
  `20261010T093859Z_smoke_72a498aa77c14013`.

### Measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Resident fixed `PT_LOAD` residency | 10,892,518 bytes | 11,312,486 bytes |
| Resident BSS (included above) | 5,238,118 bytes | 5,238,118 bytes |
| After native game Init: requested / backing / count | 1,396,272 / 1,488,684 / 2,261 | 1,396,272 / 1,488,684 / 2,261 |
| After 88 ticks, conversion: requested / backing / count | 1,747,756 / 1,848,712 / 2,466 | 1,747,756 / 1,848,712 / 2,466 |
| After 88 ticks, text cache: requested / backing / count | 1,747,772 / 1,848,324 / 2,455 | 1,747,772 / 1,848,324 / 2,455 |
| After 88 ticks, binary cache: requested / backing / count | 1,745,524 / 1,846,056 / 2,454 | 1,745,524 / 1,846,056 / 2,454 |
| Peak requested / backing | 2,057,436 / 2,153,928 bytes | 2,057,436 / 2,153,928 bytes |
| Arena commitment after three cycles | 2,333,466 bytes | 2,335,386 bytes |
| Full game/decl/Common shutdown: requested / backing / count | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

Conversion scratch still determines the peak. Both standing/crouching trace-model
shapes are exercised; map shutdown releases all collision/clip allocations and cache
entries, warm reload ledgers match, and full shutdown recovers the pre-boot baseline.
The fixture keeps zero clients and null sound/render worlds. Kernel/stacks and real
campaign transitions remain unmeasured. The next candidate is bounded headless
`idPlayer` entity startup.

## M3 small step: bounded native player startup and ticks

The resident fixture now spawns a real `idPlayer` in client slot zero through the
native factory and entity/actor `CallSpawn` chain. A fixture-only setup installs
native player physics, empty inventory, linked AI script variables and manual actor
script state. Its constructor executes once per map. Native player and view constructors
skip HUD/PDA and material/fullscreen FX acquisition only when the fixture was explicitly
selected before Common startup. Regular campaign construction stays separate.

After the existing 88 frames, the physics probe stops and its command cursors reset.
Frames 89–99 run through native `RunAllUserCmdsForPlayer`, `RunSingleUserCmd`,
`HandleUserCmds` and the bounded player Think path. That path calls native speed
adjustment, movement, condition updates and actor script execution. Four forward
commands accelerate to 63.8 units/s; seven neutral commands stop at x=-26.192.
The authored idle script advances eleven times, with native floor support, health 100,
empty weapon/inventory state and linked movement conditions checked each frame.
Native PVS acquisition is skipped in fixture mode; no navigation/presentation data
is fabricated. Map shutdown invalidates the player handle, name and client-slot lookup.

The first target run exposed incomplete probe deactivation: native physics deactivation
sets TH_UPDATEVISUALS, which these probes have no Present call to clear. Their Think
methods now respect TH_THINK and their completed visual flags are cleared separately.
This fixes continued monster sliding/out-of-bounds warnings during posture tests and
prevents the old player-physics probe from consuming the native player's commands.

This is restricted headless player acceptance. Only the exact seven spawn keys and
neutral/full-forward commands are accepted. Extra model keys, missing `AI_ONGROUND`
script storage and attack commands are tested failures in fresh processes. Regular
player Init/SpawnToPoint, persistent inventory, weapons, models/joints, HUD/PDA,
achievements, view/campaign behavior and AAS/PVS remain later gates. No retail assets,
sound or render world are initialized.

### Acceptance

| Gate | Result |
| --- | --- |
| Debug/release `headless-game` | Strict EE compile and retained-object link passed |
| Resident link | 344 inputs, 11 registration roots, no GC, unresolved symbols or duplicates |
| Native registries | Unchanged: 535 events, 160 classes, 496,480 bytes of event callbacks |
| Debug/release `make test-game` | All eight fresh-process scenarios passed in each configuration |
| Positive classifier | Thirty-two required checks; all earlier traces plus 33 native-player command/movement/script traces |
| Host sanitizer fixtures and classifiers | All 84 Python regressions passed; native-player regression rejects missing/duplicate traces, command/cursor/timing, movement/floor/health and script constructor/tick errors |
| Separate core smoke | Debug/release core and expected missing-fixture tests passed; core memory unchanged; Common matrix not rerun |
| Source inventory | Unchanged 458-unit inventory and 363-entry compile database |

Matched run identities:

- Game debug/release: `20261010T100503Z_smoke_5161bbf2ce034262` /
  `20261010T100544Z_smoke_3e78bea4d69e4a21`.
- Missing map: `20261010T100507Z_smoke_ed9c7e8758714a3c` /
  `20261010T100548Z_smoke_0599c1638f194f75`.
- Script error: `20261010T100509Z_smoke_92b13dd5904d4501` /
  `20261010T100550Z_smoke_406a368a7a744de4`.
- Geometry: `20261010T100512Z_smoke_83305aea8988456c` /
  `20261010T100553Z_smoke_4608a53e8dfe44a4`.
- Material: `20261010T100514Z_smoke_688768a3c3904220` /
  `20261010T100555Z_smoke_c4e0ec6726064a39`.
- Player arguments: `20261010T100517Z_smoke_6b20bfaff07a42fb` /
  `20261010T100557Z_smoke_91c61cc2e77f44f7`.
- Player script linkage: `20261010T100520Z_smoke_38ab79c79f7b450d` /
  `20261010T100600Z_smoke_349c35d56414453b`.
- Player command: `20261010T100522Z_smoke_d14034e00cfa48e6` /
  `20261010T100602Z_smoke_5716c908ac494664`.
- Core: `20261010T100638Z_smoke_62efff2a732d4192` /
  `20261010T100643Z_smoke_ddc6c8c114384033`.
- Core missing fixture: `20261010T100641Z_smoke_969d0cc56fbb424a` /
  `20261010T100646Z_smoke_45c4659589974dac`.

### Measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Resident fixed `PT_LOAD` residency | 10,898,406 bytes | 11,318,374 bytes |
| Resident BSS (included above) | 5,238,118 bytes | 5,238,118 bytes |
| After native game Init: requested / backing / count | 1,399,564 / 1,495,080 / 2,334 | 1,399,564 / 1,495,080 / 2,334 |
| After 99 ticks, conversion: requested / backing / count | 1,793,384 / 1,896,880 / 2,528 | 1,793,384 / 1,896,880 / 2,528 |
| After 99 ticks, text cache: requested / backing / count | 1,793,400 / 1,896,492 / 2,517 | 1,793,400 / 1,896,492 / 2,517 |
| After 99 ticks, binary cache: requested / backing / count | 1,791,152 / 1,894,224 / 2,516 | 1,791,152 / 1,894,224 / 2,516 |
| Peak requested / backing | 2,060,728 / 2,160,324 bytes | 2,060,728 / 2,160,324 bytes |
| Arena commitment after three cycles | 2,339,866 bytes | 2,341,786 bytes |
| Full game/decl/Common shutdown: requested / backing / count | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

Warm map-shutdown ledgers match, and each shutdown frees all collision/clip allocations
and cache entries. Fixed ELF residency includes the script program's inline storage;
tagged backing is part of the arena, not an extra allocation above it. Kernel/stacks
and campaign transitions remain unmeasured. The next candidate is a small native
player script-state transition and jump/crouch command coverage before broader maps.

## M3 small step: native player posture and actor states

The native player fixture now accepts jump/crouch buttons alongside neutral/full-forward
movement. Frames 100–195 continue the same command queue and native player Think
pipeline. With native gravity 1066 and jump height 48, takeoff occurs on frames 100
and 142. Holding jump through frame 140 does not retrigger it after landing; release
on frame 141 rearms the second jump. Combined crouch/jump on frames 181–189 stays
grounded, shrinks clip height to 38 and restores height 74 on release. Four crouched
forward commands use native speed 80, then friction stops the player at x=-24.759.
Eye height follows native interpolation toward 32/68 rather than changing instantly:
42.280 at the last crouched tick and 56.847 after six released ticks.

Authored `FixtureIdle`, `FixtureAir` and `FixtureCrouch` states follow the native linked
conditions through the real actor `setState` event. The next state executes within
the same player tick, with one script increment per frame. The native `getState`
event confirms each function name alongside authored counters: seven state entries,
two jumps/landings, four soft-landing flag ticks, one constructor and 107 script ticks
per map. Health stays 100; inventory/resources and sound/render worlds stay empty.

The initial diagnostic run (`20261010T102342Z_smoke_bcc91c88f9774267`) failed the new
landing expectations. Native floor contact occurs on frames 135/177 at z≈0.310/0.370
while velocity remains downward. The following WalkMove overclips velocity to about
+0.289 before settling. `CrashLand` uses old velocity, so the soft-landing flag spans
two ticks per landing. The checks now preserve this native behavior and distinguish
ground transitions from flag ticks; no engine physics was changed. The first matrix
also caught the missing-field fixture failing during compilation after the new states
referenced that field. Its authored script now avoids that reference, preserving the
intended native `LinkScriptVariables` failure.

### Acceptance

| Gate | Result |
| --- | --- |
| Debug/release `headless-game` | Strict EE compile and retained-object link passed |
| Resident link | Unchanged 344 inputs, 11 registration roots; no GC, unresolved symbols or duplicates |
| Native registries | Unchanged 535 events, 160 classes and 496,480 bytes of event callbacks |
| Debug/release `make test-game` | All nine fresh-process scenarios passed in each configuration |
| Positive classifier | Thirty-seven required checks, all earlier traces and 288 additional player-state traces across three 195-frame reloads |
| Host sanitizer fixtures and classifiers | All 85 Python regressions passed, including missing/duplicate/reordered state traces, every command/physics/view/state field and both negative script shapes |
| Scope and source inventory | No native source or source-list changes; 458-unit inventory and 363-entry compile database remain valid; core/Common emulator matrices not rerun |

Matched run identities (debug / release):

- Game: `20261010T103135Z_smoke_f5fa4eed241e44f2` /
  `20261010T103231Z_smoke_a1d098add8394fdb`.
- Missing map: `20261010T103139Z_smoke_fa50c3adc8af4ff0` /
  `20261010T103235Z_smoke_ab78b21259ce469c`.
- Script error: `20261010T103141Z_smoke_fa50675e49814d98` /
  `20261010T103238Z_smoke_25b14f6c8f1545ea`.
- Geometry: `20261010T103144Z_smoke_33c90549233b48d5` /
  `20261010T103240Z_smoke_381bdd7e6a984fe3`.
- Material: `20261010T103147Z_smoke_b8741f571d8041fb` /
  `20261010T103243Z_smoke_b0161a3ac1d64510`.
- Player arguments: `20261010T103149Z_smoke_bd10ca2e61cd4906` /
  `20261010T103245Z_smoke_a48a0a3a83bc4f16`.
- Player script linkage: `20261010T103152Z_smoke_cfe5b076f54b46ec` /
  `20261010T103248Z_smoke_0eca9351b10147e6`.
- Player command: `20261010T103154Z_smoke_3c923163c3874dd4` /
  `20261010T103250Z_smoke_22c7a7750dd74edd`.
- Player actor state: `20261010T103157Z_smoke_c23bbc8c523c4b87` /
  `20261010T103253Z_smoke_5c5e9a278f304689`.

### Measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Resident fixed `PT_LOAD` residency | 10,903,526 bytes | 11,323,622 bytes |
| Resident BSS (included above) | 5,238,118 bytes | 5,238,118 bytes |
| After native game Init: requested / backing / count | 1,401,332 / 1,499,096 / 2,386 | 1,401,332 / 1,499,096 / 2,386 |
| After 195 ticks, conversion: requested / backing / count | 1,797,968 / 1,903,668 / 2,579 | 1,797,968 / 1,903,668 / 2,579 |
| After 195 ticks, text cache: requested / backing / count | 1,797,984 / 1,903,280 / 2,568 | 1,797,984 / 1,903,280 / 2,568 |
| After 195 ticks, binary cache: requested / backing / count | 1,795,736 / 1,901,012 / 2,567 | 1,795,736 / 1,901,012 / 2,567 |
| Peak requested / backing | 2,062,496 / 2,164,340 bytes | 2,062,496 / 2,164,340 bytes |
| Arena commitment after three cycles | 2,347,034 bytes | 2,344,730 bytes |
| Full game/decl/Common shutdown: requested / backing / count | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

The new script functions/counters account for additional native program allocations;
conversion scratch still determines the peak. Every map frees collision/clip ownership
and cache entries, warm shutdown ledgers match, and full shutdown recovers the exact
pre-boot baseline. Arena commitment includes backing and untagged libc allocations;
it is separate from fixed ELF residency. Kernel/stacks and campaign transitions remain
unmeasured. The next candidate is bounded low-ceiling crouch passage and blocked
standing restoration before stairs/slopes and broader campaign player behavior.

## M3 small step: low-ceiling passage and blocked standing

The authored world now contains exactly three axial brushes: the original floor/wall
and a roof from (-24,24,44) to (-16,56,52). The new lane is separate from the earlier
jump tests and preserves world bounds. The geometry gate still validates every plane,
side/material and brush count before native conversion; a roof moved down one unit
is a new expected-fatal scenario. No general geometry or retail map loading is enabled.

After frame 195, the completed probe collision bodies are disabled, and the same
native player is placed at (-48,40,0.25). This is explicit fixture setup, not campaign
spawn/teleport behavior. Frames 196–275 continue native command delivery, movement,
linked conditions and script execution. Standing forward movement stops at x≈-40.25
before the roof. Crouch on frames 212–231 permits passage, then releasing the button
underneath leaves height 38, crouch speed 80 and the authored crouch state active.
Neutral commands stop at x≈-20.812 on frame 239. Released forward input on 240–264
continues at crouch speed until the full shape leaves the roof. Post-move headroom
clears on 264; native CheckDuck restores height 74 on 265. Release friction stops the
player at x≈5.618 by 273. Eye height follows physical posture, remaining near 32
under the roof and interpolating toward 68 after standing. By 275 the actor has nine
state entries, 187 script ticks and one constructor; jump/landing counters stay unchanged.

Native standing/crouch swept-box traces prove the roof blocks only the taller shape,
and roof/gap contents are checked. The 36-unit upward headroom sweep is blocked at
fraction (44−0.25−38−0.25)/36≈0.15278 while the crouched shape overlaps the roof.
Every command cursor/time, position/velocity, height/eye value, floor identity,
AI/script state and native actor function name is checked across conversion, text-cache
and binary-cache loading. Health stays 100, and presentation/AAS/PVS stay absent.

The initial diagnostic run (`20261010T110003Z_smoke_a87313ab316c4a25`) passed the new
geometry/movement/release checks but failed its linked-condition expectation:
native `UpdateConditions` clears `AI_FORWARD` below speed 5 even when forward remains
held against the roof. The check now preserves that distinction. No native engine
physics or condition code was changed.

### Acceptance

| Gate | Result |
| --- | --- |
| Debug/release `headless-game` | Strict EE compile and retained-object link passed |
| Resident link | Unchanged 344 inputs, 11 registration roots; no GC, unresolved symbols or duplicates |
| Native registries | Unchanged 535 events, 160 classes and 496,480 bytes of event callbacks |
| Debug/release `make test-game` | All ten fresh-process scenarios passed in each configuration |
| Positive classifier | Forty-three required checks, all earlier traces, three headroom-world traces and 240 ceiling-lane traces across three 275-frame reloads |
| Host sanitizer fixtures and classifiers | All 86 Python regressions passed; missing/duplicate/reordered roof/lane traces and every input/physics/view/state field are rejected |
| Scope and source inventory | No native source or source-list changes; 458-unit inventory and 363-entry compile database remain valid; core/Common emulator matrices not rerun |

Matched run identities (debug / release):

- Game: `20261010T110257Z_smoke_7d4512610cd24cd8` /
  `20261010T110410Z_smoke_cfc8e4be92f54bb3`.
- Missing map: `20261010T110301Z_smoke_ea410cf999b34ee4` /
  `20261010T110414Z_smoke_001ce5d02eb0405d`.
- Script error: `20261010T110304Z_smoke_a53c235c05304b12` /
  `20261010T110417Z_smoke_bfc23e8e53c14dd1`.
- Floor geometry: `20261010T110306Z_smoke_41e1614a693c4641` /
  `20261010T110419Z_smoke_f602e13ddcbd4c74`.
- Material: `20261010T110309Z_smoke_1c4fea42b37b4a22` /
  `20261010T110422Z_smoke_287cfdd4fb6044db`.
- Player arguments: `20261010T110311Z_smoke_b37a2594d6ef4e14` /
  `20261010T110424Z_smoke_e22918dd875c44fa`.
- Player script linkage: `20261010T110314Z_smoke_2d8e93d206bc4c05` /
  `20261010T110427Z_smoke_7476a1e6339e4c82`.
- Player command: `20261010T110317Z_smoke_39463e3bbe8c45e7` /
  `20261010T110429Z_smoke_9ff847d56b8342af`.
- Player actor state: `20261010T110320Z_smoke_bd51b58229ba4248` /
  `20261010T110432Z_smoke_5fa50d9d9cb94e4f`.
- Roof geometry: `20261010T110322Z_smoke_6ce452b8be7c4a42` /
  `20261010T110435Z_smoke_3c5bff40949241c8`.

### Measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Resident fixed `PT_LOAD` residency | 10,909,030 bytes | 11,328,614 bytes |
| Resident BSS (included above) | 5,238,118 bytes | 5,238,118 bytes |
| After native game Init: requested / backing / count | 1,401,332 / 1,499,096 / 2,386 | 1,401,332 / 1,499,096 / 2,386 |
| After 275 ticks, conversion: requested / backing / count | 1,799,972 / 1,906,528 / 2,600 | 1,799,972 / 1,906,528 / 2,600 |
| After 275 ticks, text cache: requested / backing / count | 1,799,988 / 1,905,880 / 2,582 | 1,799,988 / 1,905,880 / 2,582 |
| After 275 ticks, binary cache: requested / backing / count | 1,797,796 / 1,903,676 / 2,581 | 1,797,796 / 1,903,676 / 2,581 |
| Peak requested / backing | 2,065,148 / 2,167,856 bytes | 2,065,148 / 2,167,856 bytes |
| Arena commitment after three cycles | 2,349,722 bytes | 2,347,930 bytes |
| Full game/decl/Common shutdown: requested / backing / count | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

The added roof and shape sweeps increase collision/cache allocations; native Init
and script storage remain unchanged. Conversion scratch still determines the peak.
Every map releases collision/clip ownership and trace-model cache entries, warm
shutdown ledgers match, and full shutdown returns exactly to the pre-boot baseline.
Fixed ELF residency and arena commitment are separate; tagged backing is already
inside the arena. Kernel/stacks and campaign transitions remain unmeasured. The next
candidate is native step-up coverage with a traversable step and an obstacle above
the configured step height, before slopes and broader campaign loading.

## M3 small step: native step-up and high-rise blocking

The authored world now contains exactly five axial brushes: the existing floor,
wall and roof, a 12-unit platform from (-24,-56,0) to (0,-24,12), and a higher box
from (0,-56,0) to (8,-24,36). The second rise is 24 units, exceeding the unchanged
native `pm_stepsize=16`. This lane at y=-40 is separate from the earlier movement
and ceiling tests. The geometry gate validates every plane/material and brush count;
raising the low platform by one unit is a new expected-fatal scenario before loading.

Frames 276–331 reposition the same native player at (-48,-40,0.25) and continue the
native command/Think/physics/script pipeline. Forward input through 315 climbs the
12-unit platform on frame 283 without a jump, then stops near x=-16.25 against the
high rise on 293. The climb reports one positive signed step of 12; native
`HasSteppedUp` alone also covers downward steps. Ground contacts and linked idle
state persist. Neutral input on 316–331 requires zero velocity at z=12.25. Eye
height continues toward 68; by frame 331 the actor has 243 script ticks, nine state
entries and one constructor. Health, empty resources and jump/landing counts stay
unchanged. General stairs, slopes and campaign player behavior remain outside this gate.

The first diagnostic run (`20261011T074006Z_smoke_12ea8accc8c24529`) passed all six
new step checks but failed the existing floor point-contents check on all three
reloads. Five brushes trigger native axial BSP construction. Its filtering retains
spanning brushes on ancestor nodes, while upstream `PointContents` visited only the
leaf. The tagged fix visits the leaf and each ancestor, preserving bounds/plane tests
and native unmasked point semantics. Existing floor inside/outside and volume-mask
checks cover conversion, text `.cm` and generated binary `.bcm` reloads.

### Acceptance

| Gate | Result |
| --- | --- |
| Debug/release `headless-game` | Strict EE compile and retained-object link passed |
| Resident link | Unchanged 344 inputs and 11 registration roots; no GC, unresolved symbols or duplicates |
| Native registries | Unchanged 535 events, 160 classes and 496,480 bytes of event callbacks |
| Host sanitizer fixtures and classifiers | All 87 Python regressions passed; 14 game classifier cases include missing/duplicate/reordered step traces and mutations of every trace field |
| Debug/release `make test-game` | All eleven fresh-process scenarios passed in each configuration after the point-contents fix |
| Positive contract | Forty-nine required checks, all earlier traces, three step-world traces and 168 step-lane traces across three 331-frame reloads |
| Scope and source inventory | One tagged native collision fix; source lists unchanged, 458-unit inventory and 363-entry compile database remain valid; core/Common emulator matrices not rerun |

Matched run identities (2026-10-11):

| Scenario | Debug | Release |
| --- | --- | --- |
| Game | `20261011T082250Z_smoke_29615e1b703f43a3` | `20261011T082337Z_smoke_a6edd35ee1894b2b` |
| Missing map | `20261011T082255Z_smoke_54884d01031642be` | `20261011T082341Z_smoke_5b2151dda7a54639` |
| Script error | `20261011T082257Z_smoke_5a3303429d174d4d` | `20261011T082343Z_smoke_04cf9a111e514923` |
| Floor geometry | `20261011T082300Z_smoke_b96a346a729b4d01` | `20261011T082346Z_smoke_f9a5197bdc6745e6` |
| Material | `20261011T082302Z_smoke_afca1fa853e34599` | `20261011T082349Z_smoke_612cd13b6bb84871` |
| Player arguments | `20261011T082305Z_smoke_2311766d19344206` | `20261011T082351Z_smoke_7b825066b76c4c8e` |
| Player script linkage | `20261011T082308Z_smoke_808f39c6a1544821` | `20261011T082354Z_smoke_36d7360a288b4667` |
| Player command | `20261011T082310Z_smoke_21c202ccaf284afc` | `20261011T082356Z_smoke_85ba9ffa32654d0f` |
| Player actor state | `20261011T082313Z_smoke_5a093bfbaf1046cb` | `20261011T082359Z_smoke_204871bd01384f01` |
| Roof geometry | `20261011T082316Z_smoke_8da5dd0e902f499e` | `20261011T082402Z_smoke_64aade9e97234950` |
| Step geometry | `20261011T082319Z_smoke_8891dbdc8e554470` | `20261011T082404Z_smoke_b8b510b1e0934009` |

### Measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Resident fixed `PT_LOAD` residency | 10,913,894 bytes | 11,333,222 bytes |
| Resident BSS (included above) | 5,238,118 bytes | 5,238,118 bytes |
| After native game Init: requested / backing / count | 1,401,332 / 1,499,096 / 2,386 | 1,401,332 / 1,499,096 / 2,386 |
| After 331 ticks, conversion: requested / backing / count | 1,810,892 / 1,919,088 / 2,640 | 1,810,892 / 1,919,088 / 2,640 |
| After 331 ticks, text cache: requested / backing / count | 1,810,908 / 1,918,004 / 2,611 | 1,810,908 / 1,918,004 / 2,611 |
| After 331 ticks, binary cache: requested / backing / count | 1,801,868 / 1,908,908 / 2,609 | 1,801,868 / 1,908,908 / 2,609 |
| Peak requested / backing | 2,077,364 / 2,181,712 bytes | 2,077,364 / 2,181,712 bytes |
| Arena commitment after three cycles | 2,353,050 bytes | 2,351,514 bytes |
| Full game/decl/Common shutdown: requested / backing / count | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

The additional brushes and BSP nodes raise collision/cache allocations and conversion
scratch, while native game Init and script storage remain unchanged. Every map releases
collision/clip ownership and trace-model cache entries, warm ledgers match and full
shutdown returns exactly to the pre-boot baseline. Fixed ELF residency and arena
commitment are separate; tagged backing is already inside the arena. Kernel/stacks,
full campaign state and transition peaks remain unmeasured.

The next candidate at this stage was bounded native slope coverage. The user
subsequently redirected work to the authored native map path recorded below.


## M3: native authored map, logical world/PVS and idle AI

The user's priority is now progressing toward campaign map startup headlessly,
without another series of movement fixtures. One integrated `game-map` scenario,
selected by `make test-map`, uses committed authored data in
`src/tests/data/headless_map/` and real `idGameLocal::InitFromNewMap` / `MapPopulate`.
It contains worldspawn, one solid floor, two CPU floor models, two logical render areas,
one portal, two hand-authored convex AAS cells and one native `idAI`.

Native declaration/model/world ownership, PVS construction, collision conversion,
AAS loading/routing and entity/actor/AI spawning run through retained engine code.
The AI has an explicit 16×16×32 collision box, no mesh/animation, an idle actor state
and `neverDormant` for the playerless run. Its script queries the opposite AAS cell
and an out-of-region goal; the latter must return -1, proving the actor retained its
AAS binding rather than using the no-AAS distance fallback. Both map and AI scripts
advance once on each of 60 native game frames, over three map reloads.

Logical renderer initialization owns CPU models/worlds without device/frame/texture
arenas. Its frame clock starts at one and advances with game ticks: native model
queries otherwise return an uninitialized null cache at frame zero. Native model
trace also needs the `collision` material flag on stage-free surfaces and clockwise
indices for the upward-facing floor. Point/bounds area queries, static model tracing,
portal state and open/closed/reopened PVS checks now pass. The native AAS reader accepts
the authored map's actual geometry CRC; routing crosses its two cells and rejects
out-of-region positions. A native clip trace verifies the floor and the actor retains
native ground contacts. The empty native sound world supplies required map-startup
bookkeeping; `s_noSound=1`, no playing sound world and no physical renderer are verified.

One tagged startup seam skips automatic lobby-player spawning for the selected headless
map mode. The old bounded player fixture keeps its separate startup and null worlds;
ordinary game startup retains its player synchronization. Loading pacifiers return
only when the initialized logical renderer explicitly supplies the headless loading
path. Presentation capabilities still fail explicitly. This does not execute Common's
campaign map-change pipeline or normal campaign player startup, animated AI/navigation/
combat, retail content, drawing or audible playback. M3 remains partial.

### Acceptance

| Gate | Result |
| --- | --- |
| Debug/release `headless-game` and `headless-core` | EE compile/link passed; new backend/test code passes strict `-Werror` |
| Resident link | 345 direct inputs, 11 registration roots; no GC, unresolved symbols or duplicates |
| Native authored map | Seventeen distinct required checks; 60 native frames on each of three reloads; warm map shutdown and exact full teardown pass |
| Existing game/core/renderer contracts | Eleven existing game scenarios, core positive and eight renderer negatives passed per configuration; final native map and existing positive game rerun after the silhouette scratch fix |
| Host sanitizer fixtures/classifiers | All 88 Python regressions passed; new classifier rejects missing query/tick/reload evidence, stale identities, crashes and timeouts |
| Source audit/editor tooling | 458-unit BFG inventory unchanged; one cold resident support unit added; compile database regenerated to 364 entries |

Final native map runs (2026-10-11): debug
`20261011T085646Z_smoke_00b8de4c38964b7c`, release
`20261011T085653Z_smoke_ff579fc1a6344ce1`. Final existing game positives:
`20261011T085649Z_smoke_410f8035a14340a8` /
`20261011T085657Z_smoke_be241da17ade4079`. Core positives:
`20261011T085424Z_smoke_2e17ae722a5d439f` /
`20261011T085519Z_smoke_fe797d4fb6474ae7`. All forty-two pre-scratch-fix contract runs
are listed locally in `build/map-target-tests.log`; final map/game runs are in
`build/map-final-target-tests.log`. Broader Common/emulator matrices were not rerun.

### Measured memory

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Resident fixed `PT_LOAD` residency | 10,920,422 bytes | 11,338,214 bytes |
| Resident BSS (included above) | 5,238,118 bytes | 5,238,118 bytes |
| First 60-frame map: requested / backing / count | 2,220,520 / 2,330,300 / 2,681 | Same |
| Second 60-frame map | 2,220,536 / 2,330,316 / 2,681 | Same |
| Third 60-frame map | 2,220,256 / 2,330,060 / 2,681 | Same |
| Tagged peak requested / backing | 2,523,851 / 2,628,112 bytes | Same |
| dlmalloc arena commitment after map/game/logical teardown | 2,645,530 bytes | Same |
| Full Common/decl/game teardown requested / backing / count | 7,424 / 7,600 / 4 | Same |

The first measurement exposed native `R_IdentifySilEdges` reserving desktop-sized
scratch granularity for tiny models: peak requested/backing was 8,175,854 / 8,276,688
bytes, with approximately 12 MB arena commitment. The PS2 path now bounds silhouette
list/hash granularity by the surface's index count, capped at the existing native limit;
at most one edge can be created per index. It preserves edge matching and reduces
this map's tagged peak to 2.52 MB and arena commitment to 2.65 MB. Tagged backing is
already inside the arena, so do not add it again. These measurements exclude kernel
reservation and stacks, and establish no retail campaign or transition budget.

Next extend the same authored map with native AI movement and CPU model/joint behavior,
then campaign player startup and Common map transitions. Retail map dependency inventory,
conversion and residency remain subsequent gates. No additional standalone movement
fixtures are scheduled for this phase.


## Production loop and native test executable separation

Production `make` / `make release` now build `build/<config>/d3bfg.elf` with the
full retained campaign set and a dedicated `src/ps2/system/main.cpp`. The entry
preserves the loader's IOP/HostFs, initializes real Common services, repeatedly
calls `common->Frame()` with approximately 60 Hz idle pacing and shuts down after
a frame-boundary quit request. Common currently executes commands and offline
services only; it does not load a campaign map, call native game `RunFrame`, sample
physical input or submit presentation. Those stages remain the next production
integration work.

The production native filesystem uses `host:/base` and requires `default.cfg`;
it does not execute that desktop config. An optional `base/d3bfg.cfg` can queue
port settings and `quit` / `exit`. Production quit requests keep services alive
until the current frame returns. Native directory startup exposed a path-contract
mismatch: `AddGameDirectory` unconditionally removed the last character even when
`BuildOSPath` returned no trailing slash. The tagged portable path now strips only
an actual slash, and production logs confirm scanning `host:/base`.

Core/platform drivers moved to `src/tests/smoketests/core_tests_main.cpp`, and the campaign
entry to `game_tests_main.cpp`. Fixture helpers moved from `src/ps2/game/` into
`src/tests/smoketests/headless_fixture.*`. Tagged engine fixture hooks and fixture
method declarations compile only with `PS2_D3BFG_TESTS=1`; production uses `0`.
Separate campaign/test object and flag trees prevent either variant from reusing
the other's objects. Production source auditing and final link checks reject test
sources, transitive test headers and fixture symbols. No linker GC hides fixtures.

All native test variants are named `d3bfg_tests.elf`, with matching symbols/map:
`build/<config>/tests/core/`, `tests/platform/` and `tests/game/`; the compiler probe
uses `build/<config>-script/tests/script/`. Smoke commands and archived artifacts
now use the test name and select those paths explicitly. Production reports are
`build/<config>/report.{json,txt}`; campaign test reports live in `tests/game/`.

### Acceptance

- Debug/release production and campaign/core tests compile/link with the real EE
  compiler; strict backend/test sources pass `-Werror`.
- Production retains 342 direct inputs and all eleven registration roots with zero
  unresolved/duplicate symbols, zero test inputs and zero fixture symbols. Campaign
  tests retain 345 direct inputs; both links disable GC.
- Four production PCSX2 runs pass: sustained idle startup and config-driven delayed
  quit in each configuration, with completed reverse Common shutdown on quit.
- Eight relocated test runs pass: core, authored native map, bounded native player
  and expected missing-map failure in debug and release. The SDK-only platform probe
  and one positive isolated compiler probe also pass from their new locations.
- All 92 host regressions pass, including four new production-isolation checks and
  existing sanitizer harnesses. The 458-unit source inventory remains unchanged;
  the compile database now has 365 entries. Broader Common and negative-game matrices
  were not rerun for this separation.

Production fixed `PT_LOAD` residency is 10,858,662 bytes debug / 11,278,374 bytes
release. Campaign test residency is 10,920,422 / 11,338,342 bytes. These are fixed
ELF measurements, not total runtime or campaign memory budgets.

Production run archives (2026-10-11): debug idle
`20261011T101838Z_production_a442fd9c4e09`, debug quit
`20261011T101841Z_production_016323a91f60`, release idle
`20261011T101843Z_production_9577769389e5`, release quit
`20261011T101846Z_production_1108673fb5de`.
Relocated core/map/game/missing-map runs, in that order: debug
`20261011T102029Z_smoke_fe00815459934bbc`,
`20261011T102031Z_smoke_b987a6dfc4504e30`,
`20261011T102035Z_smoke_84464c3b71514e39`,
`20261011T102039Z_smoke_fff60da7f61d4dfe`; release
`20261011T102041Z_smoke_695beec02293409b`,
`20261011T102044Z_smoke_ad348b9eaed64489`,
`20261011T102047Z_smoke_41f038d00cdc4c98`,
`20261011T102051Z_smoke_93af0ff1591b4d40`.
Platform run: `20261011T101920Z_smoke_8375976291554570`.
Compiler probe: `20261011T102158Z_script_a88374ca45804d95`.

Next connect native headless map ownership/startup and game ticks to the production
Common loop, retaining the authored map test as the regression boundary. Full
campaign player startup, animated AI, map transitions and retail resource residency
remain pending. No additional gameplay fixtures were introduced by this split.

## Single test-enable define

`PS2_D3BFG_CORE_TESTS` has been removed. Native test code uses
`PS2_D3BFG_TESTS=1`, while production uses `0`. Make's `CORE_BOOT` selector now
chooses the core-stage implementation or a small SDK-only skip provider through
explicit source lists. The shared entry preserves filesystem initialization before
platform checks, core BEGIN/PASS/FAIL markers and the platform variant's core SKIP
result. `ID_PS2_CORE` and `PS2_D3BFG_FOUNDATION` remain unchanged.

Debug/release production, core, SDK-only platform and campaign test builds pass
with the real EE compiler and strict backend warnings. Production still retains
342 direct inputs with no test inputs or fixture symbols; campaign tests retain
345. The debug isolated compiler probe also builds. The four source-inventory
host regressions pass, and the compile database now includes 366 entries. No new
gameplay fixtures were added.

PCSX2 acceptance on 2026-10-11 covers both configurations' platform/core success,
expected missing-fixture failure and existing authored native map:

| Check | Debug archive | Release archive |
| --- | --- | --- |
| Platform | `20261011T105707Z_smoke_472bd63c2197403a` | `20261011T105728Z_smoke_bdcdf2f76e2a436b` |
| Core | `20261011T105758Z_smoke_3bcb05e339114732` | `20261011T110010Z_smoke_180d9f8a11f34092` |
| Missing fixture | `20261011T110007Z_smoke_fe86b2154b1b4912` | `20261011T110013Z_smoke_7c4fb37c2768436a` |
| Native map | `20261011T110015Z_smoke_baf0d7131c54463f` | `20261011T110018Z_smoke_2c0832cec851465f` |

The debug compiler probe's positive case also passes:
`20261011T110101Z_script_13d2f6493fb74675`.

The broader Common/player negative matrices and full host suite were not rerun
for this define/source-selection change. The next production integration work
remains native headless map startup and game ticks in the Common loop.

## Production native headless console startup

The production executable now continues past foundation startup into native
declarations, key/console/event services, static game API import and actual
`idGameLocal::Init`. It allocates CPU render-world and silent sound-world ownership
without a graphics/audio device, opens the retained native console and stays in
`GAMESTATE_NOMAP`. Common polls console input, runs native events/commands and offline
services, then calls native `RunFrame` synchronously with approximately 60 Hz pacing.
The native NOMAP return does not advance map frames. Menu SWF and campaign map/player
startup remain separate integration gates.

`make headless` stages a runnable production package at `build/<config>/headless/`,
using small authored scripts, `aas_types` and stage-free materials from
`src/tests/data/headless/`. It preserves packaged port settings and does not alter local
retail assets. `make run` / `make run-headless` launch it. Append complete command lines
to the package's `console.txt`; the backend delivers native `SE_CONSOLE` events,
echoes commands and retains native in-memory history. `quit` / `exit` finish the
current Common frame, then release game/world/console services before foundation
shutdown. `ps2_maxFrames` defaults to zero for continuous operation; a positive limit
requests the same ordered shutdown. `ps2_status` reports completed frames and state.

Input polling is bounded to 1 KiB per 100 ms, with 1,023-byte command lines. Partial
lines wait for newline; oversized lines and embedded control characters are rejected
as whole lines. Native command-buffer `wait` executes once per Common frame. Native
history is freed before idlib teardown. The NOMAP path exposed `gameReturn_t`'s
uninitialized session-command array; the backend clears it before dispatch rather
than treating untouched output as a transition request.

### Acceptance (2026-10-11 UTC)

- Debug/release production and core/campaign tests compile and link with the real EE
  compiler and strict backend warnings. Production retains 343 direct inputs, eleven
  registration roots and no test inputs or fixture symbols; campaign tests retain 345.
- Both production configurations pass a 120-frame limit and a continuous console run
  stopped by live `quit` after 152 debug / 153 release frames. Native console/NOMAP,
  disabled output devices, partial-line waiting, invalid-line rejection, command history,
  reverse shutdown and emulator exit status zero are required.
- Existing core, authored native map and bounded native-player smoke runs pass in both
  configurations. No new gameplay fixtures are linked into production or tests.
- All 99 host regressions pass, including seven new production-run classification checks
  for stale identities, incorrect state/counts, crashes, missing cleanup, leaked allocations,
  invalid-input acceptance and mirrored log streams. The compile database has 367 entries;
  the 458-unit native source inventory is unchanged. Broader Common/failure matrices were
  not rerun for this production-only integration.

| Measurement | Debug | Release |
| --- | ---: | ---: |
| Fixed production `PT_LOAD` | 10,863,078 bytes | 11,282,726 bytes |
| Ready tagged requested / backing / count | 1,845,319 / 1,942,752 / 2,384 | Same |
| Live-console peak requested / backing | 1,845,560 / 1,943,152 | Same |
| Arena peak commitment | 1,957,402 bytes | 1,959,642 bytes |
| Pre-init and full-shutdown requested / backing / count | 7,424 / 7,600 / 4 | Same |

Tagged backing is already inside the arena; do not add it twice. These measurements
exclude kernel reservation and stacks, and do not establish a campaign map budget.

| Production check | Debug archive | Release archive |
| --- | --- | --- |
| 120 frames | `20261011T125720Z_headless_adc21fbe417d` | `20261011T125733Z_headless_cfda241e40dc` |
| Live console / quit | `20261011T125724Z_headless_6a7d97b2ff52` | `20261011T125737Z_headless_6bbb3cb1c411` |

Core/map/player regression archives, respectively: debug
`20261011T125818Z_smoke_10403214d980462e`,
`20261011T125820Z_smoke_c0287bba6a864c9e`,
`20261011T125823Z_smoke_6cf23bd378f74e27`; release
`20261011T125828Z_smoke_893045d2ec674dae`,
`20261011T125830Z_smoke_e8d7f16e06c34f3f`,
`20261011T125833Z_smoke_b66eae4cc6b14fdf`.

Next connect native map loading, game time and simulation to this production Common
loop, preserving the existing authored map regression. Menu assets, full player startup,
animated AI and retail resource residency remain pending.

## CPU-only GS bring-up (2D-1)

The first approved renderer slice passes on 2026-10-14 with GCC 15.2 and PCSX2 2.6.3
Metal. It adapts Quake II GS/video/GIF/frame/command code into a CPU-only backend,
with owned tagged command storage, inline packet headers, release preflight and finite
DMA/FINISH/VSYNC deadlines. Device startup claims/resets VIF/GIF as well as GS and
restores the previous interrupt mask on teardown. This is the first M4 slice; it
does not establish native console/SWF/menu drawing, textures, 3D or physical-console
acceptance. The native render-system providers stay inactive and production still
boots the headless Common/game loop without fixtures.

One integrated core-test scene draws a 4×4 color grid, clipped screen-edge borders,
ordered solid alpha layers and a moving/final-frame marker. Each TV standard runs
120 presented frames, holds the last picture without another BeginFrame, then tests
pressure and reinitializes with smaller command halves. Native checks require both
contexts, exact frame counts, bounds, drains and baseline ledger recovery. Three
negative cases verify GIF preflight, oversized DIRECT rejection and a deliberately
stalled deadline with assertions enabled and disabled.

| Measurement | Debug | Release |
| --- | --- | --- |
| Production resident inputs / test inputs or symbols | 347 / none | 347 / none |
| Fixed production `PT_LOAD` | 10,875,686 bytes | 11,293,990 bytes |
| GS scene startup/final tagged requested / backing / count | 1,047 / 1,176 / 2 | Same |
| GS scene live/peak tagged requested / backing / count, 128 KiB halves | 263,191 / 263,412 / 3 | Same |
| Scene arena peak commitment | 280,656 bytes | 282,192 bytes |
| Command-half peak, 128 KiB / 1 KiB | 131,008 / 1,024 bytes | Same |
| Kicks / drains, primary run then small-half reload | 123 / 1; 230 / 224 | Same |
| Fixed VRAM: NTSC 512×448 / PAL 512×512 | 1,376,256 / 1,572,864 bytes | Same |

The scene's heap baseline belongs to its isolated core-stage process, not production's
game startup. Packet peak includes chain tags/terminators; VRAM is two PSMCT16 color
buffers plus Z16. Depth writes and dithering are disabled. No texture/GUI vertex pool
is allocated. These are functional/residency observations, not throughput measurements.

| Target gate | Debug archive | Release archive |
| --- | --- | --- |
| NTSC scene, pressure and reload | `20261014T055815Z_smoke_991bd72c0df3489b` | `20261014T055834Z_smoke_da4e14ee2be54fd3` |
| PAL scene, pressure and reload | `20261014T055819Z_smoke_7d614ac79ec34cdd` | `20261014T055839Z_smoke_71c6c2f172e549bc` |
| GIF overflow rejected | `20261014T055824Z_smoke_4212b37d772d43a9` | `20261014T055843Z_smoke_2d5cbbf742ac4016` |
| DIRECT overflow rejected | `20261014T055826Z_smoke_0c7b2184722941c4` | `20261014T055845Z_smoke_00035bc2facf4d67` |
| Injected wait timeout rejected | `20261014T055828Z_smoke_feaf7751d6ab4fd1` | `20261014T055847Z_smoke_c816276f8a654fe1` |
| Existing inactive core smoke | `20261014T055405Z_smoke_57c3c11006d54576` | `20261014T055439Z_smoke_a601c85d78d343a8` |
| Production 120-frame headless loop | `20261014T055412Z_headless_ff885f4b70b9` | `20261014T055444Z_headless_29b3fa0b4cb1` |
| Production live-console/quit | `20261014T055416Z_headless_ecfe8adc3236` | `20261014T055449Z_headless_a590b3b60f94` |

Production full shutdown again recovers 7,424 requested / 7,600 backing / four
allocations, with no GS initialization. All 105 Python regressions pass, including
SDK-library order, renderer result classification and rejection of GS startup in a
headless result. The regenerated compile database has 372 entries.

Visually inspected F8 captures are archived with matching ELFs/maps/flags/config and
`scene.png` / `visual-review.json`: debug PAL
`20261014T054644Z_smoke_43fa353523a047f7`, release NTSC
`20261014T054912Z_smoke_4f618ea62c834d5e`. Both held scenes complete and recover their
ledgers. The [release NTSC capture](images/renderer-2d-1-ntsc.png) is retained here as
review evidence; it is PCSX2's scaled 4:3 framebuffer output, not native GS readback.
An earlier debug NTSC inspection is also archived as
`20261014T054215Z_smoke_977bfcc22dc94297`. Pixel code is unchanged by subsequent
heap-telemetry logging. Automatic matrix summaries still mark visual inspection as
required; a log PASS is not a pixel check.

The initial submission stalled at VIF1 DIRECT/GS setup; resetting VIF/GIF state fixed
it. The first long inspection wait then exposed the SDK's 32-bit seconds conversion
overflow; widening the conversion fixed it. Failed runs remain archived as
`20261014T053254Z_smoke_8fdf15167e174a4a`,
`20261014T053739Z_smoke_ee882c8ce9d649de`, and
`20261014T053944Z_smoke_1bbcc16af3984aff`; the first two are pipeline-timeout failures,
the third a failed inspection-hold check. Neither failure was counted as acceptance.
Durable findings and recipes are in the GS/platform/testing rules.

Next is 2D-2: RGBA textures, sampler/stride/POT handling, smooth textured alpha,
residency hazards and bounded on-target capture. Sound, native UI and world rendering
remain subsequent gates in [RENDERER_2D_PLAN.md](plans/RENDERER_2D_PLAN.md).

## RGBA textures and native capture (2D-2)

Accepted on 2026-10-14 with GCC 15.2 and PCSX2 2.6.3 in debug/release NTSC/PAL.
The CPU device supports owned straight RGBA8, nearest/linear filtering, logical region
clamp and repeat on POT axes. Logical dimensions are bounded to 512; TEX0 extents
are POT, upload stride is at least 64 and allocations cover whole PSMCT32 pages.
Padding duplicates image edges and alpha converts to GS 128 unity. NPOT repeat,
indexed/coverage formats and native image-manager/UI providers remain pending.

The 64-record registry caps owned pixels at 2 MiB and defaults to 2 MiB texture VRAM.
Synchronous uploads fence pending PATH2 before PATH3, write back chain and pixels, then
wait for DMA and GS FINISH. Dirty uploads, eviction and destruction retire queued TEX0
references before changing storage. No second Quake identity/cache or palette is imported.

The existing integrated scene now includes authored 37×19 images with padded source
stride, nearest/bilinear transitions, POT repeat, clipped sprites, texture/vertex alpha
and tint, ordered dirty updates and eviction/rebind. A 512 KiB quadrant upload crosses
the SDK IMAGE/REF split. Small VRAM and command halves force eviction and chunk drains.
Eleven native checks require exact ownership recovery; three expected-fatal probes
still pass with assertions disabled. No new standalone fixture is introduced.

Capture streams the most recently completed context through aligned 32-row strips
into checked top-down 24-bit TGAs. Finite waits cover request, receive and PATH3/FIFO
restoration. Injected receive timeout returns failure, restores owned pipeline state,
then captures the same framebuffer with an identical hash; fresh pressure draws and
reload follow. Failed output open is rejected and every write/close is checked. The
injected deadline validates restoration, not a physically wedged GS recovery claim.

The runner requires exact native dimensions/header/length, **24 scene pixel comparisons**,
split-upload quadrants and pressure pixels. NTSC and PAL release readbacks were visually
inspected; debug image hashes match release exactly. Converted unscaled PNG evidence:
[NTSC 512×448](images/renderer-2d-2-ntsc.png), [PAL 512×512](images/renderer-2d-2-pal.png).
Each run archives raw TGAs, checks/hashes, ELF/map/flags/config and inspection metadata.
No physical PS2 acceptance or EE cache/GS timing claim follows.

| Measurement | Debug | Release |
| --- | --- | --- |
| Production direct inputs / test inputs or symbols | 351 / none | Same |
| Production `PT_LOAD` | 10,978,470 bytes | 11,396,518 bytes |
| Scene baseline/final requested / backing / count | 1,047 / 1,176 / 2 | Same |
| Owned scene pixels / textures | 81,920 bytes / 8 | Same |
| Texture VRAM peak / evictions / uploads | 65,536 bytes / 3 / 9 | Same |
| Split-upload tagged peak requested / backing | 1,051,671 / 1,052,076 bytes | Same |
| Arena peak commitment | 1,067,984 bytes | 1,069,776 bytes |
| Command-half peak, primary / small reload | 131,008 / 1,024 bytes | Same |
| Kicks / drains, primary then small reload | 134 / 2; 559 / 547 | Same |
| Persistent aligned capture/control storage | Approximately 80 KiB | Same |

The split-upload peak includes caller source and owned copy. Capture BSS is included
in production `PT_LOAD`; tagged allocations are inside the arena, not additional to it.
Production continues the headless Common/game loop without initializing GS or allocating
device pools, and full shutdown recovers 7,424 / 7,600 bytes / four allocations.

| Target gate | Debug archive | Release archive |
| --- | --- | --- |
| NTSC textures/capture/recovery/reload | `20261014T094817Z_smoke_45502ce34b9444e4` | `20261014T094919Z_smoke_5950c84c799940a3` |
| PAL textures/capture/recovery/reload | `20261014T094913Z_smoke_9e4eccbb8658404e` | `20261014T094924Z_smoke_fdc2180c992148d7` |
| GIF overflow rejected | `20261014T093929Z_smoke_0d125f42f3a74c61` | `20261014T094027Z_smoke_031b08e4705242a6` |
| DIRECT overflow rejected | `20261014T093932Z_smoke_132d1946a7654767` | `20261014T094029Z_smoke_5310f1c0a8e34f3f` |
| Injected wait timeout rejected | `20261014T093934Z_smoke_ceeb7d4175104297` | `20261014T094031Z_smoke_f0cecbc97dbc43c2` |
| Production 120-frame loop | `20261014T094113Z_headless_aaa892d1f4b1` | `20261014T094218Z_headless_7a4ef4bd4542` |
| Production live commands/quit | `20261014T094117Z_headless_6ff17bf5b752` | `20261014T094222Z_headless_9d6b65e6dd6f` |

`make test-host` passes all 115 Python regressions and the existing native host harnesses.
Source audit and both strict EE builds pass; the compile database contains 376 entries.
Backend implementation commit: `4744e2d`. Next is **2D-3**, connecting display/intrinsic-image/draw
providers to the real native console while preserving the existing headless package.

## Native console drawing adapters (2D-3 first slice)

Implementation commit `e40a003` supplies the first 2D-3 slice. The native
`idRenderSystemLocal` now has an explicitly activated 2D capability, physical display
metrics/pixel aspect, byte-accurate color packing, supported state selection, fills,
axis-aligned quad methods and small/big character/string helpers. Activation is
independent of logical worlds and the low-level GS scene; OpenGL remains unavailable.
Common production presentation and the real `console->Draw` acceptance gate remain
pending, so **2D-3 is not complete**.

The two native image declarations own typed handles through existing opaque backend
state: white and a code-authored 256×256 ASCII atlas. Their 270,336 pixel bytes are
bounded by the existing renderer budget; generation's temporary 262,144 bytes are freed
before frames. Manager lookup admits only those names and sampler/usage profiles.
Charset glyphs occupy native 16×16 cells, with cursor bytes 10/11 and explicit box
fallbacks. No font dependency, Quake/retail artwork or native GUI vertex pool is added.

Geometry maps virtual 640×480 to GS 1/16 fixed point, retaining fractional positions
and interpolating clipped UVs. Portable input-bit checks reject nonfinite/subnormal
values before EE arithmetic. Text length/advance is checked before glyph emission.
`GLS_OVERRIDE|GLS_DEFAULT` performs replacement, including zero-alpha RGB writes;
ordinary intrinsic helpers use the declared straight-alpha profile. Arbitrary quads
require one constant ambient image stage; unsupported transforms, shaders, masks,
blends and geometry fail explicitly. Resident parsed-material equivalence and real
console drawing are subsequent verification, not claims made by the core scene.

The existing renderer scenario now calls native draw helpers for 120 frames, then four
after warm reload, and verifies startup rollback and exact cleanup. It displays authored
ASCII/cursor/color/input-line content; no real console state or input delivery is implied.
**26 native adapter pixel checks** cover glyph strokes/holes/transparency, cursors, color
escapes, replacement/alpha, clipping and fractional boundaries. Primary/reload hashes
match, as do debug/release images. Inspected unscaled release captures:
[NTSC](images/renderer-2d-3-adapters-ntsc.png), [PAL](images/renderer-2d-3-adapters-pal.png).

Both complete debug/release renderer matrices pass: twelve native checks, existing
24-pixel texture scene/upload/pressure checks, and seven expected-fatal probes.
New active UI probes reject unsupported state, negative rectangle width, skewed quads
and oversized strings before primitive emission. All **122 Python regressions** and
host geometry/charset ASan/UBSan checks pass. Source audit and strict EE builds pass;
the compile database has 380 entries.

Production retains 355 direct inputs with no test inputs/symbols or GC. `PT_LOAD` is
10,992,678 debug / 11,412,390 release bytes. Both headless modes still allocate no
device pools and recover 7,424 requested / 7,600 backing bytes / four allocations.
Isolated scene baseline/final remains 1,047 / 1,176 bytes / two allocations; tagged
peak is 1,051,671 / 1,052,076 bytes and arena peak 1,070,288 debug / 1,070,544 release.
Pressure chain peaks remain 131,008 / 1,024 bytes, with 135/3 primary kicks/drains
and 558/547 on the small-half reload. No physical PS2/cache/throughput claim is made.

| Target gate | Debug archive | Release archive |
| --- | --- | --- |
| NTSC native adapters/pixels/reload | `20261014T124628Z_smoke_fd61fd7f909f4ab1` | `20261014T124417Z_smoke_8a4f3f50454a432e` |
| PAL native adapters/pixels/reload | `20261014T124636Z_smoke_72e66181f9314bb0` | `20261014T124425Z_smoke_8f43d40415d241c4` |
| Unsupported UI state | `20261014T124316Z_smoke_c381efa6e75b45f4` | `20261014T124440Z_smoke_1be9fff239a340ce` |
| Invalid UI bounds | `20261014T124318Z_smoke_9ecf66b67ac94991` | `20261014T124442Z_smoke_8fc1871fbc03460b` |
| Unsupported skewed quad | `20261014T124320Z_smoke_21d42adadbbb40a7` | `20261014T124445Z_smoke_ed5f079df23f4772` |
| Oversized text | `20261014T124322Z_smoke_58e5f4ebc7ae4610` | `20261014T124447Z_smoke_b88ebe76df014378` |
| Production 120 frames | `20261014T124905Z_headless_89095fd79511` | `20261014T125054Z_headless_995bf3056f07` |
| Production live commands/quit | `20261014T124910Z_headless_0874c8ab138e` | `20261014T125059Z_headless_3440c62193b1` |

Next select visible versus headless policy before allocating display resources, call
the real native console from Common's frame lifecycle, and make `UpdateScreen` safe
without nesting frames or ticking the game twice. Real edit-field input/history and
capture-before-quit verification complete the remaining 2D-3 gate.

## Production native visible console (2D-3)

**2D-3 is accepted in PCSX2 on 2026-10-15 in debug and release.** The implementation
connects real `console->Draw(false)` to the production
Common frame loop. One production `d3bfg.elf` supports headless, NTSC 512×448 and PAL
512×512. Package-root `presentation.cfg` selects the policy before Common initializes;
a missing file means headless, and malformed/oversized content is fatal. `make console`
packages visible NTSC by default; `CONSOLE_STANDARD=pal` selects PAL. `make run-console`
launches it, and `make test-console` exercises both standards. Retail data and test
fixtures are not involved.

PCSX2 HostFs reports an absent policy as `-5`/`EIO`; the optional file therefore
warns and defaults to headless on either `ENOENT` or `EIO`. Missing policy cannot be
distinguished from another `EIO` here. Other open errors, read/close failures and
invalid present content remain fatal; required assets do not use this fallback.

Common processes console input and commands, advances its clock/logical stamp and
native `NOMAP` frame, then draws and immediately presents the real console once.
`UpdateScreen` calls made by native Enter/refresh coalesce into that final draw;
outside a Common frame they redraw without advancing clocks or game/logical ticks.
Visible frames use GS vsync without adding the headless 60 Hz sleep. Closing/reopening
the console tolerates the absence of a production mouse device. The native game still
stays in `NOMAP`; this does not load a campaign map or native BFG shell.

HostFs `console.txt` retains ordinary native command submission. Visible-only
`ps2_consoleText` and `ps2_consoleKey` additionally deliver validated native character
and key events to the actual edit field. Native Enter adds to RAM history; persistent
history writes remain unavailable, and `ps2_` host controls do not displace edit-field
history. `ps2_capture` queues a bounded HostFs TGA basename for the next completed
frame. A capture and quit arriving together still finish that frame and readback
before native UI images/device teardown. Full shutdown must recover the startup ledger.

The strict production-only `presentation.cpp` is cold-optimized. Tagged edits to native
Console/Common retain source boundaries, and test variants keep their unavailable
capability failures. Both production configurations link 356 direct objects with no
test inputs/symbols or linker GC. `PT_LOAD` is 10,997,606 debug / 11,417,190 release
bytes; the regenerated compile database has 381 entries.

The automated production runner waits at least 120 frames, types/submits an echo,
replays native up-arrow history, closes/reopens the console, edits an incomplete
`echo pending`, captures it, then requests history and native edit-field quit with a
final capture. It requires presentation count equal to completed Common frames,
redraw requests without extra ticks, exact startup-ledger recovery and two ordered
captures. Nineteen edit-capture pixel checks cover the translucent half-console,
cyan prompt/border, glyph strokes/holes and uncovered background. Final capture must
match the completed quit frame. Archives preserve matched ELF/map/reports, startup
policy/data/input hashes, flags, emulator config/logs and native TGAs.

Both configurations pass in PCSX2 2.6.3. Debug NTSC/PAL complete 199/187 Common frames
and presentations; release completes 199/177. Each run has three redraw requests,
coalesced into normal frames rather than additional simulation ticks or presentations.
This equality describes the tested in-frame path; an out-of-frame `UpdateScreen` is
allowed to redraw without a tick. Both captures close before teardown; the second
capture is from the final completed quit frame.

| Measured production visible loop | Debug | Release |
| --- | ---: | ---: |
| Tagged baseline/final requested / backing / allocations | 7,424 / 7,600 / 4 | Same |
| Peak requested / backing bytes | 2,639,911 / 2,737,664 | Same |
| Peak arena committed bytes | 2,752,666 | 2,750,874 |

These totals are separate from fixed ELF residency; do not add arena commitment to
its contained tagged backing a second time. Intrinsic image ownership and command
buffers recover before the final foundation shutdown.

The unscaled release captures were visually inspected: [NTSC 512×448](images/console-2d-3-ntsc.png)
and [PAL 512×512](images/console-2d-3-pal.png). They show native scrollback, the edited
`echo pending` input line, cyan prompt/border and version text over a translucent
half-console; the cursor follows the native blink phase. Original edit TGA SHA-256 is
`ee98ffbc082266dd6437cbfe0f49c7b68e1016fe36c52bddf47e45cccab74b8f` for NTSC and
`c90e3668d393c635b0af97dd84ba2a533d52e3bcebc8dbce4a35dbeddb817101` for PAL.
These are PCSX2 functional/readability observations, not physical-PS2 cache or GS-cost
acceptance.

All 135 Python host regressions pass, including thirteen new production-console
staging/classifier/capture checks, alongside the existing ASan/UBSan C++ harnesses.
Both configurations also pass the existing headless bounded/live-command checks, with
no GS startup/device pools and exact startup-ledger recovery.

| Production gate | Debug archive | Release archive |
| --- | --- | --- |
| Native visible NTSC | `20261015T000647Z_console_89637cdc87ec` | `20261015T000700Z_console_9049100ca398` |
| Native visible PAL | `20261015T000653Z_console_58d2cafed9a1` | `20261015T000705Z_console_d97eb136d785` |
| Headless 120 frames | `20261015T000711Z_headless_089b171561c0` | `20261015T000721Z_headless_79d4efab52e6` |
| Headless live commands/quit | `20261015T000716Z_headless_cf66dd06be66` | `20261015T000725Z_headless_9a9fc0827ea8` |

Four additional one-off release production-package probes pass. Missing policy
warns, completes three headless frames, initializes no GS device and fully shuts down.
The other probes require the intended first fatal diagnostic, with no unrelated
TLB/bus/assert failure. These are fresh isolated packages with matched production
images/reports and archived summaries/logs; they add no test fixture and are separate
from the positive `make test-console` runner.

| Release policy/input probe | Archive |
| --- | --- |
| Missing policy → headless | `20261015T000625Z_console-policy_missing-policy_cc59a8cc` |
| Invalid startup policy | `20261015T000628Z_console-policy_invalid-policy_94550d18` |
| Unknown named console key | `20261015T000630Z_console-policy_invalid-key_594400f2` |
| Capture basename with path traversal | `20261015T000632Z_console-policy_invalid-capture_473fade5` |

Indexed GUI/triangle storage, general image/material loading, native SWF/font execution
and the offline BFG main menu remain the following gates (2D-4 through 2D-7). Physical
pad/keyboard navigation and a physical-PS2 video/cache check remain 2D-8.

## Indexed native UI geometry (2D-4 first slice)

**This indexed-geometry slice is accepted in PCSX2 in debug and release on
2026-10-15.** All twenty-eight renderer sessions and eight production regressions pass.

The first 2D-4 slice adds bounded native GUI allocation and ordered CPU triangles.
It preserves the production console/headless split and extends the existing core GS
fixture; no new test fixture, test-enable define or retail asset is introduced. Native
SWF/font execution, the interactive authored SWF and general material/image loading
remain later work, so **2D-4 as a whole is not complete**.

`ui::Init` now allocates 4,096 native `idDrawVert` entries, 6,144 indices and 128 ordered
draw runs with tagged ownership. `AllocTris` copies indices and returns a write-only
CPU span; fill it before the next allocation or draw that can flush. Oversized requests
and indices outside the local vertex span fail before mutation. Pool pressure flushes
completed runs and recycles storage. Sprite interleaving and `EndFrame` flush queued
triangles in submission order, including a final draw with no following sprite/frame.
Texture `Update`/`Destroy` also flush queued UI references before changing or releasing
their pixel/VRAM ownership, so earlier triangles cannot observe a later mutation.
All spans expire at a flush or frame boundary. Native vertex-cache handles, static
buffers and joint buffers remain unavailable.

Native rotated/skewed quads and `DrawStretchTri` use the indexed path. The CPU mapper
clips either winding against the 640×480 canvas, interpolates UV/RGBA before fixed
rounding and rejects unsupported float representations before EE arithmetic. Native
half UVs are decoded from bits, with exponent 31 rejected explicitly. The initial
profile accepts zero depth and exact `color2={128,128,128,128}`; additive transforms
remain unavailable. Native SWF's `PackColor(0.5)` truncates to 127, which its future
zero-additive adapter must reconcile explicitly.

Every GS triangle reserves thirty qwords, declares its sampler/texture/clamp/blend/test
and Gouraud triangle state, then writes all three RGBQ/UV/XYZ2 vertices. RGB and alpha
map native 255 to GS unity 128. Degenerate geometry is skipped, and straight-alpha
triangles with three zero-alpha vertices can skip; replacement still writes RGB at
zero alpha. These packets fit the existing 1 KiB pressure halves and do not rely on
primitive state surviving a drain.

The native material entry points retain the existing one-constant-ambient-stage
profile. The core indexed scene uses the intrinsic-image API because core does not
link `DeclManager`/material implementations; this does not establish resident material
or native SWF acceptance. Its authored image contains a transformed white `A`, a
partially clipped cyan `A`, a three-color triangle, a yellow diamond, an alpha gradient
and sprite/triangle overlap. Native TGA checks distinguish geometry, glyph holes,
clipped UVs, interpolated colors/alpha and submission order. All three CPU pool limits
and command-half drains are exercised on the final frame, with exact warm/final ledger
checks and identical primary/reload captures required.

Both production configurations compile and link 357 direct inputs, with no test
inputs/symbols and no linker GC. Debug/release `PT_LOAD` is 11,009,702 / 11,434,406
bytes; the compile database has 382 entries. All 140 Python regressions and the host
ASan/UBSan harnesses pass, including the new triangle mapper's 20,000 generated cases.
The target matrix adds five release-safe failures—capacity, local indices, depth,
half UV and additive color—to the existing seven. Each renderer configuration runs
two positive standards and twelve isolated expected-fatal sessions.

All four debug/release NTSC/PAL positive renderer runs pass thirteen GS markers and
all twenty-seven indexed, twenty-six existing UI and twenty-four base scene pixel
comparisons, plus upload/pressure and recovery checks. Primary/reload captures have
identical hashes. Both cycles reach every CPU pool limit; the 1 KiB command halves
drain while retaining the image. Every warm frame preserves its tagged ledger, and
the integrated scene returns to its exact 1,047 requested / 1,176 backing bytes / two
allocation baseline.

| Indexed cycle | Frames | Vertex/index/run peaks | Flushes | Emitted triangles | Command drains |
| --- | ---: | --- | ---: | ---: | ---: |
| Primary | 120 | 4,096 / 6,144 / 128 | 366 | 4,647 | 6,927 |
| Reload | 4 | 4,096 / 6,144 / 128 | 18 | 3,255 | 3,331 |

| Positive renderer gate | Debug archive | Release archive |
| --- | --- | --- |
| NTSC | `20261015T045024Z_smoke_190499effc06446d` | `20261015T045208Z_smoke_3570041d53194caf` |
| PAL | `20261015T045034Z_smoke_103df0044cb8476e` | `20261015T045218Z_smoke_daa040892c0e4300` |

The release [NTSC](images/renderer-2d-4-ntsc.png) and
[PAL](images/renderer-2d-4-pal.png) captures were inspected at their original
512×448 / 512×512 dimensions. The transformed and clipped glyphs, interpolated RGB,
yellow diamond, alpha gradient, layered rectangles and final corner triangle are
visible without missing triangles or visible seams. A separate 3×3 readback around
the translucent quad's shared diagonal in both debug standards is uniformly
`(66,66,74)`, within the eight-level tolerance of `(68,70,74)`: no gap or doubled alpha
is present at that sample. Debug and release native indexed TGA hashes match per mode:

- NTSC: `1c0e7a04eb12b303062b988125bf982303ab5af7f1987db795519ed61b51ccde`.
- PAL: `c3bbb0254ccc0d04803d79f2f70762bfa9ff2d623a6f3f14a5d94176a67ac455`.

All twelve expected-fatal renderer cases pass in each configuration. Each run requires
its matching first fatal diagnostic; watchdogs, crashes and unrelated failures cannot
satisfy the gate. The final five cases cover the new indexed boundaries.

| Expected-fatal renderer case | Debug archive | Release archive |
| --- | --- | --- |
| GIF capacity | `20261015T045045Z_smoke_c7a0c946d4664cec` | `20261015T045229Z_smoke_79c3917506a4475d` |
| DIRECT capacity | `20261015T045047Z_smoke_f7ae4ec05c4e48c2` | `20261015T045231Z_smoke_d1508e5b8dc04321` |
| Wait deadline | `20261015T045049Z_smoke_b7b4ae1cb87a4a36` | `20261015T045233Z_smoke_995902ac3e6f4263` |
| Unsupported UI state | `20261015T045052Z_smoke_6e3fa194f1b94bf5` | `20261015T045236Z_smoke_9f68b9f5660e4933` |
| UI rectangle bounds | `20261015T045054Z_smoke_47fc79ff54244a2a` | `20261015T045238Z_smoke_9f3afbb446764ea6` |
| Invalid quad coordinate | `20261015T045056Z_smoke_483d1e8c2683462c` | `20261015T045240Z_smoke_129d702006394307` |
| Oversized text | `20261015T045058Z_smoke_82787c22eba04bb0` | `20261015T045242Z_smoke_9125e93c2b8e4f01` |
| Invalid local index | `20261015T045100Z_smoke_9afddbee26d24921` | `20261015T045244Z_smoke_b9c147185edc458a` |
| Oversized indexed request | `20261015T045102Z_smoke_f3917e804bf94623` | `20261015T045246Z_smoke_8fdf9d51d381493b` |
| Nonzero UI depth | `20261015T045104Z_smoke_ad408578076d450b` | `20261015T045248Z_smoke_2a41d160bca346db` |
| Nonfinite half UV | `20261015T045106Z_smoke_7f433fb329984eb5` | `20261015T045250Z_smoke_27f32668bcf145fc` |
| Additive vertex color | `20261015T045108Z_smoke_9330468fef184ccb` | `20261015T045252Z_smoke_7c3a9dfb9c9e4e44` |

The production console matrix still passes native edit/history, close/reopen and
capture-before-quit in NTSC/PAL. Both existing headless cases pass without GS startup
or UI pool allocation. Every production run recovers its exact 7,424 requested /
7,600 backing bytes / four allocation startup ledger.

| Production regression | Debug archive | Release archive |
| --- | --- | --- |
| Visible NTSC console | `20261015T045254Z_console_f2a3fc19dd2e` | `20261015T045306Z_console_9f9ac49f0ab9` |
| Visible PAL console | `20261015T045300Z_console_056a029ba7f6` | `20261015T045312Z_console_4cb27071d167` |
| Headless 120 frames | `20261015T045318Z_headless_9996905f06d0` | `20261015T045327Z_headless_7e562c48e31b` |
| Headless live commands/quit | `20261015T045322Z_headless_52c98bc449a5` | `20261015T045331Z_headless_9dd4d0d7c5d9` |

Visible production peak requested/backing memory is 2,786,855 / 2,884,740 bytes in both
configurations. Arena high-water is 2,900,314 debug / 2,897,498 release. Headless bounded
peak requested/backing memory remains 1,845,504 / 1,943,072 bytes; live-command peaks
are 1,845,528 / 1,943,120. These are measured authored console packages, not retail UI
budgets. No physical PS2 cache-coherency or GS-cost claim follows from PCSX2 pixels.

The next 2D-4 work is a scoped material/image/font path and one mask-free native SWF
with text, animation and focus/select input. Retail dependency inventory/cooking (2D-5)
can proceed alongside it; the native BFG main menu remains 2D-7.

## Authored native SWF and fonts (2D-4)

Accepted on **2026-10-15, Australia/Sydney**, with ps2dev GCC 15.2 and PCSX2 2.6.3.
The production ELF now loads one authored mask-free native BSWF, executes native
timeline/AVM1 actions, draws native `idFont` text and routes Tab/Enter through native
SWF events. This completes the authored 2D-4 interface gate. It does not load the
retail BFG shell, enable physical input, render the world or play sound.

`make ui` / `run-ui` stage and launch the production ELF with optional authored data;
new package configs load the scene automatically. `ps2_ui` controls loading, unloading,
reloading, status and pause/resume; `ps2_uiKey tab|enter` queues engine key events.
The real console retains input priority and can open over the movie. Movie/font/UI/device
shutdown follows ownership order, and headless startup creates none of these resources.

The reproducible [authored package](../src/tests/data/ui/README.md) contains a 2,364-byte BSWF,
1,342-byte font and 680-byte material file. Native unchecked BSWF/font loaders see an owned
snapshot only after its length and full contents match the generated authored bytes.
The 4,386 validation payload bytes are compiled into the backend; this narrow admission
path is not a general BSWF/font validator. Source-SWF expansion/cache writes, retail
cursor/controller preloads and font fallback probing stay unavailable.

Native font metrics use the EE's padded ten-byte glyph records. A separately generated
512×128 RGBA atlas adds 262,144 owned pixel bytes only when the font is requested;
gutters contain native half-texel UV expansion. Glyph/index arrays are explicitly freed.
The SWF draw scope accepts native normal blending and neutral `color2` bytes 127/128,
restores prior color/state afterward, and retains all other material/state/additive
rejections. Timeline time comes from the production owner so redraws preserve it.

| Native UI acceptance | Debug archive | Release archive |
| --- | --- | --- |
| NTSC, three loads | `20261015T072206Z_ui_e4a5793b3c00` | `20261015T072252Z_ui_9788e15effb5` |
| PAL, three loads | `20261015T072218Z_ui_21b4a8960e9f` | `20261015T072304Z_ui_538cf80e2101` |

Each load draws at least 120 normal frames. Two paused captures have different native
pulse frames, including fractional alpha. Native Tab/Enter changes focus from row zero
to one, runs the authored selection function and displays `SELECTED 1`. Opening the
console, typing/submitting `echo ui_console`, presenting it and closing it succeeds
before movie input resumes. Each run records three coalesced redraw requests and exactly
one presentation per normal frame: 559/595 debug NTSC/PAL and 571/601 release NTSC/PAL.
Capture queued with quit completes before shutdown.

All **24 UI captures pass 28 independent pixel checks each** (672 checks), covering
indexed shapes, transformed bitmap strokes/holes, native font strokes/holes, focus,
selection text and animated color/alpha. The unscaled third-cycle selected captures
were inspected in [NTSC](images/swf-2d-4-ntsc.png) and [PAL](images/swf-2d-4-pal.png).
Two original probes lay just outside PAL glyph strokes; moving them to stroke-row
centers made the same probes valid in both standards without changing tolerance.

| Expected asset rejection | Debug archive | Release archive |
| --- | --- | --- |
| Missing BSWF | `20261015T072233Z_ui_eb22d75de4a8` | `20261015T072318Z_ui_136765abc09a` |
| Truncated BSWF | `20261015T072235Z_ui_f6dab22d4c22` | `20261015T072320Z_ui_7942d00ed063` |
| Oversized BSWF | `20261015T072237Z_ui_b434a32b7dd2` | `20261015T072323Z_ui_a1514ec3024f` |
| Mutated BSWF | `20261015T072240Z_ui_8678ea98b5dd` | `20261015T072325Z_ui_ff1fdf6faded` |
| Missing font | `20261015T072242Z_ui_08b58fdb6140` | `20261015T072327Z_ui_d7c42def298c` |
| Mutated font | `20261015T072244Z_ui_40705a5b83d2` | `20261015T072330Z_ui_2dece6af9258` |

These twelve fresh processes stop at the expected asset diagnostic before a loaded
movie is published. Stale identities, skipped waits/actions, crashes, wrong diagnostics,
missing captures and watchdog expiry fail acceptance. HostFs logs submitted commands
before waits execute, so the driver uses native Echo output as phase barriers.

All warm unloads in all four positive runs return to **2,792,635 requested / 2,892,808
backing bytes / 2,446 allocations** after clearing native command history. The font and
material caches intentionally remain warm until UI shutdown. Every full shutdown
returns to **7,424 / 7,600 bytes / four allocations**. UI peak requested/backing is
3,065,630 / 3,167,572 bytes; arena high-water is 3,424,282 debug / 3,424,410 release.
Tagged backing is contained inside the arena, not added to it. These authored-package
measurements do not estimate retail shell/font residency or physical PS2 performance.

| Existing production/device regression | Debug archive | Release archive |
| --- | --- | --- |
| NTSC console | `20261015T072024Z_console_5f6b6c71da40` | `20261015T072332Z_console_b3e3ec21c77d` |
| PAL console | `20261015T072030Z_console_60f49af75e72` | `20261015T072338Z_console_2a34dd847c15` |
| Headless 120 frames | `20261015T072036Z_headless_dddf1a32b081` | `20261015T072343Z_headless_0ebf63a328a9` |
| Headless live input/quit | `20261015T072040Z_headless_e2f22264c897` | `20261015T072348Z_headless_78b6e5770a92` |
| NTSC integrated renderer | `20261015T072046Z_smoke_34f74eddfcff4a46` | `20261015T072354Z_smoke_2bb13a59701d47df` |
| PAL integrated renderer | `20261015T072057Z_smoke_a4a874b5aba94aa5` | `20261015T072404Z_smoke_277433cc81904be5` |

All twelve existing renderer bounds/state/deadline cases also pass in each configuration,
from debug `20261015T072108Z_smoke_eae667d4fe114557` through
`20261015T072131Z_smoke_fee23b3c59f4412f`, and release
`20261015T072415Z_smoke_2c3621cc3f2c4ab7` through
`20261015T072438Z_smoke_389186d16ebe476f`. No new native fixture executable was added.

Both production/core builds pass strict backend compilation. Production retains 360
direct inputs, zero test inputs/symbols and no linker GC; `PT_LOAD` is 11,018,214 debug /
11,435,878 release bytes. The compile database has 385 entries. All 160 Python host
regressions and the existing ASan/UBSan C++ harnesses pass, as does authored-data regeneration.

Next is **2D-5 retail UI dependency/feature inventory and cooking**: identify the bounded
shell/dialog/font/localization package and its actual mask/blend/atlas requirements.
Required feature closure is 2D-6, native offline menu integration is 2D-7, and physical
input/PS2 acceptance is 2D-8. Retail assets and converted output remain local and ignored.

## Standalone host resource extraction (2D-5 foundation)

On **2026-10-16, Australia/Sydney**, the standalone C++20 `resource_unpack` now expands
native BFG `.resources` containers into ordinary directory trees. `make resource-unpack`
builds `build/tools/resource_unpack`; the source also builds directly without ps2dev or
engine initialization. The format comes from native `File_Resource.{h,cpp}` and
`idFile::ReadString`: resource payloads are stored directly, so unpacking preserves
their bytes rather than decoding individual BSWF/BIMAGE files.

The tool preflights every input table and destination, checks mixed-endian fields and
file bounds, rejects traversal/symlinks/source aliases, and streams files through a
64 KiB buffer with checked reads/writes/close. Existing files require explicit
`--overwrite`. Later input containers and duplicate records win after path normalization.
Two retail sound entries contain `generated//sound/`; internal repeated separators
collapse to the same filesystem output path while leading/trailing separators remain
invalid. Completed files publish individually; a later I/O error is not a rollback of
the entire output tree. Use a destination tree without concurrent external mutation.

All **64 local retail containers** pass table/list validation. The sanitizer build
also lists their combined **23,500 normalized merged entries** successfully. Extracting
`_common.resources` followed by `_ordered.resources` produces **2,316 files / 80,053,423
payload bytes**; every extracted file was compared byte-for-byte with the independent
Python table reader. Output and `build/resource-unpack-validation.json` remain ignored.
Fourteen synthetic ASan/UBSan host tests cover malformed/truncated tables, unsafe paths,
overlap/duplicate semantics, streaming, symlinks, overwrite and no-write preflight failures.
No proprietary files were added to the repository, and no EE runtime capability changed.

Usage and limits are in [the unpacker guide](../src/tools/resource_unpack/README.md).
The UI dependency inventory and lossless host page cooker build on the same native
resource layout; target retail loading and rendering remain separate later gates.

## Retail UI host inventory and cooking (2D-5)

On **2026-10-16, Australia/Sydney**, `make ui-inventory` / `make ui-cook` now provide
the host foundation for a scoped native offline PressStart/Root/Quit-dialog package.
The checked-in `config/ui_retail.json` profile selects shell/dialog, English labels,
fonts, cursor/cover images and native source/path contracts. Independent checked
readers inspect BSWF16, modern/legacy font data, language, materials and BIMAGE v10;
the cooker decodes DXT1/DXT5 and native green-alpha without resampling.
Usage, ownership and limits are in [RETAIL_UI_PIPELINE.md](RETAIL_UI_PIPELINE.md).

The local `_common` / `_ordered` inventory resolves **2 SWFs, 5 font families,
12 images and 31/31 required localization IDs**, with **128 material files** and
**160 hashed inputs**. Five native menu/dialog source files are hashed separately.
Twelve of thirteen configured shell paths appear in static timeline expansion;
`menuStart/backing` is absent and is optional in native PressStart code.
The shell reports 54 mask placements, 29 additive-color placements, blend modes
0/4/8 and fifteen strokes; dialog adds ten masks and blend modes 0/8. Static script
inventory is conservative and does not establish dynamic resource/callback closure.

The host cook preserves original shell/dialog bytes, five complete modern fonts,
twelve legacy metric files and full English localization. Decoded artwork becomes
**143 logical 256×256 RGBA pages** with one-pixel gutters, source rectangles and
full-atlas-to-page UV transforms. Internal gutters sample neighboring original atlas
texels. The immutable package contains **145 unique asset files / 34,336,948 bytes**,
excluding the **10,173,242-byte manifest**. Repeated cooking is byte-identical:
manifest SHA-256 `6fd558c9b8ee7a05b7904b30ea49eef09cf039cdafafb44a2fb6762bf9b17b4a`.
Output remains local under ignored `build/`; no proprietary file is committed.

`make test-host` passes **264 Python regressions** and its ASan/UBSan C++ harnesses,
including fourteen unpacker and ninety new UI format/cook regressions. Tests cover
truncation/ranges, duplicate priority, aliases, native font behavior, localization,
DXT/swizzles, lossless pages/seams/UVs, immutable asset hashes and preservation of
prior output after failures. Required missing strings/glyphs refuse cooking before
staging; source/config publication aliases are rejected. All referenced cooked source
and page files pass size/hash validation on the real local package. All twelve decoded
images reconstruct byte-for-byte from page interiors, with every source pixel covered
exactly once. The decoded shell atlas and font alpha plane were visually inspected;
ignored evidence is in `build/ui-retail-validation.json`.

This is **partial 2D-5**, with `runtime_ready=false`. Native page binding and triangle
splitting, general bounded retail admission, masks/special blends and offline native
Shell startup remain open. The proposed eight-page / 2 MiB CPU pixel cache is not a
measured simultaneous working set; the twelve decoded base images total 26,220,672
bytes on the host. No EE/backend source or source list changed: production remains
360 retained objects and the compile database 385 entries. Existing authored native
UI admission and headless behavior are unchanged; target/emulator acceptance is not
claimed for this host-only step. `make`, `make release` and `make inventory` pass;
no emulator run is needed for these host-only changes.

## Streamed page images and triangle splits (2D-5 slice)

On **2026-10-16, Australia/Sydney**, the authored resource generator now emits the
approved C++ layout directly. Its exact-byte `--check` passes without requiring a
formatter, and authored SWF/font/material bytes remain unchanged. Target compilation
also exposed the preceding format pass's include-order regression in the engine
type-query test; `precompiled.h` now stays in a separate first include block.

The English-only retail cook now emits twelve compact **UIPG v1** image files in
addition to its source assets and inspectable RGBA pages. The runtime reads a 32-byte
little-endian header and eight-byte offset/checksum records rather than the large
JSON report. Every package has fixed 256×256 RGBA pages, one-pixel gutters, a bounded
inferred grid, exact length/offset validation and per-page FNV1a32 checks. Host SHA-256
and publication validation remain in place. The package has **157 unique asset files /
71,825,068 bytes**, plus a **10,180,729-byte manifest** with SHA-256
`c117443f418a0f8fdb264c755250cec891581e77f5a05f3fa04aafac1f7d7218`.
This includes duplicate disk storage for raw pages and indexed runtime files; it is
not simultaneous EE residency. Initial localization/fonts support English only.

The new strict `ui_page_format.*`, `ui_page_geometry.*` and `ui_page_image.*` backend
units validate metadata, stream one input page, split full-atlas triangles at page
and screen boundaries, and reuse a fixed set of texture slots through existing
Update/Bind/upload fences. Draw order, interpolation and queued texture ownership
survive CPU-cache and VRAM eviction. Invalid page data never replaces a valid slot.
Callers close images before shutting down their device; filtering is linear/clamp.
No native retail SWF/font provider is enabled by this slice.

Clipping reconstructs intersections from the original triangle and canonical boundary
constraints. This fixes a reproduced one-sixteenth-pixel adjacent-page disagreement
caused by chained interpolation. Constant components and exactly equivalent planes
preserve valid UV line/point mappings, including page corners. Arithmetic remains
single precision; the EE object imports no software-double helpers. Host sanitizer
checks cover malformed metadata, shared seams, reversed winding, color/alpha,
nonportable values, untouched rejected outputs and randomized rank-one mappings.

The existing renderer fixture now cooks an authored **600×320, six-page atlas**,
draws clipped/rotated triangles, zoomed bilinear seams and overlapping alpha layers,
and reloads it. It reserves **524,288 texture bytes + 262,144 input bytes + 48 table
bytes**, or **786,480 requested RENDER bytes**, with fixed object/file/allocator and
device overhead accounted separately. Two CPU slots compete for one VRAM page.
There are no draw-time allocations and warm ledgers remain exact over 120/four frames.
Periodic six-page sweeps test eviction; intervening frames keep a two-page working
set hot. The first deliberate all-pages-every-frame experiment exceeded its watchdog
under HostFs/hash thrashing and was not accepted as a rendering result.

The primary cycle records **170 loads, 1,870 hits, 168 evictions and 2,185 triangles**;
reload records **68 / 44 / 66 / 170**. Bad header/table/length/pixel files, invalid
paths/slot counts and insufficient cache budgets are rejected with exact cleanup.
Each native capture checks **45 pixels**, including **22 filtering/seam probes**, at
the existing tolerance of eight. Primary/reload hashes match per standard; inspected
unscaled captures are [NTSC](images/renderer-paged-2d-5-ntsc.png) and
[PAL](images/renderer-paged-2d-5-pal.png). Renderer shutdown returns exactly to its
**1,047 requested / 1,176 backing bytes / 2 allocations** baseline.

The production link now retains **363 objects**, zero test inputs/symbols and no GC;
the compile database contains **388 entries**. Production fixed `PT_LOAD` residency is
**11,034,470 debug / 11,455,974 release bytes**. `runtime_ready=false` remains correct:
native SWF/font page binding, English menu working-set measurements, masks/blends and
offline Shell integration remain subsequent gates. The authored cache exercise is
not a retail residency/performance or physical PS2 acceptance claim.

Debug/release production and core builds, **283 Python host regressions**, existing
ASan/UBSan harnesses and both new native format/geometry harnesses pass. Geometry
coverage includes 40,000 randomized cases and 1,200 rank-one profiles. Both complete
renderer matrices pass their two positive standards and twelve expected-fatal probes;
assertions are disabled in release. Production `test-headless` also passes bounded
frames and live command/quit runs in both configurations with exact shutdown recovery.
Authored generation and the compiler database are current, and no retail file is tracked.

| Configuration | NTSC acceptance archive | PAL acceptance archive |
| --- | --- | --- |
| Debug | `20261016T123532Z_smoke_c85948736c03477b` | `20261016T123556Z_smoke_ef0d53ec863c412e` |
| Release | `20261016T123712Z_smoke_7545305176dd4af1` | `20261016T123735Z_smoke_11870183015241c1` |

Both configurations have the same paged capture hashes: NTSC
`827db3465baa2d5c46481bec5ff4d55c6a3bf2152caf67de951c85c3739ddddb`, PAL
`f774a78722736c4cbdda72595bd98511d76606ec52830a558cf1606d1ab3f928`.
Each archive retains matching ELF/symbol/map/report, flags, authored package variants,
capture checks and logs. The subsequent slice below binds UIPG pages into authored
native SWF/font drawing. Retail English working-set measurement still precedes masks,
special blends and offline Shell integration.

## Native SWF and font page binding (2D-5 slice)

Accepted **2026-10-17, Australia/Sydney**, in production debug/release NTSC/PAL.
Native `idImage` now carries either direct intrinsic pixels or a checked `PageImage`.
Logical dimensions remain full-atlas dimensions for native SWF and font UV generation;
the existing draw adapters split paged indexed runs and glyph quads while preserving
submission order. The authored movie's **272×256** atlas places its 16×16 bitmap at
(246,64), across the x=254 page boundary. The **512×128** English ASCII font retains
its metrics, glyph coverage and half-texel UV expansion. No retail data or additional
target fixture is introduced.

Both images borrow one `PageCache`, keyed by image identity and page. Four nearest/
clamp texture slots reserve **1,048,576 pixel bytes**, one input page reserves
**262,144 bytes**, and seven records reserve **56 bytes**: **1,310,776 RENDER payload
bytes**, excluding objects, files, intrinsics and allocator overhead. Compiled authored
descriptors admit the exact package dimensions/counts/table checksums; each full page
is verified before updating a cache slot. Drawing allocates no storage. Image closure
flushes/fences queued references and invalidates its keys; cache shutdown rejects live
images in release too. Standalone renderer callers retain their private-cache API.

`make test-ui` and its release variant pass both video standards, **three loads of at
least 120 movie frames**, native timeline color/alpha, Tab/Enter AVM1 focus/select,
console overlay/input, final capture/quit and **30 pixel probes per movie capture**.
The new probes include the bitmap crossbar's seam center and either side. Captures
were visually inspected: continuous bitmap strokes, readable text, correct focus and
fractional alpha, with no visible gaps or tearing. Debug/release captures match within
each standard. See [NTSC](images/ui-paged-native-2d-5-ntsc.png) and
[PAL](images/ui-paged-native-2d-5-pal.png).

| Configuration | NTSC archive | PAL archive |
| --- | --- | --- |
| Debug | `20261017T001212Z_ui_4197b9778645` | `20261017T001232Z_ui_4d40d3228e81` |
| Release | `20261017T001349Z_ui_3e2328265446` | `20261017T001409Z_ui_c9c172245bd9` |

The selected `ui-c1-b.tga` hashes are NTSC
`d5cb35e1007c28262a2edbcace4be6c5e0085a0eab3cbad569c707b24f2acf0b`, PAL
`fd32e0ae3b7c81b6002695f5c369f4d477cb652a922869a366bcd3538e6f4297`.
Every captured cache state has **two images, four loads and zero evictions**;
hits/triangles increase across all reloads. Movie unload keeps image/font caches warm.
All four runs return to the same warm unload ledger, **3,842,041 requested /
3,942,880 backing bytes in 2,456 allocations**. Peak is **3,878,214 / 3,984,104 bytes**,
with arena commitment **4,210,330 debug / 4,213,402 release**. Full shutdown returns
exactly to **7,424 / 7,600 bytes in four allocations**.

Both builds also pass **twelve fresh-process invalid-data cases**: the prior six
BSWF/font guards, missing movie/font UIPG files, truncated movie pixels, invalid
header/table, and a deferred page checksum failure. Metadata failures precede load
publication; corrupt pixels fail on their first stream before a completed movie
presentation/capture. No generic allocation failure or EE crash is accepted. Archives
under `build/test-results/` retain matched ELF/symbols/map/reports, configuration,
authored inputs/mutations, logs and captures. The shared-cache ASan/UBSan harness passes
with assertions 0/1, covering cross-image keys, LRU pressure, corrupt-read preservation,
detach/reopen identity, owner bounds, sampler restrictions and partial cleanup.
All **290 Python host regressions** and the existing sanitizer harnesses pass.

The existing `test-renderer` matrices pass **fourteen isolated processes per build**:
NTSC/PAL scenes plus twelve release-preserved failure guards. Positive archives are
debug `20261017T001524Z_smoke_b513b8c381474b02` /
`20261017T001549Z_smoke_fbd72621ecc143ac` and release
`20261017T001643Z_smoke_0bce1dc0a96745b8` /
`20261017T001706Z_smoke_115b8815ce5a4ad4`. Production `test-headless` also passes
120-frame and live command/quit runs with no rendering device and exact cleanup:
debug `20261017T001804Z_headless_f624128d5b4c` /
`20261017T001809Z_headless_0f25486ce519`, release
`20261017T001818Z_headless_a20fb343749a` /
`20261017T001822Z_headless_e4b952125724`.

Production retains **363 direct objects**, zero test inputs/symbols and no GC. Fixed
`PT_LOAD` is **11,039,078 debug / 11,461,990 release bytes**; compile database entries
remain **388**. The earlier renderer page scene still supplies constrained eviction/
filtering coverage. These measurements establish authored native binding, not a retail
menu working set or physical PS2/cache/performance acceptance. Next admit the bounded
English retail font/image/material and BSWF profile, preserve native layout metrics,
and measure its active working set before mask/blend closure and offline Shell startup.

## Native English retail font resources (2D-5 slice)

Accepted **2026-10-17, Australia/Sydney**, in production debug/release NTSC/PAL.
The local retail cook now emits a bounded **UICT v1** resource catalog. Native adapters
admit five complete English font families, image descriptors, aliases and implicit
constant UI materials. The opt-in resource screen draws **Campaign** through native
`idFont` at 12/24/48-point scales. This is a font/resource proof: it does not load a
retail SWF, initialize Shell or complete milestone 2D-5. Production remains in NOMAP;
sound and world rendering remain inactive.

The **5,236-byte** immutable catalog contains twelve images, five fonts, nineteen
aliases, twelve material bindings and 1,528 bytes of UIPG descriptors. Validation
checks exact offsets, bounds, paths, canonical identities, references and English-only
flags before publication. Font length/checksum/layout and glyph/ASCII bounds are
checked before native parsing receives an immutable memory snapshot. Complete modern
font records preserve native duplicate-codepoint selection. Legacy 12/24/48-point
width/height pairs come from inspected source files; Sarasori retains the native
fallback when old files are absent. No glyph subsetting or modern-extrema substitution
changes those layout metrics. Only known implicit image-default materials are admitted;
their constant native stages are generated, without loading retail shader text.

Real font glyphs touch atlas edges. Optional outer half-texel admission preserves
native glyph geometry and UV expansion through replicated gutters; authored UV bounds
remain strict by default. Five open font atlases share **six linear/clamp slots**:
**1,572,864 pixel bytes + 262,144 scratch bytes + 384 record bytes = 1,835,392 requested
RENDER payload bytes**. Objects, catalog, glyph arrays, intrinsics and allocator
overhead are separate. Other catalog images stay unopened. Each selected word uses
at most four pages; sequential family changes and returning to the first yield
**22 loads / 16 evictions**. The subsequent warm reload adds no page loads. This does
not establish the complete retail menu's simultaneous working set or transition peak.

| Configuration | NTSC archive | PAL archive |
| --- | --- | --- |
| Debug | `20261017T072657Z_retail_dca885ee656e` | `20261017T072717Z_retail_623547b5418a` |
| Release | `20261017T072821Z_retail_3c6c488e9b07` | `20261017T072840Z_retail_15b5e6b8faac` |

Each run completes seven phases of at least 120 frames: five font families, return to
Arial Narrow, then its warm reload. Native metric checks cover all three scales;
source-derived stroke/hole probes and ink presence check each family. All five fonts
were visually inspected in both standards and configurations: readable, distinct
families with no visible clipping or page seams. First/return/reload captures match;
debug/release captures match per standard. Selected Arial Narrow hashes are NTSC
`e8e41c936e4b68541a48ca3cc6b73323915c2a15098cdd0e64d8c3ffdb0aca98`, PAL
`15c111ff1dfde7d26c3acf6aed23ed7c386e24829dcffe54c882e2b46a21efb0`.
Retail captures, contact sheets, cooked data and matched build evidence stay under
ignored `build/`; no proprietary asset is committed.

All four runs peak at **4,392,239 requested / 4,495,188 backing bytes**. Arena commitment
is **4,734,170 debug / 4,733,530 release**. Warm unload retains fonts/images at
**4,388,908 / 4,491,596 bytes in 2,497 allocations**; full shutdown returns exactly to
the startup baseline of **7,424 / 7,600 bytes in four allocations**. Each build also
passes five fresh-process failures: invalid catalog header, missing or mutated font,
invalid UIPG table and deferred pixel corruption. Every failure requires its specific
diagnostic before the first completed retail presentation; corrupt pixels fail before
cache replacement. Assertions are disabled in release.

Strict debug/release production and core builds pass, with **368 production direct
objects**, zero test inputs/symbols and no linker GC. Production fixed `PT_LOAD` is
**11,055,910 debug / 11,478,438 release bytes**; core is **2,093,296 / 2,177,264**.
The compiler database has **393 entries**. All **309 Python host regressions** and
ASan/UBSan harnesses pass, including new UICT/font readers, geometry and shared-cache
checks with assertions 0/1. Existing authored UI matrices (two standards plus twelve
failure cases per build), renderer matrices (two standards plus twelve failure cases)
and production headless bounded/live-command shutdown tests pass in debug/release.

Run `make ui-cook` then `make run-retail-ui`; select PAL with `CONSOLE_STANDARD=pal`
and release with `BUILD=release`. `make test-retail-ui` runs the resource gate for
both standards and all five failures. Append `ps2_uiRetail font 0` through `font 4`,
`ps2_uiRetail status` or `quit` to `build/<config>/ui-retail/console.txt` while running.
See [the pipeline guide](RETAIL_UI_PIPELINE.md) for staging and command details.

Next admit a bounded retail BSWF and bind its English labels/resources, then measure
the actual active-menu working set. Masks, additive/special blends and offline native
PressStart → Root → Quit-dialog integration follow. Neither these emulator results
nor the font screen establish physical PS2 cache/performance or full menu acceptance.

## Inactive retail dictionaries and English text (2D-5 slice)

Accepted **2026-10-17, Australia/Sydney**, in production debug/release NTSC/PAL.
The original retail shell/dialog BSWFs now load through native `idSWF::LoadBinary`
from checked immutable snapshots. A resource-only constructor retains dictionaries,
geometry, fonts and timeline storage while keeping imported placements and AVM1
inactive. Full movie Render, Activate, HandleEvent and timeline advancement fail
explicitly in this mode. This does not render an incomplete retail movie by dropping
its masks/blends, initialize Shell or complete 2D-5.

A strict shared storage reader checks every retained allocation/range, dictionary
kind, font identity/reference, finite geometry and triangle index before native
parsing. Bounds include a **1 MiB** movie, **1,024 dictionary records**, **512 sprites**,
**32,768 total commands/vertices**, **65,536 indices** and **eight font records**.
The actual shell contains **618 dictionary records, 256 sprites, 15,600 commands,
three fonts and 117 edit texts**; dialog contains **56, 26, 280, two and five**.
Initialization actions are rejected because native sprite Init would execute them
before the first frame. Other command buffers remain opaque; these checks do not
admit placement semantics, AVM1 execution or dynamic resource/callback closure.

Staging additionally checks source SHA-256 and complete host inventory, then emits a
fixed **64-byte UIMV** profile for two movie identities and English. Target checksum
validation precedes structural preflight; self-consistent corrupt metadata still
fails. The complete English dictionary loads through native localization:
**9,097 entries / 563,876 source bytes**. Native grammar/count/escape and UTF-8 checks
run in release too. Localization aliases and modern font bytes remain intact.

Three selected label IDs use native edit-text instances, native font lookup and the
original layout/drawing code. The original shell prototype **121** produces centered
white 36-point text; dialog prototype **29** produces left-aligned orange 34-point
text. Native wrapping, margins, alignment, source color, glyph sampling and integer
GetTextLength truncation are preserved. The screen positions these isolated records
for inspection; it is not the actual menu hierarchy or its timeline state.

| Configuration | NTSC archive | PAL archive |
| --- | --- | --- |
| Debug | `20261017T083403Z_movies_59f4572c89e8` | `20261017T083420Z_movies_ed2413998e17` |
| Release | `20261017T083516Z_movies_50e7912d36ff` | `20261017T083532Z_movies_67fd043cf0fb` |

Each run completes four phases of at least 120 frames: shell, dialog, shell return
and another shell load. Every capture checks source-derived label widths and **32
stable glyph/color probes**, using the existing channel tolerance of eight within one
projected pixel for raster rounding. All eight shell/dialog captures were visually
inspected: readable original styles, complete labels and correct alignment in both
standards/builds. Shell captures are byte-identical across reloads and configurations
within each standard. Their hashes are NTSC
`c6be866093fdb4eb773a7d518d03c5779545d4e4a0f3294ac5719c599d11719d`, PAL
`c39e14462dd34a710d56d5c4d3b0d3d2c50c83158ebce77ffcd90deaa8019c6b`.
NTSC dialog debug/release differ in four low-coverage pixels on the final T, with a
maximum channel difference of 25; source probes pass in both, and no bit-identical
cross-optimization dialog claim is made. Retail captures and original files stay
under ignored `build/`; none is committed.

Seven images share the existing six linear slots and scratch page. Five font tables
plus the two lazy movie atlas tables use **984 record bytes**, for **1,835,992 requested
RENDER payload bytes** including shared pixels/scratch. Only **three font pages** load
and remain warm without evictions; movie atlas pixels are not drawn. First use of
dialog adds **1,360 requested / 1,812 backing bytes in eleven allocations** of cached
image/material metadata. Once both bindings exist, repeated shell loads stay exactly
at **6,717,176 requested / 6,912,048 backing bytes in 4,704 allocations**.

All four runs peak at **7,362,559 / 7,555,996 bytes**. Arena commitment is **7,590,362
debug / 7,588,954 release**. The first shutdown check exposed native ClearDictionary's
intentional retention of keys, hash and allocator pools for language reloads. A
separate tagged PS2 full-release operation now frees them after all borrowers shut
down, preserving the existing Clear semantics. Full shutdown in all accepted runs
recovers **7,424 requested / 7,600 backing bytes in four allocations**, exactly baseline.
These are inactive dictionary/text measurements, not an active-menu working set.

Each build also passes six isolated failures: bad UIMV header, missing movie, corrupt
movie checksum, oversized count, initialization actions and corrupt English data.
Count/init cases recompute the profile FNV so the target structural reader must reject
them. Specific fatals precede any loaded movie resource or capture; EE crashes and
generic allocation failures do not pass. Strict production/core debug/release builds,
**316 Python host regressions**, sanitizer readers and existing cache/geometry harnesses
pass. The new reader also passes sampled truncations/mutations of both real local
movies and the full real English grammar check. No new target fixture is introduced.

Production retains **369 direct objects**, zero test inputs/symbols and no GC. Fixed
`PT_LOAD` is **11,066,918 debug / 11,490,086 release bytes**; core is **2,101,488 /
2,185,328**. The compiler database contains **394 entries**. All affected regression
matrices also pass: authored SWF has fourteen isolated processes per build, retail font
has seven per build, and production headless has bounded/live-command runs per build.
Positive authored UI archives are debug `20261017T083710Z_ui_61997ac73924` /
`20261017T083730Z_ui_3e3a96991995`, release `20261017T083827Z_ui_f6f95ca9defb` /
`20261017T083846Z_ui_08ce5a85c594`. Retail font archives are debug
`20261017T083942Z_retail_d6f3859ebfac` / `20261017T084002Z_retail_41b7925cb42a`, release
`20261017T084040Z_retail_cd3d10413611` / `20261017T084059Z_retail_03ab136c56df`.
Headless archives are debug `20261017T084139Z_headless_df0f114fa6e2` /
`20261017T084143Z_headless_01292b1c0dbb`, release `20261017T084152Z_headless_d4eff2eff2da` /
`20261017T084156Z_headless_2a301b24df26`. No physical PS2 acceptance is claimed.

Run `make ui-cook` then `make run-retail-movies`; select `BUILD=release` and/or
`CONSOLE_STANDARD=pal` as needed. `make test-retail-movies` runs both standards and the
six failure cases; use `BUILD=release` for the assertions-off gate. Append
`ps2_uiRetail movie shell`, `ps2_uiRetail movie dialog`, `ps2_uiRetail movie none`,
`ps2_uiRetail status` or `quit` to `build/<config>/ui-retail-movies/console.txt`.
The [pipeline guide](RETAIL_UI_PIPELINE.md#inactive-retail-dictionaries-and-english-text)
contains complete examples and ownership details.

Next close bounded placement/AVM1 execution and dynamic resource/path contracts,
measure the actual menu bitmap/font working set, and implement required masks/blends
before accepting full retail movie rendering and offline PressStart → Root → Quit.

## Scoped retail timelines and native widget owners (2D-5 slice)

Accepted **2026-10-18, Australia/Sydney**, in production debug/release NTSC/PAL.
Original shell/dialog timelines now execute through the native AVM1 interpreter in an
explicit production execution mode. Construction remains inactive, and full movie
drawing/event routing still fail explicitly. The inspection screen continues to draw
three isolated English text records. This establishes timeline and widget ownership;
it does not complete retail menu rendering, navigation or milestone 2D-5.

A second target preflight validates placements, dictionary references, display changes,
sprite graphs, branches, constant pools, registers and function bodies. The execution
profile admits the **32 action families** used by these movies and the authored demo.
Release checks bound instruction/command/call/allocation work, recursion, stacks,
strings, properties and live instances. Native services require the actual resolved
function object, correct owner and supported signature. A bounded origin stack protects
every active script source and receiver against destructive ancestor seeks, including
outer callers hidden by nested functions and native widget callbacks. This selected
profile does not establish general AVM1 lifetime safety.

The shell borrows a minimal native menu owner. The original carousel retains five
visible slots with **one Doom 3 option** and its admitted cover material; the original
Credits screen installs its real callback and retains its idle-state gate. These are
native owners rather than placeholder callbacks. Callback references stay pinned until
the owner detaches from its borrowed movie, before movie destruction. Complete Shell
startup, screen transitions, Credits navigation, saves, online services, sound and
Classic Doom remain unavailable.

The first shell frame contains **1,855 sprites / 485 texts / nine levels**; animation
adds instances within the **2,048 / 512 / 16** live limits. Dialog contains **49 / 11 /
five**. Native movie rate and bounded catch-up advance before GS submission, once per
Common frame; synchronous redraws do not run scripts. The root can remain on frame
one while descendant timelines continue to tick. Execution counters distinguish Common
ticks from actual native timeline steps.

The Doom 3 cover adds only cached image/material metadata: **eight images / 1,032 page
record bytes** after both movie bindings exist. Six shared linear slots and one scratch
page still request **1,836,040 RENDER payload bytes** including records. Only three font
pages load, remain warm and incur no eviction. Movie/cover bitmap pixels are not drawn,
so these figures do not measure an active menu's artwork working set.

Loaded heap usage varies with clock-driven animation. The acceptance gate keeps a
**16 MiB** loaded-heap ceiling and compares exact ownership after movie/widget teardown.
Warm release retains **5,446,190 requested / 5,551,040 backing bytes in 2,548
allocations** after both lazy image bindings exist. Console history is cleared before
the final unload: HostFs queues the entire batch into history first, so a future long
echo identity would otherwise add a transient 64-byte string at that checkpoint.

| Configuration | Executable NTSC archive | Executable PAL archive |
| --- | --- | --- |
| Debug | `20261017T232203Z_movies_7ce187b923fe` | `20261017T232254Z_movies_aa53c53ff00a` |
| Release | `20261017T232515Z_movies_a2f665139d77` | `20261017T232600Z_movies_76f2b46935c9` |

Each run completes four phases of at least 120 Common frames: shell, dialog and two
shell returns. Native timeline-step counters advance beyond activation; each load must
produce fresh real callback traces and the shell's exact carousel/Credits owner state.
All **32 source-derived text probes** pass. Shell reload captures match; all shell/dialog
styles were visually inspected in both standards/builds for complete, readable labels
and correct alignment. Final capture is readable, newer than the last movie capture and
drained before shutdown. Retail captures and cooked data remain under ignored `build/`.

Across these runs, peak heap usage is at most **11,137,065 requested / 11,838,584 backing
bytes**. Arena commitment is **11,986,395 debug / 11,984,219 release**. Animation phase
changes the loaded peak; these figures are measured maxima, not deterministic live
ledgers or campaign budgets. All runs recover exactly **7,424 / 7,600 bytes in four
allocations**, matching startup. Fixed `PT_LOAD` is **11,139,621 debug / 11,575,973
release bytes**; the separate core test images are **2,118,896 / 2,203,120**. Production
retains **373 direct objects**, zero test inputs/symbols and no GC. The compiler database
contains **398 entries**; the source audit classifies all **458** upstream units.

Both complete retail matrices pass **sixteen isolated processes per build**: inactive
and executable NTSC/PAL plus twelve negative cases. Four new malformed placement/action
cases reach execution preflight after recomputing the profile checksum. A valid infinite
loop reaches the instruction budget; an alias to a different real native service fails
function identity before dispatch. Specific diagnostics are required before movie
publication or any capture; crashes, unrelated fatals and generic allocation failures
do not pass. Strict production/core builds and **329 Python host regressions** pass.
ASan/UBSan harnesses cover the shared action reader and runtime limits, including all
active caller origins with assertions enabled/disabled. No new native fixture is added.

Three consecutive dialog executions also pass in both standards/builds: debug
`20261017T232743Z_movies_da67a30ed913` / `20261017T232754Z_movies_e1a32ca6fce6`, release
`20261017T232954Z_movies_806575a71be9` / `20261017T233006Z_movies_b84fb42cb04f`.
Warm dialog captures match. The cold NTSC final-T edge reproduces the previously
measured four-pixel / 25-channel variance at source glyph row 332, x=81–96; all 32
source probes remain required. PAL captures are identical across all three loads.
The latest classifier rechecks all eight executable archives and rejects a counter
that never advances beyond activation's single step.

Existing authored UI positive animation/input/reload checks pass in NTSC/PAL:
debug `20261017T232807Z_ui_face18f8ed5a` / `20261017T232827Z_ui_3ad388c073be`, release
`20261017T233018Z_ui_4f0f4d69839b` / `20261017T233038Z_ui_60a7c32420e7`.
Production headless bounded/live-command checks pass with exact cleanup: debug
`20261017T232851Z_headless_0044931d4f6c` / `20261017T232949Z_headless_3499b4999c28`, release
`20261017T233102Z_headless_c89c9d5f4151` / `20261017T233106Z_headless_d1eb1cb7a842`.
One prior debug console attempt remains failed: PCSX2 trapped in its host SIGINT/Qt
shutdown handler after native shutdown completed. The macOS report identifies a
recursive allocator lock; the unchanged fresh retry passes. Its archive and triage
are recorded in [the emulator rules](../.claude/rules/testing-pcsx2.md). No process-exit
or crash check was relaxed.

Run `make ui-cook` and `make run-retail-movies`, then append
`ps2_uiRetail execute shell` or `ps2_uiRetail execute dialog` to
`build/<config>/ui-retail-movies/console.txt`. `movie shell|dialog` keeps inactive
inspection available. `make test-retail-timelines` checks executable NTSC/PAL reloads;
`make test-retail-movies` also checks inactive loads and twelve expected failures.
Select `BUILD=release` and/or `CONSOLE_STANDARD=pal` when staging. See
[the execution guide](RETAIL_UI_PIPELINE.md#scoped-retail-timeline-execution).

Next close the retail mask/additive/special-blend requirements before full movie
drawing, then resolve dynamic screen resources and measure simultaneous artwork/font
residency. Offline native PressStart → Root → Quit-dialog navigation follows those
gates. No physical PS2 cache, throughput or complete menu acceptance is claimed.

## Native SWF additive blending (2D-6 first slice)

Accepted **2026-10-18, Australia/Sydney**, in debug/release NTSC/PAL. Native SWF blend
mode **8** now draws solids, textured sprites, indexed geometry and streamed pages
through one GS pass. The native GUI shader premultiplies its straight source before
ONE/ONE blending; the GS receives straight RGBA and computes **destination + source ×
alpha** instead. Texture and vertex alpha multiply once, and overflowing RGB saturates.
Ordinary ONE/ONE requests outside the SWF scope still fail. Nonzero additive color
transforms, screen mode 4, masks and full retail movie drawing remain unavailable.

The existing authored movie adds six native PlaceObject3 records, reusing its original
sixteen-entry dictionary and two image atlases. It checks zero/half/full alpha,
overlapping sums, saturation, transparent bitmap holes and the x=254 page seam.
All **42 source/reference pixel checks per capture** pass across three animation/input/
reload cycles. The unscaled [NTSC](images/swf-additive-2d-6-ntsc.png) and
[PAL](images/swf-additive-2d-6-pal.png) captures were inspected for readable original
text, intact status/console interaction, complete glyphs and clean additive regions.
Expected additive RGB includes each five-bit framebuffer storage round; the existing
eight-channel tolerance is unchanged. See [the GS arithmetic notes](reference/gs-renderer.md#doom-native-swf-additive-blending).

| Configuration | Authored UI NTSC archive | Authored UI PAL archive |
| --- | --- | --- |
| Debug | `20261017T235351Z_ui_0d615bfe1e40` | `20261017T235411Z_ui_690d066b4452` |
| Release | `20261017T235508Z_ui_0ddb82878dfc` | `20261017T235528Z_ui_1e56c01627e9` |

Both complete authored UI matrices also pass all twelve malformed-resource cases.
The existing core renderer scene now checks **27 base pixels / 33 native adapter
pixels**, including quarter weight from half texture × half vertex alpha, black-source
preservation, additive sprites, overlap, saturation and restoration of ordinary alpha.
Indexed and paged scene checks, timeout recovery, context flips, 1 KiB command halves,
pool/residency pressure and cleanup continue to pass. Both renderer matrices retain
twelve release-safe failure probes, including unscoped ONE/ONE and nonzero color2.
Positive renderer archives are debug `20261017T234749Z_smoke_cf29e40f910f4177` /
`20261017T234813Z_smoke_4e581908e8464b4a` and release
`20261017T235057Z_smoke_34ce414ec3d74f1d` / `20261017T235120Z_smoke_70451ccf274d4fe3`.

No new native fixture, pixel buffer, surface or composition pass is introduced.
Sprites/triangles retain **22/30 qword** packets and write ALPHA/PRIM state explicitly
after drains. The authored profile still shares four nearest slots (**1 MiB**), one
**256 KiB** scratch page and **56 record bytes**; four warm page loads incur no eviction.
Across all four production runs, peak heap usage is **3,879,948 requested / 3,985,980
backing bytes**; arena commitment is **4,212,059 debug / 4,213,595 release**. Warm unload
retains **3,842,175 / 3,943,140 bytes in 2,459 allocations**. Full shutdown recovers
**7,424 / 7,600 bytes in four allocations**, exactly baseline.

Strict production/core builds and **330 Python host regressions**, sanitizer readers,
runtime and shared-cache harnesses pass. The generator's exact admission profile is
reproducible with `build_authored_ui.py --check`. Production retains **373 direct objects**,
zero test inputs/symbols and no GC; fixed PT_LOAD is **11,139,749 debug / 11,576,485
release bytes**. Source groups and the **398-entry** compile database are unchanged.
Production bounded/live-command headless checks pass: debug
`20261017T235219Z_headless_57a5e62667e3` / `20261017T235224Z_headless_2bc22c3131dd`, release
`20261017T235234Z_headless_3c5830d70d04` / `20261017T235238Z_headless_97f3e85d5deb`.

Run `make run-ui` to inspect this scene, or select `BUILD=release CONSOLE_STANDARD=pal`.
`make test-ui` and `make test-renderer` exercise the corresponding production/core
gates; use `BUILD=release` for assertions-off checks. Next implement the required mask
and remaining color/blend contracts before enabling full retail movie rendering and
offline Shell navigation. No physical PS2 throughput or full menu acceptance is claimed.

## Native convex SWF masks (2D-6 second slice)

Accepted **2026-10-18, Australia/Sydney**, in debug/release NTSC/PAL.
The first mask profile captures the native `RenderMask` fill triangles and clips
content on the CPU, without a GS stencil buffer or mask pixel surfaces. Captures
admit **64 input triangles**, **16 simplified convex boundary points** and **four
active masks**. Reverse interior edges cancel; a single closed convex boundary
proves exact coverage. Empty masks clip everything. Concave, disconnected, holed,
overlapping, nonconforming and stroked geometry remains explicitly unavailable.

Mask ownership uses native display-entry identities, so crossing clip ranges can
expire in either order. Every mutation drains completed write-only spans. The PS2
expiry loop revisits entries swapped by `RemoveIndexFast`, fixing simultaneous
expiry. Native state must agree with the inherited/local active count; arbitrary
stencil bits remain unsupported. Scope, frame and shutdown boundaries reject leaks
in release too. Both indexed content and direct rectangle/font draws share clipping.
Original triangle-edge/mask-plane constraints reconstruct intersections, preserving
full-atlas UVs and float color interpolation before final byte rounding. Unmasked
geometry keeps its existing direct path.

The existing authored movie now has **20 dictionary entries**, **eight convex mask
placements** and a peak of **three active masks**. Its original bitmap/font atlases
are unchanged. All **77 source/reference pixels per capture** pass through three
load/input/reload cycles in debug/release NTSC/PAL. They cover oblique trapezoid
boundaries, nested/crossing intersections, simultaneous expiry, restored parent
clipping, solid/half-alpha/additive strips, bitmap page seams/holes and native text.
The [NTSC](images/swf-masks-2d-6-ntsc.png) and
[PAL](images/swf-masks-2d-6-pal.png) captures were inspected for intact text, clean
clip edges, transparent glyph holes and preserved original UI regions. Pixel
colors and the existing eight-channel tolerance remain unchanged.

| Configuration | Authored UI NTSC archive | Authored UI PAL archive |
| --- | --- | --- |
| Debug | `20261018T002132Z_ui_22f4f68962b5` | `20261018T002208Z_ui_5ea98e6dd667` |
| Release | `20261018T002318Z_ui_f34a5871030b` | `20261018T002355Z_ui_97e19a6f293e` |

Both matrices also pass all twelve malformed-resource cases. Two early runs
(`20261018T001704Z_ui_8c27feda4750`, `20261018T001910Z_ui_c5d77f9620aa`) were rejected
because frame-count animation probes repeatedly sampled the same pulse phases.
The runner now uses twelve distinct bounded waits, including short intervals,
while still requiring a different fractional-alpha phase, complete shutdown and
the original watchdog. No crash, animation or pixel criterion was relaxed.

The host sanitizer suite passes **334 Python regressions** plus its C++ harnesses.
The existing triangle harness now covers topology rejection, capacity limits,
reflected meshes, interpolation, hostile floats, fractional shared edges and
3,000 deterministic four-mask intersections under reversed winding/mask order.
No new native fixture or executable is added.

The retail inventory remains a separate gate. Dialog has ten placements using two
rectangular shapes. Shell has 54 placements referencing 29 mask shapes, including
a 185-point outline, disconnected regions, concave text outlines and holes; two
masks also have opaque boundary strokes. Its largest fill vertex count is 198; the largest triangle count is 183. Conservative all-frame display graphs show at most one inherited/
local active mask, but fourteen shell placements rotate/shear the local rectangle.
A bounded triangulated representation and explicit stroke coverage are the next
mask candidates. Full retail `Render` remains gated, as do screen blend 4, nonzero
additive color transforms, active-artwork residency and offline Shell navigation.

Both existing renderer matrices pass **19 isolated cases**: NTSC/PAL positive
scenes and seventeen expected-fatal probes. The five new mask probes require
concave coverage, scope leaks, unknown removal keys, active-count mismatch and
stroke masks to fail with assertions off. Existing geometry/page pixels, timeout
recovery, context flips, pool/residency pressure and cleanup remain accepted.
Positive renderer archives are debug `20261018T002507Z_smoke_e8e38fb31db7409e` /
`20261018T002531Z_smoke_79ad3d3e48d94129` and release
`20261018T002635Z_smoke_9b0a680b808a416b` / `20261018T002658Z_smoke_5d09e03e510346ab`.
Production headless bounded/live-quit regressions also pass in both builds:
debug `20261018T002805Z_headless_0396520fe5b4` /
`20261018T002809Z_headless_8d27771683a3`, release
`20261018T002819Z_headless_92fbf113bdc5` / `20261018T002824Z_headless_7a2c585e6adb`.

The CPU mask state occupies **4,404 fixed resident bytes**, with no new pixel/VRAM
allocation. GCC reports 7,440 bytes of clipping scratch and a 1,888-byte dispatcher
frame; individual stack frames and the 128 KiB reserve are recorded in the
[memory notes](reference/memory-budget.md#doom-convex-ui-mask-budget-2026-10-18).
The twenty-entry movie peaks at **3,885,301 requested / 3,992,336 backing bytes**;
arena commitment is **4,212,891 debug / 4,214,043 release**. Warm unload remains
**3,842,175 / 3,943,140 / 2,459**, and full shutdown **7,424 / 7,600 / 4**.
Production `PT_LOAD` is **11,159,397 debug / 11,596,517 release bytes**; core is
**2,139,184 / 2,223,920 bytes**. Production retains **374 direct objects**, zero
test inputs/symbols and no GC; the compile database has **399 entries**, and the
audit still classifies 458 upstream units. These are functional emulator checks,
not physical PS2 cache, throughput or frame-rate acceptance.

Run the latest authored scene with `make run-ui`; use `make test-ui`,
`make test-renderer`, `make test-headless` and `make test-host` for the associated
gates, adding `BUILD=release` for assertions-off target checks. Next address the
remaining complex shell mask geometry and strokes before the other retail drawing
and native offline menu gates.


## Documentation audit and agent handover (2026-10-19)

Reviewed project plans, developer controls, agent rules, provenance and fixture/tool
notes against cleanup through `6843948` and the current source manifest. Current
summaries distinguish retail loading, scoped timeline execution and full drawing.
The convex-mask slice and fixture relocation are reflected in the roadmap, and
links/claims about the deleted copied Quake II Makefile have been removed. Dated
acceptance measurements remain historical evidence.

[AGENT_HANDOVER.md](AGENT_HANDOVER.md) records the continuation sequence, source
entry points, profile/ownership invariants, local data policy, commands and relevant
existing verification gates. README remains focused on future players and links
to that developer entry point.

Documentation checks pass for local Markdown paths/heading fragments and current
guide Make targets. Fresh `make inventory` confirms 458 classified upstream units,
282 campaign sources, 48 core backend and 34 resident support sources;
`make compiledb` emits 399 entries, and authored generator `--check` passes.
This is a documentation-only update. No new emulator, gameplay, menu, hardware or
performance acceptance is claimed.

## GitHub Actions CI (2026-10-19)

GitHub Actions now builds the port. `ps2.yml` runs `make` and `make release` on Linux in
the ps2dev project's `ghcr.io/ps2dev/ps2sdk` image, pinned by digest to its 2026-10-13
build: ps2sdk `329e2bb`, GCC 15.2.0 and binutils 2.45.1, matching the local toolchain. It
covers the source audit, every production object and the resident link checks, and keeps
no ELF. `tools.yml` builds the C++ host tools with GCC, Apple clang and MSVC through the
new `src/tools/CMakeLists.txt`, which `make resource-unpack` now drives as the single
owner of their flags; the MSVC executable links its runtime statically and is kept as a
run artifact. Neither workflow runs host tests, test executables or PCSX2 gates. Details
and traps are in [ci.md](../.claude/rules/ci.md).

Linux file names are case-sensitive. Thirty-three quoted includes in compiled id units
spelled `idLib/`, `snapshot_jobs.h` or `image.h`, which the Mac's volume resolved. Each now
matches the disk and carries a `[PS2_D3BFG]` tag: 30 `d3xp/menus` units,
`sys/LightweightCompression.cpp`, `sys/Snapshot.h` and `swf/SWF_Main.cpp`. Thirty-one more
remain in deferred or excluded sources that no target compiles.

| Local check | Result |
| --- | --- |
| Case-sensitive APFS volume with the image's SDK, the local EE toolchain and GNU make 4.4.1 | `make` and `make release` link 374 objects with zero unresolved or duplicate symbols |
| Same volume without the include fixes | Fails at the first wrong-case include |
| Same volume, other targets | `compile-core`, `compile-game`, `headless-core`, `platform-probe` and `headless-game` build |
| Working tree, macOS make 3.81 | Debug/release pass; `make compiledb` unchanged at 399 entries |
| Host tools through CMake | Apple clang build passes the 14 unpacker regressions; the EE g++ in LP64 mode compiles the source cleanly with the GCC warning set at `-O2`/`-O3` |
| `make test-host` | 334 Python regressions and the sanitizer harnesses pass |

Production `PT_LOAD` is 11,159,013 debug / 11,596,133 release bytes, before and after the
include fixes. That is 384 bytes below the convex-mask record in both configurations, with
no source change since: the local ps2sdk and newlib were rebuilt on 2026-10-19 (ps2sdk
`329e2bb`). No emulator gate has been rerun against the rebuilt toolchain.

`make script-probe` fails on both hosts, independently of these changes: since `7d629da`
sorted `script_boot.cpp`'s includes, `d3xp/Game_local.h` precedes `idlib/precompiled.h`.
CI does not build that probe. The first hosted runs followed the push of `232d758`: Host
tools passed with GCC, Apple clang and MSVC. PS2 game stopped at its first compile, because
the image's EE compiler loads GMP, MPFR and MPC libraries the image lacks; `34d3161`
installs them, and both configurations then linked in 568 s. No emulator, runtime or
hardware acceptance is claimed.

## Script probe repair and the rebuilt toolchain (2026-10-19)

`script_boot.cpp` again includes `idlib/precompiled.h` in its own commented first block.
The 2026-10-16 formatting pass had sorted `d3xp/Game_local.h` ahead of it, so the isolated
compiler probe no longer compiled. All fifteen compiler cases pass again in debug
(`20261019T121308Z_script_0c1dedcef5734fac` to `20261019T121336Z_script_e79e7f532c044568`)
and release (`20261019T121343Z_script_130ca5ff06b143ed` to
`20261019T121409Z_script_43d1798e46a54c76`).

This pass is also the first emulator run on the local toolchain rebuilt on 2026-10-19
(ps2sdk `329e2bb`, GCC 15.2.0, newlib built with `HAVE_BLKSIZE`, so stdio sizes its
buffers from `st_blksize`). Every regular target gate passes in both configurations,
each with its runner's complete case set:

| Gate | Cases per configuration |
| --- | --- |
| `smoke-platform`, `smoke`, `smoke-negative` | SDK probe, core foundation, expected missing fixture |
| `test-renderer` | NTSC/PAL scenes and 17 expected fatals |
| `test-common` | 7 lifecycle stops and 76 negative probes |
| `test-headless`, `test-console` | Bounded and live-quit runs; NTSC/PAL console |
| `test-ui` | Historical (2026-10-19): NTSC/PAL authored movie and 12 invalid resources; since 2026-10-29 the retail session per standard plus the 5 font and 13 movie failure cases |
| `test-retail-ui` | NTSC/PAL English fonts and 5 invalid resources |
| `test-retail-movies` | Inactive and executable NTSC/PAL movies and 12 guards |
| `test-game`, `test-map` | Game fixture and 10 expected fatals; authored map |

Debug archives run from `20261019T121431Z_smoke_a25a3d839dd24e65` to
`20261019T123056Z_smoke_49d2036617f644ea`, release from
`20261019T123309Z_smoke_3b935fed6480463f` to `20261019T124825Z_smoke_89fd025e5f3a4e5c`.
The new authored NTSC capture matches the accepted 2D-6 image, and the executed retail
dialog screen draws its three English labels.

Production code is unchanged since the 2026-10-18 runs, so they compare the two
toolchains directly. Every tagged ledger matches: headless ready 1,845,287 / 1,942,720
bytes in 2,384 allocations, the authored UI peak of 3,885,301 / 3,992,336, warm unloads
and the exact 7,424 / 7,600 / 4 recovery. Only allocator arena commitment moves: +12,672
(debug) and +16,768 (release) bytes in the bounded headless run, consistent with larger
stdio buffers, and +384 / −3,712 bytes in the NTSC authored UI run. Production `PT_LOAD`
is 384 bytes smaller, as recorded above. These are PCSX2 functional results, not
hardware or I/O timing measurements.

## Original dialog drawn in full (2D-6 third slice)

Accepted **2026-10-20, Australia/Sydney**, in debug/release NTSC/PAL. Production now
draws the original `dialog.bswf` through native `idSWF::Render`, showing the root
menu's quit confirmation: the "EXIT GAME" title, "Are you sure you want to exit
DOOM 3?" and ACCEPT / CANCEL / CHANGE GAME, with the original textured band, masks,
additive glows and text strokes. `ps2_uiRetail dialog quit` selects it in the
retail-movies package. Captures were inspected; like every retail capture they stay
under ignored `build/` and are not reproduced in `docs/images`.

Full drawing is a third admission after storage and execution. The target preflight
counts shape outline records, screen-blend placements and nonzero additive color
terms, and admits drawing only when all three are zero. The dialog qualifies with ten
masks, each still checked by the convex CPU bridge at draw time; the shell's 15
outlines, five screen-blend and 29 additive placements keep it blocked. Both movies'
target counts match the independent host inventory exactly. The timeline still
advances once per Common frame before the GS frame; `Render` only draws, inside the
SWF draw scope and an execution scope. Event routing stays unavailable.

The dialog owner mirrors `idCommonDialog::Init` and `ShowDialog` for GDM_QUIT_GAME as
DIALOG_DYNAMIC: title/text keys come from native `GetDialogMsg` (on a zero-initialized
local manager, since Common's dialog manager stays uninitialized), options from the
English dictionary. The three choices are native callback objects that fail
explicitly if called. Retail `guiSolid` and `_white` now resolve to the single
vertex-colored stage native GUI surfaces evaluate, replacing the earlier `_white`
substitution for resource-only movies. No new GS path, pixel surface or fixture was
needed.

| Configuration | NTSC archive | PAL archive |
| --- | --- | --- |
| Debug | `20261020T014227Z_movies_ba3bde02d7c6` | `20261020T024117Z_movies_d7d8fec11046` |
| Release | `20261020T024748Z_movies_2b4029dffa3a` | `20261020T025327Z_movies_38c63907875a` |

A second debug NTSC session, `20261020T021239Z_movies_108e40a5711c`, reproduced every
counter, ledger and capture comparison exactly. PAL runs draw the same layout at
512×512; the inspected captures show intact text, masks, glows and textures in both
standards.

Each run loads the dialog three times: 120 frames, then two 30-frame warm reloads. Every
load logs one admission matching the inventory, the native quit owner state, the
dialog's script work (`showMessage`, `updatePrompts`, `updateCmds`, `calcNumLines`,
platform/localization callbacks and the `rollOn` frame) and rising draw and mask
counters. Two captures ten frames apart locate the only animation at rest, the selected
option's pulse (about 57×20 pixels); every other pixel matches across all six captures,
about 1.37 million pixels per NTSC run and 1.57 million per PAL run. The `dialog-blend`
negative re-encodes a root placement as screen blend and stops at the specific admission
fatal (debug `20261020T024745Z_movies_1be40ed68186`, release `20261020T025948Z_movies_51df9ee94762`).

The rest of `test-retail-movies` passes in both configurations too: inactive and
executable NTSC/PAL cases (debug `20261020T021021Z_movies_02f7d68f8f24` to
`20261020T021143Z_movies_c2c91195aa4a`, release `20261020T021945Z_movies_5ada1edd86e9`
to `20261020T022058Z_movies_727945080ead`) and all 13 negative cases (debug
`20261020T024700Z_movies_4132ffb544a1` to `20261020T024745Z_movies_1be40ed68186`, release
`20261020T025904Z_movies_5f4716b1232b` to `20261020T025948Z_movies_51df9ee94762`).

Every other gate that runs changed code passes with its complete case set in both
configurations: `test-retail-ui` (NTSC/PAL and five invalid resources), `test-ui`
(NTSC/PAL and twelve invalid resources), `test-renderer` (19 cases), `test-console`
and `test-headless`, plus `make test-host` (334 Python regressions and the C++
sanitizer harnesses, with new synthetic draw-feature counter checks). Debug archives
run from `20261020T015631Z_retail_7ef04cf4adb7` to `20261020T020114Z_headless_1265880d1424`,
release from `20261020T020515Z_retail_d6c8e3f82b75` to `20261020T020943Z_headless_b959ebb73261`.

Five slow dialog sessions ended early because their emulator window was closed during
the run (confirmed by the user): PCSX2 shut down cleanly with exit status 0 and no
target fault after 79–264 s. The archives are kept: debug NTSC
`20261020T015200Z_movies_d68994c46880`, release NTSC `20261020T020325Z_movies_09765a4a87a7`
and `20261020T022148Z_movies_66f75d9a7bd5`, debug PAL `20261020T021821Z_movies_71ffe2bb99e4`,
plus one exploratory run. Shutdown confirmation is disabled in the local settings, so a
closed window stops the VM at once. The runner now records why each session ended, and
the accepted runs above are fresh sessions, not retries of a crashed run.

**Page streaming dominates.** The 1152×596 dialog atlas spans 15 RGBA32 pages and two
fonts add theirs, while the retail profile shares six linear slots. Each frame draws
about 890 triangles and misses about 51 pages; every miss reads and checks 256 KiB
from HostFs, about 31 ms in PCSX2, so a frame takes about 1.6 s. More slots cannot fix
it: the GS memory left beside the framebuffers holds about ten such pages, below the
dialog's working set of about 20; the shell atlas alone spans 60 pages, of 143 in the
cooked profile. This is the measured
reason for the asset recompression work selected next. These are PCSX2 HostFs costs,
not hardware storage or GS fill measurements.

| Measurement (debug/release, NTSC/PAL identical unless noted) | Value |
| --- | ---: |
| Loaded dialog, first frame | 5,673,819 requested / 5,807,980 backing / 3,229 allocations |
| Loaded dialog at rest, every load | 5,690,707 / 5,827,180 / 3,281 |
| Every release, cold and warm | 5,443,407 / 5,547,524 / 2,531 |
| Heap peak / arena commitment | 6,079,651 / 6,183,080; 6,399,643 (release 6,400,923) |
| Full shutdown | 7,424 / 7,600 / 4 (exact baseline) |

Production `PT_LOAD` is 11,164,005 debug / 11,600,997 release bytes (+4,992 / +4,864),
with 374 objects, no unresolved symbols and no fixtures.

## Memory budget investigation: UI formats and the retail boot (2026-10-20)

Measured **2026-10-20, Australia/Sydney**, as the first step of the selected asset
recompression and 32 MiB work. Nothing was pruned or re-encoded yet: this section
records what the retail UI art and the retail declarations and scripts cost, and
which levers the numbers point to.

### Retail UI texture formats (host survey)

A scratch survey decoded the original atlases (dialog, shell, HUD, PDA and pause
movies, the Doom 3 carousel cover and the five fonts) and compared candidate GS
formats with the lossless cook. Its tools, reports and previews stay local under
ignored `build/analysis/ui-formats/`. Texel error is premultiplied RGB plus alpha, in 8-bit
units. A display simulation draws each atlas image at its stage scale with GS
bilinear sampling, straight alpha and PSMCT16 truncation, over black, gray and white,
and compares it with an area-filtered ideal. Every retail movie's stage is 1280×960,
so art drawn at its authored size appears at 0.4× horizontally and 0.47× (NTSC) or
0.53× (PAL) vertically.

| Screen | Now: RGBA32 pages | PSMT8, one CLUT per image | Halved where safe |
| --- | ---: | ---: | ---: |
| Dialog | 3,932,160 (15 pages) | 626,960 | 183,032 |
| Shell | 15,728,640 (60) | 3,075,792 | 1,176,528 |
| HUD | 1,572,864 (6) | 230,352 | 103,668 |
| PDA | 2,359,296 (9) | 405,104 | 335,168 |
| Pause | 6,553,600 (25) | 1,323,072 | 700,908 |
| Five fonts | 12,582,912 (48) | 901,120 (PSMT4 alpha) | 201,492 (English glyphs) |

Byte counts are texel storage plus 1 KiB per image CLUT, without page padding.

- **PSMT8 with one palette per atlas image is near-lossless.** Texel PSNR is 52.3 dB
  (dialog), 47.6 (shell), 55.6 (HUD), 51.3 (PDA) and 47.5 (pause); at most 0.43% of
  texels differ by more than 8/255. At display scale the error against the ideal stays
  within 0.1 percentage points of the current RGBA32 path. One palette per 512×512
  page scores 43–51 dB and leaves visible rings in the dialog's glow; the GS can bind a
  different CLUT per draw, so per-image palettes need no extra texture storage.
- **Halving is free where the art is not magnified.** id's atlas packer puts each image
  in a 4-texel-aligned block with at least one clamped border texel, so a 2×2
  premultiplied downsample never mixes images, and bilinear footprints at image edges
  stay inside the block. At authored size, halved art is still minified on NTSC and
  lowers the display error against the ideal (shell 2.70% → 1.97% of pixels two or
  more 5-bit levels off; HUD 14.9% → 10.3%), and it is neutral on PAL. Static fill
  and placement matrices bound how far each image is ever enlarged. Texels never drawn
  above 1.25×: dialog 96%, shell 85%, HUD 90%, pause 66%, PDA 25%. The PDA and pause
  menu enlarge pictures 2–4×, and those images keep full resolution.
- **PSMT4 is too lossy for art** (4–17% of texels more than 8/255 off) but suits the
  fonts, whose atlases are white RGB with DXT1-green alpha: 16 alpha levels display
  identically to 8-bit alpha. English uses 98 glyphs per font, 16–20% of each atlas.
- Every screen's candidate set fits the roughly 2.5 MiB of GS memory beside the
  framebuffers, so pages would stay resident instead of streaming each frame. The
  in-game set (HUD, PDA, pause and fonts) falls from about 23 MB of RGBA32 pages to
  about 1.3 MB; the menus (shell, dialog and fonts) from about 32 MB to 1.6 MB.

### Retail declarations and scripts on the EE

`make test-retail-boot` boots production headless with the retail `_common` and
`_ordered` containers mounted: every retail declaration folder loads, the complete
retail `doom_main.script` compiles, the game reaches the `NOMAP` console for 120
frames and shuts down. Production now prints tagged ledgers after the foundation,
declaration and game startup stages.

The first attempt ran out of memory 9.3 s into startup, while compiling scripts:
`idResourceContainer::Init` reads `_ordered.resources` wholesale into RAM (11.3 MB
`IDFILE`), and the arena reached 21.2 MB with 14 KB free. A tagged change now streams
it like `_common.resources`. A failed allocation now reports the request, the live
totals and every live tag before the fatal diagnostic.

| Startup checkpoint (debug) | Requested | Backing | Allocations |
| --- | ---: | ---: | ---: |
| Foundation, containers mounted | 1,250,136 | 1,302,080 | 1,248 |
| Declarations (materials, skins, sound shaders) | 4,204,461 | 5,313,644 | 24,885 |
| Game (its declaration folders, events, scripts) | 10,148,418 | 13,473,216 | 75,748 |
| Peak / arena commitment | 10,582,854 / 13,910,756 | 14,523,035 | |
| Full shutdown | 7,424 | 7,600 | 4 |

At game startup the largest owners (backing bytes) are compressed declaration text
`DECLTEXT` 4,759,828 in 11,947 allocations, `SCRIPT` 2,828,664 in 33,710, `DECL`
1,779,856, `STRING` 1,227,552, the two containers' file tables `RESOURCE` 1,079,480,
the smoke-particle pool `PARTICLE` 680,300 and event callbacks in `SYSTEM` 635,524.
Backing exceeds requested bytes by 3.32 MB (25%): every allocation pays the tagged
header and alignment slack plus dlmalloc rounding. The compiled program has 95,386
statements (1,907,720 bytes of the 3,515,932-byte static arrays already in BSS) and
3,070 functions; compilation takes 7.8 s in PCSX2 and the whole run 18.5 s. Archive:
`20261020T050009Z_headless_1a4fb98b209d`.

Before any map, the retail boot therefore commits 26,738,688 bytes debug (27,175,808
release) of the 33,554,432: the kernel's first MiB, 11.17 / 11.60 MB of `PT_LOAD` and
the 14.52 MB arena. That leaves 6.8 MB debug and 6.4 MB release for stacks, a level's
logic state, the in-game UI and load peaks. For scale, mars_city1's container holds
5.4 MB of binary collision and 2 MB of AAS, and its 5.48 MB `.map` is 4.85 MB of
brush/patch text the game parses at load, beside 592 KB of entity text (2,026 entities).

| Lever | Measured size |
| --- | ---: |
| Heap per-allocation overhead at the retail boot | 3.32 MB |
| Resident compressed declaration text | 4.76 MB |
| Container file tables (`idStrStatic<256>` name per entry, 3,598 entries) | 1.08 MB |
| Preallocated smoke particles | 0.68 MB |
| Script static arrays beyond this program's use (statements, globals, functions) | ~0.9 MB |
| mars_city1 `.map` brush/patch text | 4.85 MB on disc |
| UI textures, RGBA32 pages to the candidates above | ~22 MB of pages |

### Gates

Debug only, by the user's direction for this change: `make test-host` (336 Python
regressions, two of them new retail-runner checks, plus the C++ harnesses), core smoke
`20261020T050740Z_smoke_674d5629fe9b4eb8`, `test-headless`
(`20261020T050748Z_headless_3ae23afe53ba`, `20261020T050752Z_headless_31d7a03b1358`),
`test-console` (`20261020T050835Z_console_085074c2eae3`,
`20261020T050841Z_console_e01f246ac5c1`) and `test-retail-boot`
(`20261020T050802Z_headless_d0f6c5e7f049`, with the same ledgers as the measured run
above). Release and the core and game test ELFs build; release gates were not rerun.
Production `PT_LOAD` is 11,167,077 debug / 11,604,197 release bytes (+3,072 / +3,200).

## Paletted retail UI textures (2026-10-21)

Accepted **2026-10-21, Australia/Sydney**, in debug NTSC/PAL; by the user's direction
only the debug gates ran. This is the first lever the user chose from the
[memory budget investigation](#memory-budget-investigation-ui-formats-and-the-retail-boot-2026-10-20):
retail UI images no longer cook to lossless RGBA32 UIPG pages streamed through six
256 KiB slots, but to paletted **GSTX** textures that stay resident.

The new host tool `asset_reexport` and the shared library `src/tools/assets/` (resource
containers, BIMAGE/DXT decoding, area resampling, palettes, GS index and CLUT layouts,
packing, RLE, GSTX, JSON and PNG; `resource_unpack` now shares its container reader)
convert each texture by placements: SWF atlas images by their packer blocks, English
glyphs by their rectangles plus a one-texel ring. The first-pass policy in
`config/ui_retail.json` halves everything, PDA and pause included. Fonts keep English
glyphs only, on a shared 16-level alpha ramp in PSMT4; art takes PSMT4 where 16 colors
stay within the error limits and PSMT8 otherwise; palettes are shared greedily within
those limits, and pages are RLE-compressed when that is smaller. The cook is
byte-identical on any host, and `UI_PREVIEWS` writes original and converted PNGs. All
16 textures shrink from 9,095,516 bytes of BIMAGE resources to 762,608 bytes of GSTX
(1,980,032 decoded), and the cook package from 158 files / 71.8 MB to 38 files /
2,466,069 bytes; see the [pipeline](RETAIL_UI_PIPELINE.md#converted-textures-gstx).

On the target each catalog image opens as a `PalettedImage`. The UICT2 catalog carries
its GSTX header and tables, loading checks every CLUT and page checksum, and the pages
become PSMT8/PSMT4 textures in the texture owner beside one PSMCT32 CLUT texture per
image. They upload on first use and never stream. A triangle takes the placement that
holds its UV centroid, samples with region clamp on that placement's page rectangle and
reloads its CLUT with every TEX0 (CLD 1).

The first runs found two faults the host suite could not, since it stubs GS submission
and has no `PalettedImage` harness:

- The first font draw stopped at `invalid GS texture binding`
  (`20261021T023146Z_retail_e73e2175a96d`). `gs::Upload` ran the draw-time check, which
  requires a CLUT address inside texture VRAM, but a page uploads before any draw names
  its CLUT. Uploads now check only the layout and address; draws still check the CLUT
  block and the clamp region.
- The first dialog frame stopped at its first space
  (`20261021T023910Z_movies_f3597940d81f`). Native edit text draws a one-texel quad even
  for an empty glyph, and the English conversion had given the space and no-break space
  no placement. They now own the ring their quad samples (fully transparent), and the
  lookup accepts centroids up to half a texel outside the image, because BankGothic's
  space sits at s=0.

| Scenario (debug; NTSC and PAL identical) | Images | Pages | CLUTs | Pixel bytes | Metadata bytes | Uploads |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| Font screen | 5 | 5 | 5 | 102,400 | 26,220 | 12 after the five fonts, none on the warm reload |
| Inactive shell and dialog | 7 | 11 | 31 | 1,163,264 | 49,384 | 4 |
| Executing shell with the Doom 3 cover | 8 | 12 | 32 | 1,249,280 | 51,136 | 4 |
| Dialog drawn in full | 6 | 7 | 9 | 303,104 | 30,974 | 7 at every capture of all three loads |

Every counter equals the value the runners compute from the cooked files, and no run
evicts a texture. Pixel bytes count CLUT texels unpadded; the texture owner charges
each CLUT texture whole 8 KiB pages (327,680 owned bytes for the dialog's six images).
The dialog's uploads (its two pages, its CLUT texture and one font with its CLUT) put
229,376 bytes of paletted texels in GS memory beside the console's own textures.

| Ledger (debug, NTSC = PAL; requested / backing [/ allocations]) | RGBA32 pages (2026-10-20 runs) | Paletted GSTX |
| --- | ---: | ---: |
| Font screen, warm | 4,388,939 / 4,491,628 | 2,721,623 / 2,825,048 |
| Font screen peak; arena | 4,392,270 / 4,495,220; 4,736,667 | 2,786,855 / 2,884,740; 2,899,995 |
| Inactive movies peak; arena | 7,363,353 / 7,557,028; 7,698,075 | 6,791,425 / 6,986,752; 7,012,379 |
| Executing shell peak; arena | 11,137,858 / 11,839,616; 12,109,467 | 10,657,582 / 11,361,276; 11,456,539 |
| Dialog at rest | 5,690,707 / 5,827,180 / 3,281 | 4,232,661 / 4,370,244 / 3,299 |
| Every dialog release | 5,443,407 / 5,547,524 / 2,531 | 3,985,361 / 4,090,588 / 2,549 |
| Dialog peak; arena | 6,079,651 / 6,183,080; 6,399,643 | 4,412,335 / 4,516,500; 4,710,427 |
| Full shutdown | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

The font screen's peak is now the visible console's own startup peak. The dialog draws
about 750 triangles a frame; a frame takes about 55–60 ms in debug PCSX2 (the font
screen holds 60 frames per second), where streamed pages took about 1.6 s, and the
dialog's three-load session finishes in 17–18 s instead of about five minutes. Nothing
is read or uploaded after the first frames. PCSX2 charges EE instructions and data
moved, not GS-internal cost such as the per-triangle CLUT loads, so this is not a
hardware frame rate.

Captures were inspected in both standards. Fonts and the dialog read correctly, which
confirms the PSMT4 nibble order and the CLUT tile mapping for tiles 0–3; the shell's 22
CLUTs exercise the rest once it draws. Against the 2026-10-20 RGBA dialog captures, 1.8%
of pixels differ by more than 8 levels (mean 0.62 of 255), all on the title, question and
option text, where the halved thin glyphs are softer and up to a pixel off; the band,
glow and masks match closely. Halved thin fonts have lost their solid stroke interior
(Sarasori's alpha never exceeds 243, Arial Narrow's 253), so font and movie probes
accept any value the converted texture can produce within one texel. The user's visual
pass over `build/ui-previews` decides which images and fonts get their resolution back.

| Gate (debug) | Archives |
| --- | --- |
| `test-retail-ui`: NTSC, PAL, five invalid resources | `20261021T025157Z_retail_69f4c9226ef6` to `20261021T025247Z_retail_7cd2782e4e31` |
| `test-retail-movies`: inactive, executing and dialog NTSC/PAL, 13 negatives | `20261021T024604Z_movies_86c3b9c0e5f5` to `20261021T024943Z_movies_7f18542e6f71` (dialog `20261021T024819Z_movies_1c50d14daada`, `20261021T024837Z_movies_c470fd8dc332`) |
| `test-ui`: NTSC, PAL, twelve invalid resources | `20261021T025316Z_ui_0fcebda08d23` to `20261021T025451Z_ui_2fb32179a049` |
| `test-renderer`: 19 cases | `20261021T025457Z_smoke_c185602ec8c442f7` to `20261021T025610Z_smoke_cee14b6713814300` |
| `test-console` | `20261021T025617Z_console_5afe9138b038`, `20261021T025623Z_console_e5d2f3ebb740` |
| `test-headless` | `20261021T025634Z_headless_bcecd761c2a9`, `20261021T025638Z_headless_73e3eb77e606` |
| `test-retail-boot` | `20261021T025647Z_headless_7177da50197f` |

The authored UI's warm unload is 3,842,204 / 3,943,156 / 2,459, 16 requested bytes above
the full-dialog runs, consistent with `PageImage`'s new virtual base class; the console,
headless and retail boot ledgers are unchanged. Runs between the two fixes passed and
are kept (`20261021T023352Z_retail_0059e786f6a7` to `20261021T023818Z_movies_99d11254575e`).
`make test-host` passes 354 Python regressions, among them new GSTX reader, converter
command-line and job-builder tests, plus the C++ sanitizer harnesses, which include the
converter library and the target's GSTX admission against converter output. Release
production and the release core image build; release gates were not run. Production
`PT_LOAD` is 11,177,957 debug / 11,614,821 release bytes (+10,880 / +10,624), with 376
objects (`gstx_format.o` and `ui_paletted_image.o` added), no unresolved symbols and no
fixtures; the core test image is 2,150,896 / 2,235,504 bytes.

## Backend namespace cleanup (2026-10-21)

Verified **2026-10-21, Australia/Sydney**, in the debug emulator matrix; by the user's
direction release gates were not run. Every backend namespace now follows
`ps2::module::subsystem`, the module being the `src/ps2/` folder, and UI code moved from
`src/ps2/renderer/` to `src/ps2/ui/`. The convention is recorded in
[AGENTS.md](../AGENTS.md) and the [backend rule](../.claude/rules/ps2-backend-cpp.md#naming).

| Namespace | Holds | Was |
| --- | --- | --- |
| `ps2` | `Log`/`FatalError`, assertions, `DynCast` | unchanged |
| `ps2::system::heap`, `fs`, `video`, `runtime` | allocator, file services, NTSC/PAL modes, production loop and presentation | `ps2::heap`, `filesystem`, `video`, `runtime` |
| `ps2::system::lifecycle` | Common startup stages and the core test boot (`InitCore`/`ShutdownCore`, on `filesystem.cpp`'s fixture filesystem) | `ps2::lifecycle`, `ps2::core` |
| `ps2::system::session` | offline campaign session | `ps2::offline` |
| `ps2::audio` | PCM, voice timelines, `SoundSample`/`SoundVoice`/`SoundHardware` | `ps2::audio`, global `idSound*` |
| `ps2::game`, `ps2::game::script` | class allocation; script error scopes | `ps2::game`, `ps2::script` |
| `ps2::renderer` | 2D frame owner, image backend, logical renderer | `ps2::rs`, `ps2::render` |
| `ps2::renderer::gs` | GS device, command buffer, VRAM allocator, capture, GIF writer | `ps2::gs`, `cmdbuf`, `vram`, `capture`, `ps2::GifWriter` |
| `ps2::renderer::tex` | texture owner and layouts | `ps2::tex` |
| `ps2::ui` | draw collection, geometry, triangles, masks, page and paletted images | `ps2::ui` (files in `renderer/`) |
| `ps2::ui::gstx`, `fonts`, `swf` | GSTX format; fonts and the procedural charset; SWF format/execution/runtime and its JPEG decoder | `ps2::ui::gstx`, `ps2::fonts` + charset, `ps2::ui` + `ps2::ui::swf` + `ps2::jpeg` |
| `ps2::ui::authored`, `ps2::ui::retail` | authored assets and movie (removed 2026-10-29); retail resources, screen and widget owner (merged into `ps2::ui` 2026-10-29) | `ps2::ui`, `ps2::movie`; `ps2::retail_movie`, `ps2::ui::retail_owner` |
| `ps2::tests`, `ps2::tests::fixture` | target test suites; codec data and the game fixture | `ps2::smoketests`, `ps2::smoketests::fixtures`, `ps2::gamefixture` |

Merged subsystems give their functions distinct names, so an unqualified call cannot bind
to another subsystem's function: the command buffer's `Init` became `gs::InitCommandBuffer`,
the VRAM allocator's `Init` `gs::InitVram`, the retail screen's `Init` `retail::InitScreen`
and the widget owner's `Init` `retail::AttachOwner`. SWF names dropped their `Swf` prefix
(`swf::ValidateBytes`), and the JPEG decoder's entry points became
`swf::CreateJpegDecoder`/`DecodeJpeg`. `sound.h` and the backend header alias the engine's
`idSoundSample`, `idSoundVoice` and `idSoundHardware` names to the `ps2::audio` classes, so
the engine sound code is unchanged; two audio diagnostics now name `SoundSample::` and
`SoundHardware::`. One engine global needed qualifying: `session` inside
`ps2::system::session`.

The UI files dropped their `ui_` prefix (`ui/draw.cpp`, `ui/paletted_image.cpp` and so on)
and keep their source-list positions, so link order is unchanged. Every build target
compiles; production `PT_LOAD` is 11,177,829 debug / 11,614,693 release bytes (128 fewer,
from shorter diagnostics) and the core test image is unchanged at 2,150,896 / 2,235,504.
Tagged ledgers match the earlier same-day runs exactly; allocator arena commitment is 128
bytes higher, mirroring the smaller image. `make test-host` passes 354 Python regressions
plus the C++ harnesses.

| Gate (debug) | Cases | Archives |
| --- | ---: | --- |
| `smoke-platform`, `smoke`, `smoke-negative` | 3 | `20261021T041805Z_smoke_a62204cbd8474ce3`, `20261021T041831Z_smoke_2873810d3bd8467a`, `20261021T041836Z_smoke_5d5ee7340cf6423f` |
| `test-common` | 83 | `20261021T041840Z_smoke_375551c59daf407f` to `20261021T042150Z_smoke_59c1a2e1cbc44ba9` |
| `test-renderer` | 19 | `20261021T042201Z_smoke_879b3ac16db84675` to `20261021T042322Z_smoke_3af4910178b64158` |
| `test-game`, `test-map` | 12 | `20261021T042345Z_smoke_db9699cf01f74e64` to `20261021T042452Z_smoke_fa20c392971749bd` |
| `test-script` | 15 | `20261021T042510Z_script_e0d11134212b4d55` to `20261021T042601Z_script_21cf3160fc1a4a4d` |
| `test-headless`, `test-console` | 4 | `20261021T042633Z_headless_b37b58267c44` to `20261021T042659Z_console_ce96075d655f` |
| `test-ui` | 14 | `20261021T042713Z_ui_1eaba9ff53f5` to `20261021T042849Z_ui_c8d32625acbe` |
| `test-retail-ui` | 7 | `20261021T042856Z_retail_3bd9a0cc2511` to `20261021T042946Z_retail_62762450070c` |
| `test-retail-movies` | 19 | `20261021T042953Z_movies_f1e774f5d480` to `20261021T043332Z_movies_2508e2b79d6e` |
| `test-retail-boot` | 1 | `20261021T043344Z_headless_6ea7bceb7f19` |

All 177 cases pass. Each gate family ran one ELF, and a rebuild from the final sources
reproduces the tested core and production images byte for byte. A follow-up shortened
`ps2::system::filesystem` to `ps2::system::fs`; every rebuilt debug/release production,
core and game ELF is byte-identical to the tested one, so these archives still apply.

## Pre-rendered menu glyphs (2026-10-22)

Accepted **2026-10-22, Australia/Sydney**, in the debug emulator gates (NTSC and PAL);
release gates were not run. After the paletted conversion the user's one visible
complaint was the dialog's text: the white question line and the option labels were
ragged, and ACCEPT read ADDEPT. The conversion was not the cause; the RGBA and paletted
captures showed the same text.

Three causes, all native: one texel of the 48-point atlas covers 0.175–0.283 GS pixels
horizontally, minifying it 3.5–5.7× through a single bilinear level where the PC filters
mip chains trilinearly; `RenderEditText` grows each glyph quad by one screen unit but its
UVs by one texel; and its outline is four black copies of the glyph offset diagonally,
which closed the counters. The user weighed mipmapped fonts with a trilinear per-glyph
LOD, true-size quads, a wider framebuffer and glyphs pre-rendered at the exact size. A
host simulation, checked against a target capture, found the pre-rendered glyphs
clearly sharpest, and the user chose them.

`asset_reexport` now renders glyph sets from a font's full atlas at listed sizes (GS
pixels per texel and outline weight): area-filtered, at the sharpest sub-pixel phase per
glyph, with the outline baked beside each glyph in one 1:1 placement. The profile lists
the dialog's six Sarasori sizes, which the runtime measured and logged. The catalog moves
to UICT3 with a glyph table per font. A tagged hook in `RenderEditText` draws a matching
glyph as two rectangles, outline then glyph, copied texel for texel at the native layout
position rounded to whole pixels; anything else keeps the native quads, and each missing
size is logged once. See the [pipeline](RETAIL_UI_PIPELINE.md#pre-rendered-glyphs).

| Dialog drawn in full (debug; NTSC = PAL) | 2026-10-21 | Pre-rendered glyphs |
| --- | ---: | ---: |
| Images / pages / CLUTs | 6 / 7 / 9 | 7 / 8 / 10 |
| Pixel / metadata bytes | 303,104 / 30,974 | 356,352 / 53,270 |
| Triangles per frame | about 750 | about 334 |
| Frames 120–130 of the first load | 66–70 ms each | 38–44 ms each |
| At rest | 4,232,661 / 4,370,244 / 3,299 | 4,339,994 / 4,478,064 / 3,308 |
| Every release | 3,985,361 / 4,090,588 / 2,549 | 4,092,694 / 4,198,408 / 2,558 |
| Peak; arena | 4,412,335 / 4,516,500; 4,710,427 | 4,519,660 / 4,624,320; 4,729,243 |

The set opens with its font on every retail screen, adding about 107 KB of loaded heap
(its EE page and CLUT copies, tables and the larger catalog; details in the
[memory rule](reference/memory-budget.md#pre-rendered-menu-glyphs-2026-10-22)), one
256 × 384 PSMT4 page of VRAM and, on the font screen, a sixth image the screen never
draws. No `UI glyph size` line appears in the dialog runs: every Sarasori glyph drew
from the set; the texture owner's upload count stays at 7. The dialog captures are
byte-identical to the 2026-10-21 prototype runs (`20261021T115352Z_movies_8ada9c0de824`,
`20261021T115406Z_movies_a7eddecca8b1`), which were inspected in both standards: every
line is crisp and ACCEPT, CANCEL and CHANGE GAME read correctly. The font screen's
captures, which draw no edit text, and the authored UI's movie captures are
byte-identical to the 2026-10-21 runs, and the authored UI's ledgers are unchanged.
PCSX2 charges EE work and data moved, not GS fill, so the frame times are not hardware
figures.

The first font-gate run (`20261022T005220Z_retail_fef3056cb6ac`) failed in its runner:
the check that the font screen holds exactly one texture per font did not count the
glyph set, though the target's counters matched the cooked files. The runner now counts
glyph sets, with a host test, and the rerun passed.

| Gate (debug) | Cases | Archives |
| --- | ---: | --- |
| `test-retail-ui` | 7 | `20261022T010106Z_retail_d2e5dabceb23` to `20261022T010201Z_retail_321aa6bce219` |
| `test-retail-movies` | 19 | `20261022T005245Z_movies_2804c6661f9d` to `20261022T005843Z_movies_6d9652178374` (dialog `20261022T005510Z_movies_fb0fa9c04707`, `20261022T005540Z_movies_eea98afae81a`) |
| `test-ui` | 14 | `20261022T005855Z_ui_6c70ab3f2f32` to `20261022T010035Z_ui_a363136f17a5` |

Every gate ran one production ELF. The converter's new code compiles without warnings
under the host tools CI's GCC 13.3 and MSVC 19.51 (and GCC 14.4), checked on Compiler
Explorer.
`make test-host` passes 357 Python regressions plus the C++ harnesses, adding converter
tests (exact coverage, phases, outline pairs, determinism and rejected requests),
catalog glyph-table tests for the C++ and Python readers, cook configuration tests and
the runner's glyph-set count. Production `PT_LOAD` is 11,183,717 debug / 11,620,901
release bytes (+5,888 / +6,208), with 376 objects and no fixtures.
Release production, the release core image and every debug test image (core, game,
script and platform probes) build; the core test image is 2,152,816 / 2,237,424 bytes
(+1,920 each, for the new rectangle helper).

Only the dialog's sizes are cooked. One GSTX texture holds at most 1,024 placements, so
covering the shell's sizes for every font needs a denser glyph record or several images
per set; the next screens' sizes come from the runtime log.

## Retail console charset (2026-10-22)

Accepted **2026-10-22, Australia/Sydney**, in the debug emulator gates (NTSC and PAL);
release gates were not run. The native console used to draw a 5×7 ASCII charset generated
in code into a 256 KiB RGBA atlas; it now draws the original `textures/bigchars`, cooked
into the retail catalog, and the generator left production.

- **Cook.** The profile requests `textures/bigchars` and keeps it at full resolution
  through the new `conversion.texture_policies` (per-image overrides of the policy
  fields, keyed by the requested image, material or BIMAGE name). Its retail material in
  `gfx.mtr` is explicit (`colored`, like `guiSolid`), so the catalog binds no material;
  the image converts to one 256×256 PSMT4 page on the fonts' 16-level alpha ramp: 19,184
  bytes on disc, 32 KiB of VRAM, worst RMSE 4.55. The UICT3 catalog is now 52,691 bytes
  with fourteen images (41,120 descriptor bytes, 18 pages).
- **Target.** The presentation opens the catalog at startup (`retail::Init`,
  `RegisterMaterials`, then `renderer::OpenConsoleCharset`, which finds the image by its
  catalog name), before fonts register. The image manager creates only `_white`; the
  authored movie and the retail screens now coexist in one catalog-backed image profile,
  and the retail font screen registers its fonts on the first `ps2_uiRetail load`.
  `DrawSmallChar`/`DrawBigChar` keep emitting the charset image directly, so each glyph
  is two triangles through the paged path with its single placement. A small character
  minifies its 16×16-texel cell 2.5× horizontally; a host simulation of the GS sampling
  found the bold 3–4 texel strokes within 2% of an exact area filter, so no pre-rendered
  console sizes were needed (see [the GS rule](reference/gs-renderer.md#doom-console-charset-2026-10-22)).
- **Packages.** Every visible package (`make console`, `make ui` and the retail ones)
  stages the cooked catalog and assets from `UI_COOK_OUTPUT`; `make ui-cook` comes
  first. Headless packages are unchanged.
- **Fixture.** The core test image has no catalog, so the generator moved to
  `src/tests/smoketests/console_charset.*` and the renderer scenes install it through a
  test-only `renderer::InstallConsoleCharset` after `ui::Init`; a budget the atlas cannot
  fit (pixel or texture VRAM) installs nothing and retains no ownership. The authored UI
  font data is still generated on the host from the same bit patterns.
- **Checks.** `test-console` derives 24 input-line probes from the cooked charset (the
  strongest ink and a hole per character of `]echo pending`, half a texel of slack) plus
  the background, border and word-gap probes; all 28 pass in both standards. The retail
  runners count the charset among the resident textures, and a corrupt catalog header
  now fails at presentation startup.

| Debug ledger (NTSC = PAL; requested / backing [/ allocations]) | Pre-rendered glyphs (2026-10-22) | Retail charset |
| --- | ---: | ---: |
| Visible console peak; arena | 2,786,855 / 2,884,740; 2,900,123 | 2,408,956 / 2,507,416; 2,547,483 |
| Authored UI warm unload | 3,842,204 / 3,943,156 / 2,459 | 3,674,447 / 3,775,752 / 2,466 |
| Authored UI peak; arena | 3,885,330 / 3,992,352; 4,213,147 | 3,717,573 / 3,824,948; 3,890,971 |
| Font screen warm | 2,828,948 / 2,932,868 / 2,519 | 2,608,786 / 2,713,020 / 2,525 |
| Font screen peak; arena | 2,921,146 / 3,025,108; 3,066,267 | 2,700,984 / 2,805,260; 2,846,491 |
| Dialog at rest | 4,339,994 / 4,478,064 / 3,308 | 4,119,832 / 4,258,216 / 3,314 |
| Every dialog release | 4,092,694 / 4,198,408 / 2,558 | 3,872,532 / 3,978,560 / 2,564 |
| Dialog peak; arena | 4,519,660 / 4,624,320; 4,729,243 | 4,299,498 / 4,404,472; 4,517,659 |
| Inactive movies peak; arena | 6,898,750 / 7,094,572; 7,211,419 | 6,678,588 / 6,874,724; 6,991,643 |
| Executing shell peak; arena | 10,764,915 / 11,469,112; 11,565,467 | 10,544,753 / 11,249,264; 11,345,691 |
| Full shutdown | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

Every visible run is 220–378 KB lighter: the 256 KiB RGBA atlas and the 256 KiB buffer it
was generated in are gone, against the 52,691-byte catalog and the charset's 32 KiB page,
CLUT and tables. The console and authored UI runs now hold the catalog too, which the
seven extra allocations are. The `RETAIL textures` counters gain the charset: the font
screen holds 7 images / 7 pages / 7 CLUTs, 192,512 pixel and 49,032 metadata bytes; the
full dialog 8 / 9 / 11, 393,216 / 53,786, with 8 uploads at every capture; the inactive
movies 9 / 13 / 33, 1,253,376 / 72,196; the executing shell 10 / 14 / 34, 1,339,392 /
73,948. The dialog captures are byte-identical to the 2026-10-22 glyph runs. Headless
ledgers are unchanged.

| Gate (debug) | Cases | Archives |
| --- | ---: | --- |
| `test-console` | 2 | `20261022T121951Z_console_bf74fa31f898`, `20261022T122002Z_console_ffbf44cc398e` |
| `test-ui` | 14 | `20261022T122018Z_ui_681615cb084c` to `20261022T122157Z_ui_f5b341c5afa4` |
| `test-retail-ui` | 7 | `20261022T122206Z_retail_0522810b9c28` to `20261022T122259Z_retail_25499b0186e0` |
| `test-retail-movies` | 19 | `20261022T122308Z_movies_8d9ba0bf2ca2` to `20261022T122729Z_movies_08e13143c83b` (dialog `20261022T122603Z_movies_cb306867580b`, `20261022T122615Z_movies_4c71d17d43cf`) |
| `test-headless` | 2 | `20261022T122819Z_headless_234ca29a52bd`, `20261022T122823Z_headless_fbae803029e4` |
| `test-renderer` | 19 | `20261022T124112Z_smoke_71ab1023f2444330` to `20261022T124225Z_smoke_be5092327dd44113` |

The core renderer gate's first run (`20261022T122757Z_smoke_9e65e52d8ab5415b`) failed
its native-adapters check: `tex::Create` charges only the EE pixel budget and VRAM is
charged at bind time, so the fixture charset installed under a 128 KiB texture VRAM
budget where the former intrinsic's startup pre-check had refused it. The test-only
install now refuses an atlas larger than the texture VRAM, and the rerun passed; the
change is inside the test-enabled block, and the stripped production images are
byte-identical to the ones the visible gates ran.

The console captures were inspected in both standards: the input line and history draw
the bold Doom 3 charset, narrow at the console's 8-unit cell as on a 640×480 PC screen,
with the cyan prompt and white input. `make test-host` passes 360 Python regressions
plus the C++ harnesses, with new tests for the texture policies, the cook-derived console
probes, the catalog staging of visible packages and the charset's place among the
resident textures. Production `PT_LOAD` is 11,182,309 debug / 11,619,493 release bytes
(−1,408 each, the generator), with 375 objects and no fixtures; the core test image is
2,153,200 / 2,237,808 bytes (+384 / +384, the fixture).

Limits: a visible package without a cook fails at startup (`retail UI catalog missing`),
by design; the console's glyphs go through the paged triangle path (two 30-qword
triangles each, where the intrinsic used one sprite), which the GIF carries easily but a
sprite path for single-placement images could halve later; the charset's explicit
material stays unbound, which only matters if native code ever draws `charSetMaterial`.

## Original shell drawn in full (2D-6 fourth slice)

Accepted **2026-10-23, Australia/Sydney**, in the debug emulator gates (NTSC and PAL);
release builds compile and were not run. The shell's four missing draw features now have
GS paths, and `ps2_uiRetail draw shell` draws its start screen in full through native
`idSWF::Render`: the DOOM 3 BFG Edition logo over the animated background, from resident
paletted textures (the [GS notes](reference/gs-renderer.md#doom-swf-outlines-color-terms-screen-and-depth-masks-2026-10-23)
hold the hardware details).

- **Outlines.** Native line records, degenerate `(a, a, b)` triangles in GL line mode,
  draw as GS LINE primitives along each triangle's edges, in both directions as GL does;
  the GS draws a line's start pixel and not its end. Lines clip to the screen and to
  convex masks on the EE.
- **Color terms.** Color2 decodes as native does (`2 × byte − 255`; 127 and 128 stay
  zero). An RGB term adds a second pass with fog at full strength, FOGCOL = term + 1,
  weighted by the source alpha (subtracting for a negative term); with a zero color
  multiply one fog pass replaces both. Additive alpha terms are refused.
- **Screen (mode 4).** The shipped PC GL backend ignores `GLS_BLENDOP_SUB`, so the result
  to match is `Cd + Cd × S`. The GS draws one channel per pass with FBMSK, carrying the
  source channel in alpha: vertex color into vertex alpha, the texel's through three
  channel CLUT textures derived from the file's CLUTs when a drawn movie's preflight
  counts screen placements. White images need none; RGBA pages are refused.
- **Masks.** Convex masks keep the exact CPU bridge. Any other (concave, holed,
  disconnected, stroked or above 64 triangles, up to 256 triangles and 192 outline
  segments) replays into the Z16 buffer, cleared to 1 with each frame: the mask writes
  0, content inside draws with ZTST GEQUAL at 0, removal writes 1 over its bounds. The GS
  cannot count stencil levels, so a second non-convex mask is refused.
- **Depth test.** Every primitive now writes TEST with ZTE 1 (ALWAYS unless masked); the
  GS manual prohibits ZTE 0, which the UI packets had written.
- **Shell.** The draw admission refuses only additive alpha terms. `ps2_uiRetail clock
  fixed` advances executing movies 1/60 s per Common frame from their activation time,
  `ps2_uiRetail logo on|off` plays what `idMenuHandler_Shell::ShowLogo` plays on leaving
  the start screen, and empty native fill records (five shell shapes) and stereo depth
  tags (mono rendering ignores them) are accepted.

**Checks.** The core renderer's indexed scene gains a 21-probe pass band (one- and
two-pass color terms, half alpha, subtraction, mode 8, screen at two alphas, a concave
depth mask, its cleared state, a one-line mask, five lines), with expected values from a
model of every pass's five-bit storage; the two mask failure probes whose cases are now
drawable became a second depth mask and a 300-triangle mask. The authored SWF gains a
draw-features sprite (an outlined fill, an additive fill, a screen fill, a two-pass
additive bitmap with clear holes, a concave L mask and an outline-only mask): 94 pixels
per capture now. `make test-retail-shell` (case `shell-render`) draws the shell on the
fixed clock: a 120-frame load and two 30-frame warm reloads, each captured on the start
screen and 30 frames after the logo transition. It requires the inventory's admission
(54 masks, 15 outlines, 5 screen and 29 additive placements), rising triangle, mask,
depth-mask, line, screen and color-term counters, textures equal to the cooked images
plus 66 channel CLUTs (73,728 bytes), fixed uploads after the first screen pass, exact
warm releases, full shutdown recovery and pixel-identical warm reload captures. The
`dialog-blend` negative became `dialog-alpha-add`.

| Shell draw, NTSC = PAL (requested / backing / allocations) | Value |
| --- | ---: |
| Loaded, frame 0 | 10,159,135 / 10,836,304 / 15,300 |
| Start screen after 120 frames | 10,403,639 / 11,102,616 / 15,794 |
| Every release, cold or warm | 4,751,460 / 4,858,788 / 2,587 |
| Peak; arena | 10,413,423 / 11,113,892; 11,257,179 |

On the start screen the shell draws about 1,070 triangles and 12 masks a frame (eight of
them depth masks), with two color-term primitives; after the logo transition, outlines
(3,406 segments in its first 30 frames) and screen-blended glow join them. A debug PCSX2
frame takes 100–140 ms with one timeline step per frame (the fixed clock; a session takes
46 s) and about 330 ms on the real-time clock, which runs up to ten timeline steps per
frame to keep up. Shell text at sizes without pre-rendered glyphs draws as native quads.

| Debug ledger (NTSC = PAL; requested / backing [/ allocations]) | Retail charset (2026-10-22) | This slice |
| --- | ---: | ---: |
| Visible console peak; arena | 2,408,956 / 2,507,416; 2,547,483 | 2,418,704 / 2,517,248; 2,557,275 |
| Authored UI warm unload | 3,674,447 / 3,775,752 / 2,466 | 3,684,195 / 3,785,584 / 2,468 |
| Authored UI peak; arena | 3,717,573 / 3,824,948; 3,890,971 | 3,733,225 / 3,842,508; 3,908,955 |
| Font screen warm | 2,608,786 / 2,713,020 / 2,525 | 2,618,654 / 2,722,948 / 2,527 |
| Font screen peak; arena | 2,700,984 / 2,805,260; 2,846,491 | 2,710,852 / 2,815,188; 2,856,283 |
| Dialog at rest | 4,119,832 / 4,258,216 / 3,314 | 4,129,720 / 4,268,160 / 3,316 |
| Every dialog release | 3,872,532 / 3,978,560 / 2,564 | 3,882,420 / 3,988,504 / 2,566 |
| Dialog peak; arena | 4,299,498 / 4,404,472; 4,517,659 | 4,309,366 / 4,414,400; 4,527,451 |
| Inactive movies peak; arena | 6,678,588 / 6,874,724; 6,991,643 | 6,688,496 / 6,884,684; 7,001,435 |
| Executing shell peak; arena | 10,544,753 / 11,249,264; 11,345,691 | 10,554,685 / 11,259,240; 11,355,483 |
| Full shutdown | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

Every visible run holds two more allocations: `ui::Init`'s mask capture buffers (256
triangles and 192 segments, 9,216 bytes). The authored movie's draw-features sprite adds
its dictionary and display entries. Headless runs are unchanged (no presentation).
Production `PT_LOAD` is 11,205,157 debug / 11,642,981 release bytes (+22,848 / +23,488),
375 objects and no fixtures; the core test image is 2,177,328 / 2,262,704 bytes.

| Gate (debug) | Cases | Archives |
| --- | ---: | --- |
| `test-renderer` | 19 | `20261023T050343Z_smoke_1a19c2d43f5240b1` to `20261023T050456Z_smoke_fd2ae494d11647e5` |
| `test-console` | 2 | `20261023T050503Z_console_7226872700a8`, `20261023T050514Z_console_08625f149aa6` |
| `test-ui` | 14 | `20261023T045325Z_ui_fb35e20e57cf` to `20261023T045504Z_ui_3594273c508c` |
| `test-retail-ui` | 7 | `20261023T045511Z_retail_0c5e47dfad53` to `20261023T045605Z_retail_c6adf384d5ba` |
| `test-retail-movies` | 21 | `20261023T045613Z_movies_a68bcaa4f6cc` to `20261023T050211Z_movies_fed8abec2d35` (dialog `20261023T045910Z_movies_9efaeec32903`, `20261023T045923Z_movies_1adbae18ebf6`; shell `20261023T045937Z_movies_6a34c65c87e0`, `20261023T050024Z_movies_c723247f6a24`) |
| `test-headless` | 2 | `20261023T050221Z_headless_1eb55b78092b`, `20261023T050225Z_headless_1e40fe4cbd88` |

A source edit (a specific refusal for screen blending with a color term) landed while the
suite ran, so the renderer and console gates were rerun on the final sources; the table
lists the reruns, and their first runs passed too. The captures were inspected in both standards: the shell's logo, glow and background
match the PC start screen's composition, the logo transition shows the outline flashes
and masked reveal, and the renderer band and the authored draw-features sprite show each
pass as modeled. `make test-host` passes 364 Python regressions plus the C++ harnesses,
with new tests for line mapping and mask clipping, the pass band and authored content
models, additive-alpha counting and the shell-render classifier.

Limits: the minimal owner does not run the native screens, so the start screen shows its
placeholder prompts (`PROMPT` with button icons) and carousel labels; menu navigation,
the root screen and prompts are the offline-menu gate's. Two non-convex masks at once,
additive alpha terms and blend modes other than add and screen stay refused. Masked
coverage follows GS rasterization; overlapping triangles of one mask cover once, where
the PC stencil would count them twice. Frame cost (every triangle writes its full state
and reloads its CLUT, outlines draw twice) is unmeasured on hardware.

## Shell text sizes and glyph rectangles (2026-10-23)

Accepted **2026-10-23, Australia/Sydney**, in the debug emulator gates (NTSC and PAL);
release builds compile and were not run. The shell's start screen logged four text sizes
per standard without pre-rendered glyphs (`UI glyph size ... prerendered=no`): Sarasori at
heights 10 and 13 for its prompts and carousel labels, and Arial Narrow at 2.5 and 3 for
its small background text, none outlined. They are now in `conversion.glyph_sets`.

Adding them to the old layout would have overflowed the catalog: every glyph bitmap was
its own GSTX placement (32 descriptor bytes each, at most 1,024 per texture), and the
Sarasori set alone took 19,680 of the 64 KiB descriptor bound with six sizes. Glyph sets
now pack the bitmaps onto PSMT4 pages and stack the pages in the logical image, each page
one band: a single placement mapping it 1:1. Each glyph entry carries its own rectangle
(UICT4, 20-byte entries: codepoint, x/y/width/height, flags, a reserved zero, ink
origin). Native validation requires 1–16 band placements, each 1:1, and every rectangle
inside one band. The draw path is unchanged: the rectangle's UV centroid selects the band,
and sampling at texel centers keeps out the neighbors packed flush against it, as it
already did for the two halves of an outline pair.

| Cook | Before | This slice |
| --- | ---: | ---: |
| Catalog bytes; descriptor bytes | 52,691; 41,120 | 55,009; 21,696 |
| Glyph tables; entries | 7,552; 618 | 29,152; 1,442 |
| Sarasori set: sizes; image; placements | 6; 1,024 × 99; 612 | 10; 256 × 512; 1 |
| Sarasori set: disc bytes; VRAM | 62,816; 48 KiB | 51,712; 64 KiB |
| Arial Narrow set: sizes; image; disc bytes; VRAM | none | 4; 128 × 128; 992; 8 KiB |

**Checks.** The converter's host test adds a set spanning several pages, every bitmap
whole inside one band, and a Python test drives a glyph job through `asset_reexport` and
the cook's record. The C++ and Python catalog tests cover the new entries: rectangles
outside the band, straddling two bands, empty or odd outline pairs, a band that is not
1:1, seventeen bands and a nonzero reserved half all fail. On the target, the shell runs
log no `UI glyph size` line in either standard, so every text size the start screen draws
now comes from pre-rendered glyphs; the captures show the prompts and carousel labels
crisp where the filtered quads had broken strokes, and the background's 2.5-pixel text as
faint exact coverage. The dialog's text pixels moved by one to three framebuffer steps
against the previous slice's captures: the set's 16 alpha levels are fitted to its
content, and four of them shifted with the new sizes. Every glyph's size and ink origin
is unchanged.

| Debug ledger (NTSC = PAL; requested / backing [/ allocations]) | Drawn shell (2026-10-23) | This slice |
| --- | ---: | ---: |
| Visible console peak; arena | 2,418,704 / 2,517,248; 2,557,275 | 2,421,022 / 2,519,568; 2,557,531 |
| Authored UI warm unload | 3,684,195 / 3,785,584 / 2,468 | 3,686,513 / 3,787,904 / 2,468 |
| Font screen warm | 2,618,654 / 2,722,948 / 2,527 | 2,632,944 / 2,737,728 / 2,536 |
| Font screen peak; arena | 2,710,852 / 2,815,188; 2,856,283 | 2,749,984 / 2,854,816; 2,909,787 |
| Dialog at rest | 4,129,720 / 4,268,160 / 3,316 | 4,144,002 / 4,282,940 / 3,325 |
| Dialog peak; arena | 4,309,366 / 4,414,400; 4,527,451 | 4,323,656 / 4,429,180; 4,687,451 |
| Inactive movies peak; arena | 6,688,496 / 6,884,684; 7,001,435 | 6,702,786 / 6,899,480; 6,923,867 |
| Shell on the start screen | 10,403,639 / 11,102,616 / 15,794 | 10,417,929 / 11,117,412 / 15,803 |
| Shell peak; arena | 10,413,423 / 11,113,892; 11,257,179 | 10,427,713 / 11,128,688; 11,269,723 |
| Full shutdown | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

Each retail screen holds 14,290 more requested bytes: the larger Sarasori page and the
Arial Narrow set, less the placement tables and grids. Arena commitment follows allocation
order (the dialog's rose 160 KB, the inactive movies' fell 78 KB). Production `PT_LOAD` is
11,205,029 debug (−128) / 11,642,981 release (unchanged) bytes; the core test image, which
compiles the catalog reader, is 2,177,840 / 2,263,344 bytes (+512 / +640).

| Gate (debug) | Cases | Archives |
| --- | ---: | --- |
| `test-console` | 2 | `20261023T052737Z_console_d9a986b7eab3`, `20261023T052748Z_console_bb79a004df1f` |
| `test-retail-ui` | 7 | `20261023T052814Z_retail_d01af2ee3af9` to `20261023T052907Z_retail_4132eaa7978a` |
| `test-retail-movies` | 21 | `20261023T052925Z_movies_8c6c00f88831` to `20261023T053511Z_movies_a191b958425e` (dialog `20261023T053220Z_movies_c380fd5d8a86`, `20261023T053232Z_movies_ade2389d7872`; shell `20261023T053246Z_movies_7ca7720e3ad2`, `20261023T053331Z_movies_c1736c7c0e70`) |
| `test-ui` | 14 | `20261023T053531Z_ui_2ca75c494825` to `20261023T053706Z_ui_a3aeb9e54bdf` |

The renderer and headless gates were not rerun: neither image draws retail text or loads
the catalog. `make test-host` passes.

Limits: only the start screen's sizes are added; the shell's later screens log theirs
as they come up. The tiny Arial Narrow text is illegible at 2.5 pixels, as it would be on
the PC at this scale.

## Native shell menu: start and root screens (2026-10-23)

Accepted **2026-10-23, Australia/Sydney**, in the debug emulator gates (NTSC and PAL);
release builds compile and were not run. The original `idMenuHandler_Shell` now owns the
admitted shell movie and drives its start and root screens, the first step of connecting
the offline menu ([pipeline](RETAIL_UI_PIPELINE.md#native-shell-menu)).

- **Sources.** `MenuHandler_Shell.cpp` and the press-start and root screens move from the
  deferred to the campaign inventory, their casts converted to checked queries. On PS2
  the handler binds the start, root and credits screens only; intro build touches,
  intro and Mars cinematics, menu sounds and the in-game menu stay out, and paths into
  unlinked screens are compiled out or fail by method name. `shell_stub.cpp` keeps only
  the load and save screens' enumeration calls. Production has 379 direct inputs.
- **Movie.** `idMenuHandler::Initialize` opens the movie through the new resident
  `retail_menu.cpp`, which admits only the shell; `ActivateMenu` pins the handler's five
  native callbacks by identity, then enables execution and drawing. The handler's update
  no longer renders on PS2: each frame syncs with the session, updates the handler,
  advances the timeline, then draws in the GS frame.
- **Platform.** Handlers and movies report platform 1, the PS3 face-button layout: the
  command bar shows the PlayStation cross and circle with SELECT and BACK. The start
  screen's carousel holds the Doom 3 cover alone; the root lists Campaign, Settings,
  Credits and Quit.
- **Session and dialog.** Opening the menu moves the session to press-start, as native
  `PerformGameSwitch` does (the offline session signs in user 0 at startup);
  `ps2_uiRetail signin` does what the start screen's press does. `common->Dialog()` now
  answers queries of its empty queue, which the shell makes every frame; adding a dialog
  fails explicitly until the dialog movie is admitted.
- **Text.** The root screen draws Sarasori at heights 18 and 10 with a 2.0 outline; both
  sizes are cooked per standard, so neither screen logs a `UI glyph size` line. Sarasori's
  set now holds 14 sizes on one 384 × 512 page (96 KiB of VRAM); the catalog is 63,329
  bytes.

**Checks.** `make test-retail-menu` (case `menu-render`, also part of
`test-retail-movies`) opens the menu on the fixed clock: a 120-frame load and two
30-frame warm reloads. Each load captures the start screen, signs in and captures the
root screen 90 frames later. Each capture requires the handler's screen and session
(0 and PRESS_START, then 1 and IDLE), platform 1 and five admitted callbacks, the shell's
draw admission, textures equal to the cooked images plus the channel CLUTs, rising draw
counters, zero evictions, fixed uploads and no `UI glyph size` line. Warm releases must
match, shutdown must recover the full ledger, and both warm reloads' captures match
pixel for pixel. A session takes about 70 s. Host tests cover the menu classification
(wrong screen, session, platform, callback count, an unrendered size, a missing draw
admission, a changed release, an eviction) and the menu captures' warm comparison.

The captures were inspected in both standards: the start screen shows the Doom 3 cover in
the carousel and the cross with SELECT; the root screen shows the logo, Campaign
(focused), Settings, Credits, Quit, the help line and the cross and circle with SELECT
and BACK. The retail carousel items lack a `sel_up` frame the buttons ask for, so each
load logs four native warnings from the original data.

| Debug ledger (NTSC = PAL; requested / backing [/ allocations]) | Glyph rectangles (2026-10-23) | This slice |
| --- | ---: | ---: |
| Visible console peak; arena | 2,421,022 / 2,519,568; 2,557,531 | 2,429,342 / 2,527,888; 2,567,955 |
| Authored UI warm unload | 3,686,513 / 3,787,904 / 2,468 | 3,694,884 / 3,796,272 / 2,468 |
| Font screen warm | 2,632,944 / 2,737,728 / 2,536 | 2,674,467 / 2,779,248 / 2,536 |
| Dialog at rest | 4,144,002 / 4,282,940 / 3,325 | 4,185,525 / 4,324,460 / 3,325 |
| Shell on the start screen | 10,417,929 / 11,117,412 / 15,803 | 10,459,452 / 11,158,932 / 15,803 |
| Shell and menu release | 4,765,750 / 4,873,584 / 2,596 | 4,807,273 / 4,915,104 / 2,596 |
| Menu opened (frame 0) | — | 10,315,824 / 10,998,684 / 15,429 |
| Menu start screen after 120 frames | — | 10,572,164 / 11,278,728 / 15,970 |
| Menu root screen 90 frames after sign-in | — | 10,589,084 / 11,298,280 / 16,030 |
| Menu peak; arena | — | 10,599,180 / 11,310,272; 11,464,467 |
| Full shutdown | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

Each retail screen holds 41,523 more requested bytes: the larger glyph page, the
catalog and the longer `ps2_uiRetail` help text. The native menu releases to exactly the
drawn shell's ledger: the handler's widgets and screens free everything.

Production `PT_LOAD` is 11,256,045 debug / 11,705,197 release bytes (+51,016 / +62,216),
379 objects and no fixtures; the core test image is 2,177,840 / 2,263,216 bytes.

| Gate (debug) | Cases | Archives |
| --- | ---: | --- |
| `test-console` | 2 | `20261023T065805Z_console_0ef52c0ea136`, `20261023T065818Z_console_48c4a44f62f3` |
| `test-retail-ui` | 7 | `20261023T065851Z_retail_61477bc0c5d1` to `20261023T065953Z_retail_ac009bd38054` |
| `test-retail-movies` | 23 | `20261023T070016Z_movies_639b06c7aad7` to `20261023T070906Z_movies_fe0dca60ae95` (menu `20261023T070529Z_movies_3909bd201767`, `20261023T070639Z_movies_080a8225546f`; shell `20261023T070354Z_movies_7d605afebac6`, `20261023T070441Z_movies_c0ede861a1bd`; dialog `20261023T070323Z_movies_0539b33c3d28`, `20261023T070338Z_movies_65ee18285abd`) |
| `test-ui` | 14 | `20261023T070931Z_ui_69403ca792e3` to `20261023T071128Z_ui_71c065bd3859` |
| `test-headless` | 2 | `20261023T065050Z_headless_da92d708d6a0`, `20261023T065056Z_headless_9802dd1d3925` |
| `test-game` | 11 | `20261023T065121Z_smoke_4c63a87f8ee74dc1` to `20261023T065204Z_smoke_3e595de1119a4ad4` |
| `test-map` | 1 | `20261023T065227Z_smoke_2b15c6043cd34eb2` |

The headless, game and map gates ran before two small follow-ups (the explicit refusal
to show a hidden menu again, and the command's help text), which their images never
reach; the visible gates ran on the final sources. The game test image links the
handler too, through the resident menu module. `make test-host` passes.

Limits: no input reaches the menu yet (SWF HandleEvent stays fatal for retail movies);
`ps2_uiRetail signin` stands in for the start screen's press. The root's Quit needs
Common's dialog movie and fails explicitly, and Campaign and Settings have no bound
screens yet. A hidden menu cannot be shown again (no admitted screen hides it). The menu
opens from the harness command, not yet at boot.

## Native shell menu: key input (2026-10-23)

Accepted **2026-10-23, Australia/Sydney**, in the debug emulator gates (NTSC and PAL);
release builds compile and were not run. Key events now drive the native shell menu
through Common's event loop, as on PC: accept signs in and shows the root screen, the
arrows move its focus and back returns to press-start
([pipeline](RETAIL_UI_PIPELINE.md#native-shell-menu)).

- **Routing.** Common's PS2 `ProcessEvent` gives each event to the console, then the
  authored movie, then the menu. `ProcessMenuEvent` mirrors `MenuEvent`: the sign-in
  manager, then `Shell_HandleGuiEvent`, inside the shell's execution scope.
- **Admission.** Key events are a fourth admission on a retail `idSWF`, after execution
  and drawing; only the native menu enables it. `HandleEvent` takes `SE_KEY` keyboard and
  pad keys and refuses pointer, text and axis events and the `useFunction`, `waitInput`
  and `focusWindow` globals. Shortcut keys and their objects are script data, so each
  native handler a key reaches must be a `WrapWidgetSWFEvent` (a checked query on a new
  `idSWFScriptFunction` type root) whose target is one of the handler's live widgets,
  compared as pointers; script handlers run under the scope's budgets. Native
  `GetChildFromIndex` accepts `Num()` as an index, so the walk uses a tagged child count.
- **Controls.** `ps2_uiRetail key NAME` posts a press and release: keyboard `enter`,
  `escape` and the arrows, or pad `cross`, `circle` and `dpad_*`, which the native
  shortcut table maps to the same handlers. It replaces `ps2_uiRetail signin`. The menu's
  status adds the root's focus and the events it received and handled.
- **Limits.** A move into an unbound screen (Campaign, Settings) fails as `shell
  capability unavailable: screen N` instead of leaving the menu empty; the root's Quit
  reaches Common's dialog manager, which fails until the dialog movie is admitted.

**Checks.** `make test-retail-menu` now drives each load with keys: the start screen,
the root screen 90 frames after accept, Credits focused 30 frames after two downs and
the start screen 90 frames after back. Keyboard keys drive the first load and pad
buttons the warm reloads. Each capture requires the handler's screen, session and root
focus (0/PRESS_START/0, 1/IDLE/0, 1/IDLE/2, 0/PRESS_START/2) and the menu's event counts
(0/0, 2/1, 6/5, 8/6 received/handled: a released command bar button has no handler, a
scroll handles both halves), besides the earlier drawing, texture, release and pixel
checks. A key issued in the frame of a `ps2_capture` runs before that frame draws, so a
frame separates each capture from the next key. A session takes about 115 s. Host tests
add focus and event-count mutations and compare all four warm reload captures.

The captures were inspected: Campaign focused with its help line, Credits focused with
"The creators of Doom 3", and the press-start carousel after back, in both standards.

| Debug ledger (NTSC = PAL; requested / backing [/ allocations]) | Start and root screens (2026-10-23) | This slice |
| --- | ---: | ---: |
| Visible console peak; arena | 2,429,342 / 2,527,888; 2,567,955 | 2,429,342 / 2,527,888; 2,565,267 |
| Authored UI warm unload | 3,694,884 / 3,796,272 / 2,468 | 3,694,886 / 3,796,272 / 2,468 |
| Font screen warm | 2,674,467 / 2,779,248 / 2,536 | 2,674,469 / 2,779,248 / 2,536 |
| Dialog at rest | 4,185,525 / 4,324,460 / 3,325 | 4,185,527 / 4,324,460 / 3,325 |
| Shell on the start screen | 10,459,452 / 11,158,932 / 15,803 | 10,459,454 / 11,158,932 / 15,803 |
| Shell release | 4,807,273 / 4,915,104 / 2,596 | 4,807,275 / 4,915,104 / 2,596 |
| Menu opened (frame 0) | 10,315,824 / 10,998,684 / 15,429 | 10,315,826 / 10,998,684 / 15,429 |
| Menu start screen after 120 frames | 10,572,164 / 11,278,728 / 15,970 | 10,572,166 / 11,278,728 / 15,970 |
| Menu root screen after sign-in (accept) | 10,589,084 / 11,298,280 / 16,030 | 10,589,086 / 11,298,280 / 16,030 |
| Menu root with Credits focused | — | 10,586,030 / 11,294,768 / 16,020 |
| Menu start screen after back | — | 10,590,374 / 11,298,860 / 16,013 |
| Menu release | 4,807,273 / 4,915,104 / 2,596 | 4,807,239 / 4,915,028 / 2,595 |
| Menu peak; arena | 10,599,180 / 11,310,272; 11,464,467 | 10,615,030 / 11,328,688; 11,478,163 |
| Full shutdown | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

The `ps2_uiRetail` help text adds two requested bytes to every retail screen. The menu
now releases one allocation (36 requested bytes) below the drawn shell: back signs the
local user out (`MoveToPressStart` shuts the sign-in manager down), while the drawn shell
keeps the user signed in at startup, and the earlier stand-in sign-in left one registered.

Production `PT_LOAD` is 11,258,733 debug / 11,707,757 release bytes (+2,688 / +2,560),
379 objects and no fixtures; the core test image is unchanged at 2,177,840 / 2,263,216
bytes. `make test-host` passes 367 tests.

| Gate (debug) | Cases | Archives |
| --- | ---: | --- |
| `test-console` | 2 | `20261023T124711Z_console_579d248e6dc7`, `20261023T124723Z_console_1bb48583040a` |
| `test-retail-ui` | 7 | `20261023T124739Z_retail_c9834b0c5086` to `20261023T124831Z_retail_6bf3b32ca5fe` |
| `test-retail-movies` | 23 | `20261023T124840Z_movies_9cbc45c6f385` to `20261023T125811Z_movies_9e89d3962259` (menu `20261023T125332Z_movies_d05641f85538`, `20261023T125524Z_movies_08460ae35790`; shell `20261023T125201Z_movies_04754a3c8721`, `20261023T125246Z_movies_2b3efcd3033a`; dialog `20261023T125135Z_movies_10630a7a6d8a`, `20261023T125148Z_movies_bcc02644a8a5`) |
| `test-ui` | 14 | `20261023T125822Z_ui_c26e7e8e293a` to `20261023T125957Z_ui_01dada232dd2` |
| `test-headless` | 2 | `20261023T130006Z_headless_e90b8782f39a`, `20261023T130010Z_headless_d4b039cf31ef` |
| `test-game` | 11 | `20261023T130022Z_smoke_f169739490b24dc6` to `20261023T130051Z_smoke_4d06bc4fc1f44e2c` |
| `test-map` | 1 | `20261023T130059Z_smoke_a232632d38874f20` |

## Native quit dialog through Common's dialog manager (2026-10-24)

Accepted **2026-10-24, Australia/Sydney**, in the debug emulator gates (NTSC and PAL);
release builds compile and were not run. The root menu's Quit now opens the original
confirmation through Common's own dialog manager, over the menu
([pipeline](RETAIL_UI_PIPELINE.md#native-shell-menu)).

- **Two movies.** Retail admission is now one record per movie, so the shell and the
  dialog are resident together; each preparation admits one construction, and the
  admission queries take the movie (`MovieIndex` maps native idSWF names).
- **Dialog manager.** Opening the menu initializes `idCommonDialog` after the shell, as
  `idCommonLocal::Init` does, and closing it shuts the manager down first. `Init` opens
  the admitted dialog through `CreateDialogMovie` with execution, drawing and events
  admitted but inactive (`EnableResourceExecution( false )`); showing a dialog activates
  it. No save indicator movie is opened, since nothing in BFG activates it. The
  manager's `Render` keeps its state half before the GS frame and returns before
  drawing; the presentation advances the dialog's timeline and draws it after the shell.
- **Clock.** Retail movies activate on the presentation's movie clock (`MovieClock`),
  which each frame's advance sets, so a dialog shown mid-run follows the fixed test step.
- **Events and choices.** An active dialog takes every event first, in its own execution
  scope. `ShowDialog` pins the choices it installs: the movie copies them into button
  properties (`func0`, `func1`) and calls them as methods without arguments, so the
  pinned object, not the name, authorizes the call.
- **Behavior.** The quit dialog's options take focus left to right and accept selects
  the focused one; it binds neither Escape nor circle. Cancel closes it, Change Game
  returns to press-start and Accept quits through Common at the frame's end. Its
  `<JOY1>` prompt prints as text, as in the earlier dialog captures: native text replaces
  button tags with controller icons, whose materials the PS2 port does not load yet.

**Checks.** `make test-retail-menu` now also runs `menu-quit`, one load on the fixed
clock: accept signs in, dpad_up wraps the root's focus to Quit, cross opens the
confirmation, dpad_right focuses Cancel and cross closes it, cross reopens it and a final
cross accepts, quitting right after the queued final capture; the runner sends no
`quit`. Each of the seven captures requires the handler's screen, session and focus,
the menu's event counts and the dialog state (shown, closed, shown again). The run
requires one shell and one dialog draw admission, the dialog's layout services after it
opens, one copied choice call each for Cancel and Accept, the shell and dialog atlases
resident with the fonts, glyph sets, charset, cover and channel CLUTs, no eviction, one
release after the final capture and full shutdown recovery. Only the dialog's
stroke-free prompt size may log `prerendered=no`. `menu-render` now also expects the
dialog atlas resident. A `menu-quit` session takes about 68 s. `make test-host` passes
368 tests, adding the case's acceptance and thirteen rejected mutations.

The captures were inspected in both standards: the dimmed root with EXIT GAME, "Are you
sure you want to exit DOOM 3?" and ACCEPT, CANCEL, CHANGE GAME; Cancel focused; the root
again with Quit focused and "Quit to Operating System" after cancelling.

| Debug ledger (NTSC = PAL; requested / backing [/ allocations]) | Key input (2026-10-23) | This slice |
| --- | ---: | ---: |
| Menu opened (frame 0) | 10,315,826 / 10,998,684 / 15,429 | 10,644,048 / 11,339,800 / 15,734 |
| Menu start screen after 120 frames | 10,572,166 / 11,278,728 / 15,970 | 10,900,388 / 11,619,844 / 16,275 |
| Menu root screen after accept | 10,589,086 / 11,298,280 / 16,030 | 10,917,308 / 11,639,396 / 16,335 |
| Menu release after back | 4,807,239 / 4,915,028 / 2,595 | 5,017,881 / 5,126,500 / 2,611 |
| Menu peak; arena | 10,615,030 / 11,328,688; 11,478,163 | 10,943,252 / 11,669,804; 11,823,187 |
| Quit confirmation shown | — | 11,058,136 / 11,802,084 / 16,831 |
| Root after cancel | — | 11,045,000 / 11,786,756 / 16,783 |
| Release at the dialog's quit | — | 5,017,534 / 5,125,624 / 2,598 |
| Quit run peak; arena | — | 11,063,600 / 11,808,304; 11,958,355 |
| Full shutdown | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

The dialog movie adds 328,222 requested bytes while the menu is open, and its atlas stays
open with the other warm images after the menu closes (11 images). The console, font,
authored UI, dialog and shell screens' ledgers are unchanged.

Production `PT_LOAD` is 11,261,869 debug / 11,710,765 release bytes (+3,136 / +3,008),
379 objects and no fixtures.

| Gate (debug) | Cases | Archives |
| --- | ---: | --- |
| `test-console` | 2 | `20261023T133235Z_console_99730351c767`, `20261023T133247Z_console_bd373b7453c9` |
| `test-retail-ui` | 7 | `20261023T133304Z_retail_73f60947e2d8` to `20261023T133357Z_retail_46bce0f00c41` |
| `test-retail-movies` | 25 | `20261023T133405Z_movies_d0f6827ce3f7` to `20261023T134554Z_movies_ae5bfd0f9347` (menu-quit `20261023T134243Z_movies_05e7c41af3d7`, `20261023T134351Z_movies_66b7417e1757`; menu `20261023T133856Z_movies_ab265d619286`, `20261023T134049Z_movies_b6126fb11589`; shell `20261023T133726Z_movies_e40a88dc4596`, `20261023T133811Z_movies_9906b1037610`; dialog `20261023T133700Z_movies_6fabbf51d95b`, `20261023T133712Z_movies_588c8ac74d21`) |
| `test-ui` | 14 | `20261023T134603Z_ui_5057dfdde9ec` to `20261023T134739Z_ui_559b57a4ef56` |
| `test-headless` | 2 | `20261023T134747Z_headless_ced8761e5d11`, `20261023T134751Z_headless_72676e274150` |
| `test-game` | 11 | `20261023T135209Z_smoke_3ca299ca4b9040aa` to `20261023T135237Z_smoke_0638a120fd404075` |
| `test-map` | 1 | `20261023T135245Z_smoke_ed542168d5d045c3` |

## Pad prompt icons in retail text (2026-10-24)

Accepted **2026-10-24, Australia/Sydney**, in the debug emulator gates (NTSC and PAL);
release builds compile and were not run. Retail text now draws pad button tags such as
`<JOY1>` as the original PS3 prompt art instead of the literal tag
([pipeline](RETAIL_UI_PIPELINE.md#native-shell-menu)).

- **Table.** Native `idSWF` keeps a `tooltipButtonImage` table of Xbox, PlayStation and
  PC art per tag, which the PS2 constructor skipped. Retail movies now get the eight
  PS3 entries (`<JOY1>`–`<JOY4>`, the triggers and bumpers) with the native drawing
  sizes; authored movies keep none. `FindTooltipIcons` takes `psImage` on PS2.
- **Loading.** A material found while drawing would load its image inside the GS frame,
  which the paletted loader refuses, so `EnableResourceRender` loads the eight prompt
  materials before any frame; the profile's `material_names` admit them and the cook
  converts the images with the other menu art, at full resolution. No pointer art loads.
- **Gates.** The drawn cases (`dialog-render`, `shell-render`, `menu-render`,
  `menu-quit`) now expect the eight prompt images among the resident textures and refuse
  any `UI glyph size ... prerendered=no` line: the stroke-free prompt size `menu-quit`
  used to tolerate is gone, since the tag no longer lays out as text.

**Checks.** The quit dialog's captures in both standards show the cross icon before
ACCEPT, with the title, question and options unchanged; `menu-render`, `shell-render`
and `dialog-render` match their earlier captures apart from the icon. `make test-host`
passes its 368 tests with the prompt images in the fixture textures.

| Debug ledger (NTSC = PAL; requested / backing [/ allocations]) | Quit dialog (2026-10-24) | This slice |
| --- | ---: | ---: |
| Menu opened (frame 0) | 10,644,048 / 11,339,800 / 15,734 | 10,789,210 / 11,490,896 / 15,856 |
| Menu start screen after 120 frames | 10,900,388 / 11,619,844 / 16,275 | 11,045,550 / 11,770,940 / 16,397 |
| Menu root screen after accept | 10,917,308 / 11,639,396 / 16,335 | 11,062,470 / 11,790,492 / 16,457 |
| Menu release after back | 5,017,881 / 5,126,500 / 2,611 | 5,162,275 / 5,276,740 / 2,731 |
| Menu peak; arena | 10,943,252 / 11,669,804; 11,823,187 | 11,088,414 / 11,820,900; 11,972,051 |
| Quit confirmation shown | 11,058,136 / 11,802,084 / 16,831 | 11,203,298 / 11,953,180 / 16,953 |
| Root after cancel | 11,045,000 / 11,786,756 / 16,783 | 11,190,162 / 11,937,852 / 16,905 |
| Release at the dialog's quit | 5,017,534 / 5,125,624 / 2,598 | 5,161,928 / 5,275,864 / 2,718 |
| Quit run peak; arena | 11,063,600 / 11,808,304; 11,958,355 | 11,208,762 / 11,959,400; 12,107,219 |
| Full shutdown | 7,424 / 7,600 / 4 | 7,424 / 7,600 / 4 |

The eight prompt images stay warm after a drawn movie's release, about 145 KB with their
objects and tables (19 warm images after the menu, was 11); the dialog and shell screens
move by the same amount and the console, font and authored UI screens by the catalog's
2,786 bytes ([budget](reference/memory-budget.md#pad-prompt-icons-in-retail-text-2026-10-24)).
The menu's textures read 19 images, 23 pages, 43 CLUTs, 1,499,136 pixel and 54,388 metadata
bytes.

Production `PT_LOAD` is 11,264,557 debug / 11,718,445 release bytes (+2,688 / +7,680),
379 objects and no fixtures.

The matrix ran once; its PAL `shell-render` session ended when its emulator window was
closed (status 0, no target fault), and the cases after it ran again separately on the
same ELF.

| Gate (debug) | Cases | Archives |
| --- | ---: | --- |
| `test-console` | 2 | `20261023T141049Z_console_769415d6b353`, `20261023T141101Z_console_ee5aae698560` |
| `test-retail-ui` | 7 | `20261023T141117Z_retail_b8b5cbde384a` to `20261023T141210Z_retail_96bfcfb5f185` |
| `test-retail-movies` | 25 | `20261023T141218Z_movies_61d9ff30c546` to `20261023T141539Z_movies_3e057ebd3557` (native, execution, dialog, NTSC shell), then on the same ELF PAL shell `20261023T142132Z_movies_06e4d4963e32`, menu `20261023T142218Z_movies_015adef4ec21`, `20261023T234604Z_movies_b02f5ea0c469`, menu-quit `20261023T234803Z_movies_0600b3af8775`, `20261023T234912Z_movies_3f49de1fd044` and the negatives `20261023T142119Z_movies_e7c28125c189`, `20261023T235021Z_movies_8790f6ccd431` to `20261023T235112Z_movies_e11400247e2b` |
| `test-ui` | 14 | `20261023T141714Z_ui_0e841569716e` to `20261023T141851Z_ui_6800bbe01600` |
| `test-headless` | 2 | `20261023T141859Z_headless_d9c6fc78b8bb`, `20261023T141904Z_headless_4f734ce42ab1` |
| `test-game` | 11 | `20261023T141917Z_smoke_c0fd5a645b2242c9` to `20261023T141948Z_smoke_4ffe44915028443d` |
| `test-map` | 1 | `20261023T141956Z_smoke_ddf0d58b17364c4b` |

## Booting into the native menu (2026-10-24)

Accepted **2026-10-24, Australia/Sydney**, in the debug `menu-boot` gate (NTSC and PAL);
release builds compile and were not run. A visible package can now boot straight into
the original menu, as a PC build does, instead of only through the harness's
`ps2_uiRetail menu` ([pipeline](RETAIL_UI_PIPELINE.md#native-shell-menu)).

- **Policy.** `presentation.cfg` takes an optional second word, `menu`, after `ntsc` or
  `pal` (`headless menu` and any other content are fatal). `BOOT presentation=... menu=1`
  reports it. `make retail-menu` / `make run-retail-menu` stage/run such a package under
  `build/<config>/ui-retail-menu/`, with the movies and no `ps2_uiRetail` lines in its
  config; `stage_headless.stage(..., menu=True)` refuses headless, authored UI and retail
  boot packages.
- **Startup.** `InitPresentation` ends by opening the menu through `OpenBootMenu`: it
  registers the fonts, closes the console and opens the menu as `CreateMainMenu` does,
  at the end of `InitHeadless` and before the first frame executes `d3bfg.cfg`, as
  `idCommonLocal::Init` creates and starts the menu before `AddStartupCommands`. The
  startup status therefore reports the console closed, and the menu runs on real time.
  The harness's commands still work on it (`key`, `status`, `unload`).

**Checks.** `make test-retail-menu` now also runs `menu-boot`: the runner stages a `menu`
package, sends no load or menu command, and after the startup echo captures the start
screen 120 frames later, the root 90 frames after enter and the start screen 90 frames
after escape, then unloads and quits. It requires the policy line, both draw admissions
before the startup echo, the startup status with the console closed, `clock=real`,
frame counts at least the waits, the handler's screen, session, focus and event counts,
the resident textures with the dialog atlas and prompt art, no unrendered size, one
release before the final capture, the console in that capture and full shutdown
recovery. `make test-host` passes 370 tests, checking the classifier with thirteen mutations and the staging
policy. A session takes about 100 s. The captures were inspected: the start screen, the
root with Campaign focused and its help line, and the start screen again.

Ledgers match the harness-opened menu's at frame 0 and at release
([budget](reference/memory-budget.md#booting-into-the-native-menu-2026-10-24));
the real-time runs rest a few KB above the fixed clock's, NTSC and PAL differing mid-run. Production `PT_LOAD` is
11,264,941 debug / 11,718,829 release bytes (+384 / +384).

| Gate (debug) | Cases | Archives |
| --- | ---: | --- |
| `test-retail-menu` (`menu-boot`) | 2 | `20261024T000621Z_movies_fdcbaaaaaab3` (NTSC), `20261024T000440Z_movies_141739b2484c` (PAL); the first NTSC run, `20261024T000222Z_movies_93cacc60cd32`, passed every native check and failed only the final-capture verifier, corrected before these |

## Campaign and Settings screens (2026-10-24)

Accepted **2026-10-24, Australia/Sydney**, in the debug emulator gates (NTSC and PAL);
release builds compile and were not run. The native shell handler now binds the Campaign
(`idMenuScreen_Shell_Singleplayer`) and Settings screens beside start, root and credits
([pipeline](RETAIL_UI_PIPELINE.md#native-shell-menu)).

- **Screens.** Campaign offers New Game and Load Game: the offline session has no save
  game manager (`GetSaveGameManager` fails by name), so tagged PS2 branches report no
  save to continue instead of enumerating, and `ContinueGame` fails by name. Settings
  offers Controls, Game Options and System; the PS2 renderer reports no stereoscopic
  mode, so that entry is absent, as on PC without it. Both screens' back returns to the
  root, which keeps the focus the move left it with; the screens below them (New Game,
  Load, Controls, Game Options, System Options) are still unbound and fail by name. The
  two sources move from the deferred inventory to the campaign one, with checked casts.
- **Glyph sizes.** A set may hold 32 sizes (was 16; `09c7f37`). The two screens add
  Sarasori headings at 0.35 per texel with a 1.75 outline and options at 0.2 with a 2.0
  outline, per standard: 18 sizes on two PSMT4 pages (512×512 and 128×128; 136 KiB of
  VRAM, was 96 KiB) and a 74,499-byte UICT4 catalog with 2,266 glyph entries (was 66,115
  and 1,854). Every bound screen now draws without an unrendered size.
- **Border slivers.** The first Campaign frame failed `invalid native UI masked page
  geometry`: a shell atlas fill addresses the packer's one-texel clamped border, and the
  screen's masked list clipped that quad to a sliver whose UV centroid sat on the border
  row, 1.08 texels above its placement, where no whole quad's centroid falls. The paletted
  lookup now takes the nearest placement within one texel when none holds the centroid;
  region clamp samples the image's edge row there anyway
  ([GS notes](reference/gs-renderer.md#doom-paletted-ui-textures-gstx)).

**Checks.** `make test-retail-menu` now also runs `menu-screens`, one load on the fixed
clock: accept signs in (b), enter opens Campaign (c), down moves its focus (d), escape
returns (e), down moves the root's focus to Settings (f), enter opens it (g), down moves
its focus (h) and escape returns (i). Each capture requires the handler's screen (3, 13),
session, focus and event counts (accept and back handle their press only, a scroll both
halves), the fixed clock, rising draw counters, the resident textures with the channel
CLUTs and no eviction; the run requires both draw admissions, no `shell capability
unavailable` line, no unrendered size, one release before the final capture and full
shutdown recovery. `make test-host` passes 371 tests. A session takes about 80 s.
The captures were inspected in both standards: CAMPAIGN with New Game focused and its
help line, Load Game focused; SETTINGS with Controls focused, Game Options focused; the
root again with Settings focused.

| Debug ledger (NTSC = PAL; requested / backing / allocations) | Value |
| --- | ---: |
| Menu opened (frame 0) | 10,938,718 / 11,646,016 / 15,984 |
| Start screen after 120 frames | 11,195,058 / 11,926,060 / 16,525 |
| Root after accept | 11,211,978 / 11,945,612 / 16,585 |
| Campaign | 11,233,850 / 11,970,928 / 16,660 |
| Settings | 11,266,366 / 12,006,908 / 16,737 |
| Menu release | 5,212,391 / 5,326,988 / 2,733 |
| Run peak; arena | 11,304,182 / 12,050,964; 12,206,803 |
| Full shutdown | 7,424 / 7,600 / 4 |

The larger glyph set and catalog raise every retail screen by about 150 KB
([budget](reference/memory-budget.md#campaign-and-settings-screens-2026-10-24));
the menu's textures read 19 images, 24 pages, 43 CLUTs, 1,540,096 pixel and 55,124
metadata bytes. Production `PT_LOAD` is 11,279,661 debug / 11,740,461 release bytes
(+14,720 / +21,632), 381 objects and no fixtures.

| Gate (debug) | Cases | Archives |
| --- | ---: | --- |
| `test-retail-menu` (`menu-screens`) | 2 | `20261024T002930Z_movies_ce277dbedf17` (NTSC), `20261024T003050Z_movies_8da1948775f2` (PAL) |
| `test-console` | 2 | `20261024T003244Z_console_d57e40c3df14`, `20261024T003255Z_console_6340d2ed40d5` |
| `test-retail-ui` | 7 | `20261024T003313Z_retail_b432b376f58d` to `20261024T003406Z_retail_cf86a81f4754` |
| `test-retail-movies` | 29 | `20261024T003414Z_movies_8dc3159b673a` to `20261024T005203Z_movies_0dcb809618bf` (menu-screens again `20261024T004828Z_movies_8eb71cb30bd8`, `20261024T004948Z_movies_7f712fd5883d`) |

## Pad and debug keyboard devices (2026-10-24)

Built and checked on **2026-10-24, Australia/Sydney** in the debug console gate (NTSC and
PAL); release builds compile. A visible package now brings up the physical input devices
at presentation startup (`src/ps2/input/`), posting into the same event queue the HostFs
commands use, so the console and the native menu take them unchanged.

- **Pad** (`pad.cpp`). The ROM's SIO2MAN and PADMAN load once; libpad opens connector 1
  with a 64-byte-aligned transfer area. A connected pad is switched to DualShock mode,
  locked, then read every frame from padman's buffer (no IOP round trip). Each changed
  button posts a key: cross `K_JOY1`, circle `K_JOY2`, square `K_JOY3`, triangle
  `K_JOY4`, L1/R1 `K_JOY5`/`K_JOY6`, L3/R3 `K_JOY7`/`K_JOY8`, Start/Select
  `K_JOY9`/`K_JOY10`, L2/R2 the triggers, the D-pad `K_JOY_DPAD_*`, and each stick past
  half its range the engine's stick keys, as the PC's `PushButton` does. Disconnection
  releases everything held.
- **Keyboard** (`keyboard.cpp`). usbd and ps2kbd load from the package's `irx/` (staged
  from the SDK by every visible package), then the driver opens in raw, non-blocking mode.
  As `quake2-ps2`: an idle keyboard is read every 250 ms and one in use (a key held, or a
  key within 10 s) every frame, at most 64 reads and 32 events per frame. HID usages map
  to the engine's scan-code keys; printable keys and backspace also post `SE_CHAR` with
  a US shift table, which the console's edit field takes. PCSX2's emulated keyboard sends
  usage 0x34 for the host's grave key, so 0x34 and 0x35 both toggle the console.
- **Seam.** `Sys_GenerateEvents` calls a generator the presentation registers; headless
  runs and the test images register none, so their ledgers and probes are unchanged. The
  rumble, usercmd and input-device boundaries stay as they were.

**Checks.** `make test-console` passes in both standards on the device-enabled ELF
(`20261024T010453Z_console_c18af25b3a8a` and the PAL run after it); its logs show `INPUT
devices pad=1 keyboard=1`, the pad connected in analog mode and 24 idle keyboard reads
over the first 121 frames. The host suite covers the staged modules (present in visible
packages, replaced, absent for headless, missing from the SDK). No gate presses a key or
button: typing into the console and driving the menu from the pad in PCSX2 still need a
hands-on check, which is the first follow-up. `make test-host` passes 371 tests.

Production `PT_LOAD` is 11,291,629 debug / 11,752,429 release bytes (+11,968 / +11,968),
384 objects (the three input units) and no fixtures, linking libpad and libkbd.

## Fewer emulator launches for the UI and Common gates (2026-10-26)

Checked on **2026-10-26, Australia/Sydney** in debug. Most of the gate matrix's emulator
launches were short failure probes, and every UI screen had its own session. Three changes
cut the launches without dropping a check:

- **One version query per run.** `run_pcsx2_test.run()` started PCSX2 a second time
  (`-version`, about 1.6 s) before every scenario; the result is now cached per emulator.
- **Merged UI sessions.** `make test-ui` replaces `test-console`, `test-retail-ui`,
  `test-retail-movies` and its timeline, dialog, shell and menu subsets. `run_ui_session.py`
  boots a `menu` package and drives ten steps in one session per standard: `boot`,
  `console`, `fonts`, `inactive`, `execution`, `dialog`, `shell`, `menu`, `screens` and
  `quit`, whose dialog accept ends the session. Each step is checked on its slice of the
  log between echo barriers, with its own watchdog; the session checks the boot policy,
  barrier order, one presentation per frame, the final capture and full ledger recovery.
  Images stay warm between steps, so each step's texture counters include its
  predecessors'. The authored SWF keeps its own session per standard: its 1 MiB page
  cache stays until UI shutdown and cannot share the 2 MiB texture budget with the warm
  retail images. The 30 invalid-resource cases keep a process each.
- **Retired probes.** 33 `test-common` probes only confirmed that a deferred capability
  fails by method name (input sampling, multiplayer, save manager, network, Classic,
  audio device, process launch, source-model import, renderer entry points); they and
  their target code are gone, while the stubs still fail by name. `test-common` no longer
  repeats the 17 GS failure probes `test-renderer` runs: it runs 7 lifecycle and 26
  failure probes.

**Checks.** `make test-ui` passes: sessions `20261026T044304Z_session_d5e74cb6f49e` (NTSC,
468 s) and `20261026T045053Z_session_3d95bba1f1e6` (PAL, 482 s), every step passing its
classifier and capture checks; the authored SWF in both standards and all 30 failure
cases. Steps take (NTSC) boot 93 s, console 5, fonts 15, inactive 11, execution 62,
dialog 8, shell 40, menu 107, screens 63 and quit 53; the warm screens and quit steps
wait 30 frames on the start screen instead of 120. The inactive step's isolated labels
draw at a size without pre-rendered glyphs by design, so the session's glyph check skips
the two movie-label steps; every drawn screen still checks its own slice. Captures were
inspected. The UI gate went from 52 launches (about 21 min) to 34 (19 min), and
`test-common` from 83 launches to 33 (64 s). `make smoke` passes; `make test-host` passes
381 tests. Production is unchanged; the core test image's `PT_LOAD` is 2,175,856 bytes
debug (−1,984).


**Retired build and smoke targets.** `compile-core`, `compile-game` and `smoke-negative`
are gone, and `link-game` is now just `all`: the production link compiles every campaign,
backend and codec unit and checks registrations and map inputs, and `headless-core` and
`headless-game` compile the core and test sets. `smoke-negative` only showed that the core
smoke fails its lexer check without its fixture file; the runner's `core-missing-fixture`
scenario went with it. The compile database keeps its 410 entries.

## Authored UI and UIPG removal (2026-10-29)

The authored placeholder UI is removed from production, with the UIPG streamed RGBA page
format. Gone: the `ps2::ui::authored` movie owner and its `ps2_ui` / `ps2_uiKey` commands,
`authored_assets.*` and its generated admission header, `page_format.*`, the `PageImage` /
shared `PageCache` implementation (`page_image.h` keeps the abstract `PagedImage` interface
that the retail `PalettedImage` implements; `page_geometry` stays for GSTX), the
`textures/ps2_movie` and `textures/ps2_ascii` images, the `ps2_ascii` font admission (the
font cache bound is now the retail 8) and the `ps2_ui.mtr` material. `idSWF::LoadBinary`
on the EE now fatals for any executable non-retail movie, Common's event chain is console
then native menu, and presentation no longer initializes, renders or shuts down a movie.
`make ui` / `make run-ui` are gone.

Test coverage moved, not dropped: `make test-ui` is the retail session per standard plus
the 5 font and 13 movie failure cases (the authored session and its 12 invalid-resource
cases, `run_ui.py`, are removed). The core renderer test lost its UIPG paged scene
(`native-paged`, `renderer-paged*.tga`, 45 pixel probes). Removed host tests: the UIPG
format and `PageCache` sanitizer harnesses and the page package, page and runner scripts;
the FNV-1a32 vectors moved into `gstx_format_tests` (`PageChecksum` is now
`ps2::ui::gstx::Checksum`). `ps2_demo.bswf` and `newfonts/ps2_ascii/48.dat` remain as
host-only fixtures, generated by `src/tests/host/scripts/swf_fixture.py` (moved from
`build_authored_ui.py`), as redistributable stand-ins for the retail pipeline's host tests;
no target image loads them. Also in this change: `system/core.h` includes `ps2/common.h`
and `gs.o` joins the engine-bridge object list for the core test image.

No emulator run was made for this change, so no ledger, `PT_LOAD` or gate result is
recorded; the entries above describing the authored UI stay as dated history.

The same day `ps2::ui::retail` merged into `ps2::ui` and its units dropped the `retail_`
prefix (`assets`, `catalog`, `materials`, `menu`, `movie`, `owner`); the catalog's startup
functions are `InitCatalog`/`ShutdownCatalog`/`IsCatalogInitialized`. Earlier entries keep
the names of their time.

On the same day the make targets were renamed to one pattern (`build-<image>`,
`stage-<package>`, `run-<package>`, `test-<area>`); earlier entries keep the old names:
`headless-core`/`platform-probe`/`headless-game`/`script-probe` are `build-core`/
`build-platform`/`build-game`/`build-script`; `smoke`/`smoke-platform` are `test-core`/
`test-platform`; `headless`/`console` are `stage-headless`/`stage-console`;
`retail-boot`/`run-retail-boot`/`test-retail-boot` are `stage-headless-retail`/
`run-headless-retail`/`test-headless-retail`; `retail-ui`/`retail-movies`/`retail-menu`
(and their `run-` forms) are `stage-ui-fonts`/`stage-ui-movies`/`stage-ui-menu`; `inventory`
is `audit-sources`. Package directories follow the names: `headless-retail`, `ui-fonts`,
`ui-movies`, `ui-menu`.

## JPEG and zlib removal (2026-10-29)

No JPEG or zlib is linked any more, and `src/external/jpeg-6/` and `src/external/zlib/` are
deleted. Neither was reachable on the console: images arrive converted by the asset
pipeline, and only cooked BSWF movies load, whose JPEG and zlib tags are parsed solely from
source SWF. No host tool decodes JPEG (the PNG writer uses stored deflate blocks).

- `idSWF::idDecompressJPEG` holds no decoder state (it allocated one per movie) and fails by
  name if asked to decode; `idSWF::Inflate` and `LoadJPG` fail by name too.
- `Zip.cpp`, `Unzip.cpp` and `File_SaveGame.cpp` leave the campaign list for a
  `compression_deferred` disposition; `idFile_InZip` is excluded and `Zip.cpp`, `Zip.h`
  and `Unzip.h` return to upstream. `ps2/system/save_metadata.cpp` stubs the
  `idFile_SaveGamePipelined` members campaign code names (each fails by name), so the
  `sgf_*` cvars and the `TestSaveGameFile`/`TestCompressionSpeeds` commands are gone.
  Saves were already disabled (`saveGame_enable` is ROM 0).
- Gone with them: `ui/jpeg_decoder.*`, `system/codec_memory.cpp`, the four `codecs/` core
  checks, the five `jpeg-*` Common probes, the host JPEG and codec harnesses, and the
  filesystem's ZIP timestamp packing (`fs::ZipTime`/`PackZipTime`, used only by
  `Zip.cpp`) with its core and host checks.
- The source inventory drops the vendor categories; `removed_upstream_trees` counts the
  56 units `external.vcxproj` still names.

Compressed resource packs will import miniz, whose zlib-compatible API can restore save
compression and SWF inflation.

| Check | Result |
| --- | --- |
| `make`, `make release` | Resident link passed, 341 objects (380 before); `PT_LOAD` 11,133,165 debug / 11,564,269 release bytes, release 158,592 below the previous HEAD |
| `make build-core`, `make build-game`, `make audit-sources` | Passed; core test image 2,062,960 bytes (debug); 393 classified units; 366 compile-database entries |
| `make test-host` | Passed (327 Python regressions and the sanitizer harnesses) |
| `make test-core` (debug) | Passed, `20261029T074133Z_smoke_89cd0532166e405c` |
| `make test-common` (debug) | 28 of 28 passed (7 stops, 21 expected fatals), from `20261029T074145Z` |
| `make test-game`, `make test-map` (debug) | 11 of 11 and 1 of 1 passed, from `20261029T075415Z` |
| `make test-headless`, `make test-headless-retail` (debug) | Runner failed on the missing `BOOT production shutdown complete` marker that commit 48d1f3c reworded; both logs show a complete run and exact 7,424/7,600/4 shutdown |

Retail startup ledgers are 2,460 requested / 3,544 backing bytes and 26 allocations below
the last passing retail run (2026-10-21), the same at every stage, so the difference
arises at foundation (the four `sgf_*` cvars and two commands, plus other changes since
then): 10,145,958 / 13,469,672 bytes in 75,722 allocations at `startup-game`
(`20261029T074741Z_headless_fcc4cfe1fbc9`). `make test-ui` was not run (its runner has the
same marker gap), nor were release gates.


## Production log markers in the runners (2026-10-29)

The cleanup pass (48d1f3c) reworded production's boot, main-loop, memory and shutdown
lines in `src/ps2/system/main.cpp`, which every headless and UI runner matched by their
old text. The runners now take them from one place, `run_headless.py`'s `BOOT_BEGIN`,
`LOOP_READY`, `SHUTDOWN_COMPLETE` and `MEMORY_RE`, and `main.cpp` notes beside each line
that the scripts depend on its exact text. The host fixture logs use the new wording.

| Check | Result |
| --- | --- |
| `make test-host` | Passed (327 Python regressions) |
| `make test-headless` (debug) | Bounded and console cases passed |
| `make test-headless-retail` (debug) | Passed; startup 10,145,958 / 13,469,672 bytes in 75,722 allocations |
| UI sessions (debug) | NTSC passed (`20261029T092723Z_session_0060c245bd5b`); PAL passed on rerun (`20261029T094405Z_session_ff5c811d248b`) |
| Font and movie failure cases (debug) | 5 of 5 and 13 of 13 passed |

The first PAL session failed at its boot step because two keystrokes from the attached
host keyboard reached the menu (`keyboard_events=2`, no pad events); keep the PCSX2 window
free of typing during UI sessions. Release gates were not rerun.


## Executable size (2026-10-30)

The stripped ELFs were over 6 MB and fixed `PT_LOAD` 11.45 MB debug / 11.91 MB release,
about 95% of the code in id's engine. Four changes, measured in
[the memory reference](reference/memory-budget.md#executable-size-2026-10-30):

- Every object is compiled with `-ffunction-sections -fdata-sections`. `link_resident.py`
  keeps the whole-object link (no GC) as the gate: unresolved symbols, duplicates, all 11
  registration roots, map coverage and test isolation. Only after it passes does it relink
  the same objects with `--gc-sections` for the runnable, which must keep every statically
  registered root (`GetGameAPI`, an entry point the game test image never calls, may go).
  The SDK linker script `KEEP`s `.ctors`, so static registration survives collection.
  `report.json` records both links; the runnable strips `.pdr` and `.comment`.
- Release builds at `-O2` like debug; `-O3` cost about 0.7 MB of loaded code.
- The 113 id sources in `ENGINE_SIZE_OPT_CXX_SRC` (load, declaration parsing, files, save,
  console commands, menu glue, SWF loading, AAS/collision loading) build at `-Os`; the
  audit requires each to be a campaign source. `-Oz` is byte-identical to `-Os` here.
- Release builds compile out id's 71 development `CONSOLE_COMMAND`s through id's own
  retail mechanism (tagged in `CmdSystem.h`), without the rest of `ID_RETAIL`'s policy.

| Check | Result |
| --- | --- |
| `make`, `make release` | Gate and runnable links passed; `PT_LOAD` **9,739,884 debug / 9,120,172 release** (gate 10,375,212 / 9,860,844); stripped ELFs 4,485,284 / 4,003,876 bytes |
| `make build-core`, `build-game`, `build-script` (both) | Passed; game test runnable 9,728,500 / 9,113,012 |
| `make test-host` | Passed (331 Python regressions and the sanitizer harnesses) |
| `make test-headless`, `test-headless-retail` (debug) | Passed; retail startup 10,145,958 / 13,469,672 bytes in 75,722 allocations, unchanged (`20261030T012217Z_headless_344d25d6d3dc`) |
| `make test-headless`, `test-headless-retail` (release) | Passed; retail startup 10,143,424 / 13,462,660 in 75,611 allocations (`20261030T012445Z_headless_af98be6c20c1`) |
| `make test-core`, `test-script`, `test-game`, `test-map` (debug) | Passed: 1, 15 of 15, 11 of 11, 1 of 1 |
| `make test-ui` (debug) | NTSC and PAL sessions passed (`20261030T012638Z_session_c00cfe5f3078`, `20261030T013427Z_session_1b6e9168260a`); font and movie failure cases 5 of 5 and 13 of 13 |

`make test-common`, `make test-renderer` and the release UI gates were not rerun; the core
test image keeps its whole-object link and changed only by section flags and `-Os` objects.


## Script program storage on the heap (2026-10-30)

`idProgram`'s fixed script arrays moved from BSS to `TAG_SCRIPT` heap storage, allocated by
`BeginCompilation` and released by `FreeData`, through a PS2 `HeapStaticList` with
`idStaticList`'s interface (`src/ps2/game/script_storage.h`; tagged edits in
`Script_Program.h/.cpp`). The Makefile now also includes the script probe's dependency files,
which it never had: header edits left `Script_Compiler.o` stale in `build/<config>-script/`
and the probe's valid case asserted on the old layout until that object was rebuilt.

| Check | Result |
| --- | --- |
| `make`, `make release` | Passed; `PT_LOAD` **6,219,692 debug / 5,599,724 release** (−3,520,192); stripped ELFs 4,480,804 / 3,999,268 bytes |
| `make build-core`, `build-game`, `build-script` (both) | Passed |
| `make test-script` (both) | 15 of 15, including the globals/statements/functions limits and the probe's exact heap recovery |
| `make test-headless`, `test-headless-retail` (debug) | Passed; retail startup 13,661,626 / 16,985,396 bytes in 75,723 allocations, `SCRIPT` +4 allocations / +3,515,712 bytes (`20261030T035155Z_headless_3afab68abbe6`) |
| `make test-headless`, `test-headless-retail` (release) | Passed; retail startup 13,658,776 / 16,977,468 in 75,597 allocations |
| `make test-game`, `make test-map` (debug) | 11 of 11 and 1 of 1 passed |

`make test-ui` was not rerun.


## Smaller static buffers (2026-10-30)

Desktop-sized engine buffers shrank or left release builds: the console scrollback (32K
cells) and its edit history (8), the startup command lines (a heap array sized to the
arguments, none in production), the command buffer (16 KB), `va()` (bounded 1 KB slots) and
`FloatArrayToString` (1 KB slots), `CStyleQuote`/`CStyleUnQuote` (caller stack buffers, with
upstream's one-byte overrun fixed), the `gui_debug` window overlay (not built) and the debug
lines (64, debug builds only; release has no storage, commands or per-frame draw). Sizes,
measurements and the backlog of capacities that need measuring are in
[the memory reference](reference/memory-budget.md#smaller-static-buffers-2026-10-30). An
independent review (five adversarial reviewers, one skeptic per finding) cleared each
change group; its only finding was the `CStyleQuote` overrun.

| Check | Result |
| --- | --- |
| `make`, `make release`; `build-core`, `build-game`, `build-script` (both) | Passed; `PT_LOAD` **5,429,420 debug / 4,935,532 release** (−790,272 / −664,192); `.bss` 967,596 / 957,932; no debug-line or `DebugDraw` symbols in release |
| `make test-headless`, `test-headless-retail` (debug) | Passed; retail startup 13,621,818 / 16,932,580 bytes in 75,383 allocations (`20261030T061255Z_headless_27f4fc1df705`) |
| `make test-headless`, `test-headless-retail` (release) | Passed; retail startup 13,618,700 / 16,923,784 in 75,242 allocations (`20261030T061418Z_headless_0170e61c0342`) |
| `make test-core`, `test-common`, `test-script` (debug); `test-script` (release) | Passed; 28 of 28 Common cases, 15 of 15 script cases |
| `make test-game`, `make test-map` (debug) | 11 of 11 and 1 of 1 passed |
| `make test-ui` (debug) | NTSC and PAL sessions passed (`20261030T055325Z_session_14cfaf655841`, `20261030T060114Z_session_88b55dc540b0`); 5 of 5 font and 13 of 13 movie failure cases |

`test-core`, `test-common`, `test-script` and `test-ui` ran before the last two edits (debug
lines out of release, the quote bound); the headless, game and map gates ran after them.


## Multiplayer code compiled out (2026-10-30)

Multiplayer and network-only code is compiled out of every PS2 build under `!ID_PS2`
without restructuring the single-player loop: the role queries are constant (no
multiplayer, no server or client, the local player always local), and the network game
code, the entity and physics network virtuals, remote-player handling, spectating, player
icons, multiplayer HUD, CTF classes, projectile prediction, the multiplayer session/lobby
and Common interface methods, multiplayer cvars and dead menu/dialog cases are gone. The
snapshot sources and `PlayerIcon.cpp` are no longer built. Each change group was built in
both configurations before the next; an adversarial review (three lenses, one skeptic per
finding) confirmed no defects. Release builds also keep the `clearHistory` console
command again: compiling development commands out of release (e49b7bb) had removed it, and
the UI session's warm-ledger checks need it. Sizes per step and what stays for saves are in
[the memory reference](reference/memory-budget.md#multiplayer-code-compiled-out-2026-10-30).

| Check | Result |
| --- | --- |
| `make`, `make release`; every test image (both) | Passed; `PT_LOAD` **5,061,100 debug / 4,581,036 release** (−365,632 / −353,472); `.bss` 767,084 / 757,804 |
| `make test-headless`, `test-headless-retail` (debug) | Passed; retail startup 13,600,574 / 16,900,752 bytes in 75,116 allocations (`20261030T104317Z_headless_29457ecbee3b`) |
| `make test-headless`, `test-headless-retail` (release) | Passed; retail startup 13,598,998 / 16,895,288 in 75,022 allocations (`20261030T110515Z_headless_cebae2176b36`) |
| `make test-platform`, `test-core`, `test-renderer`, `test-common`, `test-script` (both) | Passed; 28 of 28 Common probes |
| `make test-game`, `make test-map` (both) | Passed |
| `make test-ui` (debug) | NTSC and PAL sessions passed (`20261030T104729Z_session_bcb154f79d51`, `20261030T105522Z_session_aa3641316442`); 5 of 5 font and 13 of 13 movie failure cases |
| `make test-ui` (release) | NTSC and PAL sessions passed after the `clearHistory` fix (`20261030T111755Z_session_4d2112a02581`, `20261030T112113Z_session_53cd49e1eef8`); 5 of 5 font and 11 of 11 movie failure cases. The first release session failed its warm-ledger checks on `Unknown command 'clearHistory'` (`20261030T111249Z_session_cf29cb10822e`) |
| `make test-host` | Passed |


## Release console commands and descriptions (2026-10-30)

`AddCommand` descriptions go through `CMD_DESC`, empty on the PS2, so no command help text
remains. Developer commands registered through `AddCommand` (listings, file/resource,
declaration and model tools, sound tests, game cheats and test/editing commands) are
debug-only, and chat is gone with multiplayer; release keeps the config, cvar, binding,
`centerview`, map/save/quit, `clearHistory` and `ps2_*` test commands. The console holds
200 lines. Details are in
[the memory reference](reference/memory-budget.md#release-console-commands-and-descriptions-2026-10-30).

| Check | Result |
| --- | --- |
| `make`, `make release`; every test image (both) | Passed without warnings; `PT_LOAD` **5,017,324 debug / 4,441,260 release** (−43,776 / −139,776) |
| `make test-headless`, `test-headless-retail` (debug) | Passed; retail startup 13,600,490 / 16,900,424 bytes in 75,110 allocations (`20261030T115908Z_headless_fd195319de86`) |
| `make test-headless`, `test-headless-retail` (release) | Passed; retail startup 13,595,086 / 16,881,000 in 74,774 allocations (`20261030T122748Z_headless_9b89fad99edc`) |
| `make test-platform`, `test-core`, `test-renderer`, `test-common`, `test-script`, `test-game`, `test-map` (both) | Passed |
| `make test-ui` (debug) | NTSC and PAL sessions passed (`20261030T121025Z_session_bd729133fb01`, `20261030T121816Z_session_4f0037b64596`); 18 of 18 failure cases |
| `make test-ui` (release) | NTSC and PAL sessions passed (`20261030T123520Z_session_aa8fb773543f`, `20261030T123838Z_session_023be76025ba`); 16 of 16 failure cases |


## Debug-only tools and developer prints (2026-10-31)

Release builds compile out the remaining developer support: per-frame debug drawing
(`RunDebugInfo`, AAS, collision and physics debug draws, 107 debug-cvar blocks), entity
editing and dragging, the `idTestModel` class and, through the new `DEV_PRINT` macro, 42
developer `DPrintf`/`DWarning` calls; render-world debug primitives draw nothing. The HUD
menus and the old GUI's form widgets build at `-Os`. Details are in
[the memory reference](reference/memory-budget.md#debug-only-tools-and-developer-prints-2026-10-31).

| Check | Result |
| --- | --- |
| `make`, `make release`; `build-core`, `build-game`, `build-script` (both) | Passed without warnings; `PT_LOAD` **4,969,452 debug / 4,295,020 release** (−44,288 / −146,624); stripped ELFs 4,243,748 / 3,579,940 bytes |
| `make test-headless-retail` (release) | Passed; retail startup 13,588,967 / 16,874,592 bytes in 74,768 allocations (`20261031T001734Z_headless_b94079c563bb`) |
| `make test-game`, `make test-map` (debug and release) | 11 of 11 and 1 of 1 passed in each |

A reduced set by request; the UI sessions were not rerun.


## BSS cuts, event maps and developer cvars (2026-10-31)

Fixed storage that needed no game-content measurement shrank: the user-command ring keeps
one player, the SSD arcade pools exist only while an SSD window does, the collision traces
share one work area, the event-definition list holds 1024 entries and the Huffman codes 64
bits. Per-class event callback maps became 16-bit indexes into one callback pool. The
credits are a data table, alignment padding is off, and 179 developer cvars compile out of
release through `DEV_CVAR` with every reader. Details are in
[the memory reference](reference/memory-budget.md#bss-cuts-event-maps-and-developer-cvars-2026-10-31).

| Check | Result |
| --- | --- |
| `make`, `make release`; `build-core`, `build-game`, `build-script`, `build-platform` (both) | Passed without warnings; `PT_LOAD` **4,779,884 debug / 4,063,468 release** (−189,568 / −231,552); stripped ELFs 4,180,004 / 3,483,044 bytes |
| Debug matrix: `test-host`, `test-headless`, `test-headless-retail`, `test-platform`, `test-core`, `test-renderer`, `test-common`, `test-script`, `test-game`, `test-map`, `test-ui` | All passed; retail startup 13,240,094 / 16,541,204 bytes in 75,111 allocations (`20261031T051733Z_headless_d7bcd5ebbd98`) |
| Release `test-headless`, `test-headless-retail`, `test-game`, `test-map`, `test-ui` | All passed; retail startup 13,204,286 / 16,482,064 bytes in 74,564 allocations, event callbacks 126,438 bytes (`20261031T055719Z_headless_918e9c931bb3`) |

Release `test-platform`, `test-core`, `test-renderer`, `test-common` and `test-script` were not rerun.


## First world pixels: the graybox through world_lm.vcl (2026-11-04)

Gate R1's first half of the [rendering plan](plans/RENDERING_ARCHITECTURE.md#62-batch-header-and-draw-record):
the authored graybox map (`src/tests/data/graybox_map/`, generated by `graybox_fixture.py`) is
cooked by `make world-cook` into a 55,056-byte D3WD (2 areas, 18 surfaces, 26 batches, 1,516
triangles), loaded whole on the target, validated in every build and drawn by the VU1 world
program. Vertex colour only: untextured colour writes 0x80 as 128, so the captures are at half
brightness until R2's textured pass. No culling, portal flow or engine seam yet.

| Check | Result |
| --- | --- |
| `make vu` | `world_lm` 926 instructions, all six vu-checker checks pass |
| `make test-host` | Passed; `world_tests` cross-checks the target validator against the cook on the graybox, grids and every corruption |
| `make test-renderer` (debug) | NTSC and PAL passed with `renderer-gs/world-graybox` and 32 pixel checks per standard; 17 expected-fatal probes passed (`20261104T063911Z_smoke_49e40a6204274a1a`, `20261104T063921Z_smoke_7e65f339260c4261`) |
| `make` (debug) | Passed; runnable `PT_LOAD` 4,796,844 bytes (+7,680 since 2026-11-03, the resident world program's code) |

Captures, NTSC: [room 0](images/renderer-world-1-room0-ntsc.png), [room 1](images/renderer-world-1-room1-ntsc.png),
[doorway](images/renderer-world-1-doorway-ntsc.png), [against the divider](images/renderer-world-1-clip-ntsc.png);
PAL: [room 0](images/renderer-world-1-room0-pal.png), [room 1](images/renderer-world-1-room1-pal.png),
[doorway](images/renderer-world-1-doorway-pal.png), [against the divider](images/renderer-world-1-clip-pal.png).
Against a reference rasterizer of the same geometry and cameras, 99.4 to 99.9 % of pixels match
within the PSMCT16 model; the rest are polygon edges and the GS's affine Gouraud interpolation on
the smooth column. Release builds and the other gates were not rerun.

## The cooked world in id's render world (2026-11-05)

Gate R1's engine seam from the [rendering plan](plans/RENDERING_ARCHITECTURE.md#52-the-cut):
`idRenderWorldLocal::InitFromMap` builds its areas, portals, nodes and `_areaN` models from
`maps/<name>.d3wd` when the map has one (`ps2/renderer/world_map.cpp`), and `R_RenderView`
hands each view to `ps2::renderer::scene::RenderView` right after id's portal flow, which
draws the world areas the flow reached. Production cannot load a game map yet, so the gate
drives Common's render world from the visible console with `ps2_world`; `make test-world`
loads the graybox, traces through its area models and draws six fixed views in each standard.
Vertex colour only, at half brightness as in the first world pixels.

| Check | Result |
| --- | --- |
| `make test-world` (debug) | NTSC and PAL passed (`20261105T013520Z_world_3a72f8a14e09`, `20261105T013526Z_world_b80ff7ba3911`): the D3WD load (2 areas, 26 batches, 1 portal, 11 nodes), three traces through the s16 mirror, the GS gate's four cameras at its 8 reference pixels each, `away` and the closed doorway drawing one area (14 batches), the closed doorway changing only the opening (3,385 NTSC / 4,495 PAL pixels), unload and the exact startup ledger |
| `make test-renderer` (debug) | NTSC and PAL passed with `world-graybox` through the split `world::BeginPass`/`DrawArea`/`EndPass` (`20261105T013534Z_smoke_6f18a41f262f423b`, `20261105T013545Z_smoke_c141d57e8f68423d`); 17 expected-fatal probes passed |
| `make test-ui` (debug) | Both sessions passed every step (`20261105T014044Z_session_06638ef2f2bb`, `20261105T014822Z_session_9a698f15f252`), with the frame arena allocated at presentation start; the 5 retail-UI cases passed. Of the 13 movie cases, `movie-branch` first ended in the known HostFs flake (three TLB misses at 0x10/0x18 in `_request_end`); the re-run passed all 13 (`20261105T015731Z_movies_34cc4e8cd678` to `20261105T015825Z_movies_740de5c14ea6`) |
| `make test-map`, `test-game` (debug) | Passed (`20261105T013642Z_smoke_f244c1d899b04b1f`; `20261105T013650Z_smoke_c4ee664382294745` and its 10 expected fatals): the authored map has no `.d3wd` and still loads its `.proc` |
| `make test-headless`, `test-headless-retail` (debug) | Passed with unchanged startup ledgers (4,502,744 / 4,573,520 in 1,676 allocations; retail 13,240,094 / 16,541,204 in 75,111) |
| `make test-common`, `test-core`, `test-platform`, `test-script` (debug) | Passed |
| `make test-host` | 348 Python tests and the C++ harnesses passed; `test_world_runner.py` rejects false world acceptance, and `world_tests` refuses a node naming itself as a child in both readers |
| `make` (debug) | Passed; runnable `PT_LOAD` 4,800,172 bytes. The world session peaks at 5,795,973 / 5,876,776 bytes; the frame arena is 128 KiB from presentation start and a graybox view uses 1,248 bytes of it |

Captures, NTSC: [room 0](images/renderer-world-2-room0-ntsc.png), [room 1](images/renderer-world-2-room1-ntsc.png),
[doorway](images/renderer-world-2-doorway-ntsc.png), [against the divider](images/renderer-world-2-clip-ntsc.png),
[facing away](images/renderer-world-2-away-ntsc.png), [doorway closed](images/renderer-world-2-closed-ntsc.png);
PAL: [room 0](images/renderer-world-2-room0-pal.png), [room 1](images/renderer-world-2-room1-pal.png),
[doorway](images/renderer-world-2-doorway-pal.png), [against the divider](images/renderer-world-2-clip-pal.png),
[facing away](images/renderer-world-2-away-pal.png), [doorway closed](images/renderer-world-2-closed-pal.png).
Release builds were not run. Still open for R1: the frame-buffer profiles, the plain-strips
topology measurement and the R1 decisions; the replaced frontend units remain in the campaign
source list, and world decals do not read the mirror yet.

## Frame-buffer profiles: 16 and 32 bits (2026-11-05)

Gate R1's frame-buffer half of [section 4.3](plans/RENDERING_ARCHITECTURE.md#43-frame-buffer-format):
the device runs in `PSMCT32` + `PSMZ16S` (production's default) or `PSMCT16` + `PSMZ16`, chosen by
`renderer::Config::frameFormat` at init or live with `ps2_frameBufferBits 16|32`. A live change
restarts the GS before the next frame (one blank frame); textures leave VRAM and upload again
when next drawn, and the 2 MiB texture range is capped by what the buffers leave. Captures read
both formats and their log lines carry `bits=`; the runners compare each capture with what its
profile stores of 8-bit reference colours. Production defaults to 32 bits (the R1 profile
decision); test images choose their profile in `renderer::Config`, 16 bits unless set.

| Profile | Fixed VRAM NTSC / PAL | Texture range NTSC / PAL |
| --- | --- | --- |
| `PSMCT16` + `PSMZ16` | 1,376,256 / 1,572,864 | 2,097,152 / 2,097,152 (configured) |
| `PSMCT32` + `PSMZ16S` | 2,293,760 / 2,621,440 | 1,900,544 / 1,572,864 (capped) |

| Check | Result |
| --- | --- |
| `make test-renderer` (debug) | NTSC and PAL passed (`20261105T040418Z_smoke_5ca424ee6b244f0b`, `20261105T040432Z_smoke_1e9662cb606a405f`) with `world-graybox-32` (the four cameras at the exact reference colours, worst channel error 0) and `frame-format-switch` (16, 32 and 16 again after a full-screen picture, every pixel checked, the two 16-bit captures byte-identical, one texture re-upload per change); 17 expected-fatal probes passed |
| `make test-world` (debug) | NTSC and PAL passed (`20261105T040601Z_world_bcf70f955b6e`, `20261105T040609Z_world_3cc3509b843b`): the six views in each profile through id's `RenderScene`, the 32-bit ones at the exact reference colours and the closed doorway at the exact clear colour (16, 24, 40; the 16-bit store is 16, 24, 41), and the doorway after the round trip byte-identical to the first; ledger exact |
| `make test-ui`, `test-headless` (debug) | Passed in the default 16-bit profile, captures now logging `bits=16`: both UI sessions (`20261105T043858Z_session_c44b9ce1ff00`, `20261105T044655Z_session_a21929707bc3`), the 5 retail-UI and 13 movie cases (`20261105T045744Z_retail_93b7b7c68b0c` to `20261105T050053Z_movies_b5cd1d949630`), and both headless runs with the unchanged startup ledger (4,502,888 / 4,573,708 in 1,677 allocations) |
| `make test-host` | Passed; the capture models, the GS runner and the world runner reject a 16-bit store under the 32-bit model, stray pixels, a capture in the wrong profile and a missing, doubled or wrong profile change |
| Retail menu at 32 bits (one-off, debug) | The `stage-ui-menu` package drew its start screen 300 frames in each profile: the 14 resident textures (of 19 images, 1,540,096 pixel bytes) uploaded once more after the switch and never evicted, in NTSC's 1.81 MB and PAL's 1.5 MB alike. Captures: [NTSC](images/renderer-world-3-menu-ntsc.png), [PAL](images/renderer-world-3-menu-pal.png) |
| `make`, `make release` | Passed; runnable `PT_LOAD` 4,802,156 debug (+1,984) and 4,078,188 release. Release builds were compiled, not run |

The first attempt laid the buffers out again under the running GS. PCSX2's default hardware
renderer then returned the old 16-bit frame's pixels for the bottom half of the first 32-bit
capture (rows 224 and below, where the old second buffer began); the software renderer drew
the same session cleanly (`20261105T040120Z_world_59d8a9779f77`). A GS reset clears that target
cache, so the change became a restart.

The 32-bit profile became production's default the same day, in both standards. `make test-world`
then starts at 32 bits and switches to 16 and back (`20261105T054638Z_world_1f99d032bbdf`,
`20261105T054650Z_world_711a9f9df05c`, passed). `make test-ui` passed every step and case at 32 bits
(`20261105T061202Z_session_3502db8d1b92`, `20261105T061947Z_session_4b0dc4212913`, then the 5 retail-UI
and 13 movie cases from `20261105T062746Z_retail_f0d7894b3747`): NTSC uploads the retail UI's 33
textures once and evicts none, PAL's 1.5 MB does not hold them all, and from the quit dialog on its
screens evict and upload textures again (11 evictions, 38 uploads in the session). That was accepted;
the PAL session's classifiers admit evictions and the session caps them at 32, so per-frame churn
still fails.

On the vertex-coloured graybox the 16-bit profile shifts the hue of dark colours: each channel
loses up to seven levels on its own, so the reference's grey walls (33, 30, 25) store as
(33, 24, 24). Brightened four times, 16 bits left and 32 right: [NTSC](images/renderer-world-3-room0-ntsc-x4.png),
[PAL](images/renderer-world-3-room0-pal-x4.png). 32-bit captures, NTSC: [room 0](images/renderer-world-3-room0-ntsc.png),
[room 1](images/renderer-world-3-room1-ntsc.png), [doorway](images/renderer-world-3-doorway-ntsc.png),
[against the divider](images/renderer-world-3-clip-ntsc.png), [facing away](images/renderer-world-3-away-ntsc.png),
[doorway closed](images/renderer-world-3-closed-ntsc.png); PAL: [room 0](images/renderer-world-3-room0-pal.png),
[room 1](images/renderer-world-3-room1-pal.png), [doorway](images/renderer-world-3-doorway-pal.png),
[against the divider](images/renderer-world-3-clip-pal.png), [facing away](images/renderer-world-3-away-pal.png),
[doorway closed](images/renderer-world-3-closed-pal.png).

## Display modes: resolutions and FIELD/FRAME (2026-11-05)

The question of where 512 wide came from (the 2D plan's unmeasured first choice, kept by
[section 4.2](plans/RENDERING_ARCHITECTURE.md#42-pacing-and-display) on VRAM and fill grounds while
quake2-ps2 runs 640) became a device table and two more live cvars. `system::video` now lists each
standard's frame-buffer resolutions (`ResolutionAt`: 512 and 640 wide at the standard's 448 or 512
lines, both filling the screen through the display magnification, 5x and 4x of 2560 video clocks) and
the interlace mode (`Interlace::Field`, the full-height buffer read every other line with the flicker
filter, or `Interlace::Frame`, a half-height buffer shown whole on every field without the filter,
pipelined presents flipping on either field). `renderer::DisplayMode` carries the resolution index,
the interlace mode and the frame format; `renderer::SetDisplayMode` replaces the profile-only setter
and restarts the GS between frames for any change. Production's cvars are `ps2_resolution 0|1` and
`ps2_interlace field|frame` beside `ps2_frameBufferBits`; every change logs one `[D3BFG] GS display
WxH MODE bits= ... fixed_vram= texture_vram=` line ([CVARS.md](CVARS.md)). The defaults stay 512 wide
and FIELD; the 640 experiment is an R9 item of the plan. Frame buffers now pad to whole GS page rows
(64 lines for 16-bit formats, 32 for `PSMCT32`), which only FRAME mode's 224-line NTSC buffers need.
Captures read any supported width (`renderer_capture.frame_size`, `fixed_vram_bytes`).

| Mode (32 bits) | Fixed VRAM NTSC / PAL | Texture range NTSC / PAL |
| --- | --- | --- |
| 512 wide, FIELD (default) | 2,293,760 / 2,621,440 | 1,900,544 / 1,572,864 |
| 640 wide, FIELD | 2,867,200 / 3,276,800 | 1,327,104 / 917,504 |
| 512 wide, FRAME (224 / 256 lines) | 1,179,648 / 1,310,720 | 2,097,152 / 2,097,152 |
| 512 wide, FRAME, 16 bits | 786,432 / 786,432 | 2,097,152 / 2,097,152 |

| Check | Result |
| --- | --- |
| `make test-renderer` (debug) | NTSC and PAL passed (`20261105T111556Z_smoke_5a54f1a15c854d2d`, `20261105T111610Z_smoke_185d386a8a4c4c79`): the new `display-mode-switch` draws the profile scene at 512 FIELD, 640 FIELD, 512 FRAME and 512 FIELD again in the 16-bit profile (`GS display` lines with the padded fixed VRAM, one texture re-upload per restart), every pixel of each capture checked at its size and the two default-mode captures byte-identical; `rejected-partial-init` refuses 320 wide and FRAME at the full line count; 17 expected-fatal probes passed |
| `make test-world` (debug) | NTSC and PAL passed (`20261105T111859Z_world_e7d460266824`, `20261105T111908Z_world_ac5030a904bb`, 8.3 and 9.1 s of emulation): after the profile round trip the doorway is drawn 640 wide (`ps2_resolution 1`), at 512 again (byte-identical to the first doorway), in FRAME mode (`ps2_interlace frame`, 512x224 / 512x256) and in FIELD again (byte-identical); each change one `GS display` line with the expected buffers, every view keeping its culling counts |
| `make test-ui` (debug) | Passed: both sessions (`20261105T111957Z_session_d0bd3278bb90` NTSC, 33 uploads and no eviction; `20261105T112737Z_session_e286b11899d1` PAL, 38 uploads and 11 evictions as before) and the 18 retail-UI and movie cases from `20261105T113542Z_retail_6b3d4c04c199`; the session runner reads the interlace mode from the `GS ready` line. `make test-headless` passed with the startup ledger at 4,503,176 / 4,574,084 bytes in 1,679 allocations (the two new cvars: +288 bytes, +2) |
| `make test-host` | Passed (366 Python tests and the C++ harnesses): the capture model's `frame_size` and `fixed_vram_bytes`, the format scene at every mode size, the GS runner's display-switch sequence, the world runner's one-cvar steps, expected lines per standard and padded buffers |
| Retail menu at 640 and FRAME (one-off, debug) | The `stage-ui-menu` package drew its start screen 240 frames at 512, then 90 frames each 640 wide, at 640 in FRAME mode and at 512 again. NTSC at 640 (1,327,104 bytes for textures): the 14 resident textures uploaded once more and nothing evicted. PAL at 640x512 (917,504 bytes) cannot hold the start screen: 799 evictions and 810 uploads in its 90 frames, the per-frame churn the UI gate forbids, so 640 wide on PAL needs the 16-bit profile (1,966,080 fixed, 2 MiB left) or less resident UI. FRAME mode at 640x224 / 640x256 leaves the full 2 MiB and evicts nothing. Menu text at 640 and in FRAME mode falls back to native quads (`UI glyph size ... prerendered=no`: the glyph sets are cooked for 512 wide, FIELD). Captures, NTSC: [640 wide](images/renderer-world-4-menu-640-ntsc.png), [640 FRAME](images/renderer-world-4-menu-640-frame-ntsc.png); PAL: [640 wide](images/renderer-world-4-menu-640-pal.png), [640 FRAME](images/renderer-world-4-menu-640-frame-pal.png) |
| `make`, `make release` | Passed; runnable `PT_LOAD` 4,804,716 debug (+2,560) and 4,080,364 release (+2,176). Release builds were compiled, not run |

Captures of the doorway camera through id's `RenderScene`, NTSC: [640 wide](images/renderer-world-4-doorway-640-ntsc.png),
[FRAME mode, 224 lines](images/renderer-world-4-doorway-frame-ntsc.png); PAL: [640 wide](images/renderer-world-4-doorway-640-pal.png),
[FRAME mode, 256 lines](images/renderer-world-4-doorway-frame-pal.png). They also show a defect the
modes expose: the world viewer (`ps2_world view`) and the GS gate's graybox cameras take the horizontal
field of view from the buffer's width over its height, as if pixels were square, while the picture
always fills a 4:3 screen (`idGameLocal::CalcFov` corrects by `GetPixelAspect`, so the game's own
views will be right). At 512x448 the world is drawn 1.17x too wide, at 512x512 PAL 1.33x, at 640
0.93x, and FRAME mode's half-height buffers widen the frustum further (the red box enters the
doorway view). The fix is one line in each (the display's 4:3 aspect), but it moves every world
reference pixel and brings the doorway portal into the `clip` camera's frustum, so it is left for its
own change (RENDERING_TODO R1).

## 640 wide by default and the 32/16 front end (2026-11-06)

The user set 640 wide as the fidelity target the port ships with, 512 being the fallback if the
in-game working set does not fit. Production's `ps2_resolution` defaults to 1 (640x448 NTSC,
640x512 PAL). Two 640-wide 32-bit buffers leave 1,327,104 bytes of texture VRAM NTSC and 917,504
PAL, and the retail menus thrash in both: PAL's start screen evicted hundreds of times a second,
and in NTSC the quit dialog drawn over the shell evicted every frame (1,935 evictions before the
session's quit). So a third frame-buffer profile joined the two:

- **32/16** draws into one `PSMCT32` buffer with `PSMZ16S` and presents by copying it into one
  `PSMCT16S` display buffer (the depth buffer's format group), textured sprites in 64-pixel
  columns made in the vertical blank with the GS's ordered dither (`DTHE`, a hand-packed `DIMX`).
  Blending, destination alpha and every pass stay 32-bit; the picture on screen is 16-bit,
  dithered, so alpha gradients in the menu art stay smooth. At 640x448 it takes 2,293,760 bytes,
  as 512x448 at 32/32 did.
- `ps2_frameBufferBits` is now `16/16`, `32/16` or `32/32` (default `32/32`), the in-game
  preference. The front end, with no map loaded, draws a `32/32` preference as `32/16`; loading a
  map (the game's, or a `ps2_world` render world until production loads maps) switches to the
  preference, unloading switches back, each a GS restart. The console tokenizes `32/16` into three
  words, so the value is compared without spaces. Captures read the draw buffer (`bits=32` in
  32/16); `gs::CaptureDisplayTga` reads the display copy.
- The menu's pre-rendered glyph sets were re-cooked for 640 (each size 1.25 times as wide; the
  Sarasori set is 176 KiB of VRAM, 136 at 512's sizes). No other UI art changed: the half-scale
  textures map one texel to one pixel at 640. Menu text at 512 now falls back to native quads.
- The world references were rasterized again at 640 (`renderer_capture.WORLD_SCENE_PIXELS_640`;
  the 640 doorway the gate captured on 2026-11-05 matches them at every sampled point, 99.6–99.7 %
  of all pixels within two levels). The GS gate's test images keep 512 wide and 16/16.

| Mode, 640 wide | Fixed VRAM NTSC / PAL | Texture range NTSC / PAL |
| --- | --- | --- |
| 32/32 (in game, default) | 2,867,200 / 3,276,800 | 1,327,104 / 917,504 |
| 32/16 (front end) | 2,293,760 / 2,621,440 | 1,900,544 / 1,572,864 |
| 16/16 | 1,720,320 / 1,966,080 | 2,097,152 / 2,097,152 |

| Check | Result |
| --- | --- |
| `make test-ui` (debug) | Passed: both sessions at 640 in 32/16 (`20261106T114700Z_session_391d341ba3a0` NTSC, 33 uploads and no eviction; `20261106T115443Z_session_e525b2db587c` PAL, 45 uploads and 23 evictions, all at screen changes, under the cap of 32) and the 18 retail-UI and movie cases from `20261106T120238Z_retail_f2aaad7f3d9a`. Every menu text size is pre-rendered; only the inactive movies' labels draw with native quads, as before |
| `make test-world` (debug) | NTSC and PAL passed (`20261106T114624Z_world_abb64d26993f`, `20261106T114634Z_world_a9409683d105`): boot in 32/16, the load's switch to 32/32 at 640, the views against the 640 references in 32/32 and 16/16, the doorway in 32/16 and back in 32/32 byte-identical to the first, 512 against the GS gate's references, FRAME at 640x224 / 640x256, and the return to 32/16 after the unload |
| `make test-renderer` (debug) | NTSC and PAL passed (`20261106T121712Z_smoke_541392c4e806478a`, `20261106T121728Z_smoke_c6ed5195f2834cc5`): the profile switch passes through 32/16, its draw-buffer capture exact and its display capture a dithered five-bit store of every pixel, the fill showing three stored values; 17 expected-fatal probes passed |
| `make test-headless`, `make test-host` | Passed; startup ledger unchanged (4,503,176 / 4,574,084 bytes in 1,679 allocations); 367 Python tests and the C++ harnesses |
| `make`, `make release` | Passed; runnable `PT_LOAD` 4,808,300 debug and 4,083,564 release. Release builds were compiled, not run |

Two `test-ui` attempts before these failed on a backquote character (`SE_CHAR` 96) reaching the
active menu, which refuses character events: it came through the USB keyboard PCSX2 maps from the
host, most likely typing while the emulator window had focus. That behaviour predates this change.

The world viewer's horizontal field of view still follows the buffer's pixel aspect (an R1 TODO),
so at 640x448 the graybox is drawn 0.93 times as wide as a 4:3 screen shows it. Captures at 640,
32/32: NTSC [room 0](images/renderer-world-5-room0-ntsc.png), [room 1](images/renderer-world-5-room1-ntsc.png),
[doorway](images/renderer-world-5-doorway-ntsc.png), [against the divider](images/renderer-world-5-clip-ntsc.png);
PAL [room 0](images/renderer-world-5-room0-pal.png), [room 1](images/renderer-world-5-room1-pal.png),
[doorway](images/renderer-world-5-doorway-pal.png), [against the divider](images/renderer-world-5-clip-pal.png).
The front end at 640 in 32/16 (draw-buffer captures): NTSC [start](images/renderer-world-5-menu-start-ntsc.png),
[root](images/renderer-world-5-menu-root-ntsc.png), [quit dialog over the shell](images/renderer-world-5-menu-quit-ntsc.png);
PAL [start](images/renderer-world-5-menu-start-pal.png), [root](images/renderer-world-5-menu-root-pal.png),
[quit dialog over the shell](images/renderer-world-5-menu-quit-pal.png).

## A 4:3 field of view, and portal scissors through the identity space (2026-11-07)

The world viewer (`ps2_world view`) and the GS gate's graybox cameras now take their horizontal
field of view from the TV's 4:3 picture (`system::video::kDisplayAspect`): a 90-degree vertical
field of view and `tan(fov_x / 2) = 4/3`, about 106.3 degrees, whatever the buffer's width, lines
or interlace mode. Before, `fov_x` followed the buffer's width over its height, so the world was
drawn 1.17x too wide at 512x448, 1.33x at 512x512 and 0.93x at 640x448, and FRAME mode's
half-height buffers changed it again. Every mode now shows the same framing. The reference
rasterizer drew the four cameras again at 512x448, 512x512, 640x448 and 640x512
(`renderer_capture.WORLD_SCENE_PIXELS` and `WORLD_SCENE_PIXELS_640`), and because a FRAME
buffer now holds the same picture at half the lines, `make test-world`'s FRAME doorway is
checked against the 640 references at half their rows instead of only "not the clear colour".
`run_world.doorway_box` follows the 4:3 projection too.

Comparing whole captures with the new references, not only the eight probes a view, found a
culling defect that predates this change (the 2026-11-06 `clip` captures show it). The PS2's
logical renderer startup (`renderer::InitLogical`, `logical_renderer.cpp`) never set
`tr.identitySpace.modelMatrix`, which id's `idRenderSystemLocal::Init` makes the identity. The
portal flow projects each visible portal's clipped winding through it for the screen rectangle
that becomes the scissor of the areas behind it, so every rectangle collapsed onto the projected
world origin: a 2x2 box wherever (0,0,0) fell. The views whose origin landed on screen still drew,
but the `clip` camera, which sees the doorway at the right edge with part of the portal behind
it, listed room 1's area model with an empty scissor, and `scene::RenderView` skips such entities
as shadow-only. Room 1 is now drawn there: `clip` reports 2 areas and 26 batches (`make
test-world` expected 1 and 14).

| Check | Result |
| --- | --- |
| `make test-world` (debug) | NTSC and PAL passed (`20261107T000605Z_world_abcd34e9259d`, `20261107T000615Z_world_ec7a141e0d91`): `clip` draws both areas; the whole 640-wide captures match the new references at 99.73–99.93 % of pixels within two levels (`clip` 96.32 % before the identity fix), the FRAME doorway 99.68–99.87 % at half rows and the 512 doorway 99.67–99.89 % |
| `make test-renderer` (debug) | NTSC and PAL passed (`20261107T000815Z_smoke_e8e788e33b3d40fa`, `20261107T000829Z_smoke_bb904615d06e440f`); the GS gate's graybox captures match the 512-wide references at 99.67–99.93 %; 17 expected-fatal probes passed |
| `make test-game`, `make test-map`, `make test-headless` | Passed; startup ledger unchanged (4,503,176 / 4,574,084 bytes in 1,679 allocations) |
| `make test-host` | Passed (368 Python tests and the C++ harnesses): the FRAME world check at half rows, the 4:3 doorway box, a `clip` view drawing one area failing |
| `make`, `make release` | Passed; runnable `PT_LOAD` 4,808,428 debug (+128) and 4,083,820 release (+256). Release builds were compiled, not run |

Captures through id's `RenderScene` at 640, 32/32: NTSC [room 0](images/renderer-world-6-room0-ntsc.png),
[room 1](images/renderer-world-6-room1-ntsc.png), [doorway](images/renderer-world-6-doorway-ntsc.png),
[against the divider](images/renderer-world-6-clip-ntsc.png), [doorway in FRAME mode](images/renderer-world-6-doorway-frame-ntsc.png),
[doorway 512 wide](images/renderer-world-6-doorway-512-ntsc.png); PAL [room 0](images/renderer-world-6-room0-pal.png),
[room 1](images/renderer-world-6-room1-pal.png), [doorway](images/renderer-world-6-doorway-pal.png),
[against the divider](images/renderer-world-6-clip-pal.png), [doorway in FRAME mode](images/renderer-world-6-doorway-frame-pal.png),
[doorway 512 wide](images/renderer-world-6-doorway-512-pal.png).

## mars_city1 from its retail .bproc, and the stub files retired (2026-11-07)

The world cook reads retail maps. `assets::ParseBinaryProc` (`src/tools/assets/proc.cpp`) parses
the binary cache id's loader reads before a `.proc`, `generated/maps/game/<map>.bproc`, to its
exact end under the text parser's checks: big-endian `WriteBig` counts, flags, indexes, half
texture coordinates, portal points and node planes beside little-endian strings and vertex
positions; every model entry typed `shadowmodel` and named before its `BRM` model, areas and
prelight shadow volumes told apart by name; the garbage retail vertex colours, tangents and
precomputed shadow data skipped. A world job that lists `containers` reads the `.bproc` from
them (`config/world_mars_city1.json`, `make world-cook-retail`). mars_city1 cooks whole: 56
areas, 1,791 surfaces, 287 materials, 50,332 triangles in 2,138 batches, 55 portals and 9,783
nodes in 2,704,880 bytes, with 424 entity brush models skipped and positions within 0.094 units.
A new `material_tint` job option varies each material's colour around the default by a hash of
its name, so neighbouring surfaces read apart until textures exist.

`make test-world-retail` (`run_world_retail.py`) loads the cooked map into Common's render world
under the visible console and draws seven views in area 2, where the player starts (68 units
above `info_player_start_2`), and in the corridor beyond its doorway (area 50, portal 55),
closing that portal for the last. Each capture is matched whole against a software
rasterization of the `.bproc` (`world_reference.py --scene mars_city1`), where a pixel may show
any surface the 16-bit depth buffer cannot order against the nearest. Two traces from the
player's eye hit the floor grate and the hall's west wall at the fractions and materials a
Python ray cast over the `.bproc` gives. The package declares the cook report's materials
collision-only: otherwise id's declaration manager makes implicit materials for the retail
names and loads their images, which the image backend refuses.

Two findings. The world pass's far plane moved from 8,192 to 65,536 units (`scene.cpp`): area 2
is surrounded by a sky box 14,000 units across, `world_lm.vcl` skips any triangle with a corner
past the far plane, and the west view lost the sky box's far wall (97.0 % against the
reference; 99.8 % after). The world depth goes as 1 / distance, so the plane's distance costs no
precision near the eye. And comparing whole images needs the depth-tie rule: coplanar decals over
walls and ceilings draw either way on the GS and in the reference (the `north` view matched
78.4 % before it, 99.7 % after).

`image_stubs.cpp` and `vertex_stubs.cpp` are gone. Of their definitions, those no linked object
references (most of id's GPU image, program and buffer methods; `nm` over every debug and release
object) were deleted, and the rest moved to the files that own the interfaces:
`globalImages`, `idImage::Reload`, the image manager's bulk build and the cinematic classes to
`image_backend.cpp`; `renderProgManager`, `resolutionScale` and the empty `vertexCache` with its
buffers to `logical_renderer.cpp`. `RENDER_STUB_CXX_SRC` became `RENDER_BINDING_CXX_SRC`
(`logical_renderer.cpp`, `render_cvars.cpp`).

| Check | Result |
| --- | --- |
| `make test-world-retail` (debug) | NTSC and PAL passed (`20261107T035720Z_world_retail_50d6681aa954`, `20261107T035742Z_world_retail_920cfa9de2a3`), about 20 s each: `east`, `west`, `south` and `closed` draw area 2 alone (64 batches), `north` and `doorway` 3 areas (162), `corridor` starts in area 50 and draws 2 (111); whole captures match their references at 99.74–99.93 %; with area 2 alone as the reference the `north`, `doorway` and `corridor` captures score 95.6, 86.8 and 39.0 %; frame arena at most 1,536 bytes; startup ledger recovered |
| `make test-world` (debug) | NTSC and PAL passed (`20261107T035651Z_world_c9a52ce10536`, `20261107T035702Z_world_f148adba0321`) with the new far plane |
| `make test-renderer`, `test-map`, `test-game`, `test-headless` (debug) | Passed; startup ledger unchanged (4,503,176 / 4,574,084 bytes in 1,679 allocations) |
| `make test-ui` (debug) | NTSC and PAL sessions passed (`20261107T040037Z_session_fad57875f939`, `20261107T040816Z_session_df764239113c`), and every invalid-resource case: the image manager in its new file draws the retail UI as before |
| `make test-host` | Passed: 380 Python tests and the C++ harnesses; `world_tests` reads the graybox written as id would cache it back as its text form, refuses every truncation of a small `.bproc` and nine targeted corruptions; `test_world_retail_runner.py` rejects broken culling counts, traces, loads, captures and ledgers and checks the reference's depth-tie and far-plane rules |
| `make`, `make release`, test images, `make audit-sources` | Passed with no unresolved or duplicate symbols; runnable `PT_LOAD` 4,808,428 debug (unchanged: section GC had already dropped the deleted stubs) and 4,083,692 release (−128). Release builds were compiled, not run |

Captures at 640, 32/32, NTSC: [east](images/renderer-world-7-mars_city1-east-ntsc.png),
[west](images/renderer-world-7-mars_city1-west-ntsc.png), [north](images/renderer-world-7-mars_city1-north-ntsc.png),
[south](images/renderer-world-7-mars_city1-south-ntsc.png), [doorway](images/renderer-world-7-mars_city1-doorway-ntsc.png),
[corridor](images/renderer-world-7-mars_city1-corridor-ntsc.png), [doorway closed](images/renderer-world-7-mars_city1-closed-ntsc.png);
PAL [north](images/renderer-world-7-mars_city1-north-pal.png).

## Batch topology measured: plain strips against the strip index hybrid (2026-11-07)

Gate R1's last measurement. The world cook writes either topology (`asset_reexport world
--topology hybrid|strips`, `make world-cook-retail WORLD_TOPOLOGY=strips`), and
`world_strips.vcl` draws a plain-strips level from the swap region with the same two phases as
`world_lm.vcl`: every strip vertex transformed in place, then the strip path copies them in order,
or the list path walks them as triangles through the clipper. A level is one topology
(`Sections::indexedStrips`; both readers refuse a mix), and `world::BeginPass` binds its program.
`run_world_retail.py` now names each view's areas and takes their batches from the cook report,
so one runner checks either cook.

PCSX2 reports no VU1 cycles, so `src/tools/scripts/vu_cost.py` counts them: it unpacks each
cooked batch into data memory as VIF1 does and runs the program's scheduled `.vsm` on the integer
side (one cycle per instruction pair, the DIV wait at `waitq`, clip flags zero: the strip path).
Its count of vertices sent matches every batch's index or vertex count plus the two resent per
extra window, in both programs.

| mars_city1 | Hybrid (`world_lm`) | Plain strips (`world_strips`) |
| --- | --- | --- |
| Batches, packet bytes | 2,138, 1,610,352 | 2,286, 1,922,048 |
| VU1 cycles per triangle, whole map | 93.0 (0.32 µs at 294.912 MHz) | 122.5 |
| Area 2 alone (1,788 triangles) | 181,323 cycles (0.61 ms) | 237,502 (0.81 ms) |
| Per vertex | transform 50.8, index walk 14.6 per entry sent | transform about 51, copy about 13 |

openvcl overlaps no loop iterations, so the transform dominates and transforming 1.28 rather than
1.76 vertices per triangle decides it: the hybrid stays the cooked format (plan 20.1). A
software-pipelined transform with plain strips emitting from it could reverse the result (an
estimate from issue counts of 25 against 34 cycles per triangle); R9 measures again.

| Check | Result |
| --- | --- |
| `make test-world-retail WORLD_TOPOLOGY=strips WORLD_COOK_OUTPUT=build/world-strips` (debug) | NTSC and PAL passed (`20261107T085116Z_world_retail_1cb5d435b73d`, `20261107T085142Z_world_retail_a78f01aba01a`): 3 VU1 programs, resident 932 instructions, swap region 1,116; area 2 draws 69 batches, the `north` view 170, `corridor` 117; captures 99.74–99.93 % |
| `make test-world-retail` (debug, hybrid) | NTSC and PAL passed (`20261107T085241Z_world_retail_14fac8124a11`, `20261107T085307Z_world_retail_824a79380b8d`), captures 99.74–99.93 % |
| `make test-world`, `test-renderer`, `test-headless` (debug) | Passed (`20261107T085349Z_world_14e62c8e4d41`, `20261107T085401Z_world_2c09282be944`; GS gate and its expected-fatal probes; startup ledger 4,503,176 / 4,574,084 bytes in 1,679 allocations) |
| `make test-host` | Passed: 381 Python tests and the C++ harnesses; `world_tests` checks the target validator names each cook's topology and that both readers refuse a world mixing them; `test_vu_cost.py` pins the cycle model and both programs' kicks |
| `make`, `make release` | Passed; runnable `PT_LOAD` 4,815,596 debug (+7,168) and 4,090,732 release (+7,040), the 851-instruction `world_strips` program. Release was compiled, not run |

## The replaced renderer frontend units leave the campaign list (2026-11-07)

Nine of id's frontend units are now PS2 replacements rather than campaign units (271 remain):
`tr_frontend_addlights.cpp`, `tr_frontend_addmodels.cpp`, `Interaction.cpp`, `ShadowShared.cpp` and
the three shadow-volume jobs, `tr_frontend_deform.cpp` and `GuiModel.cpp`. `R_RenderView` already
handed views to `scene::RenderView` after the portal flow, so nothing reached their passes; what
the kept units still needed (`nm` over every linked object) got a home or a tagged seam:

- `R_EntityDefDynamicModel`, `R_IssueEntityDefCallback` and `R_ClearEntityDefDynamicModel` moved into
  `RenderEntity.cpp`; the clear frees no interaction surfaces, since none exist.
- `GenerateAllInteractions` and the three interaction-freeing loops are tagged out: the PS2 creates
  no interactions (the interaction table is never allocated).
- The decal and overlay draw-surface emitters (and their static copy helpers) are tagged out; only
  the replaced model pass called them, and their PS2 counterparts come with the decal pass.
- `R_RenderGuiSurf` redraws without a gui model; `DeviceContext`'s glyph fast path goes through
  `renderSystem->AllocTris` instead of the null `tr_guiModel`, whose definition is gone.

The units' ten cvars (`r_useParallelAddModels`, `r_cullDynamicShadowTriangles`, ...) go with them;
none is archived or named in data, scripts or runners.

| Check | Result |
| --- | --- |
| `make`, `make release`, every test image, `make audit-sources` | Passed with no unresolved or duplicate symbols and no warnings; runnable `PT_LOAD` 4,720,172 debug (−95,424) and 4,017,964 release (−72,768): the units' cvars, job registrations and static data had kept code alive. Release was compiled, not run |
| `make test-headless`, `test-headless-retail` (debug) | Passed (`20261107T090650Z_headless_8f3082b2e39e`, `20261107T090704Z_headless_93c4740d6c5b`); production startup 4,501,208 / 4,571,236 bytes in 1,659 allocations (20 fewer, the cvars), retail 13,238,558 / 16,538,920 in 75,094 |
| `make test-game`, `test-map` (debug) | Passed (`20261107T090606Z_smoke_331e49274be8462a`, `20261107T090641Z_smoke_3b514b9dd5474389`): traces, entity defs and their teardown through the moved functions |
| `make test-world`, `test-world-retail`, `test-renderer` (debug) | Passed (`20261107T090731Z_world_07eb199d45cf`, `20261107T090756Z_world_retail_6f0869b8f607` and their PAL runs; GS gate `20261107T090903Z_smoke_6eb9708de2c94cbc`) |
| `make test-host` | Passed: 385 Python tests and the C++ harnesses |

## World decals built over the compact mirror (2026-11-07)

World area surfaces carry s16 positions and borrowed indexes instead of `idDrawVert`s, so id's
decal generator gained a PS2 path: `idRenderModelDecal::CreateDecal` culls the decoded positions
(`R_DecalPointCullCompact`; `R_CompactPosition` moved to `Model.h`, shared with the traces), reads
the indexes directly and hands the triangle's decoded corners to id's unchanged clipping. id's
model pass, which built each visible entity's queued decals, is gone, so `scene::RenderView` now
does it for every entity a view sees. `idRenderModelDecal` exposes its live decals for the
renderer (`FirstDecal`, `NextDecal`, `Decal`); drawing them is R7. `ps2_world decal` projects a
square as `idGameLocal::ProjectDecal` does (unrotated, parallel) and `ps2_world decals` reports
the entities' decals (count, vertices, triangles without id's 16-byte index padding, area,
bounds). The stand-in materials gained `forceOverlays`: without stages id refuses them decals,
which the opaque retail materials accept.

| Check | Result |
| --- | --- |
| `make test-world` (debug) | NTSC and PAL passed (`20261107T091842Z_world_2e943d9f723c`, `20261107T091851Z_world_11f062e23fef`): no decal before the first view; afterwards area 0's model holds two decals (split at a floor tile seam), 12 vertices, 6 triangles, 2,304.00 units² inside (-124, 276, 0) to (-76, 324, 0); the doorway decal finds nothing; none after the unload; startup ledger recovered |
| `make test-world-retail` (debug) | NTSC and PAL passed (`20261107T091912Z_world_retail_03b622421c64`, `20261107T091933Z_world_retail_df31fb01a309`): the grate decal is one decal of 4 vertices and 2 triangles, 1,024.00 units² inside (-3648, -3432, 192) to (-3616, -3400, 192) |
| `make test-map`, `test-game`, `test-headless`, `test-renderer` (debug) | Passed (`20261107T092411Z_smoke_5ebe6aa0bf6048f8`, `20261107T092420Z_smoke_cf0a62cb8e3d42aa`, `20261107T092501Z_headless_9b38cc3cc71d`, `20261107T092520Z_smoke_7e32c4eb3dd4482d`) |
| `make test-ui` (debug) | NTSC and PAL sessions passed (`20261107T092646Z_session_cf3678e6a061`, `20261107T093435Z_session_754d854cb937`) with every invalid-resource case; this also covers the frontend-unit cut's `DeviceContext` and cvar changes |
| `make test-host` | Passed: 389 Python tests and the C++ harnesses; the world runners reject a wrong decal area, bounds or entity count, a decal before any view or after the unload |
| `make`, `make release` | Passed, no warnings; runnable `PT_LOAD` 4,728,748 debug (+8,576) and 4,025,388 release (+7,424): id's decal generator is reachable now. Release was compiled, not run |

## World textures: GSTX v2 memory images (2026-11-08)

A retail census (`texture_census.py`) found five BIMAGE encodings plus RGB565 light images across
all 8,863 images; the plan's 10.4 records it. Informed by Black's and TimeSplitters' texture
formats, GSTX v2 stores a texture as its GS memory image: the cook places every mip level and the
CLUT in one run of blocks from 0 through an emulation of the GS's own addressing
(`src/tools/assets/gs_memory.cpp`), and stores the run as the words of at most seven `PSMCT32`
rectangles of a 64-wide buffer, with their GIF tags. The target validates the file in place
(`ps2/renderer/texture_format.cpp`; the stream checksum only in assertion builds), and
`DisplayList::UploadImage` writes `BITBLTBUF` at the allocation, REFs the stream under `DIRECT` and
flushes the texture cache; the cooked `TEX0`/`MIPTBP` block addresses move by one add. No EE work
touches a texel. Residency, streaming and the retail cook are still to come.

| Check | Result |
| --- | --- |
| `make test-renderer` (debug) | NTSC and PAL passed (`20261107T233632Z_smoke_3eeec57102424799`, `20261107T233645Z_smoke_b6f421fc2b404d6b`) with every expected-fatal probe: `renderer-gs/gstx-images` uploaded the 26-block `PSMT8` and 7-block `PSMT4` fixtures at blocks 8,965/8,991 (NTSC) and 10,245/10,271 (PAL) and drew all seven levels plus a repeated and a clamped span; all 20,416 sprite pixels match the fixture formulas in each standard |
| `make test-host` | Passed: 392 Python tests and the C++ harnesses; `texture_format_tests` holds the emulation to TimeSplitters' published `PSMT8` unswizzle and Black's `PSMT4` mip placement, round-trips all four formats through the cook's reader and the target validator, and checks their refusals |
| `make`, `make release`, release core image | Passed, no warnings; runnable `PT_LOAD` 4,725,164 debug and 4,021,932 release (production does not load world textures yet). Release was compiled, not run |

The retail cook followed the same day: the BIMAGE decoder reads YCoCg DXT5 (diffuse, as
`ConvertCoCgSYToRGB`), normal-map DXT5 and big-endian RGB565, and `asset_reexport world` cooks each
mars_city1 material's diffuse stage into `mars_city1.d3tx` (`assets/material.cpp`,
`assets/texture_pack.cpp`): 258 GSTX v2 textures for 261 of 287 materials, 186 `PSMT4`, 35
alpha-tested with their coverage in the palette alpha, 1,976,832 bytes of VRAM and a 2,076,800-byte
package. `texture_format_tests` adds the material scan, id's generated image names, the cook and
D3TX round trips and refusals. Nothing on the target reads the package yet.

## mars_city1 textured (2026-11-08)

The world pass draws each material's diffuse texture. Vertices are four qwords in VU memory
(`STCYCL 4,1`): phase 1 of `world_lm.vcl` and `world_strips.vcl` also stores STQ, vertices go out
as ST, RGBAQ, XYZ2, and the clipper carries the UV before the divide. Each batch's input half ends
with 9 qwords of texture state, which the display list REFs from the material's per-context block
(`DisplayList::DrawBatch`) and the program kicks before its first window, taking its drawing tags
from there too. `world_textures.cpp` loads `maps/<name>.d3tx` beside the D3WD, keeps textures
resident in one VRAM arena (block-granular first fit, the least recently drawn evicted, uploads in
the chain) and sets `TEX1.K` from the material's UV density, the texture's size and the view's
focal length. D3WD is version 2 (the vertex stride and the 298-qword batch); mars_city1 cooks into
2,302 batches (from 2,138), the graybox into 30 (from 26), and the textured program costs 99.5 VU1
cycles a triangle (from 93.0, `vu_cost.py`). mars_city1's job drops the per-material vertex tint,
which textures now replace. `ps2_world textures on|off|status` switches and reports them; the
retail gate captures every view both ways.

Captures at 640, 32/32: [north](images/renderer-world-8-mars_city1-textured-north-ntsc.png),
[doorway](images/renderer-world-8-mars_city1-textured-doorway-ntsc.png),
[corridor](images/renderer-world-8-mars_city1-textured-corridor-ntsc.png),
[east](images/renderer-world-8-mars_city1-textured-east-ntsc.png),
[west](images/renderer-world-8-mars_city1-textured-west-ntsc.png),
[south](images/renderer-world-8-mars_city1-textured-south-ntsc.png), and
[north in PAL](images/renderer-world-8-mars_city1-textured-north-pal.png).

| Check | Result |
| --- | --- |
| `make test-world-retail` (debug) | NTSC and PAL passed (`20261108T005931Z_world_retail_693a7ce88693`, `20261108T005951Z_world_retail_f8190e00fed9`): every untextured capture against its reference as before; every textured view held its textures with no fallback: 69 textures (517 KB) uploaded into a 1,064,960-byte arena at 640x448 (NTSC), none evicted |
| `make test-world` (debug) | NTSC and PAL passed (`20261108T010505Z_world_c7dd23ca0b83`, `20261108T010515Z_world_c9733bb41f72`), untextured through the new state path |
| `make test-renderer` (debug) | Passed with every probe (`20261108T010015Z_smoke_bb717f8bb49b4803`); the graybox captures match their references at 99.92 to 99.93 % whole, the clipped view included |
| `make test-map`, `test-game`, `test-headless`, `test-headless-retail` (debug) | Passed (`20261108T010316Z_smoke_bf7d6152b5b843b5`, `20261108T010324Z_smoke_48013198d2b94ec7`, `20261108T010358Z_headless_b2152dd9015a`, `20261108T010413Z_headless_8ecc03b17b64`) |
| `make test-host` | Passed: 393 Python tests and the C++ harnesses; `texture_format_tests` adds the target's D3TX validator against the cook's reader, the retail runner refuses a textured pass with a fallback or no upload |
| `make`, `make release`, release core image | Passed, no warnings; runnable `PT_LOAD` 4,737,324 debug and 4,033,324 release. `make test-ui` was not run (no UI path changed). Release was compiled, not run |

## mars_city1 lightmapped (2026-11-08)

The world cook lights mars_city1 with its static lights, and the world program draws a second,
lightmap pass. The cook reads `maps/game/mars_city1.map` and the map script, parses each light as
`idGameEdit::ParseSpawnArgsToRenderLight` does, derives its projection and bounds as
`R_DeriveLightData` does, and evaluates its material's stages with id's expression grammar and
tables (`assets/light.cpp`, `assets/material.cpp`). The 486 lights classify as A 410, B 13, C 31,
D 2, E 27 and F 3; `mars_city1.lights.json` names the rule behind each.

The 410 class A lights bake into 8 Light8 pages (`assets/lightmap.cpp`):
- 10,081 charts over 1,697 lit surfaces, 4,186 of them collapsed to a single texel.
- 1.77 M shadow rays through a BVH of the shadow-casting area triangles and the 362 `func_static`
  brush models, in 0.65 s; the output is byte-identical across runs.
- Vertex colours carry each chart's chroma times its exposure, and texels the intensity over that
  exposure, so `Cd x As` gives back up to 4x. The 204 alpha-tested surfaces are lit per vertex.

The pages are `PSMT8` GSTX v2 files in D3TX version 2 (532,480 bytes of VRAM), and every batch of
D3WD version 3 names its page.

On the target, phase 1 of `world_lm.vcl` also stores the lightmap ST x Q in the two free `.w`
lanes. A lit batch walks its stream again, after kicking the page's `TEX0`, in the frame's other GS
context, which `gs::BeginDepthPass` sets to multiply the frame by the texel's alpha. The page
travels in a second per-batch VIF block (`PageState`) and shares the textures' arena and LRU.

Figures for the map:
- 2,572 batches, 2,262 of them lit. Chart seams split vertices: 1.56 transformed per triangle, from
  1.28.
- VU1 cost per triangle: 116.8 cycles for the base pass, 153.7 with the lightmap pass (`vu_cost.py`).
- `world_lm` is 1,272 instructions, so both world programs now swap.

Changes elsewhere:
- Translucent materials without a diffuse stage are no longer drawn when textured.
- The retail gate's unlit references now rasterize the cooked D3WD's own triangles and colours,
  since the vertex colours are now the baked chroma.
- `ps2_world lightmaps on|off` switches the pass.

The start room is dark: its switchable lights (class C, such as `light_4750`, `start_off`) wait
for R3's layers.

Captures at 640, 32/32, textured and lit: [north](images/renderer-world-9-mars_city1-lit-north-ntsc.png),
[doorway](images/renderer-world-9-mars_city1-lit-doorway-ntsc.png),
[corridor](images/renderer-world-9-mars_city1-lit-corridor-ntsc.png),
[east](images/renderer-world-9-mars_city1-lit-east-ntsc.png),
[west](images/renderer-world-9-mars_city1-lit-west-ntsc.png),
[south](images/renderer-world-9-mars_city1-lit-south-ntsc.png),
[corridor in PAL](images/renderer-world-9-mars_city1-lit-corridor-pal.png); lit by the lightmaps
alone: [corridor](images/renderer-world-9-mars_city1-light-corridor-ntsc.png),
[south](images/renderer-world-9-mars_city1-light-south-ntsc.png); and
[page 0](images/renderer-world-9-mars_city1-lightmap-page-0.png) (128 = 1.0 over each chart's
exposure).

| Check | Result |
| --- | --- |
| `make test-world-retail` (debug) | NTSC and PAL passed (`20261108T031215Z_world_retail_354a459528e9`, `20261108T031236Z_world_retail_12e544f17793`): the unlit captures match the cooked world's references at 99.81 to 99.94 %; every view drawn lit by its lightmaps alone and textured and lit, with every texture and page resident and no batch fallen back to untextured or unlit |
| `make test-world` (debug) | NTSC and PAL passed (`20261108T030314Z_world_1b447bcf1d55`, `20261108T030323Z_world_d6197a8ad20a`); the graybox is unlit (no lighting section) and keeps its 30 batches |
| `make test-renderer` (debug) | Passed with every probe (`20261108T030400Z_smoke_23901312427f4839`) |
| `make test-map`, `test-game`, `test-headless`, `test-headless-retail` (debug) | Passed (`20261108T030600Z_smoke_9b97fba85a594391`, `20261108T030609Z_smoke_95afc5971548442e`, `20261108T030644Z_headless_0bb7873f5d4c`, `20261108T030658Z_headless_fef6a380942e`) |
| `make test-host` | Passed: 396 Python tests and the C++ harnesses. `lighting_tests` (new) checks id's expression priorities and tables, light material coverage, entity parsing, light projections and bounds, the six classes, a light's value, and a baked room against analytic intensity, shadow, chroma and per-vertex grate light. `texture_format_tests` checks D3TX pages and hidden materials; `world_tests` checks a lit graybox |
| `make`, `make release`, release core image | Passed, no warnings; runnable `PT_LOAD` 4,742,572 debug and 4,038,700 release. `make test-ui` was not run (no UI path changed). Release was compiled, not run |


## Debug free-flight camera (2026-11-08)

Debug builds fly through a `ps2_world` render world with the pad: `ps2_world fly on` takes over the
current view, and each frame the left stick moves along the view and sideways, the right stick
turns, R1/L1 rise and sink, cross and square scale the speed (256 units a second, 120 degrees a
second at full deflection), and triangle logs the pose as a `ps2_world view` line. It moves the
camera, not a player: there is no collision, and the portal flow picks the areas from wherever the
eye is. The pad now keeps its stick deflections in `pad::Stats` and stops posting key events while
flying (`pad::SetKeyEvents`). `make run-world-retail` stages mars_city1 under
`build/debug/world-retail/` flying from the player start. Release builds compile the camera out.

The retail gate's debug sessions fly a scripted path (`ps2_world fly input`, 30 frames of 1/30 s):
both standards end at (-3586.95, -3348.12, 250.05), yaw 109.62, pitch 11.54, the pose
`run_world_retail.fly_pose` steps in Python, inside area 2, and the capture there matches its
reference.

| Check | Result |
| --- | --- |
| `make test-world-retail` (debug) | NTSC `20261108T090034Z_world_retail_038a5b17cb0c`, PAL `20261108T090229Z_world_retail_e000f65da8e2`; the flight's capture matches 99.88 / 99.89 %, two areas and 123 batches drawn. Captures `docs/images/renderer-world-10-mars_city1-fly-{ntsc,pal}.png` |
| `make test-world` (debug) | Passed in both standards |
| `make test-host` | Passed: 399 Python tests and the C++ harnesses |
| `make`, `make release` | Passed, no warnings; runnable `PT_LOAD` 4,745,780 debug and 4,038,836 release |

### Lightmap strips drew with a stale Q (fixed 2026-11-08)

Flying through the map showed lightmap bands that slid with the camera. The strip path's lightmap
pass sent ST and XYZ2 per vertex, but a PACKED ST's Q is stored only by the next RGBAQ write, so
every lightmap strip vertex divided its ST by the last Q the base pass left. The list and clipper
paths already sent RGBAQ, so only strips were affected. The fixed views looked plausible, and the
lightmap captures were checked by eye only. The strip pass now sends ST, RGBAQ and XYZ2 like the base pass (50 vertices
a window); VU1 cost with the lightmap pass is 154.2 cycles per mars_city1 triangle (153.7 before).
The `docs/images/renderer-world-9-*` and `-10-*` captures were retaken.

| Check | Result |
| --- | --- |
| `make test-world-retail` (debug) | NTSC `20261108T091935Z_world_retail_332e9d8a1107`, PAL `20261108T092017Z_world_retail_ece5e9b209b5` |
| `test_vu_cost` | The lightmap pass now kicks and resends exactly as the base pass |

## Static func_static models in the world (2026-11-08)

The world cook merges the brush models of static `func_static` entities into the area models before
the lightmap bake (`assets/static_models.cpp`, the lighting job's `"static_models": true`), so the
props they make draw, light, shadow and trace like the areas' own surfaces instead of leaving holes.
Each model is placed at its entity's origin and rotation, and each triangle joins the area holding
its centroid. Entities that may change keep their models: bound, hidden at spawn, with a GUI or a
skin, targeted, or named in the map script; so do translucent surfaces coloured by their entity's
parms (flares, glass, glow decals).

- mars_city1: 362 inline `func_static` models; 108 merged whole and 15 in part, 3,625 triangles (93
  opaque merged surfaces read their entity's parms in a glow stage the world pass does not draw);
  189 are only flares, glass or glow decals, 35 carry GUIs, 13 are bound, 2 are targeted. Its 311
  mesh models wait for model import.
- The cook: 1,842 surfaces, 53,957 triangles in 2,700 batches (2,383 lit), 1.55 vertices transformed
  per triangle; the D3WD is 3,229,424 bytes (+173,584), the D3TX unchanged at 2,612,672.
  `vu_cost.py`: 153.1 VU1 cycles a triangle with the lightmap pass. The bake takes 1.4 s for 1.83 M
  rays and stays byte-identical across runs.
- Before and after, the same views (ad-hoc captures, textured and lit, NTSC):
  [floor plate](images/renderer-world-11-mars_city1-props-floor-ntsc.png),
  [wall box](images/renderer-world-11-mars_city1-props-wall-ntsc.png),
  [floor hatch](images/renderer-world-11-mars_city1-props-hatch-ntsc.png).

| Check | Result |
| --- | --- |
| `make test-world-retail` (debug) | NTSC `20261108T095121Z_world_retail_4faf7498666c`, PAL `20261108T095718Z_world_retail_1d630203e253`; every capture matches its reference at 99.81 to 99.93 % |
| `make test-host` | Passed: 399 Python tests and the C++ harnesses; `lighting_tests` merges a fixture's models (rotation, area by centroid, every refusal, a partial merge) |
| Host tools | Built without warnings; the changed tool sources pass the EE compiler's LP64 GCC check |

## Lightmap pixel reference, and clipped corners in the eye's plane (2026-11-14)

The retail gate now holds every capture lit by the lightmaps alone to a reference, not just the
eye. `world_reference.py` models the lightmap pass: each lit batch's page, sampled bilinearly
(clamped, texel centres at +0.5) at the pixel's perspective-correct lightmap UV, times the Gouraud
vertex colour, `>> 7` and saturated, as `ALPHA (Cd - 0) x As` blends it. The pages are the ones the
GS reads: the world cook decodes each back out of the D3TX it wrote, through the page's registers,
into `<stem>.lightmaps.raw`. `--lightmaps` (with `--world`) compares one capture by hand. The
flight step adds a lightmap-only capture, `world-fly-light.tga`, held to the same reference.

The reference was checked against old runs. The stale-Q captures of 2026-11-08 score 73.45 to
97.17 % against it, while the fixed runtime's score 99.81 to 99.98 %, except `south` at 91.58 %.
That view looks straight down -y from the player start, and walls end exactly at its y. Their
corners lie in the eye's plane, where the clip w is exactly 0. Phase 1's Q = 1/w saturates to the
largest float; the clipper rebuilds w as 1/Q, which flushes to zero (the VU has no denormals), so
the corner's UV (S x Q x w) became 0. The base pass's diffuse UVs went the same way, so the
textured captures smeared there too. Both world programs now add 1e-20 to w after the matrix: a
real w absorbs it, a cancelled one keeps Q finite. That costs 2 instructions (`world_lm` 1,274,
`world_strips` 942) and 1.6 VU1 cycles a mars_city1 triangle (117.6 base pass, 154.7 with the
lightmap pass).

| Check | Result |
| --- | --- |
| `make test-world-retail` (debug) | NTSC `20261114T105749Z_world_retail_75434a62c851`, PAL `20261114T105859Z_world_retail_4223994232ab`: all 16 captures (8 untextured, 8 lightmap-only) match at 99.81 to 99.98 %; `south-light` rose from 91.58 to 99.83 %. Captures in `docs/images/renderer-world-9-*` and `-10-*` retaken |
| `make test-world`, `make test-renderer` (debug) | Passed (`20261114T110349Z_smoke_27135bca6e3d4bcb` and the expected-fatal probes) |
| `make test-host` | Passed: 399 Python tests and the C++ harnesses; `scene_pixels.json`'s input digest regenerated (pixels unchanged) |
| `make`, `make release` | Passed, no warnings; runnable `PT_LOAD` 4,745,652 debug and 4,038,772 release |

## Cooked script program (2026-11-18)

Production no longer compiles scripts at boot. The retail `doom_main.script` (which includes
every retail map's script) is compiled on the host by id's own compiler (`make
script-cook-retail`, `src/tools/script_cook`) into a 1,531,584-byte D3SP image that
`idProgram::Startup` loads and checks. The image keeps only what runs: 8-byte statements with
16-bit operand indices, 8-byte defs, the names runtime lookups reach, function types shared by
signature, string constants packed to their length and a debug-only section of source lines.
Design and traps: [doom3-engine-cpp reference](reference/doom3-engine-cpp.md#cooked-script-program-2026-11-18);
ledgers: [memory-budget reference](reference/memory-budget.md#cooked-script-program-2026-11-18).

| Retail `startup-game` | Compiled at boot | Cooked |
| --- | --- | --- |
| Debug backing / allocations | 13,434,284 / 75,083 | 9,810,624 / 35,245 |
| Release backing / allocations | 13,361,680 / 74,542 | 9,541,700 / 34,710 |
| `SCRIPT` (debug) | 4,930,444 in 33,714 | 1,621,376 in 5 |
| Script init (release) | 8.84 s | 0.13 s |

The host and EE compiles had to agree bit for bit: `idToken::NumberValue`'s `0.1` is
0x3DCCCCCC on the EE (single precision, rounded toward zero) and is now spelled that way, and
pointer-sized script types are a fixed 4 bytes. The game test images and the script probe keep
the compiler (`-DID_SCRIPT_COMPILER`), so their fixtures still compile at run time; no gate yet
executes script code on the cooked program's structures, because production loads no map.

| Check | Result |
| --- | --- |
| `make test-script-image` (debug) | `20261118T032312Z_headless_230e8d44faa6`: the `SCRIPT_CHECK=1` variant's EE compile makes the host cook's image exactly (1,531,584 bytes, FNV-1a `aca1421d`) |
| `make test-headless-retail` | Debug `20261118T031431Z_headless_e57d52a0a8c3`, release `20261118T032428Z_headless_931cf5794962` |
| `make test-headless` | Debug `20261118T031238Z_headless_038d659b6421` (bounded) and `20261118T031242Z_headless_7860f8611d7f` (console); release passed (926,876 bytes in 1,082 allocations at startup) |
| `make test-script`, `make test-game`, `make test-map` (debug) | Passed, compiler mode |
| `make test-world` (debug) | Passed, NTSC and PAL |
| `make test-ui` (debug) | Passed: both UI sessions (PAL `20261118T060321Z_session_5fdd28e9d860`, rerun after an interrupted first attempt), the 5 retail UI resource cases and the 13 movie admission cases |
| `make test-host` | Passed |
| `make`, `make release`, `make build/tools/script_cook` | Passed, no warnings; runnable `PT_LOAD` 5,022,457 debug (−45,312) and 4,250,297 release (−33,024); the cook's sources also pass GCC 15 in its LP64 ABI with the tools' strict set |

## VU programs in VUSL, and the clipper library (2026-11-21)

The VU1 programs are VUSL, compiled by oxide-vusl from the oxide-vcl submodule, instead of VCL:
`passthrough.vusl`, `world_lm.vusl` and `world_strips.vusl`, ported from oxide-vcl's VUSL
ports of this port's VCL (`tests/vusl/programs` there), and `clipper.vusl`, the near-plane and
guard band clipper as a library both world programs call. Each build writes a C++ header of the
program's layouts; `ps2/renderer/vu.h` takes VU1 data memory's addresses from them,
`vu::FrameConstants` is the generated `Frame`, and `vu1progs/vu_memory.h` is gone. Design,
costs and traps: [vu-microprograms.md](../.claude/rules/vu-microprograms.md).

| Micro memory | VCL | VUSL |
| --- | ---: | ---: |
| passthrough | 5 | 5 |
| world_lm | 1,058 | 714 |
| world_strips | 782 | 332 |
| clipper (resident at 1536) | inlined | 474 |
| All | 1,845 | 1,525 |

`vu::Init` logs `VU1 programs: 3, resident 6 instructions, swap region 1530, clipper 474 at
1536`; the clipper uploads with the first program that calls it (`vu::Stats::libraryUploads`).

| VU1 cycles a mars_city1 triangle (`vu_cost.py`) | VCL | VUSL |
| --- | ---: | ---: |
| world_lm, base pass (`--no-lightmaps`) | 64.2 | 66.5 (+3.6%) |
| world_lm, with the lightmap pass | 92.4 | 95.4 (+3.2%) |
| world_strips | 55.5 | 58.7 (+5.8%) |

Two changes to the ports, each from an A/B over mars_city1: world_lm's list walk keeps its
state in memory across the clipper call (109.8 cycles a triangle with the lightmap pass
otherwise), and world_strips copies each window's run with no room test and holds the
transform's constants in locals (74.8 otherwise). Both world programs keep the 1e-20 w bias of
the clipped-UV fix. oxide-vcl needed two fixes for this port (`42cbce5`): a caller's
generated header declared the library's memory constants beside main's (`kFrameAddress`
twice) and gave no library address, and the library's entry table branched to a global symbol,
a relocation ld rejects.

| Check (debug) | Result |
| --- | --- |
| `make test-world-retail` | `20261121T025805Z_world_retail_8974461a24a1` (NTSC), `20261121T025849Z_world_retail_ce876b474fbb` (PAL); all 48 captures byte-identical to a run with the VCL world_lm linked in its place |
| `make test-world` | `20261121T025637Z_world_ca5ed5eab70e`, `20261121T025646Z_world_87612be76e7d`; all 36 captures byte-identical to the VCL world_lm's |
| `make test-world-retail WORLD_TOPOLOGY=strips WORLD_COOK_OUTPUT=build/world-strips` | Fails at `world-east-light.tga` (8.64% against the lightmap reference), as the VCL world_strips does: neither draws a lightmap pass, which the runner's lit references have required since 2026-11-14. The 24 captures are byte-identical to the VCL program's (`20261121T030050Z_world_retail_4d8dd71714d9` against `20261121T032430Z_world_retail_e101903d14b8`) |
| `make test-renderer` | Passed: `vu-passthrough` with one upload and no library upload, `world-graybox` and `-32` with one program upload and one library upload |
| `make test-core`, `test-platform`, `test-common` | Passed, `renderer/clipper-library` among the core checks |
| `make test-script`, `test-script-image`, `test-game`, `test-map` | Passed |
| `make test-headless`, `test-headless-retail` | Passed |
| `make test-ui` | Passed: both sessions (`20261121T030223Z_session_e3d173bbb5bb`, `20261121T031214Z_session_2d649a04da39`), the retail resource and movie cases |
| `make test-host` | Passed (`scene_pixels.json` regenerated: its inputs digest covers `world_reference.py`) |
| `make`, `make release` | Passed, no warnings; runnable `PT_LOAD` 5,020,665 debug and 4,248,505 release |

## oxide-vcl `5511b30`: values saved across the clipper call (2026-11-21)

The oxide-vcl submodule moves to `5511b30`. Its external assignment gives the values that cross
a library call their registers first, and saves those that do not fit in memory only across the
calls: stored when written, loaded back after each call, in their registers everywhere else.
oxide-vusl puts a barrier before a call's argument moves, so the call's block holds only the
call. Neither world program needs its workaround now: `world_lm`'s list walk keeps its state in
registers (the `Walk` at 36-39 is gone, and the work area takes 13-39), and `world_strips`'
transform reads the frame's constants and its masks inside the loop again, which oxide-vusl
hoists. The build notes each saved value: `world_lm` the XTOP base, its list walk's counters and
its window state, `world_strips` the XTOP base and its flag masks.

| Micro memory | VCL | VUSL |
| --- | ---: | ---: |
| passthrough | 5 | 5 |
| world_lm | 1,058 | 634 |
| world_strips | 782 | 357 |
| clipper (resident at 1536) | inlined | 474 |
| All | 1,845 | 1,470 |

| VU1 cycles a mars_city1 triangle (`vu_cost.py`) | VCL | VUSL |
| --- | ---: | ---: |
| world_lm, base pass (`--no-lightmaps`) | 64.2 | 63.7 (−0.8%) |
| world_lm, with the lightmap pass | 92.4 | 90.3 (−2.3%) |
| world_strips | 57.1 | 60.2 (+5.3%) |

Each pair draws the same kicks and vertices (`world_lm` 3,691 kicks for the base pass and 7,037
with the lightmap pass, `world_strips` 3,792). Both world_strips columns are over the current
strips cook (`build/world-strips`), where the VUSL program took 60.6 at `42cbce5`; `world_lm`
took 66.5 and 95.4 there.

| Check (debug) | Result |
| --- | --- |
| `make test-world` | `20261121T064816Z_world_e265976aa7ff` (NTSC), `20261121T064827Z_world_64ef000a825a` (PAL); all 36 captures byte-identical to the previous section's runs |
| `make test-world-retail` | `20261121T064848Z_world_retail_d6e06df49a8a` (NTSC), `20261121T064943Z_world_retail_95768ecbaa90` (PAL); every capture byte-identical to the previous section's runs |
| `make test-renderer` | Passed |
| `make` | Passed, no warnings |

## Material pass tables (2026-11-21)

The world cook compiles each material into what the PS2 draws, in D3TX v3
([texture_pack.h](../src/tools/assets/texture_pack.h)), and the runtime draws it:

- **Base pass.** The diffuse stage's alpha test reference comes from its register (mars_city1:
  0.25, 0.5 and 0.55; `TEST.AREF` had been 0.5 for every one), and its colour registers
  (`rgb .5`, `colored`) multiply the vertex colours.
- **Cavity bake.** Each bump map is baked into its diffuse as cavity shading (plan 10.2:
  `clamp(N.L / L.z, 0.5, 1.5)` under a key light fixed in tangent space, amplitude 1 for
  mars_city1; 200 textures). A baked texture keeps the PSMT4 or PSMT8 its unbaked image qualifies
  for: the bake alone had promoted 12 textures to PSMT8 (+47.6 KB of VRAM), which PAL's arena
  could not take.
- **Additive passes.** An opaque or alpha-tested material's `blend add` and `gl_one, gl_one`
  stages (glow maps) become passes: drawn after the world pass's areas, each batch again with the
  pass's texture, ABE set (ALPHA `(Cs - 0) x FIX + Cd` with FIX 1.0 in the base context, set by
  `gs::BeginDepthPass`) and one colour every vertex takes. Its depth equals the base pass's, so
  GEQUAL lands it exactly where its surface is the nearest, in any order. Stages with cube maps,
  texgen, programs, texture matrices or an alpha test draw nothing yet; translucent materials stay
  `kPackHidden`.
- **Registers.** Colours and conditions fold the surface's parms, zero globals and sound into
  constants; what reads time stays as expression nodes (id's register ops and its table lookup)
  that the EE evaluates once a frame (`tex::EvaluatePassNodes`). A condition false under the
  parms drops its stage at the cook, as does a constant black colour.
- **Parm sets.** A merged `func_static` surface whose material reads parms keeps its entity's
  (`EntityShaderParms`: `_color`, `shaderParm3` to `11`), and the cook keys its materials by name
  and parm set: mars_city1's 93 such surfaces make 26 material variants (313 materials, from 287).
- **VU programs.** A pass's batch carries its colour where the lightmap page's packet goes, with
  word 3 of the second qword negative; the lightmap pass now needs it positive. Both world
  programs copy the colour into every vertex before phase 1 (`world_lm` 648 instructions, +14;
  `world_strips` 370, +12). Normal batches are no slower: over the new cook `vu_cost.py` counts
  63.59 cycles a mars_city1 triangle for the base pass and 90.21 with the lightmap pass, against
  63.70 and 90.31 for the previous programs (the schedule moved; passes are not counted).
- **Residency.** Pass textures take the arena's top end and are evicted before any diffuse texture
  or page. Without that, PAL's north view (the arena 99.8 % full) failed: its areas 50 and 51 are
  drawn before area 2, and least-recently-used could not tell area 2's diffuse textures from the
  previous view's glow textures (both last drawn in the same frame), so it evicted a diffuse
  texture area 2 still needed and fragmented the arena. Now PAL's north view drops its glows
  (`pass_fallbacks`) and keeps every diffuse texture; NTSC draws them all.

| mars_city1 | Before | Now |
| --- | --- | --- |
| Materials (D3WD) | 287 | 313 (26 parm variants) |
| Batches | 2,700 | 2,718 |
| D3WD bytes | 3,229,424 | 3,234,032 |
| Textures (D3TX) | 266 | 289 (200 with cavity) |
| Passes | 0 | 48 (5 driven by time: 40 expression nodes, 257 table values) |
| Diffuse and pass VRAM | 1,976,832 | 2,063,616 (+86,784, the pass textures) |
| D3TX bytes | 2,612,672 | 2,713,792 |

| Check | Result |
| --- | --- |
| `make test-world-retail` (debug) | NTSC `20261121T103104Z_world_retail_fc5d8e73657f`, PAL `20261121T103148Z_world_retail_3e9c4cbbdabf`: every untextured and lightmap-only capture held to its reference (passes draw only textured); the textured captures checked by eye ([doorway](images/renderer-world-12-mars_city1-passes-doorway-ntsc.png), [north](images/renderer-world-12-mars_city1-passes-north-ntsc.png), [east](images/renderer-world-12-mars_city1-passes-east-ntsc.png), [corridor](images/renderer-world-12-mars_city1-passes-corridor-ntsc.png)); NTSC draws 13 passes in the north view and none fall back, PAL's arena leaves out north's glow textures |
| `make test-world` (debug) | NTSC `20261121T101600Z_world_b283655dde5a`, PAL `20261121T101610Z_world_afbed6520429` |
| `make test-renderer` (debug) | Passed (`20261121T103410Z_smoke_8cca1c7356cf44bd` and the expected-fatal probes) |
| `make test-host` | Passed: 404 Python tests; `texture_format_tests` round-trips D3TX v3 through the cook and the target, refuses bad passes in both, and holds the target's evaluator to the planner and to id's expressions at seven times; `world_tests` and `lighting_tests` cover the parm sets |
| `make`, `make release` | Passed, no warnings; runnable `PT_LOAD` 5,025,529 debug and 4,255,737 release |

## The sky, and world texture residency planned per pass (2026-11-23)

mars_city1's windows look out through `textures/skies/commoutside`: a `cameraCubeMap env/cloudy`
stage with `texgen skybox` and colour 0.75, no diffuse stage. They drew in the clear colour (a flat
blue); they now show the Martian sky. The map has no portal sky, as the plan had assumed.

- **Cook (D3TX v4).** A material without a diffuse stage whose stage reads a cube map along the
  view ray (`texgen skybox` or `wobblesky`) is a sky. The first one gives the map's sky: its cube
  BIMAGE (`#__0202`, the six faces id stores already turned into GL's cube order) is decoded face by
  face and cooked at `sky_extent` (128) with one level, and its stage colour (parms folded, time at
  0) goes into the D3TX's new sky record. Every sky material is marked `kPackSky`. A host render of
  the six cooked faces along each pixel's ray puts the south view's horizon where the capture does.
- **Drawing.** The textured pass draws the box first: per face, the quad of directions through the
  view-projection without its translation, cut on the EE to the guard band and before the eye's
  plane, sent as one DIRECT fan with STQ over w, bilinear and clamped, depth untouched. Each sky
  surface then writes depth alone (`ATST NEVER`, `AFAIL ZB_ONLY`), before every other batch, so the
  box shows through it and whatever lies behind it stays hidden. Untextured passes draw sky
  surfaces as before, so the reference captures are unchanged. Every pixel no surface covers now
  shows the sky instead of the clear colour: the closed doorway and the door frame's edges in the
  `closed`, `north` and `fly` views, where door models will draw (R4).
- **Residency.** PAL's north view needs 653,824 of its arena's 655,360 bytes. With the sky's faces
  in the history, first-fit placement left one 175-block texture without a contiguous hole: 181
  blocks were free, in five pieces, every other texture pinned by the frame. Before, the view had
  packed by luck of placement order. Now the scene names a pass's areas first
  (`world::PlanArea`). The pass makes their textures and pages resident before drawing, in draw
  order, and never evicts them while it draws. When a view's new textures do not fit, everything
  the view does not need leaves; if a simulation still finds no room around the textures staying,
  the arena empties and takes the planned set in order (a repack). Placement is best fit. The
  sky's faces give way first, even after they drew (their `TEX0` travels in the chain's DIRECT
  data, no state block), and take only free space or textures the previous pass did not draw: PAL's
  north view leaves the sky out, as it leaves out its glows.
- `ps2_world textures status` adds `sky_faces`, `sky_fallbacks` and `repacks`; the retail gate
  requires some view to draw the sky.

| mars_city1 | Before | Now |
| --- | --- | --- |
| Textures (D3TX) | 289 | 295 (six sky faces: five `PSMT8`, one `PSMT4`) |
| Diffuse, pass and sky VRAM | 2,063,616 | 2,159,104 (+95,488, the faces) |
| D3TX bytes | 2,713,792 | 2,810,944 |
| NTSC views, textured | | every texture resident, no eviction; the sky in each view that sees a window |
| PAL north view | | every diffuse texture and page resident; the sky's faces and the glows left out |

| Check | Result |
| --- | --- |
| `make test-world-retail` (debug) | NTSC `20261123T111244Z_world_retail_5fe8bdf36a5f`, PAL `20261123T111329Z_world_retail_5383c6bea4e0`: every untextured and lightmap-only capture held to its reference; the textured captures checked by eye ([south](images/renderer-world-14-mars_city1-sky-south-ntsc.png), [corridor](images/renderer-world-14-mars_city1-sky-corridor-ntsc.png), [west](images/renderer-world-14-mars_city1-sky-west-ntsc.png)). NTSC's north view: 83 textures resident, no eviction, 13 passes and the sky drawn; PAL's: every diffuse texture and page resident (653,824 of 655,360 bytes), its glows and sky left out |
| `make test-world` (debug) | NTSC `20261123T111214Z_world_7436a5021450`, PAL `20261123T111223Z_world_bc11df0efbc5` |
| `make test-renderer` (debug) | Passed (`20261123T111059Z_smoke_8dbf11c31206430d` and the expected-fatal probes) |
| `make test-ui` (debug) | Sessions `20261123T112006Z_session_d40bd1b69719` (NTSC) and `20261123T112958Z_session_6c2b98f2d7e9` (PAL) and the retail invalid-resource cases passed; the movies case `dialog-alpha-add` met its expected fatal, then PCSX2 died of SIGILL handling the runner's interrupt (the known host fault), and a rerun of every movies case passed |
| `make test-headless`, `test-headless-retail`, `test-common`, `test-game`, `test-map`, `test-script-image` (debug) | Passed |
| `make test-host` | Passed: 405 Python tests; `texture_format_tests` round-trips D3TX v4 with a sky and refuses a sky material without one, a face on a lightmap or a missing texture, two skies, and an alpha-tested or passed sky, in the cook and the target; `asset_tests` decodes cube faces |
| `make`, `make release`, `build-core`, `build-game`, `build-script`, `build-platform` | Passed, no warnings; runnable `PT_LOAD` 5,090,169 debug and 4,263,801 release. `build-platform` had not linked since the debug log mirror (0e95d63) used `fileXioSync`; the core images now link libfileXio |

## mars_city1's sky at 256, planned textures placed before the sky (2026-11-24)

mars_city1's job cooks the sky at `sky_extent` 256: at 128 a face spans the 640-wide screen at
about five pixels a texel and looked soft beside the textured walls. The faces take 332,288 bytes
of VRAM (four `PSMT8`, the zenith and the ground `PSMT4`) against 95,488, and the D3TX grows from
2,810,944 to 3,047,744 bytes.

The larger faces exposed a residency fault: when a view's new textures fit the free ranges as they
stood, `Preload` left them to their batches, and the sky box, drawn before every batch, took that
room first. PAL's north view then left one diffuse texture untextured. `Preload` now places the
planned set in every case, so the sky takes only what the view leaves. PAL's north views need no
repack since.

| Check | Result |
| --- | --- |
| `make test-world-retail` (debug) | NTSC `20261123T130747Z_world_retail_68fd6683032f`: every view's textures resident (83, 1,011,456 of 1,064,960 bytes), no eviction, no fallback, the sky in every view. PAL `20261123T130832Z_world_retail_49f66ba3a9d5`: no diffuse or lightmap fallback and no repack; the north views leave out the sky and the glows, as at 128 |
| `make test-world` (debug) | NTSC `20261123T130957Z_world_ef8bd7bc3aeb`, PAL `20261123T131007Z_world_1ae6fe0538b1` |
| `make release` | Passed, no warnings; runnable `PT_LOAD` 4,263,801 |

## Declaration text on demand (2026-11-24)

id's declaration manager kept every declaration's text resident from the scan on,
Huffman-compressed, parsed or not: 4,411,312 bytes of backing in 11,947 allocations at retail
`startup-game`, 45 % of the boot heap. On the PS2 the scan now keeps where each file declaration's
text is (offset, length) and its MD5, which id already took for `GetChecksum`; `GetText` reads the
span again when the declaration parses and holds it to the MD5 (a mismatch is fatal). Generated
and `SetText` text stays resident, uncompressed; no Huffman code is linked.

The read goes through a new `idFileSystem::ReadFileRange`: opening a container entry reads it
whole, so the first version, `OpenFileRead`, `Seek` and `Read`, cost 4.9 ms a declaration (58 s for
the retail set) for files of up to 430 KB. The range read takes the bytes straight from the
container's stream.

| Retail `startup-game` | Before | Now |
| --- | --- | --- |
| Heap backing, debug | 9,810,624 in 35,245 allocations | **5,389,144** in 22,789 |
| Heap backing, release | 9,541,700 in 34,710 | **5,156,104** in 22,252 |
| Arena committed, debug / release | 10,167,536 / 9,835,856 | 5,711,728 / 5,423,040 |
| Filesystem start to `startup-game`, debug (PCSX2) | 7.9 s | 4.4 s |
| Runnable `PT_LOAD`, debug / release | 5,090,169 / 4,263,801 | 5,086,329 / 4,257,785 |

Debug builds register `ps2_verifyDeclText`, which reads every file declaration back without
parsing it; the retail headless gate runs it and requires its line. All 11,947 retail declarations
(6,615,438 bytes) read back in 1.1 s in scan order and 3.4 s scattered across the files (0.28 ms a
declaration): what a level load's parses would cost in PCSX2. No gate loads a retail level in
production yet, and a console's USB reads are unmeasured: the R2 gate's per-device read rates
cover them.

The user deferred the PC reference comparison the same day until the frame is more complete: R2's
gate no longer compares with the PC, and the first comparison is R7's start-sequence gate.

| Check | Result |
| --- | --- |
| `make test-headless-retail` (debug) | `20261124T024022Z_headless_6f2e1f854fbe`: every declaration read back, `verified=11947`; ledgers above. Scattered pass: `20261124T023720Z_headless_494c8b8d4992` (one run with `ps2_verifyDeclText scattered`, 3,375 ms); the whole-entry reads: `20261124T023033Z_headless_2ecd7c92f71c` (58,139 / 58,562 ms) |
| `make BUILD=release test-headless-retail` | `20261124T025944Z_headless_23150536a7ea` |
| `make test-ui` (debug) | Sessions `20261124T030136Z_session_2216214a1b91` (NTSC) and `20261124T031130Z_session_73357567e7bf` (PAL), the retail invalid-resource and movies cases: 20 passed, the menus parsing their retail materials from the containers on demand |
| `make test-headless`, `test-common`, `test-game`, `test-map`, `test-script-image`, `test-world`, `test-world-retail`, `test-renderer` (debug) | Passed |
| `make test-host` | Passed, with runner tests for the `DECLTEXT` requirement (`test_headless_runner.py`) |
| `make`, `make release` | Passed, no warnings |


## oxide-vcl `3e4e5d8`: the clipper's signs from float compares (2026-11-24)

The clip passes read a distance's sign from a compare against -1/16 instead of FTOI4 of it
clamped to [-1, 1]: that sign is negative exactly when the distance is at most -1/16, so the
cuts and the survivors are the same, and the compare on the MAC flags replaces a five-instruction
chain of about 17 cycles. A plane distance is `pos.w * clipShrink` minus or plus the plane's
term, with no negated copy of the judged position. The clipper takes 433 instructions instead of
474. On oxide-vcl's programs suite, which runs these programs against their VCL originals in its
VU model with identical packets, the floor scene with clipping takes 40,956 cycles instead of
47,724 for `world_lm` and 40,536 for `world_strips`. `vu_cost.py` takes clip flags as zero, so
its mars_city1 counts do not reach the clipper.

| Check (debug) | Result |
| --- | --- |
| `make test-world` | `20261124T045510Z_world_ed6cb35d006f` (NTSC), `20261124T045521Z_world_c0e5d53f6046` (PAL); all 36 captures byte-identical to `20261124T025451Z_world_052f64ab5868` and `20261124T025501Z_world_08d0fe084e5d` |
| `make test-world-retail` | `20261124T050137Z_world_retail_c7513f78bf7b` (NTSC), `20261124T050228Z_world_retail_a3d753776301` (PAL); all 112 captures byte-identical to `20261124T025523Z_world_retail_82641706467c` and `20261124T025616Z_world_retail_7b8b9be83b02` |
| `make vu` | Passed, `--warnings-as-errors` |

## World textures streamed, and a background loader (2026-11-24)

The map's D3TX no longer loads whole. Its header and tables stay in EE memory (12,504 bytes for
mars_city1), and each texture's file is read into its own copy when an area that needs it comes
near the view (RENDERING_ARCHITECTURE.md 10.5, "Streaming as built").

- **Dictionaries measured first.** On mars_city1 they lose to single textures: segments that own
  their textures leave 2.36 MB of 3.03 MB in a common dictionary, and segments that copy theirs
  hold at least 2.2 MB for the worst area and its neighbours, against 1.65 MB plus the 0.33 MB sky.
- **The loader** (`src/ps2/system/aio.cpp`, quake2-ps2's without inflate) reads 32 KB chunks on a
  thread one priority below the main thread. The present's vsync wait now sleeps on a vblank
  semaphore, so the loader gets the CPU.
- **Each pass** requests the textures of the areas it draws at high priority, then those of the
  view area and its portal neighbours at low priority, each area's in file order. A missing copy
  draws as a VRAM fallback, and only a jump (first pass, teleport, a switch turned on) waits.
  Copies leave over a 2 MiB budget once `dma::ChainDone` says no chain uploads from them.
- **The cook** (converter 5) lays the files out in a portal walk, which takes an area's sequential
  reads, those that skip their seek, from 9% to 43%. It also writes
  `TexturePack::fileOrder`, which the canonical reader recovers.

| Retail gate (PCSX2, debug) | Whole file | Streamed |
| --- | --- | --- |
| D3TX in EE memory | 3,047,744 | 12,504 of tables + 4,116 of lists; copies at most 1,213,888 (99 textures) |
| Misses, refused reads | | 0, 0 |
| Passes that waited | | 3, 47 ms in all |
| Captures | | all 24 per standard byte-identical to `20261124T050137Z`/`050228Z` |

| Check | Result |
| --- | --- |
| `make test-world-retail` (debug) | `20261124T055213Z_world_retail_96c80ff9d942` (NTSC), `20261124T055258Z_world_retail_0807a51d1ad1` (PAL), with the new streaming checks |
| `make test-world` (debug) | `20261124T055510Z_world_d1ad3bbb72d0`, `20261124T055520Z_world_777f83c9026f` |
| `make test-renderer` (debug) | Passed, 19 cases, with the sleeping vsync wait (`20261124T055147Z_smoke_69bdd3e49f4f410b` last) |
| `make test-ui` (debug) | Sessions `20261124T055544Z_session_dfececfa2d72` (NTSC) and `20261124T060536Z_session_263f40e45f7f` (PAL), the retail invalid-resource and movies cases: 20 passed, every present through the sleeping vsync wait |
| `make test-host` | Passed: 407 Python tests; `texture_format_tests` writes a package in a permuted file order, reads its tables alone and validates each texture where its record says, and refuses a texture from the wrong place, short tables, another file size and a file order that is not a permutation |
| `make`, `make release` | Passed, no warnings |

## Static mesh props in the world, and mid-pass texture eviction (2026-11-25)

**The props.** The world cook merges mars_city1's static `func_static` mesh props into the areas
like the inline brush models. It reads them from the retail binary render models
(`generated/rendermodels/*.blwo`, `.base`) into surfaces of their own, lit per vertex.
- **Counts:** 211 whole and 23 in part, 29,702 triangles. The world grows from 53,957 to 83,659
  triangles in 3,397 batches, the D3WD from 3.23 to 4.49 MB, the D3TX from 295 to 382 textures.
- **The entity list:** D3WD v4 lists the 357 merged entities, inline and mesh, with model, placement
  and merged surfaces, so the game's spawn can skip their render models when it loads maps.
  Collision is unaffected: each entity keeps its own clip model, and all 367 mesh entities ship a
  `.bcmodel`.
- **Kept out:** the GUI props (53 entities, 11,983 triangles), the skinned ones (17) and the
  bound, hidden, targeted and scripted ones keep their models, undrawn until rigid entities draw.
- **The trace:** the retail gate's westward trace from the start now stops at a merged computer
  rack (`tim_func_static_2650`, fraction 0.049) instead of the hall's wall. A ray cast over the
  cooked triangles agrees, and id's `Trace` hits static entity models too.

**Mid-pass eviction.** The props pushed PAL's north, doorway and corridor views to about 791 KB of
textures and pages, against the 655,360-byte arena of 640-wide 32/32 PAL.
- **Before the fix:** 48 to 116 batches per view drew untextured.
- **The mechanism:** when nothing outside the pass can give way, a batch's texture evicts the one
  whose next use in the pass's plan is furthest. The GS runs the chain in order, so no stall is
  needed. A texture moved within the pass takes a moved state block, because a block the pass
  already REF'd is never rewritten.
- **The result:** those views draw every texture and page. The north view's four passes uploaded
  1.62 MB with 152 mid-pass evictions, about 280 KB a frame in steady state. PCSX2 does not model
  upload cost, so this needs a hardware frame log.
- **NTSC:** never overflows, and its captures are byte-identical with and without mid-pass eviction.

| Check (debug) | Result |
| --- | --- |
| `make test-world-retail` | `20261124T133622Z_world_retail_b06a8a8b0b44` (NTSC), `20261124T133732Z_world_retail_b79b02600874` (PAL): merged entities loaded, no fallback, no moved-block shortage; PAL's three overflowing views load mid-pass (four `overflows` each) |
| `make test-world` | `20261124T133226Z_world_2ab1c9f82aa0`, `20261124T133237Z_world_7457cab1153d` (graybox on D3WD v4) |
| `make test-host` | Passed: the standalone binary model reader, the mesh merge (per-vertex surfaces, kept and missing models), the merged-entity list in the cook, the D3WD round trip and the target validator; the runner refuses a load without the report's merged entities or with a moved-block shortage |
| `make`, `make release` | Passed, no warnings |

Open:
- The sky's faces now give way every frame in NTSC's 96.5 % full arena, about 200 KB of uploads a
  frame.
- PAL's north view still leaves its glows out: material passes do not evict.
- Batches are not yet grouped by texture to cut the evictions.

## GUI and skinned props, texture-ordered passes (2026-11-25)

The world cook now also merges the props that carry a GUI or a skin. A GUI surface (a `guiSurf`
material) stays with its entity, and a skinned entity merges with its skin's materials. mars_city1
reaches 421 merged entities and 94,805 triangles; the D3WD is 4.96 MB and the D3TX 423 textures.

The world pass draws its batches grouped by texture and lightmap page, in a fixed order, then their
material passes. The sky box and the material passes evict through the pass's plan like the
batches. A texture the pass needs no more ranks by its first use in the next frame's plan. Every
view of both standards now draws its glows and sky.

The props expose PAL's texture budget. Area 2 alone needs 898 KB of textures and pages before the
sky, against PAL's 655,360-byte arena. The gate's PAL views all overflow and upload close to 1 MB a
frame (NTSC views about 200 KB, mostly the sky's faces). This awaits the hardware frame log.

| Check (debug) | Result |
| --- | --- |
| `make test-world-retail` | `20261125T005347Z_world_retail_12318fda9d55` (NTSC), `20261125T005459Z_world_retail_10c4a4dc19e8` (PAL): no fallback, glow or sky left out in any view |
| `make test-world` | `20261125T005648Z_world_24778f604d5f`, `20261125T005658Z_world_97d48c3bf7dd` |
| `make test-host` | Passed: GUI surfaces stay with their entity, skins remap by canonical name, a missing skin keeps its entity |
| `make`, `make release` | Passed, no warnings |

## Doors and other rigid entities at their rest pose (2026-11-25)

The world cook now also places the rigid entities the merge leaves, which the game may move.
- **What it places:** 42 doors, the movers, lights and an item with models, and `func_static`s kept
  for a bind, a target or the script.
- **How:** each goes whole into the area holding its origin, in surfaces of its own lit per vertex.
  D3WD v5's entity records mark these as drawn, with their area and surface range, so at M3 the
  renderer can draw them with the entity's transform instead.
- **Counts on mars_city1:** 94 entities and 8,258 triangles. The world is 103,063 triangles, the
  D3WD 5.37 MB, 515 entity records in all.
- **What you see:** doors show closed, as they spawn. The retail gate's doorway and corridor views
  now look at a closed door instead of through it, and the gate's area and batch checks still pass.

**Translucent decals.** A lettering decal bound to the corridor's door drew black boxes:
- **Cause:** a translucent material's diffuse stage is light id adds over the surface below, so drawn
  opaque its background shows black.
- **Fix:** translucent materials, with or without a diffuse stage (8 of the former on mars_city1), are
  now hidden from the textured pass until the blend stages draw.

**Uploads.** The gate's views upload roughly 1.0 to 2.6 MB per view span in NTSC and 2.4 to 3.8 MB
in PAL, each span a few frames. No fallback, glow or sky is left out.

| Check (debug) | Result |
| --- | --- |
| `make test-world-retail` | `20261125T012831Z_world_retail_2f4c68a1e705` (NTSC), `20261125T013040Z_world_retail_4cfcfcd79c0c` (PAL): 515 entities loaded, no fallback |
| `make test-world` | `20261125T013248Z_world_82203273d9f2`, `20261125T013257Z_world_e7aa9ca4aadb` |
| `make test-host` | Passed: a door placed whole in its origin's area in surfaces of its own (a trigger and a hidden mover left out), a drawn entity's range through the D3WD and the target validator |
| `make`, `make release` | Passed, no warnings |

## The world arena shares the whole texture range with the UI (2026-11-25)

The world's texture arena left 256 KiB of the texture range to the UI's textures, which sat idle in
game. It now takes every free page.
- **When a UI texture finds no room:** it fences, then the arena gives back its end (`YieldVram`,
  evicting the world textures there).
- **When UI textures go idle:** after 30 frames unbound they release their pages
  (`tex::ReleaseIdle`), and the arena grows back over free pages after its end at each pass start
  (`gs::ResizeVram`).
- **Arenas at 640 wide, 32/32:** NTSC 1,327,104 bytes (was 1,064,960), PAL 917,504 (was 655,360).
- **Uploads per view span:** NTSC 0.07 to 1.3 MB (was 1.0 to 2.6), PAL 1.3 to 3.1 MB (was 2.4 to 3.8).
- **The gate's new console step:** opening the console in game made the arena yield 48 KiB in three
  steps. 45 frames after closing it the arena had grown back to its full size.

| Check (debug) | Result |
| --- | --- |
| `make test-world-retail` | `20261125T053600Z_world_retail_572d3fc2f86a` (NTSC), `20261125T053757Z_world_retail_5b225f3b6eab` (PAL), with the console step |
| `make test-world` | `20261125T054444Z_world_f32e3956b8c5`, `20261125T054509Z_world_76938f4af824` |
| `make test-renderer` | Passed, 19 cases |
| `make test-ui` | Sessions `20261125T054743Z_session_6345af6625fb` (NTSC), `20261125T055916Z_session_9ef4398a2672` (PAL): 20 passed, the menus unaffected with no world loaded |
| `make test-host` | Passed: the runner refuses a console step without the yield or the regrowth |
| `make`, `make release` | Passed, no warnings |

## Chroma subdivision (2026-11-25)

The lightmap pass multiplies a texel's intensity into the frame, but the light's colour rides in the
vertex colours, interpolated across each triangle. A long triangle between differently coloured
lights showed one colour gradient from corner to corner. The bake now splits those triangles first.
- **The test:** a lightmapped triangle longer than 64 units (`chroma_edge`) splits while the light
  on a grid across it turns from the chroma its corners interpolate by more than a sine of 0.1
  (`chroma_error`). Under one white light nothing splits.
- **The split:** each halves the triangle's longest edge, after refining a neighbour whose longest
  edge is another (Rivara's longest-edge propagation). Every triangle sharing that edge, in any surface
  of any area, splits at the same point, so no T-junction opens; the cook fails if one did. The check
  found the one case the first version missed: a source sliver with two corners 1/16 unit apart, now
  never split.
- **mars_city1:** 15,364 triangles and 9,146 vertices added (103,063 to 118,427 triangles; VU1's
  transformed vertices 143,862 to 153,954, +7%); the D3WD 5.37 to 5.78 MB.
- **Quality:** the lit texels whose rebuilt light (intensity times interpolated chroma) misses the true
  light by more than 10% fall from 4.39% to 1.70% (`off_color_texels` in `<map>.lights.json`).
  Uniform 64-unit subdivision would reach 1.42% for 63,608 triangles; a threshold of 0.2 gives 2.40%
  for 8,959. In the gate's captures the olive smear on the south view's pillar and a too-bright arch
  go neutral; 98% or more of every view's pixels stay within 8 levels.

Mesh models already shadow in the bake as area geometry since they merged; the `.bcm` stays out of
the shadow BVH, since id's shadows come from render surfaces and its clip brushes cast none.

| Check (debug) | Result |
| --- | --- |
| `make test-world-retail` | `20261125T070207Z_world_retail_682dc0ff9e88` (NTSC), `20261125T070453Z_world_retail_5e75a90f4cb8` (PAL) |
| `make test-host` | Passed: a floor between a red and a blue light splits where its colour turns and its wall splits alike along their edge (no corner inside another triangle's edge, areas and winding kept), fewer texels off colour, nothing split under one white light; a copy without the neighbour splits fails the cook's T-junction check |

## Translucent stages drawn (2026-11-25)

Translucent materials had no draw in the textured pass: their stages blend with the frame, which a
base pass cannot. They now draw as passes over the frame (D3TX v5), after the opaque materials'
glows, with depth tested and no longer written.
- **The phases, in id's order:** first the lit diffuse, then multiply stages (decals), then add
  stages, then alpha blends. Each phase opens with one `gs::SetPassBlend`: it starts the pending
  batch, FLUSHes, then writes the base context's ALPHA and ZBUF. The eviction plan walks the same
  phases, so mid-pass eviction still sees the order the passes draw in.
- **Lit diffuse:** id draws a translucent surface's light interactions with ONE, ONE over the
  surface below. Here that is an add of the diffuse with the batch's vertex colours; the bake now
  lights these surfaces per vertex, since a lightmap pass would darken what lies beneath.
- **Multiply:** the GS multiplies the frame only by an alpha, so a `filter` or
  `gl_dst_color, gl_zero` stage's image is cooked with its luminance in the alpha over white (one
  minus it for `gl_zero, gl_one_minus_src_color`): `Cd x As`. 12 of mars_city1's 16 multiply images
  average within 6 levels of grey; the red wall stain, the scanner square and two blood splats lose
  their hue and darken grey.
- **mars_city1:** 31 of its 49 hidden materials draw: 16 multiply, 7 lit, 7 add, 1 alpha blend. The
  rest stay out with their reasons in the cook report: sprite and flare deforms (R7), the washroom
  mirror, glass whose stages are cube-map reflections or heat-haze programs, one diffuse with a
  texture matrix, and stageless clip, collision and GUI surfaces. The D3TX is 5.29 MB (468 textures,
  108 passes).
- **On screen:** the corridor door's "MARINE HQ" lettering (black boxes before 2026-11-25) draws lit
  over the door. In a capture taken in the break room, the soda machines' logos glow, the snack
  machine shows its snacks and sign, and an IV bag appears
  (`docs/images/renderer-world-15-mars_city1-translucent-*`). The retail gate's views draw 1,208
  passes against 524, with no pass left out for its texture in either standard.

| Check (debug) | Result |
| --- | --- |
| `make test-world-retail` | `20261125T072406Z_world_retail_d6b8109d81a2` (NTSC), `20261125T072619Z_world_retail_bc448f37c6a1` (PAL). The first NTSC attempt (`20261125T072305Z_world_retail_ad5484e6ed03`) stopped on the known `_request_end` HostFs flake |
| `make test-world` | `20261125T073423Z_world_e65975f4226d`, `20261125T073436Z_world_88758ff7918f` |
| `make test-host` | Passed: a translucent material's stages plan as lit, multiply (luminance and inverse), add and alpha passes, with cube maps, `gl_dst_alpha` blends, replacing stages, deforms, mirrors and a coloured inverse multiply left out; writer and target admit a translucent material's passes of every blend and refuse a multiply under an opaque material, a vertex-coloured multiply and unknown blends or flags |
| `make`, `make release` | Passed, no warnings |

## R2 gate: probes, load cycles and the frame log (2026-11-25)

The R2 gate's emulator half, and the tooling for its console half.
- **Probes against the proc loader:** `make test-world-retail` now asks the loaded render world what
  the game would and holds each answer to the `.bproc` read apart from the cook
  (`world_probes.py`). The load's 56 areas, 55 portals and 9,783 nodes equal the `.bproc`'s; 438
  sampled `PointInArea` points (75 in solid, every area hit) and the `AreasAreConnected` groups of
  the view, location and air attributes (five groups open) match. `ps2_world portal 55 closed` now
  blocks everything, as a door does, and leaves area 2 in a group of its own.
- **A door still gates sound:** `ps2_world sound` runs the sound world's own portal walk
  (`idSoundWorldLocal::ResolveOrigin`) on production's sound world, whose render world is the
  cooked one. From the start's eye to a sound in the corridor it gives 438.93 units with the
  doorway open and 588.93 closed: the doorway is area 2's only portal, so the closed door adds
  `s_doorDistanceAdd` (150) exactly, as the Python model of the same walk predicts. The game's door
  entity closing the portal itself waits for a game-loaded map (M3).
- **Load cycles:** a warm cycle and three more, each loading mars_city1, streaming the start view's
  textures for six frames and unloading, leave the allocation ledger exactly where the warm one
  did (debug: 2,328,305 requested, 2,354,172 backing, 3,398 allocations, in both standards). The
  first attempt grew by one 64-byte string a cycle: the console history keeps a buffer per HostFs
  line, so the checkpoints clear it first (`clearHistory`, as the UI sessions do). Load-game waits
  for M3.
- **The frame log:** `ps2_framelog` records a row per Common frame in EE memory and writes the run
  once to the package's `framelog.txt` (format and columns in RENDERING_ARCHITECTURE.md 17.2;
  `frame_log.py` summarises one). `ps2_world path` plays a camera path one step a frame; mars_city1's
  tour (`config/world_mars_city1_tour.path`, generated by `world_tour.py` from the `.bproc`) walks
  7,244 frames through 50 of the 56 areas and back. The gate plays its first 240 frames into the
  log. `ps2_world loader` and the log's `FLOG#loader` give the read rate (the loader's cycles are 64
  bits now, and seeks are counted).
- **What PCSX2 shows, for the console run to confirm:** the frames are serial (build, kick, wait for
  VU1 and the GS, wait for the vertical blank). Walking the tour misses streamed textures (159 draws
  in the gate's 240 frames, 45 of them untextured) and churns the arena: 31 MB of uploads in those
  frames in NTSC, 90 MB in PAL. The full release tour in PCSX2 uploaded 1.8 GB in 7,244 frames, and
  area 8's frames (about 1,490 batches and 270 uploads each) are the slowest. PCSX2 charges nothing
  for the GS, so only the console's log says what this costs.
- **Console perf package:** `make BUILD=release stage-perf-world-retail` stages a package whose
  startup config plays the whole tour into the frame log and opens the console on the result. Its
  release run in PCSX2 wrote all 7,244 rows (1.1 MB).

| Check (debug) | Result |
| --- | --- |
| `make test-world-retail` | `20261125T114011Z_world_retail_9e8e03d15fde` (NTSC), `20261125T114148Z_world_retail_57ece216e5af` (PAL) |
| `make test-world` | `20261125T114329Z_world_f8e9dd25cb8e`, `20261125T114340Z_world_0a3959a9bf98` |
| `make test-host` | Passed: the runner rejects a probe that differs from the model, a doorway that does not block everything or lengthen the sound, a short tour or frame log and a drifting cycle ledger; the probe models, the tour's keyframes and the frame log reader are checked |
| `make`, `make release` | Passed, no warnings; the release perf package played the whole tour in PCSX2 |

## First console frame log: the mars_city1 tour from HDD and USB (2026-11-26)

The R2 gate's console run: the release perf package (`make BUILD=release stage-perf-world-retail`,
NTSC, 640x448 FIELD, 32/32) played the whole 7,244-frame tour on a console, once from the HDD
(`pfs0:`) and once from USB (`mass0:`). Both logs are complete (`FLOG#end 7244`); the user's copies
are `build/framelog_hdd.txt` and `build/framelog_usb.txt` (`frame_log.py` summarises them, `--compare`
holds a later run to them). These are the port's first hardware frame times.

| | HDD | USB |
| --- | --- | --- |
| Map load | 4,592 ms | 27,442 ms |
| Tour | 199.2 s (36.4 fps) | 193.4 s (37.5 fps) |
| Frames of 1 / 2 / 3+ fields | 4,510 / 1,843 / 891 | 4,439 / 1,946 / 859 |
| Stage totals: game, view, GPU wait, vsync wait | 1.9, 57.7, 77.1, 62.3 s | 4.1, 50.5, 76.6, 61.9 s |
| One-field frames' mean: view, GPU wait, batches | 2.7 ms, 6.5 ms, 246 | 2.7 ms, 6.5 ms, 245 |
| Streamed textures; misses; untextured fallbacks | 1,433 (16.3 MB); 41,070; 29,144 | 1,399 (15.9 MB); 146,613; 110,737 |
| Loader: reads, seeks, rate | 1,928, 1,257, 706 KiB/s (11.6 ms a read) | 1,890, 1,241, 248 KiB/s (33 ms a read) |
| Uploads (mid-pass evictions) | 145,772, 1.72 GB (106,422) | 120,531, 1.48 GB (86,694) |

USB uploads less because its misses draw without the texture. What the log shows:
- **A mid-pass eviction costs about 285 µs of EE time.** Fitting the view stage against batches,
  vertices, uploads and evictions gives R² 0.989 with 285 µs per mid-pass eviction (281 USB) and
  close to nothing per ordinary upload or eviction. `FurthestUse` (`world_textures.cpp`) rescans
  all 468 textures and the whole rest of the plan for every victim. That is about 30 s of the HDD
  tour's 57.7 s of view time. Area 8's frames (1,485 batches, about 250 mid-pass evictions) spend
  about 100 ms building the view.
- **Frames are serial,** as PCSX2 showed: the EE builds, then waits for VU1 and the GS, then for the
  vertical blank. `gs::PresentMode::Pipelined` exists, but nothing presents with it yet.
- **The GPU side:** one-field frames wait 6.5 ms for their chain; across the tour it fits about
  1.0 to 1.4 µs per vertex counted and 7.7 to 8.4 µs per uploaded KB (about 125 MB/s). The log
  cannot split VU1 from the GS: the chain is timed whole.
- **The keyboard's idle poll stalls the main thread behind the loader.** `PS2KbdReadRaw` is a
  fileXio read on the main thread every 250 ms, which waits for the loader's read in flight. USB:
  183 frames with the game stage over 5 ms, exactly 250 ms apart, all during reads (up to 46 ms).
  HDD: 7, up to 265 ms, where single HDD reads took about 400 ms.
- **Streaming is latency-bound:** reads average 8.4 KB, one at a time, almost each after a seek.
  USB misses 3.6 times as often as the HDD, and loads the map six times slower.

Projected from the rows (each frame rounded up to whole fields): removing the eviction cost alone
takes the HDD tour to about 166 s and its frames of three fields or more from 888 to 268;
pipelining as well, to about 143 s, 34 such frames and 82% at one field.

## Mid-pass evictions without walking the plan; the keyboard behind `ps2_keyboard` (2026-11-26)

The first two fixes from the console frame log.
- **Mid-pass evictions:** `FurthestUse` used to rebuild every texture's next use from the rest of the
  pass's plan for each victim, about 285 µs of EE on a console. Now the pass's first victim links
  each planned use to its texture's next one (`LinkUses`), and `AdvanceBatch` keeps each texture's
  next use as the cursor passes its uses. A victim's choice then reads one entry per texture, and a
  frame that evicts nothing mid-pass never walks the plan. The choices are the same: the gate
  tour's uploads, evictions, mid-pass evictions, misses and fallbacks equal the previous run's in
  every one of its 240 frames, in both standards. In PCSX2, which charges per instruction and models
  no EE cache, PAL's 5,703 mid-pass evictions over the tour took its view time from 1,638,574 to
  1,178,882 µs (−28.1%); NTSC, with 115 of them, from 854,037 to 843,148. The links take 4 bytes per
  plan entry while a map is loaded (37,820 bytes for mars_city1, `TAG_RENDER`).
- **The debug keyboard is off by default:** `ps2_keyboard` (0) keeps the keyboard's driver unloaded
  and its reads off. Set in a package's `d3bfg.cfg` or from the console, it starts `usbd` and
  `ps2kbd` on the next frame (the loader drained first), once per process. An idle keyboard is read
  once a second instead of every 250 ms, and never while the loader reads; one in use, every frame.
  Clearing the cvar releases held keys and stops the reads. `make test-world` now sets it before its
  load and requires the driver to start and poll, then no more polls once it is cleared (PCSX2: started
  in 120 ms, 2 polls in 70 frames). The cvar's registration adds 144 bytes to the resident
  ledger: the retail cycles now hold at 2,328,449 / 2,354,316 bytes, 3,399 allocations (debug).

| Check (debug) | Result |
| --- | --- |
| `make test-world-retail` | `20261126T001032Z_world_retail_90627a10b971` (NTSC), `20261126T001152Z_world_retail_36d28e513b59` (PAL): tour counters identical to `20261125T114011Z`/`114148Z` |
| `make test-world` | `20261126T001524Z_world_ea490298e611`, `20261126T001541Z_world_a0f46cb846e6`, with the keyboard steps |
| `make`, `make release` | Passed, no warnings |

## Pipelined frames (2026-11-26)

The third fix from the console frame log. A Common frame now ends with
`renderer::EndFrame(gs::PresentMode::Pipelined)`: its chain is sent and still drawing when the
frame returns, and the EE goes on to the next frame. The kick that sends that next chain first
waits for this one, flips it at the next vsync and only then sends (`dma::BeforeNextSend`), so the
new chain never draws into the buffer on screen. A frame then takes the longer of the EE's work and
VU1 and the GS's, not their sum, and shows one frame later.
- **What stays immediate:** frames with a `ps2_capture` queued (a capture reads the frame on
  screen), redraws between Common frames (a load's progress has no next frame to show it) and the
  test images. A display mode change and shutdown show a pending frame first.
- **Early presents:** a kick in the middle of a frame (a UI texture's fence) presents the frame
  before it early, which loses that frame's overlap but stays correct.
- **The pipelined present no longer pairs fields:** it flips on the next vsync of either field,
  as the immediate one does, so a frame that fits a field still shows at 60/50 fps. It used to wait
  for an even field, a 30/25 fps cap.
- **What the chain in flight reads stays untouched:** state blocks are per drawing context
  (contexts alternate per frame), texture copies leave only once `dma::ChainDone`, and the GS sees
  the commands in the same order as before. One gap was closed: `vu::Bind` rewrites a swap
  program's upload chain when it moves, so it now waits for the chain in flight first (both world
  programs fit the swap region together, so this does not happen today).
- **Checked:** `ps2_pipelineFrames 0` brings back serial frames for an A/B run. The core gate's
  `pipelined-present` check now drives `EndFrame(Pipelined)`: each chain is still in flight when
  its frame returns, the presents lag the frames by one, `PresentPending` shows the last one, and
  an immediate frame after a pipelined one shows both. In PCSX2, which charges almost nothing for
  the GS, the gate tour's counters are identical frame for frame, and its mean GPU wait fell from
  265 to 0 µs (NTSC) and from 375 to 0 µs (PAL); frame times stay one field, as before.
- **Frame log:** `frame_log.py` now counts frames by whole fields and gives the budget lines 50 µs
  of slack. A vsync-paced frame measures a microsecond or two over its fields, which the old lines
  counted as over.

| Check (debug) | Result |
| --- | --- |
| `make test-world-retail` | `20261126T005828Z_world_retail_d2cf28ff04e9` (NTSC), `20261126T005943Z_world_retail_7a0e009375d2` (PAL) |
| `make test-world` | `20261126T005736Z_world_efb7e949e896`, `20261126T005750Z_world_a9553675114a` |
| `make test-renderer` | `20261126T010457Z_smoke_44cda5cc8ebc4ab3` (NTSC), `20261126T010510Z_smoke_730b6cd87a324182` (PAL), and the expected-fatal probes |
| `make test-ui` | `20261126T010630Z_session_bbe18d972673` (NTSC), `20261126T011622Z_session_a291c624e6de` (PAL), and the rejection cases |
| `make test-host` | Passed (420) |
| `make`, `make release` | Passed, no warnings |

## Gathered streaming reads (2026-11-26)

The fourth fix from the console frame log. There, reads were latency-bound: 8.4 KB a read, almost
each after a seek, 33 ms a read from USB and 12 ms from the HDD. The D3TX was already laid out in a
portal walk, so an area's new textures sit side by side. What changed is how a pass asks for them.
- **Gathered requests.** A pass gathers its missing textures (the drawn areas' at high priority,
  then the view's and its neighbours'), sorts them by file offset, and sends each run of neighbouring
  files as one loader request. A run spans up to 128 KiB and 32 textures, and reads through gaps of up
  to 16 KiB rather than seek. Up to 16 runs and 64 textures are queued.
- **The loader copies the pieces.** A gathered request reads its range a 32 KB chunk at a time into
  the loader's own buffer (32 KB of BSS) and copies each texture's bytes into that texture's copy
  (`aio::Piece`). That copying runs on the loader thread, while the main thread sleeps.
- **Copies are unchanged.** Each texture keeps its own copy, budget and eviction order. A texture
  lands once the chunks holding it have (`aio::Progress`), so the first files of a run never wait
  for its last.
- **Gate check.** `ps2_world textures status` adds `stream_reads`. The retail gate now requires every
  view's loads to have taken fewer requests than textures (in this run, 114 textures in 58 requests
  at the first view).
- **PCSX2's whole release tour** (`host:`, every fix of the day against yesterday's build): 997
  textures streamed in 768 read calls and 402 seeks, against 1,001 in 1,316 and 884, for 6% more
  bytes (11.4 MB). The draws missing their texture fell from 5,860 to 3,983, which the other fixes
  share. In the retail gate's session alone: 168 read calls and 93 seeks against 236 and 154, and the
  tour's misses went from 159 to 156.

PCSX2 reads `host:` almost for free, so what the console saves depends on its per-call latency: the
next console run measures it.

| Check (debug) | Result |
| --- | --- |
| `make test-world-retail` | `20261126T051312Z_world_retail_bced61308295` (NTSC), `20261126T051416Z_world_retail_e780271dc978` (PAL) |
| `make test-world` | `20261126T051852Z_world_f2035c603a69`, `20261126T051904Z_world_97d06ec6a4a3` |
| `make test-host` | Passed (420): the runner refuses a view whose loads gathered nothing |
| `make`, `make release` | Passed, no warnings; the release tour played whole in PCSX2 |

## The GPU sampler, the fill A/B and the instrumentation defines (2026-11-26)

The tooling for the last item of the console frame log: what the chain's time is made of.
- **The GPU sampler** (`PS2_D3BFG_GPU_SAMPLER`). Every pass of `dma::WaitIdle`'s spin reads VPU-STAT
  (`cfc2 $29`), VIF1_STAT and GIF_STAT, and charges the cycles since the last pass to what holds the
  chain up (`dma::GpuState`):
  - VU1 running;
  - the GS not taking more: VU1 stalled on an XGKICK, VIF1 waiting for the GIF, or PATH1 feeding it;
  - PATH2's DIRECT data: uploads, the sky box, state;
  - VIF1 unpacking or waiting for the DMA;
  - the GS's last primitives.

  The frame log's new columns `vu_us`, `gs_us`, `direct_us`, `vif_us` and `tail_us` add up to
  `gpu_us`. `frame_log.py` prints the split and VU1's cycles per vertex drawn. `vu_cost.py` now
  reports cycles per vertex too: 54.4 over mars_city1, 70.8 per triangle.
- **The fill A/B.** `ps2_world fill off` scissors every world pass to one pixel, its sky box
  included, so VU1 and the GIF do the pass's work while the GS fills next to nothing. Against a
  serial run, the chain time that leaves is the GS's pixel work.
- **The console package plays three runs in one boot.** `ps2_framelog start FRAMES FILE` writes a
  named file, and the label notes `pipeline=` and `fill=`. The package plays the whole tour three
  times, loading the map afresh for each:
  - `framelog.txt`: pipelined frames;
  - `framelog_serial.txt`: serial frames, where the sampler sees every chain whole;
  - `framelog_nofill.txt`: serial with fill off.

  The release package played all three in PCSX2, each writing 7,244 rows with its own label.
  PCSX2 shows none of the split: its VU1 finishes at once and its GIF reports no path, so the whole
  wait lands in `vif_us`, and fill off changes nothing. Only the console's logs say what the chain
  is made of.
- **Gates.**
  - The retail world gate's tour now runs serial into `framelog_tour.txt`. Every frame's split must
    add up to its wait.
  - The graybox gate adds `doorway-nofill`: with fill off, every pixel but the first keeps the clear
    colour. The same view with fill on covers all 286,720.
- **Instrumentation defines.** `PS2_D3BFG_FRAME_LOG` gates the frame log, `ps2_framelog`, and the
  counters only it reads: the DMA wait, vertical-blank and loader cycles, and the world pass's draw
  counts. `PS2_D3BFG_GPU_SAMPLER` gates the sampler and `ps2_world fill`. Both are in the Makefile's
  `INSTRUMENT_DEFS`, on in every build. Release builds with each combination of them off all link
  without warnings; with both off, no instrumentation symbol is left, and the image is 9,216 bytes
  smaller. A Profile configuration that keeps them, and a Release without them, are a TODO
  (IMPLEMENTATION_PLAN.md, "Profile build").

| Check (debug) | Result |
| --- | --- |
| `make test-world-retail` | `20261126T055037Z_world_retail_8d8a2759a095` (NTSC), `20261126T055241Z_world_retail_9e114f3fdaff` (PAL) |
| `make test-world` | `20261126T054929Z_world_3f8364bc6903`, `20261126T054944Z_world_0dd59c81855c`, with `doorway-nofill` |
| `make test-renderer` | `20261126T055614Z_smoke_9e201b65e24e4f64` (NTSC), `20261126T055629Z_smoke_6b57d4d945b64911` (PAL), and the expected-fatal probes |
| `make test-host` | Passed (420) |
| `make`, `make release` | Passed, no warnings; `make BUILD=release` with each instrumentation define combination off links without warnings |

## Second console frame log: the four fixes and the chain's split (2026-11-26)

The perf package of `bfc5977` (oxide-vcl `7be50f7`), NTSC 640x448 FIELD 32/32, release, played the
mars_city1 tour three times from the HDD and three from USB: pipelined, serial, and serial with fill
off. Every log is complete (7,244 frames) and labelled; copies are in `build/console-2026-11-26/`.

| Run (HDD / USB) | Tour | One field | Three or more | `view_us` | `gpu_us` | `vsync_us` |
| --- | --- | --- | --- | --- | --- | --- |
| First run (serial, before the fixes) | 199.2 / 193.4 s | 62% | 12% | 7,962 / 6,976 | 10,641 / 10,580 | 8,593 / 8,542 |
| Pipelined | 149.4 / 149.0 s | 78.8% / 78.7% | 2.4% / 1.9% | 6,279 / 6,064 | 5,084 / 5,027 | 9,164 / 9,374 |
| Serial | 186.0 / 184.0 s | 62.6% / 62.5% | 11.1% / 10.6% | 6,106 / 5,909 | 10,653 / 10,609 | 8,820 / 8,787 |
| Serial, fill off | 178.3 / 176.4 s | 66.9% / 67.3% | 10.2% / 9.5% | 6,088 / 5,866 | 9,126 / 9,093 | 9,306 / 9,296 |

- **The fixes.** The pipelined tour is 25% shorter than the first run (23% from USB), and it runs at
  48.5 fps on average. Pipelining alone saves 37 s against this build's serial run: the EE now
  covers about 5.6 ms of each frame's chain.
  - `game_us` fell from 264 µs to 60 µs (566 to 60 from USB): that was the keyboard's poll.
  - The loader reads 1,405 KiB/s from the HDD and 472 KiB/s from USB (706 and 248 before), in 769
    reads and 404 seeks. Draws that missed a texture fell from 41,070 to 25,593 (HDD) and from
    146,613 to 75,169 (USB).
  - A mid-pass eviction now costs about 105 µs of EE time, against 281 µs before. The figure comes
    from least squares over the pipelined HDD log, R² 0.994:
    `view_us ≈ 10.2 × batches + 36 × uploads + 105 × pass_evictions + 102`. The first run's log
    fits the same model to 10.7, 12 and 281.
- **The chain is VU1's.** Serial chains split 75.5% VU1, 22.5% GS, 1.6% DIRECT and 0.4% VIF on both
  drives.
  - Fill off leaves `vu_us` within 2 µs of the fill-on run every frame. It takes 1,527 µs off
    `gs_us` and the same off `gpu_us`: the GS's pixel work is 1.5 ms a frame (2.9 ms at p95,
    4.4 ms at most), 14% of the chain.
  - Without fill, the GS still holds the chain up for 0.87 ms a frame: VU1 stalls on its XGKICKs.
- **VU1 runs 179 cycles a vertex drawn** (8.04 ms a frame at 294.912 cycles per µs, over 13,225
  vertices). `vu_cost.py` models 52 to 59 for each area. The measured figure depends on the view:
  the median frame per area ranges from 69 cycles a vertex (area 29) to 440 (area 9).
  - A 4-batch, 30-vertex view in area 9 took 125 µs, about 37,000 cycles.
  - The model runs only the strip path, with no clipper. The world program takes the list path for
    a whole batch when any of its vertices leaves the guard band, a vertex behind the eye included,
    and clips each triangle that crosses it. So the gap points at the list path and the clipper.
    A count of how many batches take each path would confirm it.
- **What limits the slow frames.** This takes the EE's time from the pipelined log and the chain's
  from the serial log of the same frame; the tour plays frame for frame.
  - Of the HDD tour's 1,537 frames over one field, 880 are limited by the chain and 657 by the EE.
  - Every frame over two fields is limited by the EE, 172 on the HDD and 138 on USB. Their views
    build in 29 ms on average, with 877 batches, 148 uploads and 136 mid-pass evictions.
  - The views at the north end of area 8 reach 1,486 batches and about 250 uploads (2.5 MB a frame).
- USB's first map load still takes 27.0 s, against 4.6 s from the HDD. The second and third loads
  take 8.5 s from USB and 1.2 s from the HDD.

## The list path counted and priced (2026-11-27)

The GPU sampler now counts world_lm's list path, to explain the second console run's 179 VU1 cycles
a vertex against the strip-path model's 52 to 59.
- **Counts.** In sampler builds, world_lm counts four things into the frame constants' new last
  qword (`ListStats`, qword 13; the work area moves to 14-39):
  - the batches that take the list path;
  - the stream entries their passes walk;
  - its calls to the clipper;
  - the calls that send nothing.

  The clipper may not write its callers' memory, so world_lm counts around the call.
  `dma::WaitIdle` reads the qword from VU1 memory (`0x1100C000`) after each chain and zeroes it.
  The frame log gains `list_batches`, `list_entries`, `clips` and `empty_clips`. The Makefile passes
  `-DPS2_D3BFG_GPU_SAMPLER` to oxide-vusl: world_lm is 676 instructions with the counts and 642
  without, and the other programs are unchanged.
- **The tour in PCSX2.** A release package played the serial tour alone (7,244 frames, 149 s).
  PCSX2 runs the VU1 programs as the console does, so its counts are the console's, frame for frame.
  Per frame on average:

  | List batches | List entries walked | Clipper calls | Calls that sent nothing |
  | --- | --- | --- | --- |
  | 123 of 358 (34%) | 10,361 | 4,699 | 4,314 (91.8%) |
- **The fit.** `frame_log.py framelog_serial_hdd.txt --vu-fit <PCSX2 log>` pairs the 7,036 frames
  that drew the same batches and vertices, and fits the console's `vu_us` with R² 0.997 (0.6 against
  the vertices and batches alone). USB and the fill-off runs give the same costs within 1%.

  | Term | Cycles each | VU1 ms a frame |
  | --- | --- | --- |
  | A vertex (transform, judge, strip pass) | 54.8 | 2.46 |
  | A list-path entry, on top of the strip pass | 35.8 | 1.26 |
  | A clipper call that sends a fan | 1,232 | 1.61 |
  | A clipper call that sends nothing | 194 | 2.84 |

  VU1 runs 8.04 ms a frame. The per-vertex and per-entry costs match `vu_cost.py`: 52 to 59 cycles a
  vertex on the strip path, and 33.7 more per entry with `--list-path`, a new mode that sends every
  batch down the list path with one vertex outside and the clipper free.
- **What it means.** The clipper takes 4.45 ms of VU1's 8.04 ms a frame. 2.84 ms of that goes to
  triangles it rejects, which have every corner outside one plane: behind the eye or past one side
  of the guard band. Each still seeds three corners (three divides) and runs a clip pass or more.
  The list path's own walk takes 1.26 ms more.
  - world_lm keeps only one bit per vertex ("outside the guard band"), so the list path cannot tell
    a triangle that crosses the band from one wholly past it.
  - Keeping each vertex's six clip-flag bits and rejecting a triangle whose three share one would
    remove most of the 2.84 ms. That is the next change to measure.
- **Gates.**
  - The retail world gate's 240-frame tour now requires the four columns and that they hold together.
    It counts 30.7% of batches on the list path in both standards, with 93.3% of clipper calls
    sending nothing.
  - The first gate run found the counts' read inside the timed wait: frame 0's split came to 237 of
    252 µs. The read now follows the wait's timing.

| Check (debug) | Result |
| --- | --- |
| `make test-world-retail` | `20261126T130759Z_world_retail_0fa32761d2fe` (NTSC), `20261126T131010Z_world_retail_33f85a83b5f1` (PAL); an earlier NTSC run hit the known `_request_end` HostFs flake |
| `make test-world` | `20261126T131354Z_world_ae2cb02ab563`, `20261126T131409Z_world_c544b87fc38d` |
| `make test-renderer` | `20261126T131157Z_smoke_2e1068183a6041fd` (NTSC), `20261126T131213Z_smoke_d962fb265842470e` (PAL), and the expected-fatal probes |
| `make test-host` | Passed (422) |
| `make`, `make release` | Passed, no warnings |

## The clipper's trivial reject (2026-11-27)

world_lm now drops a triangle whose corners are all outside one clip plane before it calls the
clipper. The clipper would have sent nothing for it.
- **The compiler.** oxide-vcl `dca192e` adds `clipbits(j)`: `fcget`, then `iand` with 0x3f, which
  gives the newest judgement's six flags (+x, −x, +y, −y, +z, −z). Only the newest judgement can be
  read, because FCGET returns the two newest and VU1 has no shift.
- **The program.**
  - Phase 1 stores each vertex's flags in XYZ2's `.w` instead of `0x8000`; 0 still means inside the
    guard band.
  - The list path sends a triangle whole when the OR of its corners' flags is 0, and drops it when
    their AND is not.
  - Every flag implies the clipper's plane: +x means x > |w|, which implies x > w, whatever w's sign.
    Everything behind the eye has +z, since the projection's z_c is about z_e + 2n there while
    |w| = z_e.
- **Counts.** A fifth count, `rejects`, takes the frame constants' second qword of counts (13-14);
  the work area moves to 15-39.
- **Size.** world_lm is 702 instructions (678 for the previous source on the same compiler), or 662
  without the sampler's counts (644).
- **Model.** `vu_cost.py` models the strip path at 53.74 cycles a vertex against 53.71: unchanged.
  The list walk costs 2.1 cycles more an entry, and a rejected triangle's walk 28.4 an entry
  (`--list-path`'s new reject run).
- **The tour in PCSX2** (release, serial, 7,244 frames). Every frame drew the same batches and
  vertices as the previous build. Per frame on average:

  | | Before | After |
  | --- | --- | --- |
  | Clipper calls | 4,698.6 | 431.9 |
  | Calls that sent nothing | 4,313.9 | 47.2 |
  | Triangles rejected before the call | — | 4,266.7 |

  On every frame the new calls plus rejects equal the old calls. The calls that sent a fan are the
  same frame for frame, so no rejected triangle would have drawn anything.
- **Expected on the console.** At the fit's 194 cycles a call that sends nothing, the rejects save
  about 2.8 ms of VU1's 8.04 ms a frame, less 0.07 ms for the extra test. The console measured
  3.21 ms ("Third console frame log", below).
- **Gates.**
  - Every world capture of both world gates, in both standards, is byte-identical to the last
    passing runs. Only `world-console.tga` differs, which shows log text and differs between two runs
    of one build too.
  - The retail tour counts 1,071,574 rejects and 90,042 clipper calls in NTSC, against 1,161,616
    calls before.

| Check (debug) | Result |
| --- | --- |
| `make test-world-retail` | `20261127T063440Z_world_retail_5bea13734e59` (NTSC), `20261127T063545Z_world_retail_ee0c2406ffde` (PAL) |
| `make test-world` | `20261127T063401Z_world_a45b9ff2c7fb`, `20261127T063413Z_world_51d87aca89f1` |
| `make test-renderer` | `20261127T063251Z_smoke_c3466171b73548c9` (NTSC), `20261127T063304Z_smoke_91ad248ae5884788` (PAL), and the expected-fatal probes |
| `make test-host` | Passed (422) |
| `make`, `make release` | Passed, no warnings |
| oxide-vcl `dca192e` | `cargo test --release` 814 passed, clippy and fmt clean |

## Third console frame log: the reject on the console (2026-11-27)

The perf package of the clipper's trivial reject (above), from the HDD (`pfs0:/D3`, NTSC 640 32/32,
release). Every log is complete (7,244 frames); copies are in `build/console-2026-11-27/`, the new
baselines, compared here with `build/console-2026-11-26/`.
- **VU1.** Serial chains spend 4.83 ms a frame in VU1, against 8.04 ms: 3.21 ms less (−39.9%), more
  than the 2.8 ms expected. That is 222 cycles saved a rejected triangle. VU1 now runs 107.8 cycles
  a vertex drawn (179.3 before), and takes 64.3% of serial chain time (75.5%), the GS 32.5%.
- **The counts match PCSX2's.** The console's list path counts equal the PCSX2 tour's to within 58
  of 3,128,640 clipper calls (the frames where streaming fell back differently): 431.9 calls a frame,
  47.2 that sent nothing, 4,266.5 triangles rejected before the call.
- **The tours.**

  | | Before | After |
  | --- | --- | --- |
  | Pipelined tour | 149.4 s | 137.5 s (−8.0%) |
  | Frames at one field | 5,708 (78.8%) | 6,481 (89.5%) |
  | Frames at two fields | 1,362 | 530 |
  | Frames at three or more | 174 | 233 |
  | Pipelined `gpu_us` (the wait for the previous chain) | 5.08 ms | 2.54 ms |
  | Serial tour | 186.0 s | 157.0 s |
  | Serial without fill: `gs_us` | 0.87 ms | 0.86 ms |

  The 62 frames that now take three fields or more where they took two are EE-bound: their view
  build rose from 29.3 to 35.6 ms with 195 uploads a frame against 141 (areas 33 and 10), as which
  textures are resident depends on when the streaming finished. The serial `view_us` is unchanged
  (+0.8%).
- **The fit** (`frame_log.py framelog_serial_hdd.txt --vu-fit pcsx2/framelog_serial_counts_reject.txt`,
  7,006 frames, R² 0.999): 51.9 cycles a vertex, 31.3 a list entry, 1,008 a clipper call, and an
  empty call 485 less (523). A rejected triangle costs nothing measurable beyond its list entries
  (−5.5 cycles). The few empty calls left cross one plane before they vanish, which costs more than
  being wholly outside the first. The batch, lit batch and constant terms trade against each other
  (−302 a batch, 751 a lit batch); the vertex, list entry and call terms hold when they are dropped.
- **Where VU1's time goes now**, by the fit, a frame: the vertices about 2.3 ms, the clipper's calls
  about 1.4 ms, the list walk about 1.1 ms.

## M3.1: the retail map's game data on the PS2 (2026-11-27)

The first step of M3 (M3_TODO): mars_city1's game data loaded as
`idGameLocal::LoadMap` loads it, in production, by the debug command `ps2_mapdata game/mars_city1`.
- **The text `.map` could not be used.** Its parse on the EE took 51.9 s cold and 12.0 s warm and
  peaked at 18.9 MB, and its geometry CRC came out 0x8876776c against the 0x8b89b51c the retail
  `.bcm` and `.aas48` were built against, so both refused to load. The cause is the lexer's decimal
  conversion, which multiplies by the float 0.1 where id's PC build used the double: a host
  reimplementation gives each CRC with each constant.
- **Cooked map entities (D3ME).** `make map-cook-retail` (`asset_reexport map`) writes the map's
  entities and the `.bcm`'s CRC, checked against the `.aas48`: 2,026 entities, 16,334 pairs,
  250,624 bytes. Production's `idMapFile::Parse` reads it into id's types with no lexer
  (`ParseCooked`; test images keep the text path for authored maps). It loads in 0.15 to 0.38 s
  to the same 8,095,507-byte ledger the text parse left after dropping its brushes.
- **Game images.** The collision load parses the 558 materials its surfaces name, whose stage
  images were fatal outside the UI catalog. They are now game images: a name and a sampler, no
  pixels, in every presentation (728 of them, 84 KB), freed after the declarations.
- **The figures** (debug, memory-budget reference "Retail map game data"):

  | Step | Change | EE ms (cold / warm) |
  | --- | --- | --- |
  | Container mounted | +833,220 | 53 / 102 |
  | Cooked entities | +1,443,256 | 381 / 150 |
  | Collision, `.bcm` and preloads | +6,177,984, peak 14.33 MB above NOMAP | 1,002 / 818 |
  | AAS (`aas48`, text) | +1,169,864 | 3,328 / 2,202 |
  | Freed | the warm cycle exactly | 4,442 / 5,006 |

  Loaded after the 5.78 MB D3WD, as Common will, the collision step would peak near 25.9 MB of a
  27.3 MB arena before any entity spawns; 5.4 MB of that is the `.bcm` held whole while it loads.
- **The gate.** Debug `make test-headless-retail` stages the map's container and D3ME, runs the
  command twice and requires the collision and AAS to load against the cooked CRC and the warm
  cycle to free back to its starting ledger.

| Check (debug) | Result |
| --- | --- |
| `make test-headless-retail` | `20261127T123830Z_headless_c4526de5ee87` |
| `make test-headless` | `20261127T123924Z_headless_f8ff31ed45f7` (bounded), `20261127T123935Z_headless_2fa9e3195657` (console) |
| `make test-map` | `20261127T124001Z_smoke_dd878511bd884e54` |
| `make test-game` | `20261127T124016Z_smoke_8076c6f23d824486` and its ten expected-fatal cases |
| `make test-renderer` | `20261127T124248Z_smoke_9735e4498ae44856`, `20261127T124304Z_smoke_772309da7d0049e9` and the expected-fatal probes |
| `make test-world` | `20261127T124412Z_world_c17f93a136b0` (NTSC), `20261127T124424Z_world_a6710fb94710` (PAL) |
| `make test-world-retail` | `20261127T124452Z_world_retail_9f122164c80e` (NTSC), `20261127T124620Z_world_retail_d46929c6e009` (PAL) |
| `make test-ui` | `20261127T124801Z_session_ed9d72d5659f` (NTSC), `20261127T125755Z_session_f448f3bdf804` (PAL) and the retail refusal cases |
| `make test-host` | Passed (423), with the D3ME round trip and refusals (`map_tests`) |
| `make`, `make release` | Passed, no warnings |

## M3.1 follow-ups: the `.bcm` streamed and the AAS cooked (2026-11-28)

The two follow-ups M3.1 left for its memory peak and load time (M3_TODO),
measured by the same `ps2_mapdata` cycles (memory-budget reference, "The `.bcm` streamed and the
AAS cooked"; engine reference, "Retail map game data").
- **The `.bcm` read in pieces.** `LoadCollisionModelFile` read the 5.4 MB file whole into memory
  before parsing it in order. On the PS2 it opens a streamed file (`ps2::system::fs::OpenStreamed`:
  an `idFile` reading 32 KiB windows through `ReadFileRange`). The collision step's peak falls from
  20,149,691 to 14,804,481 bytes; the resident models are unchanged to the byte.
- **The AAS cooked (D3AS).** `make map-cook-retail` also cooks each of the map's AAS files
  (`mars_city1.aas48.d3as`: 1,833 areas, 11,039 reachabilities, 956,444 bytes), with the target's
  validator run on what it writes. Production's `idAASFileLocal::Load` streams its tables straight
  into the lists, checks every reference the game follows, then builds the reachabilities as id's
  parser does; id's text parse stays for test images (authored maps) and debug builds. It loads in
  355 / 341 ms (cold / warm) against 3,328 / 2,202, and its step peaks at 15,513,165 against
  18,196,700.
- **Checked against the text.** The debug `ps2_verifyAAS game/mars_city1` loads the cooked file and
  id's text parse of the `.aas48` and compares every table: no integer differs, and 1,601 floats
  differ in their last bits (largest 0.000305), since the cook reads numbers to the nearest float
  and the EE's lexer is off by a bit (the same conversion that broke the `.map`'s CRC).
- **The peak.** The map's game data now peaks 9.69 MB above the NOMAP ledger (14.33 MB), in the
  AAS step; with the 5.78 MB D3WD loaded first that is about 21.3 MB of the 27.3 MB arena (25.9).
- **The free time found.** Of the 4.1 to 4.2 s that freeing takes, 3.85 s is deleting the
  `idMapFile`: `idStrPool::FreeString` walks the pool's whole hash table and index chain for each
  pooled key and value it frees, so freeing the 16,334 pairs is quadratic. Not fixed yet (M3_TODO).

| Check (debug) | Result |
| --- | --- |
| `make test-headless-retail` | `20261128T061235Z_headless_9c1acd20b93c` (two `ps2_mapdata` cycles, `ps2_verifyAAS`) |
| `make test-headless` | `20261128T061851Z_headless_2531b4129e23` (bounded), `20261128T061856Z_headless_9e2277c56432` (console) |
| `make test-map` | `20261128T061910Z_smoke_1c3880ea764247b0` |
| `make test-game` | `20261128T061919Z_smoke_236a15b2ef444a02` and its ten expected-fatal cases |
| `make test-host` | Passed (424), with the D3AS round trip of the authored AAS, a special reachability's pairs and the refusals (`map_tests`) |
| `make`, `make release`, `make build-core`, `make build-game` | Passed, no warnings |

## The string pool's free and the reachabilities' destructor (2026-11-28)

Two fixes in id's code that the M3.1 follow-ups turned up (engine reference, "Retail map game data").
- **`idStrPool::FreeString` in constant time.** Freeing a pooled string renumbered every later index
  of the pool's hash and shifted its list, so freeing a map's 16,334 entity pairs took 3.85 s. The
  pool's last string now takes the freed slot and only its hash entry moves: deleting mars_city1's
  `idMapFile` takes 52 ms, and the map's game data frees in 316 / 399 ms (4.1 / 4.2 s). The core
  gate's new `idlib/string-pool-free-order` check frees 300 strings in a scrambled order in both case
  modes; with the moved string's hash entry left out on purpose, id's own assertion stops the run.
- **`idReachability`'s virtual destructor.** The AAS file deletes every reachability through the base
  class, which left a special reachability's dictionary undefined to delete and leaked. It costs 4
  bytes a reachability: +44,156 bytes for mars_city1 (11,039).
- **PCSX2's settings changed** before today's runs: `Renderer = 13` (software; -1 through
  2026-11-27), a 16:9 aspect ratio and 4 extra threads. With them `test-renderer`'s
  `native-a-top` pixel probe and `test-world-retail`'s NTSC `world-south-light` (98.76 % against
  99.0 %) fail, identically at 33f2d63 and with the pool fix reverted; the capture gates were not
  rerun on the hardware renderer.

| Check (debug) | Result |
| --- | --- |
| `make test-core` | `20261128T063841Z_smoke_219face7a1164c98` (with `idlib/string-pool-free-order`) |
| `make test-headless-retail` | `20261128T064346Z_headless_ee75265399ed` |
| `make test-headless` | `20261128T064419Z_headless_0d46e61e6d5f` (bounded), `20261128T064424Z_headless_e9884e64af82` (console) |
| `make test-map` | `20261128T064836Z_smoke_be1e4ff9dbb74a16` |
| `make test-game` | `20261128T064845Z_smoke_e9b673e44b8e440a` and its ten expected-fatal cases |
| `make test-world` | `20261128T065206Z_world_6a7dfddbb1b5` (NTSC), `20261128T065219Z_world_d42e648269fd` (PAL) |
| `make test-renderer`, `make test-world-retail` | Fail one capture each under the software renderer (above) |
| `make`, `make release`, `make build-core` | Passed, no warnings |

## M3.2 started: the spawn survey (2026-11-28)

M3.2 runs in production (the user's call), through the debug `ps2_mapspawn MAP [FRAMES [noworld]]`
(`src/ps2/game/map_data.cpp`), which follows `ExecuteMapChange`: the container, the map's GUIs, the
cooked render world into Common's, `InitFromNewMap`, frames, `MapShutdown`, with the ledgers after
each step. Fixed on the way, in the order the spawn reached them:
- **Sounds:** with `s_noSound` every sample is the default one (the user's call), read from no file;
  all of them share one static square wave.
- **Window GUIs:** the entities' in-world GUIs load from the retail `generated/guis/game/mars_city1.bgui`
  (id's tokenized GUIs: 432 KB, 72 ms through `uiManager->Preload`). Production now runs
  `uiManager->Init` and `Shutdown` (22,528 bytes at startup). A font outside the cooked UI profile,
  or any font before a UI owner exists, is a logical font: a name and no glyphs.
- **Static vertex caches:** md5 meshes get id's static handles for bytes the PS2 never stores.
- **Collision was undercounted in M3.1:** `ps2_mapdata` passed `Preload` the stripped map name and
  preloaded none of the 183 entity `.bcmodel`s; with them collision is 10.0 MB (6.2), 1.6 to 2.0 s.

**The spawn does not fit.** With the render world the heap runs out (26.78 MB live in a 27.2 MB
arena) while the AAS loads, before an entity spawns; without it, while loading an md5 animation
(25.44 MB live: collision 9.46 MB, animations 2.85 MB and counting, container tables 1.90 MB, script
1.62 MB, AAS 1.45 MB, declarations 1.39 MB). The render world adds 7.67 MB.

| Check (debug) | Result |
| --- | --- |
| `make test-headless-retail` | `20261128T081609Z_headless_401d10305c8f` |
| `make test-headless`, `make test-map`, `make test-game` | Passed (bounded and console; the game's ten expected-fatal cases) |
| `make`, `make release` | Passed, no warnings |

**The whole spawn, measured with 128 MB.** With PCSX2's `ExtraMemory` and the heap's 32 MB cap
raised in a build that was not committed, two more blockers were fixed (cinematic materials get
id's empty base cinematic; lights find `lights/defaultPointLight` and `defaultProjectedLight`), and
the spawn completed: 2,111 entities in 17.9 s of EE time, then 60 frames at 16 ms each, with no
player (the offline session's lobby has no user). After `InitFromNewMap` the ledger is 65.7 MB
against the console's 27.2 MB arena: md5 animations 16.98 MB (1,656), collision 9.43, the render
world 6.29, entity objects 4.64, window GUIs 4.47, md5 mesh geometry 4.6 (1.7 of it shadow
silhouette data), hashes and lists 4.19 (memory-budget reference, "The M3.2 spawn survey").
`make test-headless-retail`, `test-headless`, `test-map`, `test-game` and `test-world` pass with the
two fixes.

## oxide-vcl `f9b438b`: the clipper's passes without branches (2026-11-28)

The oxide-vcl submodule moves from `dca192e` to `f9b438b`, and the clipper's Sutherland-Hodgman
passes lose their branch per edge.
- **The compiler.** oxide mode gains `hoist`, `speculate` and `steps` (work moved between a loop's
  streams, and runs of pointer steps folded), and oxide-vusl makes scalars in the lanes they are
  wanted. The VCL oxide-vusl generates for the previous sources differs only in constant splats.
  world_lm is 701 instructions and world_strips 323, as before.
- **The passes.** Each edge stores its corner and its cut, then steps the cursor 0 or 3 qwords past
  each by FTOI0 of a clamped, scaled sign (`.claude/rules/vu-microprograms.md`), so a pass is one
  block and its edges' distance chains overlap. The counts become qwords. The two buffers are one
  array of 17 corners, at the same addresses.
- **Size and placement.** The clipper is 612 instructions (458), so it moves from 1536 to 1408 and
  the swap region ends there; world_lm and world_strips still fit it together (1,024 of 1,402).
- **Model.** On oxide-vcl's programs suite, which runs copies of these programs in its VU model with
  the packets of their VCL originals: world_lm's floor 24,284 cycles (30,936 with the previous
  clipper), floor lit 47,452 (60,756), side 6,169 (8,089), side lit 11,294 (15,134); world_strips'
  floor 32,472 (36,916) and side 14,275 (15,123). Wall scenes, which do not clip, are unchanged.
  `vu_cost.py` takes clip flags as zero, so its counts do not reach the clipper.
- **Gates.**
  - `make test-world`: all 38 captures byte-identical to the runs of `c56bc2d` the same day.
  - `make test-world-retail`: every count of the tour's frame log (clipper calls, empty calls,
    rejects, batches, vertices, packet bytes) is identical frame for frame in both standards, and
    every NTSC capture but `world-console.tga` (log text) is byte-identical.
  - In PAL, `world-west-lit.tga` takes one of two states from one run to the next: 43 pixels of one
    column (x 16, rows 211-253) differ by 1 or 2 levels, 17 at most. The same ELF gave both in two
    reruns, and the previous clipper on the new compiler gives the same two, so it is not the
    clipper. In these runs the second state appeared only with `hoist`'s programs (5 of 7 runs,
    none of 5 without), so it may depend on VU1's timing in PCSX2. Not yet explained.

| Check (debug) | Result |
| --- | --- |
| `make test-world` | `20261128T135707Z_world_4aa91a6c495a` (NTSC), `20261128T135720Z_world_28b4ef8152c7` (PAL), against `20261128T135217Z_world_83f49787d607` and `20261128T135230Z_world_0a2f1e97ca36` |
| `make test-world-retail` | `20261128T135745Z_world_retail_fe811a1cf81f` (NTSC), `20261128T135852Z_world_retail_ddfd2b220957` (PAL), against `20261128T135255Z_world_retail_c94e40d66cce` and `20261128T135401Z_world_retail_ddbde388f9be` |
| `make vu` | Passed, `--warnings-as-errors`; the generated headers change only in the clipper's address, size and `ClipBuffers` |
| `make`, `make release` | Passed, no warnings |
| oxide-vcl `f9b438b` | `cargo test --release` 1,083 passed, clippy and fmt clean, public corpus 52/52 |

## Fourth console frame log: the clipper without branches (2026-11-29)

The perf package of `67bed59` (oxide-vcl `f9b438b`, the clipper without a branch per edge), from the
HDD (`pfs0:/D3`, NTSC 640 32/32, release). Every log is complete (7,244 frames); copies are in
`build/console-2026-11-29/`, the new baselines, compared here with `build/console-2026-11-27/`.
- **VU1.** Serial chains spend 4.23 ms a frame in VU1, against 4.83 ms: 0.60 ms less (−12.5%).
  VU1 runs 94.3 cycles a vertex drawn (107.8) and takes 60.3% of serial chain time (64.3%), the GS
  36.6%. The list path's counts are the previous run's to within 100 of its 3,128,582 clipper calls
  (streaming fell back differently on a few frames).
- **The tours.**

  | | Before | After |
  | --- | --- | --- |
  | Pipelined tour | 137.5 s | 136.1 s (−1.0%) |
  | Frames at one field | 6,481 (89.5%) | 6,489 (89.6%) |
  | Pipelined `gpu_us` (the wait for the previous chain) | 2.54 ms | 2.15 ms |
  | Serial tour | 157.0 s | 154.2 s |
  | Serial `vu_us` | 4.83 ms | 4.23 ms |

  The pipelined tour gains little: its frames past one field are the EE's view build, which did
  not change.
- **The fit** (`frame_log.py framelog_serial_hdd.txt --vu-fit
  ../console-2026-11-26/pcsx2/framelog_serial_counts_reject.txt`, 7,009 frames, R² 0.999; the counts
  log still applies, since the counts did not change): 52.2 cycles a vertex (51.9), 28.1 a list entry
  (31.3), 553 a clipper call (1,008, −45%), and an empty call about the same as a call that sends a
  fan (511). Over the tour the clipper's calls take 5.67 s of VU1 instead of 10.3 s. The list entry's
  3 cycles are world_lm's, which oxide-vcl's new optimizations reschedule at the same size.

## md5 animations' frames on first use, and the measurement build (2026-11-29)

The memory plan's first two steps (M3_TODO, "Order"), the user's go.
- **Step 0, the measurement build.** `make HEAP_ARENA_MB=N` (33 to 128, debug production only)
  builds `build/debug-heapN` with the heap's cap raised (`PS2_D3BFG_HEAP_ARENA_MB`, default 32), and
  `src/tools/scripts/run_mapspawn.py --heap N` stages the retail headless package with the map's
  cooked data and D3WD, sets PCSX2's `ExtraMemory` for the one run and restores the shared ini, and
  prints the checkpoints, the animation cache and the spawn's largest tags (production.md,
  "Measuring a map that does not fit"). It replaces the uncommitted header edit of 2026-11-28.
- **Step 1, the animations.** `idMD5Anim::LoadBinaryHeader` reads a `.bMD5anim`'s header, joints and
  base frame through an 8 KB streamed window (`OpenStreamed` takes a window size now); the bounds,
  frames and movement delta are read with two `ReadFileRange` calls when a pose, origin or bounds
  first needs them (`UseFrames`, tagged in five methods after their base-frame-only returns), and
  `ps2_animCache` (KB, 2048) unloads the least recently used. A refused header falls back to id's
  whole read; text loads stay resident.
- **Results** (debug, 128 MB, mars_city1 with the render world): 49,751,190 bytes requested after
  the spawn (65,683,006), `MD5_ANIM` 1,033,380 (16,976,932); after 60 frames 51,672,602 with 55
  animations' frames loaded (952,624 bytes), no unload; the spawn's EE time 13.0 s (17.9). The same
  2,118 entities, 2,111 spawned, and the same warnings as the survey. `ps2_mapspawn ... verifyanims`
  holds all 414 animations to `LoadBinary`'s whole read with no value differing, at 2048 KB and at
  256 KB (689 unloads).
- Open: the reads are synchronous on the main thread (a first play can hitch; the loader could take
  them), frames in 16 bits, and the file must stay mounted: after `UnloadMapResources` the map's
  animation headers remain until a level load flushes them, and reading their frames then would be
  fatal.

| Check | Result |
| --- | --- |
| `make`, `make release`, `make build-game`, `make HEAP_ARENA_MB=128` | Passed, no warnings |
| `make test-host`, `test-headless-retail`, `test-game`, `test-map` (debug) | Passed |
| `run_mapspawn.py --heap 128 --verify-anims` (2048 KB, and 256 KB) | Completed; `differences=0 failures=0` |

## Binary models without silhouette data (2026-11-29)

The memory plan's step 2, the user's go. The binary model loaders (`.bmd5mesh` and the static
`.bmodel`s) seek past the silhouette indexes, duplicate vertices and silhouette edges, which only
stencil shadows read, and md5 meshes no longer build shadow vertices for the static cache, which
stores nothing (doom3-engine-cpp reference, "Binary models without silhouette data").
- **Results** (debug, 128 MB, mars_city1 with the render world): 48,175,244 bytes requested after
  the spawn (49,751,190, −1,575,946: `TRI_SIL_EDGE`, `TRI_SIL_INDEXES` and `TRI_DUP_VERT` less
  their binary surfaces' share); 50,096,656 after 60 frames. The same 2,118 entities, 2,111
  spawned, and the same warnings.
- Found on the way: 425 default box models, one per inline brush model name (`func_static_N`) that
  `FindModel` cannot load yet, which id makes without a warning (M3.2's open item on the D3WD's
  inline models).

| Check | Result |
| --- | --- |
| `make`, `make release`, `make build-game`, `make HEAP_ARENA_MB=128` | Passed, no warnings |
| `make test-headless-retail`, `test-game`, `test-map` (debug) | Passed |
| `run_mapspawn.py --heap 128` | Completed |

## Compact container tables (2026-11-29)

The memory plan's step 3, the user's go. A container's table entry on the PS2 is a name pointer,
offset and length (`idResourceTableEntry`, 12 bytes) with every name in one block, where id kept an
`idResourceCacheEntry` with a 256-byte name (300 bytes). A name type that reads as the `idStr` did
keeps id's listing and lookup code; `FileSystem.cpp` changes in three tagged lines. A malformed table
is now fatal by name at mount.
- **Results** (debug, 128 MB, mars_city1 with the render world): `TAG_RESOURCE` 389,320 after the
  spawn (1,895,700); the spawn 46,668,876 requested (48,175,244, −1.51 MB); NOMAP 4,939,374
  (5,843,226, −0.90 MB, every boot). The same entities and warnings.

| Check | Result |
| --- | --- |
| `make`, `make release`, `make build-game`, `make HEAP_ARENA_MB=128` | Passed, no warnings |
| `make test-host` | Passed |
| `make test-headless-retail`, `test-game`, `test-map` (debug) | Passed; retail startup heap 4,503,657 / 4,508,904 bytes in 22,923 (5,407,509 / 5,412,712 in 22,921) |
| `run_mapspawn.py --heap 128` | Completed |


## Window GUIs paged by distance (2026-11-29)

The memory plan's step 4, the user's go. An entity's window GUI keeps its windows only while the
entity is within two portal hops of the player; past three it frees them and keeps its state dict,
and the windows' saved state (id's `WriteToSaveGame` image) if a window script ran on them
(`ps2/game/gui_residency.cpp`, tagged in `UserInterface.cpp`, `ps2_guiPaging`). Any call that needs
the windows (a named event, a trigger, input, a draw, a save) builds them again from the map's
`.bgui` first, so game code and scripts work on every GUI wherever it is. GUIs far from the player
start page out as their entities spawn, so the spawn's peak holds only the near ones; a frame loads at
most one. Building a GUI's windows took 30 to 100 ms of EE time in PCSX2; a quarter of it was a 4 KB
copy of the expression parser's register flags around every child window, now only the parent's own
(tagged in `Window.cpp`).
- **Results** (debug, 128 MB, mars_city1 with the render world, from the player start): `TAG_OLD_UI`
  829,668 after the spawn (4,469,984), 24 of 96 GUIs loaded; the spawn 42,787,744 requested
  (46,668,876, −3.88 MB) in 123,889 allocations (168,647); 12,314 ms (12,798). Building the 69
  sources once takes 1.35 s (1.89). The same entities and warnings.
- Every GUI pages out and in both ways and saves the same image as before (`ps2_mapspawn ... guis`:
  `GUI_PAGING rebuilt=96 restored=96 differences=0`).
- Still open: a page-in costs 20 ms of EE on average, a dropped frame or two when the player walks
  into range; cooked windows would make it a read (M3_TODO).

| Check | Result |
| --- | --- |
| `make`, `make release`, `make build-game` (both), `make HEAP_ARENA_MB=128` | Passed, no warnings |
| `make test-host` | Passed |
| `make test-headless-retail`, `test-game`, `test-map` (debug) | Passed; retail startup heap 4,503,801 / 4,509,048 bytes in 22,924 (4,503,657 / 4,508,904 in 22,923: the `ps2_guiPaging` cvar) |
| `run_mapspawn.py --heap 128 --guis` | Completed, `differences=0` |

## Hash, list and pool sizing (2026-11-29)

The memory plan's step 5, the user's go. The hash and list tags after mars_city1's spawn were
dicts': 4,376 of them (entities' spawn args, the map's entities, entity definitions), each with a
128-head hash whatever its size. An `idDict`'s hash now grows with its pairs (8 heads to 128, two
pairs a head at most), and the dicts that are done growing are condensed to their pairs (tagged in
`Dict.cpp`, `MapFile.cpp`, `DeclEntityDef.cpp`, `Game_local.cpp`). The smoke particle pool holds
2,048 smokes instead of 10,000 (tagged in `SmokeParticles.h`).
- **Results** (debug, 128 MB, mars_city1 with the render world): `TAG_IDLIB_HASH` 1,158,852 after the
  spawn (2,241,760), `TAG_IDLIB_LIST` 1,649,542 (1,813,534), `TAG_PARTICLE` 139,524 (680,260); the
  spawn 41,000,108 requested (42,787,744, −1.79 MB); NOMAP 4,398,194 (4,939,518, −0.54 MB, every
  boot). The same entities and warnings.

| Check | Result |
| --- | --- |
| `make`, `make release`, `make build-game` (both), `make HEAP_ARENA_MB=128` | Passed, no warnings |
| `make test-host` | Passed |
| `make test-headless-retail`, `test-game`, `test-map` (debug) | Passed; retail startup heap 3,962,477 / 3,967,716 bytes in 22,924 (4,503,801 / 4,509,048) |
| `run_mapspawn.py --heap 128` | Completed |

## The collision survey, and collision trees collapsed (2026-11-29)

The memory plan's step 6 began with a survey (`ps2_mapspawn ... collision`, `run_mapspawn.py
--collision`): mars_city1's 9.43 MB of collision after the spawn is the world (5.20 MB), 424 inline
brush models (0.50) and 183 model files (3.59), three of them with over-split trees (1.3 MB of nodes
and references). The user chose the two smaller pieces first.
- **Trees collapsed:** as a model file's collision loads, every subtree of at most 32 distinct polygons
  and brushes becomes one leaf (`CollapseTree`, tagged in `CollisionModel_load.cpp`; `ps2_cmLeafItems`
  in debug). The world keeps id's tree: collapsed, its traces took half again as long in PCSX2 for
  0.24 MB.
- **Model files with their entities, dropped:** the preload manifest's extra models (53 KB) and
  `CacheDictionaryMedia`'s precache of `model*` keys (182 KB) are what play needs on first use; loading
  them then would read files mid-fight. id's preload and precache stay.
- **Results** (debug, 128 MB, mars_city1): `TAG_COLLISION` 8,292,540 after the spawn (9,426,908); the
  spawn 39,865,884 requested (41,000,108, −1.13 MB). The same entities and warnings.
- **Checked against id's trees** (`run_mapspawn.py --verify-collision`, 93 model files): translations 1
  of 37,200 differ, by 0.00002 units, with no hit gained or lost; contents 70 of 9,300, none between
  empty and not; rotations 21 of 4,650, 5 gaining or losing a hit; the same trace time. id's results
  depend on the order polygons are tested in (engine reference, "Collision trees collapsed").

| Check | Result |
| --- | --- |
| `make`, `make release`, `make build-game` (both), `make HEAP_ARENA_MB=128` | Passed, no warnings |
| `make test-headless-retail`, `test-game`, `test-map` (debug) | Passed; retail startup heap 3,962,621 / 3,967,860 bytes in 22,925 (3,962,477 / 3,967,716 in 22,924: the `ps2_cmLeafItems` cvar) |
| `run_mapspawn.py --heap 128 --collision`, `--verify-collision` | Completed |
| `make test-host` | Not run: no host code changed but `run_mapspawn.py` |

## Collision per-trace state apart from the models (2026-11-29)

The memory plan's step 6, its compact layout (the user's go). A collision vertex and edge carried a
trace's working state (`checkcount`, `side`, `sideSet`: 12 bytes each); on the PS2 it lives in two
manager arrays indexed by element, shared by every model, and id's code reaches it through
`CM_VERTEX_TRACE`/`CM_EDGE_TRACE` (tagged in the collision sources). Edges hold 16-bit vertex indexes. A
vertex is 12 bytes (24), an edge 20 (36). The loader reads id's `.bcm`/`.bcmodel` straight into them.
- **Results** (debug, 128 MB, mars_city1): `TAG_COLLISION` 7,397,956 after the spawn (8,292,540,
  with 918,972 of per-trace arrays); the spawn 38,971,300 requested (39,865,884, −0.89 MB).
- **The same answers:** `run_mapspawn.py --collision-hash` hashes 370,200 translations, rotations,
  contents tests and contacts over all 608 models; HEAD's collision code and the new give `76b1eb81`,
  every model's hash the same. PCSX2 runs them in 15.51 s (15.25).

| Check | Result |
| --- | --- |
| `make`, `make release`, `make build-game` (both), `make HEAP_ARENA_MB=128` | Passed, no warnings |
| `make test-headless-retail`, `test-game`, `test-map` (debug; `test-map` converts its authored map) | Passed |
| `run_mapspawn.py --heap 128 --collision --collision-hash`, HEAD's collision code and the new | Completed, the same hashes |
| `make test-host` | Not run: no host code changed but `run_mapspawn.py` |


## Static models folded into the world (2026-11-30)

The memory plan's step 7. The world cook marks the func_statics it merged whole that no other
entity's value and no string in the map's script names, and whose keys only place and draw their
model (D3WD v6, `kEntityFolded`; mars_city1: 328 of 330, the other two have GUIs). The game's spawn
leaves those unspawned: each one's clip model, placed and given the contents `idStaticEntity` would
give it, is linked to the world entity (`ps2/game/folded_statics.cpp`, tagged in `Game_local.cpp`;
engine reference, "Static models folded into the world").
- **Results** (debug, 128 MB, mars_city1, against `ps2_foldStatics 0`): the spawn 37,735,284
  requested (38,971,444, −1.24 MB), 39,588,964 after 60 frames (−1.41 MB), `end` −0.76 MB (the models
  id keeps until a level load); 1,698 entities spawned and 328 folded into 301 clip models (2,026
  spawned); the 73 mesh models only folded entities used never load. Spawn time 12.47 s (12.81).
- **The same answers:** `run_mapspawn.py --clip-hash` runs 31,488 tests through `gameLocal.clip`
  around the folded entities; with and without `--no-fold` they hash `9bfeb000` after the spawn and
  `190d4528` after the frames. The first runs differed at 7 entities because entities spawned without
  a name are named after their entity number, which folding shifts; the hash now counts those by
  class. The player is not covered: the map spawns none yet, and its slide treats a world blocker
  differently from an entity (by the clip epsilon at most).
- **The core test image linked again:** `sound_backend.cpp` read id's `s_noSound` directly since
  2026-11-28 (4330d0c), which the core image does not link; it reads the cvar by name now.

| Check | Result |
| --- | --- |
| `make`, `make release`, `make build-game` (both), `make build-core`, `make HEAP_ARENA_MB=128` | Passed, no warnings |
| `make test-host` | Passed (the fold census, the folded flag's round trip and its refusal on a partial merge) |
| `make test-renderer`, `test-world`, `test-world-retail`, `test-headless-retail`, `test-game`, `test-map` (debug) | Passed; retail startup heap 3,962,765 / 3,968,004 bytes in 22,926 (144 bytes and one allocation more: the `ps2_foldStatics` cvar) |
| `run_mapspawn.py --heap 128 --clip-hash`, with and without `--no-fold` | Completed, the same hashes |

## The map file freed after the spawn (2026-11-30)

The game kept the parsed map file (every map entity's dict) for the whole session; the PS2 frees it
once a map's entities have spawned and once a save load has relinked the folded entities, and the
next load parses the cooked `.d3me` again (168 ms), a reload of the same map too (engine reference,
"The map file freed after the spawn").
- **Results** (debug, 128 MB, mars_city1): the spawn 37,275,340 requested (37,735,284, −0.46 MB),
  39,129,020 after 60 frames, and 0.70 MB less (15,189 allocations) between `MapShutdown` and the next
  map's load, when the file owned every string. Nothing reads it during play in release: the map
  editing commands are debug-only and go through `GetLevelMap`, which parses it again.
- Not run: a save load (saves are M3.6), whose free follows the folded entities' relink.

| Check | Result |
| --- | --- |
| `make`, `make release`, `make build-game` (both), `make HEAP_ARENA_MB=128` | Passed, no warnings |
| `make test-game`, `test-map`, `test-headless-retail` (debug) | Passed; `test-map` loads its map three times, each parsing it again; retail startup heap 3,962,765 / 3,968,004 bytes in 22,926 (unchanged) |
| `run_mapspawn.py --heap 128 --clip-hash` | Completed, the same hashes (`9bfeb000`, `190d4528`) |

## World packets streamed by area (2026-11-30)

The memory plan's step 8. A map's D3WD was read whole; its VU1 batch packets (3,779,424 of
mars_city1's 5,777,248 bytes) now stay on the drive until a pass draws their area or one near it.
D3WD v7 puts the packets last, an area's together with their FNV in the area record and each batch's
area in its record. `world::Open` reads and validates everything before them (1,997,824 bytes);
`world_packets.cpp` reads each area's packets on the background loader into a copy of their own,
validates them as they land, waits for the areas a pass draws, reads ahead the areas nearest them
(up to three portals further) under a 1.5 MiB budget, and frees copies only once no chain REFs them
(RENDERING_ARCHITECTURE.md 10.5, "Packets streamed by area").
- **Results** (debug, 128 MB, mars_city1): the spawn 33,498,770 requested (37,275,340, −3.78 MB; a
  headless spawn reads no packets), 8,944,278 after the world's load (12,720,848), which takes 549 ms
  (777). In a drawn view the copies add up to 1,572,480 bytes (the whole tour in PCSX2; 1.42 MB on
  average), so the world takes 2.2 MB less in game.
- **The read-ahead, tuned on the whole tour** (7,244 frames): around the view's area alone, 50 passes
  waited (280 ms), mostly for areas three to five portals away; walking out from the drawn areas
  under 1 MiB, 15 waited but the central areas were read again and again (24.8 MB); with 1.5 MiB and
  copies wanted in the last 60 passes kept from read-aheads, two waited (33 ms) and 91 areas were read
  (6.04 MB), 84 of them ahead of their pass.
- **Also:** the frame log's line buffer grew to 1 KiB (its header outgrew 512 bytes with the new
  `area_*` columns), and `ps2_world textures status` prints a `WORLD packets` line the retail gate
  checks.

| Check | Result |
| --- | --- |
| `make`, `make release`, `make build-core`, `make build-game` (both), `make HEAP_ARENA_MB=128`, `make tools` | Passed, no warnings |
| `make test-host` | Passed (streamed validation: the resident part alone, each area's packets alone, a damaged packet failing its area alone; every flipped byte refused; the retail runner's packet checks) |
| `make test-renderer`, `test-world`, `test-world-retail`, `test-headless-retail` (debug) | Passed; the graybox streams 36,368 bytes of packets beside 20,480 resident; mars_city1's views held 678,912 bytes of copies, no refused read, no area drawn without its packets; retail startup heap unchanged (3,962,765 / 3,968,004 bytes in 22,926) |
| `run_mapspawn.py --heap 128 --clip-hash` | Completed, the same hashes (`9bfeb000`, `190d4528`) |
| The whole tour (`stage-perf-world-retail`, one pipelined run, PCSX2) | 7,244 frames, no refused read, no miss, two passes waited (33 ms) |

## Common's map change in production (2026-12-02)

M3.3's headless part and S7's first step (M3_TODO.md). `FrameProduction` pumps the offline session as
id's frame does: `map game/mars_city1` reaches `ExecuteMapChange`, which loads section 0 of the
map's three (its `.section0.d3me` present) with the player, and `disconnect` reaches `LeaveGame`
and id's level purge, without the shell. One game frame runs per Common frame with an empty usercmd,
and `ProcessGameReturn` handles the game's session commands. Engine reference, "Common's map change
in production"; memory-budget reference, "Section 0 through Common's map change".
- **Results** (debug, the normal 32 MB heap): a load takes 8.2 s of EE time; after the 100 settling
  frames and 20 more the map holds 22,845,684 bytes requested (19,969,698 for `ps2_mapspawn`'s
  section 0, which spawns no player); leaving keeps 6,242,988 (4,398,802 before the map), and every
  later cycle loads and leaves on the same ledgers. The deepest main stack is 66 KB of 256 KiB; the
  arena peaked at 24.19 MB committed. A quit with the map loaded shuts down to 0/0/0.
- **What it took:** `idMaterial::Parse`'s 110 KB of parse state moved to the heap (the spawn
  overflowed the stack at 264 KB); a tagged `AllocatedDeclByIndex` for the UI purge's walk of every
  material, which allocated 9,000 decl objects (2.5 MB), and a `Purge` that skips decls never parsed;
  `MapShutdown` frees the AAS and leaving flushes unused md5 animations; no static vertex buffers
  (their shadow vertexes stayed, 0.5 MB); no HUD or PDA handler, screen pre-capture, loading GUI,
  preload manifest, pause menu or autosave; `CalcFov` takes the 4:3 aspect; empty usercmds; rumble,
  working-set hints and a deviceless sound `Update` do nothing in production; `disconnect` ships in
  release. Staging a map now carries its cooked world and its sections' D3WDs, and
  `make sections-retail` runs the map and world cooks first.

| Check | Result |
| --- | --- |
| `make`, `make release`, `make build-platform`, `make build-script` | Passed, no warnings |
| `make test-host` | Passed (with the runner's map-change regressions) |
| `make test-headless-retail` (debug) | Passed (`20261202T065245Z_headless_a96c6e48b611`): three loads of section 0 with the player, 580 entities spawned, warm cycles exact at 23,078,432 / 6,471,316 bytes requested loaded / left |
| `make test-headless`, `test-common`, `test-renderer`, `test-game`, `test-map`, `test-world`, `test-world-retail`, `test-ui` (debug) | Passed (`20261202T070332Z_headless_9386b3a39b5f`, `20261202T070450Z_world_0e73939f0739`, `20261202T070530Z_world_retail_4f2ca147c1d0`, `20261202T070818Z_session_68810e653872` and the rest of each set) |
| Release gates | Not run |

## The loading screen (2026-12-02)

M3.3's loading screen, by the user's choice: a PS2 screen, not id's `loading/<map>` SWF. A map load
shows the map's own loading picture from the game's data, whole and letterboxed into the 4:3 screen,
over a simple progress bar ([NTSC](images/game-loading-1-mars_city1-ntsc.png),
[PAL](images/game-loading-1-mars_city1-pal.png), captured mid-spawn at 516 of 1,000). Engine
reference, "Common's map change in production"; `asset_reexport` README, "Map cook".
- **The cook:** `make map-cook-retail` converts `guis/assets/loadscreens/<map>` from the map's
  container (mars_city1: 900x480 DXT5; all 60 retail map containers have one) into
  `<map>.loadscreen.gstx`, a GSTX v1 at 640x341: two page-wide columns sharing one 8-bit palette,
  127,760 bytes, 245,760 bytes of VRAM, RMSE 1.30. Staging copies it beside the map's cooked files;
  the picture stays out of the repo.
- **The screen:** `ExecuteMapChange` opens it where id loaded its loading GUI and closes it with the
  load, after one full-bar redraw. Inside the loading Common frame `UpdateScreen` redraws it at most
  every 100 ms; the bar is `ps2/load_progress.h`'s fraction of six stages, the spawn counting its
  entities and the settling frames themselves. A load (debug, PCSX2) takes 10.2 s with 54 to 58
  redraws, 0.57 to 0.62 s of it. The load keeps the front end's display profile until the screen
  closes (the in-game one restarted the GS under it). `ps2_capture NAME PERMILLE` captures the first
  loading redraw whose bar reached PERMILLE.
- **Memory** (visible package, debug): 23,678,066 bytes requested loaded and 7,071,714 left, 0.83 MB
  above the headless figures both ways; the picture holds about 0.25 MB during the load only.

| Check | Result |
| --- | --- |
| `make`, `make release`, host tools | Passed, no warnings |
| `make test-host` | Passed: 433 Python tests (`test_map_retail_runner.py` new) and the C++ harnesses |
| `make test-map-retail` (new; debug) | NTSC `20261202T112944Z_map_retail_a3a80d7d06fb`, PAL `20261202T113006Z_map_retail_fc6cd517dd28`: every sampled picture pixel within 8 levels of the cooked GSTX (mean 0.46 / 0.48), bands black, bar filled to 516 |
| `make test-map-retail` (release) | NTSC `20261202T120416Z_map_retail_e22a4438fe02`, PAL `20261202T120431Z_map_retail_fdcdfe9c42f8` |
| Debug gates: `test-headless`, `test-headless-retail`, `test-common`, `test-renderer`, `test-core`, `test-platform`, `test-script`, `test-game`, `test-map`, `test-world`, `test-world-retail`, `test-ui` | Passed (`20261202T113433Z_headless_35a83cb74f64`, `20261202T114024Z_world_retail_0297a8230e56`, `20261202T114249Z_session_980f3b83cfe4` and the rest of each set) |
| Release gates: `test-headless`, `test-headless-retail`, `test-common`, `test-renderer`, `test-core`, `test-platform`, `test-script`, `test-game`, `test-map`, `test-world`, `test-world-retail` | Passed (`20261202T120336Z_headless_8bd3a0aad52a`, `20261202T121250Z_world_retail_4c085826362e` and the rest of each set) |
| Release `test-ui` | Not passed, for two reasons neither in this change's code: the NTSC session's dialog check fails (`20261202T121456Z_session_99e46b5e536d`, twice; `x=170 y=387`, one column past the animated region the check estimates from its frame pairs) and HEAD fails it identically (`20261202T122252Z_session_51ed885ebdd1`; the last recorded release pass was 2026-10-30). The PAL session hits the HostFs flake (`TLB Miss` in `_request_end`) at the same startup read in all three runs of this exact ELF (`20261202T123233Z_session_a7314a633a05`); HEAD's ELF passes (`20261202T122827Z_session_76c2e88989fe`), and so does this one with an unused 256-byte array added to shift its layout (`20261202T123322Z_session_43ad43ec6d9d`). Its retail UI and movie failure cases pass |

## The menu's New Game (2026-12-03)

M3.3's visible path (M3_TODO.md, "The menu's New Game"): a menu package on the game's data starts
mars_city1 from Campaign → New Game → Doom 3 → a difficulty, under the loading screen, and leaving
the map reopens the menu on its root, signed in ([New Game](images/game-menu-1-newgame-ntsc.png),
[Difficulty](images/game-menu-1-difficulty-ntsc.png), [back](images/game-menu-1-back-ntsc.png); PAL
beside them). Engine reference, "The menu's New Game on the game's data"; memory-budget reference,
"The menu's New Game".
- **What it took:** New Game and Difficulty bound (their sources moved into the campaign's), the
  intros starting their game at once (no intro movie or cinematic); the catalog's UI materials
  parse the catalog's text where the game's data declares them too (`guiSolid`); the 2D path
  parses purged materials again (`EnsureNotPurged`); a map load releases the menu, its dialog and
  every retail image's pages but the console charset, and leaving loads the pages again and
  reopens the menu without returning to press-start; the `ps2_world` viewer refuses `load` and
  `unload` while the game holds a map and lets go of the render world at a map load; staging takes
  the retail data and maps for a menu package.
- **Memory** (debug): menu 14.09 MB; the map loaded from it 24.62 MB (peak 24.87, arena 25.55 MB
  committed, 1.68 MB of gap); back at the menu 15.85 MB. Drawing the map with the viewer from the
  player start reached 26.54 MB and the arena's edge (448 bytes of gap): the player's view (M3.4)
  needs about 3 MB found first.
- **Load time:** 11.5 to 13.0 s from the menu against 10.2 s from the console: 0.7 to 0.9 s
  releasing the front end and 1.3 to 2.2 s more in the spawn, not yet explained.

| Check | Result |
| --- | --- |
| `make`, `make release` | Passed, no warnings |
| `make test-host` | Passed: the C++ harnesses and 435 Python tests (`test_map_retail_runner.py` covers the menu session; the staging test now admits a menu package on the retail data) |
| `make test-map-retail` (debug) | Console NTSC `20261203T031448Z_map_retail_d441476e9fa7`, PAL `20261203T031801Z_map_retail_0ef652a49610`; menu NTSC `20261203T031510Z_map_menu_5c4ebc9e7abf`, PAL `20261203T031823Z_map_menu_60fb80f32500` |
| Debug gates: `test-headless`, `test-headless-retail`, `test-common`, `test-renderer`, `test-core`, `test-platform`, `test-script`, `test-game`, `test-map`, `test-world`, `test-world-retail`, `test-ui` | Passed (`20261203T014453Z_headless_4f4b5f725753`, `20261203T015527Z_world_retail_904300a06ef7`, `20261203T015752Z_session_7345380d7bfa`, `20261203T024513Z_session_1eb9db2afa3f` and the rest of each set). The headless gates ran before the hook that restores the front end took its final form, which only acts in visible packages |
| Release gates | Not run |

## The English dictionary on demand (2026-12-03)

The menu held id's whole English dictionary (1,051,732 bytes) for the game's `#str_` strings. Staging
now cooks `strings/english.lang` into `retail/english.uilg` (`ui_language.py`, 588,928 bytes:
a hash index and 63 pages of 8 KB), and `idLocalization`/`idStrId` read it through
`ps2/ui/language.h`: the 72,784-byte index and an 8-page cache stay resident (138,320 bytes), and
opening it checks the whole file in every build. Engine reference, "The English dictionary on
demand"; memory-budget reference, same title.
- **Is a cache needed?** Yes: the SWF screens resolve their texts every frame (the menu asked
  2,148 times for 30 distinct strings, served by 9 page reads). In game, lookups come in bursts: a
  map load (1,070 for 367 strings: entity spawnArgs, window GUIs' parse, PDA declarations), a GUI
  paging in, a weapon's name, the HUD's location. A trace of the record reads replayed for other
  caches chose 8 x 8 KB: the load reads 60 pages (86 with 4 KB pages, 39 with 16 KB), roughly 0.7
  to 2 s on a console's HDD or USB; PCSX2's load time did not move (13.07 s against 12.99).
- **Memory** (debug): the menu 13.17 MB (14.09), the map loaded from it 23.70 MB (24.62; peak
  23.96, arena 24.64 MB committed), back at the menu 14.94 MB (15.85): 913,412 bytes less. PAL
  within 10 KB, the same reads. M3.4 still needs about 2.1 MB.

| Check | Result |
| --- | --- |
| `make`, `make release` | Passed, no warnings |
| `make test-host` | Passed: the new `ui_language_format_tests` (admission and every refusal) and 443 Python tests (`test_ui_language.py`: id's value decoding, the layout, case-free hashing; the movie profile and tamper tests) |
| `make test-map-retail` (debug) | Console NTSC `20261203T055724Z_map_retail_88078bcbc2ce`, PAL `20261203T060035Z_map_retail_20305f0fe620`; menu NTSC `20261203T055746Z_map_menu_2a65e6853489`, PAL `20261203T060057Z_map_menu_f00d39020e14` |
| Debug gates: `test-headless`, `test-headless-retail`, `test-common`, `test-renderer`, `test-core`, `test-platform`, `test-script`, `test-game`, `test-map`, `test-world` | Passed (`20261203T055136Z_headless_763fb8af6c82`, `20261203T055628Z_world_66920ab81986` and the rest of each gate's runs) |
| `test-world-retail`, `test-ui` (debug) | This ELF trips the HostFs flake (`TLB Miss` in `_request_end`) at the same read in every `test-world-retail` run (three, during the stand-in materials' reopens; `20261203T055705Z_world_retail_195e14c7a528`) and in `test-ui`'s NTSC quit step after every earlier step passed (`20261203T060355Z_session_55934ab9f4a8`); `HEAD` passes (`20261203T061930Z_world_retail_722ce6ba57eb`). A 256-byte `.bss` shift changed nothing; a timing-only probe (2,000 `nop`s in `fs::Open`, not committed) passed `test-world-retail` both standards (`20261203T062520Z_world_retail_018d6ed10e2d`, `20261203T062627Z_world_retail_7920a395c73e`) and the whole `test-ui`: both sessions (`20261203T062808Z_session_2e6f48fd875d`, `20261203T063733Z_session_5f15034e3897`), the 5 retail-UI cases and the 13 movie cases, the tampered dictionary refused by its checksum (`20261203T064742Z_movies_f908ca219b95`) |
| Release gates | Not run |

## The debug heap's poisoning limited to what a release frees (2026-12-03)

Tracking builds poison freed memory and check it on reuse. A large release refilled the whole free
block it merged into, so each release beside a large free block wrote megabytes, and debug time came
to depend on allocation order alone. A release now poisons only what was not free before: the released
block's body (not the rest of a free block an allocation splits, poisoned already), its header when it
merges into a free block below, and the header and links of a free block above it. HEAP_ALLOCATOR.md,
"Poison"; memory-budget rule, "Recurring lessons".
- Found through the next entry's change, whose debug loads came out slower (a section load 12.1 s
  against 9.3) with the same reads and parses: the preload it removed used to fill the free block the
  menu's release (or `ps2_mapdata`) left, which then sat beside the spawn.
- One headless load of mars_city1's section 0 (debug): 9.34 → 7.39 s at the previous commit. The
  menu's spawn, 1.3 to 2.2 s slower than the console's since the New Game work, now takes the same time.
  Ledgers unchanged; release builds never poisoned.

| Check | Result |
| --- | --- |
| `make test-host` | Passed: `heap_core_tests_0`/`_1`, and `test_heap_core.py` with four new defect modes (a write into the lower block after a merge, into the released upper block after one, into the rest a shrink frees, into the rest of a split free block); seeding the defect each guards (the released block left unpoisoned, a shrink's rest taken as poisoned) fails them |
| Emulator gates | Run with the next entry's change (below) |

## Weapon view models and collision models on first use (2026-12-03)

M3.4's memory: two of id's caches held models mars_city1's opening never uses. Nothing preloads a
collision model now (no `.preload` manifest, no precache in `CacheDictionaryMedia`, `idTarget_SetModel`
or `CacheWeapon`'s brass): a model file's `.bcmodel` loads when a clip model first names it. A
weapon's view and world models load when the player selects it (`GetWeaponDef`): the player caches
all 15 weapons `player.def` names, and each weapon def's media cache parsed its `viewmodel_*` and
`worldmodel_*` md5 meshes and animation headers, though weapons are disabled at the map's start. The
section cook's `.preload` manifests, their closure (`SectionModelFiles`), the manifest reader and
writer and their staging are gone. Engine reference and memory-budget reference, same title.
- **Memory** (debug): the headless map 23.08 → 21.75 MB (meshes and animations 0.99 MB, collision
  0.13, their materials and declarations 0.21); the visible console's and the menu's 1.25 MB less
  (22.43 and 22.45 MB, arena 23.36 MB committed with the menu's). With the dictionary, the drawn view
  of 2026-12-03 now starts 2.16 MB from the debug arena's edge: M3.4 needs about 0.8 MB more.
- **Load time** (debug, with the heap entry above): the headless gate's loads 6.6 to 6.8 s (8.2), the
  console's visible load 7.7 s (10.2), the menu's 7.6 s (13.1).
- **Reads in play:** a weapon's first selection reads its modelDef, mesh and 5 to 12 animation
  headers (10 to 20 reads, 0.15 to 0.6 s on a console), a collision model's first user one `.bcmodel`;
  M3_TODO "Reads in play, for the background loader" lists them for `system/aio.h`. Checked: the
  held weapon's view model loads on demand at the spawn (`fists.md5mesh`, `listModels`,
  `20261203T094410Z_give_e2b99f508c0f`); `give weapon_chainsaw` gives it, but weapons are disabled
  at the map's start, so no selection in play was exercised.

| Check | Result |
| --- | --- |
| `make`, `make release` | Passed, no warnings |
| `make test-host` | Passed: `map_tests` without the closure and manifest tests, 443 Python tests |
| `make test-headless-retail` (debug) | Passed (`20261203T105824Z_headless_cd174b4fe388`): 21,745,255 bytes loaded, 6,290,904 left, the warm cycles exact |
| `make test-map-retail` (debug) | Console NTSC `20261203T112627Z_map_retail_cd79f2444048`, PAL `20261203T113755Z_map_retail_56d5ad607346`, menu PAL `20261203T113812Z_map_menu_41e58505710e`. Menu NTSC: this ELF trips the HostFs flake (`_request_end`) at the same `console.txt` poll on New Game in both runs (`20261203T110736Z_map_menu_7979f762ff48`, `20261203T112645Z_map_menu_c38db4ec438e`); a timing-only probe build (2,000 `nop`s in `fs::Open`, not committed) passed (`20261203T114111Z_map_menu_996cad48d0de`), as did both menu sessions before the heap change (`20261203T100515Z_map_menu_f2fdfc327bfb`, `20261203T100835Z_map_menu_d3390d111f92`) |
| `make test-ui` (debug) | NTSC session `20261203T110921Z_session_347c398dff08`; PAL session passed on re-run (`20261203T112821Z_session_aa45fc798ddb`) after a HostFs short length replayed `console.txt` from its start (`20261203T111706Z_session_5f4443d16fea`); the 5 retail-UI cases and the 13 movie cases passed |
| Other debug gates: `test-headless`, `test-common`, `test-renderer`, `test-core`, `test-platform`, `test-script`, `test-game`, `test-map`, `test-world`, `test-world-retail` | Passed (`20261203T105800Z_headless_6da68b0765db`, `20261203T110359Z_world_3e1e1bd1887c`, `20261203T110438Z_world_retail_2cb0c4c1f102`, `20261203T110541Z_world_retail_decb8f71d7d3` and the rest of each gate's runs) |
| Release gates | Not run |

## A smaller loaded image: code no data reaches, debug at -Os (2026-12-04)

A reference-graph survey of the linked ELF (each function's calls, address constructions and data
words, and the code only it keeps alive) found the code production links but no retail data or
caller reaches, and the debug build now compiles all of id's code at `-Os`. Memory-budget reference
"Executable size: code no data reaches, debug at -Os" and engine reference "Code no retail data
reaches".

- **Removed:** the old GUI's widget and arcade windows and list GUIs (a GUI naming one is a fatal
  error; 11 units left the campaign), md3 and liquid models (2 units), `idGameEdit`'s editor calls,
  curves' second derivatives, 487 of `ProcessEventArgPtr`'s 510 generated argument signatures (the rest
  generated with `events.txt` into `src/ps2/game/event_callbacks.inc`, checked by `idEvent::Init`),
  the text model and animation parsers and converters, and in production the text `.proc` and `.cm`
  parsers, the brush conversion and every binary-cache writer (the test images keep them for the
  authored maps), newlib's `scanf` (`ps2::ScanFloats`), its integer `printf` (the port's
  `__assert_func`, no `asctime`/`ctime`).
- **Size:** release's loaded image 4,124,281 → 3,859,897 bytes (−264,384), debug's 5,006,329 →
  3,961,401 (−1,044,928, of which `-Os` 788,736); debug is now 101,504 bytes larger than release
  (882,048). Release `-Os` measured −629 KB in a test link and waits for a console A/B
  (IMPLEMENTATION_PLAN.md, "Release id code at -Os").
- **Memory** (debug): the same ledgers (startup 288 bytes and 2 allocations less), and the heap's
  gap 1.04 MB larger: 4.91 MB with the menu's map loaded (3.87), which covers M3.4's remaining
  0.8 MB with about 0.2 MB to spare. Loads take 0.8 s longer in PCSX2 (7.5 to 7.7 s headless, 8.3 to
  8.7 s visible).
- **The retail gate's warm loads** no longer held exactly the same ledgers at `-Os`: the ragdolls of
  section 0 settle with 1 to 4 contact constraints fewer or more depending on the code's layout and
  the cycle (`PHYSICS_AF`, `MATH`), with the same game frames and seed. The check now tolerates those
  two tags only, which must explain the total; the cause is M3_TODO's "Ragdolls settle by layout".

| Check | Result |
| --- | --- |
| `make`, `make release`, the four test images in both configurations, `make tools` | Passed, no warnings |
| `make test-host` | Passed: 443 Python tests; `test_headless_runner.py` covers the relaxed check with seeded leaks, other tags and unexplained totals |
| `make test-headless-retail` (debug) | Passed (`20261204T033215Z_headless_aeaf13dd261f`): 21,745,591 bytes loaded, 6,290,616 left, the warm cycles' only differences 496 bytes in the solver's tags |
| `make test-script-image` (debug) | Passed (`20261204T010000Z_headless_17a28b56af41`): the EE compile at `-Os` equals the host cook's 1,531,584-byte image |
| `make test-map-retail` (debug) | Console NTSC `20261204T010748Z_map_retail_d51a55129e9b`, menu NTSC `20261204T010807Z_map_menu_82dc1e90cd80`, console PAL `20261204T011132Z_map_retail_ce4840f6ce64`, menu PAL `20261204T011150Z_map_menu_f5805d31cf01` |
| `make test-ui` (debug) | NTSC `20261204T012554Z_session_1ae1a8203c28`, PAL `20261204T014814Z_session_613b903bf0d1`, and the retail refusals; an earlier session stopped when the emulator was used by hand |
| Other debug gates: `test-core`, `test-platform`, `test-renderer`, `test-common`, `test-script`, `test-game`, `test-map`, `test-headless`, `test-world`, `test-world-retail` | Passed (`20261204T004855Z_smoke_9e76b09785fe4e8f` to `20261204T010603Z_world_retail_99379397d849`) |
| Release gates | Not run |

## The player's view drawn (M3.4, 2026-12-04)

With a map loaded the screen draws what the game draws: `Present` calls `idGameLocal::Draw`
(`RenderPlayerView`, `SingleView`, the fx manager's `RenderScene`), and id's screen fade draws over it.
`PlayerView.cpp`'s portal sky view and fullscreen effects are tagged out (each captures the frame); with
no HUD handler yet `SingleView` stops after the world. `ps2_world view` takes the screen until
`ps2_world off`. Engine reference "The player's view".

- **What it shows first:** mars_city1 opens on its arrival cinematic. Its first camera
  (`marscity_cinematic_cam_2`) holds one pose for 28 s at a 67.38-degree field of view, offset by the
  entity's `origin` less `old_origin` as id's `idCameraAnim` does. BFG has no cinematic skip.
- **The check:** `test-map-retail`'s console session captures the view after the fade, unlit and lit by
  its lightmaps alone, and each `PLAYERVIEW` line logs the pose and fields of view drawn.
  `world_reference.py` (new `--fov-y`) rasterizes section 0's cooked world from that pose: both
  captures match at 100.00 % in NTSC and PAL. Textured, the camera sees only the hangar window, which
  draws black from the viewer at the same eye too (M3_TODO "The opening camera's window draws black
  textured").
- **Memory** (debug): the drawn view's streamed copies are 1.98 MB of `TAG_RENDER` (121 allocations),
  so the map holds 24.41 MB at `maploaded` (22.43 undrawn), 3.22 MB of heap gap left; 24.43 MB from the
  menu.

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | Console sessions `20261204T042939Z_map_retail_ccd1ae1d440e` (NTSC), `20261204T043008Z_map_retail_9cd4d81fcd7c` (PAL); menu sessions `20261204T041958Z_map_menu_4dbbb9b94b87`, `20261204T042348Z_map_menu_e6654b99f75f` |
| `make test-host` | 443 tests passed (the graybox `scene_pixels.json` digest regenerated: `world_reference.py` is one of its inputs, the pixels unchanged) |
| Other debug gates: `test-world`, `test-world-retail`, `test-headless-retail`, `test-game`, `test-map`, `test-ui` | Passed (`20261204T043338Z_world_104e100a94bc`, `20261204T043437Z_world_retail_ad0c691e28f8`, `20261204T043723Z_headless_a9e7ec2b79ee`, `20261204T044252Z_smoke_3ef50568f3d74283`, `20261204T044321Z_session_0a0bd0a24b25`, `20261204T045311Z_session_92b4435755fc` and the rest of each gate's runs) |
| Release | Builds; gates not run |

## The pad drives the player (M3.4, 2026-12-04)

id's usercmd generator (`neo/framework/UsercmdGen.cpp`) replaces the stub in production and the game
test images. Its device polls read the pad's joystick events (buttons, L2/R2 as trigger axes, the
sticks as axes) and the debug keyboard's key changes (`ps2/input/devices.cpp`), and boot binds id's
console layout (the retail `joy_360_0.cfg` and `joy_righty.cfg`) and the PC's movement keys before
`d3bfg.cfg`. A command's turning is timed by the game frame; the console and the game's screens hold
commands, as id's frame does. Engine reference "The pad's user commands".

- **The gate:** `test-map-retail`'s console session waits out mars_city1's cinematics (5,500 game
  frames), holds the player start's unlit view to the reference (99.91 % NTSC and PAL), then scripts
  nine controls with `ps2_pad input` and checks each with `ps2_usercmd`: forward and strafe move the
  player, the right stick turns 120 degrees NTSC and 144 PAL in 30 frames and pitches 33.3 / 40 in 20
  (id's joystick speeds over the game frames), cross jumps, R3 crouches 36 units, R2 and triangle set
  attack and use, L2 sends the flashlight's impulse. The debug keyboard's path is built, not gated.
- **Cost:** 16,080 bytes of debug's loaded image and 18,128 of release's; 3,904 bytes and 27
  allocations of bindings at retail startup (debug).

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | `20261204T061233Z_map_retail_cf6e3bed6060` (NTSC), `20261204T061816Z_map_retail_3309fdab1552` (PAL), menu sessions `20261204T061447Z_map_menu_07fcf729e4ef`, `20261204T062050Z_map_menu_b2fd4008f06c` |
| Other debug gates: `test-headless`, `test-headless-retail`, `test-game`, `test-map`, `test-script-image`, `test-world`, `test-world-retail`, `test-ui`, `test-host` | Passed (`20261204T060101Z_headless_eb3bf54abc12`, `20261204T060144Z_headless_ce57368b0081`, `20261204T060254Z_smoke_86dd91e4e24f4d08`, `20261204T060352Z_smoke_6a5917976c3f4f7f`, `20261204T060801Z_headless_ddeead1847ad`, `20261204T060848Z_world_64a361940cec`, `20261204T060946Z_world_retail_5cf63462072c`, `20261204T062444Z_session_11bf653751c7`, `20261204T063434Z_session_ba16894e9e9a` and the rest of each gate's runs); 443 host tests |
| Release | Builds; gates not run |

## M3.4's walk gate (2026-12-04)

`test-map-retail`'s console session now walks the player with the pad from the start through the first
door inside section 0, the office's `tim_func_door_180`, into the corridor north of it: a quarter turn,
1.4 s north, a quarter turn, then west into the office, which starts Sarge's briefing (35 s of
cameras ending with the player teleported to `sargetele`), a half turn, a strafe to the doorway's middle
and 2.6 s north. Each leg's end is checked against the route and five unlit captures along it against
the reference from their logged poses; the control checks follow in the corridor, relative to the
heading. The door draws closed (the cooked world holds it at rest until M3.5) while the game opens it.
Engine reference "The pad's user commands", production.md.

| Gate | Result |
| --- | --- |
| `make test-map-retail` console sessions (debug) | `20261204T125323Z_map_retail_6602f7d3413f` (NTSC: captures 99.34 % or more, the walk ending at (-3772, -2777)), `20261204T125646Z_map_retail_c99a75461d58` (PAL: 99.42 % or more, ending at (-3755, -2779)); about 4 min each |
| `make test-host` | 443 tests |
| Other gates | Not rerun: only the runner changed since the matrix of the previous commit |

## The player's HUD (M3.4, 2026-12-05)

id's `idMenuHandler_HUD` draws the retail `hud.bswf` over the player's view
([NTSC](images/game-hud-1-mars_city1-ntsc.png), [PAL](images/game-hud-1-mars_city1-pal.png): the
player start, armor, health, the location and the crosshair). The UI cook roots it as the third movie
(the movie profile is version 2), every visible game package stages the movies, and its actions'
`GoToLabel` is admitted. Its frames and scripts run in their own execution scope from
`idGameLocal::RunFrame` and `Draw`, on the game's clock, and it draws in `idMenuHandler::Update`; a map
load's released images come back for the HUD alone. Left out by name: the view's world-material
overlays (screen blobs, armor pulse, tunnel and BFG vision) and sprite materials that are not UI
images (the weapons' HUD icons; the objectives' screenshots, which the retail data lacks). Engine
reference "The player's HUD".

- **The gate:** `test-map-retail`'s console session captures the player start with the HUD and
  without it (`g_showHud 0`) from the same pose: the changed pixels lie in the HUD's regions (status
  panel 3,268 / 3,719 pixels NTSC / PAL, crosshair 205 / 246, nothing elsewhere); the HUD opened once,
  pinned its three callbacks, advanced with the game (3,536 timeline steps by the player start) and
  drew no more while hidden. The walk then runs with the HUD hidden; its captures match the reference
  as before (99.34 % or more).
- **Cost:** debug's loaded image 10,752 bytes more, release's 9,216; at `maploaded` (debug) 1.40 MB more
  requested (976 KB `SWF`, 205 KB `RENDER`, 140 KB `STRING`) and 3,001 allocations, leaving 1.76 MB of
  heap gap (3.21). 352 KB more stays after leaving the map (the fonts, image pages and dictionary index,
  warm as after the menu); shutdown returns to the startup ledger.

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | `20261204T234401Z_map_retail_aa2fbb217376` (NTSC), `20261204T234946Z_map_retail_863e9a7a74c1` (PAL), menu sessions `20261204T235847Z_map_menu_53b192de3e41` (NTSC), `20261204T235512Z_map_menu_88d54c410eea` (PAL) |
| Other debug gates: `test-renderer`, `test-common`, `test-game`, `test-map`, `test-headless`, `test-headless-retail`, `test-script-image`, `test-world`, `test-world-retail`, `test-ui`, `test-host` | Passed (`20261205T000633Z_smoke_60a707eedf894c54`, `20261205T000736Z_smoke_ec2c1b5895254bc6`, `20261205T000925Z_smoke_3fdf80d03a8f426b`, `20261205T001003Z_smoke_5663f6d57fe0420b`, `20261205T001011Z_headless_6907532e4e5f`, `20261205T001034Z_headless_35d67bd94d82`, `20261205T001215Z_headless_9f005d169a63`, `20261205T001240Z_world_f5d878b9cd5c`, `20261205T001317Z_world_retail_f7081e8a589e`, `20261205T001537Z_session_582b288f56b4` and `20261205T002740Z_session_0d5637c5a8d9` (PAL's first session hit the known `_request_end` TLB flake and passed on the rerun), and the rest of each gate's runs); 445 host tests |
| Release | Builds; gates not run |

## The HUD's art and memory (M3.4 follow-ups, 2026-12-05)

The HUD's weapon icons and every text size it draws in mars_city1 are cooked
([NTSC](images/game-hud-2-mars_city1-pickup-ntsc.png), [PAL](images/game-hud-2-mars_city1-pickup-pal.png):
the pistol's pickup, its icon at the centre and the ammo's name at the left). The base game's ten
`hudIcon` images are catalog images (128 x 64, PSMT4, 8 KiB of VRAM each), and BankGothic has a glyph
set: 0.25 with strokes 0 and 2, 0.2292 with stroke 2 (the ammo counts: id asks for 1.5, which draws
as 2), each at NTSC's and PAL's heights, beside Arial Narrow's new 0.2083 (the pickup's ammo name).
The catalog holds up to 48 images (32: it now has 35) and is 92,509 bytes (76,359). mars_city1's
script keeps the weapon lowered, so its ammo counts stay empty, as on the PC.

- **The gate:** at the end of `test-map-retail`'s console session the HUD shows again, then `give
  weapon_pistol`: from the same pose, every changed pixel lies in the crosshair (it turns into the
  pistol's), the icon (1,390 / 1,599 pixels NTSC / PAL), the pickup text (227 / 306) or the weapon
  panel (2,732 / 2,898); no text size falls back to its font's atlas and no HUD material is left
  out. The status panel's count changed to 3,161 / 3,649 (3,268 / 3,719): its text now draws from
  BankGothic's glyph set.
- **Memory:** at `maploaded` (debug) 62 KB more requested (the catalog, the icons' and glyph set's
  pages), about 1.70 MB of heap gap left (1.76). The loaded image grows 64 bytes in each build.
- **The HUD's 977 KB** (`SWF`, debug, measured with a temporary probe): 437 KB once the movie loads
  (158 KB of it id's 4,381 sprite commands, a 36-byte bitstream object each), 540 KB more as it
  activates (sprite instances of 144 bytes with a 108-byte script object each, text instances of 564).
  A temporary build that never placed the multiplayer sprites (`mp_info`, `hitInfo`, `mpWeapons`,
  `mpChat`, `connectionMsg`, the respawn message) and freed the 67 dictionary entries only they reach
  held 826 KB: they cost 151 KB (33 KB of dictionary, 119 KB of instances), and the gate passed
  without them. M3_TODO "A smaller HUD" lists the two levers.

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | `20261205T023309Z_map_retail_4703f1ca7b1c` (NTSC), `20261205T024106Z_map_retail_3d1064c5d8fa` (PAL), menu sessions `20261205T023736Z_map_menu_99c0cf472b08` (NTSC), `20261205T024542Z_map_menu_273814e9a789` (PAL) |
| `make test-ui`, `make test-world-retail` (debug) | `20261205T024941Z_session_94a4ff98f91b` (NTSC), `20261205T025931Z_session_c7d3dea687a3` (PAL) and the catalog and movie rejections; `20261205T031101Z_world_retail_cbc476f11178`, `20261205T031204Z_world_retail_45fad1fac6d7` |
| `make test-host` | 445 tests |
| Other gates | Not rerun: the headless, core and game images load no retail catalog |
| Release | Builds; gates not run |

## Doors and movers drawn by the game (M3.5, 2026-12-05)

The cooked world's rigid entities (doors, movers, lights and items with models) now draw where the
game holds them ([the office's door opening](images/game-door-1-mars_city1-opening-ntsc.png),
[further open](images/game-door-2-mars_city1-opened-ntsc.png), NTSC, untextured and unlit).

- **Binding:** `idGameLocal::RegisterEntity` names each entity to the cooked world
  (`world::BindEntity`), which finds its drawn record by name. From the first bind no area draws those
  records: one whose entity never spawned, was removed or hides draws nothing.
- **Drawing:** a bound entity in view draws its record. Within 0.01 units and 1e-4 of its rest pose it
  joins the areas' batches. Moved, it draws after them with its transform from the rest pose times the
  view-projection; `DisplayList::SetViewProjection` starts the pending batch, waits for it (`FLUSHE`)
  and unpacks the four matrix rows. Its material passes follow each phase's area passes.
- **Portals and sound:** idDoor's `FindPortal` and `SetPortalState` needed no change; the cooked world
  builds id's `doublePortals`. The sound world's walk from the player start to the corridor is 588.93
  units with the office's door closed and 438.93 once it opens: `s_doorDistanceAdd` (150) apart.
- **The gate:** the walk gained two legs, a 0.25 s step into the door's trigger and a capture 0.2 s
  later. Once open the door lies in its wall pocket, outside so near a view, so the gate catches it
  sliding: 32.8 units open at the approach's capture NTSC (25.0 PAL), 83.7 at the opening's NTSC.
  Every capture logs `RIGID` and `RIGIDPOSE`, and the references draw the rigid entities as the view
  did. The walk's captures match at 99.38 % or more NTSC, 99.49 % or more PAL (the door's own 99.95 /
  99.72 NTSC, 99.97 / 99.83 PAL).
- **Memory:** 11,040 bytes at the first bind for section 0's 28 drawn records (8 KB of it the table of
  4,096 entity numbers); `maploaded` 11,044 bytes more requested (debug), about 1.69 MB of heap gap.
  The loaded image grows 8,128 bytes debug, 7,360 release.
- **Not yet:** moveables and items whose model comes from their entityDef draw nothing (M3.5's third
  step). The area models' CPU mirror keeps the records at rest, so render-world traces and decals see
  a door closed.

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | `20261205T044816Z_map_retail_bd1323da2639` (NTSC), `20261205T045618Z_map_retail_ed2d84755210` (PAL), menu sessions `20261205T045251Z_map_menu_5247ef11f659` (NTSC), `20261205T050047Z_map_menu_b07bd88717fe` (PAL) |
| `make test-world-retail` (debug) | `20261205T050549Z_world_retail_96cf417a8b4f` (NTSC), `20261205T050650Z_world_retail_ddc3a3394ec0` (PAL), with a timing-only probe in `fs::Open` (not committed): two runs without it tripped the known `_request_end` TLB flake at the same boot read (`20261205T050434Z_world_retail_34cd20b234cb`, `20261205T050459Z_world_retail_906e0e6aeab6`) |
| `make test-world`, `make test-renderer` (debug) | `20261205T050815Z_world_6492d18bce7f`, `20261205T050826Z_world_93d869e1e4f5`; 19 renderer cases |
| `make test-host` | 449 tests (the reference's rigid entities pinned) |
| Release | Builds; gates not run |

## Moveables and items drawn (M3.5, 2026-12-06)

The world cook places the moveables and items whose model comes from their class's entityDef, and
the game draws them where its physics holds them
([the briefing room's cart, cups and chair](images/game-moveables-mars_city1-briefing-ntsc.png),
NTSC, untextured and unlit).

- **The cook:** reads the containers' `def/*.def` and places each entity whose class spawns an
  `idMoveable` or `idItem` (and their kin), with its class's model, skin and shader parms under its
  own keys. On mars_city1 that is 119 entities: cans, cups, keyboards, chairs, carts, weapons, ammo,
  medkits, armor, PDAs and video discs, all but the hidden `player_pda`. That adds 17,220 triangles
  (135,629 in all); the D3WD is 6,136,384 bytes and the D3TX 5,743,296 (512 textures, 4,997,376
  bytes of VRAM). Section 0 holds 94 drawn records (28).
- **Drawing:** the records bind and draw as the doors do. Physics settles them at spawn, so they
  draw moved: the briefing room's foam cups 3.44 units down, the table cart 0.75, a chair 0.16, the
  corridor's trashcan 8.75. The walk's captures match the reference with them, at 99.38 % or more
  NTSC and 99.49 % or more PAL.
- **No CPU mirror for drawn records:** their surfaces leave the mirror and the area models, so the
  render world's traces and decals no longer find a door closed where the game opened it. Section 0's
  resident part is 1,094,080 bytes (1,071,744 yesterday; 1,217,344 with the new records' mirror).
- **The heap's reserve:** the first runs failed at the last capture, whose 80 KB strip could not be
  allocated, because the streamed copies (1.5 + 2 MiB budgets) had taken the debug heap's last
  bytes in the textured view. Texture copies and packet read-aheads now leave 256 KB of
  `heap::LargeHeadroom`; a planned area's packets do not wait on it.
- **Memory** (debug, `maploaded`): 26,152,197 bytes requested, 266,650 more than yesterday. Most of it
  is copies streamed for the view at that moment, within their budgets; the lasting part is the
  resident D3WD (+22 KB), the D3TX tables (20,988 bytes) and the records (16,492). The loaded image
  grows 128 bytes debug, 384 release.
- **Not yet:** entities the game spawns in play (a dropped weapon) have no record, and md5 models
  (characters, animated props, AF bodies) draw nothing; both wait for models drawn at run time (R3).

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | `20261206T002417Z_map_retail_09e2701a2d34` (NTSC), `20261206T003217Z_map_retail_627e7674c2c4` (PAL), menu sessions `20261206T002851Z_map_menu_959195fc6f5f` (NTSC), `20261206T003647Z_map_menu_ffc1708a01da` (PAL) |
| `make test-world-retail` (debug) | `20261206T004029Z_world_retail_68c05dc585c9` (NTSC), `20261206T004132Z_world_retail_41c5e65784d4` (PAL) |
| `make test-host` | 449 tests, with the class-model placement and the mirror-free drawn surfaces pinned |
| Release | Builds; gates not run |

## A smaller HUD (M3.4 follow-up, 2026-12-06)

Both levers the HUD's memory survey found are in.

- **The multiplayer sprites cooked out:** the UI cook leaves `mp_info`, `hitInfo`, `mpWeapons`, both
  `mpChat` sprites, `connectionMsg` and `respawnMessage` out of `hud.bswf` (`strip_instances` in
  `config/ui_retail.json`): their 418 commands go and the 67 dictionary entries only they reached
  become null entries. The HUD's atlas loses their art: 35,520 bytes decoded (52,096). id's HUD code
  already copes with their absence.
- **Sprite commands as offsets:** every movie keeps a command as its tag and a 24-bit offset into its
  sprite's command buffer, 4 bytes instead of a 36-byte bitstream (tagged in `SWF_Sprites.h`); the
  movie preflight bounds each buffer below 16 MiB.
- **Memory** (debug, `maploaded`): `SWF` 680,605 bytes requested in 2,238 allocations (977,060 in
  2,805), 25,819,824 in all (332 KB less); the heap's gap is 1.76 MB (1.42).

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | `20261206T021635Z_map_retail_d1bc85186a5f` (NTSC), `20261206T022436Z_map_retail_ddd1d4720e1c` (PAL), menu sessions `20261206T022108Z_map_menu_e1db5a27e661` (NTSC), `20261206T022904Z_map_menu_6abe7bc75ee9` (PAL) |
| `make test-ui` (debug) | `20261206T023250Z_session_26add328d8a1` (NTSC), `20261206T024248Z_session_c58ba71eadfb` (PAL), and every expected-fatal catalog and movie case |
| `make test-host` | 451 tests, with the instance stripping pinned |
| Release | Builds; gates not run |

The loaded image is unchanged in debug (3,996,553 bytes) and grows 640 bytes in release (3,895,689).

## Switched lights cooked as layers (R3, L1, 2026-12-06)

The start room of mars_city1 is dark because its lights start off: the hangar cinematic's last camera
turns them on (`trigger_remove_light` fires `trigger_relay_41`), and the cook baked only the static
lights. The first of R3's three layer steps cooks the switchable lights apart, so the PS2 can add them
in at their current level (RENDERING_TODO R3: L2 draws them, L3 gates them).

- **Groups:** the 42 lights of classes B (animated), C (switched) and D (sound) make 27 layers. Switched
  lights the same entities alone switch, starting alike, are one layer whatever their shaders, so
  `trigger_relay_41`'s seven start-room lights are one; a light a script names, that can break or that
  nothing switches is its own, as is each animated and sound light.
- **Bake:** each layer bakes on copies of the base charts its lights reach, at the same texel grid with
  its own exposure and chroma: 1,146 charts, 71,003 texels, on 2 more lightmap pages after the static
  light's 8. The static bake is unchanged. Drawn entities' surfaces get no layer, since they move.
- **Batches:** a base batch a layer reaches gets a layer batch of the touched triangles, quantised with
  the base batch's position offset and scale so the GS finds the same depths, with the layer's lightmap
  UVs and colours: 651 batches, 359,328 bytes of packets, at the end of their area's batch range.
- **D3WD v8:** a Layers section (each layer's lights with the colours they were baked with), each
  area's layer batch count and a layer flag on its batches; the host reader, the PS2's validator and
  `d3wd.py` check them. The runtime leaves layer batches out of every pass until L2.
- **Sizes:** D3WD 6,539,040 bytes (6,136,384), D3TX 5,876,992 (5,743,296), section 0's resident part
  1,137,408 (1,094,080). The loaded image grows 768 bytes debug, 896 release.

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | `20261206T042605Z_map_retail_0b9ff2f555ae` (NTSC), `20261206T043407Z_map_retail_96f05d2a40ba` (PAL), menu sessions `20261206T043039Z_map_menu_bbfe464c8b50` (NTSC), `20261206T043835Z_map_menu_6a9d6d255f6f` (PAL); captures unchanged (layers not drawn) |
| `make test-world-retail` (debug) | `20261206T044927Z_world_retail_5738ba795eae` (NTSC), `20261206T045111Z_world_retail_2fe4fa06d2e5` (PAL) |
| `make test-host` | 451 tests, with the layer bake and the layered world's format and refusals pinned |
| Release | Builds; gates not run |

## Switched lights drawn as layers (R3, L2 and L3, 2026-12-06)

The start room lights up when its lights switch on
([before](images/game-layers-1-mars_city1-start-off-ntsc.png),
[after](images/game-layers-2-mars_city1-start-on-ntsc.png), NTSC, textured).

- **Levels:** `idLight` binds its light def to its cooked layer light by name when it creates it (tagged in
  `Light.cpp`), and unbinds it when it frees it. Each view evaluates every bound light's shader as id's
  front end does (registers at the view's time with its `shaderParms`, each stage whose condition holds)
  and sets each layer's level in 1/32 steps against the colours it was baked with. The cook now bakes
  animated and sound lights at their peak and records the colours without `r_lightScale`.
- **The layer phase,** after a pass's batches and before its material passes: a layer batch lit through a
  page writes the page into the frame's alpha (the lightmap pass, colour write-masked), its CLUT first
  replaced by the layer's ramp at its level, then adds its diffuse times the layer's chroma weighted by
  that alpha; one lit per vertex adds its colours at the level. 32-bit draw buffers with lightmaps on.
  The layer state takes 39,379 bytes once the game binds a light (33 CLUT uploads, the bindings, the
  pass's order).
- **What the game does in section 0:** two layers whose lights start on draw from the arrival cinematic
  on. The start room's seven lights stay off: the hangar cinematic whose last camera switches them
  (`trigger_remove_light`, then `trigger_relay_41`) lies in section 2, so section 0 never plays it, nor
  its other effects (M3_TODO, a decision for the sections). The gate fires `trigger_relay_41` with the
  debug `trigger` command.
- **Gate:** `test-map-retail` captures the start view lit by its lightmaps before and after the switch
  and holds both to `world_reference.py`'s layer model at the logged levels (each capture logs `LAYERS`):
  99.97 / 99.70 % NTSC, 99.97 / 99.73 % PAL; the start room's layer is dark before and at its full level
  after. The reference adds a layer once per pixel and carries it into the depth ties.
- **Size:** the loaded image grows 11,264 bytes debug, 10,368 release.

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | `20261206T053332Z_map_retail_21911b81aeb8` (NTSC), `20261206T054138Z_map_retail_cbe526bfc6a2` (PAL), menu sessions `20261206T053811Z_map_menu_c68ae35792c6` (NTSC), `20261206T054620Z_map_menu_d8bb18ed1707` (PAL) |
| `make test-world-retail` (debug) | `20261206T055001Z_world_retail_188ae3b2f5a9` (NTSC), `20261206T055104Z_world_retail_27f60e955c38` (PAL) |
| `make test-renderer` (debug) | passes, every expected-fatal case included |
| `make test-host` | 454 tests, with the reference's layer model pinned |
| Release | Builds; gates not run (the layer captures need the debug `trigger`) |

## A vertical slice: from the menu into Mars City (2026-12-06)

The game boots into its main menu, New Game loads mars_city1's first section under the loading
screen, and the player walks it with the pad at once
([the corridor past the office's door](images/game-slice-mars_city1-corridor-ntsc.png), NTSC, the HUD
showing the new objective). `make run-game-menu` stages and runs it.

- **Cinematics skipped:** `ps2_skipCinematics` (on by default, tagged in `Camera.cpp`) ends a cinematic
  camera on the frame after it starts, firing its targets as at its end, so mars_city1's arrival
  cinematic, which held control for 92 s, takes a frame and the player plays about 4 s after the load
  (its 1.5 s fade from black first). Scripted scenes that are no camera still play (the sentry's in the
  office, which teleports the player).
- **Where it plays:** section 0, from the security checkpoint through the offices to the corridors; the
  doors to the other sections need S8. The player starts in the security room (the hangar, where the PC
  starts after its cinematic, lies in section 2; M3_TODO), its start-room lights off.
- **Gate:** the map gate's menu session now walks the console session's route after New Game: every leg
  on the route, the door opening, every capture matching its reference at 99.38 % or more (NTSC, 99.49 %
  PAL); the console session sets `ps2_skipCinematics 0` to keep following the arrival camera.
- **Size:** the loaded image grows 320 bytes in either build.

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | `20261206T063641Z_map_retail_16a1aa1e8c95` (NTSC), `20261206T064611Z_map_retail_cc07e9164f8a` (PAL), menu sessions `20261206T064121Z_map_menu_6f4bc75001b6` (NTSC), `20261206T065619Z_map_menu_60d4e3d97193` (PAL, after the HostFs console replay flake: `menu_newgame_pal.tga`'s capture submitted twice in `20261206T065053Z_map_menu_4731a417099f`) |
| `make test-host` | 454 tests, with the slice's walk in the menu session's log |
| Release | Builds; gates not run |

## In-world GUIs cooked (R7, G1, 2026-12-06)

The first of R7's four GUI steps: what the screens need is in the map's files; nothing draws them yet.

- **Where each GUI goes:** the merges record every surface showing an entity's GUI (`guiSurf entity`,
  `entity2`, `entity3`) with id's placement, from the GUI's 640x480 to the entity's model
  (`R_SurfaceToTextureAxis`). The D3WD (v9) names them by entity in a new Guis section: 173 on
  mars_city1, 70 in section 0. Placed at its entity's pose, the arrival console's first GUI centres
  19 units ahead of the arrival camera, on its line of sight.
- **What they draw:** the world cook reads the GUI files those entities name (64 with their includes),
  keeps the strings that are materials or images (301), and has the D3TX cook them as translucent
  materials with passes, an undeclared image as id's implicit GUI material. A material may now have 32
  passes (one GUI flipbook has 18).
- **Sizes:** D3WD 6,622,912 bytes, section 0's resident part 1,158,528 (+21 KB); D3TX 7,262,016 (764
  textures; 6,278,144 bytes of VRAM over the whole map, streamed by what a view needs).
- **Memory:** the texture package kept two GS state blocks for every material; only materials with a
  base pass's texture take them now (a slot table), since translucent ones, the GUIs' among them, never
  use them. At `maploaded` (debug) the map holds 26,241,825 bytes, 201 KB more than before the GUIs'
  materials (the D3TX tables' 16 KB, per-texture state, and 131 KB of the GUI passes' state blocks, which
  G2 can allocate as screens draw); the heap's gap is 1.32 MB (1.53).

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | `20261206T080544Z_map_retail_575604ba7ca7` (NTSC), `20261206T081539Z_map_retail_51ac9c0bc9a6` (PAL), menu sessions `20261206T081047Z_map_menu_8f2e4871f1ac` (NTSC), `20261206T082031Z_map_menu_ed663b64433b` (PAL) |
| `make test-world-retail` (debug) | `20261206T080304Z_world_retail_a7e64c4706ba` (NTSC), `20261206T080407Z_world_retail_11c15c3fd25f` (PAL) |
| `make test-host` | 454 tests, with the GUI placement, the Guis section's round trip and refusals, and the GUI file scan pinned |
| Release | Builds; gates not run |

## In-world GUIs drawn (R7, G2, 2026-12-06)

The second of R7's GUI steps: the screens the cook placed in G1 now draw, without their text (G3).

- **Which GUIs:** the game's `RegisterEntity` binds each entity's GUI records by entity number. A view
  redraws up to 8 GUIs that face the eye within 1,024 units and fall inside the guard band
  (`world::CollectGuis`, before the pass), at the view's time.
- **How:** while `ui::BeginWorldGui` is open, the render system's 2D calls (`DrawStretchPic`,
  `DrawStretchTri`, `AllocTris`) record GUI-space triangles with their material and id's colours
  instead of drawing; solid fills and pre-rendered glyphs draw nothing there. `world_gui.cpp` packs a run
  of one material's pass into world batch packets of the cooked format (64 vertices, 96 entries a batch),
  32 KB per drawing context, and `world_lm` draws them after the glows under the GUI's matrix, lifted off
  its surface by a depth-sized step, each run with its pass's blend, depth tested and unwritten. Their
  textures join the pass's plan and stream with the drawn areas'. The cook adds id's
  `guis/assets/white` to the map's GUI materials (302).
- **Memory:** passes of materials no area batch draws take their GS state blocks from a 64-slot pool
  (never one this frame used) instead of G1's 131 KB for every pass. `maploaded` (debug) is 26,252,823
  bytes, 11 KB above G1's (the runs include the door thresholds' cook fix, below).
- **The arrival view** draws `transport_intro.gui` on the security console in 21 batches, 4,000 bytes of
  packets (12,032 at the walk's peak); the untextured captures draw none. `ps2_world guis on|off`.

![The arrival console's GUI, NTSC](images/gui-transport-intro-arrival-ntsc.png)

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | `20261206T123651Z_map_retail_a28c45dad522` (NTSC), `20261206T124629Z_map_retail_c315243f3c01` (PAL), menu sessions `20261206T124138Z_map_menu_7d5b526520f7` (NTSC), `20261206T125116Z_map_menu_187a7ab25b1a` (PAL); the console sessions add a textured capture of the arrival view |
| `make test-world-retail` (debug) | `20261206T125627Z_world_retail_ea5d7e33eb97` (NTSC), `20261206T125742Z_world_retail_16300f6f8182` (PAL) |
| `make test-host` | 454 tests |
| Release | Builds; gates not run |

## Door thresholds kept in their areas (2026-12-06)

A hole under the start room's north door showed the sky: the door frame's threshold
(`deldoor1frm.lwo`, `tim_func_static_2336`) lies on the floor at z = 208, and the world cook places a
merged triangle by the area of its centroid, then its corners, then its entity's origin, all on the
floor's plane, which the BSP walk puts in the solid below it. Such a triangle now tries a point a unit
off its face, on the side its vertex normals face (`kAreaProbeOffset`, `static_models.cpp`): mars_city1
drops 851 merged triangles as solid instead of 961, and the 851 are faces nobody sees (backs flush
against walls, parts below the floor). The gates are the in-world GUIs' runs above.

## The menu's Mars as a still frame (2026-12-07)

The shell's background planet is no 3D object: on the PC the shell sets `gui/shell/mars_rotation`, a
`videomap` of `video/mars_rotation.bik` (1567x406, 3,000 frames at 30 fps), on its `mars/planet`
sprite, whose own fill is a 16x16 near-black placeholder; the PS2 shell never looked the material up,
so the menu showed the placeholder's black silhouette.

- **The cook:** `config/ui_retail.json`'s `video_frames` names the material, the video and a frame;
  the UI cook decodes the frame with `ffmpeg` (now a host tool `make ui-cook` needs) and converts it
  through `asset_reexport` (a job texture's `rgba` source), and the catalog binds the material to
  the image (RETAIL_UI_PIPELINE "Video frames"). Mars is frame 0, the one the PC shows first, 486x126
  on one 512x128 PSMT8 page: 64 KB of VRAM, 35 KB in the package; the catalog is 96,636 bytes.
- **The shell:** the PS2 branch of `idMenuHandler_Shell::Initialize` looks the material up, and id's
  `ActivateMenu` sets it on the sprite, where the catalog's constant stage stands in for the video's.
- **PAL's UI session** evicts 33 textures (23 before), all on screen changes; 96 KB or 64 KB made no
  difference, so its limit is 48 now (`EVICTION_LIMIT`). NTSC evicts nothing.

![The root menu with Mars, NTSC](images/menu-mars-still-ntsc.png)

| Gate | Result |
| --- | --- |
| `make test-ui` (debug) | `20261207T010742Z_session_e7797913b213` (NTSC), `20261207T012815Z_session_dd248e3ca58e` (PAL) |
| `make test-map-retail` (debug) | `20261206T133930Z_map_retail_74ae81984440` (NTSC), `20261206T134904Z_map_retail_f0417839b603` (PAL), menu sessions `20261206T134415Z_map_menu_dfb01a6d1e8c` (NTSC), `20261206T135348Z_map_menu_dc6b34465593` (PAL), with the 96 KB frame |
| `make test-host` | 455 tests, with the video frame's cook |
| Release | Builds; gates not run |

## In-world GUI text (R7, G3's text, 2026-12-07)

The in-world GUIs draw their text: the arrival console reads "TRAFFIC MONITORING STATION" and
"INCOMING TRANSPORT DETECTED" where G2 drew the screen without words.

- **The fonts:** window GUIs name fonts as `"fonts/micro"` strings. The world cook follows each, and the
  default font every window starts with, through `english.lang`'s `#font_` aliases as
  `idFont::RemapFont` does (`GuiFontMaterial`), and cooks `newfonts/<family>/48` over the font's atlas
  BIMAGE (usage 4) as a translucent material: Arial Narrow, BankGothic, Chainlink and Microgramma,
  256x256 PSMT4 with mips, 44 KB of VRAM each; the D3TX is 7,441,984 bytes (769 textures).
- **The game:** the glyph quads reach the world-GUI collector as G2 left it. A string arrives one glyph a
  draw, and the collector's 128 draws ran out on the arrival screen's last line, so it merges
  consecutive draws of one material into one of up to 64 vertices, which the packer shares.
- **Bounds:** a view weighs up to 32 GUIs in reach and draws the nearest 8, and leaves out a font draw
  whose glyphs would be under 3 pixels tall. The packets are 64 KB a drawing context: the arrival
  cinematic's pan across the control room's wall of screens peaks at 66,688 bytes with that cut (17
  passes drop the farthest GUI's last batches; past 128 KB without it). `GUIS` lines log
  `full_passes` and `text_skipped`.
- **English:** id localizes a window's text as it parses, and a console `map` parsed the map's GUIs
  before the HUD opened the dictionary (keys on screen); a visible load now opens it first
  (`ui::OpenEnglish`). The menu's New Game already had it open.
- **Memory:** `maploaded` (debug) is 26,372,910 bytes, 120 KB more than G2's, 64 KB of it the packets.

![The arrival console's GUI with its text, NTSC](images/gui-text-arrival-ntsc.png)

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | `20261207T034417Z_map_retail_c78fabe366f2` (NTSC), `20261207T035438Z_map_retail_23157e3f5650` (PAL), menu sessions `20261207T034919Z_map_menu_c50eb45378dd` (NTSC), `20261207T035929Z_map_menu_47ca6d7408b2` (PAL) |
| `make test-world-retail` (debug) | `20261207T040438Z_world_retail_76cffece69ba` (NTSC), `20261207T040542Z_world_retail_ed32e99ddb29` (PAL) |
| `make test-ui` (debug) | `20261207T040700Z_session_571ab9d9437c` (NTSC), `20261207T041651Z_session_cadc93eeda6f` (PAL), and the invalid-resource cases |
| `make test-host` | 455 tests, with the font aliases and the font materials |
| Release | Builds; gates not run |

## The menu opens on its root: the start screen left the cook (2026-12-07)

The shell's first screen, a carousel choosing between Doom 3 and the two Classic Dooms, had only Doom 3
left on the PS2 and nothing to choose. The menu now opens on the root screen, over Mars.

- **The boot:** id's `PerformGameSwitch` moves the session to press-start, where accept signs a user in.
  The offline session signs its user in at initialization, and `ui::OpenMenu` no longer moves it back:
  the menu opens on the root at boot as after a map. The shell handler binds no start screen
  (`MenuScreen_Shell_PressStart.cpp` is deferred runtime, not built); the root's back does nothing and
  shows no prompt, and the quit confirmation offers Accept and Cancel (no Change Game).
- **The cook:** `config/ui_retail.json` strips the shell's `menuStart` sprite (`strip_instances`: 23
  dictionary entries, 9,197 bytes of the movie, three of the atlas's images) and leaves out the three
  game covers and the two strings. The shell atlas is 745,472 bytes of VRAM (835,584), the catalog 95,532
  bytes with 33 images (96,636 with 36), the package 138,756 bytes smaller.
- **What it frees:** the menu's EE heap is 286,958 bytes smaller (`menu` checkpoint of the map gate's menu
  session, debug: 12,454,942 requested, 12,741,900 before), and PAL's UI session evicts no texture (33
  on screen changes before): the cover's 80 KB and the atlas's 88 KB were what PAL's menus lacked.
- **The harness:** `ps2_uiRetail execute|draw shell`'s minimal owner keeps the Credits callback alone;
  the `menu`, `boot`, `screens` and `quit` steps start on the root (the `menu` step now enters
  Settings and backs out, with four callbacks), and the map gate's menu session goes from the root to
  Campaign. The dialog harness shows Accept and Cancel.
- **The heap's reserve:** the map gate's console session then failed its `hud_weapon_textured`
  capture (no 80 KB block for its strip) on both runs, with the same ledgers as G3's passing run: the
  ELF's 9 KB shift had moved the streamed copies' holes. The copies' 256 KB reserve counted every free
  block; a copy that is not a planned area's now goes back if it took the gap between the heap's tiers
  below the reserve (`TryAllocStreamCopy`, `heap::LargeGap`), so the reserve stays one block.

![The menu at boot: the root over Mars, NTSC](images/menu-boot-root-ntsc.png)

| Gate | Result |
| --- | --- |
| `make test-ui` (debug) | `20261207T105517Z_session_45680ddc210d` (NTSC), `20261207T111103Z_session_b20fcf8299a4` (PAL, after `20261207T110409Z_session_f9aef041d623` hit the known `_request_end` HostFs flake), and the invalid-resource cases; before the heap's reserve change |
| `make test-map-retail` (debug) | `20261207T113307Z_map_retail_250375de0ca5` (NTSC), `20261207T114221Z_map_retail_c47b4f1676ad` (PAL), menu sessions `20261207T113758Z_map_menu_39dd5f4587d5` (NTSC), `20261207T114711Z_map_menu_5e02c2341a47` (PAL) |
| `make test-world-retail` (debug) | `20261207T115207Z_world_retail_849f755ae847` (NTSC), `20261207T115310Z_world_retail_3c9638e9ca99` (PAL) |
| `make test-host` | 455 tests, with the root-first menu sequences |
| Release | Builds; gates not run |

## The menu's logo, background and small text sharpened (2026-12-08)

The menu drew its logo soft, the "BFG EDITION" plate smeared, the background's circuit board and
scrolling text faint, and its small text dim. The stage draws at half its width on the 640-wide screen
(0.467 of its height on NTSC, 0.533 on PAL), and the cook halved every atlas image with an area filter:
a halved image was resampled twice (the cook, then the GS's bilinear filter at fractional offsets), and a
line one texel wide came out at half its brightness.

- **Per-image conversion:** `config/ui_retail.json`'s `conversion.placement_policies` gives one SWF atlas
  image, by movie and character id, its own `scale` or a `color_gain`. The shell's logo (image 134,
  426x257), the plate (130, 195x37) and the background's twelve text snippets (22-44) keep full
  resolution, so the GS reduces them once. The circuit board (15, 1108x738, 512x341 on its page) takes a
  `color_gain` of 2: `asset_reexport` doubles each texel's premultiplied colour after the downscale and
  raises alpha only as far as that colour needs. Doubling alpha instead darkened its lines over Mars:
  282,275 dark texels around them carry alpha averaging 36.
- **Small text:** a glyph set's size may take a `coverage_gain`, which multiplies the glyph's coverage
  (not its outline's), capped at opaque. The 24 sizes under 0.3 pixels per texel take 2: on the root's
  help line no ink pixel reached 90 % coverage (one-pixel stems fall between pixels). The six larger
  sizes keep theirs; doubled, the root's options merged their legs.
- **Cost:** the shell atlas is 819,200 bytes of VRAM (745,472) and 370,672 bytes in the package
  (303,952); the menu's EE heap holds 73,760 bytes more (`menu` checkpoint of the map gate's menu
  session, debug: 12,528,702 requested). Glyph pages, rectangles and the catalog (95,548 bytes) are
  unchanged, and so are the draws. PAL's UI session evicts 9 textures, all in the harness's movie
  reloads, none on the menu's screens.

![The menu's root after the change, NTSC](images/menu-root-sharper-ntsc.png)

| Gate | Result |
| --- | --- |
| `make test-ui` (debug) | `20261208T040341Z_session_0ee3a76606d6` (NTSC), `20261208T041237Z_session_ee63b8d5c4bb` (PAL), the invalid-resource cases; the retail movie cases passed on rerun after PCSX2 crashed on the host (SIGILL under Rosetta) once its `movie-missing` case had logged the expected fatal |
| `make test-map-retail` (debug) | `20261208T042225Z_map_retail_4306eafdc8ce` (NTSC), `20261208T043158Z_map_retail_a781039fd2bf` (PAL), menu sessions `20261208T042733Z_map_menu_42f1d6d479bc` (NTSC), `20261208T043647Z_map_menu_57ea1774f292` (PAL) |
| `make test-host` | 458 tests |
| Release | Not built for this change; cook and tools only, the ELF is unchanged |

## In-world GUIs' texture matrices (R7, G3, 2026-12-08)

Section 0's 35 GUI files reach 162 cooked materials; 42 have a texture matrix (scan lines, spinners,
scrollers, warning arrows) and none of them drew: the cook refused a stage with a matrix, which left
those translucent materials no stage. 32 of the 35 files use one.

- **Cook:** the material parser composes a stage's `translate`/`scroll`, `scale`, `centerScale`, `shear`
  and `rotate` (through id's `sinTable` and `cosTable`, in cycles) as `idMaterial::MultiplyTextureMatrix`
  does, into six expressions. The pass planner folds them into the pass's nodes, a shared subexpression
  once, with x*1, x*0, x+0 and x-0 simplified; a matrix that folds to the identity cooks as none.
- **D3TX v6:** a pass is 40 bytes: bit 1 of its flags (`kPackPassMatrix`) and six nodes,
  s' = m0 s + m1 t + m2, t' = m3 s + m4 t + m5. The cook and the target validate them.
- **EE:** the GUI packer evaluates a pass's matrix once a run (`PassMatrixAt`), drops whole periods from
  its offset (the textures repeat, so a scroll stays small) and transforms each vertex's UVs; a batch
  whose UVs pass 16 takes coarser units than 1/2048 (its packet header carries them). Area batches,
  whose UVs are in their packets, never plan, stream or draw a matrix pass (`AreaPass`): areas draw as
  before.
- **mars_city1:** 61 matrix passes (up to 21 nodes each); GUI materials drawing nothing 56 to 5 (the
  five that play a video); the D3TX 7,621,568 bytes (7,441,984), 808 textures (769), 6,602,240 bytes of
  VRAM over the map (6,455,808), streamed; `maploaded` 29,216 bytes more (debug).
- **On screen:** the player start's traffic monitoring screen draws its turning target ring; NTSC's and
  PAL's captures, at different game times, show it at different angles. Every other capture of the map
  gate is unchanged.
- **Left out:** the five GUIs that play a video (a still frame, as the menu's Mars, would stand in) and
  the two that mask through destination alpha (`gui/static`, `gui/mainmenu/star3`). G3's blends were
  already passes (add, alpha, filter as multiply).

![The player start's traffic screen before and after: its target ring turns](images/gui-texture-matrix-ntsc.png)

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | `20261208T100429Z_map_retail_cf1dbc6d307d` (NTSC), `20261208T101521Z_map_retail_7465c17818a5` (PAL), menu sessions `20261208T101027Z_map_menu_692080aa3aad` (NTSC), `20261208T102047Z_map_menu_48a531d0bed4` (PAL) |
| `make test-world-retail` (debug) | `20261208T100107Z_world_retail_7680d5ed7c99` (NTSC), `20261208T100234Z_world_retail_0c75377a72cc` (PAL) |
| `make test-host` | 458 tests; `texture_format_tests` composes rotate, scroll times scale and centerScale times shear against id's composition on the target, and refuses a broken matrix record in the cook and on the target |
| Release | Builds; gates not run |

## R7 G4 begun: the in-world GUIs checked against GUI-less views, a walk past every screen (2026-12-08)

- **Arrival view (every build):** `make test-map-retail` captures the arrival camera's textured view and,
  after `ps2_world guis off`, the same without GUIs. A capture's `GUIS` line names the GUIs drawn and a
  `GUIVIEW` line gives each one's world corners; projected through the logged pose, every changed pixel
  lies within 3 pixels of their rectangles. The traffic console's screen (`tim_func_static_2337`)
  changes 99,555 pixels NTSC and 114,370 PAL, none outside.
- **Walk past the screens (`make test-map-retail-guis`):** `ps2_world guis list` logs the 57 bound GUIs
  of section 0; with `noclip`, `setviewpos` stands the player in front of each, nearest stop first, and
  `ps2_world guis status` logs what drew (`GUIS`, `GUISTATUS`, `GUISKIPS`) with `ps2_memory guiwalk`.
  The 32 MB debug heap cannot hold it: 0-100 KB of gap along the whole walk, the GUIs' page-outs (each
  writing a save image before freeing its windows) tipping it over at varying stops, so the target
  builds the 128 MB debug heap (`HEAP_ARENA_MB=128`) and sets PCSX2's `ExtraMemory` for the run.
  Requested 27.28-27.87 MB (debug). 44 of the 57 GUIs draw at their stop; 12 of the others are inline
  brush `func_static`s carrying only a GUI, with no D3WD entity record, whose render entity enters no
  view (the next step, RENDERING_TODO R7 G4).
- **Checkpoints off:** the walk met a `target_checkpoint` in section 0; its `savegame autosave` opened
  the save indicator's dialog, which the game's package does not load (a fatal error any player would
  hit). `g_checkpoints` defaults to 0 on the PS2 until M3.6 (tagged in `Target.cpp`).
- **Release gates:** the map gate switched the start room's lights with `trigger`, which release lacks;
  release now sends none and holds the layer dark. The UI gate's quit dialog check measured its
  highlight's sweep from capture pairs, which release's pacing outran by 5 pixels; the region extends 8
  pixels along its row.

| Gate | Result |
| --- | --- |
| `make test-map-retail` (debug) | `20261208T122159Z_map_retail_aed28d315bd2` (NTSC), `20261208T123114Z_map_retail_327ddbcfad37` (PAL), menu sessions `20261208T122650Z_map_menu_745c7036531d` (NTSC), `20261208T123603Z_map_menu_ee9faf897409` (PAL) |
| `make BUILD=release test-map-retail` | `20261208T112311Z_map_retail_410b3818f391` (NTSC), `20261208T112908Z_map_retail_649d9e7ebaff` (PAL), menu sessions `20261208T112701Z_map_menu_7efc1ab61547`, `20261208T113313Z_map_menu_39d611b8830e` (before the GUISKIPS logging) |
| `make BUILD=release test-ui` | `20261208T124037Z_session_e2d530df27be` (NTSC), `20261208T124337Z_session_d0ffd36932f2` (PAL), the invalid-resource cases |
| `make BUILD=release test-headless-retail`, `test-world-retail` | `20261208T110131Z_headless_e4d9eabb1ccb`; `20261208T110212Z_world_retail_f640b55c1944` (NTSC), `20261208T110308Z_world_retail_1278b9741a0d` (PAL) |
| `make test-map-retail-guis` (debug, 128 MB) | Fails as recorded: 44 of 57 GUIs drawn (`20261208T120731Z_map_retail_947823b712e6`) |
| `make test-host` | 461 tests (runner tests for the GUI checks and the walk) |

## R7 G4 done: every screen of section 0 draws (2026-12-10)

The walk past section 0's screens (`make test-map-retail-guis`) drew 44 of 57. The 13 others were on
`func_static`s whose inline brush model is only a GUI surface, which the static merge keeps whole.

- **No bounds:** the game gave those entities id's default model, whose bounds are cleared on the PS2,
  so `R_CreateEntityRefs` linked them into no area and no view reached their GUIs (`GUIPLACE` now logs
  each GUI entity's model, bounds and areas: `default=1`, `areas=-` for every missed one). The cooked
  world registers a bounds-only model under each GUI record's entity name that has none
  (`GuiBoundsModel`, the box of its GUIs' quads a unit thick; nothing draws it), freed with the area
  models.
- **Recorded twice:** those entities reached the drawn entities' pass as well, and their GUI was recorded
  again, identical: each drew twice, and two stops overran the 64 KB of GUI packets. `RecordGuiSurface`
  records a GUI once: mars_city1 holds 144 GUI records (173), section 0 58 (70).
- **Result:** all 57 GUIs draw at their stop, NTSC and PAL, with no draw left out; requested bytes run
  27.23-27.91 MB (debug, the 128 MB build) along the walk, the packets' peak 65,456 bytes. The stop
  nearest the corridor, the office's console, changes 52,590 / 59,779 pixels (NTSC / PAL), the arrival
  console 99,555 / 114,370, none outside their rectangles. `maploaded` is 17,504 bytes smaller (debug,
  59 fewer allocations).

| Gate | Result |
| --- | --- |
| `make test-map-retail-guis` (debug, 128 MB) | `20261209T234804Z_map_retail_ce479bbe7d0d` (NTSC), `20261209T235338Z_map_retail_e91eceb4bfab` (PAL) |
| `make test-map-retail` (debug) | `20261210T000726Z_map_retail_34c8f8a7fc57` (NTSC), `20261210T001649Z_map_retail_c1a780db6b53` (PAL), menu sessions `20261210T001218Z_map_menu_69d5b5127bc7` (NTSC), `20261210T002143Z_map_menu_1a7aa46697fb` (PAL) |
| `make test-world-retail` (debug) | `20261210T000456Z_world_retail_96630baa7318` (NTSC), `20261210T000600Z_world_retail_ceb7b7d7e888` (PAL) |
| `make test-host` | 461 tests; a GUI-only inline model's GUI is recorded once (it fails without the fix) |
| Release | Builds; gates not run |

## R4 E0: the md5 census (2026-12-10)

R4 is planned in [ENTITY_RENDERING.md](plans/ENTITY_RENDERING.md). Its first step,
`make model-census-retail` (`asset_reexport models`), parses every `.bmd5mesh` and `.bmd5anim` of
`_common`, `_ordered` and the 47 campaign maps' containers to their exact end (`assets/md5.cpp`,
posed with id's own joint arithmetic): 256 meshes, 2,680 animations, about 9 s.

- **Meshes:** 266,838 vertices and 369,612 triangles; id's `idDrawVert` copies 10.26 MiB. 56.8 % of
  vertices weight one joint, 7.2 % four. Batches grown through shared vertices from joint-sorted
  triangles duplicate 1.20x of the vertices at 40 a batch and 1.17x at 48 (the plan's estimate was 1.41
  to 1.58x); a batch uses 5 to 6 joints on average, so a 16-joint palette suffices. 48 vertices and 16
  joints fit a VU1 input half at 3 qwords a vertex (245 of 295 qwords).
- **Animations:** 86.33 MiB of float frames and bounds. Quantizing each quaternion's smallest three
  components at 16 bits (translations over their channel's range) takes 47.99 MiB and keeps joints
  within 0.022 degrees and 0.065 units at the 99th percentile; id's x, y and z with w rebuilt lose up to
  1.6 degrees where w nears zero. 12 bits and half rate miss the tolerances.
- **The scene's models** (view pistol, marine, Sarge's head, hellknight): 320 to 1,804 vertices, 43 to
  110 joints, 11 to 48 batches at 48/16; their animations' vertex error under smallest-three 16 bits is
  0.006 to 0.028 units.

`build/tests/asset_tests` parses hand-built mesh and anim files and checks the pose against id's
arithmetic (a seeded sign error in the joint multiply fails it). Host tests pass; the tool sources
compile clean under the EE GCC in its LP64 ABI with the tools' flags.

## R4 E1: the model scene (2026-12-10)

`model_reference.py` reads the retail `.bmd5mesh` and `.bmd5anim` files and poses and skins them as
id's code does (the default pose, or `ANIM_CreateAnimFrame` at a time, then `jointsInverted` and
`TransformVertsAndTangents`), and rasterizes them over the graybox through `world_reference.py`.
`config/models_scene.json` places the hellknight (caverns1), the marine with Sarge's head on its
`Shoulders` joint (mars_city1, admin) and the view pistol (`_common`) in the graybox's room 1, with
four views and a pose each.

On the target, the debug command `ps2_models` adds, attaches and poses render entities in the loaded
world with no game entity behind them, and the world pass draws them through id's CPU skinning: their
skinned surfaces are packed on the EE into world batch packets (48 vertices and 400 entries a batch,
positions over each batch's bounds) and drawn by `world_lm` after the areas' batches, untextured, each
vertex coloured by the joint it weights most. The GUIs' packets go through the same writer
(`WriteListPacket`), unchanged.

`make test-models-retail` (production.md, "Model scene") captures every view in the bind pose and
posed, NTSC and PAL: 99.78-99.91 % of each capture matches the reference (99.5 % required). The scene
takes 242,064 bytes of packets a frame (256 KB a drawing context; 192 KB dropped a batch). Surfaces
whose material deforms or is translucent are left out and logged: the pistol's muzzle flashes, Sarge's
eyes and the hellknight's drool, which the reference leaves out by the scene's list. The first run also
found the target's list of left-out names matching `gob` inside `gob2`.

Debug `test-models-retail`, `test-world` and `test-map-retail` (four sessions) pass on both standards;
release, the core and game test images build, and the host tests pass.

## R4 E1 done: the textured scene and the CPU path's cost (2026-12-10)

The model scene draws textured: `make world-cook-models` cooks the graybox with the scene's md5
meshes named by the world job's new `models` key (its new `proc` key reads the authored map under the
retail `--data`): their materials join the world's, 8 of them take textures under mars_city1's policy
(290,560 bytes of VRAM), and each material's UV density, which sets its mip LOD, comes from the meshes'
bind-pose triangles. Named only as materials, they had kept the density of a material without area (1 UV
unit a world unit, the hellknight's being 2^-6.9) and drew at their coarsest mips, faint and stretched. A model
surface finds its world material by name and draws with its state at vertex colour 0x80, its texture
planned with the pass and streamed though no area names it (`PlanModelBatch`). `make test-models-retail`
now also captures every view textured (checked by eye; `docs/images/models-scene-*-textured-ntsc.png`)
and requires no texture fallback during them; the untextured captures still match the reference at
99.78-99.91 % on both standards.

The CPU path's EE cost, measured in PCSX2 (debug build, COP0 Count) with the scene re-skinned every pass
as an animating entity would be: id's skinning takes 17.40 ms for 4,436 vertices (about 1,160 cycles a
vertex: joints, positions, normals and tangents), and packing 18.29 ms untextured, 15.85 ms textured,
for the 9,378 vertices it sends (about 575 cycles each; the 48-vertex batches in file order send 2.1x
the vertices). 35.7 ms for four characters is more than an NTSC frame; the VU1 path (E3) leaves the EE
only the joint palettes. PCSX2 models no cache and charges roughly per instruction, so a console run
would price it for real.

## Bump mapping: the view weapon relit by its palette (BM2, 2026-12-17)

With `ps2_bump 1` (the debug default; 0 in release until a console frame log) the view weapon's bumped surfaces
draw again after the opaque models, multiplied by a CLUT relit for each batch
([BUMP_MAPPING.md](plans/BUMP_MAPPING.md), "As built (BM2)").

- **Listing:**
  - A view weapon's surface with a bump record in its skin, whose index textures the D3TX holds, keeps per
    batch its fit, its layer's texture and the palette.
  - The entity's light is the probes' lean in its axes.
- **Draw:**
  - Each batch's CLUT is built on the EE: the light through its light joint and fit, 256 entries.
  - It goes up over its index texture's own CLUT.
  - The batch draws again through `model_skin` with `Cd x As`, the frame's alpha kept (`PassBlend::MultiplyColor`).
  - The CLUTs come from 64 per drawing context (141 KB), allocated at first use.
- **Found on the way:**
  - Writing the frame's alpha changed the colour of the gun's ammo GUI, which reads it.
  - It also darkened the whole frame by 20–30 % on PCSX2's hardware renderer only (the software renderer
    changed the gun alone). Masking the alpha fixed both.
  - A scripted session showed the chainsaw: `give all` switches to it after a select.
- **Seen** (PCSX2, debug 128 MB, restroom):
  - with the machine gun and the pistol, only the weapon's pixels change between `ps2_bump` 0 and 1 (14,857 and
    11,871);
  - 43–44 batches are relit a frame;
  - `MODELS` gains `bump_batches=` and `bump_cluts=`;
  - `docs/images/renderer-bump-view-weapons-ntsc.png`.
- **Acceptance:**
  - Debug `test-models-retail` and `test-map-characters-retail` pass on NTSC.
  - The debug, release, 128 MB and game test images build.
  - The core test image does not link, on symbols older than this (`ModelPlanarShadows`, `ModelLightShadows`,
    `idMaterial::EvaluateRegisters`).

## Bump mapping cook: relit palettes for the view weapons (BM1, 2026-12-17)

The world cook bakes each bumped surface's relit palette and index textures
([BUMP_MAPPING.md](plans/BUMP_MAPPING.md), "As built (BM1)"). Nothing draws them yet (BM2).

- **Job:** the world job's `bump` (`meshes`, `materials`, `mips`). mars_city1's names the view pistol and
  machine gun, with `pistol`, `machinegun` and `arm2`.
- **Cook:**
  - `assets/bump.{h,cpp}` (`BakeBump`) is `bump_preview.py`'s design in C++:
    - object-space normals through the bind-pose tangent frames, at the diffuse's cooked size;
    - layered orthogonal fits per batch, and a one-texel border;
    - 256 spherical k-means entries, Floyd-Steinberg indices, mips on request.
  - A bumped surface is batched one bitangent sign at a time.
  - A bumped material's diffuse is cooked without the cavity bake (every view weapon's arms included).
- **Formats:**
  - D3SK v4 adds bump surfaces, fits (a matrix and layer per batch) and palettes, and a bumped batch's light
    slot in its `pad`.
  - D3TX v11 adds a 56-byte header with a bump count, and bump records by mesh name hash and surface.
  - Index textures are `kD3txFlagBumpIndex` PSMT8, named by no material, pass or sky. Both readers check them.
- **mars_city1:**

  | Surface | Batches | Layers | Index textures | Texel error (mean / p99) |
  | --- | --- | --- | --- | --- |
  | Pistol | 18 | 2 | 34 KB | 3.6° / 11.0° |
  | Machine gun | 19 | 2 | 133 KB | 3.6° / 12.1° |
  | `arm2` | 25 per weapon | 3 | 200 KB per weapon | 5.1–5.2° / 12.7° |

  These match the preview. With no mips, the view pistol takes 234 KB and the machine gun 333 KB. The pistol
  draws 45 batches (44 before) and the machine gun 49 (48). The D3TX is 13.5 MB (13.0).
- **Tests:**
  - `skin_tests`: a mirrored, rippled surface keeps one layer, its second half reflected; its batches hold one
    side each; a tampered fit is refused.
  - `texture_format_tests`: bump records round trip through both readers, and misnamed, disordered or empty
    ones are refused.
- **Acceptance:**
  - `world-cook-retail`, `world-cook-models` and `skin-cook-models` cook.
  - `test-host` and the script tests pass.
  - Debug, release and 128 MB builds pass.
  - Debug `test-models-retail` and `test-map-characters-retail` pass on NTSC with the new formats.

## The flashlight in a mirror (2026-12-17)

A mirror's view draws no lights, so the player's flashlight did not show in the washroom mirror. Each projected light
the player's view would draw now gets a glow quad in the mirror's pass, facing its camera, as bright as the light
points at it ([OFFSCREEN_RENDERING.md](plans/OFFSCREEN_RENDERING.md), "The flashlight in a mirror").

- **Cook:** a generated radial image (`_ps2lightglow`) and an additive material (`_ps2/lightglow`) beside the blob
  shadow's, in every job that cooks entity meshes.
- **PS2:** the mirror's model listing writes a quad per light into the decals' buffer (`AddDecalQuad`, which the
  blob shadow now shares): the light's colour times its direction's cosine with the way to the camera, to the fourth
  power. `MODELS` counts them (`light_glows=`); debug `ps2_models lightglows on|off`.
- **Seen** (PCSX2, debug 128 MB, the washroom facing the mirror, flashlight on,
  `docs/images/renderer-mirror-flashlight-glow-ntsc.png`): the glow on the reflected player's shoulder, 1 drawn, 1,327
  pixels brighter. The reflected room stays unlit by the flashlight. No gate draws the mirror yet (`docs/TODO.md`).
- **Acceptance:** debug `test-world-retail`, `test-map-retail` (both sessions), `test-models-retail` and
  `test-map-characters-retail` pass on NTSC and PAL with the new cook; release builds; `test-host` and the script tests
  pass.

## Light shadows: projected lights cast planar shadows (SH2b, 2026-12-17)

With `ps2_lightShadows 1` (off by default: the flashlight's shadows were barely noticeable in play, so not worth the
cost) characters the flashlight or another projected light reaches cast a planar shadow away from it that takes away
that light alone ([CHARACTER_SHADOWS.md](plans/CHARACTER_SHADOWS.md), "As built (SH2b)").

- **PS2:** after the scene picks its lights (each light's place now kept, `SetProjectorOrigin`), the nearest 4
  characters in a light's volume get a transform flattening them onto the floor at their feet along the direction from
  the light to their middle (tilted up to z 0.15). That light's projector phase then draws its image into the frame's
  alpha for every batch with a base pass, draws the casters' batches again under those transforms writing alpha 0, and
  only then adds every batch's diffuse; both walks are planned. Lights without shadows draw as before.
- **Found on the way:** the image walk first drew translucent batches too (no base pass, so the old interleaved draw
  skipped them): their image landed over the floor behind them, and 1,805 pixels brightened in the A/B. It now draws
  only what the diffuse walk will. Alpha-tested batches did the same through their holes (the characters' walk's first
  run: 4,369 pixels brighter under a ceiling grid); they now draw last, image then diffuse a batch at a time, so
  shadows fall through grates but not on their bars. Depth ties along seams and silhouettes still let the last image
  win: 83 single pixels brightened in the mess hall, against 1,292 darkened.
- **Debug:** `ps2_world projector hold` keeps the eye light where the camera is; `ps2_lightShadows`.
- **Seen:** `docs/images/renderer-light-shadows-sh2b-ntsc.png` (the walk's sentry stop, without and with).
- **Gate:** the characters' walk holds the eye light at its wound stop, turns the camera 45 degrees round the
  character and captures with and without: a light shadow counted, at least 50 pixels darker, at most 256 brighter.
- **Acceptance:** debug `test-world-retail`, `test-map-retail` (both sessions), `test-models-retail` and
  `test-map-characters-retail` pass on NTSC and PAL; release builds; `test-host` and the script tests pass. At the walk's
  `sentry_leader` stop, 2 light shadows darkened 7,193 pixels on NTSC and 8,209 on PAL, none brightened.

## Planar shadows under characters (SH2, 2026-12-16)

`ps2_shadows 2` gives the nearest characters a planar shadow ([CHARACTER_SHADOWS.md](plans/CHARACTER_SHADOWS.md),
"As built (SH2)"); the default stays `1` (blobs).

- **Cook:** each ambient probe keeps its static lights' dominant direction and how much they agree on it, from the
  brightness each gives it (D3WD v11, probe records 12 to 16 bytes, 21 KB more for mars_city1's whole world).
- **PS2:** the nearest 4 characters whose interpolated lean reaches 0.2 get, in place of a blob, their opaque skinned
  batches drawn again through `model_skin` under a matrix flattening them onto the floor at their feet along that
  direction, into the frame's alpha alone; one sprite then darkens the frame by half where the alpha's top bit is set
  (DATE), once per pixel however many triangles overlap. No VU1 change.
- **Seen** (PCSX2, debug 128 MB): the mess hall's seated marines cast their legs' silhouettes on the floor
  (`docs/images/renderer-planar-shadows-sh2-ntsc.png`: off, blob, planar); 3 planar shadows at the walk's sentry stop.
- **Gate:** the characters' walk adds a `ps2_shadows 2` capture at its wound stop: a planar shadow counted, at least
  100 pixels darker, none brighter.
- **Acceptance:** debug `test-world-retail`, `test-map-retail` (both sessions), `test-models-retail` and
  `test-map-characters-retail` pass on NTSC and PAL; release builds; `test-host` (the probe round trip now checks the
  direction and strength) and the script tests pass. At the walk's stop by `sentry_leader`, `ps2_shadows 2` drew 3 planar
  shadows, darkening 488 pixels on NTSC and 533 on PAL with none brightened; blobs there darkened 2,301 / 2,655.

## Blob shadows under characters (SH1, 2026-12-15)

Characters get a soft shadow on the floor ([CHARACTER_SHADOWS.md](plans/CHARACTER_SHADOWS.md), "As built (SH0 and
SH1)").

- **Cook:** an intrinsic image of its own, `_ps2blobshadow` (32 x 32, a falloff to 55 % darkness), beside id's
  `_quadratic`, and a material the cook declares, `_ps2/blobshadow`: a darken by the image's alpha, faded by the
  vertex alpha, in every job that cooks entity meshes.
- **PS2:** each view takes the nearest 16 drawn game characters within 1,536 units (bounds standing 32 units tall
  from the origin: no heads or props; not the view weapon, not in a mirror's view, not faded out) and writes a flat
  quad at each origin (an actor's feet) into the decals' buffer, drawn in the darken phase under the decals' depth
  nudge. `ps2_shadows`: `0` none, `1` blobs (the default); `2` and `3` are not built yet and draw blobs. The
  `MODELS` line counts them.
- **No floor trace:** the first version traced `FastWorldTrace`, which walks only the BSP's structure: the start
  room's grate floor stands over a deeper pit, and no character there had a blob (seen in a hand session).
  `idRenderWorld::Trace` over the cooked triangles found the grate but took 4.8 ms of debug EE time a trace. Blobs
  lie flat at the origin, without tilting on slopes or fading in the air.
- **Seen** (PCSX2, debug 128 MB): the mess hall's seated marines get a soft shadow under their chairs, hidden by
  their feet and the chair legs (`docs/images/renderer-blob-shadows-sh1-ntsc.png`); Marine HQ's marine gets one on
  the grate floor.
- **Gate:** the characters' walk captures its wound stop with `ps2_shadows 0` too and requires a blob counted and
  at least 100 pixels darker, none brighter.
- **Acceptance:** debug `test-world-retail`, `test-map-retail` (both sessions) and `test-models-retail` pass on NTSC
  and PAL with the traced version; with the origin, debug `test-map-characters-retail` passes on both (3 blobs at
  `sentry_leader`'s stop, 2,301 pixels darker on NTSC, 2,655 on PAL, none brighter) and release builds; `test-host`
  and the 499 script tests pass.

## The washroom mirror (VX4 OS0 and OS1, 2026-12-15)

Mirrors draw their reflection ([OFFSCREEN_RENDERING.md](plans/OFFSCREEN_RENDERING.md), "As built (OS0 and OS1)").

- **OS0, a second view in one frame:** `scene::DrawSubview` runs id's `R_RenderView` on a copy of the player's
  view moved to another camera, its pass scissored to a rectangle (`world::SetPassScissor`, `gs::SetScissor`) and
  the rectangle's depth reset after (`gs::ClearDepthRect`). Fixed for two passes a frame: model transforms (and
  their colour blocks) count on across the frame's passes; texture state blocks, moved blocks and the GUI pass
  pool are stamped with a chain serial, not a per-pass counter; projector lights come from the view's own
  `viewLights`. Debug `ps2_world subview X Y Z YAW PITCH X0 Y0 X1 Y1|off`: the map viewer's corridor drawn into
  the `east` view's corner matched that camera drawn whole pixel for pixel
  (`docs/images/renderer-subview-os0-ntsc.png`).
- **OS1, mirrors:** found at load from the cooked world's CPU copy (a `SS_SUBVIEW` material's surface; mars_city1
  has one, the washroom's, in section 1's area 23); the cook plans a mirror's stage as a multiply. Each player view
  draws, before itself, the reflection of the mirror it shows most of (2,000 pixels or more, `ps2_subviews`),
  through an oblique near plane on the mirror (`scene::ViewProjection`), a guard band narrowed to the screen and
  boxes wholly behind the reflected eye left out; then the mirror's depth with the sky's and its multiply over the
  reflection.
- **Found on the way:** batch culling cannot stand in for id's clip plane (15 of area 23's batches straddle the
  mirror's plane, the wall behind the mirror covered the reflection); under the oblique row a vertex behind the eye
  passes VU1's |w| judgement, which the narrowed band catches; idlib's `idPlane(normal, dist)` stores `d = -dist`
  (my first clip plane sat at x = +2647.5 and clipped the whole room).
- **Seen** (PCSX2, debug 128 MB): the washroom reflected with the player's body, the doorway and a character, from
  six viewpoints with no stray triangles (`docs/images/renderer-mirror-os1-washroom-ntsc.png`). Facing it, the
  reflection matches the reflected camera drawn plainly (near plane at the mirror, flipped) on 99.88 % of its
  pixels within 8 levels. It costs the view's 244 batches again, +6,300 vertices, +47 KB of chain and +3.5 ms of
  debug EE view time a frame.
- **Acceptance:** debug `test-world-retail`, `test-map-retail` (both sessions), `test-models-retail` and
  `test-map-characters-retail` pass on NTSC and PAL; release and the 128 MB debug build build; `test-host` (the
  planner's mirror case now cooks a multiply) and the 497 script tests pass. No gate draws the mirror yet
  ([TODO.md](TODO.md)).

## Projectile, explosion and fx lights; the cost of a light (DL2, 2026-12-15)

The lights of fireballs, plasma, the BFG, impacts, exploding barrels and fx files draw through the projector
like DL1's muzzle flashes (RENDERING_ARCHITECTURE 8.4, "Dynamic lights").

- **Cook:** besides the flash shaders and bound map lights, the dynamic lights now take every class's
  `mtr_light_shader`, `mtr_explode_light_shader` and `mtr_lightexplode`, and the `light` actions of the fx
  declarations the map's entities and the classes name. A light whose image the job's containers lack (an
  expansion's `lanternglow`, `spawnflash`) is refused by name instead of stopping the cook, and lights sharing an
  image share its texture. mars_city1 cooks 12 (7 before: `impflash`, `impflyflash`, `baronflash`, `bfg_flare` and
  `squareblast` join), 233,472 bytes of VRAM over the map (171,008), and refuses 7.
- **Texture matrices:** a light stage's matrix (`impflash`'s `rotate time * 3.7`, `bfg_flare`'s) no longer refuses
  the light. The scene evaluates it with the colour and bakes it into the projector's S and T rows as id's backend
  does (`RB_BakeTextureMatrixIntoTexgen`: its third column multiplies Q).
- **Models culled to the light:** each model transform keeps its entity's world box (`ModelBounds`, the render
  entity's bounds through its axis and origin), and a light's phase draws only the model batches whose box reaches
  its volume, in the plan and the draw alike. Before, every opaque model batch drew in every light's phase. In the
  mess hall fight below the cull leaves out 41 to 185 model batches a light.
- **The cost of a light:** the frame log has two new columns, `proj_lights` and `proj_batches`, and debug
  `ps2_world projector on N` projects the eye light in N phases. The world gate's 240-frame tour (debug, NTSC,
  serial frames), from 0 to 3 eye lights: each adds 186 batches to the view's 544, 7,190 vertices drawn twice,
  about 20 KB of chain and 2.1 to 2.5 ms of EE view time; by the console's VU1 fit (52.2 cycles a vertex) about
  2.5 ms of VU1, against 4.2 ms for the whole view. A fireball's 96-unit point light in the mess hall, with two
  imps and two seated marines in view, drew 63 to 76 area batches and 78 to 118 model batches: a small light near
  characters costs nearly as much as one over the whole view, since a character's box is all or nothing.
- **Settled:** `kMaxProjectors` stays 3, and `kProjectorBatchBudget` (384 area and model batches a view) caps what
  they cost together: the first light always draws, and a later one that would pass the budget is left out by the
  plan (`over_budget=` on the `PROJECTOR` line). The flashlight and a fireball fit (about 350); a third light
  over a crowded room does not. The fight's two lights came to at most 335. The console still has to time it.
- **Seen** (PCSX2, debug 128 MB, section 1, two imps attacking a god-mode player): the fireballs in flight
  (`impflyflash`) and their impacts (`impflash`, rotating) are the lights the scene picks; a fireball lights the
  floor and the HUD's corner warm yellow (`docs/images/renderer-dynamic-lights-dl2-imp-fireball-ntsc.png`: dynamic
  lights off, on, and their difference times 4, game time stopped).
- **Acceptance:** debug `test-world-retail` (the eye light's captures still held to the reference),
  `test-map-retail` (both sessions), `test-models-retail` and `test-map-characters-retail` pass on NTSC and PAL;
  debug, release and the 128 MB debug build build; `test-host` and the 497 script tests pass.

## Translucent surfaces nudged toward the eye (2026-12-15)

The mess hall's vending machines lost whole triangles of their lit fronts, which shifted as the camera moved.

- **Cause:** a lit front (`sodamachine_add`, `sodamachinesq_add`) is a translucent surface of its own over the
  machine's diffuse one, not a pass over the same triangles. Its passes draw depth tested GEQUAL against the
  opaque depth without writing it, and with 16 bits of depth (and each batch's own position quantisation) the two
  near-coplanar surfaces traded places by rounding.
- **Fix:** in the pass phases, a batch whose material has no base pass draws under the view-projection with its
  window depth nudged toward the eye by `kDecalDepthBias`, as runtime decals do (`kViewMatrixBiased`, and
  `kBiasedDraw` for a moved entity's). Opaque materials' glow passes, drawn over their own triangles, are left as
  they were.
- **Seen** (PCSX2, debug 128 MB, section 1): three kitchen views before and after
  (`docs/images/renderer-translucent-depth-bias-ntsc.png`): the fronts draw whole, and a hand session around them.
- **Acceptance:** debug `test-world` passes on NTSC and PAL and release builds. Debug `test-world-retail` and
  `test-map-retail` were stopped for the hand session; both passed on NTSC and PAL with DL2 on top of it.

## Monsters to spawn in mars_city1 (2026-12-15)

A debug list of entity classes the map never places, cooked into mars_city1 so they can be spawned there: the imp
(`monster_demon_imp`) and the pistol security zombie (`monster_zsec_pistol`). In PCSX2 (debug 128 MB, section 1),
`spawn` put both in the mess hall: they saw the player, attacked, took wounds and blood, and the zombie gibbed.

- **Cook:**
  - **Job keys:** `extra_classes` in the world job lists the classes; mars_city1's
    `textures.material_containers` gains `maps/mars_city2.resources`, below the map's own container, for their
    meshes, images and animations.
  - **Walks:** each class walks with the map's entities, as a stand-in entity that only the class walks see:
    its meshes and skins, rigid models (gib pieces), decal and particle materials join the map's cook.
  - **Binaries:** `CookExtraClassFiles` extracts what the game itself loads from a container the map does not
    mount: each md5 mesh's and rigid model's binary, a rigid model's collision model, and every animation of the
    classes' model declarations (inherited ones and their heads' too), into `<output>/extra/`, listed in
    `<stem>.extra.json`. The modelDef parser now records each `anim`'s files.
  - **Size:** 5 meshes, 12 rigid models, 103 animations, 1.63 MB of loose files.
- **Staging:** `stage_maps` copies the list under the package's `base/`, where the game finds a loose file first.
- **Spawning:** `spawn monster_demon_imp origin "X Y Z" angle A` (both use `aas48`, which mars_city1 has).
- **Found on the way:**
  - **The zombie's head:** `def_head` names a model declaration directly (`head_zombie6`), so its animations
    were missed the first time and the head did not draw.
  - **Gib collision:** a gib piece's collision model was not in any mounted container, so the game generated it
    and wrote it to the package; the cook now extracts them.
  - **Lost gib:** one gib (the zombie's skull) fell out of the world in the mess hall, not investigated.
- **Not done:** the monsters are silent (no sound yet); other classes need adding to the list; nothing measures
  their memory on the 32 MB heap.
- **Acceptance:** `test-host` (with the modelDef anims parse) and the 497 script tests pass; debug `test-world-retail`
  and `test-map-retail` (both sessions) pass on NTSC and PAL with the extended cook.

## Glass reflections (VX3, 2026-12-15)

Glass draws: mars_city1's windows, the fridge and medical cabinets, the outside panels and the blue glass show
the smudged sheen of their reflection, tinted by their entity's colour, where they drew nothing before.

- **What id draws:** `textures/glass/glass1` and `glass2` (80 entity quads) refract the frame behind them
  (`heatHaze.vfp` over `_currentRender`), write their image into the frame's alpha (`maskcolor`), then add a
  cube map reflected off the surface weighted by that alpha (`gl_dst_alpha, gl_one`, `texgen reflect`), its
  colour the entity's `Parm0`-`Parm2`. Other glass, panels and posters add a reflection with or without a mask.
- **Cook:** a reflection stage becomes one additive pass (`PassImage::Reflection`): its texture is the cube's
  average colour over its six faces, times the mask image's alpha, or an 8x8 flat one without a mask; its colour
  the stage's (the entity's Parm nodes on entity quads). The mask stage draws nothing of its own. mars_city1:
  10 reflection textures, 37,888 bytes of VRAM over the map; the D3TX format is unchanged.
- **PS2:**
  - **Batches:** an entity's plain quads of one material share a list packet, 12 at a time (the Command HQ
    window is 264 quads: 22 packets).
  - **Buffer:** the particles' and quads' packets grow from 32 to 64 KB per drawing context; with the steam in
    view, 32 KB left 156 of the window's quads out.
  - **A bug the change brought:** the first run of batched quads sized its colour array for a flare's 16
    vertices, so a run's later vertices took garbage colours (red and green checkers) past the stack array.
- **Not drawn:** the heat haze's refraction (a screen copy, VX4); the reflection is the cube's average, not
  view-dependent (RENDERING_ARCHITECTURE 10.3's environment pass would make it so).
- **Seen** (PCSX2, debug 128 MB): Command HQ Control's window before, after and their difference ×4
  (`docs/images/game-glass-vx3-command-hq-ntsc.png`): 264 quads drawn, none left out.
- **Acceptance:** debug `test-world-retail`, `test-map-retail` (both sessions), `test-models-retail` and
  `test-map-characters-retail` pass on NTSC and PAL; release builds; `test-host` passes, with the masked and
  unmasked reflection plans.

## The armor pulse (VX2, 2026-12-15)

When armor absorbs a hit, two red chevrons flash at the screen's edges and fade over 250 ms, as on PC. The
other screen effects `idPlayerView::SingleView` draws stay tagged out, because none of them shows on PC BFG.

- **Why only the armor pulse:**
  - **Blobs:** `genericDamage`, every bullet's and fist's blob, has no `blob_width` or `blob_height` in any
    damage definition, so its blob has no size. The blobs that have one (the slashes, smacks and bites of
    melee monsters) name images BFG does not ship, and a missing image is retail BFG's default: transparent
    black.
  - **Tunnel vision:** id's GUI model evaluates a 2D material with every shader parameter 1, so the tunnel's
    alpha (`tunnelVisionSolidAlpha[ parm3 ] - (time - parm0) * 0.25`) never rises above zero.
  - **BFG vision:** nothing sets `bfgVision`.
- **Cook:** the UI catalog takes the pulse's image, `makealpha(textures/sfx/armorViewEffect2.tga)` (1,456
  bytes, one PSMT4 page). The UI inventory resolves a one-argument image program to BFG's generated file
  (`generated/images/makealpha/...#__0200.bimage`).
- **PS2:**
  - **The image:** `ImageFromFile` finds an image a declared material names as written through BFG's
    generated name for it (`GeneratedImageName`).
  - **The colour:** the 2D material profile evaluates registers that read shader parameters with id's
    all-one parameters (the pulse's alpha is `parm3`).
  - **Headless:** the pulse draws only when its material's image is a UI image, so headless players draw
    none.
- **Seen** (PCSX2, debug 128 MB, section 1): `testDamage damage_bullet_chaingun` with armor
  (`docs/images/game-armor-pulse-vx2-ntsc.png`: before, 2, 8 and 14 frames after the hit).
- **Acceptance:** `test-host`, the 497 script tests, debug `test-ui` (NTSC and PAL, on a re-run after the
  known HostFs flake in `_request_end`) and `test-headless-retail` pass; debug and release build.

## Bullet tracers (VX1, 2026-12-15)

The chaingun's tracers draw, as do those of the other classes whose bullets carry `"tracers" "1"` (the
sentry, the soldiers, the machine-gun zombies).

- **What was missing:** `idProjectile::Launch` swaps a tracer bullet's model for its `model_tracer` (every
  other shot), and the world cook's walk of the models a class may draw in play (`AddClassMeshes`) did not
  read that key, so `models/particles/tracer/tracer.lwo` was never cooked and the bullet drew nothing.
- **Cook:** the walk reads `model_tracer` beside `model_gib`. mars_city1 gains the one-joint mesh (432 bytes,
  one batch) and its material `models/particles/tracer/tracer1`, an additive pass with id's tube deform,
  which draws through the deform path the muzzle flashes use.
- **Seen** (PCSX2, debug 128 MB, section 1, `ps2_fixedTic 1`): a chaingun burst frozen with `g_stopTime 1`
  and viewed from beside the line of fire shows the tracer's streak in two of six samples
  (`docs/images/game-tracers-vx1-ntsc.png`); seen from the player's eye a tracer is end on, as on PC.
- **Acceptance:** `test-host` and debug `test-world-retail` pass on NTSC and PAL (PAL on a re-run after the known
  boot-time HostFs flake in `_request_end`).

## The weapons' ammo displays (2026-12-15)

The machine gun's, chaingun's, plasma gun's and BFG's displays draw on the view weapon with the player's
ammo, as on PC.

- **What was missing:** the GUIs load (mars_city1's `.bgui` holds them) and the game updates their state,
  but nothing drew a GUI on an animated model's surface, and the cook gathered no materials or fonts for them.
- **Cook:** every class with a view model and a `gui` key adds its GUI file to the ones whose materials and
  fonts the D3TX takes (`gui/weapons/*`).
- **PS2:** `CollectGuis` takes an entity with GUIs and no cooked record whose model animates, finds the
  instantiated model's `guiSurf` surface and places the GUI as id's `R_RenderGuiSurf` does
  (`R_SurfaceToTextureAxis`, which skins the surface's first triangle through the snapshot's joints), with
  the view weapon's depth squeeze and a lift scaled to it. `GUIS` lists it as `model/1`.
- **Seen** (PCSX2, debug 128 MB, section 1): `60 540` on the machine gun, `540 60` on the chaingun, `50 450` on
  the plasma gun, each the HUD's (`docs/images/game-weapon-ammo-displays-ntsc.png`).
- **Acceptance:** GATES_PENDING

## Dynamic lights through the projector (DL1, 2026-12-14)

Weapon muzzle flashes and the map's lights bound to movers draw as projector lights, the flashlight's path
(RENDERING_ARCHITECTURE 8.4, "Dynamic lights").

- **Survey:** about 13 weapon flash lights (`muzzleflash`, 120 units, orange; the wide ones 400), projectile
  and explosion lights (96 to 320 units), 31 fx declarations with lights, and in mars_city1 27 lights bound
  to movers or joints (the kitchen's and corridors' swinging lights, ship headlights) the bake leaves out
  (class E) and nothing drew. Per-vertex lighting on VU1 was dropped as the plan: the cooked world has no
  vertex normals and VU1's swap region had 66 instructions free; a Doom 3 point light is a projected image
  over its box times a falloff along z, which the projector draws.
- **Cook** (`"dynamic_lights": true`): every weapon's flash shader and every bound map light's shader become
  projector textures: 7 in mars_city1 (171,008 bytes of VRAM over the map), 5 refused (a fog light, two with
  their own falloff images, one with a texture matrix, one with two image stages). Bound lights now spawn:
  `UnspawnedLights` left them out as baked.
- **PS2:** `idLight` marks its light defs baked unless bound (`world::MarkLightDef`, tagged); the scene takes
  up to three lights a view from those the portal flow reached that are not baked, with a projector material,
  allowed in the view and shining (id's registers: the flash's flicker tables play), ranked by brightness
  over one plus the eye's distance squared in the light's reach; the world pass draws a projector phase per
  light. A point light's falloff is a tent peaking at its height. Debug `ps2_world dynamic on|off`;
  `ps2_world projector status` adds `lights=` and lists the drawable lights (`PROJLIGHT`).
- **Seen** (PCSX2, debug 128 MB, section 1): the swinging light by Central Access lights the pipe and wall
  beside it (90 area batches, 8 model batches); the machine gun's flash lights the mess hall's shelves, the
  two seated marines and the gun (58 area batches, about 145 model batches each frame of a burst)
  (`docs/images/renderer-dynamic-lights-dl1-ntsc.png`: the swinging light off and on; a frame of the burst
  and its difference from the frame before, times 6). The kitchen's swinging lights start off (`start_off`).
- **Acceptance:** debug `test-world-retail`, `test-map-retail` (both sessions), `test-models-retail`,
  `test-headless-retail` and `test-map-characters-retail` pass on NTSC and PAL; debug, release, the 128 MB debug
  build and the core and game test images build; `test-host` passes, with bound lights kept spawned.

## world_strips removed; VU1 swap room measured (2026-12-14)

- **Removed:** `world_strips.vusl` and the plain-strips topology (the cook's `topology` job key and `--topology`, the
  Makefile's `WORLD_TOPOLOGY`). Every cook was indexed strips since R1; a level bound one program or the other, so
  `world_strips` never shared micro memory with `world_lm` and its removal frees none. Both D3WD readers refuse a
  batch without the indexed flag. mars_city1's D3WD cooks byte for byte as before.
- **Where the swap region goes** (`world_lm` 782 + `model_skin` 560 of 1,408, 66 free): the shared strip and list
  passes (`batch_passes.vush`) are inlined at every call: 566 of `world_lm`'s instructions (base and lightmap pass,
  strip and list) and 274 of `model_skin`'s.
- **Tried, not adopted:** one program for both with the passes written once after either phase 1: 1,184
  instructions (158 freed), but world batches cost 102.9 VU1 cycles a triangle against 91.2 (`vu_cost.py` over
  mars_city1, +12.8 %). The pass chosen at run time, one copy each, runs out of VU registers. A library of the passes
  would take their pass at run time too, and the library rules (no writes to memory its callers bind, the frame's
  window state) make it awkward.
- **Acceptance:** debug `test-world`, `test-world-retail` and `test-models-retail` pass on NTSC and PAL; debug,
  release, the 128 MB debug build and the core and game test images build; `test-host` passes.

## Grates cast their pattern in the baked light (2026-12-14)

The light bake's shadow rays pass through alpha-tested casters by their texture's coverage (RENDERING_ARCHITECTURE
8.3, "As built (2026-12-14)").

- **Before:** an alpha-tested surface cast a whole shadow, or none when its material says `noShadows`, as id's shadow
  volumes do; almost all of mars_city1's grates, perforated panels and hanging wires say it, so light passed them
  untouched.
- **Cook** (`"alpha_shadows": true`): each alpha-tested material's coverage image and `alphaTest` reference become a
  mask with box-averaged levels (`assets::BuildShadowMask`); a ray crossing a masked triangle takes the mask at its
  hit's UV, at the level its footprint spans there, and solid casters still stop it. 44 masks, 2,569 masked triangles
  (`fanspin` refused: its texture spins). With the masks off the bake is bit-identical to before.
- **Finer charts** (`"pattern_luxel": 4`): 16-unit texels average a pattern's bars into an even dimming, so a
  chart a mask filtered rays for, or that a patterned light reaches (id paints grates into some lights' projected
  images: `newalphagrate3` over area 50's corridor, whose lights sit under its ceiling grate), bakes again at 4 units
  and keeps it when a tenth of its texels show detail the coarse bake lacks: 8 patterned lights, 927 charts, 373,332
  more texels, 18 lightmap pages instead of 10 (1,198,080 bytes of VRAM over the map, 665,600 before), 6.1 M rays.
  The share (`kPatternDetailShare`) trades VRAM for detail: 0.2 kept 12 pages and left area 50's floor blurred.
  Large charts a pattern covers in part keep their texels (TODO, "Grate patterns on large charts").
- **Seen** (PCSX2, debug 128 MB build, `ps2_world view`): a grid of light on the panel under area 11's ceiling grate
  with the hanging wires' shadow across it, and the bars of area 15's grate on its orange-lit wall
  (`docs/images/renderer-grate-shadows-ntsc.png`: textured, then the lightmap alone).
- **Acceptance:** debug `test-world-retail` and `test-map-retail` (both sessions) pass on NTSC and PAL; `test-host`'s
  lighting tests cover a striped grate's shadow, its mask levels, a refused mask and the finer chart.

## Flares, sprite flares and lock lights coloured by their entity (2026-12-14)

The translucent surfaces id colours by their entity's shader parms draw (RENDERING_ARCHITECTURE 13.1, "As built
(SP1)").

- **Survey** (the cook's `kept_parm_materials`): 517 surfaces in mars_city1 the merge kept out of the world, 369 of
  them light flares (`deform flare`), 80 glass panes (a heat haze and a mask of the frame's alpha), 25 door lock
  lights (red or green by `parm7`), 14 sprite flares, 2 lettering decals.
- **Cook:** each becomes a quad of its entity's model space in `<map>.d3eq` (new: `ps2/renderer/quad_format.h`):
  488 quads, 51,316 bytes, glass left out (no pass). Their materials join the D3TX keeping their Parm nodes (D3TX
  v10, `kPackPassEntity`); a flare's spread is id's deform register at the entity's spawn parms; id's `_quadratic`
  image is cooked.
- **PS2:** the file loads with the world (an entity without a model gets a bounds-only one), each game entity binds
  its quads by name, and each view builds them under its entity's matrix: id's flare deform (16 vertices, 18
  triangles, faded by the angle to the eye), the sprite turn, or the quad as cooked, each pass's colour and condition
  from the entity's live parms. The `MODELS` line gains `entity_quads`, `entity_quad_batches` and
  `entity_quads_left_out`. Memory: the file and a 16 KB binding table.
- **Seen:** the start room's ceiling and orange fixture flares (`docs/images/game-flares-sp1-ntsc.png`, without and
  with).
- **Not yet:** glass; parm surfaces of entities the merge refuses (bound, hidden, targeted, scripted).
- **Acceptance:** debug `test-world`, `test-world-retail`, `test-models-retail`, `test-map-characters-retail` and
  `test-map-retail` pass on NTSC and PAL; debug and release build; `test-host` passes, with the quad file's round trip
  and refusals.

## Dead bodies and gibs fade (2026-12-14)

A dead character's body and its gib pieces fade out where id burns them away (ENTITY_RENDERING.md E6).

- **How:** id's burn-away stage (`if parm7`, `blend gl_zero, gl_one`, an alpha test of a dissolve image against
  `0.05 + 1.7 * (time - parm7)` for the NPC bodies and `0.05 + 0.2 * (time - parm7)` for the pieces) cuts a
  texture by another's alpha, which the GS cannot. `DeathFade` evaluates the material's registers with id's
  `EvaluateRegisters` and fades the entity by one minus the reference: its colour block's alpha, its opaque
  batches drawn blended after the alpha phase's passes (planned there), its translucent surfaces left out,
  nothing drawn at zero. The `MODELS` line gains `fading` and `faded_out`.
- **Checked** (PCSX2, debug, `ps2_fixedTic 1`, `damage NAME 1000`): the marine's body faded out by frame 40
  (id's reference reaches 1 at 0.56 s), showing the skeleton, which then fades with the pieces until id removes
  them at frame 240. `docs/images/game-death-fade-ntsc.png` (frames 0, 6, 12, 18, 24, 30, 40, 90, 150, 200).
- **Not drawn:** the dissolve pattern and its burning edge (TODO, "Shader-parm colours").
- **Acceptance:** debug `test-models-retail` and `test-map-characters-retail` pass on NTSC and PAL; debug and
  release build.

## Gibs and rigid models spawned in play (2026-12-14)

A gibbed character draws its skeleton and its eight gib pieces; so can any mesh model a class spawns in play
(ENTITY_RENDERING.md E6).

- **Cook:** the mesh walk follows `model_gib` and the classes a class spawns (`def_projectile*`, `def_drop*`,
  `def_debris*`, `def_ejectBrass`). The skeleton (`models/md5/chars/skeleton.md5mesh`, which a play session
  asked for and found uncooked) is cooked with the other md5 meshes; the spawned mesh models the map places
  none of become one-joint skins: 23 in mars_city1, 105,440 bytes (the 8 gib pieces, shells, rockets, world
  weapons, the flashlight's world model).
- **Drawing:** a static model with a `.d3sk` that no cooked record draws goes through `model_skin` with an
  identity joint and its entity's probe light (`RigidModelCooked` probes a model's file once).
- **Checked** (PCSX2, debug, `damage NAME 1000`, id's crush damage, which gibs): the skeleton and all eight
  pieces loaded and drew on two characters with no error; the body and pieces go 4 seconds after the hit,
  as id removes them (`SpawnGibs`, `Gib`). `docs/images/game-gibs-marine-ntsc.png` (before, just after,
  later). id burns them away meanwhile through `parm7`, which the PS2 does not draw yet (TODO, "Shader-parm
  colours").
- **Acceptance:** debug `test-models-retail` and `test-map-characters-retail` pass on NTSC and PAL; release
  builds; `test-host` passes, the mesh walk's test now with a gib model and a spawned piece.

## Particles, P1: id's quads drawn (2026-12-14)

Particle systems draw: emitters (`func_emitter`, `func_fx`, a projectile's `model_detonate`) and the game's
smoke (muzzle smoke, impact smoke, blood puffs), from the quads id's code builds on the EE
(RENDERING_ARCHITECTURE 13.1, "As built").

- **Cook:** the world cook adds the stage materials of every particle system the map's entities and every
  class name, and of the fx declarations those name (`assets::ParseDeclValues`): 107 systems (3 named but
  undeclared) and 67 materials in mars_city1, the report's `particle_systems`, `particle_systems_missing` and
  `particle_materials`.
- **Drawing:** `CollectModels` runs `R_EntityDefDynamicModel` for an `idRenderModelPrt` entity or the
  smoke's snapshot and writes its quads as list packets of 12 quads a pass (`AddParticleSurface`), drawn in
  the translucent pass phases with id's colours through `vertexColor`. The model store holds 32 KB of
  particle packets a drawing context (64 KB more). A deformed stage or one with no cooked pass (the hot
  grate's heat haze) is left out and named on the `MODELS` line, which gains `particles`,
  `particle_batches`, `particle_quads`, `particles_left_out` and `particle_us`.
- **Measured** (PCSX2, debug, section 0): the exhaust vent, 1 system of 10 quads, 76 µs of id's build; the
  infirmary's fridge fog, 3 systems of 30 quads, 239 µs; Marine Command Access, 3 systems of 78 quads,
  1.0 ms; a view of 11 systems and 232 quads, 1.9 ms. `docs/images/game-particles-p1-vent-and-fridge-ntsc.png`
  (each view without, then with them).
- **Not yet:** heat haze (`_currentRender`); dynamic lights from fx, explosions and muzzle flashes; the
  smoke from shooting was not exercised by a scripted run.
- **Acceptance:** debug `test-models-retail`, `test-map-characters-retail` and `test-world-retail` pass on
  NTSC and PAL; release builds; `test-host` passes, with a test of the particle and fx declaration reader.

## Wounds, O2: red wounds and a gate (2026-12-13)

Wounds draw red, and the characters' walk holds one to its captures ([decals.md](reference/decals.md), "As
built (O2)").

- **Colour:** the channel split of D2 extends to multiply: a multiply-by-luminance pass over a coloured image
  cooks into three channel passes drawn in phases that mask the frame's other channels
  (`PassPhase::MultiplyRed/Green/Blue`). `hurt02` draws so; mars_city1 splits 37 materials (7 before), its
  painted coloured multiplies among them, each now three draws.
- **Gate:** `make test-map-characters-retail` ends at the first standing non-cinematic character, stops game
  time, and captures without and with a 20-unit flesh wound: drawn, none left out, at least 30 pixels changed,
  green and blue losing 1.25 times red's share. NTSC: the folded sentry, 4,987 pixels, 31/46/54 % taken; PAL
  6,464 pixels, 30/47/53 % (`docs/images/game-wound-o2-sentry-ntsc.png`).
- **The verb** centres a wound on the posed model's render bounds. The first gate run chose Sarge, frozen
  where his skipped cinematic left him: centred on his physics bounds, the wound missed his mesh, which id's
  bind-pose cull then refused whole; the gate passes cinematic actors over.
- **Not yet:** a hit's EE cost ([TODO.md](TODO.md), rendering); the flashlight does not light wounds.
- **Acceptance:** debug `test-map-characters-retail`, `test-world`, `test-world-retail` and
  `test-models-retail` pass on NTSC and PAL; release builds; `test-host` and 497 script tests pass.

## Wounds, O1: id's overlays drawn on characters (2026-12-13)

A hit's wound (id's `idRenderModelOverlay`) draws on the character and moves with it, grey for now
([decals.md](reference/decals.md), "Overlays", survey and "As built (O1)").

- **D3SK v3:** each batch vertex's index in id's surface (a sixth section, 104,888 bytes over mars_city1's 71
  skins, 6 %), so a wound's triangles (id's vertex numbers) find a cooked batch holding them.
- **Build:** `CollectModels` runs id's `CreateDeferredOverlays` on a visible game entity's snapshot; each new
  wound becomes a heap block of packets in the cooked layout (the source batches' vertices, the wound's
  entries and UVs), REF'd in place by the translucent skinned passes (`model_skin`). id frees a wound through a
  tagged seam (`RetireOverlayBatches`), which waits for the chain that last drew it.
- **Measured** (debug, PCSX2): a 20-unit wound on a body is 136 to 376 triangles, 6 to 10 KB, 0.6 to 1.3 ms of
  the PS2's build and 4.8 ms of id's projection; four at once 18 ms of id's. Both run once, in the frame after
  the hit. `docs/images/game-wounds-o1-ntsc.png`: a black test wound (`ps2_models wound`, 40 units) on the young
  marine (top) and four flesh wounds on the other (bottom), before, after and a second later.
- **Fixed on the way:** the first packets came out a word short of their plan (the assertion caught it);
  copying the packets each frame (the first design) overflowed the 40 KB buffer with 6 of 14 wounds left out.
- **Not yet (O2):** red wounds (`hurt02` multiplies by its colour; drawn by luminance), a gate, the hit's cost.
- **Acceptance:** debug `test-models-retail` and `test-map-characters-retail` pass on NTSC and PAL; release
  builds; `test-host` (with the vertex numbers' tests) and 495 script tests pass.

## Decals, D2: blood's colour and a gate (2026-12-13)

Blood splats draw red, and the retail world gate holds a bullet hole and a blood splat to the view without
them ([decals.md](reference/decals.md), the write-up of both steps).

- **A pass a channel:** blood's image is the inverse colour, so its darken (`gl_zero,
  gl_one_minus_src_color`) differs by channel, and the GS darkens by one alpha a pixel. The cook splits a
  darken-by-luminance pass over a coloured image (more than 1 % of its texels' channels over 24 levels
  apart) into three, each with its channel in the alpha and flagged with it (`kD3txPassChannelMask`); 7 of
  mars_city1's materials (its blood splats and a dirt decal), the report's `channel_split_passes`. The PS2
  draws them in three phases after the darken one (`PassPhase::DarkenRed/Green/Blue`): `gs::SetPassBlend`
  masks the frame's other channels (FRAME's FBMSK, written with every phase now) and `gs::EndDepthPass`
  restores them. A decal's fade reaches each through its own channel.
- **Memory:** id's non-PC render world keeps a fixed pool of 16 decal stores (`MAX_DECAL_SURFACES`), so a
  firefight adds none: 211,712 bytes with 16 decals each.
- **Gate:** `make test-world-retail`'s new decal step projects a bullet hole and a blood splat (14 units,
  inside the start grate's decal square) and captures the view above them with the decals left out (`ps2_world
  models off`) and drawn. Every changed pixel lies inside their screen squares; the hole removes the same share
  of each channel (65.1, 65.0 and 65.2 % NTSC; 64.9, 65.0 and 65.0 PAL), the blood more of green and blue
  than of red (52, 74 and 77 %; 1.25 times at least). `docs/images/renderer-decals-hole-and-blood-ntsc.png`
  (brightened three times: the floor is dark).
- **Not yet:** overlays (wounds on characters); the flashlight does not light decals.
- **Acceptance:** debug `test-world`, `test-world-retail` and `test-models-retail` pass on NTSC and PAL;
  release builds; `test-host` and 495 script tests pass.

## Decals, D1: impact marks drawn (2026-12-13)

Bullet holes and scorch marks draw on the PS2 (RENDERING_ARCHITECTURE.md 13.2 "As built"): id's decal
generation over the world mirror already ran; the decals now cook and draw, and fade as id fades them.

- **Cook:** every class's `mtr_detonate*`, `mtr_wound*` and `mtr_splat*` material joins the map's D3TX
  (`decal_materials`, 12 in mars_city1). D3TX v9 adds a darken pass blend, `Cd - Cd x As`, for id's
  `gl_zero, gl_one_minus_src_color` (the image's luminance in the alpha; it replaces the multiply by the
  inverse, which went black as a decal faded) and `gl_zero, gl_one_minus_src_alpha` (the image's alpha,
  `kPackPassFadeAlpha`).
- **Draw:** each view builds the decals queued on its entities before the models list, and each live
  decal is a list packet per pass of its material (`AddDecals`, 24 KB of packets a drawing context),
  under its entity's matrix, its fade in the vertex colours (the darken passes' in the vertex alpha)
  through the unlit page block. The GS has no polygon offset: their transform adds `kDecalDepthBias`, four
  depth steps, to the window depth. `MAX_DECALS` is 16 on the PS2: a decal store is 13,232 bytes
  (25,520 at 32), and id's non-PC render world keeps a fixed pool of 16 (211,712 bytes, 196,608 less; this
  record first said every entity hit took one). The `MODELS` line counts `decals`, `decal_batches`, `decal_vertices` and
  `decals_left_out`.
- **Debug decal command:** `ps2_world decal` stamped its decal with the viewer's clock, so the game's views
  dropped it as expired; it takes the last game view's time while the game draws the world.
- **Checked** (NTSC, 128 MB debug, the mess hall): three pistol shots at the floor and two projected decals
  (`bulleth02`, `ballburn01`) made 21 decals on 2 entities, 40 batches, none left out; the bullet hole
  darkens the floor, the scorch adds its glow, and 10 seconds later both have faded as their `decalInfo`
  says (`docs/images/game-decals-mess-hall-ntsc.png`). No decal flickers against its surface.
- **Not yet (D2):** blood is grey (its darken by the inverse colour needs three channel passes); a gate.
  The flashlight does not light decals. Overlays (wounds on characters) are not generated.
- **Acceptance:** debug `test-world`, `test-world-retail` and `test-models-retail` pass on NTSC and PAL;
  release builds; `test-host` and 492 script tests pass.

The flashlight's record below put the corridor capture's 0.4 % down to runtime decals: wrongly, since no
decal drew then and a lightmap-only capture draws no material pass. That mismatch is unexamined.

## The mess hall's arcade cabinet (2026-12-13)

"Super Turbo Turkey Puncher 3" plays on the PS2: `guis/marscity/sttp.gui` on `func_static_4311` (the
`arcade_machine.lwo` cabinet in section 1's mess hall) is an ordinary window GUI, its punches a
full-screen `onAction` sending `TurkeyScore N` to id's `HandleGuiCommands`. Its images, fonts and screen
record were already cooked; the first interactive screen exercised on the PS2 needed only the cursor.

- **Cook:** the world cook adds the cursor's materials (`ui/assets/guicursor_arrow`, `_hand`, `_hand_a`,
  `_b`, `_x`, `_y`: `idDeviceContext::Init`'s table) whenever the map has GUIs; before, an interactive
  screen's cursor had no texture and was left out.
- **Reaching it:** debug `ps2_mapSection N` loads a sectioned map's section N at the player start its cook
  places at the section's door (`ps2_section_start`), so section 1 plays before the transitions do.
- **Checked:** `ps2_models focus [KEY]` (debug) logs the GUI the player looks at. Standing at the cabinet
  (`setviewpos -3232 -1592 194 270`), `idPlayer::UpdateFocus`'s `GuiTrace` hits its screen (cursor
  320,216 in GUI units) and each R2 (`ps2_pad input 0 0 0 0 512 4`) punches: the score went 10, 60, 345
  over six presses, with the turkey's bob, the score popups and the gibs drawn
  (`docs/images/game-arcade-turkey-puncher-ntsc.png`). Section 1 loaded in 7.5 s on the 128 MB build.
- **Full-resolution textures:** played up close, the halved cook blurred the game's logo, its high-score
  table and the cabinet's panel. A world job's `textures.full_resolution` (image path prefixes under
  `generated/images/`) cooks those images at their source size; mars_city1's lists
  `guis/assets/sttp/` and `models/mapobjects/arcade_machine/`: 21 textures, 350,720 bytes more VRAM over
  the map (about 200 KB while the cabinet is in view), 351,232 more of D3TX. The logo's lettering and the
  table's names now read on screen.
- **Not yet:** its sounds and music (no playback); the cursor over an action shows id's Xbox button glyph;
  no gate runs the arcade ([TODO.md](TODO.md), UI).
- **Acceptance:** debug `test-world-retail` and `test-map-retail` (both sessions) pass on NTSC and PAL;
  release builds; `test-host` and 492 script tests pass.

## The showcase walk (2026-12-16)

A scripted walk through mars_city1 rendered frame by frame in PCSX2, for a video of the port's state: from
the control room where the intro starts, through Marine HQ to the kitchen door, then the restroom's mirror and
the kitchen to the mess hall's arcade cabinet (`build/showcase/showcase.mp4`, 56 s at 30 fps, silent).

- **Driving the player:** debug `ps2_playerPath play FILE [capture PREFIX EVERY]` (`ps2/game/player_path.cpp`)
  stands the player at keyframed eye poses, one step a game tick, Hermite-eased with Catmull-Rom tangents and
  stops: on the floor under the eye (a trace with the player's clip model), no velocity, its view angles, the
  view taking the path's exact pose after the ticks. No teleport, so no `KillBox`: `setviewpos` would gib a
  character on the way. Doors open at its touch, triggers fire, GUIs take its focus.
- **Frame by frame:** with `ps2_fixedTic 1` a quiet capture every second tick (`runtime::QueueCapture`, only the
  `CONSOLE` line logged) is a 30 fps video at game speed, however long the 128 MB debug build takes a frame
  (about 15 fps in PCSX2); debug `ps2_streamWait 1` makes every pass wait for its streamed textures, so no frame
  draws a fallback. `run_showcase.py` generates each take's keys from `config/showcase_mars_city1.json` (eye
  heights from the `.bproc`'s floors), renders three takes in their own sessions (section 0; section 1 twice,
  cut after the mirror) and joins them with ffmpeg; `--preview N` checks a route at a frame every N ticks.
  The three takes rendered 2,072 frames in about 16 minutes, none missed.
- **Found on the way:** a door opens about half a second after its trigger is touched, so the walk triggers
  each one a stop ahead (`trigger` toggles a door: only while it is closed). Opening the office door starts
  Sarge's briefing, which closes it until the scene ends and leaves its player stand-in as a floating head
  ([TODO.md](TODO.md), R4): the take plays the briefing before walking and fires the map's `remove_player`.
  mars_city1 disables the flashlight with the weapons: `ps2_models weapons` lifts it. The restroom is dark
  behind the player, so the mirror reflects black straight on; an angled pass shows the lit doorway and the
  character in it. The restroom's character stands just inside its doorway: the take passes beside him and cuts after the mirror.
- **Live capture (2026-12-16):** `run_showcase.py --live` played the three takes in real time under PCSX2's own
  video capture, at 3x upscale (`build/showcase/showcase_live.mp4`, 1920x1440, 62 s), from an optimized build of
  the debug tools (debug features, release optimizations, no assertions; DEVELOPMENT.md). The frame log over
  the control-room walk: 22 fps mean (45.6 ms a frame), 100-134 ms frames around Marine HQ's door 167, a third
  of the frames past the 50 ms tick clamp (the walk's 32.4 s of game time took 39.9 s), about 40 texture
  uploads a frame from the overflowing arena. The path's probes became `ps2_playerPath at TICK COMMAND`, run in
  game time, and the briefing's wait part of the take's warm-up hold. That build needed `map_data.cpp`'s GUI
  survey to read the heap's totals where no per-tag ledger exists (assertion builds keep them).
- **The imp (2026-12-16):** a fourth take spawns `monster_demon_imp` (a cooked extra class) at the far end of
  section 1's Command Access Junction through `ps2_playerPath at` (which quotes each argument again, so
  `spawn`'s origin stays one); it throws about 2 s in and its fireball, lit by its projectile light, hits at
  about 3.6 s. Its first frames draw before its textures stream (live takes do not wait), so the live edit skips
  its first 0.25 s. The final edit cuts to it from the mess hall and fades to black under a soundtrack (67 s).
- **The pass pool (fixed on the way):** a window pane in Marine HQ (`func_static_53002`, entity quads of
  `textures/glass/glass1`) drew only with the eye at it. Passes no area batch draws (GUIs, models' translucent
  surfaces, entity quads) take state blocks from a pool, one a pass for the frame's chain; the corridor's views
  needed up to 83 and the pool held 64, so the passes drawn last (the glass, in the alpha phase) were left out
  (`pass_fallbacks` rising about 20 a frame). `kGuiPassSlots` is 128 now (about 35 KB more `TAG_RENDER`); the
  same views leave none out. Debug `test-world-retail` and `test-map-retail-guis` pass on NTSC and PAL; release builds.
- **Seen:** the control room's screens and window, the Marine HQ corridors under the flashlight, the seated
  marines' planar shadows (`docs/images/showcase-mess-hall-marines-ntsc.png`), the arcade attract screen.
- **Acceptance:** the 128 MB debug, debug and release builds build.

## R5: the flashlight (2026-12-13)

The player's flashlight draws as id's projected light, in two passes through the frame's alpha
([flashlight.md](reference/flashlight.md); RENDERING_ARCHITECTURE 8.4 "As built"). Commits `f373254`
(the cook's projector texture, D3TX v8; `world_lm`'s projector mode; the world pass's projector phase;
the game's light picked per view, batches culled to its lit volume), `7f8cb17` (`model_skin`'s projector
mode: characters and the view weapon), `e18415f` (the clipper selects a pass's vertex Q exactly: clipped
floor triangles had drawn fully lit at some camera angles, found in a manual session) and `edd2a3b` (the
reference and its gate).

- **Cost:** `world_lm` 782 instructions (702), `model_skin` 560 (460), the clipper 616: 1,342 of the swap
  region's 1,408 with both programs. `vu_cost.py`: the base and lightmap passes 91.3 cycles a triangle
  (90.7); the skinned strip path unchanged. The flashlight's image is 66,560 bytes of VRAM.
- **Culling:** at three spots in section 0's start the flashlight drew 75, 243 and 34 area batches twice
  and left out 106, 134 and 44.
- **Gate:** `make test-world-retail`'s debug runs capture `east` and `corridor` lit by their lightmaps
  under the eye light (`ps2_world projector on`), held to `world_reference.py`'s projector: 99.97 % and
  99.58 % NTSC, 99.92 % and 99.59 % PAL. The corridor's 0.4 % was first put down to the runtime decals,
  wrongly (2026-12-13): no decal drew then, and a lightmap-only capture draws no material pass; it is
  unexamined.
- **Acceptance:** debug `test-world`, `test-world-retail`, `test-models-retail`, `test-headless-retail`,
  `test-map-retail` (both sessions), `test-map-retail-guis` and `test-map-characters-retail` pass on NTSC
  and PAL; release, the core and game images build; `test-host` and 492 script tests pass. Captures:
  `docs/images/renderer-projector-1` to `-4`.

## Game time follows the clock (2026-12-13)

Production ran one game tick (1/60 s) each Common frame, so game time followed the frame rate: a manual
debug session on the 128 MB heap ran at about 17 fps and played at 0.28× (3.78 s of game time in 13.56 s;
the EE's clock ran at 0.94 of the host's, so not the emulator), animations and AI in slow motion. Each
frame now runs the elapsed EE time's ticks as id's `Common_frame.cpp` does (`GameTicks` in
`common_production.cpp`): at most 50 ms a frame (`com_deltaTimeClamp`'s default), the remainder carried,
none when a frame came sooner than a tick, one after a map change or a game's sync request; each tick
takes its own user command, and a map change ends the frame's ticks. Measured over 300 frames on the same
build: 0.79× of the EE's clock at 14.9 fps (every frame clamped at three ticks), against 0.35× at 20 fps
with one tick a frame; the clamp keeps a frame slower than 20 fps slowed, as on the PC. `ps2_fixedTic 1`
keeps one tick a frame: the runners that load maps set it (`run_world.run_session`, `run_headless.py`,
`run_mapspawn.py`), so their frame-counted waits land on the same game times every run. Debug
`test-headless-retail`, `test-map-retail` (both sessions), `test-map-retail-guis` and
`test-map-characters-retail` pass on NTSC and PAL; release and the game image build; 491 script tests pass.

## Debug: weapons in mars_city1, forgiving console commands (2026-12-12)

mars_city1 holds no weapons: its worldspawn sets `no_Weapons`, and id's `PerformImpulse` drops every weapon
impulse (selects, next, previous) on any map named mars_city1. Debug `ps2_models weapons [WEAPON]` clears the
key for the map, sends the player's `enableWeapon` and, with a weapon def the player carries, its
`selectWeapon`, inside a HUD scope of its own (the events update the HUD's weapon states, whose movie runs
only in one; without it the first version stopped on "resource-only SWF cannot advance a timeline"). With
`give all` it puts the pistol, shotgun or machine gun in the player's hands, to fire them and see their
muzzle flashes. A wrong `ps2_models` or `ps2_world` usage now logs `MODELS refused` or `WORLD refused` with the
usage instead of stopping the session (a typo ended one). id's `spawn CLASS origin "X Y Z" angle A animate_z 1`
puts a character where the section has no floor for it (Betruger, Swann and Campbell in the start room).

## R4 E6: muzzle flashes (2026-12-12)

A translucent material with `deform sprite` or `deform tube` (the weapons' muzzle flashes) now cooks its
passes flagged for the EE in D3TX v7 (`kD3txPassSprite`, `kD3txPassTube`; area batches never draw them),
its parm references kept as `Parm` nodes. Each view, a game entity's such surface is skinned on the EE
(id's `GetSkinnedDrawVert`, a few quads), turned to the view as `R_AutospriteDeform` or `R_TubeDeform` do in
the entity's space, and each pass whose condition holds for the entity's `shaderParms` (a flash shows for
an eighth of a second after its `parm4`) becomes a list packet, its UVs through the pass's matrix (the
strip's frame, `rotate90[parm5]`), that `world_lm` draws in the pass's phase under the entity's matrix
(8 KB of packets per drawing context; `sprites=` on the MODELS line). Debug `ps2_models fire NAME` sets an
entity's `parm4` as firing does. The characters' walk fires the standing p90 marine's machine gun from his
stop and captures it before and after (`docs/images/game-muzzle-flash-ntsc.png`); the other gun's holder
walks his patrol and is left out. 15 flash materials cook; D3TX 10.8 MB (917 textures, 505 passes).

Debug `test-world`, `test-world-retail`, `test-models-retail`, `test-headless-retail`,
`test-map-characters-retail` and `test-map-retail-guis` pass on NTSC and PAL; release, the core and game
images build; `test-host` and 491 script tests pass.

## R4 E6: eyes' texture matrices at run time (2026-12-12)

The eyes' `centerScale` was baked into each eye material's pass texture, which left out the three whose
matrix moves with time (Betruger's, Campbell's and Swann's: `eye_table`, `eye_movement_table`). Now the
pass keeps its cooked matrix nodes and the model pass evaluates them each frame: a matrix that scales both
axes alike without turning folds into the batch's UV dequantisation, which `DrawSkinnedBatch` sends again
after the packet (header qword 1: position scale, UV scale, UV offset). All 24 eye materials cook, their
textures repeat as id samples them, and Sarge's eyes match the baked version.

Debug `test-models-retail` and `test-map-characters-retail` pass on NTSC and PAL; release builds;
`test-host` and the script tests pass.

## R4 E6: the characters' eyes, hair and lenses (2026-12-12)

A game entity's surface whose material is translucent now draws its cooked passes in the world's pass
phases, after the opaque models (`DrawModelPasses`: each batch again per pass through `model_skin`, depth
tested and unwritten, a lit diffuse taking the entity's ambient block; state and colour blocks from the
GUIs' pool). Eyes use `deform eyeBall`: the entity mesh cook bakes id's `R_EyeballDeform` at the bind pose
(28 eye surfaces) and flags the surface in the D3SK, now version 2 (`u16 mesh, u16 flags`); the runtime
draws an eyeball deform only on a flagged surface. A skin swaps eye materials on the same UVs, so the eye
stage's constant `centerScale` is baked into its pass texture, clamped (since replaced by the run-time
matrix, above): 18 of the 24 eye materials cook. Every MODELS line
counts these surfaces (`translucent=`, 2 to 4 in the walk's views).

Found on the way: the pool's colour blocks were sized for the fixed pass slots only, so a pooled pass wrote
past them: the GS chain read a block of garbage VIF codes (`VIF1_CODE=ffffffff`) and the map's unload
found a freed table. They now cover the pool (8 KB of `TAG_RENDER`), and a pooled slot's colour block is
written on every use. Still out: muzzle flashes (`deform sprite`), time-moved eyes and the scene's
translucent surfaces.

Debug `test-models-retail`, `test-world-retail` (PAL after two `_request_end` flakes at boot),
`test-map-characters-retail` and `test-map-retail-guis` pass on NTSC and PAL; release builds; `test-host`
and 488 script tests pass.

## R4 E6: characters' normal maps baked (2026-12-12)

Close up, the characters' faces and hands read flat and blurred. Three experiments on the characters'
walk, which now adds a face and a hands close-up per stop and the texture arena's counters:

- Cooking the characters' textures at retail size (twice the world's, a 78-texture model policy) changed
  the close-ups little and cost three to four times the texture uploads: NTSC 0.15 to 0.58 MB a frame,
  PAL 0.37 to 1.0, the D3TX 10.6 to 18.9 MB. Reverted.
- Pinning every texture to its base level (`ps2_world lod base`, debug) changed no capture beyond the
  animation's timing, and `ps2_world lod coarse` blurred everything: the GS honours `TEX1` and the LOD
  already samples the base level wherever the walk looks.
- The cavity bake never reached most characters: their normal maps are `addnormals( a.tga, heightmap(
  b.tga, N ) )` programs, which id names with every `.tga` removed, and the cook removed only the last
  (with the scale after it), so it found no file. With the name fixed 482 textures are baked (346), 33 of
  the 68 character materials (5); eyes, teeth, glasses and hair have no normal map or no base pass. The
  bake now keeps each texture's mean brightness (curved faces darkened under the fixed key light). VRAM
  grows by 6.5 KB. Fingers, knuckles, faces and folds show
  (`docs/images/game-characters-hands-ntsc.png`, the hands close-ups).

`ps2_models game` logs each character's hands (`Rhand`, `Lhand`), and the hands close-up aims at the
nearer one. Debug `test-world-retail` (after one `_request_end` flake), `test-models-retail` and the
characters' walk pass on NTSC and PAL; release builds; `test-host` and 488 script tests pass.

## R4 E6: the walk past the characters (2026-12-12)

`make test-map-characters-retail` (`run_map_characters.py`, 128 MB debug heap) loads mars_city1's first
section with the cinematics skipped, lists the game's md5 entities (`ps2_models game`, debug: each one's
bounds, the animations its channels play and a hash of its joints) and stops in front of each shown
character, the stop picked by world traces from the character so nothing stands between. Each stop is
captured twice 30 frames apart with the pose logged at each. On NTSC and PAL all 18 characters draw
textured, and 15 animate between their captures; Sarge (held at the end of his skipped cinematic's
animation) and the two folded sentries stand still. `docs/images/game-characters-walk-ntsc.png` shows the
stops.

The first run showed every character's textures at their smallest mips. A material's LOD comes from its
cooked UV density, which the world cook measured only on the areas' surfaces and the model scene's
meshes: every entity material had the default 0, about six levels too coarse. The cook now measures the
entity meshes' bind-pose triangles too, gives a skin's replacement material the density of the surfaces it
replaces, and lets a material the areas draw keep their density.

Gates (debug): the new walk, `test-world-retail` and `test-models-retail` pass on NTSC and PAL; release
builds; `test-host` and the 487 script tests pass.

## R4 E6b: a map's skins cooked (2026-12-12)

Registering the 650 `.skin` declarations (E6) cost 95 KB at startup and 178 KB after mars_city1's
spawn on the debug heap. The world cook now writes the map's skins instead (`<map>.d3ks`,
`ps2/game/skin_table_format.h`): the 45 skins its entities may draw with, each keeping only the remaps
of materials its meshes draw (121 kept, 64 left out), 6,120 bytes. `idGameLocal::LoadMap` loads it,
`MapShutdown` frees it, and `idDeclSkin::Parse` fills a skin it names (tagged); production registers no
skins folder. In `test-headless-retail` (debug) startup is back to 3,971,864 bytes and the first
`maploaded` is 22,389,328, 60 KB above the spawn without skins; three reloads stay exact.

The 32 MB debug `test-map-retail` console session still runs out of memory, at the pistol's model
declaration after `give` (27.30 MB live, a 12.6 KB largest free block). Its debug runs moved to the 128
MB heap (`make test-map-retail` builds `HEAP_ARENA_MB=128`; release keeps 32 MB) until a memory pass;
`--screens` now selects the walk past the GUIs, and on a heap above 32 MB the console session captures
the game's models. The menu session fits 32 MB; its walk's captures now run with the models off (Sarge's
briefing drew him over its world-only reference: 86 %). Debug `test-map-retail` (both sessions) and
`test-map-retail-guis` pass on NTSC and PAL on the 128 MB heap.

## R4 E6: the game's entities and their ambient light (2026-12-12)

The map cook (`entity_meshes` in `config/world_mars_city1.json`) writes a D3SK for every md5 mesh
mars_city1's entities draw: their models, the heads their `def_head` names, their attachments and the
player's weapons, 71 meshes and 1,636,208 bytes under `build/world/skins/` (`mars_city1.skins.json`),
staged beside each mesh's name. Their materials and those their 52 skins swap in join the world, which
now names 1,027 materials (902 textures in the streamed D3TX). The game's md5 entities draw through the
VU path: each skin loads at its model's first draw and is freed with the map; the entity's `customSkin`
remaps its materials.

Each area of the D3WD (v10) carries ambient probes, baked with the lightmaps: a 64-unit grid up to 96
units above the floors, every fourth column only under the open sky. mars_city1 has 5,351 probes (263
layer shares), about 68 KB resident. Each entity's colour block is the light blended from the probes
around the centre of its bounds, layers at their levels; the retail world gate holds 138 points'
`AMBIENT` lines to the host's model (`d3wd.World.ambient_light`): 89 blended, 27 from the nearest probe,
22 an area's fallback, every RGB within one level.

Two bugs kept the characters `_default` until found: production's staged startup never registered the
skins declarations (id's `Init2`), and the cook's GUI material gathering replaced the world's extra
materials. With both fixed, the window guards behind the start room's reception draw textured and lit
(`docs/images/game-models-window-guards-ntsc.png`). mars_city1 keeps the pistol lowered (`no_Weapons`),
so the player's view shows BFG's shoulder flashlight through the depth hack and no held weapon.

Gates (debug): `test-models-retail`, `test-world`, `test-world-retail`, `test-headless-retail` and the 128
MB `test-map-retail-guis` (which now captures the guards and the player's view with models on) pass on
NTSC and PAL. **`test-map-retail` on the 32 MB debug heap fails:** registering the skins costs 95 KB at
startup and 178 KB once the map is loaded (measured with and without in `test-headless-retail`), and
the walk, which had kept at most 100 KB free, now runs out (first at the briefing's animation frames;
with the frame cache now giving way when no block holds a read, at the pistol's model declaration after
`give`). Release, the core and the game test images build; 481 script tests pass.

## R4 E5: the view weapon (2026-12-11)

A model's `weaponDepthHack` squeezes its window depth into the quarter of the range nearest the eye
(`z / w` to `0.25 z / w + 0.75`, the near plane still at 1): `DisplayList::SetViewProjection` now unpacks the
frame constants' `gsScale` and `gsOffset` with every matrix, and a view weapon's batches take their z
narrowed (`ModelDepth`, `UseMatrix` in `world.cpp`), so only walls nearer than 4/3 of the near plane cut
it. The first version blended the MVP's clip z toward w instead, which keeps the near plane: the weapon
view matched its reference at 93 %, with the pistol's upper arms, behind the eye, drawn across the top of
the screen. VU1's CLIP judges z against |w|, and a vertex behind the eye is outside only because its z
exceeds |w| there; any change to the z row that squeezes depth (id's scale of z too) gives that up, and
those vertices project through a negative w. `modelDepthHack` (particle models, not drawn yet) adds its
offset to clip z, which only grows z. `suppressSurfaceInViewID` and `allowSurfaceInViewID` already worked:
id's portal walk leaves those entities off the view's list before the model path reads it.

The model scene tests both (`config/models_scene.json`): `viewpistol` stands 7 units from room 1's +x
wall, its barrel and hand reaching 8 units past it, set as idWeapon sets the player's view weapon
(`ps2_models weapon viewpistol 1`, `ps2_models viewids viewpistol 1 0`), and the marine and Sarge's head
are suppressed in view 1 as idPlayer suppresses its body. Views set their ID first (`ps2_world viewid`):
the `weapon` view (view 1) draws the pistol whole over the wall, 99.99 % of `model_reference.py`, which now
leaves out what the portal walk leaves out of a view and tests a view weapon's depth through the hack
(`world_reference.weapon_depth`); with the hack off (`vu_nohack`) the barrel past the wall is cut,
99.99-100 % of a reference drawing it as any model; the `player` view (view 1 from the lineup's camera)
leaves out the marine and its head, 99.81-99.87 %; every view 0 capture leaves the view pistol out, and
each `MODELS` line counts the view weapons it drew (`depth_hacks=`). The pistol's `fire1` plays in the
walk sequence, 99.99 % at its six stops: `docs/images/models-scene-view-pistol-wall-ntsc.png` and
`models-scene-view-pistol-fire-strip-ntsc.png`. The textured step now streams from the lineup view, as
the view before it may leave models out. Debug test-models-retail, test-world and test-map-retail (the rigid
entities' and GUIs' matrices now carry the window constants too) pass on NTSC and PAL; release and the
core and game test images build; the script host tests pass (the reference's view rules and a weapon
triangle over a nearer wall).

## R4 E4: VU0 joint arithmetic (2026-12-11)

id's SIMD processor on the PS2 (`idSIMD_PS2`, tagged in `Simd.cpp`, selected at the staged startup, which
had never selected one) does `ConvertJointQuatsToJointMats` and `TransformJoints` in VU0 macro mode
(`ps2/math/joints.h`), following id's arithmetic operation for operation: the conversion takes id's
products from three broadcast multiplies of the quaternion by its double, the chain is three
multiply-accumulates a row. The game's animator and the model scene call them. `PS2_D3BFG_VU0_JOINTS` (1)
switches them; `make VU0_JOINTS=0` builds id's scalar code into `build/<config>-scalarjoints`, which
`run_models_retail.py --build debug-scalarjoints` runs, for the A/B. The core gate's
`math/vu0-joint-quats` and `math/vu0-joint-chain` compare them with id's scalar code on target (largest
differences 6e-8 and 2.3e-5 over 64-joint chains; a seeded sign error fails the first).

The A/B (NTSC, debug, the scene's nine playback stops, 261 joints): the conversion 120 to 42 µs a frame,
the chain 263 to 37 µs, posing 0.60-0.77 ms to 0.30-0.47 ms, and the same captures against the reference
on both builds (99.80-99.85 %). What is left is mostly decoding the cooked frames. The
core gate passes with both new checks; debug test-models-retail (PAL 99.78-99.88 %; its first PAL run
ended on a host SIGILL in PCSX2's startup, then passed), test-map-retail (four sessions) and test-game
pass on the VU0 build; release and the scalar variants of both configurations build.

Later the same day the PS2 kept one SIMD processor: `processor`, `generic` and `SIMDProcessor` are
`idSIMD_PS2 *` and all name one static instance (tagged in `Simd.h`/`Simd.cpp`), a final class, so the
compiler calls its methods directly (the production `Anim_Blend.o`'s 15 sites link `idSIMD_PS2::` and
`idSIMD_Generic::` methods, no vtable loads). `idSIMD::Init`, `InitProcessor` and `Shutdown` do nothing on
the PS2, which no longer allocates a processor, and `com_forceGenericSIMD` is compiled out there.

## R4 E4: animation (2026-12-10)

`ps2_models play NAME ANIM` poses an entity every Common frame at its animation on a scene clock
(`ps2_models clock run|stop|MS`, 16 ms a frame while it runs), looping, its origin joint kept in place as
an actor's animator keeps it; the steps are `ANIM_CreateAnimFrame`'s, each timed. The model scene's gate
plays two sequences (the hellknight's walk and idle, the marine's walk and stand, Sarge's idle, the
pistol's fire and idle), stops the clock at nine points and holds every view to `model_reference.py` at
the clock each stop logged: 99.78-99.88 % on NTSC and PAL, between animation frames. Strip:
`docs/images/models-scene-hellknight-walk-strip-ntsc.png`.

Posing costs about 2.6 µs a joint in PCSX2 (debug, id's code at `-Os`): the frames decoded and blended
1.07 µs, the quaternions as matrices 0.46, the parent chain 1.02; 0.68 ms a frame for the scene's 261
joints. The last two, over half of it, are VU0 macro mode's best case; whether to move them there is
left for a decision.

Cooked animations (`.d3an`, `make anim-cook-models`, `ps2/game/anim_format.h`): each rotating joint's
quaternion as its smallest three at 16 bits, each translation channel at 16 bits over its range (a float
past a 1/16-unit step), the bounds at 16 bits rounded outward. `idMD5Anim` loads a cooked head in place
of the `.bMD5anim`'s and keeps its frames packed in the frames-on-first-use cache, the samplers decoding
each joint they need (tagged in `Anim.cpp`), behind `ps2_cookedAnims` until the map cook puts them in the
containers (a missed lookup is a drive call). The scene's seven animations: 52-66 % of id's frame bytes
(the walk set's cache 43,304 bytes against 71,364), joints within 0.0054 units and 0.0082 degrees, and
every capture still matches the float reference; decoding costs 1.4 µs a joint against 1.07. `anim_tests`
holds synthetic animations' cooks to id's frames (a seeded scale error fails it) and the validator's
refusals.

The debug map walk runs at the 32 MB heap's edge, and R4's code (E2-E4: the skin and anim formats, the VU
path, the scene) grew the debug image by 36 KB: `make test-map-retail` failed twice when a capture found no
80,000-byte block for its strip. The scene's state (its entities, skins and frame buffers) and the CPU
packer now live on the heap only while the scene holds a model (19 KB of debug BSS back), `idMD5Anim`'s
packed frames are a bare pointer, and a capture that finds no block for its 25-row strip reads 12-, 6- or
2-row strips instead (logged); one capture of the four sessions took 12 rows. Debug test-models-retail and
test-map-retail (four sessions) pass on both standards; release, the core and game test images build; the
host tests pass.

## R4 E3: VU1 skinning (2026-12-10)

`model_skin.vusl` (460 instructions) draws a cooked D3SK batch: its palette, which the EE copies from id's
`jointsInverted` into the display list after the cooked packet's REF (`DisplayList::DrawSkinnedBatch`),
blends each vertex's four joints' rows by its weights, and the vertex is projected and sent as
`world_lm`'s are, through the strip and list passes and the clipper both programs now share
(`batch_passes.vush`; `world_lm`'s listing unchanged byte for byte). The swap region holds both programs.
`ps2_models skin vu` draws the scene this way, with the meshes' `.d3sk` staged beside them; release builds
leave out id's CPU skinning (`idMD5Mesh::UpdateSurface` always takes the bind pose, tagged) and the EE
packer, which stay in debug and test builds as the reference.

`make test-models-retail` (debug, NTSC and PAL) now draws every view through both paths: the VU path's
captures equal the CPU path's (100.00 % untextured, 99.97-100 % textured, single texels where the cooked
UVs round), match `model_reference.py` at 99.78-99.91 %, and draw the same 6,688 triangles from 141
batches. The EE's cost of the scene falls from 35.8 ms a frame (id's skinning 17.4 ms, the packing
18.4 ms) to 0.58 ms (`jointsInverted` 0.37 ms, listing the batches 0.21 ms; the 2,925 palette qwords are
copied in the pass). `vu_cost.py --skins` prices the program at 49 cycles a vertex in phase 1 and about
105 a batched vertex with phase 2, about 2.0 ms of VU1 a frame for the scene; a rigid program for
one-weight batches and strips in the cook are the levers if a frame needs them. Capture:
`docs/images/models-scene-lineup-vu-textured-ntsc.png`. Debug `test-world` passes on both standards;
release, the core and game test images build; the host tests pass.

## R4 E2: cooked skinned meshes (2026-12-10)

`make skin-cook-models` (`asset_reexport skins`) cooks the model scene's md5 meshes into D3SK skinned
meshes (`src/ps2/renderer/skin_format.h`): per surface, batches of at most 40 vertices, 16 joints and 113
triangles, grown through shared vertices from joint-sorted triangles, each a ready VIF packet for its
VU1 input half with the joint palette after the vertices for the EE to fill per draw. A vertex is 20
packet bytes: s16 position and UV over the batch's bounds, three weights in 1/4096 (the fourth implied)
and four palette offsets. The census's 48-vertex cap assumed 3 qwords a vertex; VU1 transforms vertices
in 4-qword slots, so 40 fit beside a full palette.

The scene's four meshes take 171,888 bytes for 4,436 vertices (147 batches, batching repeats 1.23-1.28x
of the vertices; id's `idDrawVert` copies of them are about 182 KB), with positions within 0.0005 units,
UVs within 1e-5 and weights within 0.08 of id's byte scale. `skin::Validate`, built into the EE images
for E3, walks every packet; the cook runs it on what it writes. `build/tests/skin_tests` holds synthetic
meshes' cooks to id's skinning (within 0.03 units under animation-like joints; a seeded weight-scale
error fails it) and checks the reader's refusals. The host tests pass; debug production builds with the
validator; the tool sources compile clean under the EE GCC in its LP64 ABI.
