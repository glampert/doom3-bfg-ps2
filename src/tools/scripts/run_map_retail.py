#!/usr/bin/env python3
# ================================================================================================
# File: run_map_retail.py
# Brief: Load mars_city1 through Common in a visible production package on the retail data: its loading screen's picture and bar, the first section with its player, and leaving it.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

"""The production ELF boots its visible console on the retail containers with mars_city1's cooked
game data, sections and loading picture staged (make sections-retail, which runs the map cook), and
the cooked retail UI for the console. A HostFs map command loads the map's first section through
Common's map change while the loading screen draws: the map's picture from the game's data (cooked to
a paletted GSTX), whole and letterboxed into the 4:3 screen, over a bar of the load's progress. The
capture is the first loading redraw whose bar has reached CAPTURE_PERMILLE. It must show the cooked
picture where the loading screen places it, sampled as the GS samples it (ui_gstx.py), black bands
above and below, and the bar filled to the logged fraction. The load must log every stage's time and
redraw at least MIN_PRESENTS times; the section plays with its player for MAP_FRAMES frames, the map
is left, and shutdown recovers the startup ledger.

With the section loaded the screen draws the player's view (idGameLocal::Draw). The map opens on its
arrival cinematic, whose first camera (marscity_cinematic_cam_2, anim window) holds one pose for 28 s
while id's screen fade brings the view in from black over the first two seconds. After the fade, the
view is captured without textures or lightmaps, then lit by its lightmaps alone. Each must match
world_reference.py's rasterization of the section's cooked world from the pose and field of view the
PLAYERVIEW line logs, as the world viewer's captures do: the vertex colours, then the lightmap pass's
model with the map's pages (the whole map's cook writes them; the section shares its D3TX).

The cinematics end about 92 s into the map (the window camera's 40 s, then the hangar's), and the
player's own view starts at the player start: its unlit capture is held to the reference the same way,
with id's 80-degree field of view. Then the pad walks the player from the start through the office's
door into the corridor north of it (WALK), scripted with ps2_pad input through id's usercmd generator
and bindings (the retail console layout); walking into the office starts Sarge's briefing, a 35 s
cinematic that leaves the player at its teleport facing south. Each leg's end must put the player
where the route expects, and the captures along it, untextured and unlit, must match the reference
from their logged poses. In the corridor, each control is scripted for some frames: the command
ps2_usercmd logs mid-hold must carry it (moves, angles, buttons, impulse) and the player must answer
it (moved along the stick, turned and pitched at id's joystick speeds, in the air after a jump, lower
while crouched).

A second session per standard starts the same map from the native menu, which the package opens at
boot on the retail data: from the root it enters Campaign, New Game and Doom 3's Difficulty, and selects
Marine, which starts the map without the intro (the PS2 admits neither its text crawl nor its
cinematic). Each screen must be the shell's own when its step ends. The map load releases the menu,
draws the loading screen, captured and checked as above, and loads the section; leaving the map
opens the menu again on its root screen, still signed in. With the map loaded, the world viewer must
refuse to load another into the game's render world.
"""

import argparse
import math
from pathlib import Path
import re

import d3wd
import renderer_capture
import run_headless
import run_mapspawn
import run_pcsx2_test as smoke
import run_world
import ui_gstx
import world_reference
from run_world_retail import MIN_MATCH as PLAYER_MIN_MATCH
from run_console import BASELINE
from run_models_retail import MODELS_FIELDS, MODELS_RE
from stage_headless import REPO_ROOT, stage
from stage_retail_ui import stage_retail

MAP = "game/mars_city1"
PICTURE = REPO_ROOT / "build/map/mars_city1.loadscreen.gstx"
# The map's lightmap pages as the world cook read them back out of its D3TX (make world-cook-retail).
LIGHTMAP_PAGES = REPO_ROOT / "build/world/mars_city1.lightmaps.raw"
MAP_FRAMES = 20
# Frames after MAP_FRAMES before the player view's captures: the opening's fade from black has ended
# (steady from about 180 frames after the load in PCSX2), its camera still on its first pose.
PLAYER_VIEW_FRAMES = 200
# Frames after the opening view's captures until the cinematics have handed the player control
# (5,500 game frames from the spawn; 5,800 with margin).
PLAYER_START_FRAMES = 5560
# The player's own vertical field of view: id's g_fov 80 on the 4:3 picture.
PLAYER_FOV_Y = 50.534

# libpad's button masks (libpad.h).
PAD_L2, PAD_R2, PAD_R3, PAD_TRIANGLE, PAD_CROSS = 0x0100, 0x0200, 0x0004, 0x1000, 0x4000
# usercmd_t's buttons (UsercmdGen.h).
BUTTON_ATTACK, BUTTON_USE, BUTTON_JUMP, BUTTON_CROUCH = 0x01, 0x10, 0x20, 0x40
# Each control: the scripted pad state (left x, y, right x, y, buttons), the frames it holds and the
# frame of the hold the command is logged at (0: only after), then 30 frames to settle.
CONTROLS = (("idle", (0, 0, 0, 0, 0), 5, 0), ("forward", (0, -127, 0, 0, 0), 30, 15), ("strafe", (-127, 0, 0, 0, 0), 30, 15),
            ("turn", (0, 0, 127, 0, 0), 30, 15), ("look", (0, 0, 0, 127, 0), 20, 10), ("jump", (0, 0, 0, 0, PAD_CROSS), 10, 5),
            ("crouch", (0, 0, 0, 0, PAD_R3), 60, 40), ("attackuse", (0, 0, 0, 0, PAD_R2 | PAD_TRIANGLE), 10, 5),
            ("flashlight", (0, 0, 0, 0, PAD_L2), 10, 5))
SETTLE_FRAMES = 30

# The walk from the player start (-3632 -3416, facing east) through the office's door
# (tim_func_door_180, x -3820 to -3730 at y -3120): each leg's pad state (as CONTROLS), how long it
# holds and how long the player then settles (seconds of game time, frames by the standard's rate),
# and whether a capture ends it. Full right stick turns 240 degrees a second, so a quarter turn is
# 22 frames NTSC (88 degrees) and 19 PAL (91.2). Walking west into the office starts Sarge's
# briefing (sargecam to sargecam7, 841 frames at 24 a second), which ends with the player teleported
# to sargetele facing south; the strafe then lines the player up with the doorway's middle (-3776),
# which leaves room for PAL's half turn, 2.4 degrees past south's opposite (38 frames). The approach
# steps into the door's trigger (60 units off its faces; it opens by touch, sliding into its wall
# pocket in 0.5 s, out of a near view once open), and it and the opening look at the door as it
# slides; the rest of the walk goes through.
WALK = (("north", (0, 0, -127, 0, 0), 0.375, 0.3, True), ("forward", (0, -127, 0, 0, 0), 1.4, 0.3, True),
        ("west", (0, 0, -127, 0, 0), 0.375, 0.3, False), ("briefing", (0, -127, 0, 0, 0), 1.0, 38.0, True),
        ("about", (0, 0, 127, 0, 0), 0.75, 0.3, False), ("doorway", (127, 0, 0, 0, 0), 0.25, 0.3, True),
        ("approach", (0, -127, 0, 0, 0), 0.25, 0.25, True), ("opening", (0, 0, 0, 0, 0), 0.05, 0.2, True),
        ("through", (0, -127, 0, 0, 0), 2.3, 0.5, True))
SARGE_TELEPORT = (-3824.0, -3240.0)
# The sound world's walk from the player start to a sound in the corridor (test-world-retail's), asked
# with the office's door closed before the walk and open once the player stands at it: the
# game's door (idDoor's FindPortal and SetPortalState on the cooked portals) must lengthen it by
# s_doorDistanceAdd while closed.
SOUND_LISTENER = (-3632, -3416, 260)
SOUND_SOURCE = (-3772, -3000, 260)
SOUND_MAX = 4096.0
SOUND_TOLERANCE = 1.0
SOUND_AFTER_LEG = "opening"
# The captures that look at the door sliding open: at least one draws it moved.
DOOR_LEGS = ("approach", "opening")
DOORWAY_X = (-3800.0, -3740.0)
DOOR_Y = -3120.0
# Past the door and its checkpoint trigger (trigger_once_40 at y -3096), in the corridor.
CORRIDOR_Y = -2900.0
HEADING_TOLERANCE = 5.0
# id's full-deflection joystick speeds (joy_yawSpeed, joy_pitchSpeed: degrees a second) over the turn's
# and the look's holds, timed by game frames on the PS2: 60 a second NTSC, 50 PAL (com_engineHz).
YAW_SPEED = 240.0
PITCH_SPEED = 100.0
ENGINE_HZ = {"ntsc": 60.0, "pal": 50.0}
ANGLE_TOLERANCE = 1.0
# Mid-spawn on mars_city1's first section, so the bar is part filled.
CAPTURE_PERMILLE = 500
# A redraw at most every 100 ms over a load of several seconds.
MIN_PRESENTS = 10

LOADING_CAPTURE_RE = re.compile(r"\[D3BFG\] LOADSCREEN capture=(\S+) permille=(\d+) picture=([01])")
LOADING_RE = re.compile(r"\[D3BFG\] LOADSCREEN map=(\S+) picture=([01]) presents=(\d+) present_ms=(\d+) ms=(\d+) begin=(\d+) "
                        r"world=(\d+) game=(\d+) spawn=(\d+) player=(\d+) settle=(\d+)")
