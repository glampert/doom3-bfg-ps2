#!/usr/bin/env python3
# ================================================================================================
# File: run_map_characters.py
# Brief: The walk past mars_city1's characters (ENTITY_RENDERING.md E6): the map's first section loaded
# under the visible console on the 128 MB debug heap (make HEAP_ARENA_MB=128), the game's md5 entities
# listed (ps2_models game), then a stop in front of each one shown: two captures half a second apart
# with the entity's pose logged at each, so the pair shows it drawn and its animation playing.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

"""Walk past every shown md5 character of mars_city1's first section, capturing each one twice."""

import argparse
import math
import re
from pathlib import Path

import run_headless
import run_map_retail
import run_mapspawn
import run_pcsx2_test as smoke
import run_world
import renderer_capture
from run_models_retail import MODELS_FIELDS, MODELS_RE
from stage_headless import REPO_ROOT

MAP = run_map_retail.MAP
HEAP_MB = 128
MAP_FRAMES = 20
# Frames after the load before the list: the skipped cinematics have handed the player control.
SETTLE_FRAMES = 120
MODELPLACE_RE = re.compile(r"\[D3BFG\] MODELPLACE entity=(\S+) class=(\S+) model=(\S+) hidden=([01]) bounds=(\S+) yaw=(\S+) "
                           r"anims=(\S+) pose=([0-9a-f]{8}) hands=(\S+) time=(-?\d+)")
TRACE_RE = re.compile(r"\[D3BFG\] WORLD trace hit=([01]) fraction=(\S+) ")
# The texture arena after a stop's second capture (ps2_world textures status): the view's residency.
TEXTURES_RE = re.compile(r"\[D3BFG\] WORLD textures enabled=1 arena=(\d+) resident=(\d+) resident_bytes=(\d+) uploads=(\d+) evictions=(\d+) "
                         r"fallbacks=(\d+) .*?stream_misses=(\d+) .*?overflows=(\d+) pass_evictions=(\d+) .*?upload_bytes=(\d+)")
MODELPLACES_RE = re.compile(r"\[D3BFG\] MODELPLACES listed=(\d+) time=(-?\d+)")
CAPTURE_RE = re.compile(r"\[D3BFG\] CONSOLE capture=(\S+) frame=")
# A stop stands in front of its character along the way it faces, far enough for the player's view to
# hold it whole, the eye at three quarters of its height; it waits for the streamed textures and the
# character's cooked skin, then captures it twice ANIMATION_FRAMES apart.
STOP_MIN_DISTANCE = 56.0
STOP_DISTANCE_PER_SIZE = 1.3
STOP_EYE_HEIGHT = 0.75
STOP_FRAMES = 40
# Frames at a close-up before its capture: its textures are those of the stop's view.
CLOSE_FRAMES = 12
ANIMATION_FRAMES = 30
# The walk stops at the characters (the game's AI); their heads and the props they hold draw with them.
CHARACTER_CLASSES = ("idAI",)
# Then at each shown prop with muzzle flashes, from the stop of the character holding it (the nearest):
# captured, fired (ps2_models fire: its parm4 at the game time) and captured again while its flash shows
# (an eighth of a second), FLASH_FRAMES after the fire.
FLASH_MODELS = ("models/md5/props/machinegun.md5mesh",)
FLASH_FRAMES = 2


def capture_name(standard: str, index: int, phase: str) -> str:
    return f"character_{index:02d}_{phase}_{standard}.tga"


