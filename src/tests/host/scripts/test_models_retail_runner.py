#!/usr/bin/env python3
# ================================================================================================
# File: test_models_retail_runner.py
# Brief: Pin run_models_retail.py's commands and its log checks: the scene's placement and poses, the
# session's barriers, the MODELS lines' dropped batches and left-out surfaces, and the VU path's states:
# its skins, palettes, the triangles the CPU path drew; a view weapon's depth hack and the view IDs.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools/scripts"))
import run_models_retail as runner
import run_headless

IDENTITY = "20261210T000000Z_models_test"
SCENE = {
    "version": 1,
    "skipped_materials": ["flash"],
    "containers": ["_common.resources"],
    "entities": [
        {"name": "body", "mesh": "models/body.md5mesh", "origin": [1, 2, 3], "yaw": 180, "pose": {"anim": "models/walk.md5anim", "time": 250}},
        {"name": "head", "mesh": "models/head.md5mesh", "attach": {"to": "body", "joint": "Shoulders"}},
    ],
    "views": [{"name": "near", "camera": [0, 0, 0, 1, 0, 0]}],
}
PLAYBACK_SCENE = {**SCENE, "playback": [{"name": "walk", "anims": {"body": "models/idle.md5anim", "head": "models/talk.md5anim"}, "stops": 2,
                                          "frames": 15, "views": ["near"], "textured_views": ["near"]}]}
WEAPON_SCENE = {
    **SCENE,
    "entities": [
        {**SCENE["entities"][0], "suppress_view": 1},
        {"name": "gun", "mesh": "models/gun.md5mesh", "origin": [5, 0, 0], "yaw": 0, "weapon_depth_hack": True, "allow_view": 1},
    ],
    "views": [{"name": "near", "camera": [0, 0, 0, 1, 0, 0]}, {"name": "eye", "camera": [5, 0, 0, 6, 0, 0], "view_id": 1, "states": ["posed", "vu_posed"]}],
}
LOAD = "[D3BFG] world maps/graybox.d3wd: areas=2 surfaces=18 batches=30 portals=1 nodes=11 packets=1\n"


def models_line(dropped: int = 0, skipped: str = "flash", textured: int = 0, vu: bool = False, triangles: int = 99, packet_bytes: int | None = None,
                clock: int = 0, animated: int = 0, depth_hacks: int = 0) -> str:
    packets = (0 if vu else 5000) if packet_bytes is None else packet_bytes
    palette = 270 if vu else 0
    return (f"[D3BFG] MODELS scene=2 entities=2 surfaces=3 skipped=1 batches=9 textured={textured} triangles={triangles} vertices=120 skinned=110 "
            f"skin_us=500 pack_us=300 packet_bytes={packets} peak_bytes=5000 dropped={dropped} palette_qwords={palette} depth_hacks={depth_hacks} "
            f"ambient_probed=0 ambient_fallbacks=0 game_entities=0 game_skins=0 translucent=0 sprites=0 clock={clock} "
            f"animated={animated} anim_joints={60 * animated} anim_us={150 * animated} decode_us={90 * animated} convert_us={30 * animated} "
            f"chain_us={30 * animated} anim_cache_bytes=40000 vu0_joints=1 path={'vu' if vu else 'cpu'} skipped_materials={skipped}\n")


def textures_line(fallbacks: int) -> str:
    return (f"[D3BFG] WORLD textures enabled=1 arena=1327104 resident=8 resident_bytes=290560 uploads=8 evictions=0 fallbacks={fallbacks} "
            f"lightmaps=1 pages=0 unlit=0 passes=0 stream_loads=8 stream_failures=0 stream_misses=9\n")


def flags_line(name: str, weapon: str, allow: str, suppress: str) -> str:
    return f"[D3BFG] MODELS {name} weapon_depth_hack={weapon} allow_view={allow} suppress_view={suppress}\n"


