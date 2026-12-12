# Testing: PCSX2 sessions, runners and triage

The rules every emulator or host test task needs. Each gate's exact acceptance (markers,
pixel probes, counters, ledgers, failure cases) is in `docs/testing/`; read the file for
the gate you are changing or diagnosing:

| Gate | Detail |
| --- | --- |
| `test-renderer`, `run-renderer`, `test-host`, `test-platform`, `test-core`, `test-script`, `test-common` | [core.md](../../docs/testing/core.md) |
| `test-headless`, `test-headless-retail`, `test-map-retail`, `test-script-image`, `test-ui` (every step), `test-world`, `test-world-retail`, `test-models-retail`, `test-map-characters-retail`, input devices | [production.md](../../docs/testing/production.md) |
| `test-game`, `test-map` | [game.md](../../docs/testing/game.md) |

Run IDs, captures and measured budgets are in [PORT_STATUS](../../docs/PORT_STATUS.md);
memory figures in [memory-budget.md](memory-budget.md).

## Images and runs

- `make` / `make release` build production, without test code. Test images are built
  explicitly (`make build-core`, `build-platform`, `build-game`, `build-script`), all named
  `d3bfg_tests.elf` under `build/<config>/tests/<image>/`. Match `--elf` and `--symbols`
  when passing a nondefault configuration to `run_pcsx2_test.py`.
- `PS2_D3BFG_TESTS` is the sole test-enable define. Make's `CORE_BOOT` selector picks the
  real core stage or the SDK-only skip provider through source lists; build and run
  platform/core variants separately so archived flag stamps match.
- Run emulator gates sequentially, one PCSX2 at a time, in debug and, when asked, with
  `BUILD=release` (assertions off: load-time validation must still fail; render-time checks are
  assertions, so their expected-fatal probes run in debug only). `make test-ui`
  takes about 8 minutes per standard: say so before starting a long session.
- Runners stage an isolated archive under `build/test-results/<UTC-run-id>/` (manifest,
  matched ELF/symbols/map, inputs and their hashes, both PCSX2 streams, `summary.json`).
  They refuse an already-running PCSX2, check HostFs and IOP/file logging read-only, use
  `-logfile` instead of the normal emulog, and stop their own process at completion or
  timeout.
- A pass needs the matching run identity, every required marker and the result/summary.
  Crashes, TLB/bus errors, an unrelated first fatal, watchdog expiry or a nonzero emulator
  exit fail even if PASS was printed. Negative cases require their specific first fatal.
  Count native markers from one stream (PCSX2 mirrors IOP lines into stdout and emulog)
  while checking both for crashes.
- Runner packages boot with `ps2_fixedTic 1` (one game tick a frame), so a map plays the same ticks
  every run; play runs the elapsed time's ticks (docs/CVARS.md).
- HostFs `console.txt` lines are logged on submission, before `wait` delays execute: only
  actual native `echo` output is a barrier. A key or command issued in the frame of a
  `ps2_capture` runs before that frame draws; put `wait 1` between them.
- Inspect captures as well as logs. Pixel checks model the frame-buffer profile the capture
  line's `bits=` names: PSMCT16 stores five bits per channel and allows eight levels, PSMCT32
  the exact colour within two. A capture's size is the display mode's (`GS ready NTSC 512x448
  FIELD PSMCT32/Z16S fixed_vram=`; 640 wide or a half-height FRAME buffer when `ps2_resolution`
  or `ps2_interlace` changed it, logged as `GS display WxH MODE bits=`). PCSX2 models neither
  the EE cache nor GS internal cost: captures prove function, not hardware timing or coherency.
- Point checks miss what lies between their points. After a world or camera change, match whole
  captures with `src/tools/scripts/world_reference.py --compare <tga> --view <name> --bits
  <16|32>` (`--scene mars_city1` for the retail map, `--world <d3wd>` to draw a lit cook's own
  triangles and chroma, `--camera EX EY EZ TX TY TZ` for any view, `--fov-y` for a player view's
  field of view, from its `PLAYERVIEW` line;
  good captures score 99.5 % or more; seams and depth ties account for the rest). It found
  culled geometry that every point check passed, and a far plane that dropped a sky box.