def places(log: str, flashes: bool = False) -> list:
    """The first listing's shown characters (with 'flashes', its shown props with muzzle flashes instead),
    each once: name, class, model, bounds, yaw, anims, pose, hands."""
    end = log.find("[D3BFG] MODELPLACES ")
    listed = {}
    for entity, cls, model, hidden, bounds, yaw, anims, pose, hands, time in MODELPLACE_RE.findall(log[:end] if end >= 0 else log):
        wanted = model in FLASH_MODELS if flashes else cls in CHARACTER_CLASSES
        if hidden == "1" or not wanted or entity in listed:
            continue
        numbers = tuple(map(float, bounds.split(",")))
        listed[entity] = {"entity": entity, "class": cls, "model": model, "mins": numbers[0:3], "maxs": numbers[3:6], "yaw": float(yaw),
                          "anims": anims, "pose": pose,
                          "hands": [] if hands == "-" else [tuple(map(float, hand.split(","))) for hand in hands.split(";")]}
    return list(listed.values())


def candidates(place: dict) -> list:
    """The stops tried in front of a character, best first: eight ways round it from the way it faces,
    at the full distance and nearer, each its eye and yaw (degrees, facing the character)."""
    mins, maxs = place["mins"], place["maxs"]
    centre = tuple((low + high) * 0.5 for low, high in zip(mins, maxs))
    size = max(maxs[0] - mins[0], maxs[1] - mins[1], maxs[2] - mins[2])
    distance = max(STOP_MIN_DISTANCE, size * STOP_DISTANCE_PER_SIZE)
    height = mins[2] + (maxs[2] - mins[2]) * STOP_EYE_HEIGHT
    result = []
    for scale in (1.0, 0.6):
        for turn in (0, 45, -45, 90, -90, 135, -135, 180):
            yaw = math.radians(place["yaw"] + turn)
            eye = (centre[0] + math.cos(yaw) * distance * scale, centre[1] + math.sin(yaw) * distance * scale, height)
            result.append((eye, (place["yaw"] + turn + 180.0) % 360.0))
    return result


def trace_commands(place: dict) -> list:
    """A world trace from the character (at the eye's height) to each candidate eye."""
    mins, maxs = place["mins"], place["maxs"]
    commands = []
    for eye, _ in candidates(place):
        origin = ((mins[0] + maxs[0]) * 0.5, (mins[1] + maxs[1]) * 0.5, eye[2])
        commands.append("ps2_world trace " + " ".join(f"{value:.2f}" for value in origin + eye))
    return commands


def choose_stops(order: list, log: str) -> None:
    """Gives each place the first candidate its trace reached unblocked (else the farthest reaching)."""
    fractions = [(int(hit), float(fraction)) for hit, fraction in TRACE_RE.findall(log)]
    count = len(candidates(order[0])) if order else 0
    if len(fractions) != count * len(order):
        raise ValueError(f"{len(fractions)} traces for {len(order)} characters")
    for index, place in enumerate(order):
        mine = fractions[index * count:(index + 1) * count]
        clear = [k for k, (hit, _) in enumerate(mine) if hit == 0]
        pick = clear[0] if clear else max(range(count), key=lambda k: mine[k][1])
        place["stop"] = candidates(place)[pick]
        place["clear"] = bool(clear)


# The close-ups: the face from FACE_DISTANCE units level with its head's centre, the hands from
# HANDS_DISTANCE level with the hand nearer the stop (its joint in the listing's pose; HANDS_HEIGHT of
# the body without one), both along the stop's way to the character.
FACE_DISTANCE = 26.0
HANDS_DISTANCE = 30.0
HANDS_HEIGHT = 0.5


def heads(log: str) -> dict:
    """Each shown head's bounds (the first listing's NAME_head attachments), by its owner's name."""
    end = log.find("[D3BFG] MODELPLACES ")
    result = {}
    for entity, cls, _, hidden, bounds, *_ in MODELPLACE_RE.findall(log[:end] if end >= 0 else log):
        if cls == "idAFAttachment" and hidden == "0" and entity.endswith("_head"):
            numbers = tuple(map(float, bounds.split(",")))
            result.setdefault(entity[:-len("_head")], (numbers[0:3], numbers[3:6]))
    return result


