#!/usr/bin/env python3
# ================================================================================================
# File: model_reference.py
# Brief: Pose and skin the R4 scene's md5 models as id's code does and rasterize them over the graybox: the reference the model captures are held to.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

"""A software reference for R4's model scene (config/models_scene.json, docs/plans/ENTITY_RENDERING.md
E1). It reads each model's retail binary mesh (generated/rendermodels/<mesh>.bmd5mesh, as
idRenderModelMD5::LoadBinaryModel does) and animation (generated/anim/<anim>.bmd5anim, as
idMD5Anim::LoadBinary does) from the scene's containers, poses the joints as the target's ps2_models
command has id's code pose them (the default pose, or ANIM_CreateAnimFrame at a time, given or the scene
clock wrapped by the anim's length for a playback sequence: ConvertTimeToFrame,
GetInterpolatedFrame, ConvertJointQuatsToJointMats and the parent chain), multiplies them by the
inverted default pose as InstantiateDynamicModel does, and skins every vertex as
TransformVertsAndTangents does (four joints weighted by their bytes over 255). An attached entity (a
head) stands at its parent's joint as idActor::SetupHead binds it, and turns with the joint from the
bind pose.

A view names its renderView_t::viewID (view_id, 0 when left out), and an entity is left out of a view
as id's portal walk leaves it out: its suppress_view is the view's ID, or its allow_view is set and is
another. An entity with weapon_depth_hack is a view weapon: its triangles go last and test their depth
through the target's depth hack (world_reference.weapon_depth), so they draw over walls nearer than they
are.

The untextured scene colours each vertex by the joint it weights most (joint_color, which the target's
packer uses too), so a capture shows every limb where its joints put it. The reference draws those
triangles with the graybox's own (world_reference.load_triangles), through world_reference's
rasterizer and comparison: --compare holds a capture to it within the frame-buffer profile's
tolerance. --images writes the reference images."""

from __future__ import annotations

import argparse
from collections import namedtuple
import json
import math
from pathlib import Path
import struct
import sys

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parents[2]
sys.path.insert(0, str(SCRIPT_DIR))

import renderer_capture  # noqa: E402
import world_reference  # noqa: E402

SCENE_PATH = REPO_ROOT / "config/models_scene.json"
MESH_MAGIC = (ord("5") << 24) | (ord("D") << 16) | (ord("M") << 8) | 106
ANIM_MAGIC = (ord("B") << 24) | (ord("M") << 16) | (ord("D") << 8) | 101
MODEL_MAGIC = b"BRM\x6c"

# normal and tangent are idDrawVert's bytes (VERTEX_BYTE_TO_FLOAT; tangent[3] below 128 for a bitangent sign of -1).
Vertex = namedtuple("Vertex", "position uv joints weights normal tangent")
Mesh = namedtuple("Mesh", "material vertices indices")
Model = namedtuple("Model", "names parents default_pose inverted meshes")
AnimJoint = namedtuple("AnimJoint", "name parent bits first")
Anim = namedtuple("Anim", "frames rate joints base components total_delta")


# ------------------------------------------------------------------------------------------------
# Files
# ------------------------------------------------------------------------------------------------

class Containers:
    """The scene's .resources containers, searched in order: each name's record from the first that holds it."""

    def __init__(self, data: Path, names: list):
        self.records = {}
        for name in names:
            path = data / name
            with path.open("rb") as stream:
                magic, table_offset, table_bytes = struct.unpack(">III", stream.read(12))
                if magic != 0xD000000D:
                    raise ValueError(f"{path} is not a resource container")
                stream.seek(table_offset)
                table = stream.read(table_bytes)
            count, cursor, records = struct.unpack(">I", table[:4])[0], 4, {}
            for _ in range(count):
                length = struct.unpack("<I", table[cursor:cursor + 4])[0]
                record = table[cursor + 4:cursor + 4 + length].decode("latin1").lower().replace("\\", "/")
                offset, size = struct.unpack(">II", table[cursor + 4 + length:cursor + 12 + length])
                cursor += 12 + length
                records[record] = (offset, size)  # later records win within a container
            for record, (offset, size) in records.items():
                self.records.setdefault(record, (path, offset, size))

    def read(self, name: str) -> bytes:
        found = self.records.get(name.lower())
        if found is None:
            raise ValueError(f"no scene container holds {name}")
        path, offset, size = found
        with path.open("rb") as stream:
            stream.seek(offset)
            return stream.read(size)


