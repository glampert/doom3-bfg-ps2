#!/usr/bin/env python3
# ================================================================================================
# File: run_world.py
# Brief: Draw the cooked graybox through id's render world in one production session per standard: load, portal culling, captures, unload.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

"""The production ELF boots its visible console on the authored headless data with the graybox map
staged beside it. HostFs commands close the console, load maps/graybox (its cooked D3WD, not a
.proc) into Common's render world with ps2_world, and draw it from fixed cameras through id's
RenderScene: the portal flow decides which areas each view draws. Traces through the area
models check the compact position mirror id's traces read, and a decal projected onto room 0's
floor must be built over that mirror once a view sees the area. Every view is captured and
checked: the GS gate's four cameras against the same reference pixels, a camera facing away from
the doorway and the doorway camera with its portal closed against the area counts that portal
culling must give, the closed doorway against the open one. The package boots in the front end, which
draws the default 32/32 preference as 32/16; loading the world switches to 32/32, 640 wide, FIELD,
where the views are drawn, then again after ps2_frameBufferBits switches to 16/16 live, each against
the pixels its profile stores; the doorway is drawn once more in 32/16 and back in 32/32, matching its
first capture both times. The doorway is then drawn 512 wide (ps2_resolution 0, against
the GS gate's references) and in FRAME mode (ps2_interlace frame, a half-height buffer), each live
change restarting the GS, and after each change back it must match its first capture again. The
world is then unloaded, the front end returns to 32/16, and the session quits, recovering the
startup ledger. Before the load, the debug USB keyboard, off at startup, must start and poll when
ps2_keyboard is set and stop polling once it is cleared."""

import argparse
from collections import namedtuple
from collections.abc import Callable, Iterator
from datetime import datetime, timezone
import json
from pathlib import Path
import re
import shutil
import subprocess
import time
import uuid

import renderer_capture
import run_console
import run_headless
import run_pcsx2_test as smoke
from run_console import BASELINE, TARGET_CRASH_RE, echoed
from stage_headless import REPO_ROOT, boot_data, sha256, stage


GRAYBOX_ROOT = REPO_ROOT / "src/tests/data/graybox_map"
DEFAULT_WORLD = REPO_ROOT / "build/world/graybox.d3wd"
STARTUP_SECONDS = 120
SESSION_SECONDS = 240
CLEAR_RGB = (16, 24, 40)
LOAD_RE = re.compile(r"\[D3BFG\] world maps/graybox\.d3wd: areas=2 surfaces=18 batches=30 portals=1 nodes=11 ")
WORLD_RE = re.compile(r"\[D3BFG\] WORLD (\w+) areas=(\d+) portals=(\d+) viewing=([01]) frame=(\d+) views=(\d+) area=(-?\d+) "
                      r"entities=(\d+) drawn=(\d+) batches=(\d+) arena=(\d+)")
CAPTURE_RE = re.compile(r"\[D3BFG\] CONSOLE capture=(\S+\.tga) frame=(\d+) presents=(\d+) redraws=(\d+) bits=(\d+)")
SWITCH_RE = re.compile(r"\[D3BFG\] GS display (\d+)x(\d+) (FIELD|FRAME) bits=(\S+) (\S+) fixed_vram=(\d+) texture_vram=(\d+)")
TRACE_RE = re.compile(r"\[D3BFG\] WORLD trace hit=([01]) fraction=([\d.]+) normal=(-?[\d.]+),(-?[\d.]+),(-?[\d.]+) material=(\S+)")
WORLD_FIELDS = ("event", "areas", "portals", "viewing", "frame", "views", "area", "entities", "drawn", "batches", "arena")
DEVICES_RE = re.compile(r"\[D3BFG\] INPUT devices pad=([01]) keyboard=(on|off)")
KEYBOARD_STARTED_RE = re.compile(r"\[D3BFG\] INPUT keyboard started=([01])")
INPUT_STATUS_RE = re.compile(r"\[D3BFG\] INPUT frames=\d+ .*? keyboard=([01]) polls=(\d+) ")
# The keyboard's idle poll runs at once and then every second: 70 frames see at least one.
KEYBOARD_COMMANDS = ["set ps2_keyboard 1", "wait 70", "ps2_status", "set ps2_keyboard 0", "wait 70", "ps2_status"]

