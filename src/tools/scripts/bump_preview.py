#!/usr/bin/env python3
# ================================================================================================
# File: bump_preview.py
# Brief: Step BM0 of docs/plans/BUMP_MAPPING.md: the relit palette measured on the host before any cook
# or run-time code. For each bumped material of the chosen meshes it turns the normal map into object
# space through the meshes' bind-pose tangent frames at the diffuse's cooked size. Batches, split where
# they hold both mirrored halves, claim texels largest first: each takes the first layer whose claims an
# orthogonal transform fits its normals onto (mirrored halves, repeated parts, other meshes' bind poses),
# or a new layer, plus a one-texel border nothing covers. The claimed normals become 256 entries with
# error-diffused indices. It measures the fits, the palette, both per texel, and over the meshes'
# animations one rotation per batch against id's blended skinning, and renders each mesh posed, lit as
# today (flat ambient over the cavity bake), through the palette as the GS would filter it, and with the
# exact normal map, beside a map of the normal error.
# Reads the unpacked retail data, the retail containers and mars_city1's cook (textures report, cooked
# skins); writes only the images and the report it is asked for.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

from __future__ import annotations

import argparse
import json
import math
import sys
from collections import namedtuple
from pathlib import Path

import numpy as np
from PIL import Image

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parents[2]
sys.path.insert(0, str(SCRIPT_DIR))

import d3sk  # noqa: E402
import model_reference as mr  # noqa: E402
import ui_bimage  # noqa: E402

DATA = REPO_ROOT / "build/unpacked-bfg"
TEXTURES_REPORT = REPO_ROOT / "build/world/mars_city1.textures.json"
SKINS = REPO_ROOT / "build/world/skins"

PALETTE_SIZE = 256
KMEANS_ITERATIONS = 30
MIN_FIT_TEXELS = 8         # a batch overlapping fewer claimed texels takes the layer as it is
BORDER_TEXELS = 1.0        # how far past its triangles a batch claims texels nothing covers
FIT_LIMIT = 10.0           # degrees: a fit whose 90th percentile is worse puts the batch on another layer
CAVITY_LIGHT = (0.3, 0.3, 0.9)  # the cook's key light (CavityPolicy), amplitude 1.0 as mars_city1's job
ANIM_SAMPLES = 16
LIGHT_STRENGTH = 0.7       # s of shade(x) = (1 - s) + s * k * max(x, 0)
LIGHT_GAIN = 2.0           # k: a hemisphere's mean of max(x, 0) is 1/2
PANEL = 320
# The design's choices, which --plain, --baked and --fit-percentile change for a comparison.
OPTIONS = {"dither": True, "fit_percentile": 90, "unbaked": True}

# The meshes measured: their animations and the camera of their render (orthographic, model space).
Item = namedtuple("Item", "name mesh anims view up light")
ITEMS = {
    "pistol": Item("pistol", "models/md5/weapons/pistol_view/viewpistol.md5mesh", ("idle", "fire1"),
                   (0.25, -1.0, -0.3), (0.0, 0.0, 1.0), (0.3, 0.6, 0.75)),
    "machinegun": Item("machinegun", "models/md5/weapons/machinegun_view/viewmachinegun.md5mesh", ("idle", "fire4"),
                       (1.0, 0.0, -0.1), (0.0, 0.0, 1.0), (-0.3, 0.6, 0.75)),
    "h1": Item("h1", "models/md5/characters/npcs/heads/h1.md5mesh", (),
               (-1.0, -0.35, 0.0), (0.0, 0.0, 1.0), (0.6, -0.5, 0.6)),
    "spplayer": Item("spplayer", "models/md5/characters/npcs/playermoves/spplayer.md5mesh", ("jog", "crouch_walk"),
                     (-1.0, -0.35, 0.0), (0.0, 0.0, 1.0), (0.6, -0.5, 0.6)),
}


# ------------------------------------------------------------------------------------------------
# Images
# ------------------------------------------------------------------------------------------------

_containers = []


def read_data(name: str) -> bytes:
    """A generated file, loose in the unpacked data or else from the models scene's retail containers."""
    loose = DATA / name
    if loose.is_file():
        return loose.read_bytes()
    if not _containers:
        scene = json.loads((REPO_ROOT / "config/models_scene.json").read_text())
        _containers.append(mr.Containers(mr.world_reference.RETAIL_DATA, scene["containers"]))
    return _containers[0].read(name)


def decode_rgba(name: str) -> np.ndarray:
    """A bimage's level 0 as an H x W x 4 uint8 array; YCoCg converted as the cook's bimage.cpp does."""
    data = read_data(name)
    info = ui_bimage.inspect_bimage(data)
    width, height, pixels = ui_bimage.decode_level(data, 0, raw=True)
    rgba = np.frombuffer(pixels, dtype=np.uint8).reshape(height, width, 4).astype(np.float32)
    if info["color_format_id"] == ui_bimage.CFM_YCOCG_DXT5:
        scale = 1.0 / (1.0 + rgba[..., 2] * (31.875 / 255.0))
        co = np.trunc((rgba[..., 0] - 128.0) * scale)
        cg = np.trunc((rgba[..., 1] - 128.0) * scale)
        y = rgba[..., 3]
        rgba = np.stack([y + co - cg, y + cg, y - co - cg, np.full_like(y, 255.0)], axis=-1)
    elif info["color_format_id"] == ui_bimage.CFM_GREEN_ALPHA:
        rgba = np.stack([np.full_like(rgba[..., 1], 255.0)] * 3 + [rgba[..., 1]], axis=-1)
    return np.clip(rgba, 0.0, 255.0)


