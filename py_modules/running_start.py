"""Starts a program beside a game that already runs.

Before a game starts, Proton runs the launcher script (launcher.py). Once it
runs, nothing in Proton starts another program, so this enters the game's
container and runs its Wine with the game's own environment: the program then
shares the game's prefix and wineserver and sees its processes. The launch
options are not touched.

The program runs under Steam's own `reaper`, named after the game as Steam
does it: gamescope looks for it above a window's process to tell which game
the window belongs to, and Steam only offers to switch between those windows.
The game's container ends the programs Proton started in it, but not this one,
so once the game's own reaper is gone, whatever is left under this one is ended.

`.exe` programs start through the starter, so they close with the game.
GCM_GAME_RUNNING tells it not to hold the game back for a trainer that must
start first, which would freeze a running game, and to report nothing to the
panel (gcm_start.c).
"""
from __future__ import annotations

import os
import select
import shutil
import subprocess
import time
from pathlib import Path

import decky
import game_environment
import launch_check
import launcher
import library_settings
import steam_library

PROC = Path("/proc")
# The starter answers within a second; a slow prefix gets longer.
START_SECONDS = 20
# Left by Wine and Proton for the game's own process; another program must not inherit them.
_OWN = (b"WINESERVERSOCKET", b"WINELOADERNOEXEC", b"WINEPRELOADRESERVE")
# Prints the exit code on its own output, which the reaper would hide.
_REPORT = '"$@" >/dev/null 2>&1 </dev/null; echo $?'
# The same under a reaper ($PPID): then waits for the process in $0 and ends what the reaper still holds.
_REPORT_AND_END = _REPORT + '; exec >/dev/null; tail --pid="$0" -f /dev/null; pkill -KILL -P "$PPID"'


def _environment(pid: int, proc: Path) -> dict[bytes, bytes]:
    entries = (proc / str(pid) / "environ").read_bytes().split(b"\0")
    values = dict(entry.split(b"=", 1) for entry in entries if b"=" in entry[1:])
    for name in _OWN:
        values.pop(name, None)
    values[b"GCM_GAME_RUNNING"] = b"1"
    return values


def _wine(pid: int, environment: dict[bytes, bytes], proc: Path) -> str:
    """The game's Wine as a path inside its container. Proton puts its own folder first in PATH."""
    root = proc / str(pid) / "root"
    for folder in os.fsdecode(environment.get(b"PATH", b"")).split(":"):
        wine = os.path.join(folder, "wine")
        if folder.startswith("/") and os.path.lexists(f"{root}{wine}"):
            return wine
    return ""


def _same(pid: int, namespace: str, proc: Path) -> bool:
    return os.readlink(proc / str(pid) / "ns" / namespace) == os.readlink(proc / "self" / "ns" / namespace)


def _enter(pid: int, proc: Path) -> list[str]:
    """What puts a command into the game's container; nothing for a game without one."""
    if _same(pid, "mnt", proc):
        return []
    nsenter = shutil.which("nsenter") or "/usr/bin/nsenter"
    user = [] if _same(pid, "user", proc) else ["-U", "--preserve-credentials"]
    return [nsenter, "-t", str(pid), *user, "-m", "--"]


def _reaper(app_id: str) -> list[str]:
    steam = steam_library._steam_root()
    reaper = os.path.join(steam, "ubuntu12_32", "reaper") if steam else ""
    return [reaper, "SteamLaunch", f"AppId={app_id}", "--"] if os.access(reaper, os.X_OK) else []


def _program(path: str) -> list[str]:
    """Wine's arguments for the program: .exe through the starter, anything else as Explorer opens it."""
    starter = Path(launcher.script()["path"]).parent / launcher.STARTER_NAME
    if path.lower().endswith(".exe") and starter.is_file():
        return [launcher._windows(str(starter)), launcher._windows(path)]
    return ["start", "/unix", path]


def _log_starter():
    # A check of the game's own trainers reads the same file (launch_check); it goes first.
    if not launch_check.busy():
        for line in launch_check.take_lines(launch_check.log_files()):
            decky.logger.info("Start beside the running game: %s", line)


def start(app_id: str, path: str, proc: Path = PROC):
    """Starts the program at `path` beside the running game, or raises ValueError with the reason."""
    if not isinstance(app_id, str) or not app_id.isdigit():
        raise ValueError("invalid_app_id")
    if not isinstance(path, str) or not path.startswith("/") or not os.path.isfile(path):
        raise ValueError("unknownFile")
    if not path.lower().endswith(tuple(library_settings.PROGRAM_EXTENSIONS)):
        raise ValueError("executableRequired")
    pid = game_environment._game_pid(app_id, [], proc)
    if not pid:
        raise ValueError("gameNotReady")
    try:
        environment = _environment(pid, proc)
        wine, enter = _wine(pid, environment, proc), _enter(pid, proc)
    except OSError as error:
        raise ValueError("gameNotReady") from error
    if not wine:
        raise ValueError("gameNotReady")
    # A game that reports another Steam ID is known to Steam by its reaper's.
    reaper = _reaper(launch_check.reaper_app(str(pid), proc) or app_id)
    game = launch_check.reaper(str(pid), proc) or str(pid)
    command = [*reaper, "/bin/sh", "-c", _REPORT_AND_END if reaper else _REPORT, game, *enter, wine, *_program(path)]
    code = _run(command, environment)
    _log_starter()
    if code is None:
        decky.logger.warning("Starting beside app %s has not finished after %s s: %s", app_id, START_SECONDS, path)
    elif code != "0":
        decky.logger.warning("Starting beside app %s ended with %s: %s", app_id, code or "nothing", command)
        raise ValueError("startFailed")


def _run(command: list[str], environment: dict[bytes, bytes]) -> str | None:
    """The command's exit code as text, "" without one, None when it takes longer than START_SECONDS.

    The reaper stays until the program closes, so its own end is not waited for."""
    process = subprocess.Popen(command, env=environment, cwd="/", stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                               stderr=subprocess.DEVNULL, start_new_session=True)
    assert process.stdout
    with process.stdout as output:
        answer, deadline = b"", time.monotonic() + START_SECONDS
        while not answer.endswith(b"\n"):
            if not select.select([output], [], [], max(0.0, deadline - time.monotonic()))[0]:
                return None
            data = os.read(output.fileno(), 64)
            if not data:
                break
            answer += data
    return answer.decode(errors="replace").strip()