# Area 0 holds 16 batches and area 1 14. Each view: its camera (eye, target), the doorway portal's
# state, the area the view starts in, the areas portal culling lets it draw and their batches,
# and whether the GS gate's reference pixels apply (its cameras).
VIEWS = (
    ("room0", (-480, -340, 150, -180, 100, 40), "open", 0, 2, 30, True),
    ("room1", (480, 330, 150, 240, -150, 40), "open", 1, 2, 30, True),
    ("doorway", (-440, 0, 64, 0, 0, 64), "open", 0, 2, 30, True),
    ("clip", (-20, -40, 40, -300, 300, 20), "open", 0, 2, 30, True),
    ("away", (-200, 0, 64, -600, 0, 64), "open", 0, 1, 16, False),
    ("closed", (-440, 0, 64, 0, 0, 64), "closed", 0, 1, 16, False),
)


# A display mode: the frame-buffer profile (draw/display bits), the standard's resolution index (0 is
# 512 wide, 1 is 640) and how each field reads the buffer.
Display = namedtuple("Display", "profile resolution interlace")
PROFILE_NAMES = {"16/16": "PSMCT16/Z16", "32/16": "PSMCT32+PSMCT16S/Z16S", "32/32": "PSMCT32/Z16S"}
TEXTURE_VRAM = 2097152
VRAM_BYTES = 4194304

# Steps whose display change follows from the session, not a cvar: loading the world leaves the
# front end, so the preferred profile replaces the front end's.
AUTOMATIC_STEPS = ("ingame",)


def default_display(standard: str) -> Display:
    """The preferred mode by default (presentation.cpp), which a loaded map draws in: 640 wide,
    FIELD, 32/32. 'standard' is accepted for symmetry; both standards prefer the same mode."""
    del standard
    return Display("32/32", renderer_capture.PRODUCTION_RESOLUTION, "FIELD")


def front_end_display(standard: str) -> Display:
    """The mode the front end (no map loaded) draws the default preference in: 32/16."""
    return default_display(standard)._replace(profile="32/16")


def steps(standard: str = "ntsc") -> list[tuple]:
    """The session after the load, in order: (barrier, display mode, view), a view of None being
    the display-mode change that reaches the mode. Each view's capture is world-<barrier>.tga."""
    base = default_display(standard)
    narrow = base._replace(resolution=0)
    frame = base._replace(interlace="FRAME")
    sequence = [("ingame", base, None)]
    sequence += [(view[0], base, view) for view in VIEWS]
    sequence.append(("bits-16", base._replace(profile="16/16"), None))
    sequence += [(view[0] + "-16", base._replace(profile="16/16"), view) for view in VIEWS]
    sequence.append(("bits-32-16", base._replace(profile="32/16"), None))
    sequence.append(("doorway-32-16", base._replace(profile="32/16"), VIEWS[2]))
    sequence.append(("bits-32", base, None))
    sequence.append(("doorway-32", base, VIEWS[2]))
    sequence.append(("res-512", narrow, None))
    sequence.append(("doorway-512", narrow, VIEWS[2]))
    sequence.append(("res-640", base, None))
    sequence.append(("doorway-640", base, VIEWS[2]))
    sequence.append(("frame", frame, None))
    sequence.append(("doorway-frame", frame, VIEWS[2]))
    sequence.append(("field", base, None))
    sequence.append(("doorway-field", base, VIEWS[2]))
    # The fill A/B: the same view drawn into a one-pixel scissor leaves the clear colour.
    sequence.append(("doorway-nofill", base, VIEWS[2]))
    return sequence


def switch_command(previous: Display, display: Display) -> str:
    """The one cvar that takes the device from 'previous' to 'display'."""
    changes = []
    if display.profile != previous.profile:
        changes.append(f"ps2_frameBufferBits {display.profile}")
    if display.resolution != previous.resolution:
        changes.append(f"ps2_resolution {display.resolution}")
    if display.interlace != previous.interlace:
        changes.append(f"ps2_interlace {display.interlace.lower()}")
    if len(changes) != 1:
        raise ValueError("each display-mode step changes exactly one cvar")
    return changes[0]


