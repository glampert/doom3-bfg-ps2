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

--live plays the takes in real time (ps2_fixedTic 0) for PCSX2's own video capture, at the emulator's
upscaled resolution and frame rate: each take loads, then blanks the world (ps2_world fill off) and waits
for the capture to start (Tools, Start Video Capture, or F7 while the session runs), walks, blanks the world
again and waits for the capture to stop. The blank frames mark where each capture is trimmed before the
takes are joined into build/showcase/showcase_live.mp4. --build names an optimized build of the debug tools
(build/<name>, see docs/DEVELOPMENT.md).
"""

import argparse
import json
import math
import re
import shutil
import subprocess
import time
from pathlib import Path

import run_headless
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
# have run. The walk then holds its first pose WARM_TICKS without capturing (a take's 'warm_seconds' of
# game time), so the first view's textures have streamed and its characters' skins loaded before the
# first frame; the take's 'warm_probe' commands run as the hold ends.
SETTLE_TICKS = 120
WARM_TICKS = 120
# The video's frame rate: a capture every TICK_RATE / FPS ticks.
FPS = 30
# A path the command refused or could not read.
FAILED_RE = re.compile(r"\[D3BFG\] PLAYERPATH (refused|cannot read|\S+ refused)")
SETTINGS = ("con_noPrint 1", "ui_showGun 0", "ps2_shadows 2", "ps2_world models on")
# Live takes: frames waiting on a streamed texture would stall the real-time walk.
LIVE_SETTINGS = ("ps2_fixedTic 0", "ps2_streamWait 0")
FRAME_SETTINGS = ("ps2_streamWait 1",)
# PCSX2's settings for a live session (restored after it): the hardware renderer upscaled, the capture at
# its resolution and a bitrate to match, and a key to start and stop it.
LIVE_INI = (("EmuCore/GS", "upscale_multiplier", "3"), ("EmuCore/GS", "VideoCaptureAutoResolution", "true"),
            ("EmuCore/GS", "VideoCaptureBitrate", "30000"), ("EmuCore/GS", "EnableVideoCapture", "true"),
            ("Hotkeys", "ToggleVideoCapture", "Keyboard/F7"))
# A capture has stopped once its file has not grown for this long.
CAPTURE_SETTLE_SECONDS = 3.0
# The blank frames before and after a live walk, in Common frames.
MARK_FRAMES = 45
BLACK_RE = re.compile(r"black_start:([\d.]+) black_end:([\d.]+)")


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


def warm_ticks(take: dict) -> int:
    """The game ticks the take's warm-up holds its first pose."""
    return round(take["warm_seconds"] * TICK_RATE) if "warm_seconds" in take else WARM_TICKS


def warm_text(take: dict, keys: list) -> str:
    """The take's first pose held for its warm-up."""
    first = " ".join(f"{value:.2f}" for value in keys[0][1:])
    return f"0 {first}\n{warm_ticks(take)} {first}\n"


def warm_commands(take: dict) -> list:
    """The warm-up path, and its probe at its end."""
    return [f"ps2_playerPath play showcase/{take['name']}_warm.path",
            *(f"ps2_playerPath at {warm_ticks(take)} {command}" for command in take.get("warm_probe", ()))]


def ended(log: str, count: int) -> bool:
    """Whether 'count' player paths have ended, or one was refused or stopped."""
    return log.count("[D3BFG] PLAYERPATH done") >= count or "[D3BFG] PLAYERPATH stopped" in log or FAILED_RE.search(log) is not None


def probe_commands(take: dict) -> list:
    """The stops' probes, run by the path on the ticks it reaches them (game time, whatever the frame rate)."""
    return [f"ps2_playerPath at {stop['tick']} {command}" for stop in take["stops"] for command in stop.get("probe", ())]


def driver(identity: str, take: dict, every: int, hud: bool):
    done = run_world.barrier(identity, "walked")
    commands = [f"ps2_mapSection {take['section']}", f"map {MAP}", "wait 20", *SETTINGS, *FRAME_SETTINGS, f"g_showHud {int(hud)}",
                *take["commands"], f"wait {SETTLE_TICKS}", *warm_commands(take)]
    yield commands, lambda log: ended(log, 1)
    yield [f"ps2_playerPath play showcase/{take['name']}.path capture {take['name']} {every}", *probe_commands(take)], lambda log: ended(log, 2)
    yield ["wait 4", f'echo "{done}"'], lambda log: run_world.echoed(log, done)
    yield ["quit"], lambda log: SHUTDOWN_COMPLETE in log


