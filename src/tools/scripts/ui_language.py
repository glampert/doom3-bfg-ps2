#!/usr/bin/env python3
# ================================================================================================
# File: ui_language.py
# Brief: Cook the English dictionary (strings/english.lang) into the PS2's UILG file: a hash index the
# EE keeps resident and pages of key and value records it reads on demand.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

"""The layout is src/ps2/ui/language_format.h's. A file is a 48-byte header, the index (one 8-byte
entry a key: its hash, page and offset, sorted by hash), zeros to a 64-byte boundary, then whole
pages. Records keep file order, each the key as written and the decoded value (UTF-8), both
NUL-terminated, and never cross a page; zeros fill each page's end. A key's hash is FNV-1a over the
key with ASCII letters lowered, since idLangDict compares keys without case. Staging cooks the
dictionary (stage_retail_ui.movie_resources), and the movie profile records its length, checksum
and entry count.
"""

import struct

from ui_font import language_records

MAGIC = 0x474C4955
VERSION = 1
HEADER_BYTES = 48
PAGES_ALIGNMENT = 64
PAGE_BYTES = 8192
MIN_PAGE_BYTES = 1024
MAX_PAGE_BYTES = 16384
MAX_ENTRIES = 16384
MAX_KEY_BYTES = 255
ENTRY = struct.Struct("<IHH")
HEADER = struct.Struct("<12I")


def key_hash(key: str) -> int:
    value = 2166136261
    for byte in key.encode("ascii"):
        if 65 <= byte <= 90:
            byte += 32
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return value


def _check_key(key: str) -> None:
    raw = key.encode("ascii", "replace")
    if (len(raw) < 2 or len(raw) > MAX_KEY_BYTES or not key.isascii() or raw[0] != ord("#") or
            any(byte <= 32 or byte >= 127 for byte in raw)):
        raise ValueError("language key outside the cooked dictionary's key alphabet")


def cook_language(data: bytes, page_bytes: int = PAGE_BYTES) -> bytes:
    """The UILG image of an English .lang file, which inspect_language must admit without duplicates."""
    if page_bytes & (page_bytes - 1) or not MIN_PAGE_BYTES <= page_bytes <= MAX_PAGE_BYTES:
        raise ValueError("cooked dictionary page size must be a power of two in range")
    records = language_records(data)
    if not 1 <= len(records) <= MAX_ENTRIES:
        raise ValueError("cooked dictionary entry count out of range")
    keys = set()
    pages = [bytearray()]
    entries = []
    for key, value in records:
        _check_key(key)
        if key.lower() in keys:
            raise ValueError("cooked dictionary keys must be unique without case")
        keys.add(key.lower())
        record = key.encode("ascii") + b"\0" + value.encode("utf-8") + b"\0"
        if record.count(0) != 2 or len(record) > page_bytes:
            raise ValueError("cooked dictionary record does not fit a page")
        if len(pages[-1]) + len(record) > page_bytes:
            pages.append(bytearray())
        entries.append((key_hash(key), len(pages) - 1, len(pages[-1])))
        pages[-1] += record
    if len(pages) > 0xFFFF:
        raise ValueError("cooked dictionary has too many pages")
    # Stable: keys sharing a hash keep file order, and the EE compares each one's key.
    entries.sort(key=lambda entry: entry[0])
    index = HEADER_BYTES + len(entries) * ENTRY.size
    pages_offset = -(-index // PAGES_ALIGNMENT) * PAGES_ALIGNMENT
    file_bytes = pages_offset + len(pages) * page_bytes
    output = bytearray(HEADER.pack(MAGIC, VERSION, HEADER_BYTES, len(entries), page_bytes, len(pages), HEADER_BYTES,
                                   pages_offset, file_bytes, 0, 0, 0))
    for entry in entries:
        output += ENTRY.pack(*entry)
    output += bytes(pages_offset - len(output))
    for page in pages:
        output += page + bytes(page_bytes - len(page))
    return bytes(output)


def read_language(data: bytes) -> dict:
    """A cooked dictionary's entries, {lowered key: (key, value)}, checked as the EE admits it."""
    if len(data) < HEADER_BYTES:
        raise ValueError("cooked dictionary truncated")
    words = HEADER.unpack_from(data)
    magic, version, header_bytes, count, page_bytes, page_count, index_offset, pages_offset, file_bytes = words[:9]
    index = HEADER_BYTES + count * ENTRY.size
    if (magic != MAGIC or version != VERSION or header_bytes != HEADER_BYTES or index_offset != HEADER_BYTES or
            any(words[9:]) or not 1 <= count <= MAX_ENTRIES or page_bytes & (page_bytes - 1) or
            not MIN_PAGE_BYTES <= page_bytes <= MAX_PAGE_BYTES or not 1 <= page_count <= 0xFFFF or
            pages_offset != -(-index // PAGES_ALIGNMENT) * PAGES_ALIGNMENT or
            file_bytes != len(data) or file_bytes != pages_offset + page_count * page_bytes or any(data[index:pages_offset])):
        raise ValueError("cooked dictionary header invalid")
    entries = [ENTRY.unpack_from(data, HEADER_BYTES + number * ENTRY.size) for number in range(count)]
    if any(entries[number][0] < entries[number - 1][0] for number in range(1, count)):
        raise ValueError("cooked dictionary index unsorted")
    named = {(page, offset): hash_value for hash_value, page, offset in entries}
    if len(named) != count:
        raise ValueError("cooked dictionary index names a record twice")
    result = {}
    for page in range(page_count):
        start = pages_offset + page * page_bytes
        raw = data[start:start + page_bytes]
        cursor = 0
        while cursor < page_bytes and raw[cursor]:
            key_end = raw.find(b"\0", cursor)
            value_end = raw.find(b"\0", key_end + 1) if key_end >= 0 else -1
            if value_end < 0:
                raise ValueError("cooked dictionary record runs off its page")
            key = raw[cursor:key_end].decode("ascii")
            _check_key(key)
            if named.pop((page, cursor), None) != key_hash(key) or key.lower() in result:
                raise ValueError("cooked dictionary record not named by its key's entry")
            result[key.lower()] = (key, raw[key_end + 1:value_end].decode("utf-8"))
            cursor = value_end + 1
        if any(raw[cursor:]):
            raise ValueError("cooked dictionary page padding is not zero")
    if named:
        raise ValueError("cooked dictionary index names a missing record")
    return result


def first_value_offset(data: bytes) -> int:
    """The file offset of the first byte of the first non-empty value, for tamper tests."""
    words = HEADER.unpack_from(data)
    page_bytes, page_count, pages_offset = words[4], words[5], words[7]
    for page in range(page_count):
        start = pages_offset + page * page_bytes
        cursor = start
        while data[cursor]:
            value = data.index(b"\0", cursor) + 1
            end = data.index(b"\0", value)
            if end > value:
                return value
            cursor = end + 1
    raise ValueError("cooked dictionary has no value to tamper with")
