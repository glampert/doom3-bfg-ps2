#!/usr/bin/env python3
# ================================================================================================
# File: test_map_retail_runner.py
# Brief: Reject false visible map loads: a loading screen without its picture, redraws or timed stages, a capture that misplaces the picture, the bands or the bar, a player view not captured or drawing nothing, a HUD that did not open, draw or hide or drew the pistol's pickup outside its art, and a map that did not play or leave.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools/scripts"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import gstx_fixture
import run_map_retail as runner
import ui_gstx

IDENTITY = "run"


def hud(name: str, draws: int = 202) -> str:
    return f"[D3BFG] HUD capture={name} movie=1 active=1 opened=1 draws={draws} steps=400 callbacks=3\n"


def rigid(name: str, moved: bool = False) -> str:
    """The rigid entities a capture drew: the office's door (record 170), moved (opened) or at rest."""
    text = f"[D3BFG] RIGID capture={name} drawn=2 records=168,170\n"
    if moved:
        text += (f"[D3BFG] RIGIDPOSE capture={name} record=170 name=tim_func_door_180 "
                 "rows=1.000000,0.000000,0.000000,0.000000,1.000000,0.000000,0.000000,0.000000,1.000000,0.0000,0.0000,112.0000\n")
    return text


def sound(spatialized: str) -> str:
    return (f"[D3BFG] WORLD sound listener_area=2 source_area=50 direct=443.84 spatialized={spatialized} origin=-3772.00,-3120.00,260.00 "
            "door_add=150.00\n")


def player_view(name: str, fov: str = "53.1300,41.1120", draws: int = 202) -> str:
    return (f"[D3BFG] PLAYERVIEW capture={name} eye=-3598.4500,-3625.3594,247.6411 forward=0.778131,-0.437842,-0.450341 "
            f"fov={fov} area=2 areas=1 batches=192\n" + rigid(name) + hud(name, draws))


def state(buttons=0, forward=0, right=0, yaw=0, impulse=0, sequence=0, eye=(-3632.0, -3416.0, 260.25), pitch=0.0, view_yaw=0.0,
          onground=1, crouch=0) -> str:
    return (f"[D3BFG] USERCMD commands=6000 buttons=0x{buttons:02x} forward={forward} right={right} angles=0,{yaw},0 "
            f"impulse={impulse} sequence={sequence}\n"
            f"[D3BFG] PLAYER eye={eye[0]:.2f},{eye[1]:.2f},{eye[2]:.2f} view={pitch:.2f},{view_yaw:.2f} onground={onground} "
            f"crouch={crouch} jump=0\n")


def walk(standard: str = "ntsc") -> str:
    """The walk's legs as the probe of 2026-12-04 logged them."""
    def leg(name, eye, yaw, capture=True, fov="64.3664,50.5340", area=2):
        text = f"[  1.0] leg {name} \n" + state(eye=eye, view_yaw=yaw)
        if capture:
            text += (f"[D3BFG] PLAYERVIEW capture=walk_{name}_{standard}.tga eye={eye[0]:.4f},{eye[1]:.4f},{eye[2]:.4f} "
                     f"forward=0,1,0 fov={fov} area={area} areas=1 batches=192\n" + rigid(f"walk_{name}_{standard}.tga", name == "approach") +
                     hud(f"walk_{name}_{standard}.tga"))
        if name == "opening":
            text += sound("443.84")
        return text
    return (sound("593.84") + leg("north", (-3632.0, -3416.0, 260.25), 87.84) + leg("forward", (-3623.25, -3185.25, 276.25), 87.84) +
            leg("west", (-3623.25, -3185.25, 276.25), 175.92, False) + leg("briefing", (-3824.0, -3240.0, 276.25), -90.0) +
            leg("about", (-3824.0, -3240.0, 276.25), 90.01, False) + leg("doorway", (-3754.82, -3239.99, 276.25), 90.01) +
            leg("approach", (-3754.83, -3196.41, 276.25), 90.01) + leg("opening", (-3754.83, -3190.12, 276.25), 90.01) +
            leg("through", (-3754.85, -2776.97, 276.25), 90.01, area=50))


