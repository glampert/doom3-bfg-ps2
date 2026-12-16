#!/usr/bin/env python3
# ================================================================================================
# File: run_showcase.py
# Brief: The showcase video: a scripted walk through mars_city1 rendered frame by frame in PCSX2. Each
# take loads one map section on the 128 MB debug heap, walks the player along the stops of
# config/showcase_mars_city1.json with ps2_playerPath and captures every other game tick; ffmpeg joins
# the frames into a 30 fps video, so the result plays at game speed whatever each frame took.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

"""Render the showcase walk through mars_city1 frame by frame and encode it.

The route is config/showcase_mars_city1.json: one take per map section (the sections meet at
kitchen_door1 and the port does not cross them yet), each a list of stops. A stop's eye stands
EYE_HEIGHT over the floor under it (the map's .bproc), faces its 'look' point, its 'yaw'/'pitch' or the
way it walks, is reached at the route's walking speed (or as fast as the turn allows) and held for its
'hold' seconds. ps2_playerPath plays the keys one game tick each with ps2_fixedTic 1, so a capture every
second tick is a 30 fps video at game speed. --preview N captures every Nth tick instead, for checking a
route's views; --take renders one take. Frames, logs and the encoded takes stay under the run's archive
in build/test-results; the joined video is written to build/showcase/.
"""

import argparse
import json
import math
import re
import shutil
import subprocess
from pathlib import Path

import run_map_retail
import run_mapspawn
import run_pcsx2_test as smoke
import run_world
import world_probes
import world_reference
import world_tour
from run_headless import SHUTDOWN_COMPLETE
from stage_headless import REPO_ROOT

MAP = run_map_retail.MAP
HEAP_MB = 128
ROUTE = REPO_ROOT / "config/showcase_mars_city1.json"
JOB = REPO_ROOT / "config/world_mars_city1.json"
OUTPUT = REPO_ROOT / "build/showcase"
TICK_RATE = 60
EYE_HEIGHT = 68.0
# The eye height a floor is looked for under (the highest upward surface below it): above every floor
# the route stands on, below every ceiling.
FLOOR_PROBE_Z = 300.0
PROBE_HEIGHTS = (232.0, 200.0, 170.0, 260.0)
# Game ticks after the load before the walk: the skipped cinematics' teleports and the take's commands
# have run. The walk then holds its first pose WARM_TICKS without capturing, so the first view's
# textures have streamed and its characters' skins loaded before the first frame.
SETTLE_TICKS = 120
WARM_TICKS = 120
# The video's frame rate: a capture every TICK_RATE / FPS ticks.
FPS = 30
# A path the command refused or could not read.
FAILED_RE = re.compile(r"\[D3BFG\] PLAYERPATH (refused|cannot read|\S+ refused)")
SETTINGS = ("con_noPrint 1", "ui_showGun 0", "ps2_shadows 2", "ps2_streamWait 1", "ps2_world models on")


def floor_eye(areas: dict, nodes: list, x: float, y: float) -> float:
    """The eye EYE_HEIGHT over the highest upward-facing surface under FLOOR_PROBE_Z at (x, y), in the
    area PointInArea finds at the first of PROBE_HEIGHTS that lies in one (furniture or a low
    ceiling can cover a height)."""
    for height in PROBE_HEIGHTS:
        area = world_probes.point_in_area(nodes, (x, y, height))
        if area is None or area < 0:
            continue
        floors = [z for z, upward in world_tour.vertical_hits(world_tour.area_triangles(areas, area), x, y)
                  if upward and z < FLOOR_PROBE_Z - EYE_HEIGHT + 32.0]
        if floors:
            return max(floors) + EYE_HEIGHT
    raise ValueError(f"no floor under ({x}, {y})")


def facing(eye: tuple, target: tuple) -> tuple:
    """Yaw and pitch (positive looking down) from 'eye' to 'target'."""
    dx, dy, dz = (target[k] - eye[k] for k in range(3))
    return math.degrees(math.atan2(dy, dx)), math.degrees(math.atan2(-dz, math.hypot(dx, dy)))