def close_ups(place: dict, head: tuple | None) -> list:
    """The close-up stops (name, eye, yaw): the face when the character has a head, then the hands."""
    eye, yaw = stop(place)
    mins, maxs = place["mins"], place["maxs"]
    centre = ((mins[0] + maxs[0]) * 0.5, (mins[1] + maxs[1]) * 0.5)
    across = math.hypot(eye[0] - centre[0], eye[1] - centre[1]) or 1.0
    way = ((eye[0] - centre[0]) / across, (eye[1] - centre[1]) / across)
    result = []
    if head is not None:
        middle = tuple((low + high) * 0.5 for low, high in zip(*head))
        result.append(("face", (middle[0] + way[0] * FACE_DISTANCE, middle[1] + way[1] * FACE_DISTANCE, middle[2]), yaw))
    hands = place.get("hands") or []
    if hands:
        hand = min(hands, key=lambda at: math.hypot(at[0] - eye[0], at[1] - eye[1]))
    else:
        hand = (centre[0], centre[1], mins[2] + (maxs[2] - mins[2]) * HANDS_HEIGHT)
    result.append(("hands", (hand[0] + way[0] * HANDS_DISTANCE, hand[1] + way[1] * HANDS_DISTANCE, hand[2]), yaw))
    return result


def stop(place: dict) -> tuple:
    """The eye and yaw (degrees) of the stop in front of a character, facing it: the chosen candidate,
    else the first."""
    return place.get("stop") or candidates(place)[0]


def walk_order(stops: list, start: tuple) -> list:
    """The characters in the order a walk takes: each the nearest stop to the last."""
    remaining = list(stops)
    ordered = []
    here = start
    while remaining:
        nearest = min(remaining, key=lambda place: math.dist(stop(place)[0], here))
        remaining.remove(nearest)
        ordered.append(nearest)
        here = stop(nearest)[0]
    return ordered


def walk_commands(standard: str, order: list, faces: dict | None = None) -> list:
    commands = ["noclip", "wait 2"]
    for index, place in enumerate(order):
        eye, yaw = stop(place)
        commands += [f'echo "character {place["entity"]}"', f"setviewpos {eye[0]:.2f} {eye[1]:.2f} {eye[2]:.2f} {yaw:.2f}",
                     f"wait {STOP_FRAMES}", f"ps2_models game {place['entity']}", f"ps2_capture {capture_name(standard, index, 'a')}",
                     "wait 1", "ps2_models status", f"wait {ANIMATION_FRAMES}", f"ps2_models game {place['entity']}",
                     f"ps2_capture {capture_name(standard, index, 'b')}", "wait 1", "ps2_world textures status", "wait 1"]
        for name, close, close_yaw in close_ups(place, (faces or {}).get(place["entity"])):
            commands += [f"setviewpos {close[0]:.2f} {close[1]:.2f} {close[2]:.2f} {close_yaw:.2f}", f"wait {CLOSE_FRAMES}",
                         f"ps2_capture {capture_name(standard, index, name)}", "wait 1", "ps2_world textures status", "wait 1"]
    return commands + ["noclip", "wait 2"]


def flash_name(standard: str, index: int, phase: str) -> str:
    return f"flash_{index:02d}_{phase}_{standard}.tga"


def flash_stops(log: str, identity: str, walking: list | None = None) -> list:
    """The shown flash props, each with the stop of the character nearest it (its holder). A holder
    the listing shows walking is elsewhere by then: its prop is left out (named in 'walking')."""
    characters = planned_walk(log, identity)
    result = []
    for prop in sorted(places(log, flashes=True), key=lambda place: place["entity"]):
        centre = [(low + high) * 0.5 for low, high in zip(prop["mins"], prop["maxs"])]
        holder = min(characters, key=lambda place: math.dist(centre, [(low + high) * 0.5 for low, high in zip(place["mins"], place["maxs"])]))
        if any(anim.startswith(("walk", "run")) for anim in holder["anims"].split(",")):
            if walking is not None:
                walking.append(prop["entity"])
            continue
        result.append(dict(prop, stop=stop(holder), holder=holder["entity"]))
    return result


