#!/usr/bin/env python3
# ================================================================================================
# File: run_models_retail.py
# Brief: R4's reference scene: md5 models placed in the graybox by ps2_models, drawn through id's CPU skinning, every capture held to model_reference.py.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

"""The production ELF (debug: ps2_models is debug-only) boots its visible console on the retail
containers, so id's loaders take binary md5 meshes and animations in production mode, with the
graybox's cooked world and the scene's meshes and animations (config/models_scene.json) extracted
from their containers as loose files beside them. HostFs commands load the graybox, place the
scene's models with ps2_models in room 1 (a head attached to its body's joint), and capture every
view of the scene twice: each model in its default pose, then each posed by id's
ANIM_CreateAnimFrame at its time. The world pass draws the models through id's CPU skinning,
untextured, each vertex coloured by the joint it weights most, and every capture must match
model_reference.py's rasterization of the same pose over the graybox within the frame-buffer profile's
tolerance. Each view's MODELS line must report the models it drew with no batch left out, and the
surfaces left out (deforms and translucent stages) must be the scene's skipped_materials. The graybox
is cooked with the scene's md5 materials (make world-cook-models): after the reference's untextured
states, the session turns textures on and captures every view posed and textured, checked by eye, with
no texture fallback during those views. Each MODELS line also reports the EE's cost of id's CPU
skinning and of the packing. The session then clears the scene, unloads the world and quits. Docs: docs/plans/ENTITY_RENDERING.md (E1)."""

import argparse
from pathlib import Path
import re
import shutil

import model_reference
import renderer_capture
import run_headless
import run_pcsx2_test as smoke
import run_world
from run_console import TARGET_CRASH_RE
from stage_headless import REPO_ROOT, stage

# The untextured states are held to the reference; the textured one (each view posed, the scene's
# textures cooked into the graybox's D3TX) is checked by eye.
STATES = ("bind", "posed", "textured")
COMPARED_STATES = ("bind", "posed")
# Seams and depth ties aside, a capture matches its reference at 99.5 % or more.
MIN_MATCH = 99.5
MODELS_RE = re.compile(r"\[D3BFG\] MODELS scene=(\d+) entities=(\d+) surfaces=(\d+) skipped=(\d+) batches=(\d+) textured=(\d+) "
                       r"triangles=(\d+) vertices=(\d+) skinned=(\d+) skin_us=(\d+) pack_us=(\d+) packet_bytes=(\d+) peak_bytes=(\d+) "
                       r"dropped=(\d+) skipped_materials=(\S+)")
ADDED_RE = re.compile(r"\[D3BFG\] MODELS added (\S+) mesh=(\S+) joints=(\d+) surfaces=(\d+) handle=(\d+)")
POSED_RE = re.compile(r"\[D3BFG\] MODELS posed (\S+)")
# The world's texture counters (cumulative since the load): fallbacks and stream failures.
TEXTURES_RE = re.compile(r"\[D3BFG\] WORLD textures enabled=1 .*? resident=(\d+) .*? fallbacks=(\d+) .*? stream_failures=(\d+) ")
MODELS_FIELDS = ("scene", "entities", "surfaces", "skipped", "batches", "textured", "triangles", "vertices", "skinned", "skin_us", "pack_us",
                 "packet_bytes", "peak_bytes", "dropped")


def capture_name(view: str, state: str) -> str:
    return f"models-{view}-{state}.tga"


def scene_files(scene: dict) -> list[str]:
    """The generated files the scene's models and poses read."""
    names = []
    for entity in scene["entities"]:
        names.append(model_reference.generated_mesh(entity["mesh"]))
        if "pose" in entity:
            names.append(model_reference.generated_anim(entity["pose"]["anim"]))
    return names