def controls() -> str:
    """The control steps as the probe of 2026-12-04 logged them."""
    return (state() +
            "[  1.0] step idle \n" + state() +
            "[  1.0] step forward \n" + state(forward=127, eye=(-3602.0, -3416.0, 260.25)) + state(eye=(-3568.25, -3416.0, 260.25)) +
            "[  1.0] step strafe \n" + state(right=-127, eye=(-3568.25, -3392.25, 269.27), onground=0) +
            state(eye=(-3568.25, -3392.25, 268.16)) +
            "[  1.0] step turn \n" + state(yaw=-10179, eye=(-3568.25, -3392.25, 268.16), view_yaw=-55.91) +
            state(yaw=-21845, eye=(-3568.25, -3392.25, 268.16), view_yaw=-120.0) +
            "[  1.0] step look \n" + state(yaw=-21845, eye=(-3568.25, -3392.25, 268.16), pitch=15.0, view_yaw=-120.0) +
            state(yaw=-21845, eye=(-3568.25, -3392.25, 268.16), pitch=33.3, view_yaw=-120.0) +
            "[  1.0] step jump \n" + state(buttons=0x20, eye=(-3568.25, -3392.25, 287.2), pitch=33.3, view_yaw=-120.0, onground=0) +
            state(eye=(-3568.25, -3403.88, 262.34), pitch=33.3, view_yaw=-120.0) +
            "[  1.0] step crouch \n" + state(buttons=0x40, eye=(-3568.25, -3430.61, 224.41), pitch=33.3, view_yaw=-120.0, crouch=1) +
            state(eye=(-3568.25, -3430.61, 259.62), pitch=33.3, view_yaw=-120.0) +
            "[  1.0] step attackuse \n" + state(buttons=0x11, eye=(-3568.25, -3430.61, 259.93), pitch=33.3, view_yaw=-120.0) +
            state(eye=(-3568.25, -3430.61, 260.25), pitch=33.3, view_yaw=-120.0) +
            "[  1.0] step flashlight \n" + state(impulse=16, sequence=1, eye=(-3568.25, -3430.61, 260.25), pitch=33.3, view_yaw=-120.0) +
            state(impulse=16, sequence=1, eye=(-3568.25, -3430.61, 260.25), pitch=33.3, view_yaw=-120.0))


def screens(standard="ntsc") -> str:
    """The walk past two GUIs: their places, a stop each (its GUIS line and ledger), the corridor's captures."""
    places = (("tim_gui_1/1", (-3700.0, -2900.0, 260.0), (0.0, -1.0, 0.0)), ("tim_gui_2/2", (-3500.0, -3500.0, 250.0), (1.0, 0.0, 0.0)))
    text = ""
    for entity, centre, normal in places:
        text += (f"[D3BFG] GUIPLACE entity={entity} centre={centre[0]:.2f},{centre[1]:.2f},{centre[2]:.2f} "
                 f"normal={normal[0]:.4f},{normal[1]:.4f},{normal[2]:.4f} width=24.00\n")
    text += f"{IDENTITY}_places \n"
    for index, (entity, _, _) in enumerate(places):
        text += (f"[  1.0] screen {entity} \n"
                 f"[D3BFG] GUIS capture=status drawn=1 batches=12 dropped=0 packet_bytes=4096 peak=8192 full_passes=0 text_skipped=0 "
                 f"bound=36 entities={entity}\n"
                 f"[D3BFG] MEMORY guiwalk requested={26400000 + index} backing=26600000 allocations=78740\n")
        if index == 0:
            text += (player_view(f"gui_corridor_{standard}.tga", "64.3664,50.5340") +
                     player_view(f"gui_corridor_noguis_{standard}.tga", "64.3664,50.5340"))
    return text


def models_line(entities=3, textured=40, probed=3, depth_hacks=0) -> str:
    return (f"[D3BFG] MODELS scene=0 entities={entities} surfaces=9 skipped=0 batches=60 textured={textured} triangles=3000 vertices=2400 "
            f"skinned=2000 skin_us=300 pack_us=200 packet_bytes=0 peak_bytes=0 dropped=0 palette_qwords=900 depth_hacks={depth_hacks} "
            f"ambient_probed={probed} ambient_fallbacks=0 game_entities={entities} game_skins=4 translucent=0 sprites=0 clock=0 animated=0 anim_joints=0 anim_us=0 "
            "decode_us=0 convert_us=0 chain_us=0 anim_cache_bytes=0 vu0_joints=1 path=vu skipped_materials=-\n")


