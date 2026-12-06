#!/usr/bin/env python3
# ================================================================================================
# File: test_world_reference_rigid.py
# Brief: Pin how the map gate's reference draws the game's rigid entities: d3wd.py's records of a
# drawn entity name its batches through its surfaces, and world_reference.py leaves out a record the
# capture's view did not draw, keeps one at rest and moves a moved one by its logged transform; and
# how it adds the switchable lights' layers over the nearest surface.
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


class LayerTests(unittest.TestCase):
    """A grey square filling the view 64 units ahead, and a layer over it: per vertex (FIX, the level)
    or through a page whose texels are 128 (1.0) under the ramp at the level."""

    SQUARE = ((64.0, -200.0, -200.0), (64.0, 200.0, -200.0), (64.0, 200.0, 200.0), (64.0, -200.0, 200.0))

    def triangles(self, colour):
        a, b, c, d = self.SQUARE
        return [("m", tuple((p, list(colour)) for p in (a, b, c))), ("m", tuple((p, list(colour)) for p in (a, c, d)))]

    def layers(self, level, colour, page=None):
        a, b, c, d = self.SQUARE
        uvs = ((0.5, 0.5),) * 3
        return [(level, tuple((p, list(colour)) for p in corners), (page, uvs) if page is not None else None, 0)
                for corners in ((a, b, c), (a, c, d))]

    def centre(self, layers=None, pages=None):
        image, _ = world_reference.rasterize(self.triangles((64, 64, 64)), (0.0, 0.0, 0.0), (64.0, 0.0, 0.0), 32, 24,
                                             pages=pages, layers=layers)
        return image[12][16]

    def test_a_layer_lit_per_vertex_adds_its_colour_at_its_level(self):
        self.assertEqual(self.centre(), (64, 64, 64))
        # Level 16 of 32: FIX 64, half of 1.0. Once on the square's diagonal, which both triangles hold.
        self.assertEqual(self.centre(self.layers(16, (128, 64, 0)), []), (64 + 64, 64 + 32, 64))

    def test_a_paged_layer_weights_its_colour_by_the_ramped_page_and_saturates(self):
        pages = [(4, 4, bytes([128] * 16))]
        self.assertEqual(self.centre(self.layers(32, (100, 50, 255), 0), pages), (164, 114, 255))
        self.assertEqual(self.centre(self.layers(8, (100, 50, 255), 0), pages), (64 + 25, 64 + 12, 64 + 63))

    def test_a_layer_behind_the_nearest_surface_adds_nothing(self):
        behind = [(32, tuple(((x + 8.0, y, z), [255, 255, 255]) for x, y, z in corners), None, 0)
                  for corners in ((self.SQUARE[0], self.SQUARE[1], self.SQUARE[2]),)]
        self.assertEqual(self.centre(behind, []), (64, 64, 64))


if __name__ == "__main__":
    unittest.main()