def stage_models(build: str, output: Path, standard: str, catalog: Path, data: Path, world: Path, scene: dict) -> Path:
    """A visible package on the retail containers with the graybox's materials and cooked world, and
    the scene's meshes and animations as loose files (id's file system searches them after the
    containers)."""
    package = stage(build, output, standard, retail_data=data, catalog=catalog)
    materials = package / "base/materials"
    materials.mkdir(parents=True, exist_ok=True)
    shutil.copy2(run_world.GRAYBOX_ROOT / "materials/graybox.mtr", materials / "graybox.mtr")
    maps = package / "base/maps"
    maps.mkdir(parents=True, exist_ok=True)
    textures = world.with_suffix(".d3tx")
    if not textures.is_file():
        raise ValueError(f"missing {textures}; run make world-cook-models")
    shutil.copy2(world, maps / "graybox.d3wd")
    shutil.copy2(textures, maps / "graybox.d3tx")
    containers = model_reference.Containers(data, scene["containers"])
    for name in scene_files(scene):
        target = package / "base" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(containers.read(name))
    return package


def place_commands(scene: dict) -> list[str]:
    commands = []
    for entity in scene["entities"]:
        attach = entity.get("attach")
        if attach:
            commands.append(f"ps2_models attach {entity['name']} {entity['mesh']} {attach['to']} {attach['joint']}")
        else:
            origin = " ".join(str(value) for value in entity["origin"])
            commands.append(f"ps2_models add {entity['name']} {entity['mesh']} {origin} {entity['yaw']}")
    return commands


def pose_commands(scene: dict) -> list[str]:
    return [f"ps2_models pose {entity['name']} {entity['pose']['anim']} {entity['pose']['time']}" for entity in scene["entities"] if "pose" in entity]


def view_commands(identity: str, view: dict, state: str) -> list[str]:
    # The capture runs two frames after the camera is set, and the status two frames after that.
    return ["ps2_world view " + " ".join(str(value) for value in view["camera"]), "wait 2", f'ps2_capture "{capture_name(view["name"], state)}"',
            "wait 2", "ps2_models status", f'echo "{run_world.barrier(identity, view["name"] + "-" + state)}"']


def markers(scene: dict) -> list[str]:
    names = ["begin", "loaded", "ingame"]
    for state in STATES:
        if state in ("posed", "textured"):
            names.append(state + "-ready")
        names += [view["name"] + "-" + state for view in scene["views"]]
    return names + ["unloaded", "frontend"]


def driver(identity: str, scene: dict):
    """Yield each command batch with the condition, over the log, that ends its wait."""

    def until(name: str):
        return lambda log: run_world.echoed(log, run_world.barrier(identity, name))

    # The console starts open; closed, it slides away over real time before the first view. The
    # reference's states draw untextured.
    yield ([f'echo "{run_world.barrier(identity, "begin")}"', "ps2_consoleKey toggle", "wait 60", "r_znear 4", "ps2_world load maps/graybox",
            "ps2_world textures off", *place_commands(scene), f'echo "{run_world.barrier(identity, "loaded")}"'], until("loaded"))
    # Loading the world leaves the front end: two frames later the device draws in the preference.
    yield ["wait 2", f'echo "{run_world.barrier(identity, "ingame")}"'], until("ingame")
    for state in STATES:
        if state == "posed":
            yield [*pose_commands(scene), f'echo "{run_world.barrier(identity, "posed-ready")}"'], until("posed-ready")
        if state == "textured":
            # The textures stream into their EE copies on the loader thread; half a second lands them.
            yield ["ps2_world textures on", "wait 30", "ps2_world textures status", f'echo "{run_world.barrier(identity, "textured-ready")}"'], \
                until("textured-ready")
        for view in scene["views"]:
            yield view_commands(identity, view, state), until(view["name"] + "-" + state)
    yield ["ps2_world textures status", "ps2_models clear", "ps2_world unload", f'echo "{run_world.barrier(identity, "unloaded")}"'], until("unloaded")
    yield ["wait 2", f'echo "{run_world.barrier(identity, "frontend")}"', "quit"], lambda log: run_headless.SHUTDOWN_COMPLETE in log


