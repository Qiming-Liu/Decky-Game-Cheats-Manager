"""The shared launcher script that starts a game's trainers.

PROTON_REMOTE_DEBUG_CMD runs one command next to the game. The plugin points
it at this batch file followed by the programs to start, in order. The script
lives in the trainer library's root as a hidden file, so programs inside the
library are passed relative to it and the launch options stay short; other
programs are passed as full Windows paths. Wine's cmd reads a batch file in
the console code page, so the file itself stays ASCII; program names arrive
as arguments and keep any language. The file carries the shared settings, so
changing them applies to every game at once: the delay before the programs
start, and whether only the first program starts.

Earlier versions kept the script in the plugin's settings folder. It is still
written there, so games whose launch options name it keep working until their
trainer selection is next changed.

`.exe` programs start through the starter, kept next to the script, which
marks them Wine system processes: Proton then stops waiting for them when the
game exits, and Wine closes them with the game. Next to it is the library the
starter loads into FLiNG trainers so they wait longer for their own window.
Other programs, or a missing starter, use `start` and stay open until closed
by hand.

A `--ce <path>` pair before the programs names Cheat Engine, written like a
program; tables (.ct, .cetrainer) are opened through it instead of started
directly, by the starter as well, so Cheat Engine closes with the game too.
`--alone` after that pair opens Cheat Engine without a table; only a start
beside a running game asks for it (running_start.py).

Wine quotes an argument only for a space in it, and cmd reads characters such
as `&` and `,` in one without quotes as syntax. The plugin puts a space before
such a program (trainerCommand.ts), which the script takes off again.

Launch options stay behind when the plugin is uninstalled, so the script starts
nothing once the plugin's own folder is gone.
"""
from __future__ import annotations

import os
import threading
from pathlib import Path

import cheat_engine
import decky
import library_settings
import plugin_settings
import steam_library

NAME = ".gcm.bat"
STARTER_NAME = ".gcm-start.exe"
# Loaded by the starter into FLiNG trainers so they wait longer for their own window.
PIPE_WAIT_NAME = ".gcm-pipewait.dll"
CE_CONTEXT_NAME = ".gcm-ce-context.dll"
# What the script and the starter did, read and emptied by launch_check.
LOG_NAME = ".gcm-launch.log"
# What the started programs did (window, message boxes, exit), read by trainer_events.
EVENTS_NAME = ".gcm-events.log"
# Files the launcher owns in a folder.
FILES = (NAME, STARTER_NAME, PIPE_WAIT_NAME, CE_CONTEXT_NAME, LOG_NAME, EVENTS_NAME)
LEGACY_PATH = os.path.join(decky.DECKY_PLUGIN_SETTINGS_DIR, "launch.bat")
LEGACY_STARTER_NAME = "gcm-start.exe"
STARTER = os.path.join(decky.DECKY_PLUGIN_DIR, "bin", "gcm-start.exe")
PIPE_WAIT = os.path.join(decky.DECKY_PLUGIN_DIR, "bin", "gcm-pipewait.dll")
CE_CONTEXT = os.path.join(decky.DECKY_PLUGIN_DIR, "bin", "gcm-ce-context.dll")
# There while the plugin is installed.
PLUGIN_FILE = os.path.join(decky.DECKY_PLUGIN_DIR, "plugin.json")
# A link to a library whose path has no ASCII form for Cheat Engine (see _alias).
ALIAS = os.path.join(decky.DECKY_PLUGIN_RUNTIME_DIR, "library")
_lock = threading.Lock()


# Cheat Engine follows Steam: Chinese for either Chinese, English for every other language.
CHINESE = {"schinese", "tchinese"}


def _installed_check() -> list[str]:
    """Ends the script when the plugin is no longer installed.

    Only when the folder Decky keeps plugins in is seen: a game's container may
    not show it, and the trainers must start there all the same."""
    file = _windows(PLUGIN_FILE)
    if not file.isascii() or any(char in file for char in '%"'):
        return []
    plugins = file.rsplit("\\", 2)[0]
    return [f'if exist "{plugins}\\*" if not exist "{file}" goto :eof']