STAGES = ("begin", "world", "game", "spawn", "player", "settle")
PLAYER_VIEW_RE = re.compile(r"\[D3BFG\] PLAYERVIEW capture=(\S+) eye=(\S+),(\S+),(\S+) forward=(\S+),(\S+),(\S+) "
                            r"fov=(\S+),(\S+) area=(-?\d+) areas=(\d+) batches=(\d+)")
USERCMD_RE = re.compile(r"\[D3BFG\] USERCMD commands=(\d+) buttons=0x([0-9a-f]+) forward=(-?\d+) right=(-?\d+) "
                        r"angles=(-?\d+),(-?\d+),(-?\d+) impulse=(\d+) sequence=(\d+)")
PLAYER_RE = re.compile(r"\[D3BFG\] PLAYER eye=(\S+),(\S+),(\S+) view=(\S+),(\S+) onground=([01]) crouch=([01]) jump=([01])")
RIGID_RE = re.compile(r"\[D3BFG\] RIGID capture=(\S+) drawn=(\d+) records=(\S+)")
RIGID_POSE_RE = re.compile(r"\[D3BFG\] RIGIDPOSE capture=(\S+) record=(\d+) name=(\S+) rows=(\S+)")
LAYERS_RE = re.compile(r"\[D3BFG\] LAYERS capture=(\S+) batches=(\d+) levels=(\S+)")
# The start room's lights: the hangar cinematic's last camera fires trigger_remove_light, whose
# trigger_relay_41 turns them on before the player gets control. That camera lies in section 2 (the
# hangar), so the first section never fires it; the gate does (the debug build's trigger command),
# then holds the start view, lit by its lightmaps alone, to the reference with the layers it logs.
LAYER_RELAY = "trigger_relay_41"
LAYER_LIGHT = "tim_light_3748"
SOUND_RE = re.compile(r"\[D3BFG\] WORLD sound listener_area=(-?\d+) source_area=(-?\d+) direct=([\d.]+) spatialized=([\d.]+) "
                      r"origin=(-?[\d.]+),(-?[\d.]+),(-?[\d.]+) door_add=([\d.]+)")
# The office's door, which the walk opens: drawn moved by its game entity as it slides open.
DOOR_ENTITY = "tim_func_door_180"
STEP_RE = re.compile(r"\] step (\w+) *\r?\n")
LEG_RE = re.compile(r"\] leg (\w+) *\r?\n")
HUD_RE = re.compile(r"\[D3BFG\] HUD capture=(\S+) movie=([01]) active=([01]) opened=(\d+) draws=(\d+) steps=(\d+) callbacks=(\d+)")
HUD_OPENED_RE = re.compile(r"\[D3BFG\] HUD opened count=(\d+)")
MAP_MEMORY_RE = re.compile(r"\[D3BFG\] MEMORY map(loaded|left) requested=(\d+) backing=(\d+) allocations=(\d+)")

# The front end's 640-wide buffers, which a map load keeps until its loading screen closes.
SCREEN = {"ntsc": (640, 448), "pal": (640, 512)}

# The loading screen's layout (src/ps2/ui/loading_screen.cpp) in id's 640x480 virtual screen.
VIRTUAL_WIDTH = 640.0
VIRTUAL_HEIGHT = 480.0
BAR_WIDTH = 320.0
BAR_HEIGHT = 6.0
BAR_MINIMUM_BAND = 24.0
TRACK = round(0.18 * 255)
FILL = round(0.78 * 255)
# The clear: exact in a 32-bit buffer.
BLACK = 0
# The bar's flat colours and the clear, in a 32-bit buffer.
FLAT_TOLERANCE = 8
# The picture against the GSTX sampled where the GS samples each pixel (its centre at the integer
# coordinate): bilinear weights in 1/16 texel steps move a pixel by a level or two.
PICTURE_TOLERANCE = 8
PICTURE_MIN_MATCH = 0.995
PICTURE_MAX_MEAN = 2.0


# The HUD over the player start's view (hud.bswf's layout in fractions of the screen): what the HUD
# drew must lie in these regions, and the status panel (armor, health, location) and the crosshair
# must have drawn. The handler pins three callbacks: two at activation, one as its screen shows.
HUD_REGIONS = {"status": (0.0, 0.88, 0.47, 1.0), "crosshair": (0.46, 0.44, 0.54, 0.56), "weapon": (0.55, 0.80, 1.0, 1.0)}
HUD_REQUIRED = {"status": 2000, "crosshair": 20}
HUD_DIFFERENCE = 8
HUD_CALLBACKS = 3
# The pistol given at the end: its pickup draws the weapon's HUD icon at the centre and the ammo's
# name at the left, and the weapon panel opens; nothing else changes. Every text size the session
# drew comes from a cooked glyph set, and no HUD material is left out.
WEAPON_GIVEN = "weapon_pistol"
HUD_SETTLE_SECONDS = 1.0
WEAPON_SECONDS = 0.4
# The crosshair turns into the weapon's.
HUD_WEAPON_REGIONS = {"crosshair": HUD_REGIONS["crosshair"], "icon": (0.40, 0.50, 0.60, 0.74), "pickup": (0.0, 0.62, 0.2, 0.74),
                      "weapon": (0.55, 0.80, 1.0, 1.0)}
HUD_WEAPON_REQUIRED = {"icon": 500, "pickup": 100, "weapon": 1500}
GLYPH_FALLBACK_RE = re.compile(r"\[D3BFG\] UI glyph size font=(\S+) scale=(\S+) stroke=(\S+) prerendered=no")
MATERIAL_LEFT_OUT_RE = re.compile(r"\[D3BFG\] SWF material left out name=(\S+)")
# The in-world GUIs (RENDERING_TODO R7 G4): each pass's GUIS line, each drawn GUI's corners in the world,
# and where every bound GUI lies (ps2_world guis list).
GUIS_RE = re.compile(r"\[D3BFG\] GUIS capture=(\S+) drawn=(\d+) batches=(\d+) dropped=(\d+) packet_bytes=(\d+) peak=(\d+) "
                     r"full_passes=(\d+) text_skipped=(\d+) bound=(\d+) entities=(\S+)")
GUIVIEW_RE = re.compile(r"\[D3BFG\] GUIVIEW capture=(\S+) entity=(\S+) corners=(\S+)")
GUIPLACE_RE = re.compile(r"\[D3BFG\] GUIPLACE entity=(\S+) centre=(\S+),(\S+),(\S+) normal=(\S+),(\S+),(\S+) width=([^\s]+)")
GUI_WALK_MEMORY_RE = re.compile(r"\[D3BFG\] MEMORY guiwalk requested=(\d+) backing=(\d+) allocations=(\d+)")
# A GUI and the same view without it: pixels changing by more than GUI_DIFFERENCE in a channel must lie
# within GUI_MARGIN pixels of the drawn GUIs' projected rectangles (GUI_MAX_OUTSIDE at most outside,
# time-driven glows), at least GUI_MIN_INSIDE of them inside.
GUI_DIFFERENCE = 24
GUI_MARGIN = 3
GUI_MAX_OUTSIDE = 0
GUI_MIN_INSIDE = 100
# The walk past the screens (debug builds, setviewpos and noclip): each stop stands in front of a GUI's
# centre along its normal, far enough for the player's 64-degree horizontal view to hold its width, and
# waits for the streamed textures; the stop nearest the corridor north of the office is captured with
# and without its GUI.
GUI_STOP_MIN_DISTANCE = 24.0
GUI_STOP_DISTANCE_PER_WIDTH = 0.9
GUI_STOP_FRAMES = 20
CORRIDOR_POINT = (-3770.0, -2900.0)


def layout(picture_width: int, picture_height: int) -> dict:
    """The picture's rectangle and the bar's, in virtual units, as DrawLoadingScreen computes them."""
    if VIRTUAL_WIDTH * picture_height <= VIRTUAL_HEIGHT * picture_width:
        scale = VIRTUAL_WIDTH / picture_width
    else:
        scale = VIRTUAL_HEIGHT / picture_height
    left = (VIRTUAL_WIDTH - picture_width * scale) * 0.5
    top = (VIRTUAL_HEIGHT - picture_height * scale) * 0.5
    bottom = top + picture_height * scale
    band = VIRTUAL_HEIGHT - bottom
    bar_top = (bottom + (band - BAR_HEIGHT) * 0.5 if band >= BAR_MINIMUM_BAND
               else VIRTUAL_HEIGHT - BAR_MINIMUM_BAND * 0.5 - BAR_HEIGHT * 0.5)
    return {"scale": scale, "left": left, "top": top, "right": left + picture_width * scale, "bottom": bottom,
            "bar_left": (VIRTUAL_WIDTH - BAR_WIDTH) * 0.5, "bar_top": bar_top}


def capture_name(standard: str) -> str:
    return f"loading_{standard}.tga"


def player_capture_name(standard: str, lit: bool = False, textured: bool = False) -> str:
    return f"player_{'textured_' if textured else 'light_' if lit else ''}{standard}.tga"


# Frames the textured view waits for its textures (a GUI's stream in after the pass first plans them).
TEXTURED_SETTLE_FRAMES = 30


def player_view_commands(standard: str) -> list:
    """The player's view untextured and unlit (the vertex colours), then lit by its lightmaps alone;
    textures and lightmaps on again after, and the textured view (checked by eye: the in-world GUIs)."""
    return [f"wait {PLAYER_VIEW_FRAMES}", "ps2_world textures off", "ps2_world lightmaps off", "wait 2",
            f"ps2_capture {player_capture_name(standard)}", "wait 2", "ps2_world lightmaps on", "wait 2",
            f"ps2_capture {player_capture_name(standard, True)}", "wait 2", "ps2_world textures on", f"wait {TEXTURED_SETTLE_FRAMES}",
            f"ps2_capture {player_capture_name(standard, textured=True)}", "wait 2", "ps2_world guis off", "wait 2",
            f"ps2_capture {player_noguis_capture_name(standard)}", "wait 2", "ps2_world guis on", "wait 2"]


