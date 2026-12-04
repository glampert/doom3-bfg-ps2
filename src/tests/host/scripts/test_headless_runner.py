#!/usr/bin/env python3
# ================================================================================================
# File: test_headless_runner.py
# Brief: Reject false production-loop acceptance from stale identities, crashes and incomplete cleanup.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools/scripts"))
import run_headless as runner


RETAIL_STARTUP = ("Loaded resource file _common.resources\nLoaded resource file _ordered.resources\n"
                  "[D3BFG] MEMORY startup-foundation requested=100 backing=200 allocations=3 peak_requested=100 peak_backing=200\n"
                  "[D3BFG] MEMORY startup-decls requested=400 backing=500 allocations=6 peak_requested=400 peak_backing=500\n"
                  "Loaded 'script/doom_main.d3sp': 95386 statements, 3070 functions, 18522 defs, 359 types, 43208 global bytes\n"
                  "[D3BFG] MEMORY startup-game requested=900 backing=1000 allocations=9 peak_requested=900 peak_backing=1000\n"
                  "[D3BFG] TAG startup-game DECL requested=300 backing=350 allocations=4 peak_requested=300\n"
                  "[D3BFG] TAG startup-game DECLTEXT requested=500 backing=600 allocations=5 peak_requested=500\n")


def completed(case="bounded"):
    status = "[D3BFG] COMMON frames={frame} game_frames=0 state=console console=1 game_nomap=1 render_device=0 sound_output=0 heap=10/20/3\n"
    log = RETAIL_STARTUP if case == "retail" else ""
    log += "game initialized.\nCOMMON console ready;\nMain loop ready;\nrun_begin\n"
    log += status.format(frame=0) + status.format(frame=120)
    if case in ("bounded", "retail"):
        log += "COMMON frame limit reached frames=120\n"
    else:
        log += ']echo "run_command"\n]history\n]quit\n'
        log += "discarding invalid or oversized headless console line\n" * 2
    log += "------------ Game Shutdown\nCOMMON shutdown complete frames=120\n"
    log += "COMMON stage=system shutdown\nMemory baseline=0/0/0 final=0/0/0 peak=10/20 arena=30\n======== Shutdown complete ========\n"
    return log


