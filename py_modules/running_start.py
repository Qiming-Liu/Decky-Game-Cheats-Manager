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

Cheat Engine without a table goes through the launcher script, which answers its
first questions and sets its language as it does for a table. The bridge then
opens the game in it (GCM_ATTACH), unless the player turned that off.

`.exe` programs start through the starter, so they close with the game.
GCM_GAME_RUNNING tells it not to hold the game back for a trainer that must
start first, which would freeze a running game, and to report only message
boxes, which the panel does not show (gcm_start.c).
"""
from __future__ import annotations

import os
import select
import shutil
import subprocess
import threading
import time
from pathlib import Path

import cheat_engine
import decky
import game_environment
import game_window
import launch_check
import launcher
import library_settings
import plugin_settings
import steam_library
import table_scan
import trainer_events

PROC = Path("/proc")
# The starter answers within a second; a slow prefix gets longer.
START_SECONDS = 20
# Left by Wine and Proton for the game's own process; another program must not inherit them.
_OWN = (b"WINESERVERSOCKET", b"WINELOADERNOEXEC", b"WINEPRELOADRESERVE",
        # Of a table that started with the game (launcher.py): that Cheat Engine has its own panel.
        b"GCM_TABLE", b"GCM_RUNTIME", b"GCM_UNSIGN", b"GCM_BRIDGED", b"GCM_ALONE", b"GCM_ATTACH")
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
    values[b"GCM_TRAINER"] = b"1"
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
    # Android has no user namespaces, so DroidDeck runs games without a container. Each
    # of its processes has a mount namespace all the same, with the same files.
    if not os.path.lexists(proc / "self" / "ns" / "user") or _same(pid, "mnt", proc):
        return []
    nsenter = shutil.which("nsenter") or "/usr/bin/nsenter"
    user = [] if _same(pid, "user", proc) else ["-U", "--preserve-credentials"]
    return [nsenter, "-t", str(pid), *user, "-m", "--"]


def _reaper(app_id: str) -> list[str]:
    steam = steam_library._steam_root()
    # The ARM client brings its own; the other one does not run there.
    folder = "steamrtarm64" if table_scan.arm_device() else "ubuntu12_32"
    reaper = os.path.join(steam, folder, "reaper") if steam else ""
    return [reaper, "SteamLaunch", f"AppId={app_id}", "--"] if os.access(reaper, os.X_OK) else []


def _program(path: str) -> list[str]:
    """Wine's arguments for the program: .exe through the starter, anything else as Explorer opens it."""
    starter = Path(launcher.script()["path"]).parent / launcher.STARTER_NAME
    if path.lower().endswith(".exe") and starter.is_file():
        return [launcher._windows(str(starter)), launcher._windows(path)]
    return ["start", "/unix", path]


def _log_starter(header: str):
    # A check of the game's own trainers reads the same file (launch_check); it goes first.
    if not launch_check.busy():
        for line in launch_check.take_lines(launch_check.log_files()):
            decky.logger.info("%s: %s", header, line)


def start(app_id: str, path: str, proc: Path = PROC):
    """Starts the program at `path` beside the running game, or raises ValueError with the reason."""
    if not isinstance(app_id, str) or not app_id.isdigit():
        raise ValueError("invalid_app_id")
    if not isinstance(path, str) or not path.startswith("/") or not os.path.isfile(path):
        raise ValueError("unknownFile")
    if not path.lower().endswith(tuple(library_settings.PROGRAM_EXTENSIONS)):
        raise ValueError("executableRequired")
    _start(app_id, path, _program(path), {}, proc)


def start_cheat_engine(app_id: str, proc: Path = PROC) -> str:
    """Starts Cheat Engine without a table beside the running game and returns its path; raises as start() does."""
    if not isinstance(app_id, str) or not app_id.isdigit():
        raise ValueError("invalid_app_id")
    path = cheat_engine.status()["path"]
    if not path:
        raise ValueError("cheat_engine_missing")
    script = Path(launcher.script()["path"])
    # It lies in the library beside the script, which takes such a path relative to itself.
    folder = Path(path).parent.name
    # A trainer's window can take more memory than a small game: trainers are told apart by name.
    game = game_environment._game_pid(app_id, trainer_events.programs(app_id), proc) if plugin_settings.load()["auto_attach"] else 0
    names = [os.path.basename(word.replace("\\", "/")) for word in game_window._command(game, proc)] if game else []
    attach = next((name for name in names if name.lower().endswith(".exe")), "")
    _start(app_id, path, [launcher._windows(str(script)), "--ce", f"{folder}\\{cheat_engine.CHEAT_ENGINE}", "--alone"],
           {b"GCM_ATTACH": os.fsencode(attach)} if attach else {}, proc)
    return path


def _start(app_id: str, path: str, arguments: list[str], extra: dict[bytes, bytes], proc: Path):
    """Runs Wine with `arguments` beside the game; `path` is what the log calls it."""
    pid = game_environment._game_pid(app_id, trainer_events.programs(app_id), proc)
    if not pid:
        raise ValueError("gameNotReady")
    try:
        environment = {**_environment(pid, proc), **extra}
        wine, enter = _wine(pid, environment, proc), _enter(pid, proc)
    except OSError as error:
        raise ValueError("gameNotReady") from error
    if not wine:
        raise ValueError("gameNotReady")
    # A game that reports another Steam ID is known to Steam by its reaper's.
    reaper = _reaper(launch_check.reaper_app(str(pid), proc) or app_id)
    game = launch_check.reaper(str(pid), proc) or str(pid)
    command = [*reaper, "/bin/sh", "-c", _REPORT_AND_END if reaper else _REPORT, game, *enter, wine, *arguments]
    # What earlier starts left behind is not this one's.
    _log_starter("Earlier trainer launch")
    code = _run(command, environment)
    _log_starter("Start beside the running game")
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
    # A reaper that ended but was never waited for still counts as running, and what waits for it would stay.
    threading.Thread(target=process.wait, daemon=True).start()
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