def player_noguis_capture_name(standard: str) -> str:
    return f"player_textured_noguis_{standard}.tga"


def gui_capture_name(standard: str, shown: bool) -> str:
    return f"gui_corridor_{'' if shown else 'noguis_'}{standard}.tga"


def gui_places(log: str) -> list:
    """Every bound GUI (GUIPLACE) once, in the order logged: its entity/GUI, centre, normal and width."""
    places = {}
    for entity, *values in GUIPLACE_RE.findall(log):
        numbers = list(map(float, values))
        places.setdefault(entity, {"entity": entity, "centre": tuple(numbers[0:3]), "normal": tuple(numbers[3:6]), "width": numbers[6]})
    return list(places.values())


def gui_stop(place: dict) -> tuple:
    """The eye and yaw (degrees) of the stop in front of a GUI, level with its centre (setviewpos sets
    no pitch, and a tilted console's screen along its normal falls below the view), facing it."""
    distance = max(GUI_STOP_MIN_DISTANCE, place["width"] * GUI_STOP_DISTANCE_PER_WIDTH)
    across = math.hypot(place["normal"][0], place["normal"][1])
    if across < 0.2:
        raise ValueError(f"{place['entity']} faces straight up or down")
    nx, ny = place["normal"][0] / across, place["normal"][1] / across
    eye = (place["centre"][0] + nx * distance, place["centre"][1] + ny * distance, place["centre"][2])
    return eye, math.degrees(math.atan2(-ny, -nx))


def corridor_place(places: list) -> dict:
    return min(places, key=lambda place: math.dist(place["centre"][:2], CORRIDOR_POINT))


def walk_order(places: list) -> list:
    """The GUIs in the order a walk past them takes: each the nearest stop to the last, from the
    corridor where the player's walk ends (a teleport across the section pages a whole cluster of GUIs
    out and in at once, which the debug heap cannot hold)."""
    remaining = list(places)
    ordered = []
    here = (*CORRIDOR_POINT, gui_stop(corridor_place(places))[0][2])
    while remaining:
        nearest = min(remaining, key=lambda place: math.dist(gui_stop(place)[0], here))
        remaining.remove(nearest)
        ordered.append(nearest)
        here = gui_stop(nearest)[0]
    return ordered


def screen_walk_commands(standard: str, places: list) -> list:
    """The walk past every bound GUI in route order (walk_order): the HUD hidden and noclip on, a stop in
    front of each with its GUIS line and ledger; the corridor's stop captured with and without its GUI."""
    commands = ["g_showHud 0", "noclip", "wait 2"]
    corridor = corridor_place(places)
    for place in walk_order(places):
        eye, yaw = gui_stop(place)
        commands += [f'echo "screen {place["entity"]}"', f"setviewpos {eye[0]:.2f} {eye[1]:.2f} {eye[2]:.2f} {yaw:.2f}",
                     f"wait {GUI_STOP_FRAMES}", "ps2_world guis status", "ps2_memory guiwalk"]
        if place is corridor:
            commands += [f"ps2_capture {gui_capture_name(standard, True)}", "wait 2", "ps2_world guis off", "wait 2",
                         f"ps2_capture {gui_capture_name(standard, False)}", "wait 2", "ps2_world guis on", "wait 2"]
    return commands + ["noclip", "g_showHud 1", "wait 2"]


def hud_capture_name(standard: str, textured: bool = False) -> str:
    return f"hud_{'textured_' if textured else ''}{standard}.tga"


def hud_weapon_capture_name(standard: str, given: bool, textured: bool = False) -> str:
    return f"hud_{'weapon' if given else 'end'}_{'textured_' if textured else ''}{standard}.tga"


def models_capture_name(standard: str, view: str) -> str:
    return f"models_{view}_{standard}.tga"


# The game's md5 entities (ENTITY_RENDERING.md E6) draw in every view but those held to the world's
# references, which run with them off (ps2_world models off). On the 128 MB heap (the walk past the
# screens' session: the debug heap's edge leaves no room for the characters' skins on 32 MB), after the
# walk they are turned on, textured and lit, each view with its MODELS line in debug builds
# (ps2_models): a camera from the player start on the security guards behind the reception window
# (marscity_sec_window_1 and _2, NPCS_VIEW: a body on its chair, a head, the other standing), then the
# player's own view, where BFG's shoulder flashlight draws through its weapon depth hack (mars_city1's
# no_Weapons keeps the pistol lowered: it shows only while it lowers after its pickup).
NPCS_VIEW = (-3629.0, -3440.0, 250.0, -3613.0, -3612.0, 222.0)


def model_commands(standard: str, debug: bool) -> list:
    status = ["ps2_models status"] if debug else []
    return ["g_showHud 0", "ps2_world models on", "ps2_world view " + " ".join(f"{value:g}" for value in NPCS_VIEW), f"wait {TEXTURED_SETTLE_FRAMES}",
            f"ps2_capture {models_capture_name(standard, 'npcs')}", "wait 1", *status, "ps2_world off", "wait 2",
            f"ps2_capture {models_capture_name(standard, 'player')}", "wait 1", *status, "ps2_world models off", "g_showHud 1", "wait 2"]


def walk_capture_name(standard: str, leg: str) -> str:
    return f"walk_{leg}_{standard}.tga"


def walk_commands(standard: str, sound: bool) -> list:
    """The walk's legs (WALK) with their captures, and with 'sound' the sound world's walk before them
    and after SOUND_AFTER_LEG."""
    hz = ENGINE_HZ[standard]
    probe = "ps2_world sound " + " ".join(str(value) for value in SOUND_LISTENER + SOUND_SOURCE) + f" {SOUND_MAX:g}"
    commands = [probe] if sound else []
    for name, state, seconds, settle, capture in WALK:
        frames = round(seconds * hz)
        commands += [f'echo "leg {name}"', f"ps2_pad input {' '.join(map(str, state))} {frames}", f"wait {frames + round(settle * hz)}",
                     "ps2_usercmd"]
        if capture:
            commands += [f"ps2_capture {walk_capture_name(standard, name)}", "wait 2"]
        if sound and name == SOUND_AFTER_LEG:
            commands += [probe]
    return commands


def control_commands(standard: str, debug: bool, models: bool = False, models_debug: bool = False) -> list:
    """After the cinematics: the player start with its HUD, textured (for inspection), then untextured
    and unlit with the HUD and without it; with the HUD hidden (g_showHud), the walk through the door
    with its captures, then each control held and released; last, the HUD shown again before and
    after the pistol's pickup."""
    hz = ENGINE_HZ[standard]
    commands = [f"wait {PLAYER_START_FRAMES}", f"ps2_capture {hud_capture_name(standard, True)}", "wait 2",
                "ps2_world textures off", "ps2_world lightmaps off", "wait 2", f"ps2_capture {hud_capture_name(standard)}", "wait 2",
                "g_showHud 0", "wait 2", f"ps2_capture {player_start_capture_name(standard)}", "wait 2", *layer_commands(standard, debug),
                "ps2_usercmd"]
    commands += walk_commands(standard, True)
    for name, state, frames, mid in CONTROLS:
        commands += [f'echo "step {name}"', f"ps2_pad input {' '.join(map(str, state))} {frames}"]
        if mid:
            commands += [f"wait {mid}", "ps2_usercmd", f"wait {frames - mid + SETTLE_FRAMES}"]
        else:
            commands += [f"wait {frames + SETTLE_FRAMES}"]
        commands += ["ps2_usercmd"]
    # The HUD shown again, then the pistol given: its pickup shows the weapon's icon and the ammo's name
    # for about a second (mars_city1 keeps the weapon lowered, so no ammo count draws).
    commands += ["g_showHud 1", f"wait {round(HUD_SETTLE_SECONDS * hz)}", f"ps2_capture {hud_weapon_capture_name(standard, False)}", "wait 2",
                 f"give {WEAPON_GIVEN}", f"wait {round(WEAPON_SECONDS * hz)}", f"ps2_capture {hud_weapon_capture_name(standard, True)}", "wait 2",
                 "ps2_world textures on", "ps2_world lightmaps on", "wait 2", f"ps2_capture {hud_weapon_capture_name(standard, True, True)}",
                 "wait 2"]
    # The game's models (on the 128 MB heap): the guards behind the window, then the player's view.
    if models:
        commands += model_commands(standard, models_debug)
    return commands


def player_start_capture_name(standard: str) -> str:
    return f"player_start_{standard}.tga"


def layer_capture_name(standard: str, switched: bool, textured: bool = False) -> str:
    """The player start lit by its lightmaps (and textured, for inspection) before and after the gate
    switches the start room's lights on."""
    return f"layers_{'on' if switched else 'off'}_{'textured_' if textured else ''}{standard}.tga"


def layer_commands(standard: str, switch: bool) -> list:
    """The start view lit by its lightmaps alone, the start room's lights switched on (LAYER_RELAY, with
    'switch': id's trigger command, which only debug builds keep), the view again, lit and textured; then
    untextured and unlit again for the walk."""
    return ["ps2_world lightmaps on", "wait 2", f"ps2_capture {layer_capture_name(standard, False)}", "wait 2",
            *([f"trigger {LAYER_RELAY}"] if switch else []), "wait 4", f"ps2_capture {layer_capture_name(standard, True)}", "wait 2", "ps2_world textures on", "wait 2",
            f"ps2_capture {layer_capture_name(standard, True, True)}", "wait 2", "ps2_world textures off", "ps2_world lightmaps off", "wait 2"]


