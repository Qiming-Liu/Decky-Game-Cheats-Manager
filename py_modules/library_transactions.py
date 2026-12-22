"""Staged library installations; callers hold the library transaction lock."""
from __future__ import annotations
import os
import shutil
import tempfile
from pathlib import Path
import decky


def publish(content: Path, name: str, root: Path, original_root: Path, commit=None, folder: Path | None = None) -> Path:
    """Installs `content` as `name` in `folder`, a folder of the library `root` (by default `root` itself)."""
    root.mkdir(parents=True, exist_ok=True)
    target = (folder or root) / name
    if os.path.lexists(target):
        raise ValueError("library_conflict")
    if root.resolve() == original_root.resolve():
        if commit:
            commit(content, target, root)
        else:
            content.rename(target)
    else:
        committed = False
        try:
            with tempfile.TemporaryDirectory(prefix=".gcm-migrate-", dir=root) as temporary:
                copied = Path(temporary) / "content"
                shutil.copytree(content, copied, symlinks=True)
                if commit:
                    commit(copied, target, root)
                else:
                    copied.rename(target)
                committed = True
        except OSError:
            if not committed:
                raise
            decky.logger.warning("Trainer installed; temporary cleanup failed.")
    return target
