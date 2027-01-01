"""Brings a library kept elsewhere back to the one folder.

Versions up to 1.0.6 let the user choose the trainer folder. Its trainers are
copied into the default one, then the frontend rewrites the launch options that
name them (src/libraryMove.ts). The originals stay until a later start finds no
launch option of any Steam account naming them, so a game always has a trainer
to start: Steam writes its files late, and other accounts are not signed in.

Only what the plugin made is moved: game folders, downloaded trainers, Cheat
Engine and the trash. The chosen folder may hold anything else.
"""
from __future__ import annotations

import os
import shutil
import tempfile
import time
from pathlib import Path

import decky
import launcher
import library_games
import library_settings
import steam_library
import trainer_cache
from ct_bridge import RUNTIME
from library_layout import GAME_RECORD
from library_scan import CHEAT_ENGINE
from library_settings import LOCK
from library_storage import METADATA, read_json, remove, remove_stale_directories, write_json

STAGING_PREFIX = ".gcm-migrate-"


def _state() -> dict:
    """The move in progress: `from`, the [old, new] paths `moved` so far, when, and whether all were."""
    settings = read_json(library_settings.SETTINGS_PATH)
    state = settings.get("moving")
    if isinstance(state, dict) and isinstance(state.get("from"), str):
        return state
    chosen = library_settings.earlier_directory()
    return {"from": chosen, "moved": [], "time": 0, "copied": False} if chosen else {}


def _save(state: dict) -> None:
    settings = read_json(library_settings.SETTINGS_PATH)
    settings.pop("directory", None)
    settings.pop("moving", None)
    if state:
        settings["moving"] = state
    write_json(library_settings.SETTINGS_PATH, settings)


def _items(source: Path, target: Path) -> list[tuple[Path, Path]]:
    """Everything of the plugin's in `source`, and where it goes in `target`."""
    items = []
    for child in sorted(source.iterdir()):
        if child.is_symlink() or not child.is_dir() or child.name.startswith("."):
            continue
        app_id = library_games.app_id_of(child)
        existing = library_games.find(target, app_id) if app_id else None
        if existing is not None:
            # A game has one folder: its trainers join the ones already there.
            items += [(inner, existing / inner.name) for inner in sorted(child.iterdir()) if inner.name != GAME_RECORD]
        elif app_id or read_json(child / METADATA).get("schema_version") == 1:
            items.append((child, target / child.name))
    try:
        trash = [item for item, _ in trainer_cache.trash_items(trainer_cache.trash_root(source))]
        if trash:
            kept = trainer_cache.trash_root(target, create=True)
            items += [(item, kept / item.name) for item in trash]
    except (OSError, ValueError):
        pass  # Deleted trainers are only a cache.
    return items


def _same(first: Path, second: Path) -> bool:
    if (first / CHEAT_ENGINE).is_file() and (second / CHEAT_ENGINE).is_file():
        return True  # Every game shares one; the library already has it.
    if first.is_dir() != second.is_dir():
        return False
    try:
        if first.is_dir():
            return trainer_cache.content_hashes(first) == trainer_cache.content_hashes(second)
        return first.read_bytes() == second.read_bytes()
    except (OSError, ValueError):
        return False


def _place(source: Path, wanted: Path, staging: Path) -> Path:
    """Copies `source` to `wanted`, or beside it when something else has that name."""
    destination = wanted
    for attempt in range(2, 100):
        if not os.path.lexists(destination):
            break
        if _same(source, destination):
            return destination
        destination = wanted.with_name(f"{wanted.stem} ({attempt}){wanted.suffix}" if source.is_file()
                                       else f"{wanted.name} ({attempt})")
    copied = staging / "content"
    if source.is_symlink():
        copied.symlink_to(os.readlink(source))
    elif source.is_dir():
        shutil.copytree(source, copied, symlinks=True)
    else:
        shutil.copy2(source, copied)
    copied.rename(destination)
    return destination


def cleanup_staging(before: float):
    """Removes copies that a plugin stopped halfway left behind."""
    remove_stale_directories(library_settings.directory(), STAGING_PREFIX, before)