def _without_space(name: str) -> str:
    """Takes off the space the plugin puts before some arguments."""
    return f'if "%{name}:~0,1%"==" " set "{name}=%{name}:~1%"'


def _render(settings: dict, language: str = "", alias: str = "") -> str:
    """The script's text. `alias` is the library's folder as an ASCII Windows
    path ending in a backslash (see _alias), or empty."""
    # Each step is appended to the launch log, which the plugin copies into its own.
    def log(text: str) -> str:
        return f'echo %date% %time% launcher: {text}>>"%~dp0{LOG_NAME}"'
    lines = ["@echo off", "rem Written by DeckyGCM. Starts the programs named after it, in order.",
             "rem A program without a drive letter is relative to this folder.",
             *_installed_check(),
             f'set "GCM_START=%~dp0{STARTER_NAME}"', f'set "GCM_HOME={alias}"',
             # Tells these programs, and what they open, from the game (game_environment.TRAINER_MARK).
             'set "GCM_TRAINER=1"', log("started")]
    delay = settings["launch_delay"]
    if delay:
        # `timeout` returns at once without a console; ping waits about one second per echo.
        # A game that runs already is not waited for.
        lines.append(f"if not defined GCM_GAME_RUNNING ping -n {delay + 1} 127.0.0.1 >nul")
    lines += [":next", 'if "%~1"=="" goto :eof', 'if "%~1"=="--alone" goto alone',
              'if not "%~1"=="--ce" goto program',
              'set "GCM_CE=%~2"', _without_space("GCM_CE"),
              'set "GCM_CE_NAME=%GCM_CE%"',
              # Cheat Engine opens its own autorun scripts by ANSI paths too: one
              # in the library starts through the alias when there is one.
              'if defined GCM_HOME if not "%GCM_CE:~1,1%"==":" set "GCM_CE=%GCM_HOME%%GCM_CE_NAME%"',
              'if not "%GCM_CE:~1,1%"==":" set "GCM_CE=%~dp0%GCM_CE_NAME%"',
              'for %%i in ("%GCM_CE%") do set "GCM_CE_DIR=%%~dpi"',
              "shift", "shift", "goto next",
              ":program", 'set "GCM_PROGRAM=%~1"', _without_space("GCM_PROGRAM"),
              'set "GCM_PROGRAM_NAME=%GCM_PROGRAM%"',
              'set "GCM_PROGRAM_HOME="',
              'if defined GCM_HOME if not "%GCM_PROGRAM:~1,1%"==":" set "GCM_PROGRAM_HOME=%GCM_HOME%%GCM_PROGRAM_NAME%"',
              'if not "%GCM_PROGRAM:~1,1%"==":" set "GCM_PROGRAM=%~dp0%GCM_PROGRAM_NAME%"',
              'for %%i in ("%GCM_PROGRAM%") do set "GCM_FOLDER=%%~dpi"',
              'for %%i in ("%GCM_PROGRAM%") do set "GCM_TYPE=%%~xi"',
              'if not exist "%GCM_PROGRAM%" ' + log('missing "%GCM_PROGRAM%"'),
              'if /i "%GCM_TYPE%"==".ct" goto table', 'if /i "%GCM_TYPE%"==".cetrainer" goto table',
              'if /i not "%GCM_TYPE%"==".exe" goto plain',
              'if not exist "%GCM_START%" ' + log("no starter"),
              'if not exist "%GCM_START%" goto plain',
              '"%GCM_START%" "%GCM_PROGRAM%" && goto started',
              # 2: it hangs every time it is started (gcm_start.c); on its own it would only hang again.
              "if errorlevel 2 goto started",
              ":plain", log('start "%GCM_PROGRAM%"'),
              'start "" /d "%GCM_FOLDER%" "%GCM_PROGRAM%"', "goto started",
              # Cheat Engine learns the table from the environment, and the plugin's
              # autorun script where to keep its bridge files. Its first-run question (CEShare)
              # and the "restore after crash" question are answered beforehand: a game
              # hides them.
              ":table", 'if not defined GCM_CE ' + log('no Cheat Engine for "%GCM_PROGRAM%"'),
              'if not defined GCM_CE goto started',
              # Existing launch options can still contain a previously linked path.
              f'if not exist "%GCM_CE_DIR%{cheat_engine.MANAGED_MARKER}" ' + log('Cheat Engine download required'),
              f'if not exist "%GCM_CE_DIR%{cheat_engine.MANAGED_MARKER}" goto started',
              log('table "%GCM_PROGRAM%"'),
              # Cheat Engine's Lua reads the environment and opens files in the
              # ANSI code page, where a Chinese folder name turns into "?". The
              # 8.3 short paths name the same places in plain ASCII.
              'for %%i in ("%GCM_PROGRAM%") do set "GCM_TABLE=%%~si"',
              'if defined GCM_PROGRAM_HOME for %%i in ("%GCM_PROGRAM_HOME%") do set "GCM_TABLE=%%~si"',
              # Wine makes no short names below a folder it cannot list
              # (Android's /storage), so the table's folder may stay
              # unreadable to Lua. The bridge files live in this script's
              # folder instead, for the first table only (see ct_bridge).
              # A library in such a place is reached through its ASCII alias.
              'set "GCM_RUNTIME=%~dps0.gcm-runtime"',
              'if defined GCM_HOME set "GCM_RUNTIME=%GCM_HOME%.gcm-runtime"',
              'if defined GCM_BRIDGED set "GCM_RUNTIME="',
              'set "GCM_BRIDGED=1"',
              # Cheat Engine refuses a signed table (a <Signature> element) under
              # Wine. Such a table is not given to it: the bridge opens it from
              # GCM_TABLE with the signature removed in memory (GCM_UNSIGN).
              'set "GCM_UNSIGN="',
              'if /i "%GCM_TYPE%"==".ct" findstr /m /c:"<Signature" "%GCM_PROGRAM%" >nul 2>&1 && set "GCM_UNSIGN=1"',
              'if defined GCM_UNSIGN ' + log("signed table, opened by the bridge without its signature"),
              "goto engine",
              ":alone", log("Cheat Engine without a table"), 'set "GCM_ALONE=1"',
              # From here on the same for both.
              ":engine",
              # The bridge starts the 32-bit Cheat Engine through the starter
              # when the game is 32-bit (see decky_gcm.lua); same ANSI reason.
              'for %%i in ("%GCM_START%") do set "GCM_STARTER=%%~si"',
              f'if defined GCM_HOME set "GCM_STARTER=%GCM_HOME%{STARTER_NAME}"',
              'for %%i in ("%GCM_CE%") do set "GCM_LOG=%%~dpsiautorun\\decky_gcm.log"',
              # Cheat Engine takes its language from LANG, before its own settings.
              f'set "LANG={"zh_CN" if language in CHINESE else "en_US"}"',
              'reg add "HKCU\\Software\\Cheat Engine\\ceshare" /v enabled /d 0 /f >nul 2>&1',
              'reg add "HKCU\\Software\\Cheat Engine\\Auto Save" /v ProcessID /d "" /f >nul 2>&1',
              # Its welcome questions are answered once per game, and table Lua
              # runs without asking; a choice the user makes later stays.
              *(f'reg query "HKCU\\Software\\Cheat Engine" /v "{name}" >nul 2>&1 || '
                f'reg add "HKCU\\Software\\Cheat Engine" /v "{name}" /t REG_DWORD /d 0 /f >nul 2>&1'
                for name in ("First Time User", "LuaScriptAction")),
              # The caller reads how this one ended, so nothing may follow it.
              'if defined GCM_ALONE "%GCM_START%" --ce "%GCM_CE%"', 'if defined GCM_ALONE goto :eof',
              # An older starter takes one program only and fails here.
              'if not exist "%GCM_START%" goto direct',
              'if defined GCM_UNSIGN "%GCM_START%" --ce "%GCM_CE%" && goto started',
              'if not defined GCM_UNSIGN "%GCM_START%" --ce "%GCM_CE%" "%GCM_PROGRAM%" && goto started',
              "if errorlevel 2 goto started",
              ":direct", 'if defined GCM_UNSIGN start "" /d "%GCM_CE_DIR%" "%GCM_CE%"',
              'if not defined GCM_UNSIGN start "" /d "%GCM_CE_DIR%" "%GCM_CE%" "%GCM_PROGRAM%"',
              ":started"]
    if not settings["allow_multiple"]:
        lines.append("goto :eof")
    lines += ["shift", "goto next"]
    return "\r\n".join(lines) + "\r\n"