def expected_switch(standard: str, display: Display) -> tuple:
    """The GS display line's fields after a change: frame size, mode, profile and VRAM split."""
    width, height = renderer_capture.frame_size(standard.upper(), display.resolution, display.interlace)
    fixed = renderer_capture.fixed_vram_bytes(width, height, display.profile)
    return (width, height, display.interlace, display.profile, PROFILE_NAMES[display.profile], fixed,
            min(TEXTURE_VRAM, VRAM_BYTES - fixed))


# Traces through the area models' s16 mirror: straight down onto room 0's floor, across both
# areas into the divider's post (x = -8), and through the open doorway, which hits nothing. Each:
# start, end, hit, fraction, normal and the material's prefix.
TRACES = (
    ((-100, 300, 100), (-100, 300, -100), 1, 0.5, (0.0, 0.0, 1.0), "textures/graybox/floor_"),
    ((-100, 200, 64), (100, 200, 64), 1, 0.46, (-1.0, 0.0, 0.0), "textures/graybox/trim"),
    ((-100, 0, 64), (100, 0, 64), 0, 1.0, (0.0, 0.0, 0.0), "none"),
)


# Decals projected at load (origin, direction into the surface, size, depth, material): one onto room 0's
# flat floor (z = 0), which must hold the whole square once a view has seen the area, and one into the
# open doorway, where no surface lies within its depth.
DECALS = (
    ((-100, 300, 0), (0, 0, -1), 48, 8, "textures/graybox/wall"),
    ((-100, 0, 64), (1, 0, 0), 48, 8, "textures/graybox/wall"),
)
# What the render world holds after the views: one entity (area 0's model) with the square's area,
# its bounds (min xyz, max xyz) on the floor.
DECALS_EXPECTED = {"entities": 1, "area": 48.0 * 48.0, "bounds": (-124.0, 276.0, 0.0, -76.0, 324.0, 0.0)}
DECALS_RE = re.compile(r"\[D3BFG\] WORLD decals entities=(\d+) decals=(\d+) vertices=(\d+) triangles=(\d+) area=([\d.]+) "
                       r"bounds=(-?[\d.]+),(-?[\d.]+),(-?[\d.]+),(-?[\d.]+),(-?[\d.]+),(-?[\d.]+)")
DECAL_FIELDS = ("entities", "decals", "vertices", "triangles")


def decal_commands(decals) -> list[str]:
    return ["ps2_world decal " + " ".join(str(value) for value in origin + direction + (size, depth, material))
            for origin, direction, size, depth, material in decals]


def decal_reports(span: str) -> list[dict]:
    reports = []
    for match in DECALS_RE.findall(span):
        report = dict(zip(DECAL_FIELDS, (int(value) for value in match[:4])))
        report["area"] = float(match[4])
        report["bounds"] = tuple(float(value) for value in match[5:])
        reports.append(report)
    return reports


def decals_match(report: dict, expected: dict | None) -> bool:
    """None expects no decal; otherwise the entity count, the area within 0.5 % and the bounds within 0.05 units."""
    if expected is None:
        return report["entities"] == 0 and report["decals"] == 0 and report["triangles"] == 0
    return (report["entities"] == expected["entities"] and report["decals"] >= 1 and report["triangles"] >= 1 and
            abs(report["area"] - expected["area"]) <= 0.005 * expected["area"] and
            all(abs(a - b) <= 0.05 for a, b in zip(report["bounds"], expected["bounds"])))


def barrier(identity: str, name: str) -> str:
    return f"{identity}_{name}"


