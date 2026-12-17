#!/usr/bin/env python3
# ================================================================================================
# File: test_map_characters_runner.py
# Brief: Reject false walks past mars_city1's characters: a stop the walk never reached, a stop without
# its two poses or its MODELS line, a character no model drew textured at, and stops chosen through
# walls, and a wound that did not draw or is not red; accept a walk where some characters hold still.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools/scripts"))
import run_map_characters as runner
import run_world
from test_renderer_capture import tga

IDENTITY = "run"
MEMORY = "Memory baseline=0/0/0 final=0/0/0 peak=1/1 arena=1\n"


def place(name: str, x: float, y: float, cls: str = "idAI", hidden: int = 0, pose: str = "00000001", hands: str = "-",
          model: str = "models/md5/chars/suit.md5mesh") -> str:
    return (f"[D3BFG] MODELPLACE entity={name} class={cls} model={model} hidden={hidden} "
            f"bounds={x - 16:.1f},{y - 16:.1f},100.0,{x + 16:.1f},{y + 16:.1f},172.0 yaw=0.0 anims=-,stand,stand,-,- pose={pose} "
            f"hands={hands} time=4000\n")


def models(game: int = 1, textured: int = 10, dropped: int = 0, sprites: int = 0, overlays: int = 0, left_out: int = 0, blobs: int = 1,
           planar: int = 0, light: int = 0) -> str:
    values = {field: 0 for field in runner.MODELS_FIELDS}
    values.update({"game_entities": game, "textured": textured, "batches": textured, "dropped": dropped, "sprites": sprites})
    return ("[D3BFG] MODELS " + " ".join(f"{field}={values[field]}" for field in runner.MODELS_FIELDS) + " path=vu skipped_materials=- "
            f"decals=0 decal_batches=0 decal_vertices=0 decals_left_out=0 overlays={overlays} overlay_batches={3 * overlays} "
            f"overlays_left_out={left_out} overlay_builds=0 overlay_create_us=0 overlay_build_us=0 blobs={blobs} blobs_left_out=0 planar_shadows={planar} light_shadows={light}\n")


def traces(count: int, blocked: int = 0) -> str:
    return "".join(f"[D3BFG] WORLD trace hit={1 if index < blocked else 0} fraction={0.5 if index < blocked else 1.0:.3f} "
                   f"normal=0.000,0.000,0.000 material=-\n" for index in range(count))


def walk(names: list, still: tuple = (), skip: str | None = None, undrawn: str | None = None, blocked: int = 0, flash: int | None = None,
         wound: int | None = 1, blobs: int = 1, planar: int = 2, light: int = 1) -> str:
    log = f"{IDENTITY}_ready\n" + "".join(place(name, 100.0 * index, 0.0) for index, name in enumerate(names))
    log += place("chair", 50.0, 0.0, cls="idAnimated") + place("hidden_one", 900.0, 0.0, hidden=1)
    if flash is not None:
        log += place("gun", 70.0, 0.0, cls="idAnimated", model=runner.FLASH_MODELS[0])
    log += "[D3BFG] MODELPLACES listed=5 time=4000\n" + f"[   1.0] {run_world.barrier(IDENTITY, 'places')} \n"
    log += traces(len(runner.candidates({"mins": (0, 0, 0), "maxs": (1, 1, 1), "yaw": 0.0})) * len(names), blocked)
    lines = {}
    for index, name in enumerate(names):
        if name == skip:
            continue
        second = "00000001" if name in still else "00000002"
        lines[name] = (f"[   2.0] character {name} \n" + place(name, 100.0 * index, 0.0) + models(textured=0 if name == undrawn else 10) +
                       place(name, 100.0 * index, 0.0, pose=second))
    order = runner.planned_walk(log, IDENTITY)
    log += "".join(lines.get(entry["entity"], "") for entry in order)
    if flash is not None:
        log += "[   3.0] flash gun \n[D3BFG] MODELS fired gun time=5000\n" + models(sprites=flash)
    wounded = runner.wound_stop(log, IDENTITY)
    if wound is not None and wounded is not None:
        name = wounded["entity"]
        log += f"[   4.0] wound {name} \n" + models(blobs=0, planar=planar) + models(blobs=0, planar=planar, light=light)
        log += f"[D3BFG] MODELS wound {name} at=0,0,136 size=20 time=6000\n" + models(overlays=wound, blobs=blobs)
    return log + MEMORY