def models(standard="ntsc", npcs=None, player=None) -> str:
    """The game's models' views (the guards, then the player's) with their MODELS lines."""
    return (f"[D3BFG] CONSOLE capture=models_npcs_{standard}.tga frame=9297 presents=9348 redraws=169 bits=32\n" +
            (npcs if npcs is not None else models_line()) +
            player_view(f"models_player_{standard}.tga", "64.3664,50.5340") + (player if player is not None else models_line(1, 9, 1, 1)))


def completed(standard="ntsc", permille=516, walked=False, model_views=None):
    return (f'{IDENTITY}_ready\n'
            f"[D3BFG] LOADSCREEN capture=loading_{standard}.tga permille={permille} picture=1\n"
            "[D3BFG] LOADSCREEN map=game/mars_city1 picture=1 presents=58 present_ms=569 ms=10248 begin=143 world=598 game=1773 "
            "spawn=5390 player=927 settle=1405\n"
            "[D3BFG] MAP loaded map=game/mars_city1 section=0 in_game=1 entities=587 spawned=580 player=1 ms=10288\n"
            "[D3BFG] MEMORY maploaded requested=23678066 backing=23866784 allocations=78691\n"
            "[D3BFG] HUD opened count=1 heap=1/2/3\n"
            f"{player_view(f'player_{standard}.tga', draws=0)}"
            f"{player_view(f'player_light_{standard}.tga', draws=0)}"
            f"{player_view(f'player_textured_{standard}.tga', draws=0)}"
            f"{player_view(f'player_textured_noguis_{standard}.tga', draws=0)}"
            f"{player_view(f'hud_textured_{standard}.tga', '64.3664,50.5340', 196)}"
            f"{player_view(f'hud_{standard}.tga', '64.3664,50.5340', 198)}"
            f"{player_view(f'player_start_{standard}.tga', '64.3664,50.5340')}"
            f"{player_view(f'layers_off_{standard}.tga', '64.3664,50.5340')}"
            f"{player_view(f'layers_on_{standard}.tga', '64.3664,50.5340')}"
            f"{player_view(f'layers_on_textured_{standard}.tga', '64.3664,50.5340')}"
            f"{walk(standard)}"
            f"{controls()}"
            f"{player_view(f'hud_end_{standard}.tga', '64.3664,50.5340', 220)}"
            "[D3BFG] SWF material left out name=maps/game/mars_city1/textures/objective2\n"
            f"{player_view(f'hud_weapon_{standard}.tga', '64.3664,50.5340', 250)}"
            f"{player_view(f'hud_weapon_textured_{standard}.tga', '64.3664,50.5340', 260)}"
            f"{(model_views if model_views is not None else models(standard)) if walked else ''}"
            f"{screens(standard) if walked else ''}"
            "[D3BFG] MAP left map=game/mars_city1 game_nomap=1\n"
            "[D3BFG] MEMORY mapleft requested=7071714 backing=7119232 allocations=35108\n"
            "Memory baseline=0/0/0 final=0/0/0 peak=10/20 arena=30\n")


