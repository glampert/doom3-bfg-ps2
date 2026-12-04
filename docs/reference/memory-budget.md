# Memory budget: dated measurement history

This file holds the dated per-slice memory measurements and ledgers moved out of
[the memory-budget rule](../../.claude/rules/memory-budget.md), which keeps the current
summary. Earlier ledgers are history, not current budgets.

Doom sections retain the measurements of their dated implementation slice. The
authored UI sections are historical: that movie and its page cache were removed on
2026-10-29 ([note](#authored-ui-removal-2026-10-29)). The latest retail ledgers are in the
sections after the 2026-10-20 one; the retail boot and UI format measurements are in
[the 2026-10-20 budget section](#retail-boot-and-ui-formats-2026-10-20), and the
converted textures that replaced retail page streaming in
[the paletted UI section](#converted-retail-ui-textures-2026-10-20), with the menu
glyph sets, the console charset, the drawn shell, the glyph rectangles and the native
shell menu added in
[their own sections](#pre-rendered-menu-glyphs-2026-10-22); current
aggregate status is in [PORT_STATUS.md](../PORT_STATUS.md). Earlier
production sizes and live ledgers must not be used as current budgets. Quake figures
remain separately labeled reference observations.
The newest startup ledgers and `PT_LOAD` figures are in
[the 2026-10-31 section](#bss-cuts-event-maps-and-developer-cvars-2026-10-31).

Debug `PT_LOAD` depends on where the SDK is installed: asserts in ps2sdk's inline
`packet2_chain.h` and `packet2_vif.h` embed its absolute path through `__FILE__`. The same
sources built against a deeper SDK path measured 256 bytes more (2026-10-19). Compare debug
sizes within one install only; release builds carry no such paths and match across installs.

## Doom foundation baseline

The sole C/newlib arena is dlmalloc; `src/ps2/system/heap.*` adds exact requested/backing
accounting using Doom tags. Unsized free uses the allocation's metadata, and constructors
before `main` are included. The complete validation table is in
[PORT_STATUS.md](../PORT_STATUS.md).

The separate production console boot measured on 2026-10-11 UTC retains 10,863,078 /
11,282,726 fixed `PT_LOAD` bytes (debug/release). Native game/console startup requests
1,845,319 bytes, with 1,942,752 backing in 2,384 allocations. Live console input peaks
at 1,845,560 / 1,943,152 requested/backing bytes; arena peak commitment is 1,957,402 /
1,959,642 bytes. Both 120-frame and live-quit runs recover exactly 7,424 / 7,600 bytes
in four process-lifetime allocations. Tagged backing is inside the arena. NOMAP console
residency excludes loaded maps, retail assets, rendering/output devices, kernel and stacks.

After the M3 collision slice on 2026-10-10, debug/release fixed core ELF residency is
1,881,520 / 1,954,864 bytes, including 459,824 bytes of BSS. Core initialization
requests 31,425 bytes (42,704 backing). The codec/compression synthetic peak is
315,905 requested / 327,668 backing bytes. Both shut down to the exact process-lifetime
baseline of 1,024 requested / 1,068 backing bytes in one allocation. dlmalloc commitment
after tests is 346,960 / 347,472 bytes, including untagged C/newlib allocations and
freed space. Do not double-count tagged backing on top of the arena.
The real portable `commonLocal` occupies 54,792 bytes; its desktop-only 2,304,000-byte
Classic framebuffer is absent. This prevents Classic residency when importing Common;
the previous small Common adapter did not contain that framebuffer either. Match tests
warm native dictionary string pools once, then require exact ledger stability over three
reloads and exact full-shutdown recovery. Snapshot/compression support is retained to
link Common's embedded value types; no online snapshots or game state are initialized.
The audio boundary owns fixture PCM payloads and an explicitly selected headless voice
pool. Its 48 slots occupy one 7,296-byte AUDIO allocation on the EE; this is logical
state, not a physical SPU2 voice budget. Allocated voices pin samples through stop and
completion until freed. Pool reuse/shutdown and sample scopes recover exact ledgers.
The maximum observed AUDIO request is 88,200 bytes; samples are read directly from
streams without a second whole-file buffer. The 256 KiB per-sample cap is an initial
fixture limit, not an aggregate sound-cache budget. Repeated loaded/default scopes
recover exact ledgers and AUDIO returns to zero. Language/frame and 42 renderer cvars change startup/peak
totals; full shutdown still recovers exactly. The audio test must release its native
string and payload allocations after every scope. Fixed ELF
and arena changes do not measure a full sound-world or SPU2 budget.
Renderer globals contain empty native metadata; the stub slice allocates no frame,
vertex-cache or texture payload pools. Its metadata scopes recover the exact ledger.
The deferred slice adds only native empty multiplayer and save-description tests plus
one disabled save cvar. Save-description tests warm native dictionary pools before
requiring exact repeated ledger recovery; full shutdown still returns to baseline.
Shell resources, save pipelines and multiplayer matches are not initialized. The input
provider adds two disabled archived cvars and native action metadata, without device
handles, polling buffers or generated player commands. Empty cleanup has no heap cost.
The passing whole-object resident link with bounded collision/physics has
10,913,894 / 11,333,222 bytes of fixed PT_LOAD residency, including 5,238,118 bytes of
BSS in both configurations. Codec fixture memory measures compression
windows and tiny authored images, not retail JPEG/SWF assets or initialized game state.
All JPEG/zlib scopes recover exact ledgers; partial allocation failures release acquired
buffers, and no codec temporary-file backing store is enabled.
Class `memused` counts object bytes without another size prefix; shared heap metadata
supplies exact unsized-delete accounting while preserving object alignment. The
allocation tests use small probe classes and do not measure resident campaign state.

The initial playerless native game fixture on 2026-10-10 requests 1,387,268 bytes
(1,478,856 backing / 2,242 allocations) after game Init, and peaks at 1,479,588
requested / 1,573,440 backing bytes during world/entity/script startup and ticks.
Native class event callbacks account for 496,480 requested bytes. The script program
reports 3,515,932 bytes of inline static storage already included in ELF residency;
do not add it again to dynamic memory. dlmalloc commitment after three cycles is
1,592,602 / 1,594,010 bytes (debug/release), including untagged libc and freed capacity.
Each warm map shutdown recovers the same requested/backing/count ledger. Full shutdown
returns exactly to the resident pre-boot baseline of 7,424 / 7,600 bytes / 4 allocations,
which differs from the core baseline because more native globals are linked.
The native user-command manager is heap allocated to avoid its large stack footprint;
no players or player commands execute. No sound world, voice pool, collision/PVS, frame arena
or texture payload is initialized by this fixture. These measurements establish
logic-fixture residency only, not a full campaign or transition budget.

Adding the native command target and script `activate` declaration raises game Init to
1,387,484 requested / 1,479,328 backing bytes in 2,248 allocations. The three-cycle
activation fixture peaks at 1,481,836 / 1,576,512 bytes; arena commitment after tests
is 1,595,802 / 1,593,370 bytes (debug/release). Both still recover the exact 7,424 /
7,600 / 4 pre-boot ledger. The returned command is inspected without executing a
Common map transition, so no transition peak is established.

Adding queued entity-argument events and script removal raises game Init to 1,387,660
requested / 1,479,636 backing bytes in 2,251 allocations. After eight ticks and target
removal the ledger is 1,494,580 / 1,588,900 / 2,307; the three-cycle peak is 1,498,492 /
1,593,476 bytes. Event argument storage uses native
`idDynamicBlockAlloc<byte, 16 * 1024, 256>`, with base blocks retained until event shutdown. Warm map-shutdown ledgers remain
exact, and full game/decl/Common shutdown recovers 7,424 / 7,600 / 4. Arena commitment
after tests is 1,615,514 / 1,617,178 bytes (debug/release). Entity removal does not imply
that every native allocator returns its warmed backing immediately.

The fixed floor/wall collision fixture raises game Init to 1,396,264 requested /
1,488,684 backing bytes in 2,261 allocations. After eight ticks, requested/backing/count
is 1,735,756 / 1,834,088 / 2,406 for brush conversion, 1,735,772 / 1,833,700 / 2,395
for text-cache loading and 1,733,524 / 1,831,432 / 2,394 for binary-cache loading.
Conversion scratch raises the three-cycle peak to 2,057,428 / 2,153,928 bytes;
arena commitment after tests is 2,335,898 / 2,332,442 bytes (debug/release).
All COLLISION/PHYSICS_CLIP allocations and the trace-model cache are released at each
map shutdown, whose warm ledger remains exact across the different cache paths.
The native missing-`.proc` warning retains 608 requested bytes until Common shutdown;
portable shutdown now clears diagnostic lists before idlib teardown. Full game/decl/Common
shutdown still recovers exactly 7,424 / 7,600 / 4. No players, AAS/PVS or sound/render
worlds are initialized; these figures cover only the fixed collision/physics fixture.

Adding falling and grounded-sliding probes leaves game Init and the conversion peak
unchanged. Live requested/backing/count after eight ticks is now 1,741,392 / 1,840,352 /
2,420 for conversion, 1,741,408 / 1,839,964 / 2,409 for text loading and 1,739,160 /
1,837,696 / 2,408 for binary loading in both configurations. Final arena commitment
is 2,332,442 / 2,333,594 bytes (debug/release); full shutdown remains exactly 7,424 /
7,600 / 4.
The extra native entities/physics/contact storage is transient and every map shutdown
still releases all COLLISION/PHYSICS_CLIP allocations and trace-model cache entries.

Adding the native player-physics probe raises game Init by 8 requested bytes to
1,396,272 / 1,488,684 / 2,261. Registration now covers 160 classes; event callbacks
remain 496,480 requested bytes. After eight ticks, requested/backing/count is
1,747,464 / 1,846,840 / 2,430 for conversion, 1,747,480 / 1,846,452 / 2,419 for text
loading and 1,745,232 / 1,844,184 / 2,418 for binary loading. The conversion peak is
2,057,436 / 2,153,928 bytes; final arena commitment is 2,332,442 / 2,334,106 bytes
(debug/release). Synthetic commands reuse the existing heap-allocated `idUserCmdMgr`;
its buffers reset between maps and no input device or full player entity is acquired.
Clip ownership and full pre-boot recovery remain exact at 7,424 / 7,600 / 4.

Extending the player-physics fixture to 88 frames per map adds jump/landing and
crouch/standing shape checks without changing native Init or the conversion peak.
Live requested/backing/count after those frames is 1,747,756 / 1,848,712 / 2,466 for
conversion, 1,747,772 / 1,848,324 / 2,455 for text loading and 1,745,524 / 1,846,056 /
2,454 for binary loading. Final arena commitment is 2,333,466 / 2,335,386 bytes
(debug/release); the peak stays 2,057,436 / 2,153,928. Both clip heights are exercised
and every map shutdown still releases all COLLISION/PHYSICS_CLIP allocations and
trace-model cache entries. Warm reload ledgers match; full pre-boot recovery remains
exact at 7,424 / 7,600 / 4. The fixture still spawns no `idPlayer` or physical input device.

Adding bounded native `idPlayer` startup/ticks extends each map to 99 frames. Native
Init now requests 1,399,564 / 1,495,080 / 2,334 with the authored player script object.
Live requested/backing/count after all ticks is 1,793,384 / 1,896,880 / 2,528 for
conversion, 1,793,400 / 1,896,492 / 2,517 for text loading and 1,791,152 / 1,894,224 /
2,516 for binary loading in both configurations. Conversion scratch still determines
the 2,060,728 / 2,160,324 peak. Final arena commitment is 2,339,866 / 2,341,786 bytes
(debug/release). These figures include the player, native actor/animation threads,
script storage, empty inventory and native collision shape; HUD/PDA, model, weapons,
view effects, AAS/PVS and sound/render worlds are absent. The completed probes now
deactivate correctly instead of accumulating out-of-bounds warnings. Map shutdown
releases all COLLISION/PHYSICS_CLIP/PHYSICS_CLIP_ENTITY allocations and trace-model
cache entries, and full shutdown still recovers exactly 7,424 / 7,600 / 4.

Native player jump/crouch and three authored actor states extend each map to 195
frames. Script functions/counters raise native Init to 1,401,332 / 1,499,096 / 2,386.
Live requested/backing/count after those ticks is 1,797,968 / 1,903,668 / 2,579 for
conversion, 1,797,984 / 1,903,280 / 2,568 for text loading and 1,795,736 / 1,901,012 /
2,567 for binary loading in both configurations. Peak remains conversion scratch at
2,062,496 / 2,164,340 bytes. Fixed resident PT_LOAD is 10,903,526 / 11,323,622 bytes
(debug/release), including unchanged BSS of 5,238,118. Final arena commitment is
2,347,034 / 2,344,730 bytes. Clip/collision/cache teardown, warm reload and full
7,424 / 7,600 / 4 recovery remain exact; no presentation/AAS/PVS resources were added.

Adding the fixed roof and native blocked-standing lane extends each map to 275 frames.
Native Init stays 1,401,332 / 1,499,096 / 2,386. Live requested/backing/count is now
1,799,972 / 1,906,528 / 2,600 for conversion, 1,799,988 / 1,905,880 / 2,582 for text
loading and 1,797,796 / 1,903,676 / 2,581 for binary loading in both configurations.
Conversion scratch still determines the peak at 2,065,148 / 2,167,856 bytes. Fixed
resident PT_LOAD is 10,909,030 / 11,328,614 bytes (debug/release), with unchanged
BSS. Final arena commitment is 2,349,722 / 2,347,930 bytes. Disabling completed probe
bodies retains their ownership until map shutdown; every collision/clip/cache scope
is still released, warm ledgers match and full recovery remains 7,424 / 7,600 / 4.

Adding the two step boxes triggers native axial BSP construction and extends each map
to 331 frames. Native Init stays 1,401,332 / 1,499,096 / 2,386. Live requested/backing/count
is 1,810,892 / 1,919,088 / 2,640 for conversion, 1,810,908 / 1,918,004 / 2,611 for text
loading and 1,801,868 / 1,908,908 / 2,609 for binary loading in both configurations.
Conversion scratch raises the peak to 2,077,364 / 2,181,712 bytes. Fixed resident
PT_LOAD is 10,913,894 / 11,333,222 bytes (debug/release), including unchanged BSS
of 5,238,118. Final arena commitment is 2,353,050 / 2,351,514 bytes. BSP nodes/brush
references are map-owned; every collision/clip/cache scope is released, warm reload
ledgers match and full recovery remains exactly 7,424 / 7,600 / 4. These 2026-10-11
measurements cover bounded native stepping, not general stairs/slopes or campaign maps.

Kernel reservation, stacks, full game state, assets, GS VRAM and transition peaks remain
unmeasured. The initial core does not establish campaign feasibility. See
[IMPLEMENTATION_PLAN.md](../plans/IMPLEMENTATION_PLAN.md#7-memory-feasibility-and-budgets).

## Doom authored native map baseline

On 2026-10-11 the native authored map/world/PVS/AAS/idle-AI path passes in debug and
release. Fixed resident `PT_LOAD` is 10,920,422 / 11,338,214 bytes, including 5,238,118
BSS bytes. Three 60-frame map reloads use about 2.22 MB requested / 2.33 MB backing
in 2,681 allocations. Tagged peak is 2,523,851 / 2,628,112 bytes; final arena commitment
is 2,645,530 bytes in both configurations. Full teardown returns to 7,424 / 7,600 bytes
in four pre-main allocations. Warm map shutdown is exact. See the current section in
[PORT_STATUS.md](../PORT_STATUS.md) for run identities and limits.

Native `R_IdentifySilEdges` originally used `MAX_SIL_EDGES` as list/hash granularity,
reserving multi-megabyte scratch even for the default cube and two tiny floor models.
That produced 8,175,854 requested peak and roughly 12 MB arena commitment. Bound PS2
scratch granularity by the surface's index count, capped at the native maximum:
at most one edge is appended per index. The edge algorithm/output stays native.
This is a measured loading peak reduction, not a retail-map capacity or hardware timing
result. The authored AI has no mesh/animation, no campaign player or Common transition
runs, and no texture/frame arenas or playback resources are initialized. Kernel and
stack accounting remains separate; tagged backing is part of the arena.

## Doom 2D device budgets

Accepted 2D-2 production `PT_LOAD` is 10,978,470 debug / 11,396,518 release bytes,
including approximately 80 KiB of persistent aligned capture strips/control storage.
That BSS remains resident in headless mode; the headless loop still allocates no device
command/pixel pools. Since 2026-10-30 the 80 KiB strip pair is a `TAG_RENDER` heap
allocation held only while a capture runs (a failed allocation fails the capture before
opening its file); only 192 bytes of request/restore storage stay in BSS. Default device caps are two 128 KiB command halves, 2 MiB owned
RGBA pixels and 2 MiB texture VRAM. PSMCT16 color contexts plus Z16 consume 1,376,256
NTSC / 1,572,864 PAL bytes. Direct RGBA storage charges whole 64×32/8192-byte pages,
including deterministic padding, rather than logical width×height bytes.

The integrated small-pool scene owns 81,920 pixel bytes, peaks at 65,536 texture VRAM
bytes, and demonstrates three LRU evictions with queued-reference fences. Its separate
512 KiB split-upload exercise peaks at 1,051,671 requested / 1,052,076 backing bytes
including caller source plus owned copy. Arena peaks are 1,067,984 debug / 1,069,776
release bytes. Tagged bytes are contained in that arena. Capture is streamed through
32-row strips; no whole-frame RGB allocation is made. See PORT_STATUS for exact
isolated-test and production baselines; these are PCSX2 residency observations.

The first native adapter slice adds 270,336 owned texture bytes for the 256×256 RGBA
ASCII atlas and page-minimum white texel. Generation temporarily uses another 262,144
bytes, released before frames. Image declarations/state are owned and freed separately;
the default headless path never acquires them. At that adapter checkpoint production `PT_LOAD` was
10,992,678 debug / 11,412,390 release bytes with 355 retained inputs. Integrated-test
tagged peak remains 1,051,671 / 1,052,076 bytes; arena peaks are now 1,070,288 /
1,070,544 bytes. These include the earlier split-upload and adapter reload exercises.

The indexed 2D-4 slice on 2026-10-15 adds 146,944 requested bytes in three tagged CPU
arrays: 4,096 native vertices, 6,144 16-bit indices and 128 ordered draw records.
They are allocated only by native UI activation, recycled after completed draw runs
and released before device shutdown; no desktop vertex-cache pool is enabled.
At that indexed-geometry checkpoint production retained 357 inputs and 11,009,702 debug / 11,434,406 release
`PT_LOAD` bytes. The visible console peaks at 2,786,855 requested / 2,884,740 backing
bytes, with arena high-water 2,900,314 debug / 2,897,498 release. Both visible and
headless runs recover exactly 7,424 / 7,600 bytes in four allocations. Headless
allocates no UI/device pools. These authored console measurements exclude retail
SWF/font working sets and loaded campaign maps; see PORT_STATUS for matched runs.

The authored native SWF/font completion on 2026-10-15 retains 360 production inputs
and 11,018,214 debug / 11,435,878 release `PT_LOAD` bytes. The lazy 512×128 procedural
font atlas adds 262,144 owned RGBA bytes and a temporary source allocation of the same
size during generation. Native glyph/index arrays and font/material caches have separate
ownership. Compiled exact-resource validation payloads total 4,386 bytes in fixed ELF
residency, not tagged heap storage.
Debug/release NTSC/PAL three-load runs peak at 3,065,630 requested / 3,167,572 backing
bytes, with arena high-water 3,424,282 debug / 3,424,410 release. Every warm unload
returns to 2,792,635 / 2,892,808 bytes in 2,446 allocations after clearing command history;
fonts/materials remain cached until UI shutdown. Full shutdown recovers 7,424 / 7,600
bytes in four allocations. These are authored ASCII UI measurements, not retail menu,
localization or campaign-map budgets. Headless startup still allocates no UI pools.

## Retail UI host inventory (2D-5)

The 2026-10-16 host shell/dialog cook produces 143 logical 256×256 RGBA pages,
145 unique asset files / 34,336,948 bytes, plus a 10,173,242-byte manifest. Source
level-zero RGBA totals 26,220,672 bytes. These are ignored host storage totals, not
EE allocations or simultaneous GS residency. Never bulk-load that decoded package
to infer a target budget. The profile's eight-page / 2 MiB CPU pixel cache is proposed;
native references, metadata, font arrays and transition peaks still need measurement.
Pages include a one-texel gutter and 254×254 interior; deduplication makes unique
storage differ from logical page count. See docs/RETAIL_UI_PIPELINE.md.

The subsequent UIPG packaging step adds twelve indexed runtime files while retaining
the raw page/source assets for inspection: 157 unique files / 71,825,068 bytes, plus
a 10,180,729-byte diagnostic manifest. The EE reads the compact per-image index,
not that JSON report. The authored six-page test reserves two CPU texture slots
(524,288 bytes), one aligned input page (262,144 bytes) and six records (48 bytes):
786,480 requested RENDER bytes, separately from object/file/allocator overhead and
the caller's device. Warm drawing allocates no additional buffers. One VRAM page
forces eviction in the test; this deliberately constrained scene does not establish
the English retail shell's working set or a performance budget.

The native authored binding on 2026-10-17 shares four nearest/clamp texture slots
(1,048,576 bytes), one input scratch page (262,144 bytes) and seven page records
(56 bytes) across a 272×256 SWF atlas and 512×128 font atlas. This totals 1,310,776
requested RENDER payload bytes; objects, files, intrinsics and allocator overhead are
separate. `idImage::StorageSize` attributes only each paged image's records; count
shared pixels/scratch once through the cache stats. Four page loads remain warm
through three movie reloads, with zero evictions. Movie unload retains images/fonts;
UI shutdown releases them and recovers the complete startup ledger.
Debug/release production `PT_LOAD` is 11,039,078 / 11,461,990 bytes (363 direct inputs).
All four native UI runs peak at 3,878,214 requested / 3,984,104 backing bytes; arena
commitment is 4,210,330 debug / 4,213,402 release. Each warm unload returns to
3,842,041 / 3,942,880 bytes in 2,456 allocations. Full shutdown is exactly
7,424 / 7,600 bytes in four allocations. These are authored page-binding measurements;
the English retail menu's multi-font working set and transition peak remain unmeasured.

## English retail font resource screen (2D-5 slice)

Accepted 2026-10-17 in debug/release NTSC/PAL. Six linear/clamp pixel slots reserve
1,572,864 bytes, shared scratch reserves 262,144, and five open font image tables
reserve 384: 1,835,392 requested RENDER payload bytes. The 5,236-byte immutable UICT
catalog, font arrays, objects/files, intrinsics and allocator overhead are separate.
Twelve image descriptors are admitted but only the five font atlases are opened.
The test word's per-font working set is at most four pages. Sequential family changes
produce 22 page loads and 16 evictions; returning to the first reloads four pages and
its subsequent warm preview reload adds none. This is not the complete menu's set.

All four runs peak at 4,392,239 requested / 4,495,188 backing bytes; arena commitment
is 4,734,170 debug / 4,733,530 release. Warm preview unload retains native fonts/images
at 4,388,908 / 4,491,596 bytes in 2,497 allocations. Full shutdown returns exactly to
7,424 / 7,600 bytes in four allocations. Production fixed PT_LOAD is 11,055,910 debug /
11,478,438 release bytes with 368 direct objects. Keep shared payload, allocator
commitment and fixed ELF residency separate; do not add these as independent heaps.

## Inactive retail dictionaries and English text

The 2026-10-17 resource-only shell/dialog gate keeps all 9,097 English entries and
native BSWF dictionary geometry/timelines resident while rendering three isolated
labels. Native shell has 618 dictionary records; dialog has 56. Only one movie lives
at a time. File snapshots are freed after native parsing. Five font images plus two
lazy movie atlas tables share the existing six slots (1,572,864 bytes) and scratch
(262,144); table records total 984, making 1,835,992 requested RENDER payload bytes.
Only three font pages stream for these labels; neither movie bitmap atlas draws.

All four debug/release NTSC/PAL runs peak at 7,362,559 requested / 7,555,996 backing
bytes. Arena commitment is 7,590,362 debug / 7,588,954 release. After both atlas bindings
exist, repeated shell loads stay at 6,717,176 / 6,912,048 bytes in 4,704 allocations.
The first shell load is smaller by 1,360 requested / 1,812 backing bytes / 11 allocations
because the dialog's image/material metadata is still lazy. Full shutdown, including
localization key/hash/block pools, recovers 7,424 / 7,600 bytes in four allocations.
ClearDictionary alone retained 1,626,852 requested bytes above baseline; it is a reload
operation, so use the explicit full-release seam at shutdown. Current production
PT_LOAD is 11,066,918 debug / 11,490,086 release bytes (369 direct inputs). These are
inactive dictionary/text measurements, not active menu/campaign or hardware budgets.

## Scoped retail timelines and native widget owners

The 2026-10-18 debug/release NTSC/PAL gate activates the original shell/dialog with
minimal native carousel/Credits ownership. Shell frame one has 1,855 sprites / 485
texts / nine levels; animation grows within the 2,048 / 512 / 16 limits. All active
script sources/receivers retain bounded strict-ancestor snapshots until their calls
return. The fixed origin ledger is part of ELF residency, not a heap allocation.

Peak heap usage across the four execution runs is 11,137,065 requested / 11,838,584
backing bytes. Arena commitment is 11,986,395 debug / 11,984,219 release. Clock-driven
animation makes loaded ownership variable: bound it, then compare exact warm ownership
after movie/widget teardown (5,446,190 / 5,551,040 bytes in 2,548 allocations). Full
shutdown returns to 7,424 / 7,600 bytes in four allocations. Clear queued console
history before a final release checkpoint; its future echo identity otherwise adds
a transient 64-byte string even though shutdown frees it correctly.

The Doom 3 cover adds only metadata, bringing open tables to eight images / 1,032
record bytes. Six linear slots plus scratch and records request 1,836,040 RENDER
payload bytes, included in the heap totals above. Only three font pages stream, with
no eviction; movie/cover artwork does not draw yet. Current production PT_LOAD is
11,139,621 debug / 11,575,973 release bytes (373 direct inputs). Keep fixed residency,
heap backing and allocator arena separate. These are bounded initial timeline/text
measurements, not complete menu artwork, campaign or physical hardware budgets.

## Native SWF additive blend slice

The 2026-10-18 mode-8 path adds one GS blend equation, without a new surface, pixel
buffer or composition pass. The extended authored movie keeps its two images, four
nearest slots (1 MiB), 256 KiB scratch page and 56 page-record bytes. Six new placement
records reuse the existing dictionary/atlases; the BSWF is 2,548 bytes. Warm page loads
remain four with no eviction in debug/release NTSC/PAL.

The authored scene peaks at 3,879,948 requested / 3,985,980 backing bytes. Arena
commitment is 4,212,059 debug / 4,213,595 release. Warm unload retains 3,842,175 /
3,943,140 bytes in 2,459 allocations; full shutdown recovers 7,424 / 7,600 bytes in
four allocations. Production PT_LOAD is 11,139,749 debug / 11,576,485 release bytes,
with 373 direct inputs and no fixtures. These are authored UI measurements; the
retail movie's simultaneous artwork working set remains unmeasured.

## Quake II reference

The allocator names and whole-system accounting below describe `quake2-ps2`.

- A single program-wide dlmalloc heap (`system/heap.h`) carries per-tag accounting
  (`ps2::heap::MemTag`). Kernel, ELF image and stack are booked as `MemTag::ElfSys`, so the
  tags add up to the whole 32 MB. dlmalloc's page size is pinned to 4096 because ps2sdk's
  `sysconf` fails (see `.claude/rules/ps2-platform.md`).


## Doom convex UI mask budget (2026-10-18)

The bounded CPU mask bridge adds **4,404 bytes** of fixed resident state: a 3,852-byte
triangle-edge builder, four 132-byte convex polygons, four display-entry keys and
capture/count fields on the EE ABI. It adds no pixel surfaces, VRAM allocations,
per-frame heap storage or new native fixture. Bounds are 64 input triangles per
capture, 16 simplified boundary points, four active masks, 64 planes and at most
67 clipped polygon vertices per source triangle.

GCC 15 debug `-fstack-usage` reports **7,440 bytes** for `ClipMaskTriangle`,
**1,888 bytes** for the caller's triangle dispatcher and **1,728 bytes** for
`MaskBuilder::Finish`. Native `RenderSprite` reports **1,248 bytes per recursive
level**. These are individual function frames, not a measured whole-program stack
high-water. The SDK linkfile and final link map reserve **128 KiB** for the main
stack; the admitted retail hierarchy cap is sixteen levels. The bounded call chain
fits that reserve, but this is not a complete campaign stack measurement.

The expanded twenty-entry authored movie peaks at **3,885,301 requested / 3,992,336
backing bytes** in all four debug/release NTSC/PAL runs. Arena high-water is
**4,212,891 debug / 4,214,043 release**. Each warm unload still returns exactly to
**3,842,175 / 3,943,140 bytes / 2,459 allocations**, and full shutdown to
**7,424 / 7,600 / 4**. Shared four-slot nearest cache, 256 KiB scratch and 56-byte
page metadata are unchanged. See PORT_STATUS for final link sizes and acceptance IDs.

## Doom toolchain rebuild comparison (2026-10-19)

The same production code on the old toolchain (2026-10-18 runs) and the rebuilt one
(ps2sdk `329e2bb`, newlib built with `HAVE_BLKSIZE`) gives identical tagged ledgers:
headless ready 1,845,287 / 1,942,720 bytes in 2,384 allocations, authored UI peak
3,885,301 / 3,992,336, the same warm unloads and exact 7,424 / 7,600 / 4 recovery. Arena
commitment moves only: +12,672 debug / +16,768 release bytes in the bounded headless
run, consistent with stdio buffers now sized from `st_blksize`, and +384 / −3,712 in the
NTSC authored UI run. Production `PT_LOAD` shrank by 384 bytes in both configurations,
to 11,159,013 / 11,596,133. Untagged arena commitment depends on libc buffering and
allocator layout; compare tagged ledgers across toolchains.

## Original dialog full draw (2026-10-20)

Drawing the original dialog through native `Render` adds no pixel surface, VRAM pool or
fixed buffer: it reuses the six linear retail slots (1.5 MiB), the 256 KiB scratch page
and the shared UI geometry spans. Six open images (five fonts plus the dialog atlas)
hold 504 bytes of page records. Production `PT_LOAD` grows by 4,992 debug / 4,864
release bytes, to 11,164,005 / 11,600,997, for the draw admission, dialog owner and
mask counters.

Debug and release, NTSC and PAL, all load the dialog at 5,673,819 requested / 5,807,980
backing bytes in 3,229 allocations and rest at 5,690,707 / 5,827,180 / 3,281 on every
load. Every release, cold or warm, returns to 5,443,407 / 5,547,524 / 2,531. The heap
peaks at 6,079,651 / 6,183,080, with 6,399,643 (debug) / 6,400,923 (release) bytes of
arena commitment, and full shutdown recovers 7,424 / 7,600 / 4 exactly. The dialog's script state adds about 17 KB once
its intro has run. This is a much smaller footprint than the executing shell's 11 MB
peak.

Its cost is bandwidth, not heap: about 51 RGBA32 page loads per frame (see
[gs-renderer.md](../../.claude/rules/gs-renderer.md)). A screen whose page working set exceeds the six
slots streams 256 KiB per miss; paletted or downscaled pages change both the slot
count GS memory can hold and the bytes each miss moves.

## Retail boot and UI formats (2026-10-20)

`make test-headless-retail` boots production with the retail `_common`/`_ordered`
containers: every declaration folder, the full `doom_main.script`, `NOMAP` for 120
frames and exact shutdown. Production prints `[D3BFG] MEMORY`/`ARENA`/`TAG` ledgers
after `startup-foundation`, `startup-decls` and `startup-game`; an allocation failure
lists every live tag before the fatal. Use these to judge any budget change.

- Debug startup ends at 10,148,418 requested / 13,473,216 backing bytes in 75,748
  allocations; peak 10,582,854 / 13,910,756, arena 14,523,035. With the kernel's first
  MiB and 11.17 / 11.60 MB of `PT_LOAD`, 6.8 MB debug / 6.4 MB release remain before
  any map, stacks and load peaks included.
- Owners (backing): compressed declaration text 4.76 MB, script 2.83 MB (1.38 MB
  requested), declaration objects 1.78 MB, strings 1.23 MB, container file tables
  1.08 MB, smoke particles 0.68 MB, event callbacks 0.64 MB.
- **Per-allocation overhead is 3.32 MB (25% of backing).** Small declaration/script
  allocations each pay the tagged header, up to 15 bytes of alignment slack and
  dlmalloc rounding. Count allocations, not only requested bytes.
- `_ordered.resources` used to be read wholesale into RAM (11.3 MB); PS2 streams it.
  `idResourceCacheEntry` keeps a 256-byte `idStrStatic` name per file, about 300 bytes
  for each of 3,598 entries.
- The script program's static arrays (3,515,932 bytes of BSS) hold 95,386 of 131,072
  statements and 206,536 of 296,608 global bytes for the retail game scripts.
- mars_city1's `.map` is 5.48 MB, 4.85 MB of it brush/patch text and 592 KB entity
  text; its container also holds 5.4 MB of binary collision and 2 MB of AAS.

Retail UI art is DXT in the containers and RGBA32 in the current pages. Measured
candidates, as texture bytes without page padding: PSMT8 with one CLUT per atlas
image, halved where the art is never drawn enlarged, takes the dialog from 3.9 MB of
pages to 0.18 MB, the shell 15.7 → 1.18, HUD 1.57 → 0.10, PDA 2.36 → 0.34 and pause
6.55 → 0.70; English-only 16-level-alpha fonts take all five from 12.6 MB to 0.20 MB.
Every screen then fits beside the framebuffers in GS memory. Quality, halving safety
and the display simulation are in [gs-renderer.md](../../.claude/rules/gs-renderer.md). Nothing is
re-encoded yet; these are survey measurements, not runtime budgets.

## Converted retail UI textures (2026-10-20)

The first conversion pass halves every UI texture, fonts included, keeps only English
glyphs and stores PSMT8/PSMT4 pages with shared CLUTs, RLE-compressed on disc. Host
measurements from the deterministic cook, then the target ledgers:

- 16 textures (the twelve admitted plus HUD, PDA, pause and loading for review) go from
  9,095,516 bytes of BIMAGE resources to **762,608 bytes** of GSTX files, **1,980,032**
  decoded and 1,941,504 of VRAM in whole 8 KiB pages. The admitted twelve are 562,496 on
  disc and 1,397,760 decoded. The cook package shrinks from 158 files / 71.8 MB (UIPG and
  raw pages) to 38 files / 2,466,069 bytes, and the UICT2 catalog is 25,032 bytes.
- An open image keeps all its pages resident in the texture owner, which charges CLUT
  textures in whole 8 KiB PSMCT32 pages. Owned texels: the five fonts 122,880 bytes, the
  drawn dialog with its fonts 327,680, shell, dialog, cover and fonts together 1,277,952,
  all beside the console's 278,528 and inside the 2 MiB owner cap. That replaces the
  retail profile's six 256 KiB slots plus 256 KiB scratch (1,835,008 bytes) whatever the
  screen, and nothing streams per frame.
- `RETAIL textures` reports CLUT texels unpadded: pixels 102,400 / metadata 26,220
  bytes for the fonts; 303,104 / 30,974 for the dialog render; 1,163,264 / 49,384 for
  the inactive movie screens, whose shell and dialog atlases now load at open although
  only fonts draw; 1,249,280 / 51,136 once the shell executes with the Doom 3 cover.
  Metadata is the tables plus the placement lookup grid.
- Loading one texture briefly holds its largest page encoded and decoded side by side
  (at most 383,627 bytes here) plus a CLUT staging image; both are freed before the
  image publishes.
- Target ledgers (debug, NTSC and PAL identical, 2026-10-21), requested / backing bytes:
  the font screen rests at 2,721,623 / 2,825,048 (4,388,939 / 4,491,628 with streamed
  pages on 2026-10-20) and its peak is now the console's own 2,786,855 / 2,884,740
  (arena 2,899,995). The drawn dialog rests at 4,232,661 / 4,370,244 in 3,299
  allocations (was 5,690,707 / 5,827,180 / 3,281) and peaks at 4,412,335 / 4,516,500,
  arena 4,710,427 (was 6,079,651 / 6,183,080 and 6,399,643). Inactive movies peak at
  6,791,425 / 6,986,752 (was 7,363,353 / 7,557,028), executing ones at 10,657,582 /
  11,361,276 (was 11,137,858 / 11,839,616). Every run recovers 7,424 / 7,600 / 4 at
  full shutdown.

## Pre-rendered menu glyphs (2026-10-22)

The dialog's text draws from a glyph set: Sarasori's glyphs and outlines at six exact
sizes (three per standard) in a 1,024 × 99 GSTX image with 612 placements and one
256 × 384 PSMT4 page. It is 62,816 bytes on disc (19,680 of tables), 49,216 decoded,
and takes 48 KiB of VRAM plus its CLUT texture's 8 KiB page; the UICT3 catalog grows from
25,032 to 52,405 bytes (the set's GSTX descriptor and its 7,552-byte glyph table).

A font's set opens with the font, so every retail screen holds it, including the font
screen, which never draws it. Each screen's loaded heap grows by about 107 KB: the set's
EE page and CLUT copies (57,344 bytes), its tables and placement lookup grid and the
larger catalog. Debug ledgers, NTSC and PAL identical, requested / backing bytes:

- Font screen warm 2,828,948 / 2,932,868 / 2,519 (was 2,721,623 / 2,825,048 / 2,510); its
  peak is now above the console's own, 2,921,146 / 3,025,108 with a 3,066,267 arena.
- Dialog at rest 4,339,994 / 4,478,064 / 3,308, every release 4,092,694 / 4,198,408 /
  2,558, peak 4,519,660 / 4,624,320, arena 4,729,243.
- Inactive movies peak 6,898,750 / 7,094,572 (arena 7,211,419); executing ones
  10,764,915 / 11,469,112 (arena 11,565,467).
- Full shutdown still recovers 7,424 / 7,600 / 4; the authored UI is unchanged.

Production `PT_LOAD` is 11,183,717 debug / 11,620,901 release bytes (+5,888 / +6,208),
for the glyph lookup and draw path and the catalog's glyph table checks.

## Retail console charset (2026-10-22)

The console draws the catalog's `textures/bigchars` instead of a 256 KiB RGBA atlas
generated at startup: one 256×256 PSMT4 page (32,768 bytes of VRAM plus its CLUT's
8 KiB page), an EE copy of the same size with 128 bytes of tables and the placement grid,
and the UICT3 catalog, now 52,691 bytes, which every visible package loads at startup.
The generation buffer (another 262,144 bytes, freed before the first frame) is gone too.

Debug ledgers, NTSC and PAL identical, requested / backing bytes:

- Visible console peak 2,408,956 / 2,507,416 (was 2,786,855 / 2,884,740), arena
  2,547,483 (was 2,900,123).
- Authored UI warm unload 3,674,447 / 3,775,752 / 2,466 (was 3,842,204 / 3,943,156 /
  2,459; the seven allocations are the catalog and the charset), peak 3,717,573 /
  3,824,948, arena 3,890,971.
- Font screen warm 2,608,786 / 2,713,020 / 2,525, peak 2,700,984 / 2,805,260, arena
  2,846,491. Dialog at rest 4,119,832 / 4,258,216 / 3,314, every release 3,872,532 /
  3,978,560 / 2,564, peak 4,299,498 / 4,404,472, arena 4,517,659. Inactive movies peak
  6,678,588 / 6,874,724 (arena 6,991,643); executing ones 10,544,753 / 11,249,264
  (arena 11,345,691). Each retail screen is about 220 KB lighter than with the glyph
  sets alone.
- Headless runs are unchanged (no presentation, no catalog). Full shutdown still
  recovers 7,424 / 7,600 / 4.

Production `PT_LOAD` is 11,182,309 debug / 11,619,493 release bytes (−1,408 each); the
core test image, which now carries the charset generator as a fixture, is 2,153,200 /
2,237,808 bytes (+384 / +384).

## SWF draw features and the drawn shell (2026-10-23)

Outlines, color terms, screen blending and depth masks add no surface or pixel pool:
masks use the Z16 buffer the device already owned, fog and per-channel passes are GS
state, and lines are primitives. Two costs remain:

- `ui::Init` allocates the depth-mask capture buffers, 256 triangles and 192 segments of
  `MaskPoint` (9,216 bytes in two allocations), in every visible run.
- A drawn movie with screen placements gets three channel CLUT textures laid out like its
  atlas's CLUT texture: 66 tiles and 73,728 EE bytes for the shell, and 72 KiB of VRAM once
  the first screen pass binds them (24 KiB each, whole 8 KiB pages).

Debug ledgers, NTSC and PAL identical, requested / backing bytes:

- Visible console peak 2,418,704 / 2,517,248 (was 2,408,956 / 2,507,416), arena
  2,557,275. Authored UI warm unload 3,684,195 / 3,785,584 / 2,468 (was 3,674,447 /
  3,775,752 / 2,466), peak 3,733,225 / 3,842,508, arena 3,908,955; the authored
  draw-features sprite adds its own dictionary entries.
- Font screen warm 2,618,654 / 2,722,948 / 2,527, peak 2,710,852 / 2,815,188, arena
  2,856,283. Dialog at rest 4,129,720 / 4,268,160 / 3,316, every release 3,882,420 /
  3,988,504 / 2,566, peak 4,309,366 / 4,414,400, arena 4,527,451. Inactive movies peak
  6,688,496 / 6,884,684 (arena 7,001,435); executing shell 10,554,685 / 11,259,240
  (arena 11,355,483).
- Drawn shell (fixed clock): loaded 10,159,135 / 10,836,304 / 15,300; on the start screen
  after 120 frames 10,403,639 / 11,102,616 / 15,794; every release 4,751,460 / 4,858,788 /
  2,587; peak 10,413,423 / 11,113,892, arena 11,257,179. Its textures: 9 images, 12 pages,
  30 CLUTs, 1,138,688 pixel and 69,194 metadata bytes, plus the channel CLUTs.
- Full shutdown still recovers 7,424 / 7,600 / 4; headless runs are unchanged.

Production `PT_LOAD` is 11,205,157 debug / 11,642,981 release bytes (+22,848 / +23,488),
for the GS passes, lines, depth masks, mask line clipping and the shell controls.

## Glyph rectangles and the shell's text sizes (2026-10-23)

Glyph sets now hold one 1:1 band placement per page, and each UICT4 glyph entry (20 bytes,
was 12) carries its own rectangle. Adding the start screen's sizes (Sarasori 10 and 13,
Arial Narrow 2.5 and 3, each per standard) makes 1,442 entries in two tables (29,152
bytes, was 7,552), while the descriptors fall from 41,120 to 21,696 bytes: the catalog is
55,009 bytes (was 52,691). The Sarasori set grows to ten sizes on one 256×512 PSMT4 page
(64 KiB of VRAM, was 48 KiB; 51,712 bytes on disc, was 62,816) and Arial Narrow gains a
128×128 set (8 KiB of VRAM, 992 bytes). With every retail font open, the texture counters
read 8 images, 221,184 pixel and 27,864 metadata bytes (was 7, 192,512 and 49,032): the
pages grow, the placement tables and lookup grids shrink.

Debug ledgers, NTSC and PAL identical, requested / backing bytes:

- Visible console peak 2,421,022 / 2,519,568, arena 2,557,531; authored UI warm unload
  3,686,513 / 3,787,904 / 2,468, peak 3,735,543 / 3,844,828, arena 3,909,211. Both move
  only by the larger catalog.
- Font screen warm 2,632,944 / 2,737,728 / 2,536 (+14,290, nine allocations for the
  Arial Narrow set), peak 2,749,984 / 2,854,816, arena 2,909,787. Dialog at rest
  4,144,002 / 4,282,940 / 3,325, every release 3,896,702 / 4,003,284 / 2,575, peak
  4,323,656 / 4,429,180, arena 4,687,451. Inactive movies peak 6,702,786 / 6,899,480
  (arena 6,923,867); executing shell 10,568,967 / 11,274,020 (arena 11,372,123).
- Drawn shell: loaded 10,173,425 / 10,851,100 / 15,309; start screen after 120 frames
  10,417,929 / 11,117,412 / 15,803; every release 4,765,750 / 4,873,584 / 2,596; peak
  10,427,713 / 11,128,688, arena 11,269,723.
- Full shutdown still recovers 7,424 / 7,600 / 4.

Arena commitment moved by allocation order, not size: the dialog's rose by 160,000 bytes
and the inactive movies' fell by 77,568, against requested peaks within 15 KB. Production
`PT_LOAD` is 11,205,029 debug (−128) / 11,642,981 release (unchanged) bytes; the core test
image is 2,177,840 / 2,263,344 bytes (+512 / +640).

## Native shell menu (2026-10-23)

The native shell handler with its press-start, root and credits screens adds code and
widgets but no pixel or texture storage beyond the drawn shell's: the same atlas, cover,
fonts, glyph sets and channel CLUTs. The root screen's two outlined Sarasori sizes per
standard grow that set to 14 sizes on one 384 × 512 PSMT4 page (96 KiB of VRAM, was
64 KiB) and the catalog to 63,329 bytes. Every retail screen therefore holds 41,523 more
requested bytes: the larger page, the catalog and the longer `ps2_uiRetail` help text.

Debug ledgers, NTSC and PAL identical, requested / backing bytes:

- Menu opened (frame 0) 10,315,824 / 10,998,684 / 15,429; start screen after 120 frames
  10,572,164 / 11,278,728 / 15,970; root screen 90 frames after sign-in 10,589,084 /
  11,298,280 / 16,030; every release 4,807,273 / 4,915,104 / 2,596, the same as the
  drawn shell's; peak 10,599,180 / 11,310,272, arena 11,464,467.
- Drawn shell: start screen after 120 frames 10,459,452 / 11,158,932 / 15,803, peak
  10,469,236 / 11,170,208 (arena 11,312,915). Dialog at rest 4,185,525 / 4,324,460 /
  3,325, every release 3,938,225 / 4,044,804 / 2,575, peak 4,365,179 / 4,470,700.
  Font screen warm 2,674,467 / 2,779,248 / 2,536. Inactive movies peak 6,744,309 /
  6,941,000; executing shell 10,610,490 / 11,315,540.
- Visible console peak 2,429,342 / 2,527,888 (the catalog's 8,320 more bytes); authored
  UI warm unload 3,694,884 / 3,796,272 / 2,468 (the catalog and the help text).
- Full shutdown still recovers 7,424 / 7,600 / 4.

Production `PT_LOAD` is 11,256,045 debug / 11,705,197 release bytes (+51,016 / +62,216),
for the shell handler, its two screens and the menu module; the core test image is
2,177,840 / 2,263,216 bytes.

## Native shell menu key input (2026-10-23)

Key routing adds no buffers: events go through Common's existing queue, and the event
admission walks the handler's live widgets (about thirty) without allocating. The
`ps2_uiRetail` help text grows by two bytes on every retail screen. Debug ledgers, NTSC
and PAL identical, requested / backing / allocations:

- Menu opened 10,315,826 / 10,998,684 / 15,429; start screen after 120 frames 10,572,166 /
  11,278,728 / 15,970; root after accept 10,589,086 / 11,298,280 / 16,030; Credits focused
  10,586,030 / 11,294,768 / 16,020; start screen after back 10,590,374 / 11,298,860 /
  16,013; peak 10,615,030 / 11,328,688, arena 11,478,163.
- The menu releases to 4,807,239 / 4,915,028 / 2,595, one 36-byte allocation below the
  drawn shell's 4,807,275 / 4,915,104 / 2,596: back signs the local user out, and the
  drawn shell keeps the user signed in at startup.
- Full shutdown still recovers 7,424 / 7,600 / 4; the font, authored UI, dialog and shell
  screens move by those two bytes.

Production `PT_LOAD` is 11,258,733 debug / 11,707,757 release bytes (+2,688 / +2,560).

## Native quit dialog beside the menu (2026-10-24)

The menu now initializes Common's dialog manager, which keeps the admitted dialog movie
resident beside the shell for the menu's lifetime: its dictionary, scripts and atlas. No
save indicator movie is opened. Debug ledgers, NTSC and PAL identical, requested /
backing / allocations:

- Menu opened 10,644,048 / 11,339,800 / 15,734 (+328,222 requested for the dialog movie);
  start screen after 120 frames 10,900,388 / 11,619,844 / 16,275; root after accept
  10,917,308 / 11,639,396 / 16,335; menu peak 10,943,252 / 11,669,804, arena 11,823,187.
- Quit confirmation shown 11,058,136 / 11,802,084 / 16,831; after cancel 11,045,000 /
  11,786,756 / 16,783; the quit run peaks at 11,063,600 / 11,808,304, arena 11,958,355.
- The menu releases to 5,017,881 / 5,126,500 / 2,611 after back (5,017,534 / 5,125,624 /
  2,598 at the quit): the dialog atlas stays open with the other warm images (11).
- Full shutdown still recovers 7,424 / 7,600 / 4, including the quit through the dialog.

Production `PT_LOAD` is 11,261,869 debug / 11,710,765 release bytes (+3,136 / +3,008).

## Pad prompt icons in retail text (2026-10-24)

Retail text now draws pad button tags (`<JOY1>`) as the original PS3 prompt art: eight
small images (the four face buttons 38×34, L1/R1 52×32, L2/R2 64×52, at full resolution),
each one 128×64 PSMT8 page with a 256-entry CLUT, 9,216 decoded bytes and 1,568–1,872 on
disc (13,248 together). The UICT4 catalog grows from 63,329 to 66,115 bytes, which every
visible screen pays. A drawn movie loads all eight when its drawing is admitted and the
texture owner keeps them warm after the movie's release, so the dialog, shell and menu
screens hold about 145 KB more: the pages and CLUT textures (98,304 pixel bytes), 1,224
bytes of tables and lookup grids, the image and material objects, a 384-byte prompt list
per drawn movie and the catalog. Each image also takes an 8 KiB page and an 8 KiB CLUT
page of VRAM once uploaded. Debug ledgers, NTSC and PAL identical, requested / backing /
allocations:

- Menu opened 10,789,210 / 11,490,896 / 15,856 (+145,162 requested); start screen after 120
  frames 11,045,550 / 11,770,940 / 16,397; root after accept 11,062,470 / 11,790,492 /
  16,457; menu peak 11,088,414 / 11,820,900, arena 11,972,051. The menu releases to
  5,162,275 / 5,276,740 / 2,731 after back and 5,161,928 / 5,275,864 / 2,718 at the quit;
  19 images stay warm (was 11).
- Quit confirmation shown 11,203,298 / 11,953,180 / 16,953; after cancel 11,190,162 /
  11,937,852 / 16,905; the quit run peaks at 11,208,762 / 11,959,400, arena 12,107,219.
- Drawn shell: start screen after 120 frames 10,604,232 / 11,309,600 / 15,924, every
  release 4,951,669 / 5,065,344 / 2,716, peak 10,614,016 / 11,320,876. Dialog at rest
  4,330,305 / 4,475,128 / 3,446, every release 4,082,621 / 4,195,044 / 2,695; its peak,
  4,367,967 / 4,478,636, moves only by the catalog, since the atlas's load staging comes
  before the prompts.
- Font screen warm 2,677,255 / 2,782,032 / 2,536, visible console peak 2,432,128 /
  2,530,672 and authored UI warm unload 3,697,672 / 3,799,056 / 2,468: the catalog's
  bytes only, since no movie draws there.
- Full shutdown still recovers 7,424 / 7,600 / 4; headless runs are unchanged.

Production `PT_LOAD` is 11,264,557 debug / 11,718,445 release bytes (+2,688 / +7,680), for
the prompt table, its preload and the icon lookup.

## Booting into the native menu (2026-10-24)

A package whose `presentation.cfg` reads `ntsc menu` or `pal menu` opens the native menu at
the end of startup, before the first frame, on real time. The boot adds no allocation of its
own: the menu's ledger at frame 0 is the harness's, 10,789,210 / 11,490,896 / 15,856, which
the startup status reports with the console closed. Driven by keys on real time (NTSC; PAL
differs by up to 10 KB mid-run, since real-time animation leaves a varying few KB of live
script state), the start screen after 120 frames rests at 11,076,966 / 11,806,628 / 16,491,
the root 90 frames after enter at 11,066,934 / 11,795,500 / 16,469 and the start screen 90
frames after escape at 11,078,790 / 11,808,200 / 16,486. The menu releases to the same 5,162,275 / 5,276,740 / 2,731 as
the harness-opened one, the run peaks at 11,091,590 / 11,823,448 (arena 11,979,859) and full
shutdown recovers 7,424 / 7,600 / 4. Production `PT_LOAD` is 11,264,941 debug / 11,718,829
release bytes (+384 each), for the policy word and the boot hook.

## Campaign and Settings screens (2026-10-24)

The two screens' text sizes grow the Sarasori glyph set from 14 to 18 sizes on two PSMT4
pages (512×512 and 128×128: 136 KiB of VRAM, was 96 KiB; 128,208 bytes on disc, 139,328
decoded) and the UICT4 catalog from 66,115 to 74,499 bytes (2,266 glyph entries, 45,792
bytes of tables). Every retail screen pays the catalog and the set's larger EE copy, about
150 KB; the menu's textures read 19 images, 24 pages, 43 CLUTs, 1,540,096 pixel and 55,124
metadata bytes (was 23 pages, 1,499,136 and 54,388). The screens themselves add widgets
and list data only. Debug ledgers, NTSC and PAL identical, requested / backing / allocations:

- Menu opened 10,938,718 / 11,646,016 / 15,984 (was 10,789,210 / 11,490,896 / 15,856);
  start screen after 120 frames 11,195,058 / 11,926,060 / 16,525; root after accept
  11,211,978 / 11,945,612 / 16,585; Campaign 11,233,850 / 11,970,928 / 16,660; Settings
  11,266,366 / 12,006,908 / 16,737; peak 11,304,182 / 12,050,964, arena 12,206,803.
- The menu releases to 5,212,391 / 5,326,988 / 2,733 (was 5,162,275 / 5,276,740 / 2,731):
  the set and catalog, plus 36 bytes in one allocation the two screens retain after
  their first show.
- Visible console peak 2,440,512 / 2,539,056 (the catalog's 8,384 bytes); font screen warm
  2,727,335 / 2,832,204 / 2,537 (+50,080: the catalog and the set's larger copy and tables).
  Dialog at rest 4,380,385 / 4,525,300 / 3,447, every release 4,132,701 / 4,245,216 / 2,696,
  peak 4,418,047 / 4,528,808. Drawn shell: start screen after 120 frames 10,648,968 /
  11,353,944 / 15,914 (at its logo capture), every release 5,001,749 / 5,115,516 / 2,717,
  peak 10,664,096 / 11,371,048. Harness-opened menu: opened 10,939,230 / 11,646,572 /
  15,985 on the warm reloads, every release 5,212,355 / 5,326,912 / 2,732, peak 11,237,858 /
  11,975,912; quit run peak 11,358,206 / 12,114,412, release at the quit 5,212,008 /
  5,326,036 / 2,719; boot run peak 11,241,034 / 11,978,460.
- Full shutdown still recovers 7,424 / 7,600 / 4.

Production `PT_LOAD` is 11,279,661 debug / 11,740,461 release bytes (+14,720 / +21,632),
for the two screens and the placement fallback.

## Authored UI removal (2026-10-29)

The authored placeholder movie is gone from production, with the UIPG page format. Its
1 MiB four-slot page cache, 256 KiB scratch page and page records no longer exist, and the
2 MiB texture budget the retail images share no longer has to hold them. Production
`PT_LOAD`, the visible-console ledgers and every "authored UI" line above were measured
before the removal and have not been re-measured.

## Executable size (2026-10-30)

Before this change both stripped ELFs were over 6 MB and fixed `PT_LOAD` was 11.45 MB debug /
11.91 MB release (`.text` 5.36 / 5.80 MB, `.bss` 5.26 / 5.33 MB). id's engine was about 95%
of the code: d3xp 2.58 MB, idlib 0.76, framework 0.61, renderer 0.48, GUI 0.40, SWF 0.34,
collision 0.17, newlib 0.14; the backend about 0.19 MB. The stripped file also carried
387 KB of unloaded `.pdr`. Release-build experiments, all sections compiled with
`-ffunction-sections -fdata-sections` (`.text` + `.rodata` / `PT_LOAD`):

| Variant | Code | `PT_LOAD` |
| --- | --- | --- |
| previous release (`-O3`, no GC) | 6.16 MB | 11.53 MB |
| `-O3`, `--gc-sections` | 5.19 MB | 10.47 MB |
| `-O2`, `--gc-sections` | 4.47 MB | 9.75 MB |
| `-Os` everywhere, `--gc-sections` | 3.26 MB | 8.54 MB |

`-Oz` produced byte-identical objects to `-Os` on GCC 15 for the EE. Adopted: GC'd
runnable link (gated by the whole-object link), `-O2` release, `-Os` for the 113 id sources
in `ENGINE_SIZE_OPT_CXX_SRC` (load, decl parsing, files, save, console commands, menu glue,
SWF loading/shape parsing, AAS/collision loading), and release builds compile out id's
71 development `CONSOLE_COMMAND`s (138 command handlers remain linked, 185 in debug). Production `PT_LOAD` is **9,739,884 debug /
9,120,172 release bytes** (−1.71 / −2.79 MB); `.text` 4.08 / 3.65 MB, `.bss` 5.26 /
5.12 MB; stripped ELFs 4.49 / 4.00 MB. Tagged startup ledgers are unchanged (retail
`startup-game` 10,145,958 / 13,469,672 bytes in 75,722 allocations, debug).

Remaining levers, measured but not taken:

- `-Os` on the per-frame code still at `-O2` would save about 0.7 MB more (Physics_AF
  52 KB, Player 46 KB, Entity 41 KB, MatX 34 KB, Window 32 KB, ...); it needs a frame-time
  baseline first.
- BSS: the script program's fixed arrays are 3.5 MB. Retail `doom_main.script` uses 95,386
  of 131,072 statements (20 bytes each), 3,070 of 3,584 functions and 206,536 of 296,608
  global bytes (allocated twice), about 0.95 MB of headroom. Map scripts compile into the
  same program, so any new limit needs the campaign-wide maximum. Others: the console
  buffer 445 KB, `idEventDef`/event pool 164 KB, four 64 KB `va`/`idStr` scratch buffers,
  `commonLocal` 55 KB, the arcade GUI pools 56 KB.
- `.rodata`: string literals are about 160–195 KB (7,700 strings). The link map credits all
  merged strings to the first object that contributes one (`MenuScreen_Shell_Credits.o`); the
  credits list itself is only about 32 KB of code and strings.
- newlib is 134 KB, about 60 KB of it printf/scanf/strtod; `libc_nano.a` is installed
  but untested with ps2sdk's glue and needs float formatting kept.

## Script program storage on the heap (2026-10-30)

`idProgram`'s fixed arrays (`variables`, `variableDefaults`, `functions`, `statements`) were
3,515,932 bytes of BSS inside `gameLocal`. On PS2 they are now
`ps2::game::script::HeapStaticList`s, which keep `idStaticList`'s interface over storage
allocated zeroed on the `TAG_SCRIPT` heap by `BeginCompilation` (game init) and released by
`FreeData` (game shutdown, failed compilation). `sizeof( idProgram )` is 240 bytes, and the
capacities are unchanged.

Production `PT_LOAD` is **6,219,692 debug / 5,599,724 release bytes** (−3,520,192 each);
`.bss` is 1.74 / 1.60 MB. Retail `startup-game` (debug) rises by exactly the four
allocations: `SCRIPT` 4,891,528 requested / 6,344,552 backing in 33,714 allocations (was
1,375,816 / 2,828,664 / 33,710), startup 13,661,626 / 16,985,396 in 75,723 allocations
(`20261030T035155Z_headless_3afab68abbe6`); release 13,658,776 / 16,977,468 in 75,597.
Totals against the 32 MB are unchanged: the bytes move from `PT_LOAD` to the arena, and
full shutdown recovers them. The same run's `STRING`/`SYSTEM` foundation tags are 3
allocations and 44 bytes lower than the morning's run because commit aec1682 removed id's
`exit` command, not because of this change.

The bounded headless boot (no retail script) also allocates the storage at game init:
4,924,276 / 5,017,712 bytes in 2,288 allocations (debug). Later options: allocate
`variableDefaults` at its compiled size in `FinishCompilation` (about 90 KB on retail), and
shrink the capacities once the campaign-wide map-script maximum is measured.

## Smaller static buffers (2026-10-30)

Fixed engine buffers that were sized for desktop debugging, before → after (bytes):

| Symbol | Before | After | Change |
| --- | ---: | ---: | --- |
| `localConsole` | 445,372 | 72,892 | `CON_TEXTSIZE` 0x30000 → 0x8000 cells (about 420 lines; 200 lines of 70 cells, 35,356 bytes, since the command strip below), 8 edit-history fields instead of 64 (they were only ever initialized; the real history is `idConsoleHistory`) |
| `com_consoleLines` | 73,856 | 4 | a heap array of exactly the lines the arguments form, released at shutdown; production passes no arguments, so none is allocated |
| `cmdSystemLocal` | 67,932 | 18,780 | `MAX_CMD_BUFFER` 64 KB → 16 KB; retail configs are at most 1,413 bytes, UI sessions peaked at 993 bytes; overflow drops text with a warning |
| `va()` slots | 65,536 | 4,096 | 4 × 1 KB, now bounded (`vsnPrintf`; upstream was an unbounded `vsprintf`), debug builds warn on truncation; measured peak 62 bytes |
| `FloatArrayToString` slots | 65,536 | 4,096 | 4 × 1 KB; `snPrintf` truncates; no call in the measured runs, an `idMat6` needs about 400 bytes |
| `CStyleQuote`/`CStyleUnQuote` buffers (debug only) | 131,072 | 0 | callers pass a stack buffer (512 / 1,024 bytes in `idDict`'s `.ini` reader and writer); the quote bound now leaves room for a two-byte escape (upstream overran by one) |
| `idWindow::DebugDraw` buffer | 16,384 | 0 | the `gui_debug` overlay is not built on PS2 |
| `debugLines` (debug only) | 4,608 | 2,304 | 64 slots, and the storage, five commands, `D_DrawDebugLines` and its per-frame calls exist in debug builds only |

`.bss` is 967,596 debug / 957,932 release bytes (1,735,724 / 1,597,292 before); production
`PT_LOAD` is **5,429,420 debug / 4,935,532 release** (−790,272 / −664,192). The 56 dropped
console edit fields also owned small heap strings: startup heap falls by 39,808 bytes and
340 allocations (retail debug 13,621,818 / 16,932,580 in 75,383 allocations).

The `va()`, `FloatArrayToString` and command-buffer peaks came from a temporary,
reverted instrumentation run over the retail boot, headless, game and map fixtures and a
full NTSC UI session. Campaign maps were not part of it; a debug `va` truncation warning
names the format if a later slice exceeds 1 KB.

### Later work: sizes that need measurements first

| Symbol | Bytes | Sized by | Measure |
| --- | ---: | --- | --- |
| `gameLocal.push` | 114,696 | `MAX_GENTITIES` (4096) | peak pushed entities per move on campaign maps |
| `gameLocal.entities` / `spawnIds` | 16,384 each | `MAX_GENTITIES` | peak entity count on the largest campaign map |
| `EventPool` | 147,456 | `MAX_EVENTS` (4096 × 36) | peak queued events in campaign play |
| `commonLocal.userCmdMgr`, `playerProfiles` | 5,640 + 3,392 | `MAX_INPUT_DEVICES`; the command ring is 128 frames × 1 player since 2026-10-31 | the device indexes that reach them in a menu-to-map session, and the peak queued commands |
| `idWindow::EvalRegs::regs`, `registerIsTemporary` | 16,384 + 512 | `MAX_EXPRESSION_REGISTERS`; the flags a bit a register since 2026-11-29 (4,096 before) | largest register count over every `.gui` the PS2 loads |
| ~~script program storage (heap)~~ | 3,515,712 | `MAX_STATEMENTS` etc. | resolved 2026-11-18: production loads the cooked program, sized exactly ("Cooked script program") |

Left as is after review: returned-pointer statics bounded by `MAX_STRING_CHARS` and
ps2sdk's own buffers. The event-definition list, command ring, SSD pools, collision trace
scratch and Huffman codes were cut on 2026-10-31 (below).

The spawn-spot lists left the backlog when the multiplayer code was compiled out (below).

## Multiplayer code compiled out (2026-10-30)

Everything multiplayer or network-only is under `!defined( ID_PS2 )`, with the single-player
loop unchanged. `idCommon::IsMultiplayer`/`IsServer`/`IsClient` are inline `false` on the
PS2 and `idPlayer::IsLocallyControlled` is `true`, so the compiler drops the multiplayer
arms of live functions without hand guards. Compiled out by hand:

- `Game_network.cpp`'s snapshot, reliable-message, network-event and client-frame code, the
  `idGame` network virtuals, the map-restart path, prediction keys and the event queues;
- the entity network virtuals (`ClientThink`, `ClientPredictionThink`, `Write`/`ReadFromSnapshot`,
  `Client`/`ServerReceiveEvent`, `InterpolatePhysics`) and the physics snapshot and network
  interpolation virtuals, each family with every override;
- remote-player command handling and correction, spectating, player icons, multiplayer chat
  and respawn HUD, the CTF classes `idItemTeam`/`idTrigger_Flag` and flag carrying,
  projectile prediction and server catch-up, deathmatch spawn selection;
- 96 `idSession`/`idLobbyBase` and 7 `idCommon` multiplayer virtuals with their offline
  stubs, the multiplayer cvars, and the dead multiplayer menu and dialog cases;
- `Snapshot.cpp`, `Snapshot_Jobs.cpp`, `LightweightCompression.cpp` and `PlayerIcon.cpp`
  (no longer built).

Production `PT_LOAD` by step (debug / release bytes, from 5,426,732 / 4,934,508 at 136ec9c):

| Step | Debug | Release |
| --- | ---: | ---: |
| single-player fatal guards, constant role queries | 5,356,076 | 4,870,124 |
| `Game_network.cpp` and the `idGame` network virtuals | 5,338,860 | 4,854,700 |
| entity network virtuals | 5,307,820 | 4,823,980 |
| physics network virtuals, server-side game code, spawn-spot lists | 5,095,148 | 4,612,908 |
| player, weapon, projectile, HUD and CTF code | 5,078,380 | 4,597,484 |
| cvars, menus and dialogs, session/Common interfaces, snapshot sources | **5,061,100** | **4,580,908** |

In total −365,632 debug / −353,600 release: `.text` −147,864 / −137,552, `.rodata` −17,464 /
−15,968 and `.bss` −200,128 in both. `gameLocal` fell from 347,308 to 150,608 bytes, 196,700
of it the six unsaved deathmatch spawn-spot lists.
Keeping the `clearHistory` console command in release builds (the UI session clears the
history before each ledger checkpoint) adds 128 bytes: release `PT_LOAD` **4,581,036**.
Retail startup (debug) is 13,600,574 / 16,900,752 bytes in 75,116 allocations (−21,244 /
−31,828 / −267), release 13,598,998 / 16,895,288 in 75,022.

Kept on purpose: the `si_*` server-info cvars (`gameLocal.serverInfo` is written into saves),
`FullscreenFX_Multiplayer` (its slot is in the save stream), the CTF event definitions
(event numbering), the entity snapshot/prediction members (layout), `net_errorSmoothing*`
(single-player projectiles decay their origin delta), `BitMsg.cpp` (declaration
decompression) and the `idMultiplayerGame` stub (map startup calls `Reset`/`Precache`).
Demo record/playback is not multiplayer and stays; the command ring's player dimension is
on the backlog above.

## Release console commands and descriptions (2026-10-30)

Every `AddCommand` description goes through `CMD_DESC( text )`, which is `NULL` when
`ID_CMD_WITH_DESC` is 0 (every PS2 build), and `CONSOLE_COMMAND` uses it too. Developer
commands registered through `AddCommand` are debug-only on the PS2, as id's
`CONSOLE_COMMAND`s already were in release: command/cvar/bind listings, `parse`, the
console `clear`/`conDump`, file and resource-pack tools, declaration and model listings and
reloads, sound tests, and the game's listings, cheats, test and editing commands. Chat
(`say`, `sayTeam`, `addChatLine`) is multiplayer and gone from every PS2 build. Release keeps
`exec`, `vstr`, `echo`, `wait`, the cvar `set` family, `toggle`, `reset`, `cvarAdd`,
`cvar_restart`, `bind`/`unbind`/`unbindall`/`bindunbindtwo`, `centerview`, the
`CONSOLE_COMMAND_SHIP` map/save/quit commands, `clearHistory` and the `ps2_*` test drivers.
The console scrollback is 200 lines of 70 cells (14,000 cells, 37,536 bytes less `.bss`).

Production `PT_LOAD` falls to **5,017,324 debug / 4,441,260 release** (−43,776 / −139,776):
release `.text` −84,368, `.rodata` −17,488, `.bss` −37,760.
Fewer registered commands also shrink the retail startup heap: release 13,595,086 /
16,881,000 bytes in 74,774 allocations (−3,912 / −14,288 / −248), debug 13,600,490 /
16,900,424 in 75,110.

## Debug-only tools and developer prints (2026-10-31)

PS2 release builds (`PS2_D3BFG_DEBUG` 0) compile out developer support that id kept in
retail, under `#if !defined( ID_PS2 ) || PS2_D3BFG_DEBUG`:

- `idGameLocal::RunDebugInfo` and `ShowTargets` (the per-frame `g_show*` drawing), entity
  editing selection and dragging in `idPlayer`, the `idTestModel` entity class;
- the debug interfaces of AAS (`Stats`, `Test`, `ShowWalkPath`/`ShowFlyPath`, all of
  `AAS_debug.cpp`) and collision (`DebugOutput`, `DrawModel` and its helpers), every
  physics `DebugDraw`/`DrawVelocity`, `idAI::DrawRoute` and `idClip::DrawClipModels`;
- 107 debug-cvar blocks in live functions (`ai_debug*`, `ai_show*`, `g_debug*`, `af_show*`,
  `rb_show*`, `ik_debug`, `cm_debugCollision`, `lcp_showFailures`, `swf_debug*`, `fs_debug*`,
  `s_showStartSound`, `s_drawSounds`, `decl_show`, `r_showSkel`, `g_timeentities`, ...);
- the render world's debug primitives (`DebugLine` ... `DrawText`) keep their interface but
  draw nothing.

`DEV_PRINT( call )` (`Common.h`) wraps the 42 developer-only `DPrintf`/`DWarning` calls; release
builds drop the call, its format string and its arguments. The HUD menu screens and the old
GUI's form widgets (choice, edit, field, list, slider and render windows, `ListGUI`, `RegExp`)
joined `ENGINE_SIZE_OPT_CXX_SRC`; the arcade windows, the other menus and the static/md3
model loaders were already there. `Model_md5.cpp` stays at `-O2`: its skinning is per frame.

| | `HEAD` (d50e8b1) | After | Change |
| --- | ---: | ---: | ---: |
| Release ELF file | 3,725,476 | 3,579,940 | −145,536 |
| Release `PT_LOAD` | 4,441,644 | 4,295,020 | −146,624 (`.text` −137,352, `.rodata` −8,056) |
| Debug ELF file | 4,288,036 | 4,243,748 | −44,288 (the `-Os` list only) |
| Debug `PT_LOAD` | 5,013,740 | 4,969,452 | −44,288 |

Retail release startup is 13,588,967 / 16,874,592 bytes in 74,768 allocations.


## BSS cuts, event maps and developer cvars (2026-10-31)

Fixed storage cut without measuring game content (release `.bss`, bytes):

| Symbol | Before | After | Change |
| --- | ---: | ---: | --- |
| `commonLocal.userCmdMgr` (and each map-load `emptyCommandManager` on the stack) | 45,120 | 5,640 | the ring keeps one player column on the PS2 (`USERCMD_MAX_PLAYERS`); every caller passes client 0 |
| SSD arcade pools | 56,036 | 24 | six pointers; the pools are zero-filled heap arrays from the first `idGameSSDWindow` to the last |
| collision trace work area | 26,184 | 13,092 | `Translation` and `Rotation180` share `cm_sharedTraceWork`; they never nest and each sets every field it reads |
| `idEventDef::eventDefList` | 16,384 | 4,096 | `MAX_EVENTDEFS` 1024 on the PS2 (535 registered); overflow stays a named error in `idEvent::Init` |
| `huffmanCodes` | 9,216 | 3,072 | 64-bit codes; the fixed frequency table yields at most 22 bits (computed offline), `BuildHuffmanCode_r` asserts the bound |

Per-class event callback maps hold a 16-bit index per event into one pool of every
class's callbacks (`idTypeInfo::eventCallbackPool`, index 0 null) instead of an eight-byte
callback per event. Retail startup reports 126,438 bytes for event callbacks instead of
483,640, across 155 classes and 535 event definitions.

The credits list is a static `{ type, entry }` table (635 entries) instead of 635
`Append` calls, and both configurations build without code alignment padding
(`ALIGNFLAGS`; 36 KB of release code measured on its own).

179 developer cvars are `DEV_CVAR`s: release compiles out their definitions,
registrations and readers, and runs each reader's default. They are the `g_debug*`,
`g_show*`, `g_test*`, `ai_debug*`/`ai_show*`, `aas_*` debug, `af_show*`/`af_skip*`,
`rb_show*`, `cm_draw*`, `com_sleep*`/`com_speeds`/`com_fixedTic`, `fs_debug*`, `s_show*`,
`swf_` trace and timing, `gui_debug`/`gui_edit`, renderer `r_skip*`/`r_single*`/`r_show*`
and similar controls. Found by a reference scan of every preprocessed release
translation unit, the retail containers' text resources and the test runners; each was
classified and then checked by a second reviewer. Kept: settings, gameplay tuning, `si_*`,
renderer path toggles, `s_useOcclusion`, `ai_blockedFailSafe`, `r_mergeModelSurfaces`,
anything named in data, and the six archived developer cvars (`com_showFPS`,
`g_showcamerainfo`, `g_showProjectilePct`, `popupDialog_debug`, `r_debugArrowStep`,
`swf_debug`), whose readers are guarded but whose registration preserves a saved value.

| | `HEAD` (862e439) | After the five cuts, event maps, credits and alignment | After developer cvars | Change |
| --- | ---: | ---: | ---: | ---: |
| Release ELF file | 3,579,940 | 3,520,420 | 3,483,044 | −96,896 |
| Release `PT_LOAD` | 4,295,020 | 4,109,740 | 4,063,468 | −231,552 (`.text` −88,920, `.rodata` −8,056, `.bss` −134,656) |
| Debug ELF file | 4,243,748 | | 4,180,004 | −63,744 |
| Debug `PT_LOAD` | 4,969,452 | | 4,779,884 | −189,568 |

Retail startup (`startup-game`): release 13,204,286 / 16,482,064 bytes in 74,564
allocations (13,588,967 / 16,874,592 in 74,768 before); debug 13,240,094 / 16,541,204 in
75,111.

## Allocation size histogram at retail startup (2026-11-17)

Measured for the heap replacement ([HEAP_ALLOCATOR.md](../plans/HEAP_ALLOCATOR.md)) with a
temporary debug histogram in `heap.cpp`, which was not committed. The run was `make test-headless-retail`
(debug, run `20261117T010402Z_headless_d4040a29dc57`). At `startup-game` the heap holds 13,237,998
requested / 16,538,096 backing bytes in 75,088 live allocations: 3.30 MB of wrapper and dlmalloc
overhead. Boot makes 167,613 allocations in total. Every live allocation asked for 16-byte
alignment; none asked for more.

| Live sizes | Allocations | Share |
| --- | ---: | ---: |
| 29-32 bytes (`idStr` buffers, `STR_ALLOC_GRAN` 32) | 30,921 | 41.2 % |
| 89-92 bytes | 12,056 | 16.1 % |
| 33-36 bytes | 7,058 | 9.4 % |
| 61-64 bytes | 5,184 | 6.9 % |
| 105-108 bytes | 3,076 | 4.1 % |
| up to 16 / 64 / 128 / 256 / 512 bytes, cumulative | 3,505 / 47,790 / 64,727 / 70,501 / 73,272 | 4.7 / 63.6 / 86.2 / 93.9 / 97.6 % |

By entry point: 17,356 live allocations come from `Mem_Alloc16` (`Mem_Alloc`, `Mem_ClearedAlloc`),
57,725 from `Mem_AllocAligned` (tagged `new`), 3 from global `new` and 4 from direct `heap::` calls.
SCRIPT holds 20,275 allocations of 17-32 bytes and 7,069 of 33-64; STRING holds 9,257 of 17-32;
DECL holds 11,953 of 65-128; DECLTEXT spreads from 33 bytes to 4 KiB.

Replaying the live set through candidate size-class tables, assuming the pages are perfectly packed:

| Small classes (cutoff) | Classes | Backing with `Mem_Alloc` at 16 | All natural alignment |
| --- | ---: | ---: | ---: |
| 4/64, 8/128, 16/256, 32/512 (512) | 40 | 13,630,160 | 13,589,200 |
| 4/64, 8/128, 16/256 (256) | 32 | 13,561,984 | 13,521,024 |
| **4/128, 8/256 (256)** | **48** | **13,504,640** | **13,463,680** |
| 4/128, 8/256, 16/512 (512) | 64 | 13,552,336 | 13,511,376 |

Larger requests go to TLSF, with an 8-byte header and 16-byte rounding in the model. A cutoff of 256
beats 512, because 32-byte class steps waste more than the large tier's header. With 16-byte page
headers instead of a descriptor table for every reachable page (about 75 KB), the chosen table needs
1,100 pages and 13,525,120 bytes in all. That is **about 3.0 MB less backing** than today. Keeping
`Mem_Alloc` at 16 bytes costs only about 40 KB against natural alignment for every caller.

At `main` four allocations (7,424 / 7,600 bytes) are live. All of them come from static constructors:
- `idSWFScriptObject` variable lists of the sprite and text prototypes grow through `GetVariable`
  (SWF; 896 → 1,792 → 2,688 bytes, twice). The constructors run `Set` before `main`.
- `File.cpp:752`, a global `idHashTableT<int, int>` (IDLIB_HASH, 1,024 bytes).
- `idAnimManager::idAnimManager` (`Anim.cpp:992`), its `idHashTable<idMD5Anim *>` (IDLIB_HASH,
  1,024 bytes).

## The port's own heap (2026-11-17)

`ps2::system::heap` replaced dlmalloc ([HEAP_ALLOCATOR.md](../plans/HEAP_ALLOCATOR.md)): headerless
slots in 4 KiB pages of 48 classes up to 256 bytes, TLSF above. Debug, against the same day's dlmalloc
runs on the same sources:

| Ledger (debug) | dlmalloc | Port's heap |
| --- | ---: | ---: |
| Retail `startup-game`, requested / backing / allocations | 13,231,527 / 16,531,324 / 75,081 | 13,231,527 / **13,434,232** / 75,081 |
| Retail peak arena commitment | 17,581,068 | 14,425,296 |
| Bounded headless startup, backing | 4,563,640 | 4,498,104 |
| Retail `startup-game` (release), backing / allocations | 16,482,064 / 74,564 (2026-10-31) | **13,361,680** / 74,542 |
| Retail peak arena commitment (release) | | 14,171,520 |
| Authored map fixture peak backing | 5,647,620 | 5,573,296 |

The retail boot's backing is 202,705 bytes above its requested bytes, against 3,299,797 before. At
`startup-game` the small tier holds 1,124 pages, 15 of them free; the large tier has 110,464 free
bytes, its largest free block is 22,544 bytes, and 13,584,640 bytes of gap remain between the tiers.
Tracking adds 172,912 bytes of shadow arrays, outside the ledger. The C library holds 35,064 bytes in
25 allocations, counted apart. Release keeps no requested sizes, so its `requested` equals backing.

The first UI session on the new heap crashed in `cvarSystem->Shutdown()` (a jump to 0): six
adjacent `idInternalCVar`s at 0x1FD9520-0x1FDA000, in the arena's topmost small pages, had lost
their vtables to a stack frame (`__ssprint_r` return addresses, `_impure_data`, `s_catalog`). The
main stack, 128 KiB at the top of RAM, had overflowed about 27 KB into the arena. dlmalloc never
used the arena's top before the rest, so the overflow went unnoticed. Painted at 512 KiB, the
retail menu session peaked at **154,376 bytes**; retail boot to `startup-game` uses about 103 KB.
The stack is now 256 KiB, and tracking builds stop at its bottom guard.

A second finding: two warm reloads of the same inactive movie allocated the same requested bytes
with backing 32 bytes apart. A large block whose leftover could not hold a free block kept it,
so backing depended on which free block served the request. Free-list links now sit 8 bytes into
every block (the payload in release, the header's unused tracking fields otherwise), so 16 bytes
hold a free block, every remainder splits, and backing is a function of the request alone.

## IOP boot and boot data (2026-11-17)

The console boot (`system/iop_boot.cpp`) starts ten embedded IOP storage drivers, 190,784 bytes in
production's `.bootdata` segment, which the heap holds as its arena's first block until the boot
releases it (`heap::ReleaseBootData`). Quake II's bin2c images, every module the game ran (sound
and keyboard included), stayed resident for the whole run instead.

- **Resident cost**: about 41 KB, all release `.text`/`.bss`: the boot itself 11,094 bytes (7,410 code,
  3,680 for its report and paths; `iop_boot.o`, release) and libfileXio about 30 KB, 19,456 of them its
  static RPC buffer (`__sbuff`). `PT_LOAD` is 5,003,257 debug / 4,283,321 release with the boot
  segment, 4,812,473 / 4,092,537 without it.
- **Arena**: the bounded headless boot's ledgers are unchanged (debug, `Memory baseline=0/0/0
  final=0/0/0 peak=4928519/4933352`); its arena peak is 5,049,248 against 5,049,056 before (+192
  bytes). At `startup-foundation` the released block shows as 176,864 bytes of free large-tier space
  (committed 313,008 against 136,480), reused by `startup-game` (committed 4,595,200 against
  4,594,512). On a USB boot the IOP had 1,228 KB free in one block once the storage drivers ran.

## Debug crash reports (2026-11-18)

The crash screen, call stack unwinder and exception handler (`src/ps2/debug/`) exist in assertion
builds only. Debug production `PT_LOAD` grows from 5,003,257 to 5,064,057 bytes (+60,800): the
exception report's own 16 KiB stack, the 2 KiB font, its 2 KiB report and print buffers,
libeedebug's vectors and frames, and the code. Release is unchanged at 4,283,321 bytes: the three
units compile to empty objects and nothing pulls libeedebug in.

## Cooked script program (2026-11-18)

Production loads the retail program compiled on the host (`make script-cook-retail`,
`src/tools/script_cook`) instead of compiling `doom_main.script` at game init; the engine
reference's "Cooked script program" has the design. What the compile left resident, measured by
the census the compiler now prints in debug (`SCRIPT_CENSUS` lines) on the PS2 compile:

| Part of the compiled program | Bytes | What the cooked image keeps |
| --- | --- | --- |
| `statements` (131,072 × 20) | 2,621,440 | 95,386 × 8: an op and three 16-bit def indices (763,088) |
| `variables` + `variableDefaults` (2 × 296,608) | 593,216 | 43,220 initial bytes, once (the defaults stay in the image) |
| of the 206,536 used: 1,327 string immediates in 128-byte slots | 169,856 | packed to their length |
| `functions` (3,584 × 84) plus names and argument lists | 386,208 | 3,070 × 40, names in the image's string pool |
| 20,232 `idVarDef`, 7,041 `idVarDefName`, 2,970 `idTypeDef` and their lists and hashes | ~1.1 MB | 18,522 × 8-byte defs; 7,477 name lookups (8 bytes each); 359 types |

The image is 1,531,584 bytes: 1,221,812 resident (defs 148,176, statements 763,088, lookups
59,816, strings 186,536, globals 43,220), 113,692 turned into function and type objects and
freed, and a 196,080-byte debug section (source lines and file names) that only debug builds
read. `make test-script-image` holds it to an EE compile of the same script (the
`SCRIPT_CHECK=1` production variant): identical, FNV-1a `aca1421d`.

Retail `startup-game`, same day, compile at boot (`SCRIPT_CHECK=1`,
`20261118T032312Z_headless_230e8d44faa6`) against the cooked program
(`20261118T031431Z_headless_e57d52a0a8c3`), debug:

| | Compiled at boot | Cooked |
| --- | --- | --- |
| startup requested / backing / allocations | 13,231,564 / 13,434,284 / 75,083 | 9,647,013 / 9,810,624 / 35,245 |
| arena committed | 14,162,672 | 10,167,536 |
| `SCRIPT` backing / allocations | 4,930,444 / 33,714 | 1,621,376 / 5 (196 KB of it the debug section) |
| `STRING` | 571,760 / 13,683 | 387,024 / 9,279 |
| `IDLIB_LIST` | 82,512 / 1,724 | 1,952 / 7 |
| `IDLIB_HASH` | 252,160 / 45 | 202,944 / 41 |
| tracking shadows (`HEAP metadata`) | 171,776 | 81,872 |
| "Initializing scripts" to "game initialized." | 10.85 s | 0.15 s |

Release (`20261118T032428Z_headless_931cf5794962` against yesterday's
`20261117T032816Z_headless_9a0cf445968f`): startup **13,361,680 → 9,541,700** bytes in 74,542 →
34,710 allocations (−3,819,980), arena committed 13,899,120 → 9,835,856, script init 8.84 s →
0.13 s. The bounded authored boot's `SCRIPT` is 728 bytes in 5 allocations (was 3,518,372 in 21):
startup 959,451 / 963,240 in 1,617 debug, 926,876 in 1,082 release. Runnable `PT_LOAD` loses the
compiler: 5,067,769 → 5,022,457 debug, 4,283,321 → 4,250,297 release. Saves no longer copy the
statements for their checksum (1.9 MB per save or load).

## Declaration text on demand (2026-11-24)

The PS2 no longer keeps declaration text resident: a file's declarations keep their offset, length
and MD5, and read the text again from the container when they parse (the engine reference's
"Retail containers and declaration residency"). Retail `startup-game`, the day before
(`20261123T111443Z_headless_3114ede33ab7`, debug) against on demand
(`20261124T024022Z_headless_6f2e1f854fbe` debug, `20261124T025944Z_headless_23150536a7ea` release):

| | Resident (debug) | On demand (debug) | On demand (release) |
| --- | --- | --- | --- |
| startup requested / backing / allocations | 9,647,013 / 9,810,624 / 35,245 | 5,384,549 / 5,389,144 / 22,789 | 5,156,104 / 5,156,104 / 22,252 |
| arena committed | 10,167,536 | 5,711,728 | 5,423,040 |
| heap gap at `startup-game` | 17,169,168 | 21,629,072 | |
| `DECLTEXT` backing / allocations | 4,411,312 / 11,947 | none allocated | none allocated |
| `DECL` | 1,154,696 / 13,172 | 1,144,476 / 12,661 (the Huffman tree's 511 nodes gone) | |
| tracking shadows (`HEAP metadata`) | 81,872 | 58,096 | |
| filesystem start to `startup-game` (PCSX2) | 7.9 s | 4.4 s | 3.6 s |

Release a day earlier was 9,541,700 bytes in 34,710 allocations (2026-11-18): −4,385,596. The
runnable `PT_LOAD` loses the Huffman code: 4,263,801 → 4,257,785 release; debug 5,090,169 →
5,086,329 with the `ps2_verifyDeclText` check added. Reading all 11,947 retail declarations
(6,615,438 bytes, the largest 32,961) back takes 1.1 s in scan order and 3.4 s in a scattered
order in PCSX2; through `OpenFileRead`, which reads a container entry whole, it took 58 s.


## World textures streamed (2026-11-24)

The map's D3TX no longer loads whole. Its header and tables stay resident, and each texture's file
streams into its own `TAG_RENDER` copy on the background loader thread (RENDERING_ARCHITECTURE.md
10.5, "Streaming as built"). Measured over mars_city1's retail gate in PCSX2 (`host:`, debug,
`20261124T055213Z_world_retail_96c80ff9d942` NTSC, `20261124T055258Z_world_retail_0807a51d1ad1` PAL):

| | Whole file (before) | Streamed |
| --- | --- | --- |
| D3TX in EE memory at load | 3,047,744 (one allocation) | 12,504 of tables, plus 4,116 of area and neighbour lists (1,661 entries) |
| Copies after the first view (area 2) | | 73 textures, 972,800 bytes |
| Copies at the most (seven views, both standards) | 3,047,744 | 99 textures, 1,213,888 bytes |
| Reads refused, draws missing a read | | 0, 0 |
| Passes that waited (jumps with reads outstanding) | | 3, 47 ms in all |

Copies are 64-byte multiples, 2,720 bytes over the 1,211,168 read. The budget (2 MiB) never bound in
the gate. Every capture matched the whole-file runs byte for byte, and shutdown returned the startup
ledger exactly. The worst area with its neighbours wants 1.65 MB plus the 0.33 MB sky (the cook's
per-area lists, measured offline), within the budget.

## Static mesh props merged (2026-11-25)

The world cook merges mars_city1's static `func_static` mesh props into the areas
(`"mesh_models": true`, RENDERING_ARCHITECTURE.md 20.1). Retail gate runs
`20261124T133622Z_world_retail_b06a8a8b0b44` (NTSC) and `20261124T133732Z_world_retail_b79b02600874`
(PAL), debug:

| | Before | Props merged |
| --- | --- | --- |
| World triangles / batches | 53,957 / 2,718 | 83,659 / 3,397 |
| D3WD (loaded whole, `TAG_RENDER`) | 3,234,032 | 4,494,064 (1,260,032 more; 357 merged-entity records) |
| D3TX file / textures / whole-map VRAM | 3,047,744 / 295 / 2,395,904 | 4,040,832 / 382 / 3,351,552 |
| Texture copies at most (streamed) | 1,213,888 | 1,388,928 |
| NTSC arena at the most | 1,011,456 of 1,064,960 | 1,027,328 of 1,064,960 |
| PAL north view's diffuse and pages | 653,824 of 655,360 | 791,296: loaded mid-pass |

The lighting bake lights the props per vertex: 420 vertex-lit surfaces, the lightmap pages
unchanged (8, 10,683 charts).

## Retail map game data (2026-11-27)

M3.1 (docs/plans/M3_TODO.md): mars_city1's game data loaded the way `idGameLocal::LoadMap` loads
it, by the debug command `ps2_mapdata game/mars_city1` in the retail headless package, twice. Gate
run `20261127T123830Z_headless_c4526de5ee87` (debug, requested bytes of the whole ledger; each
step's peak is its own, `heap::ResetPeaks` between steps):

| Step | Ledger after | Change | Peak in the step | EE ms (cold / warm) |
| --- | --- | --- | --- | --- |
| Before (NOMAP, after `startup-game`) | 5,819,031 | | | |
| `maps/mars_city1.resources` mounted (its 2,721-entry table) | 6,652,251 | +833,220 | 6,871,506 | 53 / 102 |
| Entities from the cooked `mars_city1.d3me` (2,026 entities) | 8,095,507 | +1,443,256 | 8,369,928 | 381 / 150 |
| Collision: the retail `.bcm` (425 models), the entities' `.bcmodel` preloads, the materials they name | 14,273,491 | +6,177,984 | 20,149,691 | 1,002 / 818 |
| AAS: the text `mars_city1.aas48` (the other five types are not shipped) | 15,443,355 | +1,169,864 | 18,196,700 | 3,328 / 2,202 |
| All of it freed | 6,240,887 | the cold cycle keeps 421,856 | | 4,442 / 5,006 |

- The warm cycle ends on the ledger it began with, to the allocation (6,240,887 / 6,261,216 /
  25,683); the cold cycle keeps the 558 materials it parsed, their 728 game images (84 KB,
  `TAG_IMAGE`) and other declarations. Shutdown returns to 0/0/0.
- The collision step's tags: `TAG_COLLISION` 5,799,776 resident (peak 6,297,688); `TAG_TEMP` peaks
  at 5,378,192, the whole `.bcm`, which `LoadCollisionModelFile` reads into memory
  (`OpenFileReadMemory`) and frees; `TAG_MODEL` 417,496 in 37 allocations.
- In all, the game side of the map holds 9.62 MB above the NOMAP ledger and peaks 14.33 MB above
  it while the collision loads. `ExecuteMapChange` loads the render world first, so that peak lands
  on top of the 5.78 MB D3WD: about 25.9 MB of ledger, before any entity spawns, against an arena
  of about 27.3 MB (debug, `startup-game` committed plus its gap). The `.bcm` held whole is the
  lever: 5.4 MB of the peak.
- The text `.map` (the first measurement, before the D3ME): its parse took 51.9 s of EE time cold
  and 12.0 s warm, peaked at 18,940,799 (12.29 MB above the mounted container) and held 6.79 MB of
  brushes and patches until `RemovePrimitiveData`; the entities left after it were 8,095,507, the
  ledger the D3ME builds. Its geometry CRC came out 0x8876776c against the retail files' 0x8b89b51c
  (doom3-engine-cpp.md, "Cooked map data").
- Freeing takes 4.4 to 5.0 s, unexplained yet; it was 3.9 s with the text map's entities alone
  (since found: `idStrPool::FreeString`, next section).

### The `.bcm` streamed and the AAS cooked (2026-11-28)

The two M3.1 follow-ups, measured by the same gate (run `20261128T061235Z_headless_9c1acd20b93c`,
debug, the same steps). The collision loader reads the `.bcm` through a streamed file
(`ps2::system::fs::OpenStreamed`, a 32 KiB window over `ReadFileRange`), and the AAS loads from a
host-cooked D3AS (`mars_city1.aas48.d3as`, 956,444 bytes) streamed straight into its lists:

| Step | Ledger after | Change | Peak in the step | EE ms (cold / warm) |
| --- | --- | --- | --- | --- |
| Before (NOMAP, after `startup-game`) | 5,819,065 | | | |
| Container mounted | 6,652,285 | +833,220 | 6,871,540 | 53 / 59 |
| Cooked entities | 8,095,541 | +1,443,256 | 8,369,962 | 377 / 151 |
| Collision, the `.bcm` streamed | 14,273,525 | +6,177,984 | **14,804,481** (20,149,691) | 1,204 / 1,009 (1,002 / 818) |
| AAS from the D3AS | 15,444,381 | +1,170,856 | **15,513,165** (18,196,700) | **355 / 341** (3,328 / 2,202) |
| All of it freed | 6,241,913 | the warm cycle exactly | | 4,111 / 4,192 |

- The ledger before is 34 bytes above 2026-11-27's (the `ps2_verifyAAS` command's registration).
- Collision: `TAG_TEMP` peaks at 33,076 bytes (the streamed file and its window) where the whole
  `.bcm` took 5,378,192; resident memory is unchanged to the byte. The step took about 0.2 s more
  in PCSX2, whose HostFs timing is not a console's.
- AAS: `TAG_TEMP` peaks at 69,744 (the window, the cooked area records and the strings) where the
  text took 1,961,240 for the file and as much again in `TAG_IDLIB_LEXER`. The resident AAS is
  992 bytes above the text parse's. Three index lists moved from `TAG_IDLIB_LIST` to `TAG_AAS`
  (id's `ParseIndex` takes a list of the default tag): `TAG_AAS` 1,119,760 in 11,056 allocations,
  11,039 of them reachabilities.
- The game side of the map now peaks 9.69 MB above the NOMAP ledger (14.33 MB), in the AAS step.
  On top of the 5.78 MB D3WD that is about 21.3 MB of ledger against the 27.3 MB arena, where
  2026-11-27's estimate was 25.9 MB.
- **Where the free time goes** (`MAPDATA_FREE`): the AAS 44 to 46 ms, the collision models 208 to
  293 ms, the container 6 to 8 ms, and `delete mapFile` 3,849 ms: the entities' 16,334 pairs free
  their pooled keys and values through `idStrPool::FreeString`, which for every string it frees
  walks the pool's whole hash table and index chain (`idHashIndex::RemoveIndex`) and shifts the
  pool list. Quadratic in the strings; every map unload paid it.
- **Both fixed the same day** (run `20261128T064346Z_headless_ee75265399ed`): the pool's free moves
  its last string into the freed slot, so `delete mapFile` takes 52 ms and the whole free 316 / 399
  ms (cold / warm); `idReachability`'s new virtual destructor adds 4 bytes to each of the 11,039
  reachabilities, so the AAS step ends at 15,488,537 (+44,156, `TAG_AAS` 1,163,916) and peaks at
  15,557,321, 9.74 MB above NOMAP. The warm cycle still frees back to its ledger exactly.
- **Corrected (2026-11-28):** `ps2_mapdata` passed `collisionModelManager->Preload` the stripped map
  name, which found no `maps/game/mars_city1.preload`, so the 183 entity `.bcmodel`s the game
  preloads were never loaded. With them (run `20261128T081609Z_headless_401d10305c8f`) collision
  ends at 18,116,786 (+9,998,684) and takes 1,951 / 1,557 ms; the AAS step ends at 19,331,798,
  13.56 MB above NOMAP, peaking at 19,401,574.

### The M3.2 spawn survey (2026-11-28)

`ps2_mapspawn game/mars_city1` (debug, production, the retail headless package with the D3WD):
- Startup: `uiManager->Init` adds 22,528 bytes in 129 allocations (`startup-game` 5,407,365).
- The map's GUIs (`uiManager->Preload`, the `.bgui`): +431,918, peak +745,487, 72 ms.
- The render world (the D3WD and its area models): +7,668,000 (`TAG_RENDER` 6,294,520 in 29,
  `TAG_SRFTRIS` 386,240, `TAG_RENDER_STATIC` 318,232), 774 ms.
- `InitFromNewMap` then runs out of memory while the AAS loads: 26,777,424 backing live in 61,466
  allocations against a 27,232,976 arena.
- Without the render world (`noworld`) it reaches the entities and runs out at 25,439,728 live,
  reading a 1,478,623-byte md5 animation whole (`TAG_TEMP`): `TAG_COLLISION` 9,459,728,
  `TAG_MD5_ANIM` 2,852,080 (408 animations), `TAG_RESOURCE` 1,895,760 (the containers' tables),
  `TAG_SCRIPT` 1,623,536, `TAG_AAS` 1,452,448, `TAG_DECL` 1,389,024, `TAG_IDLIB_HASH` 1,085,088,
  `TAG_IDLIB_LIST` 861,360, `TAG_PARTICLE` 680,288, `TAG_STRING` 634,720, `TAG_MODEL` 508,680.
- **The whole spawn**, with PCSX2's `ExtraMemory` (128 MB) and the heap's `kMaxArenaBytes` raised to
  128 MB in a build never committed: `InitFromNewMap` takes 17,866 ms and ends at 65,683,006
  requested (66,099,484 backing, 171,121 allocations); 60 frames add 1.05 MB (66,728,546) at 16 ms
  each; `MapShutdown` leaves 46,358,978 (id keeps animations, models, GUIs and declarations until a
  level load purges them) and the end 39,248,254. The spawn's largest tags (requested):

  | Tag | After the spawn | Left after `MapShutdown` |
  | --- | --- | --- |
  | `MD5_ANIM` (414 animations, 1,656 allocations) | 16,976,932 | 16,976,932 |
  | `COLLISION` | 9,426,908 | 0 |
  | `RENDER` (the D3WD) | 6,294,520 | 6,294,520 |
  | `IDCLASS` (entity objects, 2,335) | 4,641,456 | 1,248 |
  | `OLD_UI` (window GUIs, 49,183 allocations) | 4,468,448 | 4,468,448 |
  | `TRI_VERTS` | 2,401,088 | 2,401,088 |
  | `IDLIB_HASH` | 2,360,960 | 1,336,960 |
  | `RESOURCE` (container tables) | 1,895,700 | 1,079,400 |
  | `IDLIB_LIST` | 1,828,094 | 954,942 |
  | `DECL` | 1,703,856 | 1,704,336 |
  | `SCRIPT` | 1,643,636 | 1,621,248 |
  | `AAS` | 1,452,076 | 1,465,072 |
  | `TRI_SIL_EDGE` | 1,014,832 | 1,014,832 |
  | `STRING` | 955,511 | 915,831 |
  | `ANIM` | 929,096 | 924,784 |
  | `MODEL` | 836,322 | 836,186 |
  | `PHYSICS_AF` | 828,736 | 0 |
  | `PARTICLE` | 680,260 | 680,260 |
  | `TRI_INDEXES`, `TRI_SIL_INDEXES` | 488,466 each | 488,466 each |

### md5 animation frames on first use (2026-11-29)

The memory plan's steps 0 and 1 (M3_TODO). `make HEAP_ARENA_MB=128` now builds the survey's
128 MB debug variant (`build/debug-heap128`; its `PT_LOAD` is 5,202,617, the larger page bitmap),
and `src/tools/scripts/run_mapspawn.py --heap 128` runs it with `ExtraMemory` set for the one run.
An md5 animation keeps its header, joints and base frame from `GetAnim` on and reads its bounds
and frames the first time they are needed; `ps2_animCache` (2048 KB) unloads the least recently
used (doom3-engine-cpp reference, "md5 animation frames on first use"). mars_city1 with the render
world, debug (requested):

| Checkpoint | Before (2026-11-28) | After | `MD5_ANIM` after |
| --- | --- | --- | --- |
| After the spawn | 65,683,006 | **49,751,190** (−15.93 MB) | 1,033,380 in 854 (16,976,932 in 1,656 before) |
| After 60 frames | 66,728,546 | 51,672,602 | 1,909,252 in 938 |

- The spawn uses 13 animations' frames (77,256 bytes); 60 frames 55 (952,624 bytes), no unload. The
  414 headers hold about 0.96 MB. `InitFromNewMap` takes 13,025 ms (17,866): most of the saving is
  the frames no longer read.
- With `ps2_animCache 256` the frames load 289 times and unload 260 in 60 frames, 21 ms each
  against 16; after the frames the ledger is 0.71 MB lower.
- `verifyanims` holds all 414 to `LoadBinary`'s whole read: no value differs (at either budget).
- What the spawn still needs above the 27.2 MB arena: about 22.5 MB, the plan's later steps.

### Binary models without silhouette data (2026-11-29)

The memory plan's step 2. The binary model loaders skip what only stencil shadows read
(doom3-engine-cpp reference, "Binary models without silhouette data"). mars_city1 with the render
world, debug, 128 MB (requested):

| Tag after the spawn | Before | After |
| --- | --- | --- |
| `TRI_SIL_EDGE` | 1,014,832 in 1,074 | 61,200 in 425 |
| `TRI_SIL_INDEXES` | 488,466 in 1,076 | 30,600 in 425 |
| `TRI_DUP_VERT` | 218,848 in 802 | 54,400 in 425 |
| **The spawn** | 49,751,190 | **48,175,244** (−1,575,946) |

- After 60 frames 50,096,656 (51,672,602); `InitFromNewMap` 12,787 ms (13,025). The same entities.
- What is left of the three tags is 425 copies of id's default box (12 triangles): model names
  without an extension (the inline `func_static_N` brush models) that `FindModel` cannot load make
  default models without a warning.

### Compact container tables (2026-11-29)

The memory plan's step 3 (doom3-engine-cpp reference, "Retail containers"): each container's table
keeps 12 bytes an entry and the names in one block, instead of a 300-byte `idResourceCacheEntry`.
mars_city1 with the render world, debug, 128 MB (requested):

| Checkpoint | Before | After | `TAG_RESOURCE` after |
| --- | --- | --- | --- |
| NOMAP (`mapspawn-begin`) | 5,843,226 | **4,939,374** (−903,852) | 175,540 in 4 (1,079,400 in 2) |
| After the spawn | 48,175,244 | **46,668,876** (−1,506,368) | 389,320 in 6 (1,895,700 in 3) |
| After 60 frames | 50,096,656 | 48,590,288 | |
| `end` | 22,616,364 | 21,712,512 | 175,540 |

- The retail headless gate's `startup-game` (debug): 4,503,657 requested / 4,508,904 backing in
  22,923 allocations (5,407,509 / 5,412,712 in 22,921).
- `TAG_IDLIB_HASH` is unchanged: the hash's index is sized to the entries once (`ResizeIndex`),
  which is where id's growth ended too. The same entities and warnings.

### Window GUIs paged by distance (2026-11-29)

The memory plan's step 4 (doom3-engine-cpp reference, "Window GUIs paged by distance"): an entity's
GUI keeps its windows only within two portal hops of the player and frees them past three, keeping
its state dict. mars_city1 with the render world, debug, 128 MB, from the player start (requested):

| Checkpoint | Before | After | `TAG_OLD_UI` after |
| --- | --- | --- | --- |
| After the spawn | 46,668,876 in 168,647 | **42,787,744** in 123,889 (−3,881,132) | 829,668 in 9,155 (4,469,984 in 49,183) |
| After 60 frames | 48,590,288 | 44,812,776 | 924,104 in 9,568 |

- 24 GUIs stay loaded at the start (the 22 near screens and panels and two weapons' screens), 72 are
  paged out, none with a windows image: no window script ran on them. The frames' passes page 6 in
  that spawned far from the start (bound entities move at the first frame). The other 0.24 MB of the
  spawn's saving are allocations the windows made outside `TAG_OLD_UI` (`TAG_CRAP` parse state among
  them) and the heap's slack.
- The spawn takes 12,314 ms (12,798): fewer windows built, and each build a third cheaper.
- What paging keeps: the map's `.bgui` tokens (431,918 bytes from `uiManager->Preload`), which a
  page-in parses again, stay for the whole map, as id kept them. NOMAP is 144 bytes more (4,939,518),
  the `ps2_guiPaging` cvar.

### Hash, list and pool sizing (2026-11-29)

The memory plan's step 5 (doom3-engine-cpp reference, "Dicts sized to their pairs"). The owners of
`TAG_IDLIB_HASH` and `TAG_IDLIB_LIST` after the spawn, counted by a probe in `ps2_mapspawn` that was
not kept: dicts with pairs, 4,376 of them.

| Dicts | Count | Pairs | Pairs a dict |
| --- | --- | --- | --- |
| Entities' spawn args | 2,111 | 72,808 | 14 at 8 or fewer, 179 at 16, 1,054 at 32, 808 at 64, 56 more (226 the most) |
| The map's entities (`idMapFile`) | 2,026 | 16,334 | 1,324 at 8 or fewer, 528 at 16, 174 at 32 |
| Entity definitions | 239 | 15,894 | 77 at 16 or fewer, 52 at 32, 57 at 64, 53 at 256 (218 the most) |

Each had a hash of 128 heads (512 bytes; 64 for the map's entities), and its pair list (8 bytes a
pair) and the hash's index (4 bytes) grew 16 entries at a time. mars_city1 with the render world,
debug, 128 MB (requested):

| Checkpoint | Before | Hashes grown | Condensed too | Smoke pool too |
| --- | --- | --- | --- | --- |
| `TAG_IDLIB_HASH` after the spawn | 2,241,760 | 1,307,128 | 1,158,852 | 1,158,852 |
| `TAG_IDLIB_LIST` after the spawn | 1,813,534 | 1,813,534 | 1,649,542 | 1,649,542 |
| NOMAP (`mapspawn-begin`) | 4,939,518 | | | **4,398,194** (−541,324) |
| After the spawn | 42,787,744 | 41.85 MB | 41.54 MB | **41,000,108** (−1,787,636) |
| After 60 frames | 44,812,776 | | | 43,027,004 |
| `end` | | | | 16,572,264 |

- The allocation counts do not change (123,889 after the spawn): the same lists and hashes, smaller.
- The retail headless gate's `startup-game` (debug): 3,962,477 requested / 3,967,716 backing in
  22,924 allocations (4,503,801 / 4,509,048).
- What is left: the dicts' pairs, exact now (about 0.84 MB of list and 0.42 MB of index), the
  `.bgui` tokens (0.40 MB of list), and 218 KB of hashes at NOMAP (the declaration, cvar, command,
  container and string pool tables, sized by id to 1,024 heads).
- No smoke was emitted in the 60 frames (`no free smokes` never printed); a fight is the test of 2,048.

### The collision survey (2026-11-29)

`run_mapspawn.py --heap 128 --collision` after mars_city1's spawn and 60 frames: `TAG_COLLISION`
holds 9,426,908 bytes in 4,031 allocations, 608 models. id's structures: a vertex 24 bytes (12 of
them `checkcount`, `side`, `sideSet`, per-trace caches), an edge 36 (the same 12), a polygon 60 plus
4 an edge, a brush 60 plus 16 a plane, a node 28, a polygon or brush reference 8, a model 160.

| Models | Count | Bytes (id's `usedMemory`) | Vertices | Edges | Polygons | Brushes | Nodes | References |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| The world (`worldMap`, from the `.bcm`) | 1 | 5,198,388 | 27,642 | 48,939 | 19,886 | 3,966 | 12,149 | 55,830 |
| Inline brush models (`func_static_N`, the `.bcm`) | 424 | 495,896 | 3,192 | 5,633 | 2,358 | 106 | 424 | 2,464 |
| Model files (`.lwo`/`.ase`, their `.bcmodel`s) | 183 | 3,586,616 | 12,425 | 26,274 | 14,231 | 46 | 36,171 | 41,210 |

- The world's bytes: edges 1.76 MB, polygons 1.43, vertices 0.66, brushes 0.56, references 0.45,
  nodes 0.34.
- 187 inline models are empty (no polygon or brush) and cost 42 KB with their headers.
- 66 of the 183 model files have no spawned entity's clip model using them (236 KB): the map's
  preload manifest loads them (gibs, debris, weapons' models among them).
- **Over-split model trees:** `mc_outside.lwo` takes 1.23 MB for 2,327 polygons: 25,862 nodes and
  20,192 polygon references, where most models have a node or a few. `hangar1b.lwo` (5,496 nodes) and
  `mc_outside2.lwo` (3,552) are the same; the model files' nodes and references take 1.34 MB in all.
- A compact layout (estimate): a vertex its 12-byte point, an edge 20 (u16 vertex indexes, normal,
  flags), a polygon 52 plus 4 an edge, a brush 40 plus 16 a plane, a node 16 with index ranges, a
  reference 2 or 4, the vertex and edge caches in a small table keyed by index and trace instead of
  every element: 9.38 → 6.16 MB, the world 5.20 → 3.51. Rebuilding the over-split trees and loading a
  model file with its first entity would take about 0.6 MB more.

### Collision trees collapsed (2026-11-29)

A model file's collision tree collapses as it loads: every subtree of at most 32 distinct polygons
and brushes becomes one leaf (`CollapseTree`, `ps2_cmLeafItems`). A host model of the retail files
(the trees read from the `.bcm` and `.bcmodel`s) gave the choice of leaf size:

| Leaf size | Model files' nodes and references (152 in the map's container) | World's |
| ---: | ---: | ---: |
| id's trees | 1,342,872 | 786,812 |
| 16 | 307,960 | 654,108 |
| 32 | 208,504 | 542,188 |
| 64 | 164,432 | 430,660 |

- The world keeps id's tree: collapsed to 32 its traces took 1.46 s instead of 1.00 in PCSX2 for 0.24 MB.
  The model files' traces took the same time (4.28 s, 4.29).
- **Results** (debug, 128 MB, mars_city1): `TAG_COLLISION` after the spawn **9,426,908 → 8,292,540**
  (−1,134,368, the host model's figure exactly), in the same 4,031 allocations; the spawn **41,000,108 →
  39,865,884** requested; NOMAP and `end` +144 bytes (the debug cvar). `mc_outside.lwo` 25,862 nodes →
  706, `hangar1b.lwo` 5,496 → 106, `mc_outside2.lwo` 3,552 → 92.
- **Model files with their entities, measured and dropped:** without the preload manifest, 8 models
  (53,408 bytes: weapons' and the flashlight's world models) wait for first use; 58 more (182,192 bytes:
  dropped items, shrapnel) are loaded by `CacheDictionaryMedia`'s precache of every `model*` key. Either
  would read a file in the middle of play when first used (an item dropped, a weapon fired), 12 to 33 ms
  a read on a console, for 0.24 MB. id's preload and precache stay. (Both went on 2026-12-03, below:
  "Weapon view models and collision models on first use".)

### Collision per-trace state apart from the models (2026-11-29)

id's vertex (24 bytes) and edge (36) carry a trace's working state: `checkcount` (touched in this
trace), `side` and `sideSet` (sidedness against the trace model, cached for the trace). On the PS2 that
state lives in two manager arrays indexed by element (`cm_traceCache_t`, 12 bytes an entry), shared by
every model since a trace runs against one model and stamps with the trace's `checkCount`; they grow at
a trace's start to the model's vertex and edge counts and are freed with the map. A vertex is its point
(12 bytes) and an edge 20 (16-bit vertex indexes). No cooked format: id's `.bcm`/`.bcmodel` hold
everything, and the loader skips the serialized state.

| mars_city1 after the spawn (debug, 128 MB) | Before | After |
| --- | ---: | ---: |
| Vertices (43,259) | 1,038,216 | 519,108 |
| Edges (80,846) | 2,910,456 | 1,616,920 |
| Per-trace arrays (the world's 27,642 vertices and 48,939 edges) | — | 918,972 |
| `TAG_COLLISION` | 8,292,540 | **7,397,956** (−894,584) |
| The spawn, requested | 39,865,884 | **38,971,300** |

- Every model answers the same: `ps2_mapspawn ... collisionhash` hashes 370,200 tests (translations,
  rotations, contents, contacts) over all 608 models, and both builds give `76b1eb81`, model for model.
  The tests take 15.51 s instead of 15.25 in PCSX2 (+1.7%: an element's index computed from its pointer).
- The world sizes the arrays. Shrinking them further needs a per-trace table keyed by element, which
  must never lose an entry within a trace (contacts would repeat): about 0.85 MB more, for a lookup on
  every access. Other exact levers left: a polygon's contents and material as a 16-bit index into a
  model table and a 16-bit edge count (36,475 polygons, about 0.29 MB); node references as arrays of
  pointers instead of lists (about 0.27 MB).


### Static models folded into the world (2026-11-30)

The memory plan's step 7. The world cook already drew 330 of mars_city1's func_statics into the areas
whole; 328 of them are named by no other entity's value and no string in the map's script, and carry
only keys that place and draw their model (the other two have GUIs). The D3WD (v6) marks those
records folded, and `idGameLocal::SpawnMapEntities` leaves them unspawned: each one's clip model is
placed as `idStaticEntity` would place it and linked to the world entity (doom3-engine-cpp reference,
"Static models folded into the world"). mars_city1 with the render world, debug, 128 MB (requested;
`ps2_foldStatics 0` is the before):

| Checkpoint | Spawned | Folded | `TAG_IDCLASS` | `TAG_TRI_VERTS` |
| --- | ---: | ---: | ---: | ---: |
| After the spawn | 38,971,444 | **37,735,284** (−1,236,160) | 4,641,456 → 4,270,160 | 2,401,088 → 1,867,808 |
| After 60 frames | 40,998,340 | 39,588,964 (−1,409,376) | | |
| `end` | 16,572,552 | 15,814,220 (−758,332) | | |

- Per tag after the spawn: vertices −533,280 and indexes −86,952 (the 73 mesh models only folded
  entities used are never loaded, and the 108 inline default boxes are never made), entity objects
  −371,296 (2,335 objects to 2,007), lists −51,136, models −47,680, hashes −47,168, surfaces −42,560,
  strings −11,424; the 301 clip models stay (`TAG_PHYSICS_CLIP_ENTITY` −3,780: 27 folded entities are
  not solid and make none). Allocations 123,893 → 120,748.
- The models stay loaded after `MapShutdown` until a level load purges them, hence `end`'s −0.76 MB.
- The spawn takes 12,472 ms instead of 12,806; 1,698 entities spawn instead of 2,026.
- The clip world answers the same: `ps2_mapspawn ... cliphash` runs 31,488 tests (point and box
  translations, box rotations, contents, contacts) around the folded entities through `gameLocal.clip`,
  counting a hit's entity by its map name (a folded one's as the world's, an unnamed spawned one's by
  class, since its name holds its entity number). Folded and unfolded spawns hash `9bfeb000` after the
  spawn and `190d4528` after 60 frames.

### The map file freed after the spawn (2026-11-30)

`idGameLocal` kept the parsed map file (`mapFile`: every map entity's dict) for the whole session,
though nothing reads it during play. The PS2 frees it once the entities have spawned
(`InitFromNewMap`) and once a save load has relinked the folded entities (`InitFromSaveGame`); the
next `LoadMap` parses the cooked `.d3me` again, a reload of the same map too, and `GetLevelMap`
already did (doom3-engine-cpp reference, "The map file freed after the spawn"). mars_city1 with the
render world, debug, 128 MB (requested / backing / allocations):

| Checkpoint | Kept | Freed |
| --- | ---: | ---: |
| After the spawn | 37,735,284 | **37,275,340** (−459,944) |
| After 60 frames | 39,588,996 / 39,930,296 / 125,131 | 39,129,020 / 39,461,040 / 115,886 |
| After `MapShutdown` (held through the next map's load) | 22,924,944 / 23,073,236 / 90,961 | 22,222,272 / 22,361,284 / 75,772 (−702,672) |

- What the file held alone during play (a measuring step freed it after the frames): 2,026 entities
  and 16,334 pairs; the `idMapEntity` objects 137,768 bytes (`TAG_IDLIB`, 68 bytes each), their dicts'
  hashes 135,736 (`TAG_IDLIB_HASH`, two allocations a dict), pair arrays 130,672 (`TAG_IDLIB_LIST`),
  the entity list 8,192, and the strings nothing else used 47,464 (`TAG_IDLIB_STRING` and `TAG_STRING`,
  1,138 allocations): 459,944 bytes in 9,244 allocations. The dicts' pooled strings count 1.83 MB in
  all, but the spawned entities' spawn args share most of them.
- After `MapShutdown` the spawn args are gone and the file owns every string: 702,672 bytes in 15,189
  allocations, held until the next map's `LoadMap`, after its render world has loaded.
- Parsing it again from the 250,624-byte `.d3me` takes 168 ms, peaks 250,833 bytes higher (the file's
  buffer) and gives back the same ledger byte for byte.
- `ps2_mapspawn ... cliphash` hashes as before (`9bfeb000`, `190d4528`); `test-map`'s three loads of
  its authored map each parse it again.

### World packets streamed by area (2026-11-30)

The memory plan's step 8. A map's D3WD was read whole into one `TAG_RENDER` allocation; 3,779,424 of
mars_city1's 5,777,248 bytes are VU1 batch packets, which only the display list reads. The D3WD (v7)
now puts them last, an area's packets together (its batches' in batch order) with their FNV in the
area record and each batch's area in its record. `world::Open` reads the 1,997,824 bytes before
them; each area's packets are read by the background loader into a copy of their own when a pass
draws the area or one near it, validated as they land, and freed under a budget once no chain REFs
them (gs-renderer rules, "Streamed world packets"). mars_city1's spawn with the render world, debug,
128 MB (requested / backing / allocations):

| Checkpoint | Whole D3WD | Streamed |
| --- | ---: | ---: |
| After the world | 12,720,848 | **8,944,278** (−3,776,570), 549 ms against 777 |
| After the spawn | 37,275,340 | **33,498,770** (−3,776,570) |
| After 60 frames | 39,129,020 | 35,352,450 |
| After `MapShutdown` | 22,222,272 / 22,361,284 / 75,772 | 18,445,702 / 18,584,756 / 75,778 |

- The packets less 2,854 bytes and six allocations: the per-area state, the portal neighbour lists
  and the read-ahead queue. `TAG_RENDER` after the world holds 2,517,950 bytes in 35 allocations. A
  headless spawn draws nothing, so it holds no copies.
- In a drawn view the copies add what the pass and its read-ahead hold: the whole camera tour
  (7,244 frames, PCSX2, NTSC, debug, pipelined) peaked at 1,572,480 bytes and held 1,419,969 on
  average, so the world in game takes 2.2 MB less than the whole file. The retail gate's views held
  678,912 at most (11 areas).
- The read-ahead was tuned on that tour. A pass waits for the areas it draws, so a miss is a stall,
  not a fallback:

  | Read-ahead | Budget | Loads (bytes) | Read ahead of their pass | Passes that waited (ms) | Peak copies |
  | --- | ---: | ---: | ---: | ---: | ---: |
  | Two portals around the view's area | 1 MiB | 98 (6.15 MB) | 32 | 50 (280) | 1,464,320 |
  | Three portals past the drawn areas | 1 MiB | 268 (24.8 MB) | 120 | 15 (264) | 1,463,296 |
  | The same, copies wanted in the last 60 passes kept | 1.5 MiB | 91 (6.04 MB) | 84 | 2 (33) | 1,572,480 |

  Around the view alone, most waits were for areas three to five portals away, seen down a chain of
  portals: an area becomes visible only through a portal of one already drawn, so the walk starts
  from the drawn areas. At 1 MiB the central areas (1, 7, 8, 10 to 12: 270 to 411 KB of packets each)
  did not fit beside the drawn ones, and a view turning back and forth read them again and again. The
  last configuration is the one built: its one wait in the recorded tour (frame 6,775, area 36's view,
  301,648 bytes, 21 ms) and the first pass's.
- Read rates on a console are R2's hardware items: in PCSX2 `host:` a 411 KB area lands in about
  24 ms; a console's USB drive (33 ms per 32 KB read) would take about 0.4 s for it.

### mars_city1 after the memory plan's levers (2026-11-30)

The plan's step 9 (M3_TODO.md, "The memory plan"): `run_mapspawn.py --heap 128 --collision`, debug.
The spawn takes 33,498,770 bytes requested and, after 60 frames, 35,352,450 (NOMAP 4,398,482; 65.68 MB
at the M3.2 survey). By owner after the frames: collision 7,397,956 (the world's model 4,083,660, 424
inline brush models 367,464, 183 model files 1,882,764, the per-trace arrays and the rest), entity
objects 4,263,088 (2,006), declarations, the script program and strings 4,468,435, md5 animations and
their tables 2,882,320, the render world 2,517,950, lists and hashes 2,455,834, render models
3,871,352 (with the map's 371,146 of `MODEL`), AAS 1,465,072, articulated figures 997,152, window GUIs
924,104, render entities and lights 670,512, the rest 3,438,675. A drawn game adds the streamed copies
(the whole tour's peaks: 3,387,072 of textures, 1,572,480 of packets) and the HUD and PDA movies (not
measured): about 40.5 MB against the 27.2 MB heap. What could page by area totals about 9 MB, of which a
worst-case view keeps about a third; the decision between paging and sections is in M3_TODO.md.
After `MapShutdown` 18,445,702 bytes stay and 15,111,548 after the world unloads, against 4,398,482
before the map: the models, animations, AAS and declarations id keeps until the next level load
purges them (M3.3).

### Section 0 through Common's map change (2026-12-02)

M3.3's first loads (`map game/mars_city1`, debug, the normal 32 MB heap; M3_TODO.md, M3.3 and S7).
`ExecuteMapChange` loads section 0 with the player, runs its 100 settling frames, and the ledger after
20 more is 22,845,684 bytes requested (23,033,256 backing, 78,540 allocations; 4,398,802 before the
map), against the 19,969,698 of `ps2_mapspawn ... section 0` without a player. The player's share:
`MD5_ANIM` +1.50 MB (its animations' headers and the frames its idle plays, within the 2 MB frames
budget), `TRI_VERTS` and `TRI_INDEXES` +0.64 MB (its mesh, head and hands), `OLD_UI`, `ANIM`, `DECL`,
`IDCLASS` and the rest about 0.7 MB. The arena peaked at 24,188,000 bytes committed over three cycles.

Leaving through `disconnect` (id's level purge without the shell) keeps 6,242,988 bytes requested:
1.84 MB above the boot ledger, in the shells id's purge leaves (purged declarations keep their
objects, models their `idRenderModel`, images their `idImage`; `IDLIB_LIST` 0.44 MB, `DECL` 0.37,
`STRING` 0.17, `MATERIAL` 0.16, `IMAGE` 0.15, `MODEL` 0.14 and one model's 127 surfaces), and every
later cycle loads and leaves on exactly the same ledgers. Before the fixes the first exit kept
11.97 MB (the walk that allocated 9,000 material objects, the AAS, the animations, the static
buffers' shadow vertexes) and the second load ran out of heap in `R_CreateStaticBuffersForTri`.
The retail gate's figures are a little higher (23,078,432 loaded, 6,471,316 left), since its
`ps2_mapdata` steps warm a few caches first.

The same load in a visible package (`make test-map-retail`, debug, NTSC and PAL alike within 1.4 KB)
holds 23,678,066 bytes requested loaded (23,866,784 backing, 78,691 allocations; peak 23,936,014,
arena 24,605,296 committed) and 7,071,714 left: 0.83 MB more both ways, which the visible package
holds from boot (its catalog, console charset and fonts; not broken down by tag yet). The loading screen holds its picture only during
the load: the GSTX's two decoded pages (245,760 bytes), its CLUT texture and its tables, about
0.25 MB, freed before the map's first frame.

### The menu's New Game (2026-12-03)

The same section loaded from the native menu on the retail data (`make test-map-retail`'s menu
session, debug; NTSC and PAL within 3 KB):

| Checkpoint | Requested | Backing | Allocations |
| --- | --- | --- | --- |
| Menu on Difficulty | 14,087,709 | 14,172,656 | 37,456 |
| Menu released (the image pages not measured apart: about 1.7 MB less) | 8,170,746 | 8,179,792 | 23,402 |
| Map loaded, 20 frames in (peak 24,873,548; arena 25,548,928 committed, 1,681,280 gap) | 24,615,664 | 24,804,828 | 78,860 |
| Map left, menu reopened | 15,821,439 | 15,944,988 | 49,092 |

- A visible package that never opened the menu holds 5,073,760 bytes before a map. The closed menu
  left 2.86 MB above it until the image pages went too: `RENDER` +1.78 MB, the 19 catalog images'
  pages, CLUT textures and tables (1,581,056 bytes of pixels), now released for the map; and
  `BLOCKALLOC` +0.93 MB, the English dictionary's strings (`idLangDict`), which the game's
  `#str_` strings need and which stays. With the menu still open the load ran out of heap at
  26.56 MB live.
- Leaving keeps 1.76 MB above the first menu, id's purge shells (as headless, 1.84 MB).
- **Drawn.** With the map loaded from the menu, `ps2_world view` drawing the game's own world from
  the player start looking north (textures and lightmaps on: 192 batches, 89 textures resident in
  1,180,160 bytes of VRAM and their EE copies, 7 areas' packet copies, 495,040 bytes) took the heap
  to 26,540,656 bytes requested (26,731,516 backing) and the arena to 27,229,760 committed with
  448 bytes of gap; the next 80 KB request (a capture's strip storage) failed
  (`20261203T013227Z_map_menu_60b5e61b4ec5`). Drawing added 1.92 MB. In debug the player's view
  (M3.4) begins at the arena's edge; release has about 1 MB more (a 0.89 MB smaller loaded image,
  no tracking shadows).

### The English dictionary on demand (2026-12-03)

The dictionary is cooked at staging (`retail/english.uilg`, 588,928 bytes) and read through an
8-page cache (`ps2/ui/language.h`; engine reference, "The English dictionary on demand"). Debug,
NTSC menu session of `test-map-retail` (`20261203T054653Z_map_menu_3e56115fe05d` against
`20261203T031510Z_map_menu_5c4ebc9e7abf`):

| Checkpoint | Before | After | Less |
| --- | --- | --- | --- |
| Menu on Difficulty | 14,087,709 | 13,174,297 | 913,412 |
| Map loaded, 20 frames in | 24,615,664 | 23,702,252 | 913,412 |
| Its peak | 24,873,548 | 23,960,136 | 913,412 |
| Arena committed with the map | 25,548,928 | 24,637,600 | 911,328 |
| Map left, menu back | 15,850,775 | 14,935,467 | 915,308 |

- At the menu the tags moved by `BLOCKALLOC` −925,708 (`idLangDict`'s pools), `IDLIB_LIST` −72,776
  (its key-value list), `IDLIB_HASH` −53,248 (its hash) and `STRING` +138,320 (the cooked index,
  72,784, and the cache, 65,536).
- The map load from the menu still holds 0.13 MB more than the console's: the dictionary's index
  and cache now (the menu path's 0.94 MB above the console's was the dictionary).
- With the drawn figure above (26.54 MB, the arena's edge), the player's view starts about 0.91 MB
  further from it in debug; M3.4's 3 MB need about 2.1 MB more.

### Weapon view models and collision models on first use (2026-12-03)

Two loads left the map load for M3.4's memory (engine reference, same title): no collision model is
preloaded (the section manifests, `CacheDictionaryMedia`'s precache of every `model*` key,
`idTarget_SetModel`'s and `CacheWeapon`'s brass), and a weapon's view and world models wait for its
selection. The player's `Init` caches all 15 weapons `player.def` names (`def_weapon*`), and each
weapon def's media cache parsed its `viewmodel_*` and `worldmodel_*` modelDefs: md5 meshes and their
animations' headers, though weapons are disabled at mars_city1's start. Debug, `make
test-headless-retail`, the warm second cycle (`20261203T093906Z_headless_f8b733e8d6a1` against
`20261203T093301Z_headless_4af981a1a769`):

| Checkpoint | Before | After | Less |
| --- | ---: | ---: | ---: |
| Map loaded, 20 frames in (requested) | 23,076,320 | 21,745,255 | 1,331,065 |
| Backing (allocations) | 23,272,672 (80,146) | 21,922,740 (77,002) | 1,349,932 (3,144) |
| Map left | 6,471,316 | 6,290,904 | 180,412 |

The visible sessions of `make test-map-retail` (NTSC; PAL within 2 KB) hold 1.25 MB less, since the
headless gate's `ps2_mapdata` steps leave a few caches warm before its maps:

| Checkpoint | Before | After | Less |
| --- | ---: | ---: | ---: |
| Console's map loaded | 23,675,954 | 22,425,661 | 1,250,293 |
| Menu's map loaded (peak) | 23,702,252 (23,960,136) | 22,451,959 (22,709,843) | 1,250,293 |
| Arena committed with the menu's map | 24,637,600 | 23,358,608 | 1,278,992 |
| Menu back | 14,935,467 | 14,837,723 | 97,744 |

- With the drawn figure of 2026-12-03 (26.54 MB, the arena's edge, before the dictionary), the
  player's view now starts 2.16 MB from it in debug; M3.4's 3 MB need about 0.8 MB more.
- By tag, loaded: `TRI_VERTS` −534,368, `TRI_INDEXES` −142,638, `MD5_ANIM` −167,136, `ANIM` −72,440 and
  `MODEL` −72,119 (the meshes and animations, 0.99 MB); `COLLISION` −133,356; `MATERIAL` −47,488,
  `DECL` −43,828, `STRING` −39,264, `IMAGE` −24,688, `OLD_UI` −17,616, `RENDER_STATIC` −15,620 and
  the rest −37,708 (their materials, skins, sounds and declarations, 0.21 MB).
- Left: 0.18 MB fewer of id's purge shells (the models and declarations no longer named).
- Still loaded at the spawn: the held weapon's view model (the fists', `fists.md5mesh`, parsed by
  `GetWeaponDef`), and every weapon def's pickup mesh (`w_*.lwo`, about 130 KB with the brass and
  rocket meshes) and effects, which the player's `CacheWeapon` parses for all 15.
- The S6 survey (2026-12-02, no player) put each lever at 0.25 MB; with the player the view models
  are all 15 weapons', and the collision models not preloaded hold 0.13 MB once loaded.
- **Load time.** Alone, the change made debug loads slower: one headless load of section 0 (`map`,
  no `ps2_mapdata` before it) took 12.10 s against 9.34, and the menu's 19.4 s against 13.1. The
  spawn's reads and parses barely moved (container reads 291 → 320 ms, the same 375 material parses),
  and the 79 collision models it now loads took 375 ms. The cost was the debug heap's poisoning: a
  large release refilled the whole merged free block, and the free block the preload used to fill
  (the menu's release, or `ps2_mapdata`'s) now sat beside the spawn's churn, so each release beside it
  rewrote megabytes. With poisoning limited to what each release frees (HEAP_ALLOCATOR.md, "Poison")
  the same load takes 7.39 s at the previous commit and 7.05 s with this change; release builds never
  poisoned. The menu's load takes 7.6 s (`20261203T114111Z_map_menu_996cad48d0de`), its spawn as
  long as the console's: the release of the menu had left the large free block.

## Executable size: code no data reaches, debug at -Os (2026-12-04)

A second pass over the loaded image (the first: "Executable size", 2026-10-30, and the cuts after it).
At `HEAD` (7e4b4c9) production's first `PT_LOAD` segment was 4,124,281 release / 5,006,329 debug bytes
(`.text` 3.18 / 3.84 MB, `.bss` 657 / 779 KB, `.rodata` 247 / 340 KB), plus the 190,784 bytes of
boot drivers the heap takes back. The linker's `--gc-sections` already dropped nearly everything
unreferenced: a reference graph of the release ELF (`src/tools/scripts/elf_callgraph.py`: calls, address constructions and data words, with
its dominator tree, so each function's size counts what only it keeps alive) found 3,167,556 of
3,175,520 function bytes reachable. What remained was code referenced but never run on the PS2's data,
and the optimization level.

**Removed** (engine reference, "Code no retail data reaches"; release figures at `-O2` from the graph):

| What | Release |
| --- | ---: |
| The old GUI's widget and arcade windows and list GUIs (no retail GUI names them) | about 85 KB |
| Text model, animation, `.proc` and `.cm` loaders, the brush conversion and the binary-cache writers | about 55 KB |
| `idClass::ProcessEventArgPtr`'s cases for argument signatures no event uses (23 of 510 kept) | 34,700 |
| `idGameEdit`'s editor calls, curves' second derivatives, md3 and liquid models | about 30 KB |
| newlib's `scanf`, integer `printf` (through its assert and `asctime`) | about 22 KB |

**Debug builds compile all of id's code at `-Os`** (Make's `ENGINE_COLD_CXX_SRC`); release keeps `-O2`
on the per-frame id sources and the backend keeps its own split in both. Linked test ELFs with every
`-O2` object at `-Os` (backend included) measured 629,120 bytes less release `PT_LOAD` and 815,872 less
debug; turning down inlining at `-O2` instead (`-fno-inline-functions`, then also
`-fno-inline-small-functions -fno-partial-inlining`) gave only 67 to 104 KB. Release's adoption waits
for a console frame-time A/B (IMPLEMENTATION_PLAN.md, "Release id code at -Os").

Debug runnable `PT_LOAD` (with the boot data) by step:

| Step | Bytes |
| --- | ---: |
| `HEAD` | 5,197,113 |
| id's code at `-Os` | 4,408,377 |
| GUI windows and list GUIs | 4,304,633 |
| event signatures, editor calls | 4,260,345 |
| curves' second derivatives | 4,257,145 |
| text loaders, cache writers, brush conversion | 4,188,025 |
| newlib's assert, `scanf`, `asctime` | 4,164,345 |
| md3 and liquid models | **4,152,185** |

| First `PT_LOAD` segment | `HEAD` | After | Less |
| --- | ---: | ---: | ---: |
| Release | 4,124,281 | 3,859,897 | 264,384 (`.text` 243,200, `.rodata` 14,336, `.bss` 6,592) |
| Debug | 5,006,329 | 3,961,401 | 1,044,928 (`-Os` 788,736, the removals 256,192) |

Debug's image is now 101,504 bytes larger than release's (882,048 before). Stripped ELFs: 3,401,336
release, 3,380,984 debug.

- **The heap gains it all.** Retail `startup-game` (debug) holds 3,962,653 / 3,967,892 bytes in 22,926
  allocations (288 bytes and 2 allocations less: registrations of the removed code), and the heap's gap
  there grew from 22,942,496 to 23,986,976 bytes (`20261204T033215Z_headless_aeaf13dd261f`). With the
  menu's map loaded (22.45 MB, unchanged) the gap is 4,909,648 bytes against 3,871,600
  (`20261204T010807Z_map_menu_82dc1e90cd80`). With the English dictionary and the weapons' and
  collision models (2026-12-03, 2.16 MB), the player's view now has about 3.2 MB more than the drawn
  figure of 2026-12-03, which sat at the arena's edge: M3.4's estimated 3 MB, with about 0.2 MB to
  spare in debug.
- **Load time.** PCSX2 charges `-Os`'s extra instructions: debug loads of section 0 take 7.5 to 7.7 s
  headless (6.6 to 6.9) and 8.3 to 8.7 s visible (7.6 to 7.8). Release is unchanged.
- **Ragdolls settle by layout.** With debug at `-Os`, the retail gate's second and third loads held
  different ledgers in two tags: `PHYSICS_AF` (one contact constraint) and `MATH` (nine solver
  matrices), 496 bytes; a test build with the physics at `-O2` gave 4 and 36 fewer. The same 120 game
  frames ran each cycle, the seed is fixed, and filling idlib's static temp matrices with a pattern
  changed nothing; `HEAD` and the `-O2` build passed by matching on one outcome. The gate now requires
  only those tags to differ (production.md); finding what the settling depends on is M3_TODO's.

**Left as levers** (unmeasured unless stated): release `-Os` above; the fixed buffers sized by
`MAX_GENTITIES` and `MAX_EVENTS` ("Smaller static buffers", later work: the event pool 147,456 bytes,
`idPush` 114,696, the entity arrays 32,768, the GUI registers 16,896); static initializers (69 KB of
release code, one constructor call per cvar, event and class); newlib's stream `vfprintf` (the log
sink's `vprintf`, and libcdvd's `printf` through libcglue's clock read) and the integer `scanf` its time
zone parsing needs for `stat`'s `mktime`; demo recording and playback (about 6 KB, kept on purpose).
The fileXio, timer and loader buffers (31, 8 and 48 KB of `.bss`) are the SDK's or needed.
