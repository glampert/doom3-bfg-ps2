#!/usr/bin/env python3
# ================================================================================================
# File: run_mapspawn.py
# Brief: Spawn a retail map in production through the debug ps2_mapspawn command and summarise its
# ledgers, with the heap raised past 32 MB for maps that do not fit yet (M3.2's measurement build).
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

"""Stages the debug production ELF (build/debug, or build/debug-heapN from make HEAP_ARENA_MB=N)
as the retail headless package with the map's cooked game data and, when they exist, its cooked
D3WD and D3TX (make world-cook-retail), then runs `ps2_mapspawn MAP FRAMES [noworld] [verifyanims]
[guis] [collision] [verifycollision] [collisionhash] [cliphash] [section N] [sectionhash] [aashash]`
in PCSX2 and stops at the shutdown marker or the first fatal error. --section N spawns one section of
a sectioned map (its <map>.sectionN.d3me, .bcm, .aas48.d3as and .d3wd, make sections-retail), and
--section-hash and --aas-hash hash its world model's answers and its AAS's routes inside it. --verify-anims has the command compare every md5 animation's
frames, as read on first use, with id's whole read of the same file. --no-fold spawns the cooked
world's folded entities as id does (ps2_foldStatics 0), for the A/B with --clip-hash.

A heap above 32 MB needs PCSX2's 128 MB of EE memory: the runner sets `[EmuCore] ExtraMemory` in
PCSX2.ini for the run, while no PCSX2 is open (it rewrites the file on exit), and puts the file
back as it found it afterwards. It prints each checkpoint's ledger and the spawn checkpoint's
largest tags. This is a survey, not a gate: it judges nothing but completion."""

import argparse
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_pcsx2_test as smoke  # noqa: E402
from stage_headless import REPO_ROOT, stage  # noqa: E402

MEMORY_RE = re.compile(r"\[D3BFG\] MEMORY mapspawn-(\w+) requested=(\d+) backing=(\d+) allocations=(\d+) "
                       r"peak_requested=(\d+) peak_backing=(\d+)")
STEP_RE = re.compile(r"\[D3BFG\] MAPSPAWN_STEP (\w+) ms=(\d+)")
TAG_RE = re.compile(r"\[D3BFG\] TAG mapspawn-(\w+) (\w+) requested=(\d+) backing=(\d+) allocations=(\d+)")
ANIMS_RE = re.compile(r"\[D3BFG\] (ANIMS mapspawn-\w+|ANIM_VERIFY) .*")
EXTRA_MEMORY_RE = re.compile(r"^ExtraMemory = (true|false)$", re.M)


def megabytes(count: int) -> str:
    return f"{count / 1e6:.2f} MB"


def set_extra_memory(config: Path, enabled: bool) -> str:
    """Returns the file's previous text; refuses one without the setting."""
    text = config.read_text()
    if EXTRA_MEMORY_RE.search(text) is None:
        raise SystemExit(f"{config}: no '[EmuCore] ExtraMemory = ...' line; settings were not changed")
    config.write_text(EXTRA_MEMORY_RE.sub(f"ExtraMemory = {'true' if enabled else 'false'}", text, count=1))
    return text


