#!/usr/bin/env python3
# ================================================================================================
# File: run_models_retail.py
# Brief: R4's reference scene: md5 models placed in the graybox by ps2_models, drawn through id's CPU skinning and through VU1 skinning
# of their cooked D3SK batches, every untextured capture held to model_reference.py and every VU capture to the CPU path's.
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
skinning and of the packing. Then ps2_models skin vu draws the same models from their cooked D3SK
skins (make skin-cook-models, staged beside the meshes) through model_skin, the EE writing only each
batch's joint palette: every view textured and posed, then untextured posed and in the default pose.
Each VU capture must match the CPU path's capture of the same view and state, the untextured ones
model_reference.py's too, and each VU view must draw the triangles the CPU path drew, from no packet
the EE wrote. A view weapon (weapon_depth_hack, ps2_models weapon) draws through the depth hack, and
the entities' allow_view and suppress_view (ps2_models viewids) leave them out of views of other IDs
(ps2_world viewid): every MODELS line counts the view weapons it drew (depth_hacks), the references
model both, and after the VU states the weapon's views are captured once more with the hack off
(vu_nohack), held to a reference that draws the weapon as any model. The session then clears the scene,
unloads the world and quits. Docs: docs/plans/ENTITY_RENDERING.md (E1, E3 to E5)."""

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
# textures cooked into the graybox's D3TX) is checked by eye. The VU path's states (ps2_models skin vu)
# follow the CPU path's in reverse, each held to the CPU path's capture of the same state.
STATES = ("bind", "posed", "textured", "vu_textured", "vu_posed", "vu_bind")
COMPARED_STATES = ("bind", "posed", "vu_posed", "vu_bind")
CPU_STATES = {"vu_textured": "textured", "vu_posed": "posed", "vu_bind": "bind"}
READY_STATES = ("posed", "textured", "vu_textured", "vu_posed", "vu_bind")
# After the VU states: the views a view weapon draws in, its depth hack off (the default pose).
NOHACK_STATE = "vu_nohack"
# Seams and depth ties aside, a capture matches its reference at 99.5 % or more.
MIN_MATCH = 99.5
MODELS_RE = re.compile(r"\[D3BFG\] MODELS scene=(\d+) entities=(\d+) surfaces=(\d+) skipped=(\d+) batches=(\d+) textured=(\d+) "
                       r"triangles=(\d+) vertices=(\d+) skinned=(\d+) skin_us=(\d+) pack_us=(\d+) packet_bytes=(\d+) peak_bytes=(\d+) "
                       r"dropped=(\d+) palette_qwords=(\d+) depth_hacks=(\d+) ambient_probed=(\d+) ambient_fallbacks=(\d+) game_entities=(\d+) game_skins=(\d+) translucent=(\d+) sprites=(\d+) clock=(\d+) animated=(\d+) anim_joints=(\d+) anim_us=(\d+) decode_us=(\d+) convert_us=(\d+) "
                       r"chain_us=(\d+) anim_cache_bytes=(\d+) vu0_joints=([01]) path=(cpu|vu) skipped_materials=(\S+)")
ADDED_RE = re.compile(r"\[D3BFG\] MODELS added (\S+) mesh=(\S+) joints=(\d+) surfaces=(\d+) handle=(\d+)")
POSED_RE = re.compile(r"\[D3BFG\] MODELS posed (\S+)")
BOUND_RE = re.compile(r"\[D3BFG\] MODELS bound (\S+)")
SKIN_RE = re.compile(r"\[D3BFG\] MODELS skin (\S+) surfaces=(\d+) batches=(\d+) bytes=(\d+)")
# The world's texture counters (cumulative since the load): fallbacks and stream failures.
TEXTURES_RE = re.compile(r"\[D3BFG\] WORLD textures enabled=1 .*? resident=(\d+) .*? fallbacks=(\d+) .*? stream_failures=(\d+) ")
MODELS_FIELDS = ("scene", "entities", "surfaces", "skipped", "batches", "textured", "triangles", "vertices", "skinned", "skin_us", "pack_us",
                 "packet_bytes", "peak_bytes", "dropped", "palette_qwords", "depth_hacks", "ambient_probed", "ambient_fallbacks", "game_entities",
                 "game_skins", "translucent", "sprites", "clock", "animated", "anim_joints", "anim_us", "decode_us",
                 "convert_us", "chain_us", "anim_cache_bytes", "vu0_joints")
PLAYING_RE = re.compile(r"\[D3BFG\] MODELS playing (\S+) (\S+) length=(\d+) cooked=([01])")
FLAGS_RE = re.compile(r"\[D3BFG\] MODELS (\S+) weapon_depth_hack=([01]) allow_view=(-?\d+) suppress_view=(-?\d+)")
VIEW_ID_RE = re.compile(r"\[D3BFG\] WORLD view_id=(-?\d+)")


def capture_name(view: str, state: str) -> str:
    return f"models-{view}-{state}.tga"


def scene_files(scene: dict) -> list[str]:
    """The generated files the scene's models, poses and playback read."""
    names = []
    for entity in scene["entities"]:
        names.append(model_reference.generated_mesh(entity["mesh"]))
        if "pose" in entity:
            names.append(model_reference.generated_anim(entity["pose"]["anim"]))
    for sequence in scene.get("playback", ()):
        for anim in sequence["anims"].values():
            name = model_reference.generated_anim(anim)
            if name not in names:
                names.append(name)
    return names