def _replace(file: Path, data: bytes):
    file.parent.mkdir(parents=True, exist_ok=True)
    temporary = file.with_name(file.name + ".tmp")
    temporary.write_bytes(data)
    os.chmod(temporary, 0o644)
    os.replace(temporary, file)


def _sync_copy(source: str, copy: Path):
    """Keeps `copy` equal to the plugin's `source`, or removes it without one."""
    try:
        data = Path(source).read_bytes()
    except OSError:
        copy.unlink(missing_ok=True)
        return
    try:
        if copy.read_bytes() == data:
            return
    except OSError:
        pass
    _replace(copy, data)


def _sync_starter(directory: Path):
    """Keeps copies of the plugin's starter and its pipe-wait library beside the script."""
    _sync_copy(STARTER, directory / STARTER_NAME)
    _sync_copy(PIPE_WAIT, directory / PIPE_WAIT_NAME)
    _sync_copy(CE_CONTEXT, directory / CE_CONTEXT_NAME)


def _write(file: Path, text: str):
    _sync_starter(file.parent)
    try:
        if file.read_text(encoding="ascii") == text:
            return
    except (OSError, UnicodeError):
        pass
    _replace(file, text.encode("ascii"))


def _windows(path: str) -> str:
    return "Z:" + path.replace("/", "\\")