class CharacterWalkTests(unittest.TestCase):
    def test_walk_passes_with_still_characters(self):
        passed, reason, details = runner.classify(walk(["a", "b", "c"], still=("b",)), IDENTITY, "ntsc")
        self.assertTrue(passed, reason)
        self.assertEqual(details["still"], ["b"])
        self.assertEqual({entry["entity"] for entry in details["characters"]}, {"a", "b", "c"})

    def test_props_heads_and_hidden_are_not_stops(self):
        self.assertEqual({entry["entity"] for entry in runner.places(walk(["a"]))}, {"a"})

    def test_unreached_stop_fails(self):
        passed, reason, _ = runner.classify(walk(["a", "b"], skip="b"), IDENTITY, "ntsc")
        self.assertFalse(passed)
        self.assertIn("never reached b", reason)

    def test_undrawn_character_fails(self):
        passed, reason, _ = runner.classify(walk(["a", "b"], undrawn="a"), IDENTITY, "ntsc")
        self.assertFalse(passed)
        self.assertIn("no game model drew textured", reason)

    def test_stop_avoids_blocked_candidates(self):
        log = walk(["a"], blocked=3)
        order = runner.planned_walk(log, IDENTITY)
        self.assertEqual(order[0]["stop"], runner.candidates(order[0])[3])
        self.assertTrue(order[0]["clear"])

    def test_hands_close_up_aims_at_the_nearer_hand(self):
        listed = runner.places(place("a", 0.0, 0.0, hands="10.0,-8.0,140.0;-10.0,8.0,130.0") + "[D3BFG] MODELPLACES listed=1 time=4000\n")
        character = listed[0]
        character["stop"] = ((100.0, 0.0, 154.0), 180.0)
        name, eye, yaw = runner.close_ups(character, None)[-1]
        self.assertEqual(name, "hands")
        self.assertAlmostEqual(eye[0], 10.0 + runner.HANDS_DISTANCE)
        self.assertAlmostEqual(eye[1], -8.0)
        self.assertAlmostEqual(eye[2], 140.0)
        self.assertEqual(yaw, 180.0)

    def test_fired_flash_passes_and_an_unseen_one_fails(self):
        passed, reason, details = runner.classify(walk(["a"], flash=2), IDENTITY, "ntsc")
        self.assertTrue(passed, reason)
        self.assertEqual(details["flashes"][0]["entity"], "gun")
        self.assertEqual(details["flashes"][0]["sprites"], 2)
        passed, reason, _ = runner.classify(walk(["a"], flash=0), IDENTITY, "ntsc")
        self.assertFalse(passed)
        self.assertIn("no muzzle flash drew", reason)

    def test_wound_must_draw(self):
        passed, reason, details = runner.classify(walk(["a", "b"]), IDENTITY, "ntsc")
        self.assertTrue(passed, reason)
        self.assertEqual(details["wound"]["entity"], runner.planned_walk(walk(["a", "b"]), IDENTITY)[0]["entity"])
        for wound in (0, None):
            with self.subTest(wound=wound):
                passed, reason, _ = runner.classify(walk(["a", "b"], wound=wound), IDENTITY, "ntsc")
                self.assertFalse(passed)
                self.assertIn("wound did not draw", reason)

    def test_blob_shadow_must_draw(self):
        passed, reason, details = runner.classify(walk(["a", "b"]), IDENTITY, "ntsc")
        self.assertTrue(passed, reason)
        self.assertEqual(details["wound"]["blobs"], 1)
        passed, reason, _ = runner.classify(walk(["a", "b"], blobs=0), IDENTITY, "ntsc")
        self.assertFalse(passed)
        self.assertIn("no blob shadow", reason)

    def test_planar_shadow_must_draw(self):
        passed, reason, details = runner.classify(walk(["a", "b"]), IDENTITY, "ntsc")
        self.assertTrue(passed, reason)
        self.assertEqual(details["wound"]["planar"], 2)
        passed, reason, _ = runner.classify(walk(["a", "b"], planar=0), IDENTITY, "ntsc")
        self.assertFalse(passed)
        self.assertIn("no planar shadow", reason)

    def test_light_shadow_must_draw(self):
        passed, reason, details = runner.classify(walk(["a", "b"]), IDENTITY, "ntsc")
        self.assertTrue(passed, reason)
        self.assertEqual(details["wound"]["light"], 1)
        passed, reason, _ = runner.classify(walk(["a", "b"], light=0), IDENTITY, "ntsc")
        self.assertFalse(passed)
        self.assertIn("no light shadow", reason)

    def test_light_shadow_captures_allow_a_few_edge_pixels(self):
        width, height = 64, 48
        floor = (100, 100, 100)
        for brighter, message in ((10, None), (runner.LIGHT_MAX_BRIGHTER + 1, "brightened")):
            with self.subTest(brighter=brighter), tempfile.TemporaryDirectory() as directory:
                off = bytes(floor) * (width * height)
                on = bytearray(off)
                for index in range(width * height):
                    at = 3 * index
                    change = -30 if index < 600 else 30 if index < 600 + brighter else 0
                    for channel in range(3):
                        on[at + channel] = floor[channel] + change
                Path(directory, runner.light_name("ntsc", "off")).write_bytes(tga(width, height, off))
                Path(directory, runner.light_name("ntsc", "on")).write_bytes(tga(width, height, bytes(on)))
                if message is None:
                    result = runner.verify_darkening(Path(directory) / runner.light_name("ntsc", "off"), Path(directory) / runner.light_name("ntsc", "on"),
                                                     runner.LIGHT_MIN_PIXELS, "light shadows", runner.LIGHT_MAX_BRIGHTER)
                    self.assertEqual(result, {"darker": 600, "brighter": 10})
                else:
                    with self.assertRaisesRegex(ValueError, message):
                        runner.verify_darkening(Path(directory) / runner.light_name("ntsc", "off"), Path(directory) / runner.light_name("ntsc", "on"),
                                                runner.LIGHT_MIN_PIXELS, "light shadows", runner.LIGHT_MAX_BRIGHTER)

    def test_aside_turns_round_the_character(self):
        place = {"mins": (-10.0, -10.0, 0.0), "maxs": (10.0, 10.0, 72.0)}
        eye, yaw = runner.aside(place, (100.0, 0.0, 60.0))
        self.assertAlmostEqual(eye[0], 100.0 * runner.math.cos(runner.math.radians(45.0)), places=3)
        self.assertAlmostEqual(eye[1], 100.0 * runner.math.sin(runner.math.radians(45.0)), places=3)
        self.assertAlmostEqual(eye[2], 60.0)
        self.assertAlmostEqual(yaw, 225.0, places=3)

    def test_blob_captures_must_only_darken(self):
        width, height = 64, 48
        floor = (100, 100, 100)
        for change, message in ((-30, None), (30, "brightened"), (0, "darkened 0 pixels")):
            with self.subTest(change=change), tempfile.TemporaryDirectory() as directory:
                off = bytes(floor) * (width * height)
                on = bytearray(off)
                for y in range(10, 22):
                    for x in range(10, 22):
                        at = 3 * (y * width + x)
                        for channel in range(3):
                            on[at + channel] = floor[channel] + change
                Path(directory, runner.blob_name("ntsc")).write_bytes(tga(width, height, off))
                Path(directory, runner.wound_name("ntsc", "off")).write_bytes(tga(width, height, bytes(on)))
                if message is None:
                    self.assertEqual(runner.verify_blob(Path(directory), "ntsc")["darker"], 144)
                else:
                    with self.assertRaisesRegex(ValueError, message):
                        runner.verify_blob(Path(directory), "ntsc")

    def test_wound_captures_must_be_red(self):
        width, height = 64, 48
        skin = (150, 150, 150)
        for loss, message in (((20, 60, 60), None), ((40, 40, 40), "green and blue"), ((0, 0, 0), "changed 0 pixels")):
            with self.subTest(loss=loss), tempfile.TemporaryDirectory() as directory:
                off = bytes(skin) * (width * height)
                on = bytearray(off)
                for y in range(10, 20):
                    for x in range(10, 20):
                        at = 3 * (y * width + x)
                        for channel in range(3):
                            on[at + channel] = skin[channel] - loss[channel]
                Path(directory, runner.wound_name("ntsc", "off")).write_bytes(tga(width, height, off))
                Path(directory, runner.wound_name("ntsc", "on")).write_bytes(tga(width, height, bytes(on)))
                if message is None:
                    self.assertEqual(runner.verify_wound(Path(directory), "ntsc")["pixels"], 100)
                else:
                    with self.assertRaisesRegex(ValueError, message):
                        runner.verify_wound(Path(directory), "ntsc")

    def test_walking_holders_flash_is_left_out(self):
        log = walk(["a"], flash=1).replace("anims=-,stand,stand,-,-", "anims=-,walk,walk,-,-")
        walking = []
        self.assertEqual(runner.flash_stops(log, IDENTITY, walking), [])
        self.assertEqual(walking, ["gun"])

    def test_flash_props_stop_with_their_holder(self):
        log = walk(["a", "b"], flash=1)
        self.assertEqual({entry["entity"] for entry in runner.planned_walk(log, IDENTITY)}, {"a", "b"})
        stops = runner.flash_stops(log, IDENTITY)
        self.assertEqual([(entry["entity"], entry["holder"]) for entry in stops], [("gun", "b")])
        holder = next(entry for entry in runner.planned_walk(log, IDENTITY) if entry["entity"] == "b")
        self.assertEqual(stops[0]["stop"], runner.stop(holder))

    def test_echo_splits_stops_not_submitted_lines(self):
        log = '[   1.0] ]echo "character a"\n[   1.0] ]echo "character b"\n[   2.0] character a \nA\n[   3.0] character b \nB\n'
        chunks = runner.stop_logs(log)
        self.assertEqual(set(chunks), {"a", "b"})
        self.assertIn("A", chunks["a"])
        self.assertNotIn("B", chunks["a"])


if __name__ == "__main__":
    unittest.main()
