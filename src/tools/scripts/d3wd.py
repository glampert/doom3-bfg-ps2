#!/usr/bin/env python3
# ================================================================================================
# File: d3wd.py
# Brief: Read the records of a cooked D3WD world (src/tools/assets/world.h) that scripts need: the
# areas' batch ranges, each batch's header and VIF packet, the vertices and triangles a packet
# draws, the switchable lights' layers and the ambient probes. The C++ readers validate the file; this one only checks the magic and the section table.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

from collections import namedtuple
import math
from pathlib import Path
import struct

MAGIC = 0x44573344
HEADER_BYTES = 32
SECTION_COUNT = 15
# Section order (world.h's D3wdSection).
STRINGS, MATERIALS, AREAS, SURFACES, BATCHES, ENTITIES, LAYERS, GUIS, PROBES, PACKETS = 0, 1, 2, 3, 7, 10, 11, 12, 13, 14
ENTITY_DRAWN = 2
FLAG_INDEXED_STRIPS = 1 << 4
FLAG_LAYER = 1 << 5
LAYER_SHIFT = 16
NO_LIGHTMAP = 0xFFFF
VERTEX_QWORDS = 4

# An area's batches: its surfaces' first, then its last 'layer_batches' the layers'.
Area = namedtuple("Area", "first_batch batch_count layer_batches")
Surface = namedtuple("Surface", "area first_batch batch_count")
# A merged or drawn entity: a drawn one's rest pose (a model point p lands at origin + p[i] * axis[i])
# and its surfaces in its area.
Entity = namedtuple("Entity", "name model flags origin axis area first_surface surface_count")
Batch = namedtuple("Batch", "flags vertex_count packet_offset packet_qwords index_count material lightmap_page")
# A decoded vertex: world position, texture UV, lightmap UV (0..1 of its page), RGBA bytes.
Vertex = namedtuple("Vertex", "position uv lightmap color")
# A layer of switchable lights: its class (1 animated, 2 switched, 3 sound), its lights' names and
# the colour each was baked with.
Layer = namedtuple("Layer", "light_class lights colors")
# An entity GUI's surface: its entity, which of its GUIs (1-3) and the rows from the GUI's 640x480 to
# the entity's model (a GUI point (x, y) lands at x * rows[0] + y * rows[1] + rows[3]).
Gui = namedtuple("Gui", "entity gui rows")
# An area's ambient probes: cell (x, y, z) stands at origin + spacing x (x, y, z); each probe's cell,
# its static light (RGB bytes, 128 = 1.0) and its layers' shares ((layer, RGB) pairs). 'fallback'
# lights an entity in an area without probes.
ProbeGrid = namedtuple("ProbeGrid", "origin spacing fallback probes")
Probe = namedtuple("Probe", "cell color layers")


