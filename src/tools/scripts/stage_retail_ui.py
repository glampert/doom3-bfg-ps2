#!/usr/bin/env python3
# ================================================================================================
# File: stage_retail_ui.py
# Brief: Stage an opt-in English font proof from checked local cooked resources and production ELF.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================

import argparse
import json
from pathlib import Path
import re
import shutil
import struct

from ui_font import inspect_language
from ui_gstx import fnv1a32
from ui_language import cook_language
from ui_swf import inspect_swf

from stage_headless import REPO_ROOT, boot_data, sha256, stage
from ui_retail_catalog import build_catalog


_DIGEST = re.compile(r"[0-9a-f]{64}\Z")
# The cooked English dictionary a movie package holds (src/ps2/ui/language_format.h).
LANGUAGE_FILE = "english.uilg"


def _under_build(path: Path) -> Path:
    absolute = path.absolute()
    alias = (REPO_ROOT / "build").absolute()
    root = alias if absolute.is_relative_to(alias) else alias.resolve()
    if (absolute == root or not absolute.is_relative_to(root) or
            not absolute.resolve().is_relative_to(root.resolve())):
        raise ValueError("retail UI proof directories must be descendants of repository build/")
    current = absolute
    while current != root:
        if current.is_symlink():
            raise ValueError("retail UI proof paths must not contain symlinks")
        current = current.parent
    if alias.is_symlink():
        raise ValueError("retail UI proof build root must not be a symlink")
    return absolute.resolve()


def _asset(source: Path, descriptor: dict, suffix: str) -> tuple[Path, dict]:
    digest = descriptor.get("sha256")
    length = descriptor.get("bytes")
    if (not isinstance(digest, str) or not _DIGEST.fullmatch(digest) or
            type(length) is not int or not 1 <= length <= 64 * 1024 * 1024 + 16384):
        raise ValueError("retail UI proof asset identity is invalid")
    relative = "assets/" + digest + suffix
    if descriptor.get("path") != relative:
        raise ValueError("retail UI proof asset is not content-addressed")
    path = source / relative
    if ((source / "assets").is_symlink() or path.is_symlink() or not path.is_file() or
            path.stat().st_size != length or sha256(path) != digest):
        raise ValueError("retail UI proof asset is missing, unsafe or changed")
    return path, {"path": relative, "bytes": length, "sha256": digest}


def inspect_package(source: Path) -> tuple[dict, list[tuple[Path, dict]], Path]:
    source = _under_build(source)
    manifest_path = source / "manifest.json"
    if manifest_path.is_symlink() or not manifest_path.is_file() or manifest_path.stat().st_size > 32 * 1024 * 1024:
        raise ValueError("retail UI proof requires a bounded regular cook manifest")
    manifest = json.loads(manifest_path.read_text())
    cooked = manifest["cooked"]
    descriptor = cooked["runtime_catalog"]
    catalog, _ = _asset(source, descriptor, ".uic")
    expected, summary = build_catalog(manifest, source)
    if catalog.read_bytes() != expected or any(descriptor.get(key) != value for key, value in summary.items()):
        raise ValueError("retail UI proof catalog differs from the checked cook")
    assets = {}
    for name in sorted(cooked["runtime_images"]):
        path, identity = _asset(source, cooked["runtime_images"][name], ".gstx")
        assets[path.name] = (path, identity)
    for name in sorted(manifest["fonts"]):
        path, identity = _asset(source, cooked["assets"][name], ".dat")
        assets[path.name] = (path, identity)
    return manifest, list(assets.values()), catalog


# The profile's movies in their native indexes (src/ps2/ui/assets.cpp): the shell, the dialog and the HUD.
MOVIES = ("shell", "dialog", "hud")


