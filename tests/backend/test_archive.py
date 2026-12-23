"""Archive extraction path and size safeguards."""
import contextlib
import stat
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import trainer_archive
from library import zip_bytes


class ArchiveTest(unittest.TestCase):
    def test_rejects_absolute_windows_paths_and_links(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            for name in ("/escape.exe", "C:\\escape.exe", "..\\escape.exe"):
                with self.subTest(name=name):
                    archive = root / "input.zip"
                    archive.write_bytes(zip_bytes({name: b"bad"}))
                    with self.assertRaises(ValueError):
                        trainer_archive.extract(str(archive), str(root / "output"))
            archive = root / "link.zip"
            with zipfile.ZipFile(archive, "w") as out:
                entry = zipfile.ZipInfo("link.exe")
                entry.create_system = 3
                entry.external_attr = (stat.S_IFLNK | 0o777) << 16
                out.writestr(entry, "../../outside")
            with self.assertRaises(ValueError):
                trainer_archive.extract(str(archive), str(root / "output"))

    def test_an_archive_libarchive_cannot_read_goes_through_seven_zip(self):
        class ArchiveError(Exception):
            pass

        class Unreadable:
            """libarchive on a solid RAR: some files come out, then it gives up."""
            @staticmethod
            @contextlib.contextmanager
            def file_reader(path):
                entry = SimpleNamespace(issym=False, islnk=False, isdir=False, isfile=True, pathname="Trainer.exe",
                                        get_blocks=lambda: iter([b"par"]))

                def entries():
                    yield entry
                    raise ArchiveError("RAR solid archive support unavailable")
                yield entries()

        Unreadable.ArchiveError = ArchiveError

        def seven_zip(link):
            def run(arguments):
                if arguments[0] == "l":
                    return "Path = Trainer.exe\nSize = 7\n"
                folder = Path(next(item[2:] for item in arguments if item.startswith("-o")))
                (folder / "sub").mkdir()
                (folder / "Trainer.exe").write_bytes(b"trainer")
                if link:
                    (folder / "sub/link").symlink_to("/etc")
                return ""
            return run

        with tempfile.TemporaryDirectory() as temporary, patch.dict(sys.modules, {"libarchive": Unreadable}):
            root = Path(temporary)
            archive = root / "solid.rar"
            archive.write_bytes(b"Rar!")
            with patch.object(trainer_archive, "_seven_zip", seven_zip(False)):
                trainer_archive.extract(str(archive), str(root / "output"))
            self.assertEqual((root / "output/Trainer.exe").read_bytes(), b"trainer")
            self.assertEqual(sorted(item.name for item in root.iterdir()), ["output", "solid.rar"])
            with patch.object(trainer_archive, "MAX_BYTES", 4), patch.object(trainer_archive, "_seven_zip", seven_zip(False)), \
                    self.assertRaises(ValueError):
                trainer_archive.extract(str(archive), str(root / "large"))
            with patch.object(trainer_archive, "_seven_zip", seven_zip(True)), self.assertRaises(ValueError):
                trainer_archive.extract(str(archive), str(root / "links"))
            # Without 7z the first error is the one shown.
            with patch.object(trainer_archive.shutil, "which", return_value=None), self.assertRaises(ArchiveError):
                trainer_archive.extract(str(archive), str(root / "none"))

    def test_enforces_expanded_size_limit(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            archive = root / "input.zip"
            archive.write_bytes(zip_bytes({"large.exe": b"123456789"}))
            with patch.object(trainer_archive, "MAX_BYTES", 4), self.assertRaises(ValueError):
                trainer_archive.extract(str(archive), str(root / "output"))