def playback_stops(scene: dict) -> list:
    """Each stop of each playback sequence: (sequence, its state name, the untextured views, the textured
    ones). A state's captures are models-<view>-<state>.tga, its textured ones <state>_textured."""
    return [(sequence, f"{sequence['name']}{stop}", sequence["views"], sequence.get("textured_views", []))
            for sequence in scene.get("playback", ()) for stop in range(1, sequence["stops"] + 1)]


def view_named(scene: dict, name: str) -> dict:
    return next(view for view in scene["views"] if view["name"] == name)


def state_views(scene: dict, state: str) -> list:
    """The views a state captures: every view, or those whose 'states' name it; for NOHACK_STATE, the
    views a view weapon draws in."""
    if state == NOHACK_STATE:
        return [view for view in scene["views"] if weapons_drawn(scene, view)]
    return [view for view in scene["views"] if state in view.get("states", STATES)]


def weapons(scene: dict) -> list:
    return [entity for entity in scene["entities"] if entity.get("weapon_depth_hack")]


def weapons_drawn(scene: dict, view: dict) -> int:
    """The view weapons a view's ID lets it draw (all in its frustum, as the scene places them)."""
    return sum(1 for entity in weapons(scene) if model_reference.drawn_in(entity, view.get("view_id", 0)))


def flag_commands(entity: dict) -> list[str]:
    """An entity's depth hack and view IDs, after it is placed."""
    commands = []
    if entity.get("weapon_depth_hack"):
        commands.append(f"ps2_models weapon {entity['name']} 1")
    if "allow_view" in entity or "suppress_view" in entity:
        commands.append(f"ps2_models viewids {entity['name']} {entity.get('allow_view', 0)} {entity.get('suppress_view', 0)}")
    return commands


def skin_file(mesh: str) -> str:
    """The cooked skin beside a mesh: models/x.md5mesh's is models/x.d3sk."""
    return str(Path(mesh).with_suffix(".d3sk"))


def stage_models(build: str, output: Path, standard: str, catalog: Path, data: Path, world: Path, skins: Path, anims: Path, scene: dict) -> Path:
    """A visible package on the retail containers with the graybox's materials and cooked world, the
    scene's meshes and animations as loose files (id's file system searches them after the
    containers), each mesh's cooked skin beside it, and each animation's cooked D3AN beside its generated
    file (make anim-cook-models), which the target reads in its place."""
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
    for mesh in sorted({entity["mesh"] for entity in scene["entities"]}):
        cooked = skins / skin_file(mesh)
        if not cooked.is_file():
            raise ValueError(f"missing {cooked}; run make skin-cook-models")
        target = package / "base" / skin_file(mesh)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(cooked, target)
    for name in scene_files(scene):
        if name.startswith("generated/anim/"):
            cooked = anims / cooked_anim(name)
            if not cooked.is_file():
                raise ValueError(f"missing {cooked}; run make anim-cook-models")
            shutil.copy2(cooked, package / "base" / cooked_anim(name))
    return package


def cooked_anim(generated: str) -> str:
    """The cooked D3AN beside a generated animation: generated/anim/x.bmd5anim's is generated/anim/x.d3an."""
    return str(Path(generated).with_suffix(".d3an"))