def classify(log: str, identity: str, scene: dict) -> tuple[bool, str, dict]:
    """The models placed and posed, every view captured with its MODELS line: models drawn, no batch
    dropped, and the surfaces left out the scene's skipped_materials."""
    if TARGET_CRASH_RE.search(log) or "[D3BFG] FATAL" in log:
        return False, "crash or fatal diagnostic", {}
    if not run_world.LOAD_RE.search(log):
        return False, "the cooked graybox did not load", {}
    names = markers(scene)
    spans = [re.search(re.escape(run_world.barrier(identity, name)) + r" +\r?\n", log) for name in names]
    if any(span is None for span in spans):
        return False, "missing session barrier", {}
    positions = [span.start() for span in spans]
    if positions != sorted(positions):
        return False, "session barriers ran out of order", {}
    if run_headless.SHUTDOWN_COMPLETE not in log:
        return False, "the session did not shut down", {}
    added = ADDED_RE.findall(log[positions[0]:positions[1]])
    if [entry[0] for entry in added] != [entity["name"] for entity in scene["entities"]]:
        return False, f"the scene placed {[entry[0] for entry in added]}", {}
    posed = POSED_RE.findall(log[positions[names.index("posed-ready") - 1]:positions[names.index("posed-ready")]])
    if posed != [entity["name"] for entity in scene["entities"] if "pose" in entity]:
        return False, f"the scene posed {posed}", {}
    expected_skips = {name.lower() for name in scene.get("skipped_materials", ())}
    skips = set()
    details = {"models": {entry[0]: {"joints": int(entry[2]), "surfaces": int(entry[3])} for entry in added}, "views": {}}
    for index, name in enumerate(names):
        if name in ("begin", "loaded", "ingame", "posed-ready", "textured-ready", "unloaded", "frontend"):
            continue
        span = log[positions[index - 1]:positions[index]]
        state = name.rsplit("-", 1)[1]
        view = name.rsplit("-", 1)[0]
        captures = run_world.CAPTURE_RE.findall(span)
        lines = MODELS_RE.findall(span)
        if len(captures) != 1 or captures[0][0] != capture_name(view, state) or len(lines) != 1:
            return False, f"{name}: missing capture or MODELS line", {}
        line = dict(zip(MODELS_FIELDS, (int(value) for value in lines[0][:len(MODELS_FIELDS)])))
        if line["scene"] != len(scene["entities"]) or line["entities"] < 1 or line["dropped"] != 0 or line["batches"] < 1:
            return False, f"{name}: the pass drew {line}", {}
        # Untextured states draw no texture; the textured one draws every batch of a textured material.
        if (line["textured"] != 0) != (state == "textured"):
            return False, f"{name}: {line['textured']} batches drew textured", {}
        found = set() if lines[0][-1] == "-" else {material.lower() for material in lines[0][-1].split(",")}
        if not found <= expected_skips:
            return False, f"{name}: left out {sorted(found - expected_skips)}, which the reference draws", {}
        skips |= found
        details["views"][name] = {**line, "bits": int(captures[0][4])}
    if skips != expected_skips:
        return False, f"the scene left out {sorted(skips)}; the reference leaves out {sorted(expected_skips)}", {}
    # The textured views drew every textured batch with its texture: no fallback after the copies landed.
    ready = TEXTURES_RE.findall(log[positions[names.index("textured-ready") - 1]:positions[names.index("textured-ready")]])
    after = TEXTURES_RE.findall(log[positions[names.index("unloaded") - 1]:positions[names.index("unloaded")]])
    if len(ready) != 1 or len(after) != 1 or after[0][1] != ready[0][1] or int(after[0][2]) != 0 or int(after[0][0]) == 0:
        return False, f"the textured views fell back to untextured or streamed nothing ({ready} then {after})", {}
    details["textures"] = {"resident": int(after[0][0]), "fallbacks_before_views": int(ready[0][1])}
    return True, "every view of the scene drew its models", details