def view_commands(identity: str, name: str, camera: tuple, portal: str) -> list[str]:
    # The capture runs two frames after the camera is set, and the status two frames after that. A
    # '-nofill' view draws with the GS's fill off and turns it back on after.
    fill = name.endswith("-nofill")
    return [*(["ps2_world fill off"] if fill else []), f"ps2_world portal 1 {portal}",
            "ps2_world view " + " ".join(str(value) for value in camera), "wait 2", f'ps2_capture "world-{name}.tga"', "wait 2",
            "ps2_world status", *(["ps2_world fill on"] if fill else []), f'echo "{barrier(identity, name)}"']


def switch_commands(identity: str, name: str, previous: Display, display: Display) -> list[str]:
    # The display mode changes before the next frame begins; two frames later it has drawn in it.
    change = [] if name in AUTOMATIC_STEPS else [switch_command(previous, display)]
    return [*change, "wait 2", f'echo "{barrier(identity, name)}"']


def driver(identity: str, standard: str = "ntsc"):
    """Yield each command batch with the condition, over the log, that ends its wait."""
    # The console starts open; closed, it slides away over real time before the first view.
    traces = ["ps2_world trace " + " ".join(str(value) for value in start + end) for start, end, *_ in TRACES]
    # A projected decal is built only when a view sees its entity: none exists before the first view.
    yield ([f'echo "{barrier(identity, "begin")}"', "ps2_consoleKey toggle", "wait 60", *KEYBOARD_COMMANDS, "r_znear 4",
            "ps2_world load maps/graybox",
            *traces, *decal_commands(DECALS), "ps2_world decals", f'echo "{barrier(identity, "loaded")}"'],
           lambda log: echoed(log, barrier(identity, "loaded")))
    previous = front_end_display(standard)
    for name, display, view in steps(standard):
        commands = switch_commands(identity, name, previous, display) if view is None else view_commands(identity, name, view[1], view[2])
        previous = display
        yield commands, lambda log, name=name: echoed(log, barrier(identity, name))
    # Unloaded, the session is back in the front end, which draws in 32/16 again.
    yield ["ps2_world portal 1 open", "ps2_world decals", "ps2_world unload", "ps2_world decals", f'echo "{barrier(identity, "unloaded")}"'], \
        lambda log: echoed(log, barrier(identity, "unloaded"))
    yield ["wait 2", f'echo "{barrier(identity, "frontend")}"', "quit"], lambda log: run_headless.SHUTDOWN_COMPLETE in log


def parse_switch(match: tuple) -> tuple:
    return (int(match[0]), int(match[1]), match[2], match[3], match[4], int(match[5]), int(match[6]))


def switch_details(found: tuple) -> dict:
    return {"width": found[0], "height": found[1], "interlace": found[2], "profile": found[3],
            "fixed_vram": found[5], "texture_vram": found[6]}


def world_lines(log: str) -> list[dict]:
    return [dict(zip(WORLD_FIELDS, (match[0],) + tuple(int(value) for value in match[1:]))) for match in WORLD_RE.findall(log)]


def keyboard_error(startup: str, span: str) -> str | None:
    """What is wrong with the debug keyboard: off in the startup log, started once by ps2_keyboard and
    polling in the span's first status, not polling after it was cleared (the second); None when right."""
    devices = DEVICES_RE.findall(startup)
    if len(devices) != 1 or devices[0][1] != "off":
        return "the debug keyboard did not start off"
    started = KEYBOARD_STARTED_RE.findall(span)
    statuses = INPUT_STATUS_RE.findall(span)
    if started != ["1"] or len(statuses) != 2:
        return "ps2_keyboard did not start the debug keyboard once"
    (first, polls), (second, later) = statuses
    if first != "1" or int(polls) < 1:
        return "the started keyboard did not poll"
    if second != "1" or later != polls:
        return "the keyboard kept polling after ps2_keyboard was cleared"
    return None