def place_commands(scene: dict) -> list[str]:
    commands = []
    for entity in scene["entities"]:
        attach = entity.get("attach")
        if attach:
            commands.append(f"ps2_models attach {entity['name']} {entity['mesh']} {attach['to']} {attach['joint']}")
        else:
            origin = " ".join(str(value) for value in entity["origin"])
            commands.append(f"ps2_models add {entity['name']} {entity['mesh']} {origin} {entity['yaw']}")
    for entity in scene["entities"]:
        commands += flag_commands(entity)
    return commands


def pose_commands(scene: dict) -> list[str]:
    return [f"ps2_models pose {entity['name']} {entity['pose']['anim']} {entity['pose']['time']}" for entity in scene["entities"] if "pose" in entity]


def bind_commands(scene: dict) -> list[str]:
    return [f"ps2_models bind {entity['name']}" for entity in scene["entities"] if "pose" in entity]


def view_commands(identity: str, view: dict, state: str) -> list[str]:
    # The capture runs two frames after the camera is set, and the status two frames after that.
    return [f"ps2_world viewid {view.get('view_id', 0)}", "ps2_world view " + " ".join(str(value) for value in view["camera"]), "wait 2", f'ps2_capture "{capture_name(view["name"], state)}"',
            "wait 2", "ps2_models status", f'echo "{run_world.barrier(identity, view["name"] + "-" + state)}"']


def markers(scene: dict) -> list[str]:
    names = ["begin", "loaded", "ingame"]
    for state in STATES:
        if state in READY_STATES:
            names.append(state + "-ready")
        names += [view["name"] + "-" + state for view in state_views(scene, state)]
    if state_views(scene, NOHACK_STATE):
        names += [NOHACK_STATE + "-ready"] + [view["name"] + "-" + NOHACK_STATE for view in state_views(scene, NOHACK_STATE)] + [NOHACK_STATE + "-done"]
    for sequence in scene.get("playback", ()):
        names.append(sequence["name"] + "-ready")
        for candidate, state, views, textured in playback_stops(scene):
            if candidate is sequence:
                names.append(state + "-ready")
                names += [f"{view}-{state}" for view in views] + [f"{view}-{state}_textured" for view in textured]
    return names + ["unloaded", "frontend"]