def generated_mesh(mesh: str) -> str:
    return "generated/rendermodels/" + str(Path(mesh).with_suffix(".bmd5mesh")).lower()


def generated_anim(anim: str) -> str:
    return "generated/anim/" + str(Path(anim).with_suffix(".bmd5anim")).lower()


class _Reader:
    """id's binary writers: WriteBig values big-endian, strings, ReadVec3 and ReadFloat little-endian."""

    def __init__(self, data: bytes, what: str):
        self.data, self.cursor, self.what = data, 0, what

    def take(self, count: int) -> bytes:
        if count < 0 or self.cursor + count > len(self.data):
            raise ValueError(f"{self.what} ends early")
        self.cursor += count
        return self.data[self.cursor - count:self.cursor]

    def big(self) -> int:
        return struct.unpack(">i", self.take(4))[0]

    def big_floats(self, count: int) -> tuple:
        return struct.unpack(f">{count}f", self.take(4 * count))

    def little_floats(self, count: int) -> tuple:
        return struct.unpack(f"<{count}f", self.take(4 * count))

    def string(self) -> str:
        return self.take(struct.unpack("<i", self.take(4))[0]).decode("latin1")

    def end(self) -> None:
        if self.cursor != len(self.data):
            raise ValueError(f"{len(self.data) - self.cursor} bytes after the end of {self.what}")


def half_to_float(bits: int) -> float:
    return struct.unpack(">e", struct.pack(">H", bits))[0]


def parse_mesh(data: bytes) -> Model:
    """idRenderModelMD5::LoadBinaryModel's file: the static model record (no surfaces), then the md5 part."""
    reader = _Reader(data, "md5 mesh")
    if reader.take(4) != MODEL_MAGIC:
        raise ValueError("not a version 108 binary model")
    reader.take(8)
    if reader.big() != 0:
        raise ValueError("an md5 mesh's static record holds no surfaces")
    reader.take(24 + 12)
    reader.string()
    reader.take(9)
    if reader.big() & 0xFFFFFFFF != MESH_MAGIC:
        raise ValueError("not a version 106 md5 mesh")
    names, parents = [], []
    for _ in range(reader.big()):
        names.append(reader.string())
        parents.append(reader.big())
    default_pose = [(reader.big_floats(4), reader.little_floats(3)) for _ in range(reader.big())]
    inverted = [reader.big_floats(12) for _ in range(reader.big())]
    meshes = []
    for _ in range(reader.big()):
        material = reader.string()
        reader.big()  # numVerts
        reader.big()  # numTris
        reader.take(reader.big())  # meshJoints
        reader.take(4)  # maxJointVertDist
        reader.big()  # numSourceVerts
        output_vertices, index_count, mirrored, duplicates, edges = (reader.big() for _ in range(5))
        vertices = []
        for _ in range(output_vertices):
            record = reader.take(32)
            position = struct.unpack(">3f", record[:12])
            uv = (half_to_float(struct.unpack(">H", record[12:14])[0]), half_to_float(struct.unpack(">H", record[14:16])[0]))
            vertices.append(Vertex(position, uv, tuple(record[24:28]), tuple(record[28:32]), tuple(record[16:20]), tuple(record[20:24])))
        indices = struct.unpack(f">{index_count}H", reader.take(2 * index_count))
        reader.take(2 * index_count + 4 * mirrored + 8 * duplicates + 8 * edges + 4)
        meshes.append(Mesh(material, vertices, indices))
    reader.end()
    return Model(names, parents, default_pose, inverted, meshes)


def parse_anim(data: bytes) -> Anim:
    """idMD5Anim::LoadBinary's file."""
    reader = _Reader(data, "md5 anim")
    if reader.big() & 0xFFFFFFFF != ANIM_MAGIC:
        raise ValueError("not a version 101 md5 anim")
    reader.take(8)
    frames, rate, _, joint_count, animated = (reader.big() for _ in range(5))
    reader.take(24 * reader.big())  # bounds
    joints = [AnimJoint(reader.string(), reader.big(), reader.big(), reader.big()) for _ in range(reader.big())]
    base = [(reader.big_floats(4), reader.little_floats(3)) for _ in range(reader.big())]
    count = reader.big()
    components = reader.little_floats(count + 1)[:count]
    total_delta = reader.little_floats(3)
    reader.end()
    if len(joints) != joint_count or count != frames * animated:
        raise ValueError("md5 anim tables do not match its counts")
    return Anim(frames, rate, joints, base, components, total_delta)


