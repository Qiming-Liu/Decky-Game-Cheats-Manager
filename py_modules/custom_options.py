"""Saved custom launch options: ones the user created and detected words.

Only the list is stored here. Whether an option is on for a game is read from
that game's launch options, never stored.
"""
from __future__ import annotations

import os
import re
import threading

import decky
import plugin_data
from library_storage import read_json, write_json

PATH = os.path.join(decky.DECKY_PLUGIN_SETTINGS_DIR, "custom_options.json")
_DATA = plugin_data.load("custom-options")
MAX_OPTIONS = _DATA["max_options"]
MAX_DEFINITIONS = _DATA["max_definitions"]
_ID = re.compile(r"^[A-Za-z0-9_-]{1,64}$")
_lock = threading.Lock()

# Launchers installed by other tools. Names are shown by the frontend.
PRESETS = _DATA["presets"]
_PRESETS = {item["preset"]: item for item in PRESETS}


def _exists(definition: str) -> bool:
    return os.path.isfile(os.path.join(decky.DECKY_USER_HOME, definition[2:]))


def _places(preset: str) -> list[str]:
    """Where a preset's launcher file is, or was before the tool moved it: the newest first."""
    item = _PRESETS[preset]
    return [*item["definitions"], *item.get("earlier", [])]


def installed_presets() -> dict[str, bool]:
    """Whether each preset's launcher file exists. The plugin that installs it is not checked."""
    return {preset: any(_exists(place) for place in _places(preset)) for preset in _PRESETS}


def _located(options: list[dict]) -> list[dict]:
    """The options with each preset at the place its tool uses here. A preset the user
    edited stays as it is. `other` names the places it had in earlier or later versions."""
    result = []
    for item in options:
        option = {key: value for key, value in item.items() if key != "earlier"}
        places = _places(option["preset"]) if "preset" in option else []
        if len(places) > 1 and option["definitions"][0] in places and len(option["definitions"]) == 1:
            place = next((place for place in places if _exists(place)), places[0])
            option.update(definitions=[place], other=[other for other in places if other != place])
        result.append(option)
    return result


def _clean(options) -> list[dict]:
    if not isinstance(options, list) or len(options) > MAX_OPTIONS:
        raise ValueError("Invalid custom launch options.")
    cleaned, seen = [], set()
    for item in options:
        if not isinstance(item, dict):
            raise ValueError("Invalid custom launch options.")
        option_id, name, definitions = item.get("id"), item.get("name", ""), item.get("definitions")
        if not isinstance(option_id, str) or not _ID.match(option_id) or option_id in seen:
            raise ValueError("Invalid custom launch options.")
        if not isinstance(name, str) or len(name) > _DATA["max_name_length"] or any(ord(c) < 32 for c in name):
            raise ValueError("Invalid custom launch options.")
        if (not isinstance(definitions, list) or not 0 < len(definitions) <= MAX_DEFINITIONS
                or any(not isinstance(d, str) or not d.strip() or len(d) > _DATA["max_definition_length"] or "\n" in d for d in definitions)):
            raise ValueError("Invalid custom launch options.")
        seen.add(option_id)
        option = {"id": option_id, "name": name.strip(), "definitions": definitions}
        if item.get("preset") in _PRESETS:
            option["preset"] = item["preset"]
        if item.get("detected") is True:
            option["detected"] = True
        # An option with an app ID is listed by that game only; others are global: every
        # game lists them, each with its own switch (see OptionGroup in custom.ts).
        app_id = item.get("app_id")
        if app_id is not None:
            if not isinstance(app_id, str) or not app_id.isascii() or not app_id.isdigit() or len(app_id) > 20:
                raise ValueError("Invalid custom launch options.")
            option["app_id"] = app_id
        cleaned.append(option)
    return cleaned


def load() -> list[dict]:
    with _lock:
        data = read_json(PATH)
        if "options" not in data:
            return _located(PRESETS)
        try:
            return _located(_clean(data["options"]))
        except ValueError:
            decky.logger.warning("Custom launch options file is invalid; showing presets.")
            return _located(PRESETS)


def reset() -> list[dict]:
    """Back to the presets, as before the first save."""
    with _lock:
        if os.path.exists(PATH):
            os.remove(PATH)
    return _located(PRESETS)


def save(options) -> list[dict]:
    cleaned = _clean(options)
    with _lock:
        write_json(PATH, {"version": 1, "options": cleaned})
    return _located(cleaned)
