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

A second session per standard starts the same map from the native menu, which the package opens at
boot on the retail data: it signs in, enters Campaign, New Game and Doom 3's Difficulty, and selects
Marine, which starts the map without the intro (the PS2 admits neither its text crawl nor its
cinematic). Each screen must be the shell's own when its step ends. The map load releases the menu,
draws the loading screen, captured and checked as above, and loads the section; leaving the map
opens the menu again on its root screen, still signed in. With the map loaded, the world viewer must
refuse to load another into the game's render world.
"""

import argparse
from pathlib import Path
import re

import renderer_capture
import run_headless
import run_pcsx2_test as smoke
import run_world
import ui_gstx
import world_reference
from run_world_retail import MIN_MATCH as PLAYER_MIN_MATCH
from run_console import BASELINE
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


def player_capture_name(standard: str, lit: bool = False) -> str:
    return f"player_{'light_' if lit else ''}{standard}.tga"


def player_view_commands(standard: str) -> list:
    """The player's view untextured and unlit (the vertex colours), then lit by its lightmaps alone;
    textures and lightmaps on again after."""
    return [f"wait {PLAYER_VIEW_FRAMES}", "ps2_world textures off", "ps2_world lightmaps off", "wait 2",
            f"ps2_capture {player_capture_name(standard)}", "wait 2", "ps2_world lightmaps on", "wait 2",
            f"ps2_capture {player_capture_name(standard, True)}", "wait 2", "ps2_world textures on"]


def player_views(log: str) -> dict:
    """Each PLAYERVIEW line by capture: the eye, the forward axis, the fields of view and what drew."""
    views = {}
    for name, *numbers in PLAYER_VIEW_RE.findall(log):
        values = list(map(float, numbers[:8]))
        views[name] = {"eye": values[0:3], "forward": values[3:6], "fov": values[6:8], "area": int(numbers[8]),
                       "areas": int(numbers[9]), "batches": int(numbers[10])}
    return views


def driver(identity: str, standard: str):
    """One map change under the loading screen's capture, then the quit."""
    yield ([f"ps2_capture {capture_name(standard)} {CAPTURE_PERMILLE}", f"map {MAP}", f"wait {MAP_FRAMES}", "ps2_memory maploaded",
            *player_view_commands(standard), "disconnect", "wait 2", "ps2_memory mapleft", f'echo "{run_world.barrier(identity, "left")}"'],
           lambda log: run_world.echoed(log, run_world.barrier(identity, "left")))
    yield ["quit"], lambda log: run_headless.SHUTDOWN_COMPLETE in log


def classify(log: str, identity: str, standard: str) -> tuple[bool, str, dict]:
    """The loading screen's capture and summary lines, the section played with its player and left,
    and the startup ledger recovered at shutdown."""
    if f"{identity}_ready" not in log:
        return False, "stale or missing run identity", {}
    captures = LOADING_CAPTURE_RE.findall(log)
    if len(captures) != 1 or captures[0][0] != capture_name(standard) or captures[0][2] != "1":
        return False, "the loading screen's picture was not captured once", {}
    permille = int(captures[0][1])
    if not CAPTURE_PERMILLE <= permille <= 1000:
        return False, f"the loading capture's bar is at {permille} permille, below {CAPTURE_PERMILLE}", {}
    views = player_views(log)
    if set(views) != {player_capture_name(standard), player_capture_name(standard, True)}:
        return False, "the player's view was not captured unlit and lit by its lightmaps", {}
    if any(view["area"] < 0 or view["areas"] == 0 or view["batches"] == 0 for view in views.values()):
        return False, "a player view capture drew no world area", {}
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
    return True, "mars_city1 loaded its first section under the loading screen, drew the player's view and left it", \
        {"capture_permille": permille, "loading": loading, "player_views": views, "map": changes[0], "ledgers": ledgers}


def pixel(pixels: bytes, width: int, x: int, y: int) -> tuple:
    offset = (y * width + x) * 3
    return tuple(pixels[offset:offset + 3])