class MapLog(unittest.TestCase):
    def test_completed(self):
        passed, reason, details = runner.classify(completed(), IDENTITY, "ntsc", False)
        self.assertTrue(passed, reason)
        self.assertEqual(details["capture_permille"], 516)
        self.assertIsNone(details["screen_walk"])
        self.assertEqual(details["loading"]["stages"]["spawn"], 5390)
        self.assertEqual(details["player_views"]["player_ntsc.tga"]["fov"], [53.13, 41.112])

    def test_models(self):
        passed, reason, details = runner.classify(completed(walked=True), IDENTITY, "ntsc", True, True, True)
        self.assertTrue(passed, reason)
        self.assertEqual(details["models"]["player"]["depth_hacks"], 1)
        for words, model_views in (("textured", models(npcs=models_line(textured=0))), ("probes", models(npcs=models_line(probed=0))),
                                   ("depth hack", models(player=models_line(1, 9, 1, 0))), ("MODELS", models(npcs=""))):
            with self.subTest(words=words):
                passed, reason, _ = runner.classify(completed(walked=True, model_views=model_views), IDENTITY, "ntsc", True, True, True)
                self.assertFalse(passed)
                self.assertIn(words, reason)
        # Release builds have no ps2_models: the captures alone.
        self.assertTrue(runner.classify(completed(walked=True, model_views=models(npcs="", player="")), IDENTITY, "ntsc", True, False, True)[0])

    def test_rejects(self):
        cases = {
            "identity": completed().replace(f"{IDENTITY}_ready", "stale_ready"),
            "capture standard": completed().replace("loading_ntsc.tga", "loading_pal.tga"),
            "capture below the threshold": completed(permille=499),
            "capture without picture": completed().replace("permille=516 picture=1", "permille=516 picture=0"),
            "load without picture": completed().replace("mars_city1 picture=1", "mars_city1 picture=0"),
            "few redraws": completed().replace("presents=58", "presents=9"),
            "untimed stage": completed().replace("world=598", "world=0"),
            "other section": completed().replace("section=0", "section=1"),
            "no player": completed().replace("player=1", "player=0"),
            "not left": completed().replace("game_nomap=1", "game_nomap=0"),
            "ledger missing": completed().replace("MEMORY mapleft", "MEMORY elsewhere"),
            "leak": completed().replace("final=0/0/0", "final=0/0/1"),
            "no player view": completed().replace(player_view("player_ntsc.tga", draws=0), ""),
            "player view of the other standard": completed().replace("capture=player_light_ntsc", "capture=player_light_pal"),
            "player view outside the world": completed().replace("area=2 areas=1", "area=-1 areas=1"),
            "player view drew nothing": completed().replace("areas=1 batches=192", "areas=0 batches=0"),
            "HUD not opened": completed().replace("HUD opened count=1", "HUD other count=1"),
            "HUD opened twice": completed().replace("[D3BFG] HUD opened count=1 heap=1/2/3\n", "[D3BFG] HUD opened count=1 heap=1/2/3\n" * 2),
            "HUD state missing": completed().replace(hud("hud_ntsc.tga", 198), ""),
            "HUD not drawn": completed().replace(hud("hud_ntsc.tga", 198), hud("hud_ntsc.tga", 0)),
            "HUD callbacks unpinned": completed().replace("draws=198 steps=400 callbacks=3", "draws=198 steps=400 callbacks=2"),
            "HUD drew while hidden": completed().replace(hud("walk_doorway_ntsc.tga"), hud("walk_doorway_ntsc.tga", 230)),
            "pistol capture missing": completed().replace(player_view("hud_weapon_ntsc.tga", "64.3664,50.5340", 250), ""),
            "HUD not drawn again": completed().replace(hud("hud_weapon_ntsc.tga", 250), hud("hud_weapon_ntsc.tga", 220)),
            "moved for the pistol": completed().replace(player_view("hud_weapon_ntsc.tga", "64.3664,50.5340", 250),
                                                        player_view("hud_weapon_ntsc.tga", "64.3664,50.5340", 250).replace("-3598.4500", "-3590.0000")),
            "text without a glyph set": completed().replace("[D3BFG] MAP left", "[D3BFG] UI glyph size font=bankgothic_md_bt "
                                                            "scale=0.22917,0.21389 stroke=2.000 prerendered=no\n[D3BFG] MAP left"),
            "HUD icon left out": completed().replace("[D3BFG] MAP left", "[D3BFG] SWF material left out "
                                                     "name=guis/assets/hud/icons/pistolw.tga\n[D3BFG] MAP left"),
            "start still in the cinematic": completed().replace("capture=player_start_ntsc.tga eye=-3598.4500,-3625.3594,247.6411 "
                                                                "forward=0.778131,-0.437842,-0.450341 fov=64.3664,50.5340",
                                                                "capture=player_start_ntsc.tga eye=-3598.4500,-3625.3594,247.6411 "
                                                                "forward=0.778131,-0.437842,-0.450341 fov=53.1300,41.1120"),
            "walk leg missing": completed().replace("leg about", "leg other"),
            "turn off the route": completed().replace("view=0.00,87.84", "view=0.00,60.00"),
            "briefing did not teleport": completed().replace("-3824.00,-3240.00", "-3700.00,-3240.00"),
            "briefing camera still on": completed().replace("capture=walk_briefing_ntsc.tga eye=-3824.0000,-3240.0000,276.2500 forward=0,1,0 "
                                                            "fov=64.3664,50.5340", "capture=walk_briefing_ntsc.tga eye=-3824.0000,-3240.0000,"
                                                            "276.2500 forward=0,1,0 fov=42.1846,32.2687"),
            "missed the doorway": completed().replace("-3754.82,-3239.99", "-3824.00,-3239.99"),
            "stopped at the door": completed().replace("-3754.85,-2776.97", "-3754.85,-3140.00"),
            "still in the office": completed().replace("area=50", "area=2"),
            "door not moved": completed().replace("RIGIDPOSE capture=walk_approach_ntsc.tga", "RIGIDPOSE capture=walk_through_ntsc.tga"),
            "approach missing": completed().replace("leg approach", "leg other"),
            "other entity moved": completed().replace("name=tim_func_door_180", "name=tim_func_door_179"),
            "pose outside its view": completed().replace("RIGIDPOSE capture=walk_approach_ntsc.tga record=170",
                                                         "RIGIDPOSE capture=walk_approach_ntsc.tga record=171"),
            "start not at rest": completed().replace(rigid("player_start_ntsc.tga"), rigid("player_start_ntsc.tga", True)),
            "sound walk missing": completed().replace(sound("593.84"), ""),
            "door did not gate sound": completed().replace(sound("593.84"), sound("443.84")),
            "control step missing": completed().replace("step crouch", "step other"),
            "stick did not move": completed().replace("forward=127", "forward=0"),
            "player did not move": completed().replace("-3568.25,-3416.00", "-3632.00,-3416.00"),
            "turned at another speed": completed().replace("view=0.00,-120.00", "view=0.00,-90.00"),
            "jump not pressed": completed().replace("buttons=0x20", "buttons=0x00"),
            "crouch kept": completed().replace("259.62 view=33.30,-120.00 onground=1 crouch=0", "224.41 view=33.30,-120.00 onground=1 crouch=1"),
            "use missing": completed().replace("buttons=0x11", "buttons=0x01"),
            "no impulse": completed().replace("impulse=16 sequence=1", "impulse=0 sequence=0"),
        }
        for name, log in cases.items():
            with self.subTest(case=name):
                self.assertFalse(runner.classify(log, IDENTITY, "ntsc", False)[0])

    def test_screen_walk(self):
        passed, reason, details = runner.classify(completed(walked=True), IDENTITY, "ntsc", True, False, True)
        self.assertTrue(passed, reason)
        self.assertEqual(details["screen_walk"]["guis"], 2)
        self.assertEqual(details["screen_walk"]["corridor"], "tim_gui_1/1")
        self.assertEqual(details["screen_walk"]["requested"], {"min": 26400000, "max": 26400001})
        # A debug build must walk; a stop that drew another GUI, left draws out or logged no ledger fails.
        cases = {
            "no walk": completed(),
            "no GUI-less arrival capture": completed(walked=True).replace(player_view("player_textured_noguis_ntsc.tga", draws=0), ""),
            "stop drew another GUI": completed(walked=True).replace("bound=36 entities=tim_gui_2/2", "bound=36 entities=tim_gui_3/1"),
            "stop dropped draws": completed(walked=True).replace("dropped=0 packet_bytes=4096", "dropped=2 packet_bytes=4096", 1),
            "stop without a ledger": completed(walked=True).replace("MEMORY guiwalk requested=26400001", "MEMORY other requested=26400001"),
            "corridor capture missing": completed(walked=True).replace(player_view("gui_corridor_noguis_ntsc.tga", "64.3664,50.5340"), ""),
        }
        for name, log in cases.items():
            with self.subTest(case=name):
                self.assertFalse(runner.classify(log, IDENTITY, "ntsc", True)[0])

    def test_screen_walk_commands_face_each_gui(self):
        places = runner.gui_places(screens())
        commands = runner.screen_walk_commands("ntsc", places)
        self.assertEqual([place["entity"] for place in places], ["tim_gui_1/1", "tim_gui_2/2"])
        # 24 units in front of each centre along its normal, facing back along it; the corridor's stop
        # (the first, nearest the corridor) captured with and without its GUI.
        self.assertIn("setviewpos -3700.00 -2924.00 260.00 90.00", commands)
        self.assertIn("setviewpos -3476.00 -3500.00 250.00 -180.00", commands)
        self.assertLess(commands.index("ps2_capture gui_corridor_ntsc.tga"), commands.index("setviewpos -3476.00 -3500.00 250.00 -180.00"))
        self.assertEqual(commands.count("ps2_world guis status"), 2)
        self.assertEqual(commands[:2], ["g_showHud 0", "noclip"])

    def test_gui_change_stays_in_its_rectangle(self):
        # A GUI 100 units ahead spanning 20 units square: the eye at the origin looking down +x.
        width, height = 64, 48
        log = ("[D3BFG] PLAYERVIEW capture=player_textured_ntsc.tga eye=0.0000,0.0000,0.0000 forward=1.000000,0.000000,0.000000 "
               "fov=53.1300,41.1120 area=2 areas=1 batches=1\n"
               "[D3BFG] GUIVIEW capture=player_textured_ntsc.tga entity=tim_gui_1/1 "
               "corners=100.00,10.00,10.00;100.00,-10.00,10.00;100.00,10.00,-10.00;100.00,-10.00,-10.00\n")
        background = bytearray(bytes((20, 20, 20)) * (width * height))

        def write(path, pixels):
            header = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, width, height, 24, 0x20)
            bgr = bytearray(len(pixels))
            bgr[0::3], bgr[1::3], bgr[2::3] = pixels[2::3], pixels[1::3], pixels[0::3]
            path.write_bytes(header + bgr)

        def painted(points):
            pixels = bytearray(background)
            for x, y in points:
                pixels[(y * width + x) * 3:(y * width + x) * 3 + 3] = bytes((200, 200, 200))
            return pixels

        centre = [(x, y) for x in range(26, 38) for y in range(18, 30)]
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary)
            write(output / "player_textured_noguis_ntsc.tga", background)
            write(output / "player_textured_ntsc.tga", painted(centre))
            result = runner.verify_gui_views(output, "ntsc", log, False)
            self.assertEqual(result["player_textured_ntsc"]["changed_inside"], len(centre))
            # A change outside the projected rectangle, or too little inside it, fails.
            write(output / "player_textured_ntsc.tga", painted(centre + [(2, 2)]))
            with self.assertRaisesRegex(ValueError, "outside"):
                runner.verify_gui_views(output, "ntsc", log, False)
            write(output / "player_textured_ntsc.tga", painted(centre[:10]))
            with self.assertRaisesRegex(ValueError, "inside"):
                runner.verify_gui_views(output, "ntsc", log, False)


