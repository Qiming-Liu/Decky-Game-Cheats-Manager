"""Extract into private staging; never write archive paths directly to the library."""
from __future__ import annotations

import errno
import os
import platform
import re
import shutil
import stat
import subprocess
import tempfile
import zipfile
import zlib
from pathlib import Path

import decky

DAMAGED = "The trainer archive is damaged."
MAX_FILES = 20000
MAX_BYTES = 8 * 1024**3
ARCHIVE_EXTENSIONS = {".zip", ".7z", ".rar"}
SEVEN_ZIP_SECONDS = 300


class Unreadable(Exception):
    """This unpacker cannot open the archive; another may."""


def _target(root: Path, name: str) -> Path:
    name = name.replace("\\", "/")
    parts = name.split("/")
    if name.startswith("/") or any(p == ".." or ":" in p or "\x00" in p for p in parts):
        raise ValueError("Unsafe path in trainer archive.")
    if re.match(r"^[a-zA-Z]:", name):
        raise ValueError("Unsafe path in trainer archive.")
    target = root.joinpath(*parts)
    if not target.resolve().is_relative_to(root.resolve()):
        raise ValueError("Unsafe path in trainer archive.")
    return target


def _seven_zip_program() -> str:
    """The plugin's own 7-Zip: a system may have none, or one without RAR such as Ubuntu's, so DroidDeck's."""
    own = Path(decky.DECKY_PLUGIN_DIR, "bin", f"7zz-{platform.machine()}")
    if own.is_file():
        if os.access(own, os.X_OK):
            return str(own)
        # A plugin unpacked by hand has lost the permission to run it, and its folder may be read-only.
        copy = Path(decky.DECKY_PLUGIN_RUNTIME_DIR, own.name)
        copy.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(own, copy)
        copy.chmod(0o755)
        return str(copy)
    program = shutil.which("7z") or shutil.which("7zz")
    if not program:
        raise Unreadable("7-Zip is not installed")
    return program


def _seven_zip(arguments: list[str]) -> str:
    """The output of 7-Zip."""
    program = _seven_zip_program()
    # Without Decky's own library path, which system programs cannot use.
    environment = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "LC_ALL": "C.UTF-8"}
    try:
        # The empty password makes a protected archive fail instead of asking for one.
        result = subprocess.run([program, arguments[0], "-p", *arguments[1:]], env=environment, stdin=subprocess.DEVNULL,
                                capture_output=True, timeout=SEVEN_ZIP_SECONDS)
    except (subprocess.SubprocessError, OSError) as error:
        raise Unreadable(f"7-Zip did not run: {error}") from error
    if result.returncode:
        if os.strerror(errno.ENOSPC).encode() in result.stdout + result.stderr:
            raise OSError(errno.ENOSPC, os.strerror(errno.ENOSPC))
        raise Unreadable(f"7-Zip ended with {result.returncode}")
    return result.stdout.decode(errors="replace")


def _extract_with_seven_zip(path: str, root: Path, write) -> None:
    """The files pass the same checks through `write` as those of a ZIP."""
    listing = _seven_zip(["l", "-slt", "-ba", "--", path])
    if sum(int(size) for size in re.findall(r"^Size = (\d+)$", listing, re.MULTILINE)) > MAX_BYTES:
        raise ValueError("Trainer archive is too large.")
    with tempfile.TemporaryDirectory(prefix=".unpack-", dir=root.parent) as temporary:
        _seven_zip(["x", "-y", f"-o{temporary}", "--", path])
        for folder, folders, files in os.walk(temporary):
            for name in (*folders, *files):
                item = Path(folder, name)
                mode = item.lstat().st_mode
                if not (stat.S_ISREG(mode) or stat.S_ISDIR(mode)):
                    raise ValueError("Links and special files are not allowed in trainer archives.")
                relative = str(item.relative_to(temporary))
                if stat.S_ISDIR(mode):
                    write(relative, (), True)
                    continue
                with item.open("rb") as source:
                    write(relative, iter(lambda: source.read(256 * 1024), b""))


def _extract_with_libarchive(path: str, root: Path, write) -> None:
    """With the system's library, which cannot read solid RAR."""
    try:
        import libarchive
    # AttributeError: DroidDeck has the library, but Python cannot search for it there.
    except (ImportError, OSError, TypeError, AttributeError) as error:
        raise Unreadable(f"libarchive is not usable: {error}") from error
    try:
        with libarchive.file_reader(path) as archive:
            for entry in archive:
                if entry.issym or entry.islnk or not (entry.isdir or entry.isfile):
                    raise ValueError("Links and special files are not allowed in trainer archives.")
                write(entry.pathname, entry.get_blocks(), entry.isdir)
    except libarchive.ArchiveError as error:
        raise Unreadable(str(error)) from error


def _extract_zip(path: str, write) -> None:
    with zipfile.ZipFile(path) as archive:
        if sum(e.file_size for e in archive.infolist()) > MAX_BYTES:
            raise ValueError("Trainer archive is too large.")
        for entry in archive.infolist():
            mode = entry.external_attr >> 16
            if stat.S_ISLNK(mode) or (stat.S_IFMT(mode) not in (0, stat.S_IFREG, stat.S_IFDIR)):
                raise ValueError("Links and special files are not allowed in trainer archives.")
            with archive.open(entry) as source:
                write(entry.filename, iter(lambda: source.read(256 * 1024), b""), entry.is_dir())


def extract(path: str, destination: str) -> None:
    root = Path(destination)
    root.mkdir(parents=True, exist_ok=True)
    total = count = 0

    def write(name, blocks, is_dir=False):
        nonlocal total, count
        count += 1
        if count > MAX_FILES:
            raise ValueError("Trainer archive contains too many files.")
        target = _target(root, name)
        if is_dir:
            target.mkdir(parents=True, exist_ok=True)
            return
        target.parent.mkdir(parents=True, exist_ok=True)
        with target.open("xb") as out:
            for block in blocks:
                total += len(block)
                if total > MAX_BYTES:
                    raise ValueError("Trainer archive is too large.")
                out.write(block)

    if zipfile.is_zipfile(path):
        try:
            _extract_zip(path, write)
        except (zipfile.BadZipFile, zlib.error, EOFError) as error:
            raise ValueError(DAMAGED) from error
    else:
        written = []

        def write_new(name, blocks, is_dir=False):
            if not is_dir:
                written.append(_target(root, name))
            write(name, blocks, is_dir)

        # The plugin's own 7-Zip is the same everywhere; the system's library is there for a machine it cannot run on.
        for unpack in (_extract_with_seven_zip, _extract_with_libarchive):
            try:
                unpack(path, root, write_new)
                break
            except Unreadable as error:
                decky.logger.warning("%s: %s", unpack.__name__.strip("_"), error)
                for file in written:
                    file.unlink(missing_ok=True)
                written.clear()
                total = count = 0
        else:
            raise ValueError(DAMAGED)
    if not total:
        raise ValueError("Trainer archive has no file content.")