def verify_player_view(output: Path, standard: str, log: str) -> dict:
    """The player view's captures against the section's cooked world drawn from the logged pose
    (world_reference.py, the world viewer's comparison): the unlit one with its vertex colours, the
    other with the lightmap pass's model. References and differences go under references/."""
    if not LIGHTMAP_PAGES.is_file():
        raise ValueError(f"missing {LIGHTMAP_PAGES}; run make world-cook-retail")
    world = output / "base/maps" / (MAP + ".section0.d3wd")
    images = output / "references"
    images.mkdir(exist_ok=True)
    views = player_views(log)
    results = {}
    for lit in (False, True):
        name = player_capture_name(standard, lit)
        view = views[name]
        bits = [int(capture[4]) for capture in run_world.CAPTURE_RE.findall(log) if capture[0] == name]
        if len(bits) != 1:
            raise ValueError(f"{name} has no capture line")
        eye = tuple(view["eye"])
        target = tuple(e + 100.0 * f for e, f in zip(eye, view["forward"]))
        share = world_reference.compare_image(output / name, world_reference.load_cooked_triangles(world, lightmaps=lit), (eye, target),
                                              bits[0], world_reference.CLEAR_RGB, images, name[:-4],
                                              world_reference.load_lightmap_pages(LIGHTMAP_PAGES) if lit else None, view["fov"][1])
        if share < PLAYER_MIN_MATCH:
            raise ValueError(f"{name}: {share:.2f}% of the player's view matches its reference; expected at least {PLAYER_MIN_MATCH}%")
        results["light" if lit else "unlit"] = {"capture": name, "bits": bits[0], "match_percent": round(share, 2),
                                                "minimum_percent": PLAYER_MIN_MATCH, **view}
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
# state (MenuHandler.h's shellAreas_t: 0 start, 1 root, 3 Campaign, 6 New Game, 23 Difficulty).
MENU_STEPS = (("start", (), 60, 0, "PRESS_START"), ("root", ("enter",), 90, 1, "IDLE"), ("campaign", ("enter",), 60, 3, "IDLE"),
              ("newgame", ("enter",), 60, 6, "IDLE"), ("difficulty", ("enter",), 60, 23, "IDLE"))
# Captured on these steps, for inspection; the loading screen's capture is checked.
MENU_CAPTURES = ("newgame", "difficulty")
# After leaving the map, the reopened menu draws for this many frames before its status and capture.
MENU_RETURN_FRAMES = 90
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
    yield ([f"wait {MAP_FRAMES}", "ps2_memory maploaded", f"ps2_world load {MAP}", "disconnect", f"wait {MENU_RETURN_FRAMES}", "ps2_memory mapleft",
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
    return True, "the menu's New Game loaded mars_city1's first section under the loading screen, and leaving it reopened the menu", \
        {"steps": steps, "capture_permille": permille, "map": changes[0], "ledgers": ledgers}


def stage_menu_package(args: argparse.Namespace, output: Path, standard: str) -> Path:
    if not PICTURE.is_file():
        raise ValueError(f"missing loading picture {PICTURE}; run make map-cook-retail")
    return stage_retail(args.build, output, standard, args.catalog, movies=True, menu=True, retail_data=args.data, maps=(MAP,))


def stage_package(args: argparse.Namespace, output: Path, standard: str) -> Path:
    if not PICTURE.is_file():
        raise ValueError(f"missing loading picture {PICTURE}; run make map-cook-retail")
    return stage(args.build, output, standard, retail_data=args.data, catalog=args.catalog, maps=(MAP,))


def run(args: argparse.Namespace, standard: str, version: str) -> bool:
    def verify(name: str, player: bool = False):
        def check(output: Path) -> dict:
            log = run_headless.read_log(output)
            permille = int(LOADING_CAPTURE_RE.findall(log)[0][1])
            picture = ui_gstx.read_texture(output / "base/maps" / (MAP + ".loadscreen.gstx"))
            result = verify_capture(output / name, picture, standard, permille)
            if player:
                result["player_view"] = verify_player_view(output, standard, log)
            return result
        return check

    if args.session in (None, "console") and not run_world.run_session(
            args, standard, version, "map_retail", lambda output: stage_package(args, output, standard),
            lambda identity: driver(identity, standard), lambda log, identity: classify(log, identity, standard),
            verify(capture_name(standard), True), PICTURE):
        return False
    return args.session == "console" or run_world.run_session(
        args, standard, version, "map_menu", lambda output: stage_menu_package(args, output, standard),
        lambda identity: menu_driver(identity, standard), lambda log, identity: classify_menu(log, identity, standard),
        verify(menu_capture_name(standard, "loading")), PICTURE)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", choices=("debug", "release"), default="debug")
    parser.add_argument("--catalog", type=Path, default=REPO_ROOT / "build/ui-retail",
                        help="the cooked retail UI (make ui-cook) the visible console draws its charset from")
    parser.add_argument("--data", type=Path, default=REPO_ROOT / "gamedata/d3_bfg", help="the retail installation")
    parser.add_argument("--standard", choices=("ntsc", "pal"), help="default: both, one session each")
    parser.add_argument("--session", choices=("console", "menu"), help="default: both, the console's map command and the menu's New Game")
    parser.add_argument("--emulator", type=Path, default=smoke.DEFAULT_EMULATOR)
    parser.add_argument("--config", type=Path, default=smoke.DEFAULT_CONFIG)
    parser.add_argument("--timeout-scale", type=float, default=1.0, help="multiplies the watchdogs")
    args = parser.parse_args()
    if not 0 < args.timeout_scale <= 10:
        parser.error("timeout scale must be positive and at most 10")
    try:
        if smoke.emulator_is_running(args.emulator):
            raise ValueError("an emulator is already running; close it before starting the map session")
        smoke.check_config(args.config)
        version = smoke.emulator_version(args.emulator)
        for standard in (args.standard,) if args.standard else ("ntsc", "pal"):
            if not run(args, standard, version):
                return 1
    except (OSError, ValueError) as error:
        print(f"FAIL map-retail: {error}", flush=True)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