def menu_completed(standard="ntsc"):
    log = f"{IDENTITY}_ready\n"
    for step, _, _, screen, session in runner.MENU_STEPS:
        log += f"[D3BFG] RETAIL menu screen={screen} next={screen} session={session} platform=1 callbacks=4 root_focus=0\n"
        log += f"{IDENTITY}_{step} \n"
    log += ("[D3BFG] MEMORY menu requested=14087709 backing=14172656 allocations=37456\n"
            "--------- Execute Map Change ---------\n"
            f"[D3BFG] LOADSCREEN capture=menu_loading_{standard}.tga permille=505 picture=1\n"
            "[D3BFG] MAP loaded map=game/mars_city1 section=0 in_game=1 entities=587 spawned=580 player=1 ms=13041\n"
            "[D3BFG] MEMORY maploaded requested=24615664 backing=24804828 allocations=78860\n"
            f"{walk(standard)}"
            f"{player_view(f'slice_end_textured_{standard}.tga', '64.3664,50.5340')}"
            f"{runner.WORLD_REFUSED}\n"
            "[D3BFG] MAP left map=game/mars_city1 game_nomap=1\n"
            "[D3BFG] MEMORY mapleft requested=15830607 backing=15954252 allocations=49122\n"
            "[D3BFG] RETAIL menu screen=1 next=1 session=IDLE platform=1 callbacks=4 root_focus=0\n"
            f"{IDENTITY}_back \n"
            "[D3BFG] MEMORY menuback requested=15848879 backing=15972764 allocations=49168\n"
            "Memory baseline=0/0/0 final=0/0/0 peak=10/20 arena=30\n")
    return log