def driver(identity: str, scene: dict):
    """Yield each command batch with the condition, over the log, that ends its wait."""

    def until(name: str):
        return lambda log: run_world.echoed(log, run_world.barrier(identity, name))

    # The console starts open; closed, it slides away over real time before the first view. The
    # reference's states draw untextured.
    yield ([f'echo "{run_world.barrier(identity, "begin")}"', "ps2_consoleKey toggle", "wait 60", "r_znear 4", "ps2_cookedAnims 1",
            "ps2_world load maps/graybox",
            "ps2_world textures off", *place_commands(scene), f'echo "{run_world.barrier(identity, "loaded")}"'], until("loaded"))
    # Loading the world leaves the front end: two frames later the device draws in the preference.
    yield ["wait 2", f'echo "{run_world.barrier(identity, "ingame")}"'], until("ingame")
    for state in STATES:
        if state == "posed":
            yield [*pose_commands(scene), f'echo "{run_world.barrier(identity, "posed-ready")}"'], until("posed-ready")
        if state == "textured":
            # The textures stream into their EE copies on the loader thread; half a second lands them. The
            # streams follow what the view draws: the state's first view (the lineup, every model), whatever
            # the view before it left out.
            first = state_views(scene, state)[0]
            yield [f"ps2_world viewid {first.get('view_id', 0)}", "ps2_world view " + " ".join(str(value) for value in first["camera"]),
                   "ps2_world textures on", "wait 30", "ps2_world textures status", f'echo "{run_world.barrier(identity, "textured-ready")}"'], \
                until("textured-ready")
        if state == "vu_textured":
            yield ["ps2_models skin vu", f'echo "{run_world.barrier(identity, "vu_textured-ready")}"'], until("vu_textured-ready")
        if state == "vu_posed":
            # The textured views' fallbacks are counted before the textures go off.
            yield ["ps2_world textures status", "ps2_world textures off", f'echo "{run_world.barrier(identity, "vu_posed-ready")}"'], \
                until("vu_posed-ready")
        if state == "vu_bind":
            yield [*bind_commands(scene), f'echo "{run_world.barrier(identity, "vu_bind-ready")}"'], until("vu_bind-ready")
        for view in state_views(scene, state):
            yield view_commands(identity, view, state), until(view["name"] + "-" + state)
    # The weapon's views without its depth hack, then the hack back on.
    if state_views(scene, NOHACK_STATE):
        yield [*(f"ps2_models weapon {entity['name']} 0" for entity in weapons(scene)), f'echo "{run_world.barrier(identity, NOHACK_STATE + "-ready")}"'], \
            until(NOHACK_STATE + "-ready")
        for view in state_views(scene, NOHACK_STATE):
            yield view_commands(identity, view, NOHACK_STATE), until(view["name"] + "-" + NOHACK_STATE)
        yield [*(f"ps2_models weapon {entity['name']} 1" for entity in weapons(scene)), f'echo "{run_world.barrier(identity, NOHACK_STATE + "-done")}"'], \
            until(NOHACK_STATE + "-done")
    # Playback (the VU path, untextured): each sequence's anims on the scene clock, stopped for each stop's
    # captures, a textured view's with the textures on while the clock stands.
    for sequence in scene.get("playback", ()):
        plays = [f"ps2_models play {name} {anim}" for name, anim in sequence["anims"].items()]
        yield [*plays, "ps2_models clock 0", "ps2_models clock run", f'echo "{run_world.barrier(identity, sequence["name"] + "-ready")}"'], \
            until(sequence["name"] + "-ready")
        for candidate, state, views, textured in playback_stops(scene):
            if candidate is not sequence:
                continue
            yield ["ps2_world textures off", "ps2_models clock run", f"wait {sequence['frames']}", "ps2_models clock stop", "wait 1",
                   f'echo "{run_world.barrier(identity, state + "-ready")}"'], until(state + "-ready")
            for view in views:
                yield view_commands(identity, view_named(scene, view), state), until(f"{view}-{state}")
            for view in textured:
                yield ["ps2_world textures on", "wait 30", *view_commands(identity, view_named(scene, view), state + "_textured")], \
                    until(f"{view}-{state}_textured")
    yield ["ps2_world textures off", "ps2_models clear", "ps2_world unload", f'echo "{run_world.barrier(identity, "unloaded")}"'], until("unloaded")
    yield ["wait 2", f'echo "{run_world.barrier(identity, "frontend")}"', "quit"], lambda log: run_headless.SHUTDOWN_COMPLETE in log


def expected_flags(scene: dict) -> list:
    """The MODELS flag lines placing the scene logs: (name, weapon_depth_hack, allow_view, suppress_view)
    after each of its flag_commands."""
    lines = []
    for entity in scene["entities"]:
        weapon, allow, suppress = "0", "0", "0"
        for command in flag_commands(entity):
            words = command.split()
            if words[1] == "weapon":
                weapon = words[3]
            else:
                allow, suppress = words[3], words[4]
            lines.append((entity["name"], weapon, allow, suppress))
    return lines


