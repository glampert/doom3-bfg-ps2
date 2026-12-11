#!/usr/bin/env python3
# ================================================================================================
# File: test_model_reference.py
# Brief: Pin model_reference.py's md5 readers, pose and skin to hand-built files with known answers:
# the same arm and hand asset_tests poses with the C++ census's arithmetic.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

import math
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools/scripts"))
import model_reference

SIN45 = math.sqrt(0.5)


def string(text: str) -> bytes:
    return struct.pack("<I", len(text)) + text.encode("latin1")


def mesh_file() -> bytes:
    """Three joints (root; arm 10 units out; hand 5 further), one surface: a vertex on the arm at
    (15, 0, 0), one on the hand at (20, 0, 0), one on the root, the inverted pose from the bind pose."""
    out = b"BRM\x6c" + bytes(8) + struct.pack(">i", 0) + bytes(36) + string("models/test.md5mesh") + bytes(9)
    out += struct.pack(">I", model_reference.MESH_MAGIC) + struct.pack(">i", 3)
    for name, parent in (("root", -1), ("arm", 0), ("hand", 1)):
        out += string(name) + struct.pack(">i", parent)
    out += struct.pack(">i", 3)
    for x in (0.0, 10.0, 5.0):
        out += struct.pack(">4f", 0.0, 0.0, 0.0, 1.0) + struct.pack("<3f", x, 0.0, 0.0)
    out += struct.pack(">i", 4)
    for x in (0.0, 10.0, 15.0, 0.0):  # inverse translations; the fourth pads to an even count
        out += struct.pack(">12f", 1, 0, 0, -x, 0, 1, 0, 0, 0, 0, 1, 0)
    out += struct.pack(">i", 1) + string("textures/test") + struct.pack(">iii", 3, 1, 2) + bytes([1, 2]) + struct.pack(">f", 5.0)
    out += struct.pack(">6i", 3, 3, 3, 0, 0, 0)
    for position, joint in (((15.0, 0.0, 0.0), 1), ((20.0, 0.0, 0.0), 2), ((0.0, 0.0, 0.0), 0)):
        out += struct.pack(">3f", *position) + struct.pack(">HH", 0x3C00, 0x3800) + bytes(8) + bytes([joint, 0, 0, 0, 255, 0, 0, 0])
    out += struct.pack(">3H", 0, 1, 2) + bytes(6) + bytes(4)
    return out


def anim_file() -> bytes:
    """Three frames at 8 Hz (125 ms each) turning the arm 0, 90 and 0 degrees about z, its x 10, 12 and 14."""
    out = struct.pack(">I", model_reference.ANIM_MAGIC) + bytes(8) + struct.pack(">5i", 3, 8, 250, 3, 2)
    out += struct.pack(">i", 3) + bytes(3 * 24) + struct.pack(">i", 3)
    for name, parent, bits in (("root", -1, 0), ("arm", 0, 1 | 32), ("hand", 1, 0)):
        out += string(name) + struct.pack(">3i", parent, bits, 0)
    out += struct.pack(">i", 3)
    for x in (0.0, 10.0, 5.0):
        out += struct.pack(">4f", 0.0, 0.0, 0.0, 1.0) + struct.pack("<3f", x, 0.0, 0.0)
    out += struct.pack(">i", 6) + struct.pack("<7f", 10.0, 0.0, 12.0, SIN45, 14.0, 0.0, 0.0) + bytes(12)
    return out