class MenuLog(unittest.TestCase):
    def test_completed(self):
        passed, reason, details = runner.classify_menu(menu_completed(), IDENTITY, "ntsc")
        self.assertTrue(passed, reason)
        self.assertEqual(details["steps"]["difficulty"], {"screen": 23, "session": "IDLE"})
        self.assertEqual(details["ledgers"]["maploaded"]["requested"], 24615664)

    def test_rejects(self):
        cases = {
            "identity": menu_completed().replace(f"{IDENTITY}_ready", "stale_ready"),
            "step on another screen": menu_completed().replace("screen=23 next=23", "screen=3 next=3"),
            "step not reached": menu_completed().replace(f"{IDENTITY}_newgame \n", ""),
            "map from the console": menu_completed() + "]map game/mars_city1\n",
            "slice walk missing": menu_completed().replace(walk(), ""),
            "slice held in a cinematic": menu_completed().replace("leg through", "leg other"),
            "slice end capture missing": menu_completed().replace(player_view("slice_end_textured_ntsc.tga", "64.3664,50.5340"), ""),
            "two map changes": menu_completed() + "--------- Execute Map Change ---------\n",
            "capture standard": menu_completed().replace("menu_loading_ntsc", "menu_loading_pal"),
            "capture early": menu_completed().replace("permille=505", "permille=100"),
            "no player": menu_completed().replace("player=1", "player=0"),
            "not left": menu_completed().replace("game_nomap=1", "game_nomap=0"),
            "viewer loaded": menu_completed().replace(runner.WORLD_REFUSED + "\n", ""),
            "menu signed out": menu_completed().replace("screen=1 next=1 session=IDLE platform=1 callbacks=4 root_focus=0\n"
                                                        f"{IDENTITY}_back", "screen=0 next=0 session=PRESS_START platform=1 "
                                                        f"callbacks=4 root_focus=0\n{IDENTITY}_back"),
            "ledger missing": menu_completed().replace("MEMORY menuback", "MEMORY elsewhere"),
            "leak": menu_completed().replace("final=0/0/0", "final=0/0/1"),
        }
        for name, log in cases.items():
            with self.subTest(case=name):
                self.assertFalse(runner.classify_menu(log, IDENTITY, "ntsc")[0])