class World:
    def __init__(self, data: bytes):
        magic, _, header_bytes, sections = struct.unpack_from("<IHHH", data, 0)
        if magic != MAGIC or header_bytes != HEADER_BYTES or sections != SECTION_COUNT:
            raise ValueError("not a D3WD file")
        directory = [struct.unpack_from("<IIII", data, HEADER_BYTES + 16 * index) for index in range(SECTION_COUNT)]
        self.lightmap_pages, = struct.unpack_from("<I", data, 24)
        strings = data[directory[STRINGS][0]:directory[STRINGS][0] + directory[STRINGS][1]]
        self.materials = []
        for index in range(directory[MATERIALS][2]):
            offset, length = struct.unpack_from("<II", data, directory[MATERIALS][0] + 8 * index)
            self.materials.append(strings[offset:offset + length].decode("latin1"))
        self.areas = []
        for index in range(directory[AREAS][2]):
            first, count, _, layers = struct.unpack_from("<IIII", data, directory[AREAS][0] + 64 * index + 48)
            self.areas.append(Area(first, count, layers))
        self.surfaces = [Surface(*struct.unpack_from("<III", data, directory[SURFACES][0] + 64 * index + 28))
                         for index in range(directory[SURFACES][2])]
        self.entities = []
        names = data[directory[ENTITIES][0]:directory[ENTITIES][0] + directory[ENTITIES][1]]

        def name(offset: int) -> str:
            return names[offset:names.index(b"\0", offset)].decode("latin1")

        for index in range(directory[ENTITIES][2]):
            values = struct.unpack_from("<4I12f4I", names, 80 * index)
            self.entities.append(Entity(name(values[0]), name(values[1]), values[2], values[4:7],
                                        (values[7:10], values[10:13], values[13:16]), *values[16:19]))
        self.batches = []
        for index in range(directory[BATCHES][2]):
            at = directory[BATCHES][0] + 64 * index
            flags, = struct.unpack_from("<I", data, at + 12)
            vertices, = struct.unpack_from("<I", data, at + 28)
            offset, qwords = struct.unpack_from("<II", data, at + 48)
            material, page, indices = struct.unpack_from("<HHH", data, at + 56)
            self.batches.append(Batch(flags, vertices, offset, qwords, indices, material, page))
        self.packets = data[directory[PACKETS][0]:directory[PACKETS][0] + directory[PACKETS][1]]
        section = data[directory[LAYERS][0]:directory[LAYERS][0] + directory[LAYERS][1]]
        count = directory[LAYERS][2]
        records = [struct.unpack_from("<IIII", section, 16 * index) for index in range(count)]
        self.layers = []
        for first, lights, light_class, _ in records:
            names, colors = [], []
            for light in range(first, first + lights):
                offset, *color = struct.unpack_from("<I3f", section, 16 * count + 16 * light)
                names.append(section[offset:section.index(b"\0", offset)].decode("latin1"))
                colors.append(tuple(color))
            self.layers.append(Layer(light_class, names, colors))
        section = data[directory[GUIS][0]:directory[GUIS][0] + directory[GUIS][1]]
        self.guis = []
        for index in range(directory[GUIS][2]):
            offset, gui, *values = struct.unpack_from("<II12f", section, 64 * index)
            name = section[offset:section.index(b"\0", offset)].decode("latin1")
            self.guis.append(Gui(name, gui, tuple(tuple(values[row * 3:row * 3 + 3]) for row in range(4))))
        section = data[directory[PROBES][0]:directory[PROBES][0] + directory[PROBES][1]]
        grids, probes, _, _ = struct.unpack_from("<4I", section, 0)
        probes_at = 16 + 32 * grids
        shares_at = probes_at + 16 * probes
        self.probes = []
        for index in range(grids):
            *origin, spacing, first, count = struct.unpack_from("<4f2I", section, 16 + 32 * index)
            fallback = tuple(section[16 + 32 * index + 24:16 + 32 * index + 27])
            records = []
            for probe in range(first, first + count):
                key, r, g, b, shares, first_share = struct.unpack_from("<I4BI", section, probes_at + 16 * probe)
                layers = []
                for share in range(first_share, first_share + shares):
                    layer, *color = struct.unpack_from("<H3B", section, shares_at + 8 * share)
                    layers.append((layer, tuple(color)))
                records.append(Probe((key & 0x7FF, (key >> 11) & 0x7FF, key >> 22), (r, g, b), layers))
            self.probes.append(ProbeGrid(tuple(origin), spacing, fallback, records))

    def ambient_light(self, area: int | None, point: tuple, levels: dict | None = None) -> tuple:
        """world.h's AmbientLight: the probes of 'area' around 'point' blended trilinearly over the
        corners that have one (each with its layers' shares at 'levels', layer: 0-32 steps), else the
        area's nearest probe, else its fallback; 1.0 without probes. Returns (rgb, corners, nearest,
        fallback), rgb in 128 = 1.0 clipped to 255 (the EE rounds in single precision: allow one)."""
        if not self.probes or area is None or not 0 <= area < len(self.probes):
            return (128, 128, 128), 0, False, True
        grid = self.probes[area]
        if not grid.probes:
            return grid.fallback, 0, False, True
        by_cell = {probe.cell: probe for probe in grid.probes}

        def light(probe):
            rgb = list(map(float, probe.color))
            for layer, color in probe.layers:
                scale = (levels or {}).get(layer, 0) / 32.0
                rgb = [value + scale * share for value, share in zip(rgb, color)]
            return rgb

        cell = [(point[axis] - grid.origin[axis]) / grid.spacing for axis in range(3)]
        base = [math.floor(value) for value in cell]
        fraction = [value - floor for value, floor in zip(cell, base)]
        total, weights, corners = [0.0, 0.0, 0.0], 0.0, 0
        for corner in range(8):
            at = tuple(base[axis] + ((corner >> axis) & 1) for axis in range(3))
            probe = by_cell.get(at)
            if probe is None:
                continue
            weight = 1.0
            for axis in range(3):
                weight *= fraction[axis] if (corner >> axis) & 1 else 1.0 - fraction[axis]
            total = [value + weight * channel for value, channel in zip(total, light(probe))]
            weights += weight
            corners += 1
        nearest = False
        if corners == 0 or weights <= 0.0:
            best = min(grid.probes, key=lambda probe: sum((probe.cell[axis] - cell[axis]) ** 2 for axis in range(3)))
            total, weights, nearest = light(best), 1.0, True
        rgb = tuple(min(255, int(value / weights + 0.5)) for value in total)
        return rgb, corners, nearest, False

    def packet(self, batch: Batch) -> bytes:
        return self.packets[batch.packet_offset:batch.packet_offset + 16 * batch.packet_qwords]

    def vertices(self, batch: Batch) -> list:
        """The batch's vertices as its packet unpacks them (world.h's layout), in stream order."""
        packet = self.packet(batch)
        words = struct.unpack_from(f"<{len(packet) // 4}I", packet)
        offset = struct.unpack_from("<3f", packet, 8)
        scale, uv_scale, uv_s, uv_t = struct.unpack_from("<4f", packet, 24)
        at = 10
        if batch.flags & FLAG_INDEXED_STRIPS:
            # Four u16 entries a qword: two words each.
            at += 1 + 2 * int(words[5])
        at += 2
        count = batch.vertex_count
        positions = struct.unpack_from(f"<{count * 4}h", packet, at * 4)
        at += 1 + count * 2
        uvs = struct.unpack_from(f"<{count * 4}h", packet, at * 4)
        at += 1 + count * 2
        colors = packet[at * 4:at * 4 + count * 4]
        out = []
        for index in range(count):
            p = positions[index * 4:index * 4 + 3]
            q = uvs[index * 4:index * 4 + 4]
            out.append(Vertex(tuple(p[axis] * scale + offset[axis] for axis in range(3)), (q[0] * uv_scale + uv_s, q[1] * uv_scale + uv_t),
                              (q[2] / 4096.0, q[3] / 4096.0), tuple(colors[index * 4:index * 4 + 4])))
        return out

    def triangles(self, batch: Batch) -> list:
        """The batch's triangles as vertex index triples in id's winding (world.h's strip rule)."""
        packet = self.packet(batch)
        if not batch.flags & FLAG_INDEXED_STRIPS:
            # Plain strips: the ADC flag rides in position w.
            count = batch.vertex_count
            # STCYCL, the header unpack and its 8 words, STCYCL 4,1 and the position unpack: word 12.
            positions = struct.unpack_from(f"<{count * 4}h", packet, 12 * 4)
            entries = [index | (0x80 if positions[index * 4 + 3] == -32768 else 0) for index in range(count)]
        else:
            qwords, = struct.unpack_from("<I", packet, 20)
            base = 2 + qwords
            raw = struct.unpack_from(f"<{batch.index_count}H", packet, 11 * 4)
            entries = [((entry & 0x7FFF) - base) // VERTEX_QWORDS | (0x80 if entry & 0x8000 else 0) for entry in raw]
        # world.cpp's WalkStrips: ADC opens a strip (its first two entries); triangle k of a strip
        # is (k, k+1, k+2) for even k, (k+1, k, k+2) for odd k.
        triangles = []
        window = [0, 0]
        run = 0
        for entry in entries:
            vertex = entry & 0x7F
            if entry & 0x80:
                run = 2 if run == 1 else 1
            elif run >= 2:
                triangles.append((window[0], window[1], vertex) if run % 2 == 0 else (window[1], window[0], vertex))
                run += 1
            window = [window[1], vertex]
        return triangles

    def entity_batches(self, entity: Entity) -> range:
        """A drawn entity's batches: its surfaces', contiguous in its area."""
        last = self.surfaces[entity.first_surface + entity.surface_count - 1]
        return range(self.surfaces[entity.first_surface].first_batch, last.first_batch + last.batch_count)

    def area_batches(self, areas) -> int:
        """The areas' base batches (their layers' left out)."""
        return sum(self.areas[area].batch_count - self.areas[area].layer_batches for area in areas)

    def base_batches(self, area: int) -> range:
        record = self.areas[area]
        return range(record.first_batch, record.first_batch + record.batch_count - record.layer_batches)

    def layer_batches(self, area: int) -> range:
        record = self.areas[area]
        return range(record.first_batch + record.batch_count - record.layer_batches, record.first_batch + record.batch_count)

    @staticmethod
    def batch_layer(batch: Batch) -> int | None:
        return batch.flags >> LAYER_SHIFT if batch.flags & FLAG_LAYER else None

    def indexed(self) -> bool:
        return all(batch.flags & FLAG_INDEXED_STRIPS for batch in self.batches)


def load(path: Path) -> World:
    return World(Path(path).read_bytes())
