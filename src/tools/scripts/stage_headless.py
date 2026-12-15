#!/usr/bin/env python3
# ================================================================================================
# File: stage_headless.py
# Brief: Package production with authored boot data or retail containers and an explicit headless or visible console policy.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil

REPO_ROOT = Path(__file__).resolve().parents[3]
BOOT_ROOT = REPO_ROOT / "src/tests/data/headless"
RETAIL_ROOT = REPO_ROOT / "src/tests/data/retail_boot"
# The port's own game data in the repository's base/, which every package carries: the credits the
# shell menu's Credits screen reads.
GAME_BASE_ROOT = REPO_ROOT / "base"
GAME_BASE_FILES = ("credits.txt",)
SCRIPT_COOK_ROOT = REPO_ROOT / "build/script"
PRESENTATIONS = ("headless", "ntsc", "pal")
# The debug keyboard's IOP modules, which a visible package carries beside the ELF; the pad uses
# the ROM's. The SDK's own copies, so the package never carries a module from the repository.
IRX_ROOT = Path(os.environ.get("PS2SDK", str(Path.home() / "ps2dev/ps2sdk"))) / "iop/irx"
KEYBOARD_IRX = ("usbd.irx", "ps2kbd.irx")
# The retail declarations, scripts and English strings; sound and per-map containers stay out
# unless a map is staged (stage's maps), which adds the map's container and cooked entities.
RETAIL_CONTAINERS = ("_common.resources", "_ordered.resources")
MAP_COOK_ROOT = REPO_ROOT / "build/map"
# The cooked render worlds (make world-cook-retail): a staged map carries its D3WD and D3TX when the
# cook made them, and its sections' D3WDs beside them.
WORLD_COOK_ROOT = REPO_ROOT / "build/world"
RESOURCE_MAGIC = bytes.fromhex("d000000d")


def sha256(path: Path) -> str:
    # Streamed: retail packages hash 90 MB of containers.
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def boot_data(output: Path) -> dict[str, str]:
    paths = sorted(path for root in ("base", "irx") for path in (output / root).rglob("*") if path.is_file())
    return {str(path.relative_to(output)): sha256(path) for path in paths + [output / "presentation.cfg"]}


def link_containers(data_root: Path, base: Path, names: tuple[str, ...] = RETAIL_CONTAINERS) -> None:
    """Hard-link (or copy) the retail containers; the native directory listing skips symlinks."""
    for name in names:
        source = (data_root / name).resolve()
        with source.open("rb") as stream:
            if stream.read(4) != RESOURCE_MAGIC:
                raise ValueError(f"{source} is not a Doom 3 BFG resource container")
        target = base / name
        if target.is_symlink() or (target.exists() and not target.samefile(source)):
            target.unlink()
        if target.exists():
            continue
        try:
            os.link(source, target)
        except OSError:
            shutil.copy2(source, target)


def stage_keyboard_modules(output: Path) -> None:
    """Copy the keyboard driver's modules into the package's irx directory, replacing any other file there."""
    for name in KEYBOARD_IRX:
        source = IRX_ROOT / name
        if not source.is_file() or source.is_symlink():
            raise ValueError(f"the keyboard driver module is missing from the SDK: {source}")
    destination = output / "irx"
    if destination.is_symlink():
        raise ValueError("the package's irx directory must not be a symlink")
    destination.mkdir(parents=True, exist_ok=True)
    for existing in destination.iterdir():
        if existing.name not in KEYBOARD_IRX:
            if existing.is_symlink() or not existing.is_file():
                raise ValueError("the package's irx directory holds only regular module files")
            existing.unlink()
    for name in KEYBOARD_IRX:
        target = destination / name
        if target.is_symlink():
            raise ValueError("a staged module must not be a symlink")
        shutil.copy2(IRX_ROOT / name, target)