def classify(log: str, identity: str, scene: dict) -> tuple[bool, str, dict]:
    """The models placed and posed, every view captured with its MODELS line: models drawn, no batch
    dropped, the view weapons it drew through their depth hack counted, and the surfaces left out the
    scene's skipped_materials."""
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
    flags = FLAGS_RE.findall(log[positions[0]:positions[1]])
    if flags != expected_flags(scene):
        return False, f"the scene set depth hacks and view IDs {flags}", {}
    # The weapon's views without the hack, then the hack back on.
    for marker, value in ((NOHACK_STATE + "-ready", "0"), (NOHACK_STATE + "-done", "1")):
        if marker in names:
            switched = FLAGS_RE.findall(log[positions[names.index(marker) - 1]:positions[names.index(marker)]])
            if [(entry[0], entry[1]) for entry in switched] != [(entity["name"], value) for entity in weapons(scene)]:
                return False, f"{marker}: the scene set depth hacks {switched}", {}
    posed = POSED_RE.findall(log[positions[names.index("posed-ready") - 1]:positions[names.index("posed-ready")]])
    if posed != [entity["name"] for entity in scene["entities"] if "pose" in entity]:
        return False, f"the scene posed {posed}", {}
    bound = BOUND_RE.findall(log[positions[names.index("vu_bind-ready") - 1]:positions[names.index("vu_bind-ready")]])
    if bound != [entity["name"] for entity in scene["entities"] if "pose" in entity]:
        return False, f"the scene bound {bound}", {}
    # Each mesh's skin loaded once, at its first add.
    skins = SKIN_RE.findall(log[positions[0]:positions[1]])
    meshes = sorted({skin_file(entity["mesh"]) for entity in scene["entities"]})
    if sorted(entry[0] for entry in skins) != meshes:
        return False, f"the scene loaded skins {[entry[0] for entry in skins]}", {}
    # Each sequence's anims start playing at its start.
    playing = {state: sequence for sequence, state, _, _ in playback_stops(scene)}
    for sequence in scene.get("playback", ()):
        ready = names.index(sequence["name"] + "-ready")
        started = PLAYING_RE.findall(log[positions[ready - 1]:positions[ready]])
        if [(entry[0], entry[1]) for entry in started] != list(sequence["anims"].items()):
            return False, f"{sequence['name']}: the scene played {started}", {}
        if any(entry[3] != "1" for entry in started):
            return False, f"{sequence['name']}: an animation played from id's floats, not its cooked D3AN", {}
    expected_skips = {name.lower() for name in scene.get("skipped_materials", ())}
    skips = set()
    details = {"models": {entry[0]: {"joints": int(entry[2]), "surfaces": int(entry[3])} for entry in added}, "views": {}}
    for index, name in enumerate(names):
        if name in ("begin", "loaded", "ingame", "unloaded", "frontend") or name.endswith("-ready") or name.endswith("-done"):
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
        # The graybox has no probes and no game: every entity takes 1.0 and none is the game's.
        if line["ambient_probed"] != 0 or line["ambient_fallbacks"] != 0 or line["game_entities"] != 0 or line["game_skins"] != 0:
            return False, f"{name}: the scene took probe light or game entities: {line}", {}
        # The view's ID, and the view weapons it let draw through their depth hack.
        scene_view = view_named(scene, view)
        view_ids = VIEW_ID_RE.findall(span)
        if not view_ids or int(view_ids[-1]) != scene_view.get("view_id", 0):
            return False, f"{name}: drew as view ID {view_ids}", {}
        hacks = 0 if state == NOHACK_STATE else weapons_drawn(scene, scene_view)
        if line["depth_hacks"] != hacks:
            return False, f"{name}: {line['depth_hacks']} entities drew with a depth hack, expected {hacks}", {}
        # Untextured states draw no texture; the textured ones draw every batch of a textured material.
        if (line["textured"] != 0) != state.endswith("textured"):
            return False, f"{name}: {line['textured']} batches drew textured", {}
        # The VU path writes palettes and no packet; the CPU path packets and no palette. Playback draws
        # through the VU path with every entity its sequence names animated.
        path = lines[0][len(MODELS_FIELDS)]
        sequence = playing.get(state.removesuffix("_textured"))
        vu = state in CPU_STATES or state == NOHACK_STATE or sequence is not None
        if (line["animated"] != 0) != (sequence is not None) or (sequence is not None and line["animated"] != len(sequence["anims"])):
            return False, f"{name}: {line['animated']} entities animated", {}
        if path != ("vu" if vu else "cpu") or (line["palette_qwords"] != 0) != vu or (line["packet_bytes"] != 0) == vu:
            return False, f"{name}: drew through path {path} with {line['palette_qwords']} palette qwords and {line['packet_bytes']} packet bytes", {}
        if state in CPU_STATES and line["triangles"] != details["views"][f"{view}-{CPU_STATES[state]}"]["triangles"]:
            return False, f"{name}: drew {line['triangles']} triangles, the CPU path {details['views'][view + '-' + CPU_STATES[state]]['triangles']}", {}
        found = set() if lines[0][-1] == "-" else {material.lower() for material in lines[0][-1].split(",")}
        if not found <= expected_skips:
            return False, f"{name}: left out {sorted(found - expected_skips)}, which the reference draws", {}
        skips |= found
        details["views"][name] = {**line, "bits": int(captures[0][4])}
    # A stop's captures share the clock it stopped at, past the sequence's start.
    for _, state, views, textured in playback_stops(scene):
        clocks = {details["views"][f"{view}-{state}"]["clock"] for view in views} | \
                 {details["views"][f"{view}-{state}_textured"]["clock"] for view in textured}
        if len(clocks) != 1 or 0 in clocks:
            return False, f"{state}: captured at clocks {sorted(clocks)}", {}
    if skips != expected_skips:
        return False, f"the scene left out {sorted(skips)}; the reference leaves out {sorted(expected_skips)}", {}
    # The textured views drew every textured batch with its texture: no fallback after the copies landed.
    ready = TEXTURES_RE.findall(log[positions[names.index("textured-ready") - 1]:positions[names.index("textured-ready")]])
    after = TEXTURES_RE.findall(log[positions[names.index("vu_posed-ready") - 1]:positions[names.index("vu_posed-ready")]])
    if len(ready) != 1 or len(after) != 1 or after[0][1] != ready[0][1] or int(after[0][2]) != 0 or int(after[0][0]) == 0:
        return False, f"the textured views fell back to untextured or streamed nothing ({ready} then {after})", {}
    details["textures"] = {"resident": int(after[0][0]), "fallbacks_before_views": int(ready[0][1])}
    return True, "every view of the scene drew its models", details