def classify(log: str, identity: str, standard: str = "ntsc") -> tuple[bool, str, dict]:
    """Check the session log: the cooked load, every view's portal culling and capture, the display-mode
    changes with the frame buffers 'standard' gives them, the unload and shutdown."""
    if TARGET_CRASH_RE.search(log) or "[D3BFG] FATAL" in log:
        return False, "crash or fatal diagnostic", {}
    if not LOAD_RE.search(log):
        return False, "the cooked graybox did not load with its areas, portals and nodes", {}
    if "WORLD load failed" in log:
        return False, "the render world refused the map", {}
    markers = ["begin", "loaded"] + [name for name, *_ in steps(standard)] + ["unloaded", "frontend"]
    # Echo output, not the submitted line, is the barrier.
    spans = [re.search(re.escape(barrier(identity, name)) + r" +\r?\n", log) for name in markers]
    if any(span is None for span in spans):
        return False, "missing session barrier", {}
    positions = [span.start() for span in spans]
    if positions != sorted(positions):
        return False, "session barriers ran out of order", {}
    if run_headless.SHUTDOWN_COMPLETE not in log:
        return False, "the session did not shut down", {}
    keyboard = keyboard_error(log[:positions[0]], log[positions[0]:positions[1]])
    if keyboard:
        return False, keyboard, {}
    loaded = [line for line in world_lines(log) if line["event"] == "loaded"]
    if len(loaded) != 1 or (loaded[0]["areas"], loaded[0]["portals"]) != (2, 1):
        return False, "the render world did not take the cooked areas and portal", {}
    traces = TRACE_RE.findall(log[positions[0]:positions[1]])
    if len(traces) != len(TRACES):
        return False, "missing world trace", {}
    for (start, end, hit, fraction, normal, material), found in zip(TRACES, traces):
        normal_found = tuple(float(value) for value in found[2:5])
        if (int(found[0]) != hit or abs(float(found[1]) - fraction) > 0.002 or
                any(abs(a - b) > 0.002 for a, b in zip(normal_found, normal)) or not found[5].startswith(material)):
            return False, f"the trace from {start} to {end} found {found}; expected hit={hit} fraction={fraction} {normal} {material}", {}
    queued = decal_reports(log[positions[0]:positions[1]])
    if len(queued) != 1 or not decals_match(queued[0], None):
        return False, "decals existed before any view saw their entity", {}
    views = {}
    switches = {}
    for index, (name, display, view) in enumerate(steps(standard)):
        span = log[positions[index + 1]:positions[index + 2]]
        changes = SWITCH_RE.findall(span)
        if view is None:
            expected = expected_switch(standard, display)
            found = parse_switch(changes[0]) if len(changes) == 1 else ()
            if found != expected:
                return False, f"{name}: the display did not change once to {expected[0]}x{expected[1]} {expected[2]} {expected[4]}", {}
            switches[name] = switch_details(found)
            continue
        _, _, _, area, drawn, batches, _ = view
        bits = renderer_capture.draw_bits(display.profile)
        captures = CAPTURE_RE.findall(span)
        statuses = [line for line in world_lines(span) if line["event"] == "status"]
        if changes or len(captures) != 1 or captures[0][0] != f"world-{name}.tga" or len(statuses) != 1:
            return False, f"{name}: missing capture or world status", {}
        if int(captures[0][4]) != bits:
            return False, f"{name}: captured in the {captures[0][4]}-bit profile; expected {bits}", {}
        status = statuses[0]
        presents = int(captures[0][2])
        if status["viewing"] != 1 or status["frame"] <= presents:
            return False, f"{name}: the view was not drawn after its capture", {}
        if (status["area"], status["drawn"], status["batches"]) != (area, drawn, batches) or status["entities"] < drawn:
            return False, (f"{name}: started in area {status['area']} and drew {status['drawn']} areas, {status['batches']} batches; "
                           f"expected area {area}, {drawn} areas, {batches} batches"), {}
        views[name] = {"capture": captures[0][0], "bits": bits, "presents": presents, "status": status}
    if SWITCH_RE.search(log[:positions[1]] + log[positions[-3]:positions[-2]] + log[positions[-1]:]):
        return False, "the display mode changed outside its steps", {}
    unloads = [line for line in world_lines(log[positions[-3]:positions[-2]]) if line["event"] == "unloaded"]
    if len(unloads) != 1 or (unloads[0]["areas"], unloads[0]["portals"], unloads[0]["viewing"]) != (1, 0, 0):
        return False, "the world did not unload to the empty single-area world", {}
    decals = decal_reports(log[positions[-3]:positions[-2]])
    if len(decals) != 2 or not decals_match(decals[0], DECALS_EXPECTED):
        return False, f"the floor decal does not cover its square on room 0's floor: {decals[:1]}", {}
    if not decals_match(decals[1], None):
        return False, "decals outlived the unloaded world", {}
    # The unloaded world leaves the front end, which draws the preference in 32/16 again.
    back = SWITCH_RE.findall(log[positions[-2]:positions[-1]])
    expected = expected_switch(standard, front_end_display(standard))
    if len(back) != 1 or parse_switch(back[0]) != expected:
        return False, f"the front end did not return to {expected[3]} once after the unload", {}
    switches["frontend"] = switch_details(expected)
    memory = run_headless.MEMORY_RE.findall(log)
    if len(memory) != 1 or tuple(map(int, memory[0][:3])) != BASELINE or memory[0][:3] != memory[0][3:6]:
        return False, "production shutdown did not recover the startup allocation ledger", {}
    arena = max(view["status"]["arena"] for view in views.values())
    return True, ("the debug keyboard started on ps2_keyboard and stopped after it; "
                  "the cooked graybox loaded, left the front end's 32/16 for 32/32, drew through the portal flow in every view in "
                  "16/16 and 32/32, the doorway in 32/16, "
                  "at 512 wide and in FRAME mode, built its floor decal over the mirror, unloaded and shut down"), \
        {"views": views, "switches": switches, "arena_bytes": arena, "decals": decals[0]}