def stage_script_program(base: Path, retail: bool) -> None:
    """Production loads the cooked script program; nothing compiles scripts on the PS2."""
    source = SCRIPT_COOK_ROOT / ("retail" if retail else "headless") / "doom_main.d3sp"
    if not source.is_file():
        raise ValueError(f"missing cooked script program {source}; run make {'script-cook-retail' if retail else 'script-cook'}")
    target = base / "script/doom_main.d3sp"
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, target)


def stage_maps(retail_data: Path, base: Path, maps: tuple[str, ...]) -> None:
    """Each map (as the map command names it, game/mars_city1): its container from the retail data,
    its cooked entities and its cooked AAS files (make map-cook-retail), which the PS2's idMapFile
    and idAASFileLocal read instead of text, its loading screen's picture (the same cook) when the
    map has one, its cooked render world (make world-cook-retail) when
    there is one with its entities' cooked md5 skins (<stem>.skins.json lists them; each beside its
    mesh's name under base/, where the PS2 reads it at the model's first draw), its skin table
    (<stem>.d3ks, read as the map loads), its entity quads (<stem>.d3eq, read with the world), the loose
    binaries of its job's extra classes (<stem>.extra.json), and its
    sections'
    entities, collision, AAS and render worlds when it has a section plan (make sections-retail)."""
    for name in maps:
        stem = Path(name).name
        cooked = MAP_COOK_ROOT / f"{stem}.d3me"
        aas = sorted(MAP_COOK_ROOT.glob(f"{stem}.aas*.d3as"))
        if not cooked.is_file() or not aas:
            raise ValueError(f"missing cooked map {cooked} or its AAS files; run make map-cook-retail")
        (base / "maps").mkdir(parents=True, exist_ok=True)
        link_containers(retail_data, base, (f"maps/{stem}.resources",))
        target = base / "maps" / f"{name}.d3me"
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(cooked, target)
        sections = [source for pattern in ("d3me", "bcm", "aas*.d3as", "d3wd")
                    for source in sorted(MAP_COOK_ROOT.glob(f"{stem}.section*.{pattern}"))]
        worlds = [world for world in (WORLD_COOK_ROOT / f"{stem}.d3wd", WORLD_COOK_ROOT / f"{stem}.d3tx", WORLD_COOK_ROOT / f"{stem}.d3ks",
                                      WORLD_COOK_ROOT / f"{stem}.d3eq")
                  if world.is_file()]
        pictures = [picture for picture in (MAP_COOK_ROOT / f"{stem}.loadscreen.gstx",) if picture.is_file()]
        for source in aas + sections + worlds + pictures:
            shutil.copy2(source, target.parent / source.name)
        skins = WORLD_COOK_ROOT / f"{stem}.skins.json"
        if skins.is_file():
            for mesh in json.loads(skins.read_text())["meshes"]:
                cooked_skin = WORLD_COOK_ROOT / "skins" / Path(mesh["mesh"]).with_suffix(".d3sk")
                staged = base / Path(mesh["mesh"]).with_suffix(".d3sk")
                staged.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(cooked_skin, staged)
        # A debug job's extra classes (monsters the map never places): their meshes' and animations'
        # binaries, from containers the map does not mount, as loose files the game finds first.
        extra = WORLD_COOK_ROOT / f"{stem}.extra.json"
        if extra.is_file():
            for name in json.loads(extra.read_text())["files"]:
                staged = base / name
                staged.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(WORLD_COOK_ROOT / "extra" / name, staged)