- The default hardware renderer (`Renderer = -1`) caches render targets by address and
  format, and a readback can return a stale one. When a capture looks wrong only after VRAM
  was reused in another format, rerun once with the software renderer (`Renderer = 13`, ini
  edited while PCSX2 is closed, restored after) before suspecting the target.
- Closing the PCSX2 window ends the VM with status 0; the runner reports "emulator exited
  with status 0 after N s". That is an interrupted run, not a target fault.
- Every runner needs HostFs, so the console storage boot (IOP reset, HDD/USB search) has no
  gate: run it by hand on an emulated USB image
  ([production.md](../../docs/testing/production.md#console-storage-boot)).

## PCSX2 setup and logs

- App: `/Applications/PCSX2.app/Contents/MacOS/PCSX2`, launched as `PCSX2 -batch -elf <elf>`;
  `host:` maps to the ELF's directory. Override it with `PCSX2=`.
- `~/Library/Application Support/PCSX2/inis/PCSX2.ini` needs `[EmuCore] HostFs = true`,
  `[Logging] EnableIOPConsole = true` (EE stdout goes through IOP fio) and
  `EnableFileLogging = true`. **Edit it only while PCSX2 is closed**; it rewrites the file
  on exit. Every launch overwrites `logs/emulog.txt`.
- Memory card slot 1 is `~/Library/Application Support/PCSX2/memcards/Mcd001.ps2`;
  `Slot1_Enable = false` in the ini simulates no card.
- `[USB1] Type = hidkbd` attaches the host keyboard (reported as JIS; it sends HID `0x34`
  for `` ` ``). Its `Missing host mapping for QKey` warnings are harmless.
- PCSX2 2.6.3 exits with status 1 for `-version` and `-help`; the runner accepts that for
  the version query only.
- Start a hand-run PCSX2 at normal priority. zsh runs `&` jobs at nice 5 (`BG_NICE`), and
  with other work holding the cores the emulator crawls: an ad-hoc menu run took 104 s to
  start its ELF against 2 s from a runner (2026-11-05). Use `setopt no_bg_nice` or the
  runners' Python `Popen`.
- On 2026-10-18 PCSX2 trapped with host SIGILL while handling the runner's SIGINT after a
  clean shutdown (recursive `os_unfair_lock` in malloc from Qt's signal handler). That
  host fault is separate from the EE flake below. Keep strict exit checks and triage
  before retrying; completion markers cannot turn a crashed process into a pass.

## Crash triage

- Resolve addresses against the same build's unstripped ELF:
  `mips64r5900el-ps2-elf-addr2line -f -C -e build/<config>/d3bfg_unstripped.elf <addr>`
  (or the test image's `d3bfg_tests_unstripped.elf`). Debug builds log a call stack after every
  fatal error and CPU exception and then halt on a red crash screen; `symbolize.py --elf <elf>
  < log` resolves the whole trace. The runners stop the emulator at the FATAL line.
- **Known flake, never game code:** one to three `TLB Miss, pc=<same> addr=0x10|0x18`
  lines in `_request_end` (ps2sdk `sifrpc.c`) during `host:` I/O, or a wild `pc` below
  `.text`. One HostFs RPC completed twice. **Re-run before investigating.** An ELF can trip it
  at the same read on every run; it is the flake when a timing-only probe (a short delay loop in
  `fs::Open`, not committed) passes. A wrong result can also pass silently: a short length for
  `console.txt` makes the HostFs console replay it from its start (its truncation path), so an
  earlier step's captures and keys run again and the first one out of place is fatal (2026-12-03,
  passed on re-run). Details are in the
  [developer guide](../../docs/DEVELOPMENT.md#smoke-tests-and-diagnostics).
- A null load/store in PCSX2 logs `TLB Miss ... [store]` and skips the access without
  raising an exception; use `teq $zero, $zero` to test an exception path.

## Host harnesses

- Host tests check runtime logic only; target compilation (`make`) stays the compile check.
- Emulate the EE FPU in math harnesses: divide by zero and `1/sqrt(0)` give `FLT_MAX`, not
  infinity; there is no NaN. Otherwise target-only bugs do not reproduce.
- ASan cannot see an overrun that stays inside one object. Heap-allocate the object under
  test, poison what must not be read, give outputs exact-size buffers, and prove the
  harness by seeding defects.
- Code with EE/VU0 inline asm cannot run on the host; use the standalone test-ELF recipe
  in [performance.md](performance.md).
