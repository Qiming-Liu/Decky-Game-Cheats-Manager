"""Build a source-free CPython 3.14 release without modifying the dev tree.

The reversible bytecode packing raises inspection cost; it is not encryption.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

if __package__:
    from .release_python import protect_python
else:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from release_python import protect_python

ROOT = Path(__file__).resolve().parents[1]
# Built by scripts/build_native.sh from these sources.
NATIVE = {"gcm-start.exe": "native/gcm_start.c", "gcm-pipewait.dll": "native/gcm_pipewait.c",
          "gcm-ce-context.dll": "native/gcm_ce_context.c"}
NATIVE_SHARED = "native/gcm_code_notice.h"
# Fetched by scripts/fetch_seven_zip.sh.
SEVEN_ZIP = ("7zz-x86_64", "7zz-aarch64", "7zz-LICENSE.txt")


def stage(root: Path, destination: Path):
    destination.mkdir()
    for name in ("package.json", "main.py", "LICENSE", "README.md"):
        shutil.copy2(root / name, destination / name)
    # The dev tree keeps Decky's "debug" flag so live reload works; releases drop it.
    metadata = json.loads((root / "plugin.json").read_text(encoding="utf-8"))
    if "flags" in metadata:
        metadata["flags"] = [flag for flag in metadata["flags"] if flag != "debug"]
    (destination / "plugin.json").write_text(
        json.dumps(metadata, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    shutil.copytree(root / "py_modules", destination / "py_modules", ignore=shutil.ignore_patterns(
        "__pycache__", "*.pyc", "secret_config.py", "*.pyd",
        # urllib3 only loads this in a browser build of Python.
        "emscripten_fetch_worker.js",
    ))
    shutil.copytree(root / "db", destination / "db")
    (destination / "bin").mkdir()
    for name in (*NATIVE, *SEVEN_ZIP):
        shutil.copy2(root / "bin" / name, destination / "bin" / name)
    if (root / "resources").is_dir():
        shutil.copytree(root / "resources", destination / "resources", ignore=shutil.ignore_patterns("ce-languages"))
    # The Cheat Engine language pack ships from the upstream submodule.
    languages = root / "gcm/src/dependency/CE Translations/zh_CN"
    if languages.is_dir():
        shutil.copytree(languages, destination / "resources/ce-languages/zh_CN")
    (destination / "dist").mkdir()
    # Rollup's sole runtime entry point. Never ship maps or development bundles.
    subprocess.run(["node", str(ROOT / "scripts/obfuscate_release.mjs"),
                    str(root / "dist/index.js"), str(destination / "dist/index.js")], check=True)
    (destination / "gcm").mkdir()
    shutil.copy2(root / "gcm/LICENSE.txt", destination / "gcm/LICENSE.txt")
    # Shipped source must match the repository, also when packaged from a Windows checkout.
    for source in (destination / "main.py", *(destination / "resources").glob("*.lua")):
        source.write_bytes(source.read_bytes().replace(b"\r\n", b"\n"))
    for source in sorted(destination.rglob("*.py")):
        protect_python(source, destination)


def release_python() -> bool:
    """Whether this interpreter writes the bytecode Decky's Python loads."""
    return sys.implementation.name == "cpython" and sys.version_info[:2] == (3, 14)


def package(output: Path):
    if not release_python():
        raise RuntimeError("Release packaging requires Decky's CPython 3.14 bytecode format")
    if not (ROOT / "py_modules/_gcm_core/auth.py").is_file():
        raise RuntimeError("Generate the authenticated GCM core before packaging")
    if not (ROOT / "py_modules/_vendor/requests/__init__.py").is_file():
        raise RuntimeError("Vendor Linux Python dependencies before packaging")
    for name in SEVEN_ZIP:
        if not (ROOT / "bin" / name).is_file():
            raise RuntimeError(f"Fetch bin/{name} (scripts/fetch_seven_zip.sh) before packaging")
    for name, source_name in NATIVE.items():
        built, source = ROOT / "bin" / name, ROOT / source_name
        if not built.is_file():
            raise RuntimeError(f"Build bin/{name} (scripts/build_native.sh) before packaging")
        # bin/ is not tracked, so a local build can outlive its source and ship an old binary.
        sources = [source] if name == "gcm-start.exe" else [source, ROOT / NATIVE_SHARED]
        if any(item.is_file() and built.stat().st_mtime < item.stat().st_mtime for item in sources):
            raise RuntimeError(f"bin/{name} is older than its source {source_name}; rebuild it (scripts/build_native.sh)")
    output = output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="gcm-release-") as temporary:
        destination = Path(temporary) / "DeckyGCM"
        stage(ROOT, destination)
        with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for path in sorted(destination.rglob("*")):
                if path.is_file():
                    archive.write(path, "DeckyGCM/" + path.relative_to(destination).as_posix())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    package(parser.parse_args().output)
