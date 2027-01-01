"""Where the trainer library is, and the local files linked to games."""
from __future__ import annotations

import hashlib
import os
import re
import threading

import decky
import plugin_data
from library_layout import is_app_id
from library_storage import read_json, write_json

_DATA = plugin_data.load("library")
DEFAULT_DIRECTORY = os.path.join(decky.DECKY_USER_HOME, _DATA["default_folder"])
SETTINGS_PATH = os.path.join(decky.DECKY_PLUGIN_SETTINGS_DIR, "library.json")
PROGRAM_EXTENSIONS = set(_DATA["program_extensions"])
# Tables open through Cheat Engine; the launcher passes them to it.
TABLE_EXTENSIONS = set(_DATA["table_extensions"])
TRAINER_EXTENSIONS = PROGRAM_EXTENSIONS | TABLE_EXTENSIONS
# Serializes every library transaction. Take it before the download job lock.
LOCK = threading.RLock()


def directory() -> str:
    """The library folder, the same for everyone."""
    return DEFAULT_DIRECTORY


def earlier_directory() -> str:
    """The folder chosen in a version that could change it, until library_move is done with it; or ""."""
    settings = read_json(SETTINGS_PATH)
    moving = settings.get("moving")
    value = moving.get("from") if isinstance(moving, dict) else settings.get("directory")
    if not isinstance(value, str) or not value.strip() or os.path.realpath(value) == os.path.realpath(directory()):
        return ""
    return os.path.realpath(value)


def links() -> list[dict]:
    value = read_json(SETTINGS_PATH).get("linked")
    if not isinstance(value, list):
        return []
    return [item for item in value if isinstance(item, dict) and isinstance(item.get("path"), str)
            and is_app_id(item.get("app_id")) and isinstance(item.get("game_name", ""), str)]


def passable(path: str) -> bool:
    """Whether the launcher script can be given the path (trainerCommand.ts has the same rule)."""
    return path.startswith("/") and not re.search(r'[\x00-\x1f:%"\\]', path)


def link_id(link: dict) -> str:
    return "link-" + hashlib.sha256(f"{link['app_id']}/{link['path']}".encode()).hexdigest()[:20]


def save_links(items: list[dict]) -> None:
    write_json(SETTINGS_PATH, {**read_json(SETTINGS_PATH), "linked": items})