class HeadlessAcceptance(unittest.TestCase):
    def test_completed_modes(self):
        for case in ("bounded", "console", "retail"):
            with self.subTest(case=case):
                self.assertTrue(runner.classify(completed(case), case, "run")[0])

    def test_crash_overrides_completion(self):
        for crash in ("[D3BFG] FATAL failure", "TLB Miss, pc=0x100000 addr=0x0 [load]"):
            with self.subTest(crash=crash):
                self.assertFalse(runner.classify(completed() + crash, "bounded", "run")[0])

    def test_headless_completion_cannot_hide_graphics_startup(self):
        self.assertFalse(runner.classify(completed() + "[D3BFG] GS ready NTSC 512x448\n", "bounded", "run")[0])

    def test_wrong_identity_and_state(self):
        for old, new in (("run_begin", "stale_begin"), ("console=1", "console=0"), ("game_nomap=1", "game_nomap=0"), ("sound_output=0", "sound_output=1"),
                         ("game_frames=0", "game_frames=120")):
            with self.subTest(field=old):
                self.assertFalse(runner.classify(completed().replace(old, new), "bounded", "run")[0])

    def test_missing_or_duplicate_shutdown(self):
        for log in (completed().replace("======== Shutdown complete ========", ""), completed() + "COMMON shutdown complete frames=120\n"):
            self.assertFalse(runner.classify(log, "bounded", "run")[0])

    def test_frame_count_and_memory_recovery(self):
        for old, new in (("COMMON shutdown complete frames=120", "COMMON shutdown complete frames=119"), ("final=0/0/0", "final=0/0/1")):
            with self.subTest(field=old):
                self.assertFalse(runner.classify(completed().replace(old, new), "bounded", "run")[0])

    def test_live_input_requires_submission_and_rejection(self):
        for log in (completed("console").replace("]history", ""), completed("console").replace("discarding invalid or oversized headless console line", ""), completed("console") + "]quit xxxxxxxxx\n"):
            self.assertFalse(runner.classify(log, "console", "run")[0])

    def test_retail_requires_containers_script_and_checkpoints(self):
        log = completed("retail")
        for marker in ("Loaded resource file _common.resources", "Loaded resource file _ordered.resources",
                       "Loaded 'script/doom_main.d3sp'", "MEMORY startup-decls"):
            with self.subTest(missing=marker):
                self.assertFalse(runner.classify(log.replace(marker, "missing"), "retail", "run")[0])
        repeated = log.replace("[D3BFG] MEMORY startup-game", "[D3BFG] MEMORY startup-decls requested=1 backing=1 allocations=1\n"
                               "[D3BFG] MEMORY startup-game", 1)
        self.assertFalse(runner.classify(repeated, "retail", "run")[0])
        self.assertFalse(runner.classify(log.replace("COMMON frame limit reached frames=120", ""), "retail", "run")[0])
        # An authored boot's checkpoints cannot stand in for the retail containers.
        self.assertFalse(runner.classify(completed("bounded"), "retail", "run")[0])

    @staticmethod
    def map_data_log(collision="1", warm_end=6240887):
        """Two ps2_mapdata cycles as the target prints them: a cold one whose end keeps the materials
        it parsed, and a warm one that frees back to where it began."""
        def cycle(begin, end):
            text = ""
            ledgers = {"begin": begin, "container": begin + 833220, "entities": begin + 2276476,
                       "collision": 14273491, "aas": 15443355, "end": end}
            for step in runner.MAP_DATA_STEPS:
                text += (f"[D3BFG] MEMORY mapdata-{step} requested={ledgers[step]} backing={ledgers[step] + 20000} "
                         f"allocations=25683 peak_requested={ledgers[step]} peak_backing={ledgers[step] + 20000}\n")
                if step != "begin":
                    text += f"[D3BFG] MAPDATA_STEP {step} ms=100\n"
                if step == "aas":
                    text += ("[D3BFG] MAPDATA map=game/mars_city1 entities=2026 geometry_crc=0x8b89b51c "
                             f"collision_crc=0x8b89b51c collision={collision} aas_types=6 aas_loaded=1\n")
            return text
        return cycle(5819031, 6240887) + cycle(6240887, warm_end) + HeadlessAcceptance.aas_verify_log()

    @staticmethod
    def aas_verify_log(float_mismatches=0, failures=0, files=1):
        """ps2_verifyAAS's lines for mars_city1's one AAS file."""
        return ("[D3BFG] AAS_VERIFY file=maps/game/mars_city1.aas48 loaded=1/1 areas=1833 reaches=11039 planes=3170 cooked_ms=300 "
                f"text_ms=2200 int_mismatches=0 float_mismatches={float_mismatches} float_differences=12 max_delta=0.000061 first=none\n"
                f"[D3BFG] AAS_VERIFY map=game/mars_city1 files={files} failures={failures}\n")

    def test_debug_retail_compares_the_cooked_aas(self):
        line = "[D3BFG] DECLTEXT verified=11947 bytes=7254873 largest=86019 ms=1500 scattered_ms=0\n"
        log = completed("retail") + line + self.map_data_log().replace(self.aas_verify_log(), "")
        self.assertTrue(runner.classify(log + self.aas_verify_log(), "retail", "run", verify_decls=True)[0])
        self.assertFalse(runner.classify(log, "retail", "run", verify_decls=True)[0])
        self.assertFalse(runner.classify(log + self.aas_verify_log(failures=1), "retail", "run", verify_decls=True)[0])
        self.assertFalse(runner.classify(log + self.aas_verify_log(files=2), "retail", "run", verify_decls=True)[0])
        result = runner.aas_verify(self.aas_verify_log())
        self.assertEqual(result["files"], 1)
        self.assertEqual(result["compared"][0]["reaches"], 11039)
        self.assertEqual(result["compared"][0]["max_delta"], 0.000061)

    def test_debug_retail_measures_the_map_data(self):
        line = "[D3BFG] DECLTEXT verified=11947 bytes=7254873 largest=86019 ms=1500 scattered_ms=0\n"
        log = completed("retail") + line
        self.assertTrue(runner.classify(log + self.map_data_log(), "retail", "run", verify_decls=True)[0])
        self.assertFalse(runner.classify(log, "retail", "run", verify_decls=True)[0])
        self.assertFalse(runner.classify(log + self.map_data_log(collision="0"), "retail", "run", verify_decls=True)[0])
        self.assertFalse(runner.classify(log + self.map_data_log(warm_end=6240951), "retail", "run", verify_decls=True)[0])
        cycles = runner.map_data(self.map_data_log())
        self.assertEqual(len(cycles), 2)
        self.assertEqual([step["step"] for step in cycles[0]["steps"]], list(runner.MAP_DATA_STEPS))
        self.assertEqual(cycles[1]["steps"][3], {"step": "collision", "requested": 14273491, "backing": 14293491,
                                                 "allocations": 25683, "peak_requested": 14273491,
                                                 "peak_backing": 14293491, "ms": 100})
        self.assertIsNone(cycles[0]["steps"][0]["ms"])

    def test_debug_retail_reads_the_declarations_back(self):
        line = "[D3BFG] DECLTEXT verified=11947 bytes=7254873 largest=86019 ms=1500 scattered_ms=0\n"
        log = completed("retail") + self.map_data_log()
        self.assertTrue(runner.classify(log + line, "retail", "run", verify_decls=True)[0])
        self.assertFalse(runner.classify(log, "retail", "run", verify_decls=True)[0])
        self.assertFalse(runner.classify(log + line.replace("verified=11947", "verified=0"), "retail", "run", verify_decls=True)[0])
        self.assertEqual(runner.decl_text(line), {"verified": 11947, "bytes": 7254873, "largest": 86019, "ms": 1500,
                                                  "scattered_ms": 0})

    @staticmethod
    def map_change_log(section=0, player=1, warm_left=6289448, cycles=3, tags=None, third_tags=None):
        """Three map changes as the target prints them: a cold cycle that leaves a little warmed behind,
        then two warm ones that hold the same ledgers. tags (debug's per-tag ledger loaded, tag to
        requested bytes and allocations) are printed for every cycle, third_tags replace some for the
        third, and the totals follow them."""
        text = ""
        for cycle in range(1, cycles + 1):
            left = 6289336 if cycle == 1 else (warm_left if cycle == 3 else 6289448)
            loaded = dict(tags or {})
            if cycle == 3:
                loaded.update(third_tags or {})
            requested = 22846568 + sum(value[0] for value in loaded.values()) - sum(value[0] for value in (tags or {}).values())
            count = 78547 + sum(value[1] for value in loaded.values()) - sum(value[1] for value in (tags or {}).values())
            text += (f"[D3BFG] MAP loaded map=game/mars_city1 section={section} in_game=1 entities=1218 spawned=575 "
                     f"player={player} ms=7400\n"
                     f"[D3BFG] MEMORY maploaded{cycle} requested={requested} backing={requested + 187612} allocations={count} "
                     "peak_requested=22849664 peak_backing=23037412\n")
            for tag, (tag_requested, tag_count) in loaded.items():
                text += (f"[D3BFG] TAG maploaded{cycle} {tag} requested={tag_requested} backing={tag_requested} "
                         f"allocations={tag_count} peak_requested={tag_requested}\n")
            text += (
                     "[D3BFG] MAP left map=game/mars_city1 game_nomap=1\n"
                     f"[D3BFG] MEMORY mapleft{cycle} requested={left - 46460} backing={left} allocations=34992 "
                     "peak_requested=22849664 peak_backing=23037412\n")
        return text

    def test_retail_changes_maps_through_common(self):
        log = completed("retail")
        self.assertTrue(runner.classify(log + self.map_change_log(), "retail", "run", change_maps=True)[0])
        self.assertFalse(runner.classify(log, "retail", "run", change_maps=True)[0])
        self.assertFalse(runner.classify(log + self.map_change_log(cycles=2), "retail", "run", change_maps=True)[0])
        self.assertFalse(runner.classify(log + self.map_change_log(section=-1), "retail", "run", change_maps=True)[0])
        self.assertFalse(runner.classify(log + self.map_change_log(player=0), "retail", "run", change_maps=True)[0])
        self.assertFalse(runner.classify(log + self.map_change_log(warm_left=6289512), "retail", "run", change_maps=True)[0])
        # After a map, id's map change has closed the console and set the menu's sound world playing.
        played = (log + self.map_change_log()).replace("game_frames=0 state=console console=1", "game_frames=120 state=console console=0")
        played = played.replace("sound_output=0", "sound_output=1")
        self.assertTrue(runner.classify(played, "retail", "run", change_maps=True)[0])
        self.assertFalse(runner.classify(played, "retail", "run")[0])
        # Loaded, the warm cycles may differ in the ragdoll solver's tags alone, which must explain
        # the totals; release prints no tags, and its loaded totals are only logged.
        tags = {"PHYSICS_AF": (400152, 905), "MATH": (239728, 7236), "DECL": (1597144, 14895)}
        settled = {"PHYSICS_AF": (399912, 904), "MATH": (239472, 7227)}
        self.assertTrue(runner.classify(log + self.map_change_log(tags=tags), "retail", "run", change_maps=True)[0])
        self.assertTrue(runner.classify(log + self.map_change_log(tags=tags, third_tags=settled), "retail", "run",
                                        change_maps=True)[0])
        self.assertEqual(runner.settling_differences(self.map_change_log(tags=tags, third_tags=settled)),
                         {"MATH": {"requested": -256, "backing": -256, "allocations": -9},
                          "PHYSICS_AF": {"requested": -240, "backing": -240, "allocations": -1}})
        self.assertFalse(runner.classify(log + self.map_change_log(tags=tags, third_tags={"DECL": (1597160, 14895)}),
                                         "retail", "run", change_maps=True)[0])
        unexplained = self.map_change_log(tags=tags, third_tags=settled).replace(
            "MEMORY maploaded3 requested=22846072", "MEMORY maploaded3 requested=22846088")
        self.assertFalse(runner.classify(log + unexplained, "retail", "run", change_maps=True)[0])
        release = self.map_change_log().replace("MEMORY maploaded3 requested=22846568", "MEMORY maploaded3 requested=22846072")
        self.assertTrue(runner.classify(log + release, "retail", "run", change_maps=True)[0])
        self.assertIsNone(runner.settling_differences(release))
        cycles = runner.map_change(self.map_change_log())
        self.assertEqual(len(cycles), 3)
        self.assertEqual(cycles[0]["left_ledger"], {"requested": 6242876, "backing": 6289336, "allocations": 34992})
        self.assertTrue(cycles[2]["left"] and cycles[2]["player"])

    def test_startup_memory_record(self):
        record = runner.startup_memory(completed("retail"))
        self.assertEqual(list(record["stages"]), list(runner.STARTUP_STAGES))
        self.assertEqual(record["stages"]["startup-game"], {"requested": 900, "backing": 1000, "allocations": 9})
        self.assertEqual([tag["tag"] for tag in record["tags"]], ["DECLTEXT", "DECL"])
        self.assertEqual(record["script"], {"statements": 95386, "functions": 3070, "defs": 18522, "types": 359,
                                            "global_bytes": 43208})
        self.assertEqual(runner.startup_memory("no checkpoints"), {"stages": {}, "tags": [], "script": {}})

    def test_script_image_check(self):
        with tempfile.TemporaryDirectory() as temporary:
            cooked = Path(temporary) / "doom_main.d3sp"
            cooked.write_bytes(b"D3SP image")
            line = f"[D3BFG] SCRIPT_IMAGE bytes=10 fnv={runner.fnv1a(cooked.read_bytes()):08x} defs=1\n"
            self.assertTrue(runner.check_script_image(line, cooked)[0])
            self.assertFalse(runner.check_script_image(line.replace("bytes=10", "bytes=11"), cooked)[0])
            self.assertFalse(runner.check_script_image(line + line, cooked)[0])
            cooked.write_bytes(b"D3SP imagf")
            self.assertFalse(runner.check_script_image(line, cooked)[0])
        # The check variant compiles: its markers replace the cooked program's load line.
        compiled = completed("retail").replace("Loaded 'script/doom_main.d3sp'", "Compiled 'script/doom_main.script'")
        self.assertTrue(runner.classify(compiled, "retail", "run", compiled=True)[0])
        self.assertFalse(runner.classify(compiled, "retail", "run")[0])

    def test_mirrored_logs_and_secondary_crash(self):
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary)
            log = "======== PS2 Game boot begin ========\n" + completed()
            (output / "emulog.txt").write_text(log)
            (output / "stdout.txt").write_text(log)
            self.assertEqual(runner.read_log(output), log)
            (output / "stdout.txt").write_text(log + "[D3BFG] FATAL secondary stream\n")
            self.assertFalse(runner.classify(runner.read_log(output), "bounded", "run")[0])


if __name__ == "__main__":
    unittest.main()
