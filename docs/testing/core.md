# Core test image procedures

Detailed acceptance for the core and platform test images (`make build-core`, `build-platform`,
`build-script`) and `make test-host`. The shared rules are in
[testing-pcsx2.md](../../.claude/rules/testing-pcsx2.md).

## Renderer

- `make test-renderer` / `make BUILD=release test-renderer` use the existing core test
  executable for the integrated GS/native-adapter scenes in NTSC/PAL, then (debug only) seventeen expected-fatal probes.
  They do not initialize real Console/Common presentation or link fixtures into production. Fifteen GS
  markers (`pipelined-present` checks the pipelined frame (2026-11-26): each
  `EndFrame(Pipelined)` returns with its chain still drawing and presents the frame before it,
  `PresentPending` shows the last one (the display reads its buffer), an immediate frame after a
  pipelined one presents both, and four presents take at least three fields; `vu-passthrough` binds the passthrough microprogram through its MPG chain, UNPACKs a
  red sprite packet into the VU double buffer, MSCALs it and checks `renderer-vu.tga` at six
  pixels, with a second bind uploading nothing and the clipper library, which passthrough does
  not call, never uploaded) require 120 presented frames, alternating contexts, a reload with smaller
  chain rings (1 KiB: 573 kicks and 562 ring restarts over four frames on 2026-11-03, against
  135 kicks and 3 restarts at 128 KiB over 120), texture dirty/eviction hazards, capture
  recovery, pressure/drains and
  exact tagged cleanup. GIF/oversized-DIRECT bounds, a deliberately stalled deadline,
  and active unsupported UI state, rectangle, invalid quad and oversized text are render-time
  assertions: fatal in assertion builds, compiled out of release, which runs only the two scenes. Five mask probes reject a second non-convex (depth) mask,
  scope leaks, unknown keys, active-count disagreement and a mask beyond the 256 replayed
  triangles. Adapter startup also rejects insufficient VRAM/pixel budgets
  without retaining partial ownership. The core checks include
  `renderer/passthrough-microprogram`: the VU rule's `passthrough.o` reached the link with
  whole-qword, 16-byte-aligned code of 4 to 16 instructions and an E bit (2026-11-03);
  `renderer/clipper-library`: the clipper library's `.vutext` symbols bracket exactly the
  instructions its generated header counts, 16-byte aligned (2026-11-21).
  Five `math/*` checks (`qword-copies`, `vu0-transform`, `vu0-lerp`, `vu0-matrix-multiply`,
  `vu0-backface-cull`) compare `ps2/qwords.h` and the VU0 macro-mode asm in
  `ps2/math/vec_mat.h` with scalar EE references on xorshift inputs: guarded buffers for the
  copies, exact results where the arithmetic is exact (identity transforms, t = 0), a 1e-4
  relative tolerance elsewhere, and matching cull verdicts away from the plane (2026-11-03).
  `math/vu0-joint-quats` and `math/vu0-joint-chain` (2026-12-11) compare `ps2/math/joints.h` with id's
  scalar joint arithmetic copied operation for operation: 64 random unit rotations and translations
  (the identity exactly), then a chain of 64 joints under random earlier parents, within the same
  tolerance; each logs a `MATH` line with its largest difference and the floats that came out
  bit-identical (6e-8 and 705 of 768 for the conversion, 2.3e-5 and 134 of 768 for the chain, whose
  sums round in VU0's accumulator). A sign error seeded into one row fails the conversion's.
  `math/transcendentals` compares the polynomial `Sinf`/`Cosf`/`SinCosf`/`Tanf`/`ATanf`/
  `ATan2f`/`ASinf`/`ACosf` of `ps2/math/math.h` (which `idMath` forwards to under `ID_PS2`)
  with newlib on 4,096 xorshift inputs plus the axes and clamp edges, logging each function's
  largest error against its bound (5e-7 for sine/cosine over [-8, 8), 1e-5 for tangent with
  |x| <= 1.2, 1e-6 to 2e-6 for the inverse functions), requires sine and cosine to equal libm
  exactly at 0 (id's code compares axes built from zero angles exactly) and within 1e-9 of libm's
  rounding residue at +-pi/2, +-pi and 2 pi,
  and requires `Floorf`/`Ceilf` to equal `floorf`/`ceilf` exactly, including at 2^23 and past
  the cvt.w.s range (2026-11-03).
  Indexed geometry adds oversized single-request, invalid local-index, nonzero-depth,
  nonfinite half-UV and additive-color failures. Run both positive standards and all
  seventeen failures sequentially: nineteen isolated emulator sessions in debug, two in release.
- `make run-renderer` holds the completed NTSC picture for 60 seconds; PCSX2's configured
  F8 saves a framebuffer screenshot. `--scenario renderer-pal --visual-wait 60 --timeout 90`
  selects PAL when invoking the runner directly with the matching `--elf`. The native
  ready file is consumed only after its closed-file log marker, and the runner releases
  the hold through `renderer.resume`. Archives flag pixel inspection as required even
  when all native/log checks pass. Native `renderer*.tga` files now stream completed
  framebuffers as checked top-down 24-bit data. The runner rejects malformed dimensions,
  header/length, 27 authored scene pixels (including bilinear interpolation and additive
  texture/vertex alpha multiplication), split-upload
  quadrants and pressure pixels; captures before/after recovery must have identical hashes.
  `renderer-ui*.tga` adds 33 glyph/cursor/color/alpha/fractional/clip comparisons, including
  additive sprites, overlapping sums, saturation, zero alpha and restored normal blending, with
  identical primary/reload images and 120/four native adapter frames.
  `renderer-indexed*.tga` adds 27 rotated/clipped glyph, solid-shape, Gouraud RGB/alpha,
  submission-order and pool-pressure pixel checks. Require 120/four frames, identical
  primary/reload captures, all three CPU pool limits reached, command drains and exact
  ledger cleanup. This extends the existing integrated fixture; no new fixture is added.
  Its pass band adds 21 more: fog-colored additive terms (one pass and two), half alpha,
  subtraction and mode 8; per-channel screen at full and half alpha; a concave L in the
  depth mask, its notch, the cleared mask and a one-line mask; replace, vertical,
  half-alpha, mode-8 and Gouraud lines. Expected values model every pass's five-bit
  storage (gs-renderer.md); x multiples of 5 and y multiples of 15 are whole pixels in
  both standards.
  A timeout-injected partial file is never accepted. Preserve images/hashes and record inspection.
  Acceptance run identities and measured budgets are in PORT_STATUS; no physical PS2
  or cache-coherency claim.

## Host tests

- The GS gate's `renderer-gs/world-graybox` loads `host:graybox.d3wd` (`make test-renderer` runs
  `make world-cook` and the runner stages it), draws it through `world_lm.vusl` from four
  cameras (room 0, room 1, through the doorway, against the divider where the near plane and
  the guard band clip; a 90-degree vertical field of view on the TV's 4:3 picture,
  `system::video::kDisplayAspect`, whatever the buffer's size) and captures `renderer-world-{room0,room1,doorway,clip}.tga`; it also
  requires one program upload, one upload of the clipper library world_lm calls, and the exact
  heap ledger after unload. The runner checks eight
  pixels a view (`renderer_capture.WORLD_SCENE_PIXELS`, per standard), chosen deep inside flat
  faces by `src/tools/scripts/world_reference.py`, a reference rasterizer of the same `.proc`,
  cameras and colour bytes that writes `src/tests/data/graybox_map/scene_pixels.json`;
  `world_reference.py --compare <tga> --view <name> --bits <16|32>` matches a whole capture
  with its reference image, and 99.4 to 99.9 % of each capture matches within the PSMCT16 model. Reference images:
  `docs/images/renderer-world-1-*-{ntsc,pal}.png`.
- `renderer-gs/gstx-images` loads the GSTX v2 fixtures `host:renderer-t8.gstx` (64x64 `PSMT8`, four
  levels, repeating) and `host:renderer-t4.gstx` (64x32 `PSMT4`, three levels, clamped), written by
  `make texture-fixture` (`src/tests/host/texture_fixture.cpp`) and staged by the runner. In the
  32-bit profile it uploads both through `DisplayList::UploadImage` at block addresses no page
  aligns (the allocation plus five blocks, the `PSMT4` file right after the 26 `PSMT8` blocks),
  draws every level 1:1 with nearest sampling at a fixed LOD (`TEX1.LCM` 1, `K` the level) from
  the cooked registers moved by `RelocateTex0`/`RelocateMiptbp`, then level 0 of each over twice
  its width (repeat and clamp), and captures `renderer-gstx.tga`. The runner compares every pixel
  of the nine sprites with the fixture's formulas (`renderer_capture.verify_gstx_scene`, 20,416
  pixels within 2 levels) and requires black just outside each one, so a swizzle, upload,
  relocation, `MIPTBP` or `CLAMP` error shows wherever it lands.
- Frame-buffer profiles: `renderer-gs/world-graybox-32` draws the same cameras with the device
  initialized in `PSMCT32` + `PSMZ16S` (`GS ready ... PSMCT32/Z16S fixed_vram=2293760`, PAL
  2,621,440) and captures `renderer-world-*-32.tga`; the runner compares them with the exact
  8-bit reference colours within 2 levels (`renderer_capture.stored()` and `tolerance()`: the
  16-bit model truncates to five bits and allows 8). `renderer-gs/frame-format-switch` draws a
  fill and a texture whose low channel bits PSMCT16 drops in the 16-bit profile, then after
  `renderer::SetFrameFormat` restarts the GS at 32 bits and again back at 16; both buffers
  hold a full-screen magenta picture before each measured frame. It logs `GS format bits=
  fixed_vram= texture_vram= uploads=` per profile (the 2 MiB texture range capped at
  1,900,544 NTSC / 1,572,864 PAL at 32 bits, one re-upload after each change), the runner
  requires those lines and checks every pixel of `renderer-format-{16,32,16-again}.tga`, and
  the two 16-bit captures must be byte-identical. Since 2026-11-06 the switch also passes
  through 32/16 (`GS ready ... PSMCT32+PSMCT16S/Z16S fixed_vram=1835008`, PAL 2,097,152; the
  lines now name profiles, `GS format bits=16/16|32/32|32/16`): `renderer-format-32-16.tga`
  reads the 32-bit draw buffer and must hold the exact colours, and
  `renderer-format-32-16-display.tga` (`gs::CaptureDisplayTga`) reads the `PSMCT16S` display
  buffer, where every pixel must be a dithered five-bit store of its colour
  (`renderer_capture.dithered_range`: the channel moved by -4..3, then truncated) and the fill
  must show more than one stored value, proving the copy dithered (three in PCSX2).
- Display modes: `renderer-gs/display-mode-switch` draws the same scene in the 16-bit profile
  at the default 512-wide FIELD mode, after `renderer::SetDisplayMode` restarts the GS 640 wide,
  at 512 in FRAME mode (a half-height buffer: 224 NTSC / 256 PAL lines) and at the default
  again, logging `GS display WxH FIELD|FRAME fixed_vram= texture_vram= uploads=` per mode
  (`fixed_vram` 1,376,256 / 1,720,320 / 786,432 / 1,376,256 NTSC, 1,572,864 / 1,966,080 /
  786,432 / 1,572,864 PAL: FRAME buffers pad to whole 64-line page rows; one texture re-upload
  per change). The runner requires those lines, checks every pixel of
  `renderer-display-{512,640,frame,512-again}.tga` at the mode's size
  (`renderer_capture.frame_size`, `fixed_vram_bytes`) and the two default-mode captures must be
  byte-identical. `rejected-partial-init` refuses a 320-wide device and FRAME mode asked for
  with the full line count. The `GS ready` line names the interlace mode before the profile
  (`GS ready NTSC 512x448 FIELD PSMCT16/Z16 fixed_vram=`).
- `make test-host` builds the texture converter and runs its library tests (glyph sets
  included), the target GSTX admission against converter output, the catalog reader
  against valid and mutated glyph tables and Python tests that drive the converter on
  synthetic containers. It also runs the real shared page-cache implementation under ASan/UBSan
  with assertions enabled and disabled. Only GS/texture submission is stubbed. Keep
  cross-image keys, LRU pressure, bad-read preservation, detach/reopen identity, fixed
  allocation ledgers, partial-init cleanup and live-image shutdown guards covered.
  These checks supplement strict EE compilation and native captures.
- `build/tests/texture_format_tests` checks GSTX v2: the GS memory emulation against
  TimeSplitters' published `PSMT8` unswizzle (levels up to 256x128, across pages) and Black's
  `PSMT4` mip placement, upload rectangles covering every footprint up to 2,048 blocks once,
  `PSMT8`/`PSMT4`/`PSMCT32`/`PSMCT16` round trips sampled through the cooked registers, the
  target validator agreeing with the cook's reader on every file, and both refusing flipped
  fields and tags (the cook alone sees a moved level or CLUT that stays in the footprint).
- `build/tests/world_tests` checks the world cook: the `.proc` parser and its refusals,
  greedy strips against their source triangles, D3WD byte-exact round trips, flipped bytes
  and semantic corruptions, and every batch of the graybox map (both topologies) and of
  large or distant synthetic grids unpacked by an independent VIF model: inside one
  306-qword input half, drawing exactly the source triangles, UVs and shaded colours.
  `test_graybox_fixture.py` checks that the graybox files are current and that their
  winding, areas, portal facing, area nodes and edges (no T-junctions) are what id's
  loader and view flood expect.

## Platform, core smoke, script and Common

- `make test-platform` stages an isolated
  manifest, ELF/symbols, logs and result under `build/test-results/<UTC-run-id>/`.
  Use `--scenario core` for the foundation bootstrap. Build the matching ELF before
  each scenario.
- The platform probe passed on 2026-10-08; archived run
  `20261008T070310Z_smoke_88ff01f3485548c6` checks timer progress/conversion,
  64-byte static/stack buffer alignment, scalar vector math and the EE FPU's finite
  divide-by-zero behavior. This does not establish EE cache coherency or GS timing.
- Latest debug/release core runs passed on 2026-10-10. Run identities,
  memory measurements and the precise foundation boundary are recorded in
  [PORT_STATUS.md](../PORT_STATUS.md). `make test-host` also runs runner
  regressions, including synthetic watchdog failures whose printed FAIL is expected.
- Shared diagnostics checks add five host regressions for channel/variadic forwarding,
  long output, assertion evaluation/disable behavior, source-location diagnostics and
  fatal/heap-failure stdout flushing. `make test-host` builds both assertion settings
  under the strict warning set and ASan/UBSan, alongside the shared heap checks.
- `heap_core_tests_0`/`_1` drive the heap's `Allocator` over private arenas against a
  reference model, in release and tracking form: the class table, alignments from 4 to 8192,
  content integrity and disjointness over random allocations, frees and reallocs (32 MiB,
  3 MiB and 600 KiB arenas), in-place realloc, both tiers filling the arena and handing the
  gap back, and the small tier borrowing large-tier holes. `test_heap_core.py` runs the
  tracking build's seeded defects: a write after free and a double free in each tier must
  each end in its own fatal. The shared target checks (`heap_tests.cpp`) add natural
  alignment, the 256/257-byte tier boundary and the C library's separate ledger.
- Shared host/EE class-allocation checks cover ordinary/over-aligned objects, oversized
  rejection without mutation, factory constructor/diagnostic/virtual-delete ordering and
  exact ledger recovery; tracking builds, which alone keep the class counters, add exact
  accounting, out-of-order free and signed counter limits. Host subprocess checks require
  allocation failure to stay fatal in both settings, and counter underflow to be fatal in
  the tracking build. These test the adapter, not a linked `idGameLocal` fixture.

- `make build-script` / `make test-script` select the isolated real script compiler and
  program (compiler mode, `-DID_SCRIPT_COMPILER`), with an empty native-event registry. `make BUILD=release test-script` verifies
  the same matrix with assertions disabled. This target has its own `-script` artifact
  directory and linker-GC boundary; it is not a resident game-link gate.
- Script runs archive authored inputs, matched images/symbols/map, flags and config.
  Positive cases require the run's completion identity; negative cases require program
  cleanup before the expected fatal diagnostic with the correct source filename.
  A watchdog, TLB error, missing cleanup or unrelated fatal cannot pass. Host classifier
  regressions verify these distinctions.
- Core smoke completion requires all seven `types/` markers: inherited/const queries,
  null/sibling rejection, separate-unit identity, actual menu/GUI/model declarations,
  and real file objects. Shared query tests also run with host ASan/UBSan. Four host
  compiler regressions reject unsafe queries and verify the desktop RTTI fallback.
  The host suite includes shared PCM/voice timing, the source inventory audit and
  filesystem sanitizer fixtures.

- Core smoke now also requires five filesystem-service markers. The runner stages
  authored directory/text/70 KiB binary fixtures and archives their hashes even in
  the missing-main-fixture scenario. Checks exercise real permanent streams, memory
  bounds and cursor/EOF, directory/extension filters, device/path rejection, write/
  append/short reads, parent directories and native driver errors.
  Removal's observed PCSX2 error is documented in [ps2-platform.md](../../.claude/rules/ps2-platform.md);
  the test verifies error propagation and side effects, not successful driver removal.

- `make test-common` / `make BUILD=release test-common` run 28 isolated probes. Seven
  stop real Common after system, idlib, commands, cvars, filesystem, jobs or session;
  acceptance requires exactly those startup stages, reverse shutdown, idempotent cleanup
  and exact tagged-ledger recovery. Static CVar registration is one-shot, so each stop
  uses a fresh process. Twenty-one negative probes (the `NEGATIVE_PROBES` entries but the
  seventeen GS failures, which `test-renderer` runs) require matching run/begin identities
  and the expected fatal diagnostic: online flags, absent user, loading out of order,
  unsupported input device, audio missing WAVs, unloaded duration queries, invalid WAV
  formats/truncation/chunk bounds/payload budgets; absent/backward voice clocks, unloaded
  voice samples, negative seeks, invalid pitch, pinned sample mutation, double/foreign
  free, channel mismatch and unknown sound flags; and negative duration input. The probes that only confirmed a deferred capability fails by name (input
  sampling, multiplayer, save manager, network matchmaking, Classic switching, audio
  device, process launch, source-model import and the renderer's world/image/vertex/
  shader/cinematic/demo entry points) were retired on 2026-10-26; those stubs still fail
  by method name.
  The first fatal line must match the expected diagnostic with a name boundary, and later
  messages cannot hide a wrong initial fatal. A watchdog, TLB/bus error, unexpected return
  or unrelated fatal fails.
- Regular core smoke requires nine `offline/` markers covering the real Common
  identity and `com_smp=0`/ROM policy, local user/profile/achievement state, unavailable
  persistence, copied match parameters, explicit loading completion, stable reload
  accounting and sign-out/routing/stale handles. Profile save failure must preserve
  transient stats/bits. These checks do not execute game ticks or load a map. Core smoke
  also requires seven `audio/` checks: native string/unloaded metadata ownership, real
  mono/stereo PCM timing/amplitude, generated-default/reload ownership, shared timeline
  behavior, voice playback/loop envelopes and pool reuse. Tests select `InitHeadless`
  with a manually advanced monotonic clock; no physical device or native sound world
  is initialized. All scopes
  recover exact requested/backing/count ledgers. The runner stages and hashes authored
  WAVs separately from the filesystem directory fixtures. A stereo fixture exceeds the
  core's 64 KiB memory-file limit and must load through a permanent stream. Host ASan/UBSan
  checks exercise all truncated prefixes, format/layout errors, read failures, legal odd
  chunk padding/reordering and 8,192 deterministic corruptions. Duration uses actual
  frame count/rate; 11,025 Hz must yield 1,000 ms for 11,025 frames rather than the native
  helper's rounded-rate result. Samples shorter than 1 ms fail before game looping can
  divide by a zero duration. Shared host/EE voice tests exercise fractional-frame completion,
  lead-in/loop boundaries, seeking, pause/resume, pitch changes/freezing, maximum clock
  jumps and update-cadence independence. Host sanitizer tests require fatal runtime
  validation with assertions enabled and disabled. Native pool checks fill/exhaust/reuse
  all 48 slots, reset controls, retain samples until free and recover the exact ledger on
  repeated shutdown/restart and destruction. The added
  `offline/common-idle-demo-ledger` covers repeated inactive-demo cleanup and offline
  queries; `core/platform-language-duration-utc` checks language bounds, maximum signed
  durations, leap days and the 2038 boundary. It establishes formatting, not clock accuracy.

- Three required `renderer/` markers check inactive native interface identity, unloaded
  image/buffer construction and exact scoped ledger recovery, and disabled resolution
  policy/cvar registration. No world is allocated or rendered. Dimensions, loading and
  submission fail by method name.

- Three required `deferred/` markers check empty native multiplayer lifecycle and ledger
  recovery, save-description copy/clear ownership with warmed native dictionary pools,
  and the read-only disabled save cvar. These do not execute a game, shell or save
  pipeline. Shell vtable and retry-dialog providers currently have compile/link acceptance.

- Three required `input/` markers check the full native action table and exact lookup
  (including case and impulse-prefix collisions), repeated empty cleanup and native
  invalid-index results, and read-only controller/rumble preferences. The core test image's input provider
  acquires no devices or sampling buffers and its user commands are empty (production's map frames use them until M3.4); the pad and USB keyboard exist only in production visible mode (see production.md).

- The additional GS failure probes cover assertion-build GIF bounds, oversized DIRECT
  reservations and a stalled deadline; they do not claim Common or UI startup.

- The production link (`make`, `make release`) is the retained compile/link gate: all 337 production inputs,
  every required game/class/cvar registration root and map input are retained without
  unresolved symbols, duplicates, Classic imports or GC. The campaign test entry separately requires
  an explicit authored fixture manifest. Do not reuse an older resident ELF after a failed attempt.
  The default runnable ELF is the production Common loop; the runner uses only test images.
  Nine host regressions reject test inputs/headers/symbols, stale images, nonzero links, missing registrations/map
  inputs, non-executables and ignored undefined diagnostics.

## Renderer and 2D path overview

Summary of `make test-renderer` and the native 2D path it covers.

- `make test-renderer` checks the CPU-only GS device in the separate core test ELF:
  NTSC/PAL solid/textured alpha frames, native TGA pixels and timeout recovery,
  native drawing adapters/ASCII glyphs, indexed rotated/clipped geometry and per-vertex
  RGB/alpha, additive color, screen and line passes and the depth mask, context flips,
  residency/buffer pressure,
  reload/cleanup, the cooked graybox world (`make world-cook`) drawn through `world_lm.vusl` from
  four cameras with near-plane and guard band clipping, and, in assertion builds, seventeen
  bounds/state/deadline failures. `make run-renderer` captures
  and holds the NTSC scene for inspection.
  Production optionally presents the real native console and the retail screens and menu
  through Common. `ui::Init/Shutdown` explicitly own
  native 2D capability and the white intrinsic after/before the caller-owned `renderer`
  device; the console charset comes from the retail catalog in production and from the
  generated fixture (`tests/smoketests/console_charset.*`) in the core test image. Low-level GS
  readiness alone never changes `R_IsInitialized`, and OpenGL stays unavailable.
  UI collection owns 4,096 vertices, 6,144 indices and 128 ordered draw runs. Fill returned
  write-only spans before the next allocation/draw; flushing or ending a frame recycles
  them. Native vertex-cache/static/joint buffers remain unavailable. Half UVs are decoded
  from checked bits, and `color2` requires exactly 128 in all four channels outside the
  scoped native SWF path, which decodes RGB color terms (127 and 128 are zero) into a
  fog-colored second pass; additive alpha terms stay unavailable. Native SWF blend 8 maps
  to alpha-weighted GS addition and blend 4 to the PC's `Cd + Cd × S`, one channel per pass
  with channel CLUTs; ordinary ONE/ONE state outside that scope stays unavailable. Line
  records draw as GS lines. Native SWF masks collect at most 64 fill triangles into one
  convex boundary of at most 16 points, with four active keyed masks clipped on the CPU;
  any other mask (concave, holed, disconnected, stroked, up to 256 triangles) is written to
  the depth buffer, one at a time. Flush before every mask mutation; empty masks clip all
  content. Every primitive writes TEST with ZTE 1, as the GS manual requires.
  Native `idImage` keeps logical atlas dimensions while SWF bitmap and font triangles
  dispatch through the image's resident paletted pages. Images remain warm across movie
  unload/reload. Shut down movies before fonts and release images before the device.
  The device owns tagged command halves/pixels and uses `draw`, `graph`, `packet2`, `dma`.
  Preserve VIF/GIF ownership and immediate final presentation; packet preflight and wait
  deadlines are assertion-build checks.