def sample_wrapped(image: np.ndarray, width: int, height: int) -> np.ndarray:
    """'image' sampled bilinearly, wrapping, at the texel centres of a width x height grid (BakeCavity's
    sampling of the normal map at the diffuse's size)."""
    source_height, source_width = image.shape[:2]
    u = (np.arange(width) + 0.5) * source_width / width - 0.5
    v = (np.arange(height) + 0.5) * source_height / height - 0.5
    x0, y0 = np.floor(u).astype(int), np.floor(v).astype(int)
    fu, fv = (u - x0)[None, :, None], (v - y0)[:, None, None]
    xa, xb = x0 % source_width, (x0 + 1) % source_width
    ya, yb = y0 % source_height, (y0 + 1) % source_height
    top = image[ya][:, xa] * (1.0 - fu) + image[ya][:, xb] * fu
    bottom = image[yb][:, xa] * (1.0 - fu) + image[yb][:, xb] * fu
    return top * (1.0 - fv) + bottom * fv


def normalize(vectors: np.ndarray) -> np.ndarray:
    length = np.linalg.norm(vectors, axis=-1, keepdims=True)
    return vectors / np.maximum(length, 1e-12)


Material = namedtuple("Material", "name width height diffuse normal cavity")


def material_text(name: str, declarations: dict) -> str | None:
    """The material's declaration body from the unpacked materials/*.mtr (the first that declares it)."""
    if not declarations:
        import re
        for path in sorted((DATA / "materials").glob("*.mtr")):
            text = path.read_text(errors="replace")
            for match in re.finditer(r"^\s*(?:material\s+)?([\w/]+)\s*\n?\s*\{", text, re.MULTILINE):
                depth, cursor = 0, match.end() - 1
                for cursor in range(match.end() - 1, len(text)):
                    depth += 1 if text[cursor] == "{" else -1 if text[cursor] == "}" else 0
                    if depth == 0:
                        break
                declarations.setdefault(match.group(1).lower(), text[match.end():cursor])
    return declarations.get(name.lower())


def load_material(name: str, report: dict, declarations: dict) -> Material | None:
    """The material's cooked diffuse size, its diffuse (unbaked) and its tangent-space normals there, and
    the cook's cavity factor per texel; None for a material the cook baked no normal map into. The cooked
    texture is the report's entry of the declaration's diffusemap image with a cavity bake."""
    import re
    text = material_text(name, declarations)
    if text is None:
        return None
    found = re.search(r"\bdiffusemap\s+([^\s{}]+)", text, re.IGNORECASE) or \
        re.search(r"blend\s+diffusemap\s+map\s+([^\s{}]+)", text, re.IGNORECASE)
    if found is None:
        return None
    prefix = "generated/images/" + str(Path(found.group(1).lower()).with_suffix("")) + "#"
    texture = next((entry for entry in report["texture_list"] if entry["image"].startswith(prefix) and "#cavity:" in entry["key"]), None)
    if texture is None:
        return None
    key = texture["key"]
    width, height = texture["size"]
    diffuse = decode_rgba(texture["image"])
    diffuse = np.asarray(Image.fromarray(diffuse.astype(np.uint8), "RGBA").resize((width, height), Image.BOX), dtype=np.float32)
    raw = decode_rgba(key.split("#cavity:")[1].split("#alphatest")[0])
    xy = np.stack([raw[..., 3], raw[..., 1]], axis=-1) * (2.0 / 255.0) - 1.0
    z = np.sqrt(np.maximum(0.0, 1.0 - (xy ** 2).sum(axis=-1)))
    normal = normalize(sample_wrapped(np.concatenate([xy, z[..., None]], axis=-1), width, height))
    light = np.array(CAVITY_LIGHT) / np.linalg.norm(CAVITY_LIGHT)
    shade = np.clip((normal @ light) / light[2], 0.5, 1.5)
    return Material(name, width, height, diffuse[..., :3], normal, shade)


# ------------------------------------------------------------------------------------------------
# Meshes and their texels
# ------------------------------------------------------------------------------------------------

Surface = namedtuple("Surface", "item mesh positions uvs normals tangents signs joints weights triangles batch_of batch_light first_batch")


def vertex_bytes(values) -> np.ndarray:
    return np.array(values, dtype=np.float32) * (2.0 / 255.0) - 1.0


def load_surfaces(item: Item, model: mr.Model, skin: d3sk.Skin, materials: dict) -> list:
    """The item's surfaces whose material has a normal map: their bind-pose vertices, triangles, each
    triangle's cooked batch (the first whose vertices hold all three corners) and each batch's light joint
    (the joint with the largest weight sum over its vertices)."""
    surfaces = []
    for record in skin.surfaces:
        if materials.get(record.material) is None:
            continue
        mesh = model.meshes[record.mesh]
        vertices = mesh.vertices
        triangles = np.array(mesh.indices, dtype=np.int64).reshape(-1, 3)
        joints = np.array([v.joints for v in vertices], dtype=np.int64)
        weights = np.array([v.weights for v in vertices], dtype=np.float32) / 255.0
        batches = skin.batches[record.first_batch:record.first_batch + record.batch_count]
        sets = [set(skin.batch_vertex_numbers(batch)) for batch in batches]
        batch_of = np.full(len(triangles), -1, dtype=np.int64)
        for index, corners in enumerate(triangles.tolist()):
            for batch, members in enumerate(sets):
                if corners[0] in members and corners[1] in members and corners[2] in members:
                    batch_of[index] = batch
                    break
        light = []
        for members in sets:
            sums = {}
            for vertex in members:
                for slot in range(4):
                    sums[joints[vertex, slot]] = sums.get(joints[vertex, slot], 0.0) + weights[vertex, slot]
            light.append(max(sums, key=sums.get))
        normals = normalize(np.array([vertex_bytes(v.normal[:3]) for v in vertices]))
        tangents = normalize(np.array([vertex_bytes(v.tangent[:3]) for v in vertices]))
        signs = np.array([-1.0 if v.tangent[3] < 128 else 1.0 for v in vertices], dtype=np.float32)
        surfaces.append(Surface(item, record, np.array([v.position for v in vertices], dtype=np.float32),
                                np.array([v.uv for v in vertices], dtype=np.float32), normals, tangents, signs,
                                joints, weights, triangles, batch_of, light, record.first_batch))
    return surfaces