def layer_views(log: str) -> dict:
    """Each capture's layers (LAYERS): the batches the layer phase drew and each lit layer's level."""
    views = {}
    for name, batches, levels in LAYERS_RE.findall(log):
        pairs = [] if levels == "-" else [entry.split(":") for entry in levels.split(",")]
        views[name] = {"batches": int(batches), "levels": {int(layer): int(level) for layer, level in pairs}}
    return views


def parse_state(text: str) -> list:
    """Each ps2_usercmd's command and player, in order."""
    commands = [{"buttons": int(m[1], 16), "forward": int(m[2]), "right": int(m[3]), "angles": tuple(map(int, m[4:7])),
                 "impulse": int(m[7]), "sequence": int(m[8])} for m in USERCMD_RE.findall(text)]
    players = [{"eye": tuple(map(float, m[0:3])), "pitch": float(m[3]), "yaw": float(m[4]), "onground": m[5] == "1",
                "crouch": m[6] == "1"} for m in PLAYER_RE.findall(text)]
    if len(commands) != len(players):
        raise ValueError("a USERCMD line has no PLAYER line")
    return list(zip(commands, players))


def angle_delta(after: float, before: float) -> float:
    return (after - before + 180.0) % 360.0 - 180.0


def check_controls(log: str, standard: str) -> tuple[str | None, dict]:
    """Each control's command mid-hold and the player's answer, against the state before it: a
    failure's reason (None when every control passed) and what each step measured."""
    holds = {name: frames for name, _, frames, _ in CONTROLS}
    turn_degrees = YAW_SPEED * holds["turn"] / ENGINE_HZ[standard]
    look_degrees = PITCH_SPEED * holds["look"] / ENGINE_HZ[standard]
    markers = list(STEP_RE.finditer(log))
    if [m[1] for m in markers] != [control[0] for control in CONTROLS]:
        return "the control steps did not all run", {}
    states = parse_state(log[:markers[0].start()])
    if not states:
        return "no command was logged before the controls", {}
    before_command, before = states[-1]
    results = {}
    for index, (name, _, _, mid) in enumerate(CONTROLS):
        end = markers[index + 1].start() if index + 1 < len(markers) else len(log)
        span = parse_state(log[markers[index].end():end])
        if len(span) != (2 if mid else 1):
            return f"{name}: expected {2 if mid else 1} command logs, found {len(span)}", results
        held_command, held = span[0]
        after_command, after = span[-1]
        dx, dy, dz = (after["eye"][i] - before["eye"][i] for i in range(3))
        # Along the view and to its left, from the heading before the step.
        yaw = math.radians(before["yaw"])
        along = dx * math.cos(yaw) + dy * math.sin(yaw)
        left = -dx * math.sin(yaw) + dy * math.cos(yaw)
        held_dz = held["eye"][2] - before["eye"][2]
        checks = {
            "idle": after_command["buttons"] == 0 and after_command["forward"] == 0 and after_command["right"] == 0 and
            after["onground"],
            "forward": held_command["forward"] == 127 and along >= 20 and abs(left) <= 2,
            "strafe": held_command["right"] == -127 and left >= 10 and abs(along) <= 2,
            "turn": held_command["angles"][1] != before_command["angles"][1] and
            abs(angle_delta(after["yaw"], before["yaw"]) + turn_degrees) <= ANGLE_TOLERANCE,
            "look": abs(angle_delta(after["pitch"], before["pitch"]) - look_degrees) <= ANGLE_TOLERANCE,
            "jump": held_command["buttons"] & BUTTON_JUMP != 0 and not held["onground"] and held_dz >= 8 and after["onground"],
            "crouch": held_command["buttons"] & BUTTON_CROUCH != 0 and held["crouch"] and held_dz <= -20 and not after["crouch"] and
            after["eye"][2] - held["eye"][2] >= 20,
            "attackuse": held_command["buttons"] & (BUTTON_ATTACK | BUTTON_USE) == BUTTON_ATTACK | BUTTON_USE,
            "flashlight": held_command["impulse"] == 16 and held_command["sequence"] == before_command["sequence"] + 1,
        }
        results[name] = {"held": held_command, "moved": [round(along, 2), round(left, 2), round(dz, 2)],
                         "yaw": after["yaw"], "pitch": after["pitch"], "held_dz": round(held_dz, 2)}
        if not checks[name]:
            return f"the {name} control did not reach the game: {results[name]}", results
        before_command, before = after_command, after
    return None, results


def check_walk(log: str, views: dict, standard: str) -> tuple[str | None, dict]:
    """Each leg of the walk where the route expects the player: the turns' headings, the briefing's
    teleport (and the player's own view back), the doorway and the corridor past the door."""
    markers = list(LEG_RE.finditer(log))
    if [m[1] for m in markers] != [leg[0] for leg in WALK]:
        return "the walk's legs did not all run", {}
    first_step = STEP_RE.search(log)
    ends = [m.start() for m in markers[1:]] + [first_step.start() if first_step else len(log)]
    results = {}
    for marker, end, (name, _, _, _, capture) in zip(markers, ends, WALK):
        span = parse_state(log[marker.end():end])
        if not span:
            return f"walk {name}: no command log", results
        player = span[0][1]
        x, y, _ = player["eye"]
        yaw = player["yaw"] % 360.0
        view = views.get(walk_capture_name(standard, name)) if capture else None
        results[name] = {"eye": [round(v, 2) for v in player["eye"]], "yaw": round(yaw, 2)}
        if view is not None:
            results[name]["area"] = view["area"]
        heading = {"north": 90.0, "forward": 90.0, "west": 180.0, "briefing": 270.0, "about": 90.0, "doorway": 90.0, "approach": 90.0, "opening": 90.0,
                   "through": 90.0}[name]
        checks = abs(angle_delta(yaw, heading)) <= HEADING_TOLERANCE and player["onground"]
        if name == "forward":
            checks = checks and y >= -3260 and abs(x + 3630) <= 20
        elif name == "briefing":
            checks = checks and abs(x - SARGE_TELEPORT[0]) <= 1 and abs(y - SARGE_TELEPORT[1]) <= 1 and view is not None and \
                abs(view["fov"][1] - PLAYER_FOV_Y) <= 0.01
        elif name in ("doorway", "approach", "opening"):
            checks = checks and DOORWAY_X[0] <= x <= DOORWAY_X[1] and y < DOOR_Y
        elif name == "through":
            checks = checks and DOORWAY_X[0] <= x <= DOORWAY_X[1] and y >= CORRIDOR_Y and view is not None and view["area"] != 2
        if capture and view is None:
            return f"walk {name}: no capture", results
        if not checks:
            return f"the walk's {name} leg ended off the route: {results[name]}", results
    return None, results


def check_door(log: str, standard: str) -> tuple[str | None, dict]:
    """The office's door as the game moves it: closed and drawn at rest before the walk, drawn moved
    (open) by its game entity in the doorway's capture, and the sound walk to the corridor longer by
    s_doorDistanceAdd while it was closed than once it opened."""
    try:
        rigid = rigid_views(log)
    except ValueError as error:
        return str(error), {}
    moved = [leg for leg in DOOR_LEGS if DOOR_ENTITY in rigid.get(walk_capture_name(standard, leg), {}).get("names", {}).values()]
    if not moved:
        return f"no capture of the door's opening drew {DOOR_ENTITY} moved", {}
    doorway = rigid[walk_capture_name(standard, moved[0])]
    start = rigid.get(player_start_capture_name(standard))
    if start is None or start["poses"]:
        return "the player start's capture drew a rigid entity away from its rest pose", {}
    sounds = SOUND_RE.findall(log)
    if len(sounds) != 2:
        return "the sound walks before and during the door's opening are missing", {}
    closed, opened = ({"areas": (int(s[0]), int(s[1])), "spatialized": float(s[3]), "door_add": float(s[7])} for s in sounds)
    if closed["areas"] != opened["areas"] or closed["areas"][0] == closed["areas"][1] or \
            abs(closed["spatialized"] - opened["spatialized"] - closed["door_add"]) > SOUND_TOLERANCE:
        return f"the door did not gate the sound walk: closed {closed}, open {opened}", {}
    pose = next(doorway["poses"][record] for record, name in doorway["names"].items() if name == DOOR_ENTITY)
    return None, {"capture": moved[0], "rigid": len(doorway["records"]), "moved": sorted(doorway["names"].values()),
                  "door_offset": [round(value, 2) for value in pose[1]], "sound_closed": closed["spatialized"],
                  "sound_open": opened["spatialized"], "door_add": closed["door_add"]}