def doorway_box(standard: str, width: int = 512) -> tuple[int, int, int, int]:
    """The doorway's screen rectangle from the doorway camera in a FIELD frame 'width' wide, with a
    margin for the divider's thickness."""
    height = renderer_capture.VISIBLE_LINES[standard.upper()]
    # The camera is 440 units from the doorway's centre, looking straight at it with a 90-degree
    # vertical field of view on a 4:3 picture: half the width spans 4/3 of the vertical half-angle's
    # tangent. The opening is 128 units square.
    half_x = int(64.0 / 436.0 * width * 3.0 / 8.0) + 3
    half_y = int(64.0 / 436.0 * height / 2.0) + 3
    return width // 2 - half_x, height // 2 - half_y, width // 2 + half_x, height // 2 + half_y


def verify_closed(open_path: Path, closed_path: Path, standard: str, bits: int = 16) -> dict:
    """The closed doorway shows the clear colour where area 1 was and matches the open view everywhere else."""
    width, height, opened = renderer_capture.read_tga(open_path)
    closed_size = renderer_capture.read_tga(closed_path)
    if (width, height) != closed_size[:2]:
        raise ValueError("the open and closed doorway captures differ in size")
    closed = closed_size[2]
    x0, y0, x1, y1 = doorway_box(standard, width)
    changed = 0
    for y in range(height):
        for x in range(width):
            offset = (y * width + x) * 3
            if opened[offset:offset + 3] == closed[offset:offset + 3]:
                continue
            if not (x0 <= x <= x1 and y0 <= y <= y1):
                raise ValueError(f"closing the doorway portal changed pixel ({x},{y}) outside the doorway")
            changed += 1
    centre = (height // 2 * width + width // 2) * 3
    actual = tuple(closed[centre:centre + 3])
    expected = renderer_capture.stored(CLEAR_RGB, bits)
    if any(abs(a - e) > renderer_capture.tolerance(bits) for a, e in zip(actual, expected)):
        raise ValueError(f"the closed doorway's centre is {actual}; expected the clear colour {expected}")
    if changed < (x1 - x0) * (y1 - y0) // 2:
        raise ValueError(f"closing the doorway portal changed only {changed} pixels")
    return {"changed_pixels": changed, "doorway_box": [x0, y0, x1, y1], "centre_rgb": list(actual)}


def verify_no_fill(path: Path, bits: int) -> dict:
    """The view drawn with the GS's fill off (ps2_world fill off): one pixel at most may differ from
    the clear colour, the first, inside the one-pixel scissor."""
    width, height, pixels = renderer_capture.read_tga(path)
    expected = renderer_capture.stored(CLEAR_RGB, bits)
    tolerance = renderer_capture.tolerance(bits)
    for index in range(1, width * height):
        actual = pixels[index * 3:index * 3 + 3]
        if any(abs(a - e) > tolerance for a, e in zip(actual, expected)):
            raise ValueError(f"with the fill off pixel ({index % width},{index // width}) is {tuple(actual)}, not the clear colour")
    return {"width": width, "height": height, "first_pixel": list(pixels[0:3])}


def verify_captures(output: Path, standard: str) -> dict:
    results = {}
    for name, display, view in steps(standard):
        if view is None:
            continue
        if view[-1] and not name.endswith("-nofill"):
            width = renderer_capture.frame_size(standard.upper(), display.resolution)[0]
            results[name] = renderer_capture.verify_world_scene(output / f"world-{name}.tga", standard.upper(), view[0],
                                                                renderer_capture.draw_bits(display.profile), width,
                                                                display.interlace)
    results["nofill"] = verify_no_fill(output / "world-doorway-nofill.tga", 32)
    results["closed"] = verify_closed(output / "world-doorway.tga", output / "world-closed.tga", standard, 32)
    results["closed-16"] = verify_closed(output / "world-doorway-16.tga", output / "world-closed-16.tga", standard, 16)
    # 32/16 captures its 32-bit draw buffer, which holds what 32/32 draws.
    for name, change in (("doorway-32-16", "32/16 profile"), ("doorway-32", "profile"), ("doorway-640", "resolution"),
                         ("doorway-field", "interlace")):
        if sha256(output / f"world-{name}.tga") != results["doorway"]["sha256"]:
            raise ValueError(f"the doorway drawn after the {change} round trip differs from its first capture")
    return results


def stage_world(build: str, output: Path, standard: str, catalog: Path, world: Path) -> Path:
    """A visible console package on the authored headless data, with the graybox materials and cooked world."""
    package = stage(build, output, standard, catalog=catalog)
    materials = package / "base/materials"
    materials.mkdir(parents=True, exist_ok=True)
    shutil.copy2(GRAYBOX_ROOT / "materials/graybox.mtr", materials / "graybox.mtr")
    maps = package / "base/maps"
    maps.mkdir(parents=True, exist_ok=True)
    shutil.copy2(world, maps / "graybox.d3wd")
    return package


def run_session(args: argparse.Namespace, standard: str, version: str, kind: str, package: Callable[[Path], Path],
                session: Callable[[str], Iterator], check: Callable[[str, str], tuple], verify: Callable[[Path], dict],
                world: Path) -> bool:
    """One production session under the visible console: 'package' stages it into the archive
    directory, 'session' yields (commands, done) batches for an identity, 'check' classifies the log
    and 'verify' the captures. Archives, watchdogs and the summary are shared by the world runners."""
    if smoke.emulator_is_running(args.emulator):
        raise ValueError(f"an emulator is already running; the {kind} session requires an isolated emulator")
    smoke.check_config(args.config)
    identity = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ") + f"_{kind}_" + uuid.uuid4().hex[:12]
    output = package(REPO_ROOT / "build/test-results" / identity)
    report = json.loads((output / "report.json").read_text())
    for name in report["flag_stamps"]:
        shutil.copy2(REPO_ROOT / name, output / Path(name).name)
    shutil.copy2(args.config, output / "PCSX2.ini.snapshot")
    # One game tick a frame (ps2_fixedTic): the session's waits and captures land on the same ticks every run.
    (output / "base/d3bfg.cfg").write_text(f'echo "{identity}_ready"\nps2_maxFrames 0\nps2_fixedTic 1\n')
    (output / "console.txt").write_bytes(b"")
    (output / "boot-data.json").write_text(json.dumps(boot_data(output), indent=2) + "\n")
    command = [str(args.emulator), "-batch", "-elf", str(output / "d3bfg.elf"), "-logfile", str(output / "emulog.txt")]
    steps = session(identity)
    until = None
    started = time.monotonic()
    deadline = started + STARTUP_SECONDS * args.timeout_scale
    completed, failure = False, "watchdog timeout during startup"
    with (output / "stdout.txt").open("wb") as stdout:
        process = subprocess.Popen(command, cwd=output, stdout=stdout, stderr=subprocess.STDOUT)
        try:
            while True:
                log = run_headless.read_log(output)
                if TARGET_CRASH_RE.search(log) or "[D3BFG] FATAL" in log:
                    failure = "crash or fatal diagnostic"
                    break
                if run_headless.SHUTDOWN_COMPLETE in log:
                    completed = True
                    break
                if until is None:
                    if echoed(log, identity + "_ready"):
                        commands, until = next(steps)
                        run_console.append_commands(output, *commands)
                        deadline = time.monotonic() + SESSION_SECONDS * args.timeout_scale
                elif until(log):
                    try:
                        commands, until = next(steps)
                        run_console.append_commands(output, *commands)
                    except StopIteration:
                        until = lambda _: False
                if time.monotonic() > deadline:
                    failure = "watchdog timeout"
                    break
                if process.poll() is not None:
                    failure = f"emulator exited with status {process.returncode} after {time.monotonic() - started:.1f} s"
                    break
                time.sleep(0.1)
        finally:
            smoke.stop_owned_process(process)
    log = run_headless.read_log(output)
    passed, reason, details = check(log, identity) if completed else (False, failure, {})
    captures = {}
    if passed:
        try:
            captures = verify(output)
        except (OSError, ValueError) as error:
            passed, reason = False, str(error)
    if process.returncode != 0:
        passed, reason = False, f"emulator exited with status {process.returncode}"
    summary = {"passed": passed, "reason": reason, "configuration": args.build, "standard": standard, "command": command,
               "emulator_version": version, "elapsed_seconds": round(time.monotonic() - started, 1),
               "emulator_returncode": process.returncode, "boot_data": boot_data(output), "world_sha256": sha256(world),
               "console_sha256": sha256(output / "console.txt"), "details": details, "captures": captures,
               "pixel_inspection_required": True}
    (output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(f"{'PASS' if passed else 'FAIL'} {kind}-{standard}: {reason}\nArtifacts: {output}", flush=True)
    if not passed:
        print(log[-6000:], flush=True)
    return passed


def run(args: argparse.Namespace, standard: str, version: str) -> bool:
    if not args.world.is_file():
        raise ValueError(f"missing cooked world {args.world}; run make world-cook")
    return run_session(args, standard, version, "world",
                       lambda output: stage_world(args.build, output, standard, args.catalog, args.world),
                       lambda identity: driver(identity, standard), lambda log, identity: classify(log, identity, standard),
                       lambda output: verify_captures(output, standard), args.world)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", choices=("debug", "release"), default="debug")
    parser.add_argument("--catalog", type=Path, default=REPO_ROOT / "build/ui-retail",
                        help="the cooked retail UI (make ui-cook) the visible console draws its charset from")
    parser.add_argument("--world", type=Path, default=DEFAULT_WORLD, help="the cooked graybox (make world-cook)")
    parser.add_argument("--standard", choices=("ntsc", "pal"), help="default: both, one session each")
    parser.add_argument("--emulator", type=Path, default=smoke.DEFAULT_EMULATOR)
    parser.add_argument("--config", type=Path, default=smoke.DEFAULT_CONFIG)
    parser.add_argument("--timeout-scale", type=float, default=1.0, help="multiplies the watchdogs")
    args = parser.parse_args()
    if not 0 < args.timeout_scale <= 10:
        parser.error("timeout scale must be positive and at most 10")
    try:
        if smoke.emulator_is_running(args.emulator):
            raise ValueError("an emulator is already running; close it before starting the world session")
        smoke.check_config(args.config)
        version = smoke.emulator_version(args.emulator)
        for standard in (args.standard,) if args.standard else ("ntsc", "pal"):
            if not run(args, standard, version):
                return 1
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
        parser.exit(2, "error: " + str(error) + "\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