def flash_commands(standard: str, flashes: list) -> list:
    """At each flash prop's stop: a capture, the fire, a capture while it shows, and the view's MODELS line."""
    commands = ["noclip", "wait 2"]
    for index, place in enumerate(flashes):
        eye, yaw = stop(place)
        commands += [f'echo "flash {place["entity"]}"', f"setviewpos {eye[0]:.2f} {eye[1]:.2f} {eye[2]:.2f} {yaw:.2f}", f"wait {STOP_FRAMES}",
                     f"ps2_capture {flash_name(standard, index, 'off')}", "wait 1", f"ps2_models fire {place['entity']}", f"wait {FLASH_FRAMES}",
                     f"ps2_capture {flash_name(standard, index, 'on')}", "wait 1", "ps2_models status"]
    return commands + ["noclip", "wait 2"]


# A wound (O2, docs/reference/decals.md): at the first standing character's stop, game time stopped so
# nothing else moves, a capture, a flesh wound projected as a hit makes (ps2_models wound), another capture.
# The wound must draw, change enough pixels, and take more of their green and blue than of their red.
WOUND_MATERIAL = "textures/decals/hurt02"
WOUND_SIZE = 20
WOUND_FRAMES = 3
WOUND_LEVELS = 3
WOUND_MIN_PIXELS = 30
WOUND_RED_RATIO = 1.25
WOUND_RE = re.compile(r"overlays=(\d+) overlay_batches=(\d+) overlays_left_out=(\d+)")
# The blob shadow (docs/plans/CHARACTER_SHADOWS.md, SH1), at the wound's stop before the wound: a capture with
# ps2_shadows 0, then the wound's own first capture with blobs on. The blob must draw (the stop's MODELS line),
# change enough pixels, and only darken them.
BLOB_MIN_PIXELS = 100
BLOB_LEVELS = 2
BLOB_RE = re.compile(r"blobs=(\d+) blobs_left_out=(\d+)")
# The planar shadows (CHARACTER_SHADOWS.md, SH2), at the same stop: a capture with ps2_shadows 2 against the
# one with 0. A planar shadow must draw (the stop's MODELS lines) and the frame only darken.
PLANAR_MIN_PIXELS = 100
PLANAR_RE = re.compile(r"planar_shadows=(\d+)")
# The light shadows (SH2b), there too: the debug eye light held at the stop, the camera moved 45 degrees round
# the character to see behind it, a capture with them against one without. One must draw and the frame darken.
# Their light's image goes into the frame's alpha for every batch before any diffuse, so where two surfaces tie
# in depth (a seam, a silhouette) the last image wins: a few edge pixels may brighten.
LIGHT_MIN_PIXELS = 50
LIGHT_MAX_BRIGHTER = 256
LIGHT_ASIDE_DEGREES = 45.0
LIGHT_RE = re.compile(r"light_shadows=(\d+)")


def blob_name(standard: str) -> str:
    return f"blob_off_{standard}.tga"


def planar_name(standard: str) -> str:
    return f"planar_on_{standard}.tga"


def light_name(standard: str, phase: str) -> str:
    return f"light_{phase}_{standard}.tga"


def aside(place: dict, eye: tuple) -> tuple:
    """The stop's eye turned LIGHT_ASIDE_DEGREES round the character's middle, at its height, facing it."""
    mins, maxs = place["mins"], place["maxs"]
    centre = ((mins[0] + maxs[0]) * 0.5, (mins[1] + maxs[1]) * 0.5)
    angle = math.atan2(eye[1] - centre[1], eye[0] - centre[0]) + math.radians(LIGHT_ASIDE_DEGREES)
    distance = math.hypot(eye[0] - centre[0], eye[1] - centre[1])
    moved = (centre[0] + math.cos(angle) * distance, centre[1] + math.sin(angle) * distance, eye[2])
    return moved, (math.degrees(angle) + 180.0) % 360.0