class CaptureWatch:
    """PCSX2's video captures: a file that appears in its videos folder after the watch starts, and whether
    it has stopped growing."""

    def __init__(self, folder: Path):
        self.folder = folder
        self.before = set(folder.iterdir()) if folder.is_dir() else set()
        self.file = None
        self.size = -1
        self.since = 0.0

    def started(self) -> bool:
        if self.file is None and self.folder.is_dir():
            fresh = [path for path in self.folder.iterdir() if path not in self.before and path.is_file() and path.stat().st_size > 0]
            self.file = max(fresh, key=lambda path: path.stat().st_mtime) if fresh else None
        return self.file is not None

    def stopped(self) -> bool:
        size = self.file.stat().st_size
        now = time.monotonic()
        if size != self.size:
            self.size, self.since = size, now
        return now - self.since >= CAPTURE_SETTLE_SECONDS


def live_driver(identity: str, take: dict, hud: bool, watch: CaptureWatch):
    commands = [f"ps2_mapSection {take['section']}", f"map {MAP}", "wait 20", *SETTINGS, *LIVE_SETTINGS, f"g_showHud {int(hud)}",
                *take["commands"], f"wait {SETTLE_TICKS}", *warm_commands(take)]
    yield commands, lambda log: ended(log, 1)
    print(f"showcase {take['name']}: start the PCSX2 video capture (Tools, Start Video Capture, or F7)", flush=True)
    yield ["ps2_world fill off", "con_noPrint 0", f'echo "SHOWCASE {take["name"]}: start the video capture (F7)"'], lambda log: watch.started()
    print(f"showcase {take['name']}: capturing to {watch.file}", flush=True)
    yield ["con_noPrint 1", f"wait {MARK_FRAMES}", "ps2_world fill on", f"ps2_playerPath play showcase/{take['name']}.path",
           *probe_commands(take)], lambda log: ended(log, 2)
    print(f"showcase {take['name']}: walked; stop the PCSX2 video capture (F7)", flush=True)
    yield ["ps2_world fill off", f"wait {MARK_FRAMES}", "con_noPrint 0", f'echo "SHOWCASE {take["name"]}: stop the video capture (F7)"'], \
        lambda log: watch.stopped()
    yield ["quit"], lambda log: SHUTDOWN_COMPLETE in log


def set_ini(text: str, section: str, key: str, value: str) -> str:
    """'text' (an ini file) with 'key' in [section] set to 'value', added at the section's end if missing."""
    lines = text.split("\n")
    start = lines.index(f"[{section}]")
    end = next((index for index in range(start + 1, len(lines)) if lines[index].startswith("[")), len(lines))
    for index in range(start + 1, end):
        if lines[index].split("=")[0].strip() == key:
            lines[index] = f"{key} = {value}"
            return "\n".join(lines)
    while end > start + 1 and not lines[end - 1].strip():
        end -= 1
    lines.insert(end, f"{key} = {value}")
    return "\n".join(lines)


def videos_folder(config: Path) -> Path:
    """PCSX2's videos folder: [Folders] Videos, relative to its data folder (the ini's parent's parent)."""
    match = re.search(r"^Videos\s*=\s*(.+)$", config.read_text(), re.MULTILINE)
    folder = Path(match.group(1).strip() if match else "videos")
    return folder if folder.is_absolute() else config.parent.parent / folder


def trim_live(capture: Path, video: Path, skip: float = 0.0) -> tuple:
    """The walk out of a live capture, between its blank marks (the first blank run's end, the last's
    start), less its first 'skip' seconds, re-encoded without its silent audio."""
    detected = subprocess.run(["ffmpeg", "-hide_banner", "-i", str(capture), "-vf", "blackdetect=d=0.3:pix_th=0.12:pic_th=0.85", "-an",
                               "-f", "null", "-"], capture_output=True, text=True, check=True).stderr
    runs = [(float(start), float(end)) for start, end in BLACK_RE.findall(detected)]
    if len(runs) < 2:
        raise ValueError(f"{capture} has {len(runs)} blank runs; expected the walk between two")
    start, end = runs[0][1] + skip, runs[-1][0]
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-ss", f"{start:.3f}", "-to", f"{end:.3f}", "-i", str(capture), "-an",
                    "-c:v", "libx264", "-crf", "14", "-preset", "slow", "-pix_fmt", "yuv420p", str(video)], check=True)
    return start, end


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