PICTURE_SIZE = (200, 100)
PICTURE_COLOR = (180, 90, 40, 255)


def capture(standard: str, permille: int, picture=PICTURE_COLOR[:3], track=runner.TRACK, fill=runner.FILL, band=0) -> bytes:
    """A capture drawn as the loading screen draws: the picture's rectangle, the bar, black elsewhere."""
    width, height = runner.SCREEN[standard]
    place = runner.layout(*PICTURE_SIZE)
    sx, sy = width / runner.VIRTUAL_WIDTH, height / runner.VIRTUAL_HEIGHT
    edge = place["bar_left"] + runner.BAR_WIDTH * permille / 1000.0
    rows = []
    for y in range(height):
        vy = y / sy
        row = bytearray()
        for x in range(width):
            vx = x / sx
            color = (band, band, band)
            if place["top"] <= vy < place["bottom"] and place["left"] <= vx < place["right"]:
                color = picture
            elif place["bar_top"] <= vy < place["bar_top"] + runner.BAR_HEIGHT and \
                    place["bar_left"] <= vx < place["bar_left"] + runner.BAR_WIDTH:
                grey = fill if vx < edge else track
                color = (grey, grey, grey)
            row += bytes((color[2], color[1], color[0]))
        rows.append(bytes(row))
    header = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, width, height, 24, 0x20)
    return header + b"".join(rows)


def hud_capture(standard: str, shown: bool, spot=None, weapon: bool = False) -> bytes:
    """A flat view; with the HUD, its status panel and crosshair drawn white, and a stray pixel at spot;
    with the pistol's pickup, its icon, the ammo's name and the weapon panel too."""
    width, height = runner.SCREEN[standard]
    regions = runner.hud_regions(width, height)
    weapon_regions = runner.hud_regions(width, height, runner.HUD_WEAPON_REGIONS)
    pixels = bytearray(bytes((40, 50, 60)) * (width * height))

    def paint(x0, y0, x1, y1):
        for y in range(y0, y1):
            pixels[(y * width + x0) * 3:(y * width + x1) * 3] = b"\xff" * ((x1 - x0) * 3)

    if shown:
        x0, y0, x1, y1 = regions["status"]
        paint(x0 + 4, y0 + 4, x1 - 4, y1 - 4)
        x0, y0, x1, y1 = regions["crosshair"]
        paint(x0 + 8, y0 + 8, x0 + 16, y0 + 16)
        if spot is not None:
            paint(spot[0], spot[1], spot[0] + 1, spot[1] + 1)
        if weapon:
            for x0, y0, x1, y1 in weapon_regions.values():
                paint(x0 + 2, y0 + 2, x1 - 2, y1 - 2)
    header = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, width, height, 24, 0x20)
    return header + bytes(pixels)