def keyframes(take: dict, route: dict, areas: dict, nodes: list) -> list:
    """The take's ps2_playerPath keys: (ticks, x, y, z, yaw, pitch). Each stop's 'tick' (when the path
    reaches it) is recorded in the stop."""
    speed, turn_rate = route["speed"], route["turn_rate"]
    stops = take["stops"]
    eyes = [(stop["at"][0], stop["at"][1], stop.get("z") or floor_eye(areas, nodes, *stop["at"])) for stop in stops]
    keys = []
    for index, (stop, eye) in enumerate(zip(stops, eyes)):
        if "look" in stop:
            yaw, pitch = facing(eye, stop["look"])
        elif "yaw" in stop:
            yaw, pitch = stop["yaw"], stop.get("pitch", 0.0)
        else:
            # Along the way: toward the next stop that moves, else from the last.
            ahead = next((other for other in eyes[index + 1:] if other[:2] != eye[:2]), None)
            yaw = facing(eye, ahead)[0] if ahead else facing(eyes[index - 1], eye)[0]
            pitch = 0.0
        if not keys:
            keys.append((0, *eye, yaw, pitch))
        else:
            _, px, py, pz, pyaw, ppitch = keys[-1]
            distance = math.dist((px, py, pz), eye)
            turn = max(abs((yaw - pyaw + 180.0) % 360.0 - 180.0), abs(pitch - ppitch))
            seconds = max(distance / stop.get("speed", speed), turn / turn_rate, 1.0 / TICK_RATE)
            keys.append((max(1, round(seconds * TICK_RATE)), *eye, yaw, pitch))
        stop["tick"] = sum(key[0] for key in keys)
        if stop.get("hold"):
            keys.append((max(1, round(stop["hold"] * TICK_RATE)), *keys[-1][1:]))
    return keys


def path_text(take: dict, keys: list) -> str:
    lines = [f"// The showcase's {take['name']} take (run_showcase.py from {ROUTE.name}): TICKS X Y Z YAW PITCH, ps2_playerPath.",
             f"// {len(keys)} keys, {sum(key[0] for key in keys)} ticks."]
    lines += [f"{t} {x:.2f} {y:.2f} {z:.2f} {yaw:.2f} {pitch:.2f}" for t, x, y, z, yaw, pitch in keys]
    return "\n".join(lines) + "\n"


def warm_text(keys: list) -> str:
    """The take's first pose held WARM_TICKS."""
    first = " ".join(f"{value:.2f}" for value in keys[0][1:])
    return f"0 {first}\n{WARM_TICKS} {first}\n"


def ended(log: str, count: int) -> bool:
    """Whether 'count' player paths have ended, or one was refused or stopped."""
    return log.count("[D3BFG] PLAYERPATH done") >= count or "[D3BFG] PLAYERPATH stopped" in log or FAILED_RE.search(log) is not None


def driver(identity: str, take: dict, every: int, hud: bool):
    done = run_world.barrier(identity, "walked")
    commands = [f"ps2_mapSection {take['section']}", f"map {MAP}", "wait 20", *SETTINGS, f"g_showHud {int(hud)}",
                *take["commands"], f"wait {SETTLE_TICKS}", f"ps2_playerPath play showcase/{take['name']}_warm.path"]
    yield commands, lambda log: ended(log, 1)
    # The stops' probes on the ticks they are reached: one game tick a frame, so 'wait' counts ticks.
    probes, tick = [], 0
    for stop in take["stops"]:
        if stop.get("probe"):
            probes += ([f"wait {stop['tick'] - tick}"] if stop["tick"] > tick else []) + stop["probe"]
            tick = stop["tick"] + sum(int(command.split()[1]) for command in stop["probe"] if command.startswith("wait "))
    yield [f"ps2_playerPath play showcase/{take['name']}.path capture {take['name']} {every}", *probes], lambda log: ended(log, 2)
    yield ["wait 4", f'echo "{done}"'], lambda log: run_world.echoed(log, done)
    yield ["quit"], lambda log: SHUTDOWN_COMPLETE in log


def classify(log: str, identity: str, take: dict) -> tuple:
    done = [line for line in log.splitlines() if "[D3BFG] PLAYERPATH done" in line]
    if len(done) < 2:
        return False, "the player path did not finish", {}
    missed = int(done[-1].split("missed=")[1].split()[0])
    return missed == 0, done[-1].split("PLAYERPATH ")[1] + ("" if missed == 0 else "; frames were missed"), {"path": done[-1]}