def object_normal(surface: Surface, material: Material, triangle: int, bary: np.ndarray, texels: np.ndarray) -> np.ndarray:
    """The normal map's normals at 'texels' in the surface's bind-pose object space, through the triangle's
    tangent frame interpolated at 'bary' (id's interaction: x along the tangent, y the bitangent)."""
    corners = surface.triangles[triangle]
    n = normalize(bary @ surface.normals[corners])
    t = bary @ surface.tangents[corners]
    t = normalize(t - n * (t * n).sum(axis=-1, keepdims=True))
    b = np.cross(n, t) * surface.signs[corners[0]]
    local = material.normal.reshape(-1, 3)[texels]
    return normalize(local[:, :1] * t + local[:, 1:2] * b + local[:, 2:] * n)


def uv_texels(surface: Surface, material: Material, margin: float = 0.0) -> list:
    """Every texel centre each triangle covers in UV space, or with 'margin' every centre within that many
    texels of it (its barycentrics clamped onto it): (triangle, texel ids, barycentrics)."""
    width, height = material.width, material.height
    covered = []
    for index, corners in enumerate(surface.triangles):
        p = surface.uvs[corners] * np.array([width, height], dtype=np.float32)
        area = (p[1, 0] - p[0, 0]) * (p[2, 1] - p[0, 1]) - (p[1, 1] - p[0, 1]) * (p[2, 0] - p[0, 0])
        if abs(area) < 1e-9:
            continue
        x0, x1 = int(math.floor(p[:, 0].min() - 0.5 - margin)), int(math.ceil(p[:, 0].max() - 0.5 + margin))
        y0, y1 = int(math.floor(p[:, 1].min() - 0.5 - margin)), int(math.ceil(p[:, 1].max() - 0.5 + margin))
        if (x1 - x0 + 1) * (y1 - y0 + 1) > 4 * width * height:
            continue
        gx, gy = np.meshgrid(np.arange(x0, x1 + 1), np.arange(y0, y1 + 1))
        qx, qy = gx.ravel() + 0.5, gy.ravel() + 0.5
        w0 = ((p[1, 0] - qx) * (p[2, 1] - qy) - (p[1, 1] - qy) * (p[2, 0] - qx)) / area
        w1 = ((p[2, 0] - qx) * (p[0, 1] - qy) - (p[2, 1] - qy) * (p[0, 0] - qx)) / area
        w2 = 1.0 - w0 - w1
        edges = [np.hypot(*(p[(k + 2) % 3] - p[(k + 1) % 3])) for k in range(3)]
        reach = [margin * edges[k] / abs(area) + 1e-6 for k in range(3)]  # margin in barycentric units per edge
        inside = (w0 >= -reach[0]) & (w1 >= -reach[1]) & (w2 >= -reach[2])
        if not inside.any():
            continue
        texels = (gy.ravel()[inside] % height) * width + gx.ravel()[inside] % width
        bary = np.maximum(np.stack([w0[inside], w1[inside], w2[inside]], axis=-1), 0.0)
        bary /= bary.sum(axis=-1, keepdims=True)
        covered.append((index, texels, bary.astype(np.float32)))
    return covered


# ------------------------------------------------------------------------------------------------
# The reference, the batches' fits and the palette
# ------------------------------------------------------------------------------------------------

BatchFit = namedtuple("BatchFit", "key texels normals matrix overlap residuals layer")


def batch_key(surface: Surface, batch: int, sign: float) -> tuple:
    """A cooked batch, split by its triangles' bitangent sign: where mirrored halves meet (a face's nose and
    forehead) one batch holds both, and their shared texels can hold only one side's normals, so the cook
    cuts such a batch in two."""
    return (surface.item.name, surface.mesh.mesh, batch, 1 if sign > 0 else -1)


def triangle_key(surface: Surface, triangle: int) -> tuple:
    return batch_key(surface, int(surface.batch_of[triangle]), surface.signs[surface.triangles[triangle][0]])