def summarise(log: str, top: int) -> None:
    steps = dict(STEP_RE.findall(log))
    for step, requested, backing, count, peak_requested, peak_backing in MEMORY_RE.findall(log):
        print(f"{step:9} {steps.get(step, '?'):>6} ms  requested {megabytes(int(requested)):>9}  "
              f"backing {megabytes(int(backing)):>9} in {int(count):7} allocations  "
              f"peak {megabytes(int(peak_backing)):>9}")
    for line in ANIMS_RE.finditer(log):
        print(line.group(0).replace("[D3BFG] ", ""))
    tags = [(int(backing), name, int(count)) for step, name, _, backing, count in TAG_RE.findall(log) if step == "spawn"]
    if tags:
        print("largest tags after the spawn:")
        for backing, name, count in sorted(tags, reverse=True)[:top]:
            print(f"  {name:24} {megabytes(backing):>9} in {count:7} allocations")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--map", default="game/mars_city1", help="the map as the map command takes it")
    parser.add_argument("--frames", type=int, default=60)
    parser.add_argument("--noworld", action="store_true", help="skip the render world's load")
    parser.add_argument("--verify-anims", action="store_true",
                        help="compare the md5 animations' frames, read on demand, with whole reads after the frames")
    parser.add_argument("--guis", action="store_true",
                        help="list the window GUIs after the frames: each instance's size and saved state")
    parser.add_argument("--collision", action="store_true",
                        help="list the collision models after the frames: each one's structures and entity users")
    parser.add_argument("--verify-collision", action="store_true",
                        help="load id's collision trees (ps2_cmLeafItems 0), then trace each before and after collapsing it")
    parser.add_argument("--collision-hash", action="store_true",
                        help="hash every collision model's answers to fixed tests after the frames, to compare two builds")
    parser.add_argument("--section", type=int, help="spawn this section of a sectioned map (make sections-retail)")
    parser.add_argument("--aas-hash", action="store_true",
                        help="hash the AAS's routes inside the section (compare with --before \"ps2_sectionAAS 0\")")
    parser.add_argument("--section-hash", action="store_true",
                        help="hash the world model's answers to tests inside the section (compare with --before \"ps2_sectionCollision 0\")")
    parser.add_argument("--clip-hash", action="store_true",
                        help="hash the clip world's answers around each folded entity after the frames")
    parser.add_argument("--no-fold", action="store_true",
                        help="spawn the folded entities as id does (ps2_foldStatics 0), to compare with folding")
    parser.add_argument("--heap", type=int, default=32, help="the build's HEAP_ARENA_MB (above 32: build/debug-heapN)")
    parser.add_argument("--before", default="", help="console lines (\\n-separated) run before ps2_mapspawn")
    parser.add_argument("--after", default="", help="console lines run after ps2_mapspawn")
    parser.add_argument("--retail", type=Path, default=REPO_ROOT / "gamedata/d3_bfg")
    parser.add_argument("--timeout", type=float, default=900.0)
    parser.add_argument("--top", type=int, default=16, help="tags to list")
    parser.add_argument("--emulator", type=Path, default=Path("/Applications/PCSX2.app/Contents/MacOS/PCSX2"))
    parser.add_argument("--config", type=Path, default=smoke.DEFAULT_CONFIG)
    parser.add_argument("--summarise", type=Path, help="summarise an earlier run's stdout.txt instead")
    args = parser.parse_args()

    if args.summarise is not None:
        summarise(args.summarise.read_text(errors="replace"), args.top)
        return 0

    build = "debug" if args.heap == 32 else f"debug-heap{args.heap}"
    if smoke.emulator_is_running(args.emulator):
        raise SystemExit("PCSX2 is already running; its settings cannot be changed under it")
    smoke.check_config(args.config)

    output = REPO_ROOT / "build" / build / "mapspawn-retail"
    if output.exists():
        shutil.rmtree(output)
    output = stage(build, output, retail_data=args.retail, maps=(args.map,))
    stem = Path(args.map).name
    worlds = [REPO_ROOT / "build/world" / (stem + suffix) for suffix in (".d3wd", ".d3tx")]
    # A section's render world (make sections-retail) beside the map's.
    worlds += sorted((REPO_ROOT / "build/map").glob(f"{stem}.section*.d3wd"))
    for cooked in worlds:
        if cooked.is_file():
            shutil.copy2(cooked, output / "base/maps" / Path(args.map).parent / cooked.name)

    before = args.before.replace("\\n", "\n")
    after = args.after.replace("\\n", "\n")
    mode = (" noworld" if args.noworld else "") + (" verifyanims" if args.verify_anims else "") + (
        " guis" if args.guis else "") + (" collision" if args.collision else "") + (
        " verifycollision" if args.verify_collision else "") + (" collisionhash" if args.collision_hash else "") + (
        " cliphash" if args.clip_hash else "") + (f" section {args.section}" if args.section is not None else "") + (
        " sectionhash" if args.section_hash else "") + (" aashash" if args.aas_hash else "")
    if args.verify_collision:
        before = "ps2_cmLeafItems 0\n" + before
    if args.no_fold:
        before = "ps2_foldStatics 0\n" + before
    (output / "base/d3bfg.cfg").write_text(f"{before}\nps2_mapspawn {args.map} {args.frames}{mode}\n{after}\nps2_maxFrames 2\n")
    (output / "console.txt").write_bytes(b"")

    original = set_extra_memory(args.config, True) if args.heap > 32 else None
    command = [str(args.emulator), "-batch", "-elf", str(output / "d3bfg.elf"), "-logfile", str(output / "emulog.txt")]
    started = time.monotonic()
    verdict = "timeout"
    try:
        with (output / "stdout.txt").open("wb") as stdout:
            process = subprocess.Popen(command, cwd=output, stdout=stdout, stderr=subprocess.STDOUT)
            try:
                while time.monotonic() - started < args.timeout:
                    log = (output / "stdout.txt").read_text(errors="replace")
                    if smoke.CRASH_RE.search(log):
                        time.sleep(3)
                        verdict = "fatal"
                        break
                    if "======== Shutdown complete ========" in log:
                        verdict = "completed"
                        break
                    if process.poll() is not None:
                        verdict = f"exited {process.returncode}"
                        break
                    time.sleep(0.25)
            finally:
                smoke.stop_owned_process(process)
    finally:
        if original is not None:
            # PCSX2 rewrites its settings on exit: put them back only once it is gone.
            while smoke.emulator_is_running(args.emulator):
                time.sleep(0.5)
            args.config.write_text(original)

    print(f"{verdict} after {time.monotonic() - started:.0f} s; log {output / 'stdout.txt'}")
    summarise((output / "stdout.txt").read_text(errors="replace"), args.top)
    return 0 if verdict == "completed" else 1


if __name__ == "__main__":
    sys.exit(main())