class HudCapture(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.output = Path(self.directory.name)

    def tearDown(self):
        self.directory.cleanup()

    def verify(self, standard: str, shown: bytes, given: bytes | None = None) -> dict:
        (self.output / runner.hud_capture_name(standard)).write_bytes(shown)
        (self.output / runner.player_start_capture_name(standard)).write_bytes(hud_capture(standard, False))
        (self.output / runner.hud_weapon_capture_name(standard, False)).write_bytes(hud_capture(standard, True))
        (self.output / runner.hud_weapon_capture_name(standard, True)).write_bytes(
            given if given is not None else hud_capture(standard, True, weapon=True))
        return runner.verify_hud(self.output, standard)

    def test_hud_in_its_regions_passes(self):
        for standard in ("ntsc", "pal"):
            with self.subTest(standard=standard):
                result = self.verify(standard, hud_capture(standard, True))
                self.assertGreater(result["changed"]["status"], runner.HUD_REQUIRED["status"])
                self.assertEqual(result["changed"]["crosshair"], 64)
                for name, minimum in runner.HUD_WEAPON_REQUIRED.items():
                    self.assertGreater(result["weapon"]["changed"][name], minimum)

    def test_defects_fail(self):
        for name, shown in {"no HUD": hud_capture("ntsc", False), "stray pixel": hud_capture("ntsc", True, (320, 20)),
                            "other size": hud_capture("pal", True)}.items():
            with self.subTest(case=name):
                with self.assertRaises(ValueError):
                    self.verify("ntsc", shown)
        for name, given in {"no pickup": hud_capture("ntsc", True), "stray pixel": hud_capture("ntsc", True, (320, 20), weapon=True)}.items():
            with self.subTest(case=f"pistol: {name}"):
                with self.assertRaises(ValueError):
                    self.verify("ntsc", hud_capture("ntsc", True), given)


class LoadingCapture(unittest.TestCase):
    def setUp(self):
        self.picture = ui_gstx.Texture(gstx_fixture.solid_texture(*PICTURE_SIZE, PICTURE_COLOR))
        self.directory = tempfile.TemporaryDirectory()
        self.path = Path(self.directory.name) / "loading.tga"

    def tearDown(self):
        self.directory.cleanup()

    def verify(self, standard: str, permille: int, **colors) -> dict:
        self.path.write_bytes(capture(standard, permille, **colors))
        return runner.verify_capture(self.path, self.picture, standard, permille)

    def test_layout_letterboxes_wide_pictures(self):
        place = runner.layout(900, 480)
        self.assertAlmostEqual(place["top"], 69.333, places=2)
        self.assertAlmostEqual(place["bottom"], 410.667, places=2)
        self.assertAlmostEqual(place["bar_top"], 442.333, places=2)
        full = runner.layout(640, 480)
        self.assertEqual((full["top"], full["bottom"]), (0.0, 480.0))
        self.assertEqual(full["bar_top"], 480.0 - runner.BAR_MINIMUM_BAND * 0.5 - runner.BAR_HEIGHT * 0.5)

    def test_drawn_screens_pass(self):
        for standard in ("ntsc", "pal"):
            with self.subTest(standard=standard):
                result = self.verify(standard, 516)
                self.assertEqual(result["picture_matched"], 1.0)
                self.assertGreater(result["bar_pixels"]["fill"], 0)
                self.assertGreater(result["bar_pixels"]["track"], 0)

    def test_defects_fail(self):
        cases = {
            "picture colour": {"picture": (170, 90, 40)},
            "track": {"track": runner.TRACK + 20},
            "fill": {"fill": runner.FILL - 20},
            "band": {"band": 20},
        }
        for name, colors in cases.items():
            with self.subTest(case=name):
                with self.assertRaises(ValueError):
                    self.verify("ntsc", 516, **colors)

    def test_fill_must_reach_the_logged_fraction(self):
        self.path.write_bytes(capture("ntsc", 400))
        with self.assertRaises(ValueError):
            runner.verify_capture(self.path, self.picture, "ntsc", 516)

    def test_other_standard_size_fails(self):
        self.path.write_bytes(capture("pal", 516))
        with self.assertRaises(ValueError):
            runner.verify_capture(self.path, self.picture, "ntsc", 516)


if __name__ == "__main__":
    unittest.main()