def verify_captures(output: Path, scene: dict, data: Path, details: dict) -> dict:
    """Every capture against model_reference.py's rasterization of its view and state, written beside it
    as references/ref-<view>-<state>-WxH.png and diff-<capture>.png (mismatches in magenta)."""
    images = output / "references"
    images.mkdir(exist_ok=True)
    stage_triangles = model_reference.stage_triangles()
    results = {}
    for state in COMPARED_STATES:
        triangles = stage_triangles + model_reference.scene_triangles(scene, data, state == "posed")
        for view in scene["views"]:
            name = f"{view['name']}-{state}"
            bits = details["views"][name]["bits"]
            camera = (tuple(view["camera"][:3]), tuple(view["camera"][3:]))
            share = model_reference.world_reference.compare_image(output / capture_name(view["name"], state), triangles, camera, bits, (0, 0, 0),
                                                                  images, name)
            results[name] = {"match_percent": round(share, 2), "minimum_percent": MIN_MATCH}
            print(f"{name}: {share:.2f}% within {renderer_capture.tolerance(bits)}", flush=True)
            if share < MIN_MATCH:
                raise ValueError(f"{capture_name(view['name'], state)}: {share:.2f}% matches its reference; expected at least {MIN_MATCH}%")
    return results


def run(args: argparse.Namespace, standard: str, version: str) -> bool:
    if not args.world.is_file():
        raise ValueError(f"missing cooked world {args.world}; run make world-cook-models")
    if args.build != "debug":
        raise ValueError("ps2_models exists in debug builds only")
    scene = model_reference.load_scene(args.scene)
    found = {}

    def check(log: str, identity: str) -> tuple:
        passed, reason, details = classify(log, identity, scene)
        found.update(details)
        return passed, reason, details

    return run_world.run_session(args, standard, version, "models",
                                 lambda output: stage_models(args.build, output, standard, args.catalog, args.data, args.world, scene),
                                 lambda identity: driver(identity, scene), check,
                                 lambda output: verify_captures(output, scene, args.data, found), args.world)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", choices=("debug",), default="debug")
    parser.add_argument("--catalog", type=Path, default=REPO_ROOT / "build/ui-retail",
                        help="the cooked retail UI (make ui-cook) the visible console draws its charset from")
    parser.add_argument("--world", type=Path, default=REPO_ROOT / "build/world-models/graybox.d3wd",
                        help="the graybox cooked with the scene's materials (make world-cook-models)")
    parser.add_argument("--data", type=Path, default=model_reference.world_reference.RETAIL_DATA, help="the retail installation")
    parser.add_argument("--scene", type=Path, default=model_reference.SCENE_PATH, help="the model scene")
    parser.add_argument("--standard", choices=("ntsc", "pal"), help="default: both, one session each")
    parser.add_argument("--emulator", type=Path, default=smoke.DEFAULT_EMULATOR)
    parser.add_argument("--config", type=Path, default=smoke.DEFAULT_CONFIG)
    parser.add_argument("--timeout-scale", type=float, default=1.0, help="multiplies the watchdogs")
    args = parser.parse_args()
    if not 0 < args.timeout_scale <= 10:
        parser.error("timeout scale must be positive and at most 10")
    try:
        if smoke.emulator_is_running(args.emulator):
            raise ValueError("an emulator is already running; close it before starting the models session")
        smoke.check_config(args.config)
        version = smoke.emulator_version(args.emulator)
        for standard in (args.standard,) if args.standard else ("ntsc", "pal"):
            if not run(args, standard, version):
                return 1
    except (OSError, ValueError, KeyError) as error:
        print(f"FAIL models-retail: {error}", flush=True)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