def check_hud(log: str, views: dict, standard: str) -> tuple[str | None, dict]:
    """The HUD opened once with the map, drew at the player start with its callbacks pinned, and drew
    no more once hidden (its draws hold through the walk's captures)."""
    opened = HUD_OPENED_RE.findall(log)
    if len(opened) != 1:
        return "the player's HUD did not open once with the map", {}
    states = {name: {"movie": movie == "1", "active": active == "1", "opened": int(count), "draws": int(draws), "steps": int(steps),
                     "callbacks": int(callbacks)} for name, movie, active, count, draws, steps, callbacks in HUD_RE.findall(log)}
    if set(states) != set(views):
        return "a player view capture logged no HUD state", {}
    hud = states[hud_capture_name(standard)]
    if not hud["movie"] or not hud["active"] or hud["opened"] != 1 or hud["draws"] == 0 or hud["steps"] == 0 or \
            hud["callbacks"] != HUD_CALLBACKS:
        return "the HUD was not open, drawn and advanced with its callbacks at the player start", {}
    start, other = views[hud_capture_name(standard)], views[player_start_capture_name(standard)]
    if any(abs(a - b) > 0.01 for a, b in zip(start["eye"] + start["forward"], other["eye"] + other["forward"])):
        return "the player moved between the captures with and without the HUD", {}
    hidden = states[player_start_capture_name(standard)]["draws"]
    if any(states[walk_capture_name(standard, leg[0])]["draws"] != hidden for leg in WALK if leg[4]):
        return "the HUD drew while g_showHud hid it", {}
    before, given = views[hud_weapon_capture_name(standard, False)], views[hud_weapon_capture_name(standard, True)]
    if any(abs(a - b) > 0.01 for a, b in zip(before["eye"] + before["forward"], given["eye"] + given["forward"])):
        return "the player moved between the captures before and after the pistol", {}
    if states[hud_weapon_capture_name(standard, True)]["draws"] <= states[hud_weapon_capture_name(standard, False)]["draws"]:
        return "the HUD did not draw again once shown", {}
    fallbacks = GLYPH_FALLBACK_RE.findall(log)
    if fallbacks:
        return f"{len(fallbacks)} text sizes drew without a glyph set, first {' '.join(fallbacks[0])}", {}
    left_out = [name for name in MATERIAL_LEFT_OUT_RE.findall(log) if name.startswith("guis/")]
    if left_out:
        return f"the HUD left out its material {left_out[0]}", {}
    return None, states


def hud_regions(width: int, height: int, fractions: dict = HUD_REGIONS) -> dict:
    return {name: (round(x0 * width), round(y0 * height), round(x1 * width), round(y1 * height))
            for name, (x0, y0, x1, y1) in fractions.items()}


def changed_regions(output: Path, standard: str, shown_name: str, hidden_name: str, fractions: dict, required: dict) -> dict:
    """Two captures from one pose: every pixel that changed lies in one of the regions, and each
    required region changed at least its minimum."""
    width, height, shown = renderer_capture.read_tga(output / shown_name)
    size, _, hidden = renderer_capture.read_tga(output / hidden_name)
    if (width, height) != SCREEN[standard] or size != width or len(hidden) != len(shown):
        raise ValueError(f"{shown_name} and {hidden_name} are not both {SCREEN[standard]}")
    regions = hud_regions(width, height, fractions)
    counts = {name: 0 for name in regions}
    outside = []
    for y in range(height):
        for x in range(width):
            offset = (y * width + x) * 3
            if max(abs(a - b) for a, b in zip(shown[offset:offset + 3], hidden[offset:offset + 3])) <= HUD_DIFFERENCE:
                continue
            region = next((name for name, (x0, y0, x1, y1) in regions.items() if x0 <= x < x1 and y0 <= y < y1), None)
            if region is None:
                outside.append((x, y))
            else:
                counts[region] += 1
    if outside:
        raise ValueError(f"{shown_name} changed {len(outside)} pixels outside its regions, first at {outside[0]}")
    for name, minimum in required.items():
        if counts[name] < minimum:
            raise ValueError(f"{shown_name}'s {name} region changed {counts[name]} pixels; expected at least {minimum}")
    return {"changed": counts, "regions": regions}


def verify_hud(output: Path, standard: str) -> dict:
    """The player start with the HUD against the same view without it: every changed pixel in a HUD
    region, the status panel and the crosshair drawn. Then the pistol's pickup against the HUD before
    it: the weapon's icon, the ammo's name and the weapon panel."""
    result = changed_regions(output, standard, hud_capture_name(standard), player_start_capture_name(standard), HUD_REGIONS,
                             HUD_REQUIRED)
    result["weapon"] = changed_regions(output, standard, hud_weapon_capture_name(standard, True),
                                       hud_weapon_capture_name(standard, False), HUD_WEAPON_REGIONS, HUD_WEAPON_REQUIRED)
    return result


def player_views(log: str) -> dict:
    """Each PLAYERVIEW line by capture: the eye, the forward axis, the fields of view and what drew."""
    views = {}
    for name, *numbers in PLAYER_VIEW_RE.findall(log):
        values = list(map(float, numbers[:8]))
        views[name] = {"eye": values[0:3], "forward": values[3:6], "fov": values[6:8], "area": int(numbers[8]),
                       "areas": int(numbers[9]), "batches": int(numbers[10])}
    return views


def rigid_views(log: str) -> dict:
    """Each capture's rigid entities (RIGID, RIGIDPOSE): the drawn records, and each moved one's
    transform from its rest pose as (rows, offset) with its name."""
    views = {}
    for name, count, records in RIGID_RE.findall(log):
        drawn = set() if records == "-" else set(map(int, records.split(",")))
        if len(drawn) != int(count):
            raise ValueError(f"{name}: RIGID names {len(drawn)} records for drawn={count}")
        views[name] = {"records": drawn, "poses": {}, "names": {}}
    for name, record, entity, rows in RIGID_POSE_RE.findall(log):
        values = list(map(float, rows.split(",")))
        if name not in views or int(record) not in views[name]["records"] or len(values) != 12:
            raise ValueError(f"{name}: RIGIDPOSE for record {record} outside its RIGID line")
        views[name]["poses"][int(record)] = ((values[0:3], values[3:6], values[6:9]), values[9:12])
        views[name]["names"][int(record)] = entity
    return views


def driver(identity: str, standard: str, screens: bool, debug: bool = False, models: bool = False):
    """One map change under the loading screen's capture, then the quit; with 'screens' (debug builds,
    whose setviewpos and noclip it needs) the walk past every GUI before leaving."""
    # This session follows the cinematics (the arrival camera's view, then the player's at their end).
    head = ["ps2_skipCinematics 0", "ps2_world models off", f"ps2_capture {capture_name(standard)} {CAPTURE_PERMILLE}", f"map {MAP}",
            f"wait {MAP_FRAMES}", "ps2_memory maploaded", *player_view_commands(standard), *control_commands(standard, screens, models, debug)]
    tail = ["disconnect", "wait 2", "ps2_memory mapleft", f'echo "{run_world.barrier(identity, "left")}"']
    left = lambda log: run_world.echoed(log, run_world.barrier(identity, "left"))
    if screens:
        # The stops come from the GUIs' places, logged once the game has spawned them.
        seen = {}

        def placed(log: str) -> bool:
            if run_world.echoed(log, run_world.barrier(identity, "places")):
                seen["log"] = log
                return True
            return False

        yield head + ["ps2_world guis list", f'echo "{run_world.barrier(identity, "places")}"'], placed
        yield screen_walk_commands(standard, gui_places(seen["log"])) + tail, left
    else:
        yield head + tail, left
    yield ["quit"], lambda log: run_headless.SHUTDOWN_COMPLETE in log


def check_screens(log: str, standard: str) -> tuple[str | None, dict]:
    """The walk past the GUIs: a stop per bound GUI, each drawing it with nothing left out, and the
    ledger at each."""
    places = walk_order(gui_places(log))
    statuses = [match for match in GUIS_RE.findall(log) if match[0] == "status"]
    ledgers = [tuple(map(int, match)) for match in GUI_WALK_MEMORY_RE.findall(log)]
    if not places or len(statuses) != len(places) or len(ledgers) != len(places):
        return f"the walk past the screens logged {len(statuses)} stops and {len(ledgers)} ledgers for {len(places)} GUIs", {}
    missed = [place["entity"] for place, status in zip(places, statuses) if place["entity"] not in status[9].split(",")]
    dropped = [place["entity"] for place, status in zip(places, statuses) if int(status[3]) != 0]
    if missed or dropped:
        return f"the walk past the screens did not draw {missed} or left out draws of {dropped}", {}
    requested = [ledger[0] for ledger in ledgers]
    return None, {"guis": len(places), "corridor": corridor_place(places)["entity"], "peak_packet_bytes": max(int(status[5]) for status in statuses),
                  "requested": {"min": min(requested), "max": max(requested)}, "backing_max": max(ledger[1] for ledger in ledgers)}


def check_models(log: str, standard: str) -> tuple[str | None, dict]:
    """The game's models (debug builds): the guards' view draws game entities, textured, lit by the
    probes; the player's view draws the shoulder flashlight through its weapon depth hack."""
    details = {}
    views = ("npcs", "player")
    for index, view in enumerate(views):
        name = models_capture_name(standard, view)
        at = log.find(f"capture={name}")
        end = log.find(f"capture={models_capture_name(standard, views[index + 1])}") if index + 1 < len(views) else -1
        lines = MODELS_RE.findall(log[at:end if end >= 0 else len(log)]) if at >= 0 else []
        if not lines:
            return f"no MODELS line after {name}", {}
        line = dict(zip(MODELS_FIELDS, (int(value) for value in lines[0][:len(MODELS_FIELDS)])))
        details[view] = line
        if line["game_entities"] < 1 or line["batches"] < 1 or line["textured"] < 1 or line["dropped"] != 0:
            return f"{name}: the game's models did not draw textured: {line}", {}
        if line["ambient_probed"] + line["ambient_fallbacks"] < 1:
            return f"{name}: no model took its light from the probes: {line}", {}
    if details["player"]["depth_hacks"] < 1:
        return f"the player's view drew nothing through the weapon depth hack: {details['player']}", {}
    return None, details