def wound_name(standard: str, phase: str) -> str:
    return f"wound_{phase}_{standard}.tga"


def wound_stop(log: str, identity: str) -> dict | None:
    """The first character of the walk that stands (its listing plays no walk or run) and plays no
    cinematic (a skipped one leaves its actor posed away from its entity)."""
    for place in planned_walk(log, identity):
        if "cinematic" not in place["entity"] and not any(anim.startswith(("walk", "run")) for anim in place["anims"].split(",")):
            return place
    return None


def wound_commands(standard: str, place: dict | None) -> list:
    if place is None:
        return []
    eye, yaw = stop(place)
    side, side_yaw = aside(place, eye)
    here = f"setviewpos {eye[0]:.2f} {eye[1]:.2f} {eye[2]:.2f} {yaw:.2f}"
    return ["noclip", "wait 2", f'echo "wound {place["entity"]}"', here, f"wait {STOP_FRAMES}",
            "g_stopTime 1", "wait 2", "set ps2_shadows 0", "wait 2", f"ps2_capture {blob_name(standard)}", "wait 1", "set ps2_shadows 2", "wait 2",
            f"ps2_capture {planar_name(standard)}", "wait 1", "ps2_models status",
            "ps2_world projector on", "wait 2", "ps2_world projector hold", "wait 2",
            f"setviewpos {side[0]:.2f} {side[1]:.2f} {side[2]:.2f} {side_yaw:.2f}", "wait 3", "set ps2_lightShadows 0", "wait 2",
            f"ps2_capture {light_name(standard, 'off')}", "wait 1", "set ps2_lightShadows 1", "wait 2", f"ps2_capture {light_name(standard, 'on')}",
            "wait 1", "ps2_models status", "set ps2_lightShadows 0", "ps2_world projector off", here, "wait 3", "set ps2_shadows 1", "wait 2",
            f"ps2_capture {wound_name(standard, 'off')}", "wait 1",
            f"ps2_models wound {place['entity']} {WOUND_MATERIAL} {WOUND_SIZE}", f"wait {WOUND_FRAMES}", f"ps2_capture {wound_name(standard, 'on')}",
            "wait 1", "ps2_models status", "g_stopTime 0", "noclip", "wait 2"]


def driver(identity: str, standard: str, lod: str = "auto"):
    seen = {}

    def traced(log: str) -> bool:
        if run_world.echoed(log, run_world.barrier(identity, "traced")):
            seen["log"] = log
            return True
        return False

    def listed(log: str) -> bool:
        if run_world.echoed(log, run_world.barrier(identity, "places")):
            seen["log"] = log
            return True
        return False

    yield [f"map {MAP}", f"wait {MAP_FRAMES + SETTLE_FRAMES}", "g_showHud 0", "ps2_world models on", f"ps2_world lod {lod}", "ps2_models game",
           f'echo "{run_world.barrier(identity, "places")}"'], listed
    order = sorted(places(seen["log"]), key=lambda place: place["entity"])
    yield [command for place in order for command in trace_commands(place)] + [f'echo "{run_world.barrier(identity, "traced")}"'], traced
    order = planned_walk(seen["log"], identity)
    yield (walk_commands(standard, order, heads(seen["log"])) + flash_commands(standard, flash_stops(seen["log"], identity)) +
           wound_commands(standard, wound_stop(seen["log"], identity)) + ["disconnect", "wait 2", f'echo "{run_world.barrier(identity, "left")}"'], lambda log: run_world.echoed(log, run_world.barrier(identity, "left")))
    yield ["quit"], lambda log: run_headless.SHUTDOWN_COMPLETE in log