# ------------------------------------------------------------------------------------------------
# Joints (id's arithmetic: idJointMat is three rows of [rotation | translation])
# ------------------------------------------------------------------------------------------------

def joint_mat(quat: tuple, translation: tuple) -> list:
    """idQuat::ToMat3, then idJointMat::SetRotation (which stores the transpose) and SetTranslation."""
    x, y, z, w = quat
    x2, y2, z2 = x + x, y + y, z + z
    xx, xy, xz, yy, yz, zz = x * x2, x * y2, x * z2, y * y2, y * z2, z * z2
    wx, wy, wz = w * x2, w * y2, w * z2
    return [1.0 - (yy + zz), xy + wz, xz - wy, translation[0],
            xy - wz, 1.0 - (xx + zz), yz + wx, translation[1],
            xz + wy, yz - wx, 1.0 - (xx + yy), translation[2]]


def multiply_assign(mat: list, parent: list) -> list:
    """idJointMat::operator*=: mat * parent."""
    out = [0.0] * 12
    for column in range(4):
        for row in range(3):
            out[row * 4 + column] = mat[column] * parent[row * 4] + mat[4 + column] * parent[row * 4 + 1] + mat[8 + column] * parent[row * 4 + 2]
        if column == 3:
            for row in range(3):
                out[row * 4 + 3] += parent[row * 4 + 3]
    return out


def multiply(m1: list, m2: list) -> list:
    """idJointMat::Multiply: m1 then m2 as id composes jointsInverted (entity joints x inverted pose)."""
    out = [0.0] * 12
    for row in range(3):
        for column in range(4):
            value = sum(m1[row * 4 + k] * m2[k * 4 + column] for k in range(3))
            out[row * 4 + column] = value + (m1[row * 4 + 3] if column == 3 else 0.0)
    return out


def model_space(parents: list, local: list) -> list:
    mats = [joint_mat(q, t) for q, t in local]
    for joint in range(1, len(mats)):
        mats[joint] = multiply_assign(mats[joint], mats[parents[joint]])
    return mats


def decode_frame(anim: Anim, frame: int) -> list:
    """idMD5Anim's DecodeSingleFrame over every joint, from the base frame."""
    joints = [(list(q), list(t)) for q, t in anim.base]
    animated = len(anim.components) // anim.frames if anim.frames else 0
    record = anim.components[frame * animated:(frame + 1) * animated]
    for index, info in enumerate(anim.joints):
        if info.bits == 0:
            continue
        q, t = joints[index]
        cursor = info.first
        for axis in range(3):
            if info.bits & (1 << axis):
                t[axis] = record[cursor]
                cursor += 1
        if info.bits & 0x38:
            for axis in range(3):
                if info.bits & (8 << axis):
                    q[axis] = record[cursor]
                    cursor += 1
            q[3] = math.sqrt(abs(1.0 - (q[0] * q[0] + q[1] * q[1] + q[2] * q[2])))
    return joints


def slerp(a: list, b: list, t: float) -> list:
    """idQuat::Slerp (in exact arithmetic where id uses its 16-bit series)."""
    if t <= 0.0:
        return list(a)
    if t >= 1.0:
        return list(b)
    cosom = sum(p * q for p, q in zip(a, b))
    target = list(b)
    if cosom < 0.0:
        target, cosom = [-q for q in b], -cosom
    if 1.0 - cosom > 1e-6:
        omega = math.atan2(math.sqrt(1.0 - cosom * cosom), cosom)
        sinom = 1.0 / math.sin(omega)
        s0, s1 = math.sin((1.0 - t) * omega) * sinom, math.sin(t * omega) * sinom
    else:
        s0, s1 = 1.0 - t, t
    return [s0 * p + s1 * q for p, q in zip(a, target)]


