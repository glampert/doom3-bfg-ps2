#!/usr/bin/env python3
# ================================================================================================
# File: test_ui_language.py
# Brief: Check the cooked English dictionary: id's value decoding, the layout the EE admits, key
# hashing without case, and refusal of keys and records the format cannot hold.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

from pathlib import Path
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "src/tools/scripts"))
import ui_language
from ui_font import inspect_language, language_records

LANGUAGE = ('﻿// string table\n{\n'
            '\t"#str_00001"\t"Alpha"\n'
            '\t"#STR_SWF_ACCEPT"\t"Accept"\n'
            '\t"#font_an"\t"ps2_ascii"\n'
            '\t"#str_escape"\t"Line\\nTab\\tQuote\\"Slash\\\\"\n'
            '\t"#str_empty"\t""\n'
            '\t"#str_utf8"\t"snowman ☃"\n'
            '}\n').encode("utf-8")


class CookTests(unittest.TestCase):
    def test_records_keep_key_spelling_and_decode_values_as_id_does(self):
        records = language_records(LANGUAGE)
        self.assertEqual(records[1], ("#STR_SWF_ACCEPT", "Accept"))
        self.assertEqual(dict(records)["#str_escape"], 'Line\nTab\tQuote"Slash\\')
        self.assertEqual([key.lower() for key, _ in records], list(inspect_language(LANGUAGE)["entries"]))

    def test_cooked_file_reads_back_every_value(self):
        cooked = ui_language.cook_language(LANGUAGE, page_bytes=1024)
        entries = ui_language.read_language(cooked)
        self.assertEqual({key: value for key, (_, value) in entries.items()}, inspect_language(LANGUAGE)["entries"])
        self.assertEqual(entries["#str_swf_accept"][0], "#STR_SWF_ACCEPT")
        words = struct.unpack_from("<12I", cooked)
        self.assertEqual(words[:7], (ui_language.MAGIC, 1, 48, 6, 1024, 1, 48))
        self.assertEqual(words[7], 128)
        self.assertEqual(words[8], len(cooked))
        self.assertEqual(ui_language.cook_language(LANGUAGE, page_bytes=1024), cooked)

    def test_index_is_sorted_by_a_hash_that_ignores_case(self):
        self.assertEqual(ui_language.key_hash("#STR_SWF_ACCEPT"), ui_language.key_hash("#str_swf_accept"))
        # FNV-1a 32 of "a" from the standard basis.
        self.assertEqual(ui_language.key_hash("A"), 0xE40C292C)
        cooked = ui_language.cook_language(LANGUAGE, page_bytes=1024)
        hashes = [struct.unpack_from("<I", cooked, 48 + entry * 8)[0] for entry in range(6)]
        self.assertEqual(hashes, sorted(hashes))

    def test_records_fill_pages_without_crossing_them(self):
        text = "{\n" + "".join(f'"#str_{index:05d}" "{"x" * 300}"\n' for index in range(10)) + "}\n"
        cooked = ui_language.cook_language(text.encode("ascii"), page_bytes=1024)
        self.assertEqual(struct.unpack_from("<12I", cooked)[5], 4)
        self.assertEqual(len(ui_language.read_language(cooked)), 10)
        with self.assertRaisesRegex(ValueError, "fit a page"):
            ui_language.cook_language(('{ "#str_big" "' + "x" * 1100 + '" }').encode("ascii"), page_bytes=1024)

    def test_keys_outside_the_format_are_refused(self):
        with self.assertRaisesRegex(ValueError, "alphabet"):
            ui_language.cook_language(b'{ "str_none" "x" }')
        with self.assertRaisesRegex(ValueError, "unique"):
            ui_language.cook_language(b'{ "#str_a" "x" "#STR_A" "y" }')
        with self.assertRaisesRegex(ValueError, "power of two"):
            ui_language.cook_language(LANGUAGE, page_bytes=3000)

    def test_reader_refuses_tampered_layouts(self):
        cooked = bytearray(ui_language.cook_language(LANGUAGE, page_bytes=1024))
        for offset, value in ((0, 0), (40, 1), (len(cooked) - 1, 1), (128, ord("s"))):
            changed = bytearray(cooked)
            changed[offset] = value
            with self.assertRaises(ValueError):
                ui_language.read_language(bytes(changed))
        changed = bytearray(cooked)
        changed[48:56], changed[56:64] = cooked[56:64], cooked[48:56]
        with self.assertRaisesRegex(ValueError, "unsorted"):
            ui_language.read_language(bytes(changed))

    def test_first_value_offset_names_a_value_byte(self):
        cooked = ui_language.cook_language(LANGUAGE, page_bytes=1024)
        offset = ui_language.first_value_offset(cooked)
        self.assertEqual(cooked[offset:offset + 5], b"Alpha")


if __name__ == "__main__":
    unittest.main()