def _alias(library: Path) -> str:
    """The library as an ASCII Windows path ending in a backslash, or empty.

    Cheat Engine's Lua opens files by ANSI paths, so the script names the
    library's files to it by their 8.3 short paths. Wine makes none below a
    folder it cannot list, such as Android's /storage. A library whose path is
    not plain ASCII is then reached through a link in the plugin's own data
    folder, whose path is; elsewhere no link is kept."""
    link = Path(ALIAS)
    try:
        if _windows(str(library)).isascii():
            if link.is_symlink():
                link.unlink()
            return ""
        alias = _windows(str(link)) + "\\"
        if not alias.isascii() or any(char in alias for char in '%"'):
            return ""
        if not link.is_symlink() or os.readlink(link) != str(library):
            link.parent.mkdir(parents=True, exist_ok=True)
            temporary = link.with_name(link.name + ".tmp")
            temporary.unlink(missing_ok=True)
            temporary.symlink_to(library, target_is_directory=True)
            os.replace(temporary, link)
        return alias
    except OSError as error:
        decky.logger.warning("Could not link the library for Cheat Engine: %s", error)
        return ""


def _earlier() -> list[str]:
    """The script of the folder the library is moving from."""
    folder = library_settings.earlier_directory()
    return [os.path.join(folder, NAME)] if folder else []


def paths() -> dict:
    """The script paths launch options may name, like script() but writing nothing.

    For pollers that only recognize the plugin's own launch options. The
    library's script is named even before it is written: launch options that
    name it are the plugin's either way."""
    library = Path(library_settings.directory()).resolve()
    return {"path": str(library / NAME), "legacy": [str(Path(LEGACY_PATH)), *_earlier()]}


def script() -> dict:
    """Writes the scripts for the current settings where they differ.

    Returns the script new launch options use (the library's, or the legacy
    one when the library cannot be written) and the earlier paths still
    recognized."""
    settings, language = plugin_settings.load(), steam_library.language()
    legacy = Path(LEGACY_PATH)
    with library_settings.LOCK, _lock:
        _write(legacy, _render(settings, language))
        (legacy.parent / LEGACY_STARTER_NAME).unlink(missing_ok=True)
        try:
            library = Path(library_settings.directory()).resolve()
            library.mkdir(parents=True, exist_ok=True)
            current = library / NAME
            _write(current, _render(settings, language, _alias(library)))
        except OSError as error:
            decky.logger.warning("Could not write the launcher into the library: %s", error)
            return {"path": str(legacy), "legacy": _earlier()}
    return {"path": str(current), "legacy": [str(legacy), *_earlier()]}
