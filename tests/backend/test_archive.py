"""Archive extraction path and size safeguards."""
import contextlib
import errno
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

    def test_seven_zip_comes_first_and_the_system_library_second(self):
        class ArchiveError(Exception):
            pass

        class Library:
            """The system's libarchive; on a solid RAR some files come out, then it gives up."""
            solid = False

            @staticmethod
            @contextlib.contextmanager
            def file_reader(path):
                def entries():
                    yield SimpleNamespace(issym=False, islnk=False, isdir=False, isfile=True, pathname="Trainer.exe",
                                          get_blocks=lambda: iter([b"library"]))
                    if Library.solid:
                        raise ArchiveError("RAR solid archive support unavailable")
                yield entries()

        Library.ArchiveError = ArchiveError

        def seven_zip(link=False, error=None):
            def run(arguments):
                if arguments[0] == "l":
                    return "Path = Trainer.exe\nSize = 7\n"
                folder = Path(next(item[2:] for item in arguments if item.startswith("-o")))
                (folder / "sub").mkdir()
                (folder / "Trainer.exe").write_bytes(b"trainer")
                if link:
                    (folder / "sub/link").symlink_to("/etc")
                if error:
                    raise error
                return ""
            return run

        unreadable = trainer_archive.Unreadable("7-Zip ended with 2")
        with tempfile.TemporaryDirectory() as temporary, patch.dict(sys.modules, {"libarchive": Library}):
            root = Path(temporary)
            archive = root / "input.rar"
            archive.write_bytes(b"Rar!")
            with patch.object(trainer_archive, "_seven_zip", seven_zip()):
                trainer_archive.extract(str(archive), str(root / "output"))
            self.assertEqual((root / "output/Trainer.exe").read_bytes(), b"trainer")
            self.assertEqual(sorted(item.name for item in root.iterdir()), ["input.rar", "output"])
            with patch.object(trainer_archive, "MAX_BYTES", 4), patch.object(trainer_archive, "_seven_zip", seven_zip()), \
                    self.assertRaises(ValueError):
                trainer_archive.extract(str(archive), str(root / "large"))
            with patch.object(trainer_archive, "_seven_zip", seven_zip(link=True)), self.assertRaisesRegex(ValueError, "Links"):
                trainer_archive.extract(str(archive), str(root / "links"))
            with patch.object(trainer_archive, "_seven_zip", seven_zip(error=unreadable)), self.assertLogs(level="WARNING"):
                trainer_archive.extract(str(archive), str(root / "library"))
            self.assertEqual((root / "library/Trainer.exe").read_bytes(), b"library")
            # Neither opens it: damaged, with both reasons in the log and nothing left behind.
            Library.solid = True
            with patch.object(trainer_archive, "_seven_zip", seven_zip(error=unreadable)), \
                    self.assertLogs(level="WARNING") as logs, self.assertRaisesRegex(ValueError, "damaged"):
                trainer_archive.extract(str(archive), str(root / "none"))
            self.assertIn("7-Zip ended with 2", "".join(logs.output))
            self.assertIn("RAR solid archive support unavailable", "".join(logs.output))
            self.assertEqual(list((root / "none").iterdir()), [])

    def test_a_full_disk_is_not_a_damaged_archive(self):
        result = SimpleNamespace(returncode=2, stdout=b"", stderr=b"ERROR: No space left on device : Trainer.exe\n")
        with tempfile.TemporaryDirectory() as temporary, patch.object(trainer_archive.subprocess, "run", return_value=result), \
                patch.object(trainer_archive, "_seven_zip_program", return_value="7zz"):
            archive = Path(temporary, "input.rar")
            archive.write_bytes(b"Rar!")
            with self.assertRaises(OSError) as raised:
                trainer_archive.extract(str(archive), str(Path(temporary, "output")))
            self.assertEqual(raised.exception.errno, errno.ENOSPC)

    def test_the_own_seven_zip_comes_before_the_system_one(self):
        """Ubuntu's 7z, so DroidDeck's, cannot open RAR, and a system may have none."""
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            for name in ("bin", "runtime"):
                (root / name).mkdir()
            with patch.object(trainer_archive.decky, "DECKY_PLUGIN_DIR", str(root)), \
                    patch.object(trainer_archive.decky, "DECKY_PLUGIN_RUNTIME_DIR", str(root / "runtime")), \
                    patch.object(trainer_archive.shutil, "which", lambda name: "/usr/bin/7z" if name == "7z" else None):
                for machine in ("x86_64", "aarch64"):
                    with self.subTest(machine), patch.object(trainer_archive.platform, "machine", return_value=machine):
                        self.assertEqual(trainer_archive._seven_zip_program(), "/usr/bin/7z")
                        own = root / "bin" / f"7zz-{machine}"
                        own.write_bytes(b"program")
                        own.chmod(0o755)
                        self.assertEqual(trainer_archive._seven_zip_program(), str(own))
                        # Unpacked by hand it may not be run: a copy may.
                        own.chmod(0o644)
                        copy = Path(trainer_archive._seven_zip_program())
                        self.assertEqual((copy.parent, copy.read_bytes()), (root / "runtime", b"program"))
                        self.assertTrue(copy.stat().st_mode & stat.S_IXUSR)

    def test_solid_rar_archives_are_unpacked_without_the_help_of_the_system(self):
        """Real files and the real 7-Zip, with nothing from the system."""
        bundled = Path(__file__).resolve().parents[2] / "bin" / f"7zz-{trainer_archive.platform.machine()}"
        if not bundled.is_file():
            self.skipTest("scripts/fetch_seven_zip.sh has not run")
        fixtures = Path(__file__).resolve().parents[1] / "fixtures/archives"
        with patch.object(trainer_archive.decky, "DECKY_PLUGIN_DIR", str(bundled.parents[1])), \
                patch.object(trainer_archive.shutil, "which", return_value=None):
            for name in ("rar3-solid.rar", "rar5-solid.rar"):
                # None in sys.modules makes the import fail.
                with self.subTest(name), tempfile.TemporaryDirectory() as temporary, patch.dict(sys.modules, {"libarchive": None}):
                    root = Path(temporary) / "output"
                    trainer_archive.extract(str(fixtures / name), str(root))
                    self.assertEqual({item.name: item.stat().st_size for item in root.iterdir()},
                                     {"stest1.txt": 2048, "stest2.txt": 2048})
                    damaged = Path(temporary, "damaged.rar")
                    damaged.write_bytes((fixtures / name).read_bytes()[:-60])
                    with self.assertLogs(level="WARNING"), self.assertRaisesRegex(ValueError, "damaged"):
                        trainer_archive.extract(str(damaged), str(Path(temporary, "none")))

    def test_a_damaged_zip_says_so(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            archive = root / "input.zip"
            data = bytearray(zip_bytes({"a.exe": b"program" * 50}))
            data[40:60] = bytes(20)
            archive.write_bytes(data)
            with self.assertRaisesRegex(ValueError, "damaged"):
                trainer_archive.extract(str(archive), str(root / "output"))

    def test_enforces_expanded_size_limit(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            archive = root / "input.zip"
            archive.write_bytes(zip_bytes({"large.exe": b"123456789"}))
            with patch.object(trainer_archive, "MAX_BYTES", 4), self.assertRaises(ValueError):
                trainer_archive.extract(str(archive), str(root / "output"))
