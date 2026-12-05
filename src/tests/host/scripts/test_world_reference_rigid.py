#!/usr/bin/env python3
# ================================================================================================
# File: test_world_reference_rigid.py
# Brief: Pin how the map gate's reference draws the game's rigid entities: d3wd.py's records of a
# drawn entity name its batches through its surfaces, and world_reference.py leaves out a record the
# capture's view did not draw, keeps one at rest and moves a moved one by its logged transform.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools/scripts"))
import d3wd
import world_reference


def world() -> d3wd.World:
    """Two drawn entities (a door and a lamp, two surfaces and one) and a merged one, in one area."""
    cooked = d3wd.World.__new__(d3wd.World)
    cooked.surfaces = [d3wd.Surface(0, 0, 3), d3wd.Surface(0, 3, 2), d3wd.Surface(0, 5, 1), d3wd.Surface(0, 6, 1)]
    identity = ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0))
    cooked.entities = [d3wd.Entity("merged", "merged", 0, (0.0, 0.0, 0.0), identity, 0, 0, 0),
                       d3wd.Entity("door", "door.lwo", d3wd.ENTITY_DRAWN, (8.0, 0.0, 0.0), identity, 0, 1, 2),
                       d3wd.Entity("lamp", "lamp.lwo", d3wd.ENTITY_DRAWN, (0.0, 0.0, 64.0), identity, 0, 3, 1)]
    return cooked


class RigidTests(unittest.TestCase):
    def test_entity_batches_span_its_surfaces(self):
        cooked = world()
        self.assertEqual(list(cooked.entity_batches(cooked.entities[1])), [3, 4, 5])
        self.assertEqual(list(cooked.entity_batches(cooked.entities[2])), [6])

    def test_without_a_game_every_batch_draws_at_rest(self):
        self.assertEqual(world_reference.rigid_batches(world(), None), {})

    def test_undrawn_records_leave_and_moved_ones_carry_their_pose(self):
        pose = (((0.0, 1.0, 0.0), (-1.0, 0.0, 0.0), (0.0, 0.0, 1.0)), (-32.0, 0.0, 0.0))
        batches = world_reference.rigid_batches(world(), {"records": {1}, "poses": {1: pose}})
        self.assertEqual(batches, {3: pose, 4: pose, 5: pose, 6: None})
        batches = world_reference.rigid_batches(world(), {"records": {1, 2}, "poses": {}})
        self.assertEqual(batches, {3: (), 4: (), 5: (), 6: ()})

    def test_transform_is_row_vectors(self):
        # A quarter turn about z then 32 units along -x: (1, 2, 3) lands at (-2 - 32, 1, 3).
        pose = (((0.0, 1.0, 0.0), (-1.0, 0.0, 0.0), (0.0, 0.0, 1.0)), (-32.0, 0.0, 0.0))
        self.assertEqual(world_reference.transform_point((1.0, 2.0, 3.0), pose), (-34.0, 1.0, 3.0))


if __name__ == "__main__":
    unittest.main()