def compare_captures(capture: Path, expected: Path, bits: int, images: Path) -> float:
    """The share (percent) of 'capture''s pixels within the profile's tolerance of 'expected''s, with
    diff-<capture>-cpu.png beside the references (mismatches in magenta)."""
    width, height, pixels = renderer_capture.read_tga(capture)
    other_width, other_height, other = renderer_capture.read_tga(expected)
    if (width, height) != (other_width, other_height):
        raise ValueError(f"{capture} is {width}x{height}, {expected} {other_width}x{other_height}")
    slack = renderer_capture.tolerance(bits)
    mismatches = 0
    difference = []
    for y in range(height):
        row = []
        for x in range(width):
            offset = (y * width + x) * 3
            actual = tuple(pixels[offset:offset + 3])
            if max(abs(a - e) for a, e in zip(actual, other[offset:offset + 3])) > slack:
                mismatches += 1
                row.append((255, 0, 255))
            else:
                row.append(tuple(c // 3 for c in actual))
        difference.append(row)
    model_reference.world_reference.write_png(images / f"diff-{capture.stem}-cpu.png", difference)
    return 100.0 * (1.0 - mismatches / (width * height))


def write_strip(output: Path, view: str, states: list, images: Path) -> None:
    """The textured captures of a view through a sequence's stops at half size, side by side:
    references/strip-<view>-<sequence>.png, the visual record of the playback."""
    frames = []
    for state in states:
        width, height, pixels = renderer_capture.read_tga(output / capture_name(view, state + "_textured"))
        frames.append([[tuple(pixels[((2 * y) * width + 2 * x) * 3:((2 * y) * width + 2 * x) * 3 + 3]) for x in range(width // 2)]
                       for y in range(height // 2)])
    rows = [sum((frame[y] for frame in frames), []) for y in range(len(frames[0]))]
    model_reference.world_reference.write_png(images / f"strip-{view}-{states[0].rstrip('0123456789')}.png", rows)


def compare_view(output: Path, scene: dict, stage: list, entities: dict, view: dict, state: str, details: dict, images: Path,
                 depth_hack: bool = True) -> float:
    """The share (percent) of a view's capture in 'state' that matches the reference: the stage, then the
    entities' triangles (model_reference.entity_triangles) the view's ID draws, its view weapons through
    their depth hack unless 'depth_hack' is off."""
    name = f"{view['name']}-{state}"
    models, weapon_from = model_reference.view_triangles(scene, entities, view.get("view_id", 0), depth_hack)
    camera = (tuple(view["camera"][:3]), tuple(view["camera"][3:]))
    return model_reference.world_reference.compare_image(output / capture_name(view["name"], state), stage + models, camera,
                                                         details["views"][name]["bits"], (0, 0, 0), images, name,
                                                         weapon_from=None if weapon_from is None else len(stage) + weapon_from)


def verify_captures(output: Path, scene: dict, data: Path, details: dict) -> dict:
    """Every untextured capture against model_reference.py's rasterization of its view and state, written
    beside it as references/ref-<view>-<state>-WxH.png and diff-<capture>.png (mismatches in magenta), and
    every VU path capture against the CPU path's of the same view and state. Each playback stop's untextured
    captures are held to the reference at the clock the stop logged, with each anim at it. The no-hack
    captures are held to the default pose with the view weapons drawn as any model."""
    images = output / "references"
    images.mkdir(exist_ok=True)
    stage = model_reference.stage_triangles()
    results = {}

    def check(view: dict, state: str, entities: dict, depth_hack: bool = True, clock: int | None = None) -> None:
        name = f"{view['name']}-{state}"
        share = compare_view(output, scene, stage, entities, view, state, details, images, depth_hack)
        results[name] = {"match_percent": round(share, 2), "minimum_percent": MIN_MATCH, **({"clock": clock} if clock is not None else {})}
        print(f"{name}{f' at {clock} ms' if clock is not None else ''}: {share:.2f}% within {renderer_capture.tolerance(details['views'][name]['bits'])}",
              flush=True)
        if share < MIN_MATCH:
            raise ValueError(f"{capture_name(view['name'], state)}: {share:.2f}% matches its reference; expected at least {MIN_MATCH}%")

    for state in COMPARED_STATES:
        entities = model_reference.entity_triangles(scene, data, state.endswith("posed"))
        for view in state_views(scene, state):
            check(view, state, entities)
    if state_views(scene, NOHACK_STATE):
        entities = model_reference.entity_triangles(scene, data, False)
        for view in state_views(scene, NOHACK_STATE):
            check(view, NOHACK_STATE, entities, depth_hack=False)
    for sequence, state, views, textured in playback_stops(scene):
        clock = details["views"][f"{views[0]}-{state}"]["clock"]
        entities = model_reference.entity_triangles(scene, data, False, sequence["anims"], clock)
        for view_name in views:
            check(view_named(scene, view_name), state, entities, clock=clock)
    for sequence in scene.get("playback", ()):
        for view_name in sequence.get("textured_views", []):
            write_strip(output, view_name, [state for candidate, state, _, _ in playback_stops(scene) if candidate is sequence], images)
    for state, cpu in CPU_STATES.items():
        for view in state_views(scene, state):
            name = f"{view['name']}-{state}"
            bits = details["views"][name]["bits"]
            share = compare_captures(output / capture_name(view["name"], state), output / capture_name(view["name"], cpu), bits, images)
            results[name + "-cpu"] = {"match_percent": round(share, 2), "minimum_percent": MIN_MATCH}
            print(f"{name} against {cpu}: {share:.2f}% within {renderer_capture.tolerance(bits)}", flush=True)
            if share < MIN_MATCH:
                raise ValueError(f"{capture_name(view['name'], state)}: {share:.2f}% matches the CPU path's capture; expected at least {MIN_MATCH}%")
    return results


def run(args: argparse.Namespace, standard: str, version: str) -> bool:
    if not args.world.is_file():
        raise ValueError(f"missing cooked world {args.world}; run make world-cook-models")
    if not args.build.startswith("debug"):
        raise ValueError("ps2_models exists in debug builds only")
    scene = model_reference.load_scene(args.scene)
    found = {}

    def check(log: str, identity: str) -> tuple:
        passed, reason, details = classify(log, identity, scene)
        found.update(details)
        return passed, reason, details

    return run_world.run_session(args, standard, version, "models",
                                 lambda output: stage_models(args.build, output, standard, args.catalog, args.data, args.world, args.skins, args.anims, scene),
                                 lambda identity: driver(identity, scene), check,
                                 lambda output: verify_captures(output, scene, args.data, found), args.world)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", choices=("debug", "debug-scalarjoints"), default="debug",
                        help="debug-scalarjoints: make VU0_JOINTS=0's build, id's scalar joint arithmetic for an A/B")
    parser.add_argument("--catalog", type=Path, default=REPO_ROOT / "build/ui-retail",
                        help="the cooked retail UI (make ui-cook) the visible console draws its charset from")
    parser.add_argument("--world", type=Path, default=REPO_ROOT / "build/world-models/graybox.d3wd",
                        help="the graybox cooked with the scene's materials (make world-cook-models)")
    parser.add_argument("--skins", type=Path, default=REPO_ROOT / "build/skins", help="the scene's cooked skins (make skin-cook-models)")
    parser.add_argument("--anims", type=Path, default=REPO_ROOT / "build/anims", help="the scene's cooked animations (make anim-cook-models)")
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