def finish(joined: Path, final: Path, fade: float, soundtrack: Path | None) -> None:
    """The joined takes as the final video: square pixels on the 4:3 picture (a live capture keeps the
    PS2's 640x448 shape), a fade to black over the last 'fade' seconds, and 'soundtrack' under it from its
    start, faded in briefly and out with the picture."""
    duration = float(subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", str(joined)],
                                    capture_output=True, text=True, check=True).stdout)
    video = "scale=iw:iw*3/4:flags=lanczos,format=yuv420p" + (f",fade=t=out:st={duration - fade:.3f}:d={fade:.3f}" if fade > 0.0 else "")
    command = ["ffmpeg", "-y", "-loglevel", "error", "-i", str(joined)]
    if soundtrack is not None:
        audio_fade = max(fade, 3.0)
        command += ["-i", str(soundtrack), "-map", "0:v", "-map", "1:a", "-af",
                    f"afade=t=in:d=0.5,afade=t=out:st={duration - audio_fade:.3f}:d={audio_fade:.3f}", "-c:a", "aac", "-b:a", "192k"]
    else:
        command += ["-an"]
    command += ["-vf", video, "-c:v", "libx264", "-crf", "16", "-preset", "slow", "-t", f"{duration:.3f}", "-movflags", "+faststart",
                str(final)]
    subprocess.run(command, check=True)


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
    parser.add_argument("--live", action="store_true", help="play the takes in real time for PCSX2's own video capture")
    parser.add_argument("--soundtrack", type=Path, help="an audio file laid under the joined video from its start")
    parser.add_argument("--build", default=f"debug-heap{HEAP_MB}", help="the build/<name> the sessions stage (a 128 MB heap)")
    args = parser.parse_args()
    # run_map_retail.build_directory names build/<build> for a 32 MB heap; the build named has its own.
    args.heap = 32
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
        warm[take["name"]] = warm_text(take, keys)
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
        if args.live:
            text = args.config.read_text()
            for section, key, value in LIVE_INI:
                text = set_ini(text, section, key, value)
            args.config.write_text(text)
        for take in takes:
            archive = {}
            watch = CaptureWatch(videos_folder(args.config))

            def package(output: Path, take=take) -> Path:
                staged = run_map_retail.stage_package(args, output, args.standard)
                (staged / "base/showcase").mkdir(parents=True, exist_ok=True)
                (staged / f"base/showcase/{take['name']}.path").write_text(paths[take["name"]])
                (staged / f"base/showcase/{take['name']}_warm.path").write_text(warm[take["name"]])
                archive["output"] = staged
                return staged

            session = (lambda identity, take=take, watch=watch: live_driver(identity, take, not args.no_hud, watch)) if args.live else \
                (lambda identity, take=take: driver(identity, take, every, not args.no_hud))
            passed = run_world.run_session(args, args.standard, version, f"showcase_{take['name']}", package, session,
                                           lambda log, identity, take=take: classify(log, identity, take),
                                           lambda output: {}, run_map_retail.PICTURE)
            # PCSX2 can exit with status 1 after a capture although the target shut down cleanly: a live take
            # stands on its walk, the shutdown and the capture.
            if not passed and args.live and watch.file is not None:
                log = run_headless.read_log(archive["output"])
                passed = classify(log, "", take)[0] and SHUTDOWN_COMPLETE in log
                print(f"showcase {take['name']}: {'kept' if passed else 'not kept'}: the walk and the target's shutdown "
                      f"{'completed' if passed else 'did not complete'}", flush=True)
            if not passed:
                return 1
            video = archive["output"] / (f"{take['name']}_live.mp4" if args.live else f"{take['name']}.mp4")
            if args.live:
                shutil.copy2(watch.file, archive["output"] / watch.file.name)
                start, end = trim_live(watch.file, video, take.get("skip_seconds", 0.0))
                print(f"{take['name']}: the walk is {start:.2f} s to {end:.2f} s of {watch.file.name}", flush=True)
            else:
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
    suffix = "_live" if args.live else ""
    videos = [OUTPUT / f"{take['name']}{suffix}.mp4" for take in route["takes"]]
    missing = [video.name for video in videos if not video.is_file()]
    if missing:
        print(f"not joined: no render of {', '.join(missing)}", flush=True)
    elif len(videos) > 1:
        listing = OUTPUT / "takes.txt"
        listing.write_text("".join(f"file '{video.name}'\n" for video in videos))
        joined = OUTPUT / f"showcase{suffix}_joined.mp4"
        subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-f", "concat", "-safe", "0", "-i", str(listing), "-c", "copy", str(joined)],
                       check=True)
        final = OUTPUT / f"showcase{suffix}.mp4"
        finish(joined, final, route.get("fade_out_seconds", 0.0), args.soundtrack)
        print(f"wrote {final}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
