"""Proton's own log of games that start trainers, for bug reports.

With PROTON_LOG in a game's launch options Proton writes Wine's output to
~/steam-<appid>.log; Proton-CachyOS adds its version to the name. Proton reads
the variable before it starts anything, so the launcher script cannot turn it
on; the frontend writes it next to the trainer command while the `proton_log`
setting is on. This module remembers which games got it from the plugin, so
only those lose it again, gives the log export the end of the newest Proton
logs, and deletes the logs the plugin caused once they are a day old.
"""
from __future__ import annotations

import os
import re
import stat
import threading
import time
from pathlib import Path

import decky
import launch_check
from library_storage import read_json, write_json

PATH = os.path.join(decky.DECKY_PLUGIN_SETTINGS_DIR, "proton_log.json")
TAIL_LINES = 1000
MAX_FILES = 3
KEEP_SECONDS = 24 * 60 * 60
_BLOCK = 64 * 1024
_NAME = re.compile(r"^steam-(\d+)(-.+)?\.log$")
_lock = threading.Lock()


def _apps() -> list[str]:
    apps = read_json(PATH).get("apps")
    return [app for app in apps if isinstance(app, str)] if isinstance(apps, list) else []


def _spans() -> dict[str, list]:
    """When the plugin's PROTON_LOG was set per game: [from, to], `to` None while
    it is and 0 when it was taken out during a game whose log still grows. Games
    set before 1.0.7-test7 kept no times."""
    saved = read_json(PATH).get("spans")
    spans = {app: span for app, span in saved.items() if isinstance(span, list) and len(span) == 2
             and isinstance(span[0], (int, float)) and isinstance(span[1], (int, float, type(None)))
             } if isinstance(saved, dict) else {}
    for app in _apps():
        spans.setdefault(app, [0, None])
    return spans


def owned(app_id: str) -> bool:
    """True when the plugin wrote the game's PROTON_LOG."""
    with _lock:
        return app_id in _apps()


def set_owned(app_id: str, value: bool) -> None:
    if not isinstance(app_id, str) or not app_id.isdigit() or not isinstance(value, bool):
        raise ValueError("Invalid app ID.")
    with _lock:
        before, spans = _apps(), _spans()
        if value and app_id not in before:
            spans[app_id] = [time.time(), None]
        elif not value and app_id in before:
            spans[app_id][1] = 0 if app_id in launch_check.steam_launches() else time.time()
        apps = [app for app in before if app != app_id] + ([app_id] if value else [])
        write_json(PATH, {"apps": apps, "spans": spans})


def _app(name: str) -> str | None:
    """The app ID in a Proton log's name; a non-Steam game's stands in the upper half of a longer one."""
    match = _NAME.match(name)
    if not match:
        return None
    number = int(match.group(1))
    return str(number >> 32 or number)


def clean(home: Path | str) -> list[str]:
    """Deletes the Proton logs in `home` that the plugin's PROTON_LOG caused and
    nothing wrote to for a day; returns their names. Logs of a PROTON_LOG the
    player set stay, and so does the log of a game that runs."""
    with _lock:
        spans = _spans()
        if not spans:
            return []
        now, running, removed, kept = time.time(), launch_check.steam_launches(), [], set()
        for app, span in spans.items():
            if span[1] == 0 and app not in running:
                span[1] = now
        for entry in sorted(Path(home).iterdir()):
            app = _app(entry.name)
            if app not in spans:
                continue
            try:
                info = entry.lstat()
                begin, end = spans[app]
                if (app not in running and stat.S_ISREG(info.st_mode) and now - info.st_mtime > KEEP_SECONDS
                        and begin <= info.st_mtime <= (end or now)):
                    entry.unlink()
                    removed.append(entry.name)
                    decky.logger.info("Deleted the Proton log ~/%s (%.1f MB), older than a day", entry.name, info.st_size / 1e6)
                    continue
            except OSError as error:
                decky.logger.warning("Cannot delete the Proton log ~/%s: %s", entry.name, error)
            kept.add(app)
        apps = _apps()
        left = {app: span for app, span in spans.items() if app in apps or app in kept or not span[1]}
        write_json(PATH, {"apps": apps, "spans": left})
        return removed


def tail(path: Path, count: int = TAIL_LINES) -> str:
    """The last `count` lines of a file, read backwards so a huge log costs little."""
    with open(path, "rb") as source:
        source.seek(0, os.SEEK_END)
        position = source.tell()
        data = b""
        while position > 0 and data.count(b"\n") <= count:
            step = min(_BLOCK, position)
            position -= step
            source.seek(position)
            data = source.read(step) + data
    lines = data.decode("utf-8", errors="replace").splitlines()
    return "\n".join(lines[-count:])


def sections(home: Path | str) -> list[tuple[str, str]]:
    """(title, text) of the newest Proton logs in `home`, newest first."""
    try:
        files = [entry for entry in Path(home).iterdir() if _NAME.match(entry.name) and entry.is_file()]
        files.sort(key=lambda entry: entry.stat().st_mtime, reverse=True)
    except OSError:
        return []
    result = []
    for file in files[:MAX_FILES]:
        try:
            text = tail(file)
        except OSError as error:
            text = f"(unreadable: {error})"
        result.append((f"~/{file.name}, last {TAIL_LINES} lines", text))
    return result