def anim_local(anim: Anim, time: int) -> list:
    """The joints idMD5Anim::GetInterpolatedFrame gives at 'time' (ms) after ConvertTimeToFrame with one cycle."""
    if anim.frames <= 1:
        frame1, frame2, backlerp, cycles = 0, 0, 0.0, 0
    elif time <= 0:
        frame1, frame2, backlerp, cycles = 0, 1, 0.0, 0
    else:
        frame_time = time * anim.rate
        number = frame_time // 1000
        cycles = number // (anim.frames - 1)
        if cycles >= 1:
            frame1 = frame2 = anim.frames - 1
            backlerp, cycles = 0.0, 0
        else:
            frame1 = number % (anim.frames - 1)
            frame2 = frame1 + 1 if frame1 + 1 < anim.frames else 0
            backlerp = (frame_time % 1000) * 0.001
    first, second = decode_frame(anim, frame1), decode_frame(anim, frame2)
    joints = []
    for (q1, t1), (q2, t2) in zip(first, second):
        joints.append((slerp(q1, q2, backlerp), [a + (b - a) * backlerp for a, b in zip(t1, t2)]))
    return joints


def anim_length(anim: Anim) -> int:
    """idMD5Anim's animLength (ms): the last frame's time, rounded up."""
    return ((anim.frames - 1) * 1000 + anim.rate - 1) // anim.rate


def looped_time(anim: Anim, clock: int) -> int:
    """The time ps2_models play samples 'anim' at on the scene clock: the clock wrapped by the anim's length."""
    length = anim_length(anim)
    return clock % length if length > 0 else 0


def pose_joints(model: Model, anim: Anim | None, time: int, remove_origin: bool = False) -> list:
    """The entity's model-space joints: the default pose, or the anim at 'time' (ANIM_CreateAnimFrame
    with no offset, keeping the root's translation unless 'remove_origin', as ps2_models play poses an
    actor with idAnimator's origin offset removed)."""
    if anim is None:
        return model_space(model.parents, model.default_pose)
    if len(anim.joints) != len(model.parents):
        raise ValueError("the anim's joints do not match the model's")
    local = anim_local(anim, time)
    if remove_origin:
        local[0] = (local[0][0], [0.0, 0.0, 0.0])
    return model_space(model.parents, local)


# ------------------------------------------------------------------------------------------------
# The scene
# ------------------------------------------------------------------------------------------------

def joint_color(joint: int) -> tuple:
    """The untextured scene's colour for a vertex weighting 'joint' most (the target's packer computes
    the same): a multiplicative hash spread over 64 to 223 per channel."""
    h = (joint * 2654435761 + 0x9E3779B9) & 0xFFFFFFFF
    return (64 + (h >> 8) % 160, 64 + (h >> 16) % 160, 64 + (h >> 24) % 160)


def yaw_axis(yaw: float) -> list:
    """idAngles(0, yaw, 0).ToMat3(): rows forward, left, up."""
    sy, cy = math.sin(math.radians(yaw)), math.cos(math.radians(yaw))
    return [[cy, sy, 0.0], [-sy, cy, 0.0], [0.0, 0.0, 1.0]]


def mat3_of(joint: list) -> list:
    """idJointMat::ToMat3: rows (column i of the stored rows)."""
    return [[joint[0 + i], joint[4 + i], joint[8 + i]] for i in range(3)]


def mat3_multiply(a: list, b: list) -> list:
    return [[sum(a[r][k] * b[k][c] for k in range(3)) for c in range(3)] for r in range(3)]


def transpose(a: list) -> list:
    return [[a[c][r] for c in range(3)] for r in range(3)]


def to_world(point: tuple, origin: tuple, axis: list) -> tuple:
    """origin + point * axis (idVec3 * idMat3: row vector)."""
    return tuple(origin[c] + sum(point[k] * axis[k][c] for k in range(3)) for c in range(3))


Placed = namedtuple("Placed", "name model joints origin axis")