def stage(build: str, output: Path, presentation: str = "headless", retail_data: Path | None = None,
          catalog: Path | None = None, menu: bool = False, maps: tuple[str, ...] = ()) -> Path:
    if presentation not in PRESENTATIONS:
        raise ValueError("presentation must be headless, ntsc or pal")
    # The native menu opens at startup only in a visible mode, and only the retail movie package stages it.
    if menu and presentation == "headless":
        raise ValueError("the menu startup policy needs a visible retail movie package")
    # A visible presentation opens the cooked retail catalog at startup for the console charset.
    if presentation != "headless" and catalog is None:
        raise ValueError("a visible package needs the cooked retail catalog (make ui-cook); pass its directory")
    source = REPO_ROOT / "build" / build
    report = json.loads((source / "report.json").read_text())
    if not report["passed"] or report["kind"] != "game" or report["test_inputs"] or report["test_symbols"]:
        raise ValueError("headless staging requires a passed production link without test inputs")
    for name, key in (("d3bfg.elf", "runnable_elf_sha256"), ("d3bfg_unstripped.elf", "elf_sha256"), ("d3bfg.map", "link_map_sha256")):
        if sha256(source / name) != report[key]:
            raise ValueError(f"production report does not match {name}")
    for name, expected in report["flag_stamps"].items():
        if json.loads((REPO_ROOT / name).read_text()) != expected:
            raise ValueError(f"production report does not match {name}; rebuild before staging")
    output = output.resolve()
    roots = (BOOT_ROOT, RETAIL_ROOT, GAME_BASE_ROOT) + ((retail_data,) if retail_data is not None else ())
    if output == source.resolve() or any(output.is_relative_to(root.resolve()) or root.resolve().is_relative_to(output) for root in roots):
        raise ValueError("headless staging must use a separate package directory")
    output.mkdir(parents=True, exist_ok=True)
    for name in ("d3bfg.elf", "d3bfg_unstripped.elf", "d3bfg.map", "report.json", "report.txt", "objects.rsp"):
        shutil.copy2(source / name, output / name)
    for path in sorted(BOOT_ROOT.rglob("*")):
        # A retail package takes only the configuration; its containers supply the declarations.
        if not path.is_file() or (retail_data is not None and path.parent != BOOT_ROOT / "base"):
            continue
        target = output / path.relative_to(BOOT_ROOT)
        target.parent.mkdir(parents=True, exist_ok=True)
        # Preserve the user's port settings across rebuilds of the runnable package.
        if path.name != "d3bfg.cfg" or not target.exists():
            shutil.copy2(path, target)
    for name in GAME_BASE_FILES:
        shutil.copy2(GAME_BASE_ROOT / name, output / "base" / name)
    if presentation != "headless":
        # Bound at call time: the retail staging module imports this one.
        from stage_retail_ui import stage_catalog, stage_movies
        manifest, _, _ = stage_catalog(Path(catalog), output)
        # A visible game package gives the player a HUD, whose movie the profile admits.
        if retail_data is not None:
            stage_movies(Path(catalog), manifest, output)
        stage_keyboard_modules(output)
    else:
        shutil.rmtree(output / "irx", ignore_errors=True)
    stage_script_program(output / "base", retail_data is not None)
    if retail_data is not None:
        for path in sorted(path for path in RETAIL_ROOT.rglob("*") if path.is_file()):
            target = output / path.relative_to(RETAIL_ROOT)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, target)
        link_containers(retail_data, output / "base")
        stage_maps(retail_data, output / "base", maps)
    elif maps:
        raise ValueError("staging a map needs the retail data")
    # Always replace startup policy, including when reusing a formerly visible package for headless.
    (output / "presentation.cfg").write_text(presentation + (" menu" if menu else "") + "\n")
    (output / "boot-data.json").write_text(json.dumps(boot_data(output), indent=2) + "\n")
    return output


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", choices=("debug", "release"), default="debug")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--presentation", choices=PRESENTATIONS, default="headless")
    parser.add_argument("--retail-data", type=Path, help="boot from this installation's retail containers")
    parser.add_argument("--catalog", type=Path, default=REPO_ROOT / "build/ui-retail",
                        help="the cooked retail UI (make ui-cook) a visible package draws the console charset from")
    args = parser.parse_args()
    try:
        package = ("headless-retail" if args.retail_data else
                   "headless" if args.presentation == "headless" else "console")
        output = stage(args.build, args.output or REPO_ROOT / "build" / args.build / package, args.presentation,
                       args.retail_data, args.catalog if args.presentation != "headless" else None)
    except (OSError, ValueError, KeyError) as error:
        parser.exit(1, f"error: {error}\n")
    print(f"Production {args.presentation} package: {output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