def angles(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    return np.degrees(np.arccos(np.clip((a * b).sum(axis=-1), -1.0, 1.0)))


def stats(values: np.ndarray) -> dict:
    if len(values) == 0:
        return {"mean": 0.0, "p99": 0.0, "max": 0.0}
    return {"mean": float(values.mean()), "p99": float(np.percentile(values, 99)), "max": float(values.max())}


def try_layer(reference: np.ndarray, claimed: np.ndarray, texels: np.ndarray, normals: np.ndarray) -> tuple | None:
    """The batch on one layer: (matrix, residuals, overlap) when it fits what the layer has claimed under
    FIT_LIMIT, the identity first (neighbours of the same side share seam texels), else None."""
    overlap = claimed[texels]
    count = int(overlap.sum())
    if count < MIN_FIT_TEXELS:
        return np.eye(3, dtype=np.float32), np.zeros(0, dtype=np.float32), overlap
    a, b = normals[overlap], reference[texels[overlap]]
    residuals = angles(a, b)
    if np.percentile(residuals, OPTIONS["fit_percentile"]) <= FIT_LIMIT:
        return np.eye(3, dtype=np.float32), residuals, overlap
    u, _, vt = np.linalg.svd(a.T @ b)
    matrix = (vt.T @ u.T).astype(np.float32)
    residuals = angles(a @ matrix.T, b)
    if np.percentile(residuals, OPTIONS["fit_percentile"]) <= FIT_LIMIT:
        return matrix, residuals, overlap
    return None


def fit_batches(surfaces: list, material: Material) -> tuple:
    """Each batch's texels and own normals. The largest batches go first; each takes the first layer whose
    claimed normals an orthogonal M (reflections allowed: mirrored halves, repeated parts, other meshes'
    bind poses) takes its own onto within FIT_LIMIT, or a new layer, and claims the layer's free texels.
    Returns the fits, each layer's reference normals and claimed texels (layers x texels)."""
    texel_count = material.width * material.height
    gathered = {}
    for surface in surfaces:
        for triangle, texels, bary in uv_texels(surface, material):
            normals = object_normal(surface, material, triangle, bary, texels)
            entry = gathered.setdefault(triangle_key(surface, triangle), ([], []))
            entry[0].append(texels)
            entry[1].append(normals)
    batches = []
    for key, (texels, normals) in gathered.items():
        texels, normals = np.concatenate(texels), np.concatenate(normals)
        texels, first = np.unique(texels, return_index=True)
        batches.append((key, texels, normals[first]))
    batches.sort(key=lambda entry: -len(entry[1]))
    border = {}
    for surface in surfaces:
        for triangle, texels, bary in uv_texels(surface, material, margin=BORDER_TEXELS):
            normals = object_normal(surface, material, triangle, bary, texels)
            entry = border.setdefault(triangle_key(surface, triangle), ([], []))
            entry[0].append(texels)
            entry[1].append(normals)
    references, claims, fits = [], [], []
    for key, texels, normals in batches:
        placed = None
        for layer in range(len(references)):
            placed = try_layer(references[layer], claims[layer], texels, normals)
            if placed is not None:
                break
        if placed is None:
            references.append(np.zeros((texel_count, 3), dtype=np.float32))
            claims.append(np.zeros(texel_count, dtype=bool))
            layer = len(references) - 1
            placed = (np.eye(3, dtype=np.float32), np.zeros(0, dtype=np.float32), np.zeros(len(texels), dtype=bool))
        matrix, residuals, overlap = placed
        free = ~overlap
        references[layer][texels[free]] = normals[free] @ matrix.T
        claims[layer][texels[free]] = True
        fits.append(BatchFit(key, texels, normals, matrix, int(overlap.sum()), residuals, layer))
    # The border: texels near a batch's triangles that nothing covers (UVs squeezed under a texel, island
    # edges the filter reaches) take the nearest triangle's normal through the batch's fit.
    for fit in fits:
        if fit.key not in border:
            continue
        texels, normals = (np.concatenate(part) for part in border[fit.key])
        free = ~claims[fit.layer][texels]
        references[fit.layer][texels[free]] = normals[free] @ fit.matrix.T
        claims[fit.layer][texels[free]] = True
    return fits, np.concatenate(references), np.concatenate(claims)


def layer_bytes(claimed: np.ndarray, material: Material) -> int:
    """The index textures' VRAM: PSMT8 with mips (4/3), each layer only over the GS page rows (64 texels
    of PSMT8) its claimed texels span, the first layer whole."""
    total = 0
    claims = claimed.reshape(-1, material.height, material.width)
    for layer, claim in enumerate(claims):
        rows = np.flatnonzero(claim.any(axis=1))
        if len(rows) == 0:
            continue
        first, last = (0, material.height - 1) if layer == 0 else (rows[0] // 64 * 64, min(material.height, (rows[-1] // 64 + 1) * 64) - 1)
        total += (last - first + 1) * material.width
    return int(total * 4 / 3)


def spherical_kmeans(points: np.ndarray, count: int, seed: int = 0) -> np.ndarray:
    """count unit centroids over unit 'points' (k-means++ seeding, cosine assignment), quantised to the s8
    the palette stores."""
    rng = np.random.default_rng(seed)
    centroids = [points[rng.integers(len(points))]]
    distance = 1.0 - points @ centroids[0]
    for _ in range(1, min(count, len(points))):
        weights = np.maximum(distance, 0.0) ** 2
        total = weights.sum()
        pick = rng.integers(len(points)) if total <= 0.0 else rng.choice(len(points), p=weights / total)
        centroids.append(points[pick])
        distance = np.minimum(distance, 1.0 - points @ points[pick])
    centroids = np.array(centroids)
    for _ in range(KMEANS_ITERATIONS):
        labels = np.argmax(points @ centroids.T, axis=1)
        sums = np.zeros_like(centroids)
        np.add.at(sums, labels, points)
        empty = np.linalg.norm(sums, axis=1) < 1e-9
        centroids = normalize(sums)
        if empty.any():
            worst = np.argsort((points * centroids[labels]).sum(axis=1))[:int(empty.sum())]
            centroids[empty] = points[worst]
    return normalize(np.round(centroids * 127.0) / 127.0)


Palette = namedtuple("Palette", "centroids labels cavity")


def dither_labels(reference: np.ndarray, claimed: np.ndarray, centroids: np.ndarray, material: Material) -> np.ndarray:
    """Each layer's indices by Floyd-Steinberg error diffusion over its claimed texels: what one texel's
    entry misses goes to its unvisited claimed neighbours, so the GS's bilinear filter, which averages the
    looked-up light of four texels, sees steps between entries finer than the palette's."""
    width, height = material.width, material.height
    layers = len(reference) // (width * height)
    labels = np.full(len(reference), -1, dtype=np.int64)
    taps = ((1, 0, 7.0 / 16.0), (-1, 1, 3.0 / 16.0), (0, 1, 5.0 / 16.0), (1, 1, 1.0 / 16.0))
    for layer in range(layers):
        base = layer * width * height
        target = reference[base:base + width * height].reshape(height, width, 3).astype(np.float64).copy()
        mask = claimed[base:base + width * height].reshape(height, width)
        for y in range(height):
            for x in np.flatnonzero(mask[y]):
                wanted = target[y, x]
                wanted = wanted / max(np.linalg.norm(wanted), 1e-12)
                label = int(np.argmax(centroids @ wanted))
                labels[base + y * width + x] = label
                error = wanted - centroids[label]
                for dx, dy, share in taps:
                    nx, ny = x + dx, y + dy
                    if 0 <= nx < width and ny < height and mask[ny, nx]:
                        target[ny, nx] += error * share
    return labels


def build_palette(reference: np.ndarray, claimed: np.ndarray, material: Material) -> Palette:
    """256 entries over the claimed texels' normals, the indices dithered unless --plain; each entry's
    cavity is the mean of its texels' bake (what --baked divides out)."""
    ids = np.flatnonzero(claimed)
    cavity = material.cavity.ravel()[ids % material.cavity.size]
    centroids = spherical_kmeans(reference[ids], PALETTE_SIZE)
    labels = np.full(len(reference), -1, dtype=np.int64)
    labels[ids] = np.argmax(reference[ids] @ centroids.T, axis=1)
    if OPTIONS["dither"]:
        labels = dither_labels(reference, claimed, centroids, material)
    cavity_sum = np.zeros(len(centroids))
    cavity_count = np.zeros(len(centroids))
    np.add.at(cavity_sum, labels[ids], cavity)
    np.add.at(cavity_count, labels[ids], 1.0)
    entry_cavity = np.where(cavity_count > 0, cavity_sum / np.maximum(cavity_count, 1.0), 1.0)
    return Palette(centroids, labels, np.round(entry_cavity * 128.0) / 128.0)


# ------------------------------------------------------------------------------------------------
# Animation: the light joint against id's blended skinning
# ------------------------------------------------------------------------------------------------

def rotations(model: mr.Model, joints: list) -> np.ndarray:
    """Each joint's skinning rotation (entity joint times the inverted default pose), row-major 3 x 3."""
    out = []
    for joint in range(len(model.parents)):
        mat = mr.multiply(joints[joint], model.inverted[joint])
        out.append([mat[0:3], mat[4:7], mat[8:11]])
    return np.array(out, dtype=np.float32)


def blended(surface: Surface, rots: np.ndarray) -> np.ndarray:
    return np.einsum("vk,vkij->vij", surface.weights, rots[surface.joints])


def batch_vertices(surface: Surface) -> np.ndarray:
    """Each vertex's batch (the last that draws it; -1 for a vertex no bumped triangle uses)."""
    batch_of_vertex = np.full(len(surface.positions), -1, dtype=np.int64)
    for triangle, batch in enumerate(surface.batch_of):
        batch_of_vertex[surface.triangles[triangle]] = batch
    return batch_of_vertex


def average_rotation(matrices: np.ndarray) -> np.ndarray:
    """The rotation nearest the sum of 'matrices' (the orthogonal factor of its polar decomposition)."""
    u, _, vt = np.linalg.svd(matrices.sum(axis=0))
    rotation = u @ vt
    if np.linalg.det(rotation) < 0:
        u[:, -1] *= -1.0
        rotation = u @ vt
    return rotation


def light_joint_error(surfaces: list, model: mr.Model, anim: mr.Anim) -> tuple:
    """Over the anim's samples, each bumped vertex's angle between its normal skinned as id blends it and
    turned by one rotation for its whole batch: the batch's light joint's, and the average of every
    vertex's blended rotation in the batch (what the EE could compute per batch instead)."""
    single, average, cut = [], [], []
    length = mr.anim_length(anim)
    for sample in range(ANIM_SAMPLES):
        rots = rotations(model, mr.pose_joints(model, anim, int(length * sample / ANIM_SAMPLES)))
        for surface in surfaces:
            blend = blended(surface, rots)
            true = normalize(np.einsum("vij,vj->vi", blend, surface.normals))
            batch_of_vertex = batch_vertices(surface)
            used = batch_of_vertex >= 0
            light = np.array(surface.batch_light)[batch_of_vertex[used]]
            approx = np.einsum("vij,vj->vi", rots[light], surface.normals[used])
            single.append(angles(true[used], approx))
            means = {batch: average_rotation(blend[batch_of_vertex == batch]) for batch in np.unique(batch_of_vertex[used])}
            mean_rots = np.array([means[batch] for batch in batch_of_vertex[used]])
            average.append(angles(true[used], np.einsum("vij,vj->vi", mean_rots, surface.normals[used])))
            corners = surface.triangles.ravel()
            groups = np.repeat(triangle_joints(surface), 3)
            cut.append(angles(true[corners], np.einsum("vij,vj->vi", rots[groups], surface.normals[corners])))
    if not single:
        return np.zeros(0), np.zeros(0), np.zeros(0)
    return np.concatenate(single), np.concatenate(average), np.concatenate(cut)


def triangle_joints(surface: Surface) -> np.ndarray:
    """Each triangle's joint if the cook cut batches by joint: the largest weight sum over its corners."""
    sums = np.zeros((len(surface.triangles), int(surface.joints.max()) + 1), dtype=np.float32)
    for corner in range(3):
        vertices = surface.triangles[:, corner]
        for slot in range(4):
            np.add.at(sums, (np.arange(len(surface.triangles)), surface.joints[vertices, slot]), surface.weights[vertices, slot])
    return np.argmax(sums, axis=1)


def joint_cut_batches(surface: Surface) -> int:
    """About how many batches the surface would take cut by joint: each joint's vertices in batches of 36."""
    groups = triangle_joints(surface)
    return sum(-(-len(np.unique(surface.triangles[groups == joint])) // 36) for joint in np.unique(groups))


# ------------------------------------------------------------------------------------------------
# The render: today, the palette and the exact normal map, posed and lit
# ------------------------------------------------------------------------------------------------

def shade(normals: np.ndarray, light: np.ndarray) -> np.ndarray:
    return (1.0 - LIGHT_STRENGTH) + LIGHT_STRENGTH * LIGHT_GAIN * np.maximum(normals @ light, 0.0)


def render(item: Item, surfaces: list, materials: dict, fitted: dict, model: mr.Model, joints: list) -> Image.Image:
    rots = rotations(model, joints)
    inverted = [mr.multiply(joints[j], model.inverted[j]) for j in range(len(model.parents))]
    mats = np.array([[m[0:4], m[4:8], m[8:12]] for m in inverted], dtype=np.float32)
    view = normalize(np.array(item.view, dtype=np.float32))
    right = normalize(np.cross(view, np.array(item.up, dtype=np.float32)))
    up = np.cross(right, view)
    light = normalize(np.array(item.light, dtype=np.float32))
    posed = []
    for surface in surfaces:
        skin = np.einsum("vk,vkij->vij", surface.weights, mats[surface.joints])
        world = np.einsum("vij,vj->vi", skin[:, :, :3], surface.positions) + skin[:, :, 3]
        posed.append((world, blended(surface, rots)))
    points = np.concatenate([world for world, _ in posed])
    sx, sy = points @ right, points @ up
    scale = (PANEL - 16) / max(sx.max() - sx.min(), sy.max() - sy.min())
    cx, cy = (sx.max() + sx.min()) / 2, (sy.max() + sy.min()) / 2
    depth = np.full((PANEL, PANEL), np.inf, dtype=np.float32)
    owner = np.full((PANEL, PANEL, 2), -1, dtype=np.int64)
    bary_image = np.zeros((PANEL, PANEL, 3), dtype=np.float32)
    for surface_index, (world, _) in enumerate(posed):
        px = (world @ right - cx) * scale + PANEL / 2
        py = PANEL / 2 - (world @ up - cy) * scale
        pz = world @ view
        for triangle, corners in enumerate(surfaces[surface_index].triangles):
            x, y, z = px[corners], py[corners], pz[corners]
            area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0])
            if abs(area) < 1e-9:
                continue
            x0, x1 = max(int(x.min()), 0), min(int(x.max()) + 1, PANEL - 1)
            y0, y1 = max(int(y.min()), 0), min(int(y.max()) + 1, PANEL - 1)
            if x1 < x0 or y1 < y0:
                continue
            gx, gy = np.meshgrid(np.arange(x0, x1 + 1), np.arange(y0, y1 + 1))
            qx, qy = gx + 0.5, gy + 0.5
            w0 = ((x[1] - qx) * (y[2] - qy) - (y[1] - qy) * (x[2] - qx)) / area
            w1 = ((x[2] - qx) * (y[0] - qy) - (y[2] - qy) * (x[0] - qx)) / area
            w2 = 1.0 - w0 - w1
            inside = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
            zq = w0 * z[0] + w1 * z[1] + w2 * z[2]
            nearer = inside & (zq < depth[gy, gx])
            depth[gy[nearer], gx[nearer]] = zq[nearer]
            owner[gy[nearer], gx[nearer]] = (surface_index, triangle)
            bary_image[gy[nearer], gx[nearer]] = np.stack([w0[nearer], w1[nearer], w2[nearer]], axis=-1)
    panels = [np.full((PANEL, PANEL, 3), 40.0, dtype=np.float32) for _ in range(6)]
    for surface_index, surface in enumerate(surfaces):
        material = materials[surface.mesh.material]
        fits, palette = fitted[surface.mesh.material]
        ys, xs = np.nonzero(owner[..., 0] == surface_index)
        if len(ys) == 0:
            continue
        triangles = owner[ys, xs, 1]
        bary = bary_image[ys, xs]
        corners = surface.triangles[triangles]
        uv = np.einsum("pk,pkj->pj", bary, surface.uvs[corners])
        tx = np.floor(uv[:, 0] * material.width).astype(int) % material.width
        ty = np.floor(uv[:, 1] * material.height).astype(int) % material.height
        texels = ty * material.width + tx
        diffuse = material.diffuse.reshape(-1, 3)[texels]
        cavity = material.cavity.ravel()[texels]
        # Exact: the texel's normal map through the interpolated bind-pose frame, skinned as id blends it.
        n = normalize(np.einsum("pk,pkj->pj", bary, surface.normals[corners]))
        t = np.einsum("pk,pkj->pj", bary, surface.tangents[corners])
        t = normalize(t - n * (t * n).sum(axis=-1, keepdims=True))
        b = np.cross(n, t) * surface.signs[corners[:, 0]][:, None]
        local = material.normal.reshape(-1, 3)[texels]
        bind = normalize(local[:, :1] * t + local[:, 1:2] * b + local[:, 2:] * n)
        skinning = np.einsum("pk,pkij->pij", bary, posed[surface_index][1][corners])
        exact = normalize(np.einsum("pij,pj->pi", skinning, bind))
        # The palette: the texel's entry, back through its batch's fit, turned by the batch's light joint.
        batches = surface.batch_of[triangles]
        keys = [triangle_key(surface, int(triangle)) for triangle in triangles]
        matrices = np.array([fits[key].matrix if key in fits else np.eye(3) for key in keys], dtype=np.float32)
        layers = np.array([fits[key].layer if key in fits else 0 for key in keys], dtype=np.int64)
        # The GS filters after the lookup: the light of the four nearest texels' entries, bilinear.
        light_rots = rots[np.array(surface.batch_light)[batches]]
        fu, fv = uv[:, 0] * material.width - 0.5, uv[:, 1] * material.height - 0.5
        x0, y0 = np.floor(fu).astype(int), np.floor(fv).astype(int)
        total, weight_sum = np.zeros(len(ys)), np.zeros(len(ys))
        for corner in range(4):
            cx = (x0 + (corner & 1)) % material.width
            cy = (y0 + (corner >> 1)) % material.height
            weight = np.where(corner & 1, fu - x0, 1.0 - (fu - x0)) * np.where(corner >> 1, fv - y0, 1.0 - (fv - y0))
            labels = palette.labels[layers * material.width * material.height + cy * material.width + cx]
            entry = palette.centroids[np.maximum(labels, 0)]
            pal = np.einsum("pij,pj->pi", light_rots, np.einsum("pji,pj->pi", matrices, entry))
            value = shade(pal, light) / (1.0 if OPTIONS["unbaked"] else palette.cavity[np.maximum(labels, 0)])
            weight = np.where(labels >= 0, weight, 0.0)
            total += weight * value
            weight_sum += weight
        nearest = palette.labels[layers * material.width * material.height + texels]
        direct = np.einsum("pij,pj->pi", light_rots, np.einsum("pji,pj->pi", matrices, palette.centroids[np.maximum(nearest, 0)]))
        error = np.where(nearest >= 0, angles(direct, exact), 90.0)
        shade_exact = shade(exact, light)[:, None]
        shade_pal = np.where(weight_sum > 0, total / np.maximum(weight_sum, 1e-9), shade(exact, light) / cavity)[:, None]
        if OPTIONS["unbaked"]:
            # The bumped material's diffuse cooked without the cavity bake: the palette carries all the shading.
            shade_pal = shade_pal / cavity[:, None]
        panels[0][ys, xs] = diffuse * cavity[:, None]
        panels[1][ys, xs] = diffuse * cavity[:, None] * shade_pal
        panels[2][ys, xs] = diffuse * shade_exact
        panels[3][ys, xs] = 128.0 * shade_pal * cavity[:, None]
        panels[4][ys, xs] = 128.0 * shade_exact
        heat = np.clip(error / 30.0, 0.0, 1.0)[:, None]
        panels[5][ys, xs] = np.array([255.0, 255.0, 255.0]) * (1.0 - heat) * 0.5 + np.array([255.0, 40.0, 0.0]) * heat
    top = np.concatenate([panels[0], panels[1], panels[2]], axis=1)
    bottom = np.concatenate([panels[5], panels[3], panels[4]], axis=1)
    return Image.fromarray(np.clip(np.concatenate([top, bottom], axis=0), 0, 255).astype(np.uint8), "RGB")


# ------------------------------------------------------------------------------------------------
# The run
# ------------------------------------------------------------------------------------------------

def load_anim(item: Item, name: str) -> mr.Anim:
    folder = str(Path(item.mesh).parent)
    return mr.parse_anim(read_data(mr.generated_anim(f"{folder}/{name}.md5anim")))


def measure(names: list, images: Path | None) -> dict:
    report = json.loads(TEXTURES_REPORT.read_text())
    materials, loaded, declarations = {}, [], {}
    for name in names:
        item = ITEMS[name]
        model = mr.parse_mesh(read_data(mr.generated_mesh(item.mesh)))
        skin = d3sk.load(SKINS / Path(item.mesh).with_suffix(".d3sk"))
        for record in skin.surfaces:
            if record.material not in materials:
                materials[record.material] = load_material(record.material, report, declarations)
        loaded.append((item, model, load_surfaces(item, model, skin, materials)))
    result = {"materials": {}, "meshes": {}}
    fitted = {}
    for material_name, material in sorted(materials.items()):
        if material is None:
            continue
        surfaces = [surface for _, _, group in loaded for surface in group if surface.mesh.material == material_name]
        fits, reference, claimed = fit_batches(surfaces, material)
        palette = build_palette(reference, claimed, material)
        residuals = np.concatenate([fit.residuals for fit in fits]) if fits else np.zeros(0)
        end_to_end = []
        for fit in fits:
            entry = palette.centroids[palette.labels[fit.layer * material.width * material.height + fit.texels]]
            end_to_end.append(angles(fit.normals, entry @ fit.matrix))
        end_to_end = np.concatenate(end_to_end)
        ids = np.flatnonzero(claimed)
        quantisation = angles(reference[ids], palette.centroids[palette.labels[ids]])
        tangent = material.normal.reshape(-1, 3)[ids % (material.width * material.height)]
        tangent_centroids = spherical_kmeans(tangent, PALETTE_SIZE)
        tangent_error = angles(tangent, tangent_centroids[np.argmax(tangent @ tangent_centroids.T, axis=1)])
        result["materials"][material_name] = {
            "size": [material.width, material.height],
            "meshes": sorted({surface.item.name for surface in surfaces}),
            "batches": len({fit.key[:3] for fit in fits}),
            "split": len(fits) - len({fit.key[:3] for fit in fits}),
            "reflected": sum(1 for fit in fits if np.linalg.det(fit.matrix) < 0),
            "layers": 1 + max(fit.layer for fit in fits),
            "vram_bytes": layer_bytes(claimed, material),
            "texels": int(claimed.sum()),
            "fit": stats(residuals),
            "palette": stats(quantisation),
            "tangent_palette": stats(tangent_error),
            "texel_error": stats(end_to_end),
            "worst_batches": sorted(((float(fit.residuals.mean()), fit.overlap) for fit in fits if len(fit.residuals)), reverse=True)[:3],
        }
        fitted[material_name] = ({fit.key: fit for fit in fits}, palette)
    for item, model, surfaces in loaded:
        entry = {"anims": {}}
        for anim_name in item.anims:
            single, average, cut = light_joint_error(surfaces, model, load_anim(item, anim_name))
            entry["anims"][anim_name] = {"light_joint": stats(single), "batch_average": stats(average), "joint_cut": stats(cut)}
        entry["batches"] = sum(surface.mesh.batch_count for surface in surfaces)
        entry["joint_cut_batches"] = sum(joint_cut_batches(surface) for surface in surfaces)
        result["meshes"][item.name] = entry
        if images is not None and surfaces:
            images.mkdir(parents=True, exist_ok=True)
            joints = mr.pose_joints(model, None, 0)
            if item.anims:
                anim = load_anim(item, item.anims[-1])
                joints = mr.pose_joints(model, anim, mr.anim_length(anim) // 2)
            image = render(item, surfaces, materials, fitted, model, joints)
            image.save(images / f"bump-preview-{item.name}.png")
    return result


def format_report(result: dict) -> str:
    lines = ["| Material | Size | Meshes | Layers (VRAM) | Batches (split, reflected) | Fit residual mean / p99 | Palette mean / p99 | Tangent-space palette mean / p99 | Texel error mean / p99 / max |",
             "| --- | --- | --- | --- | --- | --- | --- | --- | --- |"]
    for name, entry in result["materials"].items():
        lines.append(f"| `{name}` | {entry['size'][0]} x {entry['size'][1]} | {', '.join(entry['meshes'])} | {entry['layers']} ({entry['vram_bytes'] // 1024} KB) | {entry['batches']} ({entry['split']}, {entry['reflected']}) | "
                     f"{entry['fit']['mean']:.1f}° / {entry['fit']['p99']:.1f}° | {entry['palette']['mean']:.1f}° / {entry['palette']['p99']:.1f}° | "
                     f"{entry['tangent_palette']['mean']:.1f}° / {entry['tangent_palette']['p99']:.1f}° | "
                     f"{entry['texel_error']['mean']:.1f}° / {entry['texel_error']['p99']:.1f}° / {entry['texel_error']['max']:.0f}° |")
    lines += ["", "| Mesh | Anim | Light joint: mean / p99 / max | Batch average: mean / p99 / max | Cut by joint: mean / p99 / max |",
              "| --- | --- | --- | --- | --- |"]
    for name, entry in result["meshes"].items():
        for anim, value in entry["anims"].items():
            one, mean, cut = value["light_joint"], value["batch_average"], value["joint_cut"]
            lines.append(f"| {name} | {anim} | {one['mean']:.1f}° / {one['p99']:.1f}° / {one['max']:.0f}° | "
                         f"{mean['mean']:.1f}° / {mean['p99']:.1f}° / {mean['max']:.0f}° | "
                         f"{cut['mean']:.1f}° / {cut['p99']:.1f}° / {cut['max']:.0f}° |")
    lines += ["", "| Mesh | Bumped batches today | Cut by joint (estimate) |", "| --- | --- | --- |"]
    for name, entry in result["meshes"].items():
        lines.append(f"| {name} | {entry['batches']} | {entry['joint_cut_batches']} |")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("items", nargs="*", default=list(ITEMS), choices=list(ITEMS), help="meshes to measure (all by default)")
    parser.add_argument("--images", type=Path, help="write each mesh's render (today, palette, exact) here")
    parser.add_argument("--json", type=Path, help="write the measurements here")
    parser.add_argument("--plain", action="store_true", help="each texel's nearest entry, not error-diffused indices")
    parser.add_argument("--baked", action="store_true", help="keep the cavity bake in the diffuse and divide it out per entry")
    parser.add_argument("--fit-percentile", type=float, default=90.0, help="the fit residual percentile FIT_LIMIT holds")
    args = parser.parse_args()
    OPTIONS["dither"] = not args.plain
    OPTIONS["fit_percentile"] = args.fit_percentile
    OPTIONS["unbaked"] = not args.baked
    result = measure(args.items, args.images)
    print(format_report(result))
    if args.json is not None:
        args.json.write_text(json.dumps(result, indent=2) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