def classify(log: str, identity: str, standard: str, screens: bool, debug: bool = False, models: bool = False) -> tuple[bool, str, dict]:
    """The loading screen's capture and summary lines, the section played with its player and left,
    and the startup ledger recovered at shutdown; with 'screens' the walk past the GUIs; with 'debug'
    the game's models' MODELS lines."""
    if f"{identity}_ready" not in log:
        return False, "stale or missing run identity", {}
    captures = LOADING_CAPTURE_RE.findall(log)
    if len(captures) != 1 or captures[0][0] != capture_name(standard) or captures[0][2] != "1":
        return False, "the loading screen's picture was not captured once", {}
    permille = int(captures[0][1])
    if not CAPTURE_PERMILLE <= permille <= 1000:
        return False, f"the loading capture's bar is at {permille} permille, below {CAPTURE_PERMILLE}", {}
    views = player_views(log)
    expected = {player_capture_name(standard), player_capture_name(standard, True), player_capture_name(standard, textured=True),
                player_noguis_capture_name(standard), player_start_capture_name(standard),
                hud_capture_name(standard), hud_capture_name(standard, True), hud_weapon_capture_name(standard, False),
                hud_weapon_capture_name(standard, True), hud_weapon_capture_name(standard, True, True),
                layer_capture_name(standard, False), layer_capture_name(standard, True), layer_capture_name(standard, True, True)} | \
               {walk_capture_name(standard, leg[0]) for leg in WALK if leg[4]} | \
               ({gui_capture_name(standard, True), gui_capture_name(standard, False)} if screens else set()) | \
               ({models_capture_name(standard, "player")} if models else set())
    if set(views) != expected:
        return False, "the player's view was not captured unlit, lit by its lightmaps, textured, at the player start with and without " \
            "its HUD, along the walk and with the pistol's pickup", {}
    # The guards' camera (ps2_world view, no player view) logs its capture alone.
    if models and f"capture={models_capture_name(standard, 'npcs')} " not in log:
        return False, "the game's models were not captured from the guards' camera", {}
    if any(view["area"] < 0 or view["areas"] == 0 or view["batches"] == 0 for view in views.values()):
        return False, "a player view capture drew no world area", {}
    if abs(views[player_start_capture_name(standard)]["fov"][1] - PLAYER_FOV_Y) > 0.01:
        return False, "the player start's capture is still a cinematic camera's view", {}
    failure, hud = check_hud(log, views, standard)
    if failure is not None:
        return False, failure, {}
    failure, walk = check_walk(log, views, standard)
    if failure is not None:
        return False, failure, {}
    failure, door = check_door(log, standard)
    if failure is not None:
        return False, failure, {}
    failure, controls = check_controls(log, standard)
    if failure is not None:
        return False, failure, {}
    model_views = None
    if models and debug:
        failure, model_views = check_models(log, standard)
        if failure is not None:
            return False, failure, {}
    screen_walk = None
    if screens:
        failure, screen_walk = check_screens(log, standard)
        if failure is not None:
            return False, failure, {}
    loads = LOADING_RE.findall(log)
    if len(loads) != 1:
        return False, "the map load did not log its loading screen once", {}
    name, picture, presents, present_ms, ms, *stages = loads[0]
    loading = {"map": name, "picture": picture == "1", "presents": int(presents), "present_ms": int(present_ms), "ms": int(ms),
               "stages": dict(zip(STAGES, map(int, stages)))}
    if name != MAP or not loading["picture"] or loading["presents"] < MIN_PRESENTS:
        return False, f"the loading screen drew no picture or fewer than {MIN_PRESENTS} redraws", {}
    if any(value <= 0 for value in loading["stages"].values()) or sum(loading["stages"].values()) > loading["ms"]:
        return False, "a load stage was not timed", {}
    changes = run_headless.map_change(log)
    if (len(changes) != 1 or changes[0]["map"] != MAP or changes[0]["section"] != 0 or not changes[0]["in_game"] or
            not changes[0]["player"] or not changes[0]["left"]):
        return False, "the map did not play its first section with its player and leave it", {}
    ledgers = {kind: {"requested": int(requested), "backing": int(backing), "allocations": int(count)}
               for kind, requested, backing, count in MAP_MEMORY_RE.findall(log)}
    if set(ledgers) != {"loaded", "left"}:
        return False, "the map's ledger checkpoints are missing", {}
    memory = run_headless.MEMORY_RE.findall(log)
    if len(memory) != 1 or tuple(map(int, memory[0][:3])) != BASELINE or memory[0][:3] != memory[0][3:6]:
        return False, "production shutdown did not recover the startup allocation ledger", {}
    return True, "mars_city1 loaded its first section under the loading screen, drew the player's view, walked through the " \
        "office's door with the pad as the game opened it, took its controls and left it", {"capture_permille": permille, "loading": loading, "player_views": views, "hud": hud, "walk": walk, "door": door, "controls": controls,
                        "map": changes[0],
                        "ledgers": ledgers, "screen_walk": screen_walk, "models": model_views}


def pixel(pixels: bytes, width: int, x: int, y: int) -> tuple:
    offset = (y * width + x) * 3
    return tuple(pixels[offset:offset + 3])


def verify_walk_views(output: Path, standard: str, log: str) -> dict:
    """The slice's walk captures (the menu session's) against the section's cooked world, unlit."""
    world = output / "base/maps" / (MAP + ".section0.d3wd")
    images = output / "references"
    images.mkdir(exist_ok=True)
    views = player_views(log)
    rigid = rigid_views(log)
    results = {}
    for name in (walk_capture_name(standard, leg[0]) for leg in WALK if leg[4]):
        view = views[name]
        bits = [int(capture[4]) for capture in run_world.CAPTURE_RE.findall(log) if capture[0] == name]
        if len(bits) != 1:
            raise ValueError(f"{name} has no capture line")
        eye = tuple(view["eye"])
        target = tuple(e + 100.0 * f for e, f in zip(eye, view["forward"]))
        triangles = world_reference.load_cooked_triangles(world, rigid=rigid.get(name))
        share = world_reference.compare_image(output / name, triangles, (eye, target), bits[0], world_reference.CLEAR_RGB, images, name[:-4],
                                              None, view["fov"][1])
        if share < PLAYER_MIN_MATCH:
            raise ValueError(f"{name}: {share:.2f}% of the slice's view matches its reference; expected at least {PLAYER_MIN_MATCH}%")
        results[name[:-4]] = {"capture": name, "bits": bits[0], "match_percent": round(share, 2), "minimum_percent": PLAYER_MIN_MATCH, **view}
    return results


def verify_player_view(output: Path, standard: str, log: str, switched: bool) -> dict:
    """The player view's captures against the section's cooked world drawn from the logged pose
    (world_reference.py, the world viewer's comparison): the unlit one with its vertex colours, the
    other with the lightmap pass's model. References and differences go under references/."""
    if not LIGHTMAP_PAGES.is_file():
        raise ValueError(f"missing {LIGHTMAP_PAGES}; run make world-cook-retail")
    world = output / "base/maps" / (MAP + ".section0.d3wd")
    images = output / "references"
    images.mkdir(exist_ok=True)
    views = player_views(log)
    rigid = rigid_views(log)
    layers = layer_views(log)
    results = {}
    captures = [(False, player_capture_name(standard)), (True, player_capture_name(standard, True)),
                (False, player_start_capture_name(standard)), (True, layer_capture_name(standard, False)),
                (True, layer_capture_name(standard, True))] + [(False, walk_capture_name(standard, leg[0])) for leg in WALK if leg[4]]
    pages = world_reference.load_lightmap_pages(LIGHTMAP_PAGES)

    # The start room's layer: dark before the switch, at its full level after it, its batches drawn; dark
    # in both without the switch (release builds).
    cooked = d3wd.load(world)
    room = next(index for index, layer in enumerate(cooked.layers) if LAYER_LIGHT in layer.lights)
    before, after = layers.get(layer_capture_name(standard, False)), layers.get(layer_capture_name(standard, True))
    lit = after is not None and after["levels"].get(room) == world_reference.LAYER_STEPS and before is not None and \
        after["batches"] > before["batches"]
    if before is None or after is None or before["levels"].get(room, 0) != 0 or (lit if not switched else not lit) or \
            (not switched and after["levels"].get(room, 0) != 0):
        raise ValueError(f"the start room's layer {room} was not dark before {LAYER_RELAY} and {'lit' if switched else 'dark'} after it: "
                         f"{before} {after}")
    for lit, name in captures:
        view = views[name]
        bits = [int(capture[4]) for capture in run_world.CAPTURE_RE.findall(log) if capture[0] == name]
        if len(bits) != 1:
            raise ValueError(f"{name} has no capture line")
        eye = tuple(view["eye"])
        target = tuple(e + 100.0 * f for e, f in zip(eye, view["forward"]))
        triangles = world_reference.load_cooked_triangles(world, lightmaps=lit, rigid=rigid.get(name))
        lit_layers = world_reference.load_cooked_layers(world, layers[name]["levels"]) if lit and name in layers else None
        share = world_reference.compare_image(output / name, triangles, (eye, target),
                                              bits[0], world_reference.CLEAR_RGB, images, name[:-4],
                                              pages if lit else None, view["fov"][1], lit_layers)
        if share < PLAYER_MIN_MATCH:
            raise ValueError(f"{name}: {share:.2f}% of the player's view matches its reference; expected at least {PLAYER_MIN_MATCH}%")
        moved = sorted(rigid[name]["names"].values()) if name in rigid else []
        results[name[:-4]] = {"capture": name, "bits": bits[0], "match_percent": round(share, 2), "layers": layers.get(name),
                                                "minimum_percent": PLAYER_MIN_MATCH, "rigid": len(rigid.get(name, {}).get("records", ())),
                                                "moved": moved, **view}
    return results