def session_log(dropped: int = 0, skipped: str = "flash", textured: int = 7, late_fallbacks: int = 0, vu_triangles: int = 99,
                vu_packet_bytes: int = 0, skins: tuple | None = None, scene: dict | None = None,
                view_clock_skew: bool = False, animated: int | None = None, uncooked: bool = False, hack_skew: int = 0,
                view_id_skew: int = 0, flags: list | None = None) -> str:
    scene = SCENE if scene is None else scene
    skins = tuple(sorted({runner.skin_file(entity["mesh"]) for entity in scene["entities"]})) if skins is None else skins

    def echo(name: str) -> str:
        return f"{IDENTITY}_{name} \n"

    def capture(view: dict, state: str, line: str) -> str:
        # Each view sets its ID, and its MODELS line counts the view weapons it drew.
        return (f"[D3BFG] WORLD view_id={view.get('view_id', 0) + view_id_skew}\n"
                f"[D3BFG] CONSOLE capture=models-{view['name']}-{state}.tga frame=10 presents=10 redraws=0 bits=32\n" + line)

    def hacks(view: dict, state: str) -> int:
        return (0 if state == runner.NOHACK_STATE else runner.weapons_drawn(scene, view)) + hack_skew

    log = LOAD + echo("begin")
    for handle, entity in enumerate(scene["entities"], 1):
        log += f"[D3BFG] MODELS added {entity['name']} mesh={entity['mesh']} joints=2 surfaces=2 handle={handle}\n"
    for skin in skins:
        log += f"[D3BFG] MODELS skin {skin} surfaces=1 batches=2 bytes=4096\n"
    for line in runner.expected_flags(scene) if flags is None else flags:
        log += flags_line(*line)
    log += echo("loaded") + echo("ingame")
    for state in runner.STATES:
        vu = state.startswith("vu_")
        if state == "posed":
            log += "[D3BFG] MODELS posed body\n"
        if state == "textured":
            log += textures_line(200)
        if state == "vu_textured":
            log += "[D3BFG] MODELS skinning vu\n"
        if state == "vu_posed":
            log += textures_line(200 + late_fallbacks)
        if state == "vu_bind":
            log += "[D3BFG] MODELS bound body\n"
        if state != "bind":
            log += echo(f"{state}-ready")
        for view in runner.state_views(scene, state):
            log += capture(view, state, models_line(dropped, skipped, textured if state.endswith("textured") else 0, vu, vu_triangles if vu else 99,
                                                    vu_packet_bytes if vu else None, depth_hacks=hacks(view, state))) + echo(f"{view['name']}-{state}")
    nohack = runner.state_views(scene, runner.NOHACK_STATE)
    if nohack:
        log += "".join(flags_line(entity["name"], "0", "1", "0") for entity in runner.weapons(scene)) + echo(runner.NOHACK_STATE + "-ready")
        for view in nohack:
            log += capture(view, runner.NOHACK_STATE, models_line(dropped, skipped, 0, True, vu_triangles, vu_packet_bytes,
                                                                   depth_hacks=hacks(view, runner.NOHACK_STATE)))
            log += echo(f"{view['name']}-{runner.NOHACK_STATE}")
        log += "".join(flags_line(entity["name"], "1", "1", "0") for entity in runner.weapons(scene)) + echo(runner.NOHACK_STATE + "-done")
    for sequence in scene.get("playback", ()):
        for name, anim in sequence["anims"].items():
            log += f"[D3BFG] MODELS playing {name} {anim} length=1500 cooked={0 if uncooked else 1}\n"
        log += echo(sequence["name"] + "-ready")
        for candidate, state, views, textured_views in runner.playback_stops(scene):
            if candidate is not sequence:
                continue
            log += echo(state + "-ready")
            clock = 240 * int(state[-1])
            for view, suffix in [(view, "") for view in views] + [(view, "_textured") for view in textured_views]:
                stop_clock = clock + (16 if view_clock_skew and suffix else 0)
                line = models_line(dropped, skipped, textured if suffix else 0, True, clock=stop_clock,
                                   animated=animated if animated is not None else len(sequence["anims"]),
                                   depth_hacks=hacks(runner.view_named(scene, view), state))
                log += capture(runner.view_named(scene, view), state + suffix, line) + echo(f"{view}-{state}{suffix}")
    return log + echo("unloaded") + echo("frontend") + run_headless.SHUTDOWN_COMPLETE + "\n"