class ModelReferenceTests(unittest.TestCase):
    def setUp(self):
        self.model = model_reference.parse_mesh(mesh_file())
        self.anim = model_reference.parse_anim(anim_file())

    def entry(self, anim, time):
        joints = model_reference.pose_joints(self.model, anim, time)
        return model_reference.Placed("test", self.model, joints, (0.0, 0.0, 0.0), model_reference.yaw_axis(0.0))

    def assertClose(self, actual, expected):
        for a, e in zip(actual, expected):
            self.assertAlmostEqual(a, e, places=5)

    def test_files_parse(self):
        self.assertEqual(self.model.parents, [-1, 0, 1])
        self.assertEqual(len(self.model.inverted), 4)
        self.assertEqual(self.model.meshes[0].vertices[0].uv, (1.0, 0.5))
        self.assertEqual(self.anim.frames, 3)
        with self.assertRaises(ValueError):
            model_reference.parse_mesh(mesh_file()[:-1])
        with self.assertRaises(ValueError):
            model_reference.parse_anim(anim_file() + b"\0")

    def test_bind_pose_skins_to_the_mesh(self):
        triangles = model_reference.skinned_triangles(self.entry(None, 0))
        self.assertClose(triangles[0][1][0][0], (15.0, 0.0, 0.0))
        self.assertClose(triangles[0][1][1][0], (20.0, 0.0, 0.0))

    def test_frame_follows_ids_arithmetic(self):
        # 250 ms at 8 Hz is frame 2 of 3: the end of the one cycle, the last frame (x 14, no turn).
        last = model_reference.skinned_triangles(self.entry(self.anim, 250))
        self.assertClose(last[0][1][0][0], (19.0, 0.0, 0.0))
        # 125 ms is frame 1 exactly: the arm at (12, 0, 0) turned 90 degrees about z takes (5, 0, 0) to
        # (12, -5, 0) and the hand's (10, 0, 0) to (12, -10, 0) (idMat3 rotates row vectors).
        turned = model_reference.skinned_triangles(self.entry(self.anim, 125))
        self.assertClose(turned[0][1][0][0], (12.0, -5.0, 0.0))
        self.assertClose(turned[0][1][1][0], (12.0, -10.0, 0.0))

    def test_interpolation_slerps(self):
        local = model_reference.anim_local(self.anim, 62)  # frame 0 to 1, backlerp 0.496
        q = local[1][0]
        self.assertAlmostEqual(sum(c * c for c in q), 1.0, places=6)
        self.assertAlmostEqual(math.degrees(2 * math.atan2(q[2], q[3])), 90 * 0.496, places=3)
        self.assertAlmostEqual(local[1][1][0], 10.0 + 2.0 * 0.496, places=5)

    def test_playback_loops_on_the_scene_clock(self):
        # Two frames of 125 ms make a 250 ms anim: the clock wraps by it, as ps2_models play samples.
        self.assertEqual(model_reference.anim_length(self.anim), 250)
        self.assertEqual(model_reference.looped_time(self.anim, 375), 125)
        self.assertEqual(model_reference.looped_time(self.anim, 250), 0)
        self.assertEqual(model_reference.playback_anims({"playback": [{"name": "walk", "anims": {"test": "a.md5anim"}}]}, "walk"),
                         {"test": "a.md5anim"})
        with self.assertRaises(ValueError):
            model_reference.playback_anims({"playback": []}, "walk")

    def test_playback_keeps_the_origin_in_place(self):
        # A root moved 7 along x: a played entity keeps it at 0, its children following it.
        base = [(list(q), list(t)) for q, t in self.anim.base]
        base[0] = (base[0][0], [7.0, 0.0, 0.0])
        moved = self.anim._replace(base=base)
        kept = model_reference.pose_joints(self.model, moved, 125)
        removed = model_reference.pose_joints(self.model, moved, 125, remove_origin=True)
        self.assertAlmostEqual(kept[0][3], 7.0, places=5)
        self.assertAlmostEqual(removed[0][3], 0.0, places=5)
        self.assertAlmostEqual(kept[1][3] - removed[1][3], 7.0, places=5)

    def test_placement_and_colours(self):
        self.assertClose(model_reference.to_world((1.0, 0.0, 0.0), (5.0, 0.0, 0.0), model_reference.yaw_axis(90.0)), (5.0, 1.0, 0.0))
        self.assertEqual(model_reference.joint_color(0), model_reference.joint_color(0))
        self.assertNotEqual(model_reference.joint_color(1), model_reference.joint_color(2))
        for channel in model_reference.joint_color(7):
            self.assertTrue(64 <= channel < 224)

    def test_skipped_materials_leave(self):
        self.assertEqual(model_reference.skinned_triangles(self.entry(None, 0), frozenset({"textures/test"})), [])

    def test_view_ids_leave_entities_out_as_ids_portal_walk_does(self):
        self.assertTrue(model_reference.drawn_in({}, 0))
        self.assertFalse(model_reference.drawn_in({"suppress_view": 1}, 1))
        self.assertTrue(model_reference.drawn_in({"suppress_view": 1}, 0))
        self.assertFalse(model_reference.drawn_in({"allow_view": 1}, 0))
        self.assertTrue(model_reference.drawn_in({"allow_view": 1}, 1))
        scene = {"entities": [{"name": "gun", "weapon_depth_hack": True, "allow_view": 1}, {"name": "body", "suppress_view": 1}, {"name": "wall"}]}
        triangles = {"gun": ["g"], "body": ["b1", "b2"], "wall": ["w"]}
        self.assertEqual(model_reference.view_triangles(scene, triangles, 0), (["b1", "b2", "w"], None))
        self.assertEqual(model_reference.view_triangles(scene, triangles, 1), (["w", "g"], 1))
        self.assertEqual(model_reference.view_triangles(scene, triangles, 1, depth_hack=False), (["g", "w"], None))

    def test_a_view_weapon_draws_over_a_nearer_wall(self):
        world = model_reference.world_reference
        near = world.NEAR
        # The hack keeps the near plane and orders depths as distance does, every weapon depth nearer
        # than a wall past 4/3 of the near plane.
        self.assertAlmostEqual(world.weapon_depth(near), near, places=3)
        self.assertLess(world.weapon_depth(10.0), world.weapon_depth(20.0))
        self.assertLess(world.weapon_depth(1000.0), near * 4.0 / 3.0)
        wall = ("wall", (([10.0, -100.0, -100.0], [200, 0, 0]), ([10.0, 100.0, -100.0], [200, 0, 0]), ([10.0, 0.0, 100.0], [200, 0, 0])))
        gun = ("gun", (([20.0, -2.0, -2.0], [0, 0, 200]), ([20.0, 2.0, -2.0], [0, 0, 200]), ([20.0, 0.0, 2.0], [0, 0, 200])))
        plain, _ = world.rasterize([wall, gun], (0.0, 0.0, 0.0), (1.0, 0.0, 0.0), 32, 32)
        hacked, _ = world.rasterize([wall, gun], (0.0, 0.0, 0.0), (1.0, 0.0, 0.0), 32, 32, weapon_from=1)
        self.assertEqual(plain[16][16], (200, 0, 0))
        self.assertEqual(hacked[16][16], (0, 0, 200))
        self.assertEqual(hacked[2][16], (200, 0, 0))


if __name__ == "__main__":
    unittest.main()