def verify_gui_views(output: Path, standard: str, log: str, screens: bool) -> dict:
    """Each GUI capture against the same view without its GUIs: what changed lies within the drawn GUIs'
    projected rectangles (GUIVIEW corners through the PLAYERVIEW pose), and inside them enough did."""
    views = player_views(log)
    pairs = [(player_capture_name(standard, textured=True), player_noguis_capture_name(standard))]
    if screens:
        pairs.append((gui_capture_name(standard, True), gui_capture_name(standard, False)))
    results = {}
    for shown, hidden in pairs:
        width, height, with_gui = renderer_capture.read_tga(output / shown)
        _, _, without = renderer_capture.read_tga(output / hidden)
        view = views[shown]
        eye = tuple(view["eye"])
        target = tuple(e + 100.0 * f for e, f in zip(eye, view["forward"]))
        rectangles = []
        entities = []
        for name, entity, corners in GUIVIEW_RE.findall(log):
            if name != shown:
                continue
            points = [world_reference.project_point(tuple(map(float, corner.split(","))), eye, target, width, height, view["fov"][1])
                      for corner in corners.split(";")]
            entities.append(entity)
            if any(point is None for point in points):
                rectangles.append((0, 0, width, height))
                continue
            xs, ys = [point[0] for point in points], [point[1] for point in points]
            rectangles.append((min(xs) - GUI_MARGIN, min(ys) - GUI_MARGIN, max(xs) + GUI_MARGIN, max(ys) + GUI_MARGIN))
        if not entities:
            raise ValueError(f"{shown} drew no GUI")
        inside = outside = 0
        for y in range(height):
            for x in range(width):
                if max(abs(a - b) for a, b in zip(pixel(with_gui, width, x, y), pixel(without, width, x, y))) <= GUI_DIFFERENCE:
                    continue
                if any(left <= x + 0.5 <= right and top <= y + 0.5 <= bottom for left, top, right, bottom in rectangles):
                    inside += 1
                else:
                    outside += 1
        if outside > GUI_MAX_OUTSIDE or inside < GUI_MIN_INSIDE:
            raise ValueError(f"{shown}: {inside} pixels changed inside the GUIs' rectangles (at least {GUI_MIN_INSIDE}) and {outside} "
                             f"outside them (at most {GUI_MAX_OUTSIDE})")
        results[shown[:-4]] = {"entities": entities, "rectangles": [[round(value, 1) for value in rectangle] for rectangle in rectangles],
                               "changed_inside": inside, "changed_outside": outside}
    return results


def verify_capture(path: Path, picture: ui_gstx.Texture, standard: str, permille: int) -> dict:
    """The capture against the loading screen's layout: the picture sampled from its GSTX, the black
    bands, and the bar's fill and track either side of the fill's edge."""
    width, height, pixels = renderer_capture.read_tga(path)
    if (width, height) != SCREEN[standard]:
        raise ValueError(f"loading capture is {width}x{height}; expected {SCREEN[standard]}")
    place = layout(picture.width, picture.height)
    sx, sy = width / VIRTUAL_WIDTH, height / VIRTUAL_HEIGHT

    # The picture: every third pixel two pixels inside its rectangle.
    differences = []
    for y in range(int(place["top"] * sy) + 2, int(place["bottom"] * sy) - 2, 3):
        for x in range(int(place["left"] * sx) + 2, int(place["right"] * sx) - 2, 3):
            u = (x / sx - place["left"]) / place["scale"]
            v = (y / sy - place["top"]) / place["scale"]
            expected = picture.sample(u, v)
            if expected is None:
                raise ValueError(f"loading capture pixel ({x},{y}) maps outside the picture's placements")
            differences.append(max(abs(a - e) for a, e in zip(pixel(pixels, width, x, y), expected[:3])))
    matched = sum(1 for difference in differences if difference <= PICTURE_TOLERANCE) / len(differences)
    mean = sum(differences) / len(differences)
    if matched < PICTURE_MIN_MATCH or mean > PICTURE_MAX_MEAN:
        raise ValueError(f"loading picture matches {matched:.4f} of {len(differences)} pixels within {PICTURE_TOLERANCE} "
                         f"(mean difference {mean:.2f}); expected {PICTURE_MIN_MATCH} and at most {PICTURE_MAX_MEAN}")

    # The bands above and below the picture are the clear, but for the bar.
    bar_rows = range(int(place["bar_top"] * sy) - 2, int((place["bar_top"] + BAR_HEIGHT) * sy) + 3)
    band_rows = [y for y in range(0, int(place["top"] * sy) - 1)] + \
                [y for y in range(int(place["bottom"] * sy) + 2, height) if y not in bar_rows]
    for y in band_rows:
        for x in range(0, width, 4):
            if max(pixel(pixels, width, x, y)) > BLACK + FLAT_TOLERANCE:
                raise ValueError(f"loading band pixel ({x},{y}) is {pixel(pixels, width, x, y)}; expected the black clear")

    # The bar: filled to the logged fraction, the track beyond, three pixels clear of each edge.
    edge = (place["bar_left"] + BAR_WIDTH * permille / 1000.0) * sx
    left, right = place["bar_left"] * sx, (place["bar_left"] + BAR_WIDTH) * sx
    rows = range(int(place["bar_top"] * sy) + 1, int((place["bar_top"] + BAR_HEIGHT) * sy))
    checked = {"fill": 0, "track": 0}
    for y in rows:
        for x in range(int(left) + 3, int(right) - 3):
            if abs(x - edge) < 3:
                continue
            kind = "fill" if x < edge else "track"
            expected = FILL if kind == "fill" else TRACK
            actual = pixel(pixels, width, x, y)
            if any(abs(channel - expected) > FLAT_TOLERANCE for channel in actual):
                raise ValueError(f"loading bar {kind} pixel ({x},{y}) is {actual}; expected grey {expected}")
            checked[kind] += 1
    if checked["fill"] == 0 or (permille < 1000 and checked["track"] == 0):
        raise ValueError("the loading capture's bar has no fill or track pixels to check")
    return {"capture": path.name, "width": width, "height": height, "permille": permille, "picture_pixels": len(differences),
            "picture_matched": round(matched, 5), "picture_mean_difference": round(mean, 3), "bar_pixels": checked}


# The menu session's steps: keys pressed, frames waited, then the shell's active screen and session
# state (MenuHandler.h's shellAreas_t: 1 root, 3 Campaign, 6 New Game, 23 Difficulty). The menu opens
# on the root, its user signed in.
MENU_STEPS = (("root", (), 90, 1, "IDLE"), ("campaign", ("enter",), 60, 3, "IDLE"),
              ("newgame", ("enter",), 60, 6, "IDLE"), ("difficulty", ("enter",), 60, 23, "IDLE"))
# Captured on these steps, for inspection; the loading screen's capture is checked.
MENU_CAPTURES = ("newgame", "difficulty")
# After leaving the map, the reopened menu draws for this many frames before its status and capture.
MENU_RETURN_FRAMES = 90
# The vertical slice: from the menu's New Game the cinematics are skipped (ps2_skipCinematics, on by
# default), so the player plays this many frames after the load (the start's 1.5 s fade, then the
# arrival camera ends at once) and walks WALK's route, untextured and unlit with the HUD hidden, its
# captures held to the references; then the walk's end textured, for inspection.
SLICE_START_FRAMES = 240


def slice_capture_name(standard: str) -> str:
    return f"slice_end_textured_{standard}.tga"
MENU_STATUS_RE = re.compile(r"\[D3BFG\] RETAIL menu screen=(-?\d+) next=(-?\d+) session=(\w+)")
# The world viewer shares the game's render world: it refuses to load another over a played map.
WORLD_REFUSED = "[D3BFG] WORLD load refused: the game holds a map"
MENU_MEMORY_RE = re.compile(r"\[D3BFG\] MEMORY (menu|maploaded|mapleft|menuback) requested=(\d+) backing=(\d+) allocations=(\d+)")


def menu_capture_name(standard: str, step: str) -> str:
    return f"menu_{step}_{standard}.tga"


def menu_driver(identity: str, standard: str):
    """The menu's steps to Difficulty, then Marine, which starts the map; nothing more may be queued
    until it loads (Common runs the shell's map command after every line already queued). Then the
    map is left, and the reopened menu's status and capture."""
    commands = []
    for step, keys, frames, _, _ in MENU_STEPS:
        commands += [*(f"ps2_uiRetail key {key}" for key in keys), f"wait {frames}", "ps2_uiRetail status",
                     f'echo "{run_world.barrier(identity, step)}"']
        if step in MENU_CAPTURES:
            commands += [f"ps2_capture {menu_capture_name(standard, step)}", "wait 1"]
    commands += ["ps2_memory menu", f"ps2_capture {menu_capture_name(standard, 'loading')} {CAPTURE_PERMILLE}", "ps2_uiRetail key enter"]
    yield commands, lambda log: run_headless.MAP_LOADED_RE.search(log) is not None
    # The walk's captures are held to references of the world alone: the game's models off until the
    # slice's capture, which shows them.
    walk = ["ps2_world models off", "ps2_world textures off", "ps2_world lightmaps off", "g_showHud 0", "wait 2", "ps2_usercmd",
            *walk_commands(standard, False), "ps2_world models on", "ps2_world textures on", "ps2_world lightmaps on", "g_showHud 1", "wait 2",
            f"ps2_capture {slice_capture_name(standard)}", "wait 2"]
    yield ([f"wait {MAP_FRAMES}", "ps2_memory maploaded", f"wait {SLICE_START_FRAMES}", *walk, f"ps2_world load {MAP}", "disconnect",
            f"wait {MENU_RETURN_FRAMES}", "ps2_memory mapleft",
            "ps2_uiRetail status", f'echo "{run_world.barrier(identity, "back")}"', f"ps2_capture {menu_capture_name(standard, 'back')}",
            "wait 1", "ps2_memory menuback", f'echo "{run_world.barrier(identity, "left")}"'],
           lambda log: run_world.echoed(log, run_world.barrier(identity, "left")))
    yield ["quit"], lambda log: run_headless.SHUTDOWN_COMPLETE in log