class ModelsRunnerTests(unittest.TestCase):
    def test_commands_place_attach_and_pose(self):
        self.assertEqual(runner.place_commands(SCENE), ["ps2_models add body models/body.md5mesh 1 2 3 180",
                                                        "ps2_models attach head models/head.md5mesh body Shoulders"])
        self.assertEqual(runner.pose_commands(SCENE), ["ps2_models pose body models/walk.md5anim 250"])
        self.assertEqual(runner.scene_files(SCENE), ["generated/rendermodels/models/body.bmd5mesh", "generated/anim/models/walk.bmd5anim",
                                                     "generated/rendermodels/models/head.bmd5mesh"])

    def test_a_complete_session_passes(self):
        passed, reason, details = runner.classify(session_log(), IDENTITY, SCENE)
        self.assertTrue(passed, reason)
        self.assertEqual(details["views"]["near-posed"]["bits"], 32)

    def test_a_dropped_batch_fails(self):
        passed, reason, _ = runner.classify(session_log(dropped=1), IDENTITY, SCENE)
        self.assertFalse(passed)
        self.assertIn("near-bind", reason)

    def test_the_textured_state_draws_textures_and_only_it(self):
        self.assertFalse(runner.classify(session_log(textured=0), IDENTITY, SCENE)[0])
        self.assertFalse(runner.classify(session_log(late_fallbacks=3), IDENTITY, SCENE)[0])
        self.assertEqual(runner.classify(session_log(), IDENTITY, SCENE)[2]["views"]["near-textured"]["skin_us"], 500)

    def test_the_vu_path_draws_the_cpu_paths_triangles_from_palettes(self):
        details = runner.classify(session_log(), IDENTITY, SCENE)[2]
        self.assertEqual(details["views"]["near-vu_posed"]["palette_qwords"], 270)
        self.assertFalse(runner.classify(session_log(vu_triangles=98), IDENTITY, SCENE)[0])
        self.assertFalse(runner.classify(session_log(vu_packet_bytes=16), IDENTITY, SCENE)[0])

    def test_every_mesh_loads_its_skin(self):
        self.assertEqual(runner.skin_file("models/md5/chars/marine.md5mesh"), "models/md5/chars/marine.d3sk")
        self.assertFalse(runner.classify(session_log(skins=("models/body.d3sk",)), IDENTITY, SCENE)[0])

    def test_playback_stops_hold_one_clock_and_animate_their_entities(self):
        self.assertEqual(runner.playback_stops(PLAYBACK_SCENE)[1][1], "walk2")
        self.assertIn("generated/anim/models/idle.bmd5anim", runner.scene_files(PLAYBACK_SCENE))
        passed, reason, details = runner.classify(session_log(scene=PLAYBACK_SCENE), IDENTITY, PLAYBACK_SCENE)
        self.assertTrue(passed, reason)
        self.assertEqual(details["views"]["near-walk2"]["clock"], 480)
        self.assertFalse(runner.classify(session_log(scene=PLAYBACK_SCENE, view_clock_skew=True), IDENTITY, PLAYBACK_SCENE)[0])
        self.assertFalse(runner.classify(session_log(scene=PLAYBACK_SCENE, animated=1), IDENTITY, PLAYBACK_SCENE)[0])
        self.assertFalse(runner.classify(session_log(scene=PLAYBACK_SCENE, uncooked=True), IDENTITY, PLAYBACK_SCENE)[0])
        self.assertEqual(runner.cooked_anim("generated/anim/models/idle.bmd5anim"), "generated/anim/models/idle.d3an")
        commands = [command for batch, _ in runner.driver(IDENTITY, PLAYBACK_SCENE) for command in batch]
        self.assertIn("ps2_models play body models/idle.md5anim", commands)
        self.assertIn("ps2_models clock stop", commands)

    def test_a_view_weapon_draws_through_its_depth_hack_in_its_view_alone(self):
        commands = runner.place_commands(WEAPON_SCENE)
        self.assertEqual(commands[-3:], ["ps2_models viewids body 0 1", "ps2_models weapon gun 1", "ps2_models viewids gun 1 0"])
        self.assertEqual([view["name"] for view in runner.state_views(WEAPON_SCENE, "bind")], ["near"])
        self.assertEqual([view["name"] for view in runner.state_views(WEAPON_SCENE, "vu_posed")], ["near", "eye"])
        self.assertEqual([view["name"] for view in runner.state_views(WEAPON_SCENE, runner.NOHACK_STATE)], ["eye"])
        self.assertEqual(runner.state_views(SCENE, runner.NOHACK_STATE), [])
        passed, reason, details = runner.classify(session_log(scene=WEAPON_SCENE), IDENTITY, WEAPON_SCENE)
        self.assertTrue(passed, reason)
        self.assertEqual(details["views"]["eye-posed"]["depth_hacks"], 1)
        self.assertEqual(details["views"]["eye-vu_nohack"]["depth_hacks"], 0)
        driven = [command for batch, _ in runner.driver(IDENTITY, WEAPON_SCENE) for command in batch]
        self.assertIn("ps2_world viewid 1", driven)
        self.assertIn("ps2_models weapon gun 0", driven)
        # A view drawing a weapon it should not, as the wrong view ID, or without the flags set fails.
        self.assertFalse(runner.classify(session_log(scene=WEAPON_SCENE, hack_skew=1), IDENTITY, WEAPON_SCENE)[0])
        self.assertFalse(runner.classify(session_log(scene=WEAPON_SCENE, view_id_skew=1), IDENTITY, WEAPON_SCENE)[0])
        self.assertFalse(runner.classify(session_log(scene=WEAPON_SCENE, flags=[]), IDENTITY, WEAPON_SCENE)[0])

    def test_left_out_surfaces_must_be_the_scenes(self):
        self.assertFalse(runner.classify(session_log(skipped="flash,body_skin"), IDENTITY, SCENE)[0])
        self.assertFalse(runner.classify(session_log(skipped="-"), IDENTITY, SCENE)[0])


if __name__ == "__main__":
    unittest.main()