def planned_walk(log: str, identity: str) -> list:
    """The listed characters with their traced stops, in walk order."""
    order = sorted(places(log), key=lambda place: place["entity"])
    choose_stops(order, log[log.find(run_world.barrier(identity, "places") + " "):])
    return walk_order(order, PLAYER_START)


# Where the walk begins: near the player start, the reception's guards' camera (run_map_retail.NPCS_VIEW).
PLAYER_START = run_map_retail.NPCS_VIEW[:3]


# A stop's echo as it runs (HostFs logs the submitted lines up front, prefixed "]").
STOP_RE = re.compile(r"\] (?:character|flash) (\S+) *\r?$", re.MULTILINE)
WOUND_STOP_RE = re.compile(r"\] wound (\S+) *\r?$", re.MULTILINE)


def stop_logs(log: str) -> dict:
    """Each stop's log, from its echo to the next stop's, by character."""
    marks = list(STOP_RE.finditer(log))
    return {mark.group(1): log[mark.end():marks[index + 1].start() if index + 1 < len(marks) else len(log)] for index, mark in enumerate(marks)}


def classify(log: str, identity: str, standard: str) -> tuple[bool, str, dict]:
    if f"{identity}_ready" not in log:
        return False, "stale or missing run identity", {}
    if not places(log):
        return False, "the listing found no shown md5 character", {}
    results = []
    chunks = stop_logs(log)
    for index, place in enumerate(planned_walk(log, identity)):
        chunk = chunks.get(place["entity"])
        if chunk is None:
            return False, f"the walk never reached {place['entity']}", {}
        poses = [match for match in MODELPLACE_RE.findall(chunk) if match[0] == place["entity"]]
        models = MODELS_RE.findall(chunk)
        if len(poses) != 2 or not models:
            return False, f"{place['entity']}: {len(poses)} pose lines and {len(models)} MODELS lines at its stop", {}
        line = dict(zip(MODELS_FIELDS, (int(value) for value in models[0][:len(MODELS_FIELDS)])))
        # The stop's view, then its close-ups'.
        arena = [dict(zip(("arena", "resident", "resident_bytes", "uploads", "evictions", "fallbacks", "stream_misses", "overflows",
                           "pass_evictions", "upload_bytes"), map(int, match))) for match in TEXTURES_RE.findall(chunk)]
        results.append({"entity": place["entity"], "class": place["class"], "model": place["model"], "anims": [poses[0][6], poses[1][6]],
                        "animated": poses[0][7] != poses[1][7], "game_entities": line["game_entities"], "batches": line["batches"],
                        "textured": line["textured"], "dropped": line["dropped"], "game_skins": line["game_skins"], "clear": place["clear"], "textures": arena,
                        "captures": [capture_name(standard, index, "a"), capture_name(standard, index, "b")]})
    undrawn = [result["entity"] for result in results if result["game_entities"] < 1 or result["textured"] < 1 or result["dropped"] != 0]
    still = [result["entity"] for result in results if not result["animated"]]
    # Each flash prop's stop: its fired view drew sprite quads.
    flashes = []
    walking = []
    for index, place in enumerate(flash_stops(log, identity, walking)):
        chunk = chunks.get(place["entity"])
        models = MODELS_RE.findall(chunk) if chunk is not None else []
        sprites = dict(zip(MODELS_FIELDS, (int(value) for value in models[0][:len(MODELS_FIELDS)])))["sprites"] if models else -1
        flashes.append({"entity": place["entity"], "holder": place["holder"], "sprites": sprites,
                        "fired": chunk is not None and f"MODELS fired {place['entity']}" in chunk,
                        "captures": [flash_name(standard, index, "off"), flash_name(standard, index, "on")]})
    unflashed = [flash["entity"] for flash in flashes if flash["sprites"] < 1 or not flash["fired"]]
    # The wound's stop, after the flashes': its MODELS line drew it, none left out.
    wounded = wound_stop(log, identity)
    wound = None
    if wounded is not None:
        marks = list(WOUND_STOP_RE.finditer(log))
        chunk = log[marks[-1].end():] if marks else ""
        counts = WOUND_RE.findall(chunk)
        blobs = BLOB_RE.findall(chunk)
        planar = [int(value) for value in PLANAR_RE.findall(chunk)]
        light = [int(value) for value in LIGHT_RE.findall(chunk)]
        wound = {"entity": wounded["entity"], "projected": f"MODELS wound {wounded['entity']}" in chunk,
                 "overlays": int(counts[-1][0]) if counts else 0, "batches": int(counts[-1][1]) if counts else 0,
                 "left_out": int(counts[-1][2]) if counts else -1, "blobs": int(blobs[-1][0]) if blobs else 0,
                 "planar": max(planar) if planar else 0, "light": max(light) if light else 0}
    details = {"characters": results, "undrawn": undrawn, "still": still, "flashes": flashes, "unflashed": unflashed, "walking_holders": walking,
               "wound": wound}
    memory = run_headless.MEMORY_RE.findall(log)
    if len(memory) != 1 or tuple(map(int, memory[0][:3])) != (0, 0, 0):
        return False, "production shutdown did not recover the startup allocation ledger", details
    if undrawn:
        return False, f"no game model drew textured at the stops of {undrawn}", details
    if unflashed:
        return False, f"no muzzle flash drew when {unflashed} fired", details
    if wound is None or not wound["projected"] or wound["overlays"] < 1 or wound["left_out"] != 0:
        return False, f"the wound did not draw: {wound}", details
    if wound["blobs"] < 1:
        return False, f"no blob shadow drew at {wound['entity']}'s stop", details
    if wound["planar"] < 1:
        return False, f"no planar shadow drew at {wound['entity']}'s stop", details
    if wound["light"] < 1:
        return False, f"no light shadow drew at {wound['entity']}'s stop", details
    return True, (f"walked past {len(results)} characters; {len(results) - len(still)} animated between their captures; "
                  f"{len(flashes)} muzzle flashes drew; a wound drew on {wound['entity']}; {wound['blobs']} blob, {wound['planar']} planar "
                  f"and {wound['light']} light shadows drew there"), details