def copy(tell: bool = True) -> dict:
    """Copies what is still missing. `ready` once the launch options can follow.

    `tell` is False where nobody reads the error: it is then left for the one who does."""
    with LOCK:
        state = _state()
        if not state:
            if "directory" in read_json(library_settings.SETTINGS_PATH):
                _save({})
            return {"pending": False, "ready": False, "error": ""}
        if state.get("copied"):
            return {"pending": True, "ready": True, "error": ""}
        source, target = Path(state["from"]), Path(library_settings.directory())
        try:
            target.mkdir(parents=True, exist_ok=True)
            target = target.resolve()
            _save(state)
            done = {old for old, _ in state["moved"]}
            # Raises while the folder is away, such as on a removed SD card; the next start tries again.
            for item, wanted in _items(source, target):
                if str(item) in done or str(item.parent) in done:
                    continue
                with tempfile.TemporaryDirectory(prefix=STAGING_PREFIX, dir=target) as temporary:
                    destination = _place(item, wanted, Path(temporary))
                state["moved"].append([str(item), str(destination)])
                state["time"] = time.time()
                _save(state)
        except (OSError, ValueError) as error:
            decky.logger.warning("Could not bring the trainers back from %s: %s", source, error)
            if not tell:
                return {"pending": True, "ready": False, "error": ""}
            # By kind and number: the text names a folder that is another one each time.
            told, state["error"] = state.get("error"), f"{type(error).__name__} {getattr(error, 'errno', None)}"
            _save(state)
            # Said once, not at every start.
            return {"pending": True, "ready": False, "error": "" if told == state["error"] else str(error)}
        links = library_settings.links()
        if links:
            library_settings.save_links([{**link, "path": relocate([link["path"]])[0]} for link in links])
        state["copied"] = True
        state.pop("error", None)
        _save(state)
        decky.logger.info("Copied %d items from the earlier trainer folder %s", len(state["moved"]), source)
        return {"pending": True, "ready": True, "error": ""}


def relocate(paths: list[str], script_folder: str = "") -> list[str]:
    """Where each program is now. One missing from the folder of the script that
    names it is looked for in the library: it moved with an earlier change of folder."""
    with LOCK:
        moved = _state().get("moved", [])
        library = Path(library_settings.directory()).resolve()
    result = []
    for path in paths:
        real, found = Path(os.path.realpath(path)), path
        for old, new in moved:
            if path and real.is_relative_to(old):
                candidate = Path(new) / real.relative_to(old)
                if candidate.exists():
                    found = str(candidate)
                break
        else:
            folder = os.path.realpath(script_folder) if script_folder else ""
            if path and folder and real.is_relative_to(folder) and not real.exists():
                candidate = library / real.relative_to(folder)
                if candidate.exists():
                    found = str(candidate)
        result.append(found)
    return result


def _flat(text: str) -> str:
    # Quotes and backslashes differ between a path in the launch options and in Steam's files.
    return text.translate({ord(char): None for char in "\\\"'"})


def _named_by_steam(state: dict) -> bool:
    """Whether any account's launch options still name the old script or a moved trainer."""
    names = set()
    home = decky.DECKY_USER_HOME.removeprefix("/var")
    for path in [os.path.join(state["from"], launcher.NAME)] + [old for old, _ in state["moved"]]:
        # SteamOS-style systems reach the same home through /home and /var/home.
        path = path.removeprefix("/var") if path.startswith("/var/home/") else path
        names.update((_flat(path), _flat("Z:" + path.replace("/", "\\"))))
        if path.startswith(home + "/"):
            names.add(_flat("~" + path[len(home):]))
    for file in steam_library.launch_option_files():
        text = _flat(file.read_bytes().decode("utf-8", "replace"))
        if any(name in text for name in names):
            return True
    return False


def _unchanged(path: Path, since: float) -> bool:
    """Whether nothing in `path` was written after it was copied."""
    files = [path, *path.rglob("*")] if path.is_dir() and not path.is_symlink() else [path]
    return all(file.lstat().st_mtime <= since for file in files)


def finish() -> bool:
    """Removes the originals once nothing starts from them. False while something may."""
    with LOCK:
        state = _state()
        if not state or not state.get("copied"):
            return not state
        source = Path(state["from"])
        try:
            if not source.is_dir() or _named_by_steam(state):
                return False
            for old, _ in state["moved"]:
                item = Path(old)
                if os.path.lexists(item) and _unchanged(item, state["time"]):
                    remove(item)
                library_games.prune(item.parent)
            for name in launcher.FILES:
                (source / name).unlink(missing_ok=True)
            if (source / RUNTIME).is_dir() and not (source / RUNTIME).is_symlink():
                shutil.rmtree(source / RUNTIME)
            trainer_cache.remove_empty_trash(source)
        except OSError as error:
            decky.logger.warning("Could not clean up the earlier trainer folder %s: %s", source, error)
            return False
        _save({})
        decky.logger.info("The earlier trainer folder %s is no longer used", source)
        return True
