#!/usr/bin/env python3
# ================================================================================================
# File: test_models_retail_runner.py
# Brief: Pin run_models_retail.py's commands and its log checks: the scene's placement and poses, the
# session's barriers, the MODELS lines' dropped batches and left-out surfaces, and the VU path's states:
# its skins, palettes, the triangles the CPU path drew.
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
LOAD = "[D3BFG] world maps/graybox.d3wd: areas=2 surfaces=18 batches=30 portals=1 nodes=11 packets=1\n"


def models_line(dropped: int = 0, skipped: str = "flash", textured: int = 0, vu: bool = False, triangles: int = 99, packet_bytes: int | None = None,
                clock: int = 0, animated: int = 0) -> str:
    packets = (0 if vu else 5000) if packet_bytes is None else packet_bytes
    palette = 270 if vu else 0
    return (f"[D3BFG] MODELS scene=2 entities=2 surfaces=3 skipped=1 batches=9 textured={textured} triangles={triangles} vertices=120 skinned=110 "
            f"skin_us=500 pack_us=300 packet_bytes={packets} peak_bytes=5000 dropped={dropped} palette_qwords={palette} clock={clock} "
            f"animated={animated} anim_joints={60 * animated} anim_us={150 * animated} decode_us={90 * animated} convert_us={30 * animated} "
            f"chain_us={30 * animated} anim_cache_bytes=40000 vu0_joints=1 path={'vu' if vu else 'cpu'} skipped_materials={skipped}\n")


def textures_line(fallbacks: int) -> str:
    return (f"[D3BFG] WORLD textures enabled=1 arena=1327104 resident=8 resident_bytes=290560 uploads=8 evictions=0 fallbacks={fallbacks} "
            f"lightmaps=1 pages=0 unlit=0 passes=0 stream_loads=8 stream_failures=0 stream_misses=9\n")


def session_log(dropped: int = 0, skipped: str = "flash", textured: int = 7, late_fallbacks: int = 0, vu_triangles: int = 99,
                vu_packet_bytes: int = 0, skins: tuple = ("models/body.d3sk", "models/head.d3sk"), scene: dict | None = None,
                view_clock_skew: bool = False, animated: int | None = None, uncooked: bool = False) -> str:
    scene = SCENE if scene is None else scene

    def echo(name: str) -> str:
        return f"{IDENTITY}_{name} \n"

    log = LOAD + echo("begin")
    log += "[D3BFG] MODELS added body mesh=models/body.md5mesh joints=2 surfaces=2 handle=1\n"
    log += "[D3BFG] MODELS added head mesh=models/head.md5mesh joints=1 surfaces=1 handle=2\n"
    for skin in skins:
        log += f"[D3BFG] MODELS skin {skin} surfaces=1 batches=2 bytes=4096\n"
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
        log += f"[D3BFG] CONSOLE capture=models-near-{state}.tga frame=10 presents=10 redraws=0 bits=32\n"
        log += models_line(dropped, skipped, textured if state.endswith("textured") else 0, vu, vu_triangles if vu else 99,
                           vu_packet_bytes if vu else None) + echo(f"near-{state}")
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
                log += f"[D3BFG] CONSOLE capture=models-{view}-{state}{suffix}.tga frame=10 presents=10 redraws=0 bits=32\n"
                log += models_line(dropped, skipped, textured if suffix else 0, True, clock=stop_clock,
                                   animated=animated if animated is not None else len(sequence["anims"])) + echo(f"{view}-{state}{suffix}")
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

    def test_left_out_surfaces_must_be_the_scenes(self):
        self.assertFalse(runner.classify(session_log(skipped="flash,body_skin"), IDENTITY, SCENE)[0])
        self.assertFalse(runner.classify(session_log(skipped="-"), IDENTITY, SCENE)[0])


if __name__ == "__main__":
    unittest.main()
