#!/usr/bin/env python3
# ================================================================================================
# File: d3sk.py
# Brief: Read the records of a cooked D3SK skinned mesh (src/ps2/renderer/skin_format.h) that scripts
# need: the surfaces' batch ranges, each batch's record and VIF packet, and its vertices' indices in id's
# surface. The C++ reader validates the
# file; this one only checks the magic, the version and the section table.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

from collections import namedtuple
from pathlib import Path
import struct

MAGIC = 0x4B533344
VERSION = 3
# A surface's flags (skin_format.h's kSurface*).
SURFACE_EYEBALL = 1
HEADER_BYTES = 32
SECTION_COUNT = 6
# Section order (skin_format.h's Section).
STRINGS, SURFACES, BATCHES, PALETTE, PACKETS, VERTEX_NUMBERS = range(SECTION_COUNT)
HEADER_QWORDS = 2
VERTEX_QWORDS = 4
PALETTE_JOINT_QWORDS = 3

Surface = namedtuple("Surface", "material mesh first_batch batch_count flags")
Batch = namedtuple("Batch", "packet_offset packet_qwords vertex_count palette_count entry_count first_palette first_vertex")


class Skin:
    def __init__(self, data: bytes):
        magic, version = struct.unpack_from("<II", data, 0)
        if magic != MAGIC or version != VERSION:
            raise ValueError(f"not a D3SK file of version {VERSION}")
        directory = [struct.unpack_from("<IIII", data, HEADER_BYTES + 16 * index) for index in range(SECTION_COUNT)]
        strings = data[directory[STRINGS][0]:directory[STRINGS][0] + directory[STRINGS][1]]
        self.surfaces = []
        for index in range(directory[SURFACES][2]):
            name, mesh, flags, first, count = struct.unpack_from("<IHHII", data, directory[SURFACES][0] + 16 * index)
            self.surfaces.append(Surface(strings[name:strings.index(b"\0", name)].decode("latin1"), mesh, first, count, flags))
        self.batches = []
        for index in range(directory[BATCHES][2]):
            offset, qwords, vertices, palette, entries, _, first_palette = struct.unpack_from("<IHBBHHI", data, directory[BATCHES][0] + 48 * index)
            first_vertex = struct.unpack_from("<I", data, directory[BATCHES][0] + 48 * index + 44)[0]
            self.batches.append(Batch(offset, qwords, vertices, palette, entries, first_palette, first_vertex))
        self.palette = data[directory[PALETTE][0]:directory[PALETTE][0] + directory[PALETTE][1]]
        self.packets = data[directory[PACKETS][0]:directory[PACKETS][0] + directory[PACKETS][1]]
        numbers = directory[VERTEX_NUMBERS]
        self.vertex_numbers = list(struct.unpack_from(f"<{numbers[2]}H", data, numbers[0]))

    def packet(self, batch: Batch) -> bytes:
        return self.packets[batch.packet_offset:batch.packet_offset + 16 * batch.packet_qwords]

    def batch_vertex_numbers(self, batch: Batch) -> list[int]:
        """Each of the batch's vertices' index in id's surface."""
        return self.vertex_numbers[batch.first_vertex:batch.first_vertex + batch.vertex_count]


def palette_base(batch: Batch) -> int:
    """The qword of the batch's palette in its input half (skin_format.h's PaletteBase)."""
    return HEADER_QWORDS + (batch.entry_count + 3) // 4 + VERTEX_QWORDS * batch.vertex_count


def load(path: Path) -> Skin:
    return Skin(Path(path).read_bytes())