def menu_state(log: str, identity: str, step: str) -> tuple | None:
    """The shell's screen and session in the last menu status before a step's barrier."""
    marker = re.search(re.escape(run_world.barrier(identity, step)) + r" +\r?\n", log)
    if marker is None:
        return None
    states = MENU_STATUS_RE.findall(log[:marker.start()])
    return (int(states[-1][0]), states[-1][2]) if states else None


def classify_menu(log: str, identity: str, standard: str) -> tuple[bool, str, dict]:
    """Every menu step on its screen, the map started from Difficulty under the loading screen, played
    and left, the menu back on its root signed in, and the startup ledger recovered at shutdown."""
    if f"{identity}_ready" not in log:
        return False, "stale or missing run identity", {}
    steps = {}
    for step, _, _, screen, session in MENU_STEPS:
        state = menu_state(log, identity, step)
        if state != (screen, session):
            return False, f"the menu's {step} step shows screen and session {state}, not {(screen, session)}", {}
        steps[step] = {"screen": state[0], "session": state[1]}
    if "]map " in log or log.count("Execute Map Change") != 1:
        return False, "the map did not start once, from the menu", {}
    captures = LOADING_CAPTURE_RE.findall(log)
    if len(captures) != 1 or captures[0][0] != menu_capture_name(standard, "loading") or captures[0][2] != "1":
        return False, "the loading screen's picture was not captured once", {}
    permille = int(captures[0][1])
    if not CAPTURE_PERMILLE <= permille <= 1000:
        return False, f"the loading capture's bar is at {permille} permille, below {CAPTURE_PERMILLE}", {}
    changes = run_headless.map_change(log)
    if (len(changes) != 1 or changes[0]["map"] != MAP or changes[0]["section"] != 0 or not changes[0]["in_game"] or
            not changes[0]["player"] or not changes[0]["left"]):
        return False, "the map did not play its first section with its player and leave it", {}
    if log.count(WORLD_REFUSED) != 1:
        return False, "the world viewer loaded over the game's map instead of refusing", {}
    views = player_views(log)
    expected = {walk_capture_name(standard, leg[0]) for leg in WALK if leg[4]} | {slice_capture_name(standard)}
    if set(views) != expected:
        return False, "the slice's walk was not captured along its route", {}
    failure, walk = check_walk(log, views, standard)
    if failure is not None:
        return False, f"the slice: {failure}", {}
    back = menu_state(log, identity, "back")
    if back != (1, "IDLE"):
        return False, f"the menu did not reopen on its root, signed in: {back}", {}
    ledgers = {kind: {"requested": int(requested), "backing": int(backing), "allocations": int(count)}
               for kind, requested, backing, count in MENU_MEMORY_RE.findall(log)}
    if set(ledgers) != {"menu", "maploaded", "mapleft", "menuback"}:
        return False, "the menu session's ledger checkpoints are missing", {}
    memory = run_headless.MEMORY_RE.findall(log)
    if len(memory) != 1 or tuple(map(int, memory[0][:3])) != BASELINE or memory[0][:3] != memory[0][3:6]:
        return False, "production shutdown did not recover the startup allocation ledger", {}
    return True, "the menu's New Game loaded mars_city1's first section under the loading screen, skipped its cinematics, " \
        "walked through the office's door into the corridor, and leaving it reopened the menu", \
        {"steps": steps, "capture_permille": permille, "map": changes[0], "walk": walk, "ledgers": ledgers}


def stage_menu_package(args: argparse.Namespace, output: Path, standard: str) -> Path:
    if not PICTURE.is_file():
        raise ValueError(f"missing loading picture {PICTURE}; run make map-cook-retail")
    return stage_retail(build_directory(args), output, standard, args.catalog, movies=True, menu=True, retail_data=args.data, maps=(MAP,))


def stage_package(args: argparse.Namespace, output: Path, standard: str) -> Path:
    if not PICTURE.is_file():
        raise ValueError(f"missing loading picture {PICTURE}; run make map-cook-retail")
    return stage(build_directory(args), output, standard, retail_data=args.data, catalog=args.catalog, maps=(MAP,))


def build_directory(args: argparse.Namespace) -> str:
    """The build the session stages: build/debug-heapN for a heap above 32 MB (make HEAP_ARENA_MB=N)."""
    return args.build if args.heap == 32 else f"debug-heap{args.heap}"


def run(args: argparse.Namespace, standard: str, version: str) -> bool:
    # The walk past the screens (G4, --screens) runs on a heap above 32 MB: the debug heap stays at its
    # edge through it, and the GUIs' page-outs tip it over at varying stops. Its ledgers are measured
    # against 32 MB. Since R4 E6 the console session's debug run needs the larger heap anyway, and there
    # it captures the game's models.
    screens = args.screens
    models = args.heap > 32

    def verify(name: str, player: bool = False, walk: bool = False):
        def check(output: Path) -> dict:
            log = run_headless.read_log(output)
            permille = int(LOADING_CAPTURE_RE.findall(log)[0][1])
            picture = ui_gstx.read_texture(output / "base/maps" / (MAP + ".loadscreen.gstx"))
            result = verify_capture(output / name, picture, standard, permille)
            if player:
                result["player_view"] = verify_player_view(output, standard, log, screens)
                result["hud"] = verify_hud(output, standard)
                result["guis"] = verify_gui_views(output, standard, log, screens)
            if walk:
                result["walk_views"] = verify_walk_views(output, standard, log)
            return result
        return check

    if args.session in (None, "console") and not run_world.run_session(
            args, standard, version, "map_retail", lambda output: stage_package(args, output, standard),
            lambda identity: driver(identity, standard, screens, args.build == "debug", models),
            lambda log, identity: classify(log, identity, standard, screens, args.build == "debug", models),
            verify(capture_name(standard), True), PICTURE):
        return False
    return args.session == "console" or run_world.run_session(
        args, standard, version, "map_menu", lambda output: stage_menu_package(args, output, standard),
        lambda identity: menu_driver(identity, standard), lambda log, identity: classify_menu(log, identity, standard),
        verify(menu_capture_name(standard, "loading"), walk=True), PICTURE)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", choices=("debug", "release"), default="debug")
    parser.add_argument("--catalog", type=Path, default=REPO_ROOT / "build/ui-retail",
                        help="the cooked retail UI (make ui-cook) the visible console draws its charset from")
    parser.add_argument("--data", type=Path, default=REPO_ROOT / "gamedata/d3_bfg", help="the retail installation")
    parser.add_argument("--standard", choices=("ntsc", "pal"), help="default: both, one session each")
    parser.add_argument("--session", choices=("console", "menu"), help="default: both, the console's map command and the menu's New Game")
    parser.add_argument("--heap", type=int, default=32,
                        help="the build's HEAP_ARENA_MB; above 32 (build/debug-heapN, PCSX2's ExtraMemory for the run) the console "
                             "session also captures the game's models")
    parser.add_argument("--screens", action="store_true",
                        help="the console session walks past every GUI of section 0 (setviewpos, noclip; a heap above 32 MB)")
    parser.add_argument("--emulator", type=Path, default=smoke.DEFAULT_EMULATOR)
    parser.add_argument("--config", type=Path, default=smoke.DEFAULT_CONFIG)
    # The console session waits out the cinematics and the briefing, then walks past the screens (debug):
    # about 5 minutes past the ready line.
    parser.add_argument("--timeout-scale", type=float, default=2.5, help="multiplies the watchdogs")
    args = parser.parse_args()
    if not 0 < args.timeout_scale <= 10:
        parser.error("timeout scale must be positive and at most 10")
    if not 32 <= args.heap <= 128 or (args.heap > 32 and args.build != "debug"):
        parser.error("a heap above 32 MB is a debug build's (make HEAP_ARENA_MB=N)")
    if args.screens and (args.heap == 32 or args.session == "menu"):
        parser.error("the walk past the screens is the console session's, on a heap above 32 MB")
    if args.screens:
        args.session = "console"
    original = None
    try:
        if smoke.emulator_is_running(args.emulator):
            raise ValueError("an emulator is already running; close it before starting the map session")
        smoke.check_config(args.config)
        version = smoke.emulator_version(args.emulator)
        # PCSX2's 128 MB of EE memory for the run, its setting restored after (run_mapspawn.py's way).
        original = run_mapspawn.set_extra_memory(args.config, True) if args.heap > 32 else None
        for standard in (args.standard,) if args.standard else ("ntsc", "pal"):
            if not run(args, standard, version):
                return 1
    except (OSError, ValueError) as error:
        print(f"FAIL map-retail: {error}", flush=True)
        return 1
    finally:
        if original is not None:
            args.config.write_text(original)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