def movie_resources(source: Path, manifest: dict) -> tuple[bytes, list[tuple[Path, str]], bytes]:
    """Bind the original movies and the complete English dictionary, cooked (ui_language.py), to a
    fixed inactive profile; returns the profile, the movies to copy and the cooked dictionary."""
    resources = []
    language_name = "strings/english.lang"
    language, _ = _asset(source, manifest["cooked"]["assets"][language_name], ".lang")
    raw_language = language.read_bytes()
    inspected_language = inspect_language(raw_language)
    if (len(raw_language) > 1024 * 1024 or inspected_language["entry_count"] != manifest["language"]["entry_count"] or
            not 1 <= inspected_language["entry_count"] <= 16384 or inspected_language["duplicate_keys"]):
        raise ValueError("retail movie English dictionary exceeds the native profile")
    cooked_language = cook_language(raw_language)
    if len(cooked_language) > 1024 * 1024:
        raise ValueError("retail movie English dictionary exceeds the native profile once cooked")
    # Header: magic, version, bytes, languages (English alone), movies, then the dictionary's length,
    # checksum and entries; each movie then gives its length, checksum, dictionary size and text prototype.
    words = [0x564D4955, 2, 32 + 16 * len(MOVIES), 1, len(MOVIES), len(cooked_language), fnv1a32(cooked_language),
             inspected_language["entry_count"]]
    for name in MOVIES:
        logical = "generated/swf/" + name + ".bswf"
        asset, _ = _asset(source, manifest["cooked"]["assets"][logical], ".bswf")
        raw = asset.read_bytes()
        inspected = inspect_swf(raw)
        entries = inspected["dictionary"]
        if (inspected != manifest["swfs"][logical] or len(raw) > 1024 * 1024 or len(entries) > 1024 or
                inspected["counts"].get("init_actions", 0) != 0):
            raise ValueError("retail movie differs from inspected inactive profile")
        preview = next((entry["id"] for entry in entries if entry["type"] == "edittext" and entry["font_height"] >= 400), None)
        if preview is None:
            raise ValueError("retail movie requires a native text prototype")
        words.extend((len(raw), fnv1a32(raw), len(entries), preview))
        resources.append((asset, name + ".bswf"))
    return struct.pack("<" + str(len(words)) + "I", *words), resources, cooked_language


def stage_catalog(source: Path, output: Path) -> tuple[dict, list[tuple[Path, dict]], Path]:
    """Copy the checked cook's catalog and content-addressed assets into a package's base.

    Every visible package stages them: the presentation opens the catalog at startup for the
    console charset, and the retail screens take their fonts and movies from the same files."""
    source = _under_build(source)
    if source == output or source.is_relative_to(output) or output.is_relative_to(source):
        raise ValueError("retail UI proof staging must not overlap the source cook")
    manifest, assets, catalog = inspect_package(source)
    for relative in ("base", "base/retail", "base/retail/assets", "base/retail_ui.uic"):
        if (output / relative).is_symlink():
            raise ValueError("retail UI proof output must not contain symlinks")
    destination = output / "base/retail/assets"
    destination.mkdir(parents=True, exist_ok=True)
    # The package holds exactly this cook's assets; an earlier staging may have left others.
    staged = {path.name for path, _ in assets}
    for existing in destination.iterdir():
        if existing.name not in staged:
            if existing.is_symlink() or not existing.is_file():
                raise ValueError("retail UI proof assets must be regular files")
            existing.unlink()
    for path, _ in assets:
        target = destination / path.name
        if target.is_symlink():
            raise ValueError("retail UI proof asset destination must not be a symlink")
        shutil.copy2(path, target)
    shutil.copy2(catalog, output / "base/retail_ui.uic")
    return manifest, assets, catalog


def stage_movies(source: Path, manifest: dict, output: Path) -> tuple[list[tuple[Path, str]], bytes]:
    """Copy the movie profile, the movies and the cooked English dictionary into a package's
    base/retail; returns the movies copied and the dictionary. A visible game package stages them for
    the player's HUD, a movie package for its screens."""
    profile, movie_assets, language = movie_resources(_under_build(source), manifest)
    destination = output / "base/retail"
    destination.mkdir(parents=True, exist_ok=True)
    for path, name in movie_assets:
        target = destination / name
        if target.is_symlink():
            raise ValueError("retail movie output must not contain symlinks")
        shutil.copy2(path, target)
    language_path = destination / LANGUAGE_FILE
    if language_path.is_symlink():
        raise ValueError("retail movie output must not contain symlinks")
    language_path.write_bytes(language)
    # Packages staged before the dictionary was cooked held its text.
    stale = destination / "english.lang"
    if stale.is_file() and not stale.is_symlink():
        stale.unlink()
    profile_path = destination / "movies.uim"
    if profile_path.is_symlink():
        raise ValueError("retail movie profile output must not be a symlink")
    profile_path.write_bytes(profile)
    return movie_assets, language


