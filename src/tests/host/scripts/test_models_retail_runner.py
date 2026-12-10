#!/usr/bin/env python3
# ================================================================================================
# File: test_models_retail_runner.py
# Brief: Pin run_models_retail.py's commands and its log checks: the scene's placement and poses, the
# session's barriers, and the MODELS lines' dropped batches and left-out surfaces.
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
LOAD = "[D3BFG] world maps/graybox.d3wd: areas=2 surfaces=18 batches=30 portals=1 nodes=11 packets=1\n"


def models_line(dropped: int = 0, skipped: str = "flash", textured: int = 0) -> str:
    return (f"[D3BFG] MODELS scene=2 entities=2 surfaces=3 skipped=1 batches=9 textured={textured} triangles=99 vertices=120 skinned=110 "
            f"skin_us=500 pack_us=300 packet_bytes=5000 peak_bytes=5000 dropped={dropped} skipped_materials={skipped}\n")


def textures_line(fallbacks: int) -> str:
    return (f"[D3BFG] WORLD textures enabled=1 arena=1327104 resident=8 resident_bytes=290560 uploads=8 evictions=0 fallbacks={fallbacks} "
            f"lightmaps=1 pages=0 unlit=0 passes=0 stream_loads=8 stream_failures=0 stream_misses=9\n")


def session_log(dropped: int = 0, skipped: str = "flash", textured: int = 7, late_fallbacks: int = 0) -> str:
    def echo(name: str) -> str:
        return f"{IDENTITY}_{name} \n"

    log = LOAD + echo("begin")
    log += "[D3BFG] MODELS added body mesh=models/body.md5mesh joints=2 surfaces=2 handle=1\n"
    log += "[D3BFG] MODELS added head mesh=models/head.md5mesh joints=1 surfaces=1 handle=2\n"
    log += echo("loaded") + echo("ingame")
    for state in runner.STATES:
        if state == "posed":
            log += "[D3BFG] MODELS posed body\n"
        if state == "textured":
            log += textures_line(200)
        if state != "bind":
            log += echo(f"{state}-ready")
        log += f"[D3BFG] CONSOLE capture=models-near-{state}.tga frame=10 presents=10 redraws=0 bits=32\n"
        log += models_line(dropped, skipped, textured if state == "textured" else 0) + echo(f"near-{state}")
    return log + textures_line(200 + late_fallbacks) + echo("unloaded") + echo("frontend") + run_headless.SHUTDOWN_COMPLETE + "\n"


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

    def test_left_out_surfaces_must_be_the_scenes(self):
        self.assertFalse(runner.classify(session_log(skipped="flash,body_skin"), IDENTITY, SCENE)[0])
        self.assertFalse(runner.classify(session_log(skipped="-"), IDENTITY, SCENE)[0])


if __name__ == "__main__":
    unittest.main()
