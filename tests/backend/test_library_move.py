"""A library in a folder an earlier version let the user choose comes back to the one folder."""
from __future__ import annotations

import os
import time
from pathlib import Path
from unittest.mock import patch

import launcher
import library_games
import library_move
import library_settings
import library_storage
import trainer_cache
import trainer_library

from library import LibraryCase


class LibraryMoveTest(LibraryCase):
    def setUp(self):
        super().setUp()
        self.old = self.root / "Games"
        self.old.mkdir()
        self.steam = self.root / "localconfig.vdf"
        files = patch.object(library_move.steam_library, "launch_option_files", lambda: [self.steam])
        files.start()
        self.addCleanup(files.stop)
        self.steam.write_text("", encoding="utf-8")
        library_storage.write_json(library_settings.SETTINGS_PATH, {"directory": str(self.old)})

    def trainer(self, folder: Path, content=b"program", **metadata) -> Path:
        folder.mkdir(parents=True)
        (folder / "Trainer.exe").write_bytes(content)
        library_storage.write_json(folder / library_storage.METADATA, {"schema_version": 1, **metadata})
        return folder

    def settings(self):
        return library_storage.read_json(library_settings.SETTINGS_PATH)

    def test_trainers_come_back_and_the_users_other_files_stay(self):
        game = library_games.ensure(self.old, "42", "Example")
        trainer = self.trainer(game / "Trainer", app_ids=["42"])
        self.trainer(self.old / "Older", app_ids=["43"])
        (self.old / "Some Game").mkdir()
        (self.old / "Some Game" / "game.exe").write_bytes(b"not a trainer")
        (self.old / ".gcm.bat").write_text("old", encoding="ascii")
        self.assertEqual(library_move.copy(), {"pending": True, "ready": True, "error": ""})
        self.assertEqual(trainer_library.scan("42")["trainers"][0]["name"], "Trainer")
        self.assertEqual(sorted(child.name for child in self.library.iterdir()), ["Example (42)", "Older"])
        # Games still start from the old folder until their launch options follow.
        self.assertTrue((trainer / "Trainer.exe").is_file())
        self.assertIn(str(self.old.resolve() / ".gcm.bat"), launcher.paths()["legacy"])
        self.assertEqual(library_move.relocate([str(trainer / "Trainer.exe"), "", str(self.old / "Some Game" / "game.exe")]),
                         [str(self.library.resolve() / "Example (42)" / "Trainer" / "Trainer.exe"), "",
                          str(self.old / "Some Game" / "game.exe")])
        # Steam's files still name the old script: the originals stay.
        self.steam.write_text(f'"LaunchOptions" "PROTON_REMOTE_DEBUG_CMD=\\"{self.old.resolve()}/.gcm.bat \'Example\'\\" %command%"',
                              encoding="utf-8")
        self.assertFalse(library_move.finish())
        self.assertTrue(trainer.is_dir())
        self.steam.write_text("", encoding="utf-8")
        self.assertTrue(library_move.finish())
        self.assertEqual([child.name for child in self.old.iterdir()], ["Some Game"])
        self.assertEqual(self.settings(), {})
        self.assertEqual(library_move.copy(), {"pending": False, "ready": False, "error": ""})

    def test_a_trainer_named_by_a_windows_path_keeps_the_originals(self):
        trainer = self.trainer(self.old / "It's one", app_ids=["42"])
        library_move.copy()
        windows = "Z:" + str(trainer.resolve() / "Trainer.exe").replace("/", "\\\\")
        self.steam.write_text(f"PROTON_REMOTE_DEBUG_CMD=... {windows}", encoding="utf-8")
        self.assertFalse(library_move.finish())

    def test_a_game_in_both_folders_ends_with_one_and_no_trainer_is_lost(self):
        here = library_games.ensure(self.library, "42", "Earlier Name")
        self.trainer(here / "Same", app_ids=["42"])
        self.trainer(here / "Clash", b"one", app_ids=["42"])
        there = library_games.ensure(self.old, "42", "Example")
        same = self.trainer(there / "Same", app_ids=["42"])
        clash = self.trainer(there / "Clash", b"two", app_ids=["42"])
        library_move.copy()
        self.assertEqual(sorted(child.name for child in here.iterdir() if not child.name.startswith(".")),
                         ["Clash", "Clash (2)", "Same"])
        self.assertEqual(library_move.relocate([str(same / "Trainer.exe"), str(clash / "Trainer.exe")]),
                         [str(here.resolve() / "Same" / "Trainer.exe"), str(here.resolve() / "Clash (2)" / "Trainer.exe")])
        self.assertTrue(library_move.finish())
        self.assertEqual(list(self.old.iterdir()), [])

    def test_a_failed_copy_is_told_once_and_goes_on_at_the_next_start(self):
        self.trainer(self.old / "One", app_ids=["42"])
        self.trainer(self.old / "Two", app_ids=["42"])
        real, calls = library_move.shutil.copytree, []

        def full(source, *args, **kwargs):
            calls.append(Path(source).name)
            if Path(source).name == "Two":
                raise OSError("disk full")
            return real(source, *args, **kwargs)

        with patch.object(library_move.shutil, "copytree", side_effect=full):
            self.assertEqual(library_move.copy(), {"pending": True, "ready": False, "error": "disk full"})
            self.assertEqual(library_move.copy()["error"], "")
        self.assertFalse(library_move.finish())
        self.assertTrue(library_move.copy()["ready"])
        self.assertEqual(calls, ["One", "Two", "Two"])
        self.assertEqual(sorted(child.name for child in self.library.iterdir()), ["One", "Two"])

    def test_an_error_nobody_read_is_still_told(self):
        away = self.root / "away"
        self.old.rename(away)
        self.assertEqual(library_move.copy(tell=False)["error"], "")
        self.assertNotEqual(library_move.copy()["error"], "")
        self.assertEqual(library_move.copy()["error"], "")
        away.rename(self.old)

    def test_a_full_disk_is_told_once_although_its_text_changes(self):
        self.trainer(self.old / "One", app_ids=["42"])
        errors = [OSError(28, "No space left on device", f"/l/.gcm-migrate-{name}/content") for name in ("aa", "bb")]
        with patch.object(library_move.shutil, "copytree", side_effect=errors):
            self.assertIn("No space left", library_move.copy()["error"])
            self.assertEqual(library_move.copy()["error"], "")

    def test_a_copy_cut_off_halfway_leaves_nothing_behind(self):
        for name, old in ((".gcm-migrate-old", True), (".gcm-migrate-new", False), ("One", True)):
            (self.library / name).mkdir(parents=True)
            if old:
                os.utime(self.library / name, (1, 1))
        library_move.cleanup_staging(1000)
        self.assertEqual(sorted(child.name for child in self.library.iterdir()), [".gcm-migrate-new", "One"])

    def test_a_folder_that_is_away_waits(self):
        away = self.root / "away"
        self.old.rename(away)
        self.assertFalse(library_move.copy()["ready"])
        away.rename(self.old)
        self.trainer(self.old / "One", app_ids=["42"])
        self.assertTrue(library_move.copy()["ready"])
        self.assertTrue((self.library / "One").is_dir())

    def test_the_trash_and_linked_files_follow(self):
        trainer = self.trainer(self.old / "One", app_ids=["42"])
        gone = self.trainer(self.old / "Gone", app_ids=["42"])
        trainer_cache.store(self.old, gone)
        library_settings.save_links([{"path": str(trainer / "Trainer.exe"), "app_id": "42", "game_name": "Example"}])
        library_move.copy()
        self.assertEqual(library_settings.links()[0]["path"], str(self.library.resolve() / "One" / "Trainer.exe"))
        self.assertEqual(len(list(trainer_cache.trash_items(self.library / ".gcm-trash"))), 1)
        self.assertTrue(library_move.finish())
        self.assertEqual(list(self.old.iterdir()), [])

    def test_an_original_changed_after_the_copy_is_kept(self):
        trainer = self.trainer(self.old / "One", app_ids=["42"])
        library_move.copy()
        os.utime(trainer / "Trainer.exe", (time.time() + 60, time.time() + 60))
        self.assertTrue(library_move.finish())
        self.assertTrue((trainer / "Trainer.exe").is_file())

    def test_launch_options_from_an_even_earlier_folder_find_their_trainer(self):
        self.trainer(self.old / "One", app_ids=["42"])
        library_move.copy()
        first = self.root / "First"
        self.assertEqual(library_move.relocate([str(first / "One" / "Trainer.exe"), str(first / "Lost.exe")], str(first)),
                         [str(self.library.resolve() / "One" / "Trainer.exe"), str(first / "Lost.exe")])


class NothingToMoveTest(LibraryCase):
    def test_a_library_in_its_place_is_left_alone(self):
        library_storage.write_json(library_settings.SETTINGS_PATH, {"directory": str(self.library)})
        self.assertEqual(library_move.copy(), {"pending": False, "ready": False, "error": ""})
        self.assertEqual(library_storage.read_json(library_settings.SETTINGS_PATH), {})
        self.assertEqual(launcher.paths()["legacy"], [launcher.LEGACY_PATH])