def encode(frames: Path, name: str, fps: float, video: Path) -> None:
    """The take's TGA frames as an H.264 video, 640x480 (the PS2's 4:3 picture)."""
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-framerate", f"{fps:g}", "-i", str(frames / f"{name}_%05d.tga"),
                    "-vf", "scale=640:480:flags=lanczos,format=yuv420p", "-c:v", "libx264", "-crf", "16", "-preset", "slow",
                    str(video)], check=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--catalog", type=Path, default=REPO_ROOT / "build/ui-retail")
    parser.add_argument("--data", type=Path, default=REPO_ROOT / "gamedata/d3_bfg", help="the retail installation")
    parser.add_argument("--standard", choices=("ntsc", "pal"), default="ntsc")
    parser.add_argument("--emulator", type=Path, default=smoke.DEFAULT_EMULATOR)
    parser.add_argument("--config", type=Path, default=smoke.DEFAULT_CONFIG)
    parser.add_argument("--timeout-scale", type=float, default=20.0, help="multiplies the watchdogs")
    parser.add_argument("--route", type=Path, default=ROUTE, help="the takes and their stops")
    parser.add_argument("--take", action="append", help="render only this take (repeatable); the joined video takes the others' last renders")
    parser.add_argument("--preview", type=int, help="capture every Nth tick (default: the video's 30 fps)")
    parser.add_argument("--no-hud", action="store_true", help="hide the player's HUD")
    parser.add_argument("--paths-only", action="store_true", help="only write the takes' keyframes to build/showcase")
    args = parser.parse_args()
    args.build, args.heap = "debug", HEAP_MB
    route = json.loads(args.route.read_text())
    job = json.loads(JOB.read_text())
    areas, _, nodes, _ = world_reference.retail_bproc(world_reference.RETAIL_DATA, job)
    takes = [take for take in route["takes"] if args.take is None or take["name"] in args.take]
    if len(takes) != len(args.take or route["takes"]):
        print(f"FAIL showcase: the route has no take named {', '.join(set(args.take) - {take['name'] for take in takes})}", flush=True)
        return 1
    every = args.preview or TICK_RATE // FPS
    OUTPUT.mkdir(parents=True, exist_ok=True)
    paths = {}
    warm = {}
    for take in takes:
        keys = keyframes(take, route, areas, nodes)
        paths[take["name"]] = path_text(take, keys)
        warm[take["name"]] = warm_text(keys)
        (OUTPUT / f"{take['name']}.path").write_text(paths[take["name"]])
        print(f"{take['name']}: {len(keys)} keys, {sum(key[0] for key in keys) / TICK_RATE:.1f} s", flush=True)
    if args.paths_only:
        return 0
    original = None
    try:
        if smoke.emulator_is_running(args.emulator):
            raise ValueError("an emulator is already running; close it before rendering the showcase")
        smoke.check_config(args.config)
        version = smoke.emulator_version(args.emulator)
        original = run_mapspawn.set_extra_memory(args.config, True)
        for take in takes:
            archive = {}

            def package(output: Path, take=take) -> Path:
                staged = run_map_retail.stage_package(args, output, args.standard)
                (staged / "base/showcase").mkdir(parents=True, exist_ok=True)
                (staged / f"base/showcase/{take['name']}.path").write_text(paths[take["name"]])
                (staged / f"base/showcase/{take['name']}_warm.path").write_text(warm[take["name"]])
                archive["output"] = staged
                return staged

            if not run_world.run_session(args, args.standard, version, f"showcase_{take['name']}", package,
                                         lambda identity, take=take: driver(identity, take, every, not args.no_hud),
                                         lambda log, identity, take=take: classify(log, identity, take),
                                         lambda output: {}, run_map_retail.PICTURE):
                return 1
            video = archive["output"] / f"{take['name']}.mp4"
            encode(archive["output"], take["name"], TICK_RATE / every, video)
            shutil.copy2(video, OUTPUT / video.name)
            print(f"wrote {OUTPUT / video.name}", flush=True)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"FAIL showcase: {error}", flush=True)
        return 1
    finally:
        if original is not None:
            args.config.write_text(original)
    # Every take of the route, this run's or an earlier one's, in the route's order.
    videos = [OUTPUT / f"{take['name']}.mp4" for take in route["takes"]]
    missing = [video.name for video in videos if not video.is_file()]
    if missing:
        print(f"not joined: no render of {', '.join(missing)}", flush=True)
    elif len(videos) > 1:
        listing = OUTPUT / "takes.txt"
        listing.write_text("".join(f"file '{video.name}'\n" for video in videos))
        joined = OUTPUT / "showcase.mp4"
        subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-f", "concat", "-safe", "0", "-i", str(listing), "-c", "copy", str(joined)],
                       check=True)
        print(f"wrote {joined}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