def verify(output: Path, standard: str) -> dict:
    """Each stop's pair of captures: how many pixels changed (the animation, and anything time drives;
    at a flash stop, the flash)."""
    pairs = {}
    for path in sorted(output.glob(f"character_*_a_{standard}.tga")) + sorted(output.glob(f"flash_*_off_{standard}.tga")):
        other = path.with_name(path.name.replace("_a_", "_b_").replace("_off_", "_on_"))
        if not other.is_file():
            continue
        first, second = renderer_capture.read_tga(path), renderer_capture.read_tga(other)
        changed = sum(1 for index in range(0, len(first[2]), 3)
                      if max(abs(first[2][index + channel] - second[2][index + channel]) for channel in range(3)) > 24)
        pairs[path.name] = changed
    return {"changed_pixels": pairs, "wound": verify_wound(output, standard), "blob": verify_blob(output, standard),
            "planar": verify_darkening(output / blob_name(standard), output / planar_name(standard), PLANAR_MIN_PIXELS, "planar shadows"),
            "light": verify_darkening(output / light_name(standard, "off"), output / light_name(standard, "on"), LIGHT_MIN_PIXELS, "light shadows",
                                      LIGHT_MAX_BRIGHTER)}


def verify_blob(output: Path, standard: str) -> dict:
    """The blob shadows' captures (ps2_shadows 0, then 1, game time stopped): enough pixels changed, every one
    darker (a blob only darkens the floor)."""
    return verify_darkening(output / blob_name(standard), output / wound_name(standard, "off"), BLOB_MIN_PIXELS, "blob shadows")