def stage_retail(build: str, output: Path, standard: str, source: Path, movies: bool = False, menu: bool = False,
                 retail_data: Path | None = None, maps: tuple[str, ...] = ()) -> Path:
    """A visible package of the cooked retail UI: its fonts, with movies its shell and dialog, and with
    menu a boot into the native menu. With retail_data the game's own containers, cooked program and
    maps (stage_headless.stage_maps) replace the authored data, so the menu can start the campaign."""
    if standard not in ("ntsc", "pal"):
        raise ValueError("retail UI proof requires ntsc or pal presentation")
    if menu and not movies:
        raise ValueError("the menu startup policy needs the retail movies")
    source, output = _under_build(source), _under_build(output)
    if source == output or source.is_relative_to(output) or output.is_relative_to(source):
        raise ValueError("retail UI proof staging must not overlap the source cook")
    manifest, assets, _ = inspect_package(source)
    # Checked before anything is staged.
    if movies:
        movie_resources(source, manifest)
    config_existed = (output / "base/d3bfg.cfg").exists()
    # The visible package staging copies the catalog and assets through stage_catalog, and for a game
    # package the movies too.
    output = stage(build, output, standard, retail_data=retail_data, catalog=source, menu=menu, maps=maps)
    destination = output / "base/retail/assets"
    movie_assets, movie_language = stage_movies(source, manifest, output) if movies else ([], b"")
    config = output / "base/d3bfg.cfg"
    # A menu package boots into the menu with its fonts loaded; the others start on the font screen.
    if not config_existed and not menu:
        text = config.read_text()
        commands = "ps2_uiRetail load\n" + ("ps2_uiRetail movie shell\n" if movies else "")
        config.write_text(text + ("" if text.endswith("\n") else "\n") + commands)
    metadata = {"scope": "native English font resources; retail SWF and Shell remain inactive",
                "source_manifest_sha256": sha256(source / "manifest.json"),
                "catalog": manifest["cooked"]["runtime_catalog"],
                "assets": [identity for _, identity in assets],
                "fonts": sorted(manifest["fonts"]), "runtime_ready": False, "inactive_movies": movies, "boot_menu": menu,
                "movie_resources": [{"path": name, "bytes": path.stat().st_size, "sha256": sha256(path)}
                                    for path, name in movie_assets] +
                                   ([{"path": LANGUAGE_FILE, "bytes": len(movie_language),
                                      "sha256": sha256(destination.parent / LANGUAGE_FILE)}] if movies else [])}
    (output / "retail-proof.json").write_text(json.dumps(metadata, indent=2) + "\n")
    (output / "boot-data.json").write_text(json.dumps(boot_data(output), indent=2) + "\n")
    return output


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", choices=("debug", "release"), default="debug")
    parser.add_argument("--standard", choices=("ntsc", "pal"), default="ntsc")
    parser.add_argument("--source", type=Path, default=REPO_ROOT / "build/ui-retail")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--movies", action="store_true", help="stage inactive shell/dialog dictionaries and English text")
    parser.add_argument("--menu", action="store_true", help="with --movies, boot into the native shell menu")
    parser.add_argument("--retail-data", type=Path,
                        help="the game's own containers and cooked program instead of the authored data (a game- package)")
    parser.add_argument("--map", action="append", default=[], dest="maps",
                        help="with --retail-data, stage this map's cooks (game/mars_city1); repeatable")
    args = parser.parse_args()
    try:
        kind = "menu" if args.menu else "movies" if args.movies else "fonts"
        output = args.output or REPO_ROOT / "build" / args.build / (("game-" if args.retail_data else "ui-") + kind)
        package = stage_retail(args.build, output, args.standard, args.source, args.movies, args.menu,
                               retail_data=args.retail_data, maps=tuple(args.maps))
        if args.retail_data is not None:
            # A package for playing by hand starts with no queued commands: lines appended to
            # console.txt in an earlier run (disconnect, quit) would run again at boot.
            (package / "console.txt").write_text("")
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(1, "error: " + str(error) + "\n")
    print("Production retail UI package: " + str(package))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
