#!/usr/bin/env python3
# ================================================================================================
# File: test_map_characters_runner.py
# Brief: Reject false walks past mars_city1's characters: a stop the walk never reached, a stop without
# its two poses or its MODELS line, a character no model drew textured at, and stops chosen through
# walls; accept a walk where some characters hold still.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools/scripts"))
import run_map_characters as runner
import run_world

IDENTITY = "run"
MEMORY = "Memory baseline=0/0/0 final=0/0/0 peak=1/1 arena=1\n"


def place(name: str, x: float, y: float, cls: str = "idAI", hidden: int = 0, pose: str = "00000001", hands: str = "-") -> str:
    return (f"[D3BFG] MODELPLACE entity={name} class={cls} model=models/md5/chars/suit.md5mesh hidden={hidden} "
            f"bounds={x - 16:.1f},{y - 16:.1f},100.0,{x + 16:.1f},{y + 16:.1f},172.0 yaw=0.0 anims=-,stand,stand,-,- pose={pose} "
            f"hands={hands} time=4000\n")


def models(game: int = 1, textured: int = 10, dropped: int = 0) -> str:
    values = {field: 0 for field in runner.MODELS_FIELDS}
    values.update({"game_entities": game, "textured": textured, "batches": textured, "dropped": dropped})
    return "[D3BFG] MODELS " + " ".join(f"{field}={values[field]}" for field in runner.MODELS_FIELDS) + " path=vu skipped_materials=-\n"


def traces(count: int, blocked: int = 0) -> str:
    return "".join(f"[D3BFG] WORLD trace hit={1 if index < blocked else 0} fraction={0.5 if index < blocked else 1.0:.3f} "
                   f"normal=0.000,0.000,0.000 material=-\n" for index in range(count))


def walk(names: list, still: tuple = (), skip: str | None = None, undrawn: str | None = None, blocked: int = 0) -> str:
    log = f"{IDENTITY}_ready\n" + "".join(place(name, 100.0 * index, 0.0) for index, name in enumerate(names))
    log += place("chair", 50.0, 0.0, cls="idAnimated") + place("hidden_one", 900.0, 0.0, hidden=1)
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
    return log + "".join(lines.get(entry["entity"], "") for entry in order) + MEMORY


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

    def test_echo_splits_stops_not_submitted_lines(self):
        log = '[   1.0] ]echo "character a"\n[   1.0] ]echo "character b"\n[   2.0] character a \nA\n[   3.0] character b \nB\n'
        chunks = runner.stop_logs(log)
        self.assertEqual(set(chunks), {"a", "b"})
        self.assertIn("A", chunks["a"])
        self.assertNotIn("B", chunks["a"])


if __name__ == "__main__":
    unittest.main()