def place_entities(scene: dict, containers: Containers, posed: bool, played: dict | None = None, clock: int = 0) -> list:
    """Each entity of the scene with its model, model-space joints and placement, bound to its parent's
    joint when attached: at the joint's position, turned by the joint's rotation since the bind pose.
    'played' names the anim each entity plays (ps2_models play), sampled on the scene clock 'clock'
    (looped_time); otherwise an entity takes its pose when 'posed', else the default pose."""
    placed, by_name = [], {}
    for entity in scene["entities"]:
        model = parse_mesh(containers.read(generated_mesh(entity["mesh"])))
        if played is not None and entity["name"] in played:
            anim = parse_anim(containers.read(generated_anim(played[entity["name"]])))
            time = looped_time(anim, clock)
            joints = pose_joints(model, anim, time, remove_origin=True)
        else:
            pose = entity.get("pose") if posed and played is None else None
            anim = parse_anim(containers.read(generated_anim(pose["anim"]))) if pose else None
            joints = pose_joints(model, anim, pose["time"] if pose else 0)
        attach = entity.get("attach")
        if attach:
            parent = by_name[attach["to"]]
            index = parent.model.names.index(attach["joint"])
            bind = model_space(parent.model.parents, parent.model.default_pose)[index]
            now = parent.joints[index]
            origin = to_world((now[3], now[7], now[11]), parent.origin, parent.axis)
            axis = mat3_multiply(mat3_multiply(transpose(mat3_of(bind)), mat3_of(now)), parent.axis)
        else:
            origin, axis = tuple(float(v) for v in entity["origin"]), yaw_axis(float(entity["yaw"]))
        entry = Placed(entity["name"], model, joints, origin, axis)
        placed.append(entry)
        by_name[entity["name"]] = entry
    return placed


def skinned_triangles(entry: Placed, skipped: frozenset = frozenset()) -> list:
    """The entity's triangles in world space, as world_reference.rasterize takes them: (material, three
    (position, colour) corners), skinned as TransformVertsAndTangents does; surfaces of the 'skipped'
    materials (deforms and translucent ones) are left out."""
    model = entry.model
    inverted = [multiply(entry.joints[j], model.inverted[j]) for j in range(len(model.parents))]
    triangles = []
    for mesh in model.meshes:
        if mesh.material.lower() in skipped:
            continue
        world = []
        for vertex in mesh.vertices:
            accum = [0.0] * 12
            for slot in range(4):
                weight = vertex.weights[slot] * (1.0 / 255.0)
                joint = inverted[vertex.joints[slot]]
                accum = [a + j * weight for a, j in zip(accum, joint)]
            x, y, z = vertex.position
            local = tuple(accum[r * 4] * x + accum[r * 4 + 1] * y + accum[r * 4 + 2] * z + accum[r * 4 + 3] for r in range(3))
            world.append((to_world(local, entry.origin, entry.axis), list(joint_color(vertex.joints[0]))))
        for first in range(0, len(mesh.indices), 3):
            triangles.append((mesh.material, tuple(world[mesh.indices[first + k]] for k in range(3))))
    return triangles


def entity_triangles(scene: dict, data: Path, posed: bool, played: dict | None = None, clock: int = 0) -> dict:
    """Each entity's skinned triangles, by name: bind or posed, or each entity of 'played' at its anim on
    the scene clock 'clock' (the others in the default pose)."""
    containers = Containers(data, scene["containers"])
    skipped = frozenset(name.lower() for name in scene.get("skipped_materials", ()))
    return {entry.name: skinned_triangles(entry, skipped) for entry in place_entities(scene, containers, posed, played, clock)}


def drawn_in(entity: dict, view_id: int) -> bool:
    """Whether id's portal walk lists the entity for a view of 'view_id' (RenderWorld_portals.cpp's
    suppressSurfaceInViewID and allowSurfaceInViewID)."""
    suppress, allow = entity.get("suppress_view", 0), entity.get("allow_view", 0)
    return not (suppress and suppress == view_id) and not (allow and allow != view_id)


def view_triangles(scene: dict, triangles: dict, view_id: int = 0, depth_hack: bool = True) -> tuple:
    """The entities' triangles (entity_triangles) a view of 'view_id' draws, the view weapons' last, and
    the index the view weapons' start at (None without one, or without 'depth_hack', when they draw as
    any model does), past whatever the caller puts before them."""
    drawn = [entity for entity in scene["entities"] if drawn_in(entity, view_id)]
    weapons = [entity for entity in drawn if depth_hack and entity.get("weapon_depth_hack")]
    ordered = [entity for entity in drawn if entity not in weapons] + weapons
    result = []
    for entity in ordered:
        result += triangles[entity["name"]]
    first = len(result) - sum(len(triangles[entity["name"]]) for entity in weapons)
    return result, first if weapons else None