def verify_darkening(off_path: Path, on_path: Path, minimum: int, what: str, max_brighter: int = 0) -> dict:
    """Two captures of a stopped scene, shadows off then on: at least 'minimum' pixels darker by more than
    BLOB_LEVELS, at most 'max_brighter' brighter (a shadow only darkens)."""
    _, _, off = renderer_capture.read_tga(off_path)
    _, _, on = renderer_capture.read_tga(on_path)
    darker = 0
    brighter = 0
    for index in range(0, len(off), 3):
        change = [on[index + channel] - off[index + channel] for channel in range(3)]
        if max(change) > BLOB_LEVELS:
            brighter += 1
        elif min(change) < -BLOB_LEVELS:
            darker += 1
    if brighter > max_brighter:
        raise ValueError(f"the {what} brightened {brighter} pixels")
    if darker < minimum:
        raise ValueError(f"the {what} darkened {darker} pixels; expected at least {minimum}")
    return {"darker": darker, "brighter": brighter}


def verify_wound(output: Path, standard: str) -> dict:
    """The wound's captures, game time stopped between them: enough pixels changed, and they lost a larger
    share of their green and blue than of their red (the flesh wound multiplies by a red image)."""
    width, _, off = renderer_capture.read_tga(output / wound_name(standard, "off"))
    _, _, on = renderer_capture.read_tga(output / wound_name(standard, "on"))
    lost = [0, 0, 0]
    had = [0, 0, 0]
    changed = 0
    for index in range(0, len(off), 3):
        if max(abs(off[index + channel] - on[index + channel]) for channel in range(3)) <= WOUND_LEVELS:
            continue
        changed += 1
        for channel in range(3):
            lost[channel] += off[index + channel] - on[index + channel]
            had[channel] += off[index + channel]
    share = [lost[channel] / max(had[channel], 1) for channel in range(3)]
    if changed < WOUND_MIN_PIXELS:
        raise ValueError(f"the wound changed {changed} pixels; expected at least {WOUND_MIN_PIXELS}")
    if min(share[1], share[2]) < WOUND_RED_RATIO * max(share[0], 0.01):
        raise ValueError(f"the wound did not take more of green and blue than of red: {share}")
    return {"pixels": changed, "shares": [round(value, 3) for value in share], "width": width}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--catalog", type=Path, default=REPO_ROOT / "build/ui-retail")
    parser.add_argument("--data", type=Path, default=REPO_ROOT / "gamedata/d3_bfg", help="the retail installation")
    parser.add_argument("--standard", choices=("ntsc", "pal"), help="default: both")
    parser.add_argument("--emulator", type=Path, default=smoke.DEFAULT_EMULATOR)
    parser.add_argument("--config", type=Path, default=smoke.DEFAULT_CONFIG)
    parser.add_argument("--timeout-scale", type=float, default=2.5, help="multiplies the watchdogs")
    parser.add_argument("--lod", choices=("auto", "base", "coarse"), default="auto",
                        help="base pins every texture to its base level, coarse to its smallest (the LOD A/B)")
    args = parser.parse_args()
    args.build, args.heap = "debug", HEAP_MB
    original = None
    try:
        if smoke.emulator_is_running(args.emulator):
            raise ValueError("an emulator is already running; close it before starting the characters' walk")
        smoke.check_config(args.config)
        version = smoke.emulator_version(args.emulator)
        original = run_mapspawn.set_extra_memory(args.config, True)
        for standard in (args.standard,) if args.standard else ("ntsc", "pal"):
            if not run_world.run_session(args, standard, version, "map_characters",
                                         lambda output, standard=standard: run_map_retail.stage_package(args, output, standard),
                                         lambda identity, standard=standard: driver(identity, standard, args.lod),
                                         lambda log, identity, standard=standard: classify(log, identity, standard),
                                         lambda output, standard=standard: verify(output, standard), run_map_retail.PICTURE):
                return 1
    except (OSError, ValueError) as error:
        print(f"FAIL map-characters: {error}", flush=True)
        return 1
    finally:
        if original is not None:
            args.config.write_text(original)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