def scene_triangles(scene: dict, data: Path, posed: bool, played: dict | None = None, clock: int = 0) -> list:
    """Every entity's skinned triangles (entity_triangles), whatever the view."""
    return [triangle for entity in entity_triangles(scene, data, posed, played, clock).values() for triangle in entity]


def stage_triangles() -> list:
    """The graybox the models stand in, as the world gate's reference draws it untextured."""
    return world_reference.load_triangles(world_reference.PROC_PATH.read_text(), json.loads(world_reference.JOB_PATH.read_text()))


def load_scene(path: Path = SCENE_PATH) -> dict:
    scene = json.loads(path.read_text())
    if scene.get("version") != 1:
        raise ValueError(f"{path} is not a version 1 model scene")
    return scene


def playback_anims(scene: dict, name: str) -> dict:
    """The anim each entity plays in the scene's playback sequence 'name'."""
    for sequence in scene.get("playback", ()):
        if sequence["name"] == name:
            return dict(sequence["anims"])
    raise ValueError(f"the scene has no playback sequence {name}")


def view_camera(scene: dict, name: str) -> tuple:
    camera = scene_view(scene, name)["camera"]
    return tuple(camera[:3]), tuple(camera[3:])


def scene_view(scene: dict, name: str) -> dict:
    for view in scene["views"]:
        if view["name"] == name:
            return view
    raise ValueError(f"the scene has no view {name}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--scene", type=Path, default=SCENE_PATH, help="the model scene (config/models_scene.json)")
    parser.add_argument("--data", type=Path, default=world_reference.RETAIL_DATA, help="the retail installation holding its containers")
    parser.add_argument("--posed", action="store_true", help="each entity at its pose (otherwise the default pose)")
    parser.add_argument("--play", help="a playback sequence of the scene, by name: each entity at its anim on --clock")
    parser.add_argument("--clock", type=int, default=0, help="the scene clock (ms) --play samples")
    parser.add_argument("--view", required=True, help="the camera, by name")
    parser.add_argument("--compare", type=Path, metavar="TGA", help="compare a capture of the view with the reference")
    parser.add_argument("--bits", type=int, choices=renderer_capture.FRAME_BITS, default=32, help="the capture's frame-buffer bits")
    parser.add_argument("--images", type=Path, help="write the reference image (and --compare's difference) here as PNGs")
    parser.add_argument("--size", type=int, nargs=2, default=(640, 448), metavar=("WIDTH", "LINES"),
                        help="the reference image's size without --compare")
    parser.add_argument("--min-match", type=float, default=99.5, help="the --compare share (percent) below which it fails")
    parser.add_argument("--no-depth-hack", action="store_true", help="draw the view weapons as any model (ps2_models weapon NAME 0)")
    args = parser.parse_args()
    scene = load_scene(args.scene)
    camera = view_camera(scene, args.view)
    played = playback_anims(scene, args.play) if args.play else None
    stage = stage_triangles()
    models, weapon_from = view_triangles(scene, entity_triangles(scene, args.data, args.posed, played, args.clock),
                                         scene_view(scene, args.view).get("view_id", 0), not args.no_depth_hack)
    triangles = stage + models
    weapon_from = None if weapon_from is None else len(stage) + weapon_from
    label = args.view + (f"-{args.play}-{args.clock}" if args.play else "-posed" if args.posed else "-bind")
    if args.images is not None:
        args.images.mkdir(parents=True, exist_ok=True)
    if args.compare is not None:
        share = world_reference.compare_image(args.compare, triangles, camera, args.bits, (0, 0, 0), args.images, label, weapon_from=weapon_from)
        print(f"{args.compare.name} {label} {args.bits}-bit: {share:.2f}% within {renderer_capture.tolerance(args.bits)}")
        return 0 if share >= args.min_match else 1
    if args.images is None:
        parser.error("give --compare or --images")
    image, _ = world_reference.rasterize(triangles, camera[0], camera[1], args.size[0], args.size[1], weapon_from=weapon_from)
    world_reference.write_png(args.images / f"ref-{label}-{args.size[0]}x{args.size[1]}.png", image)
    print(f"wrote {args.images / f'ref-{label}-{args.size[0]}x{args.size[1]}.png'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
