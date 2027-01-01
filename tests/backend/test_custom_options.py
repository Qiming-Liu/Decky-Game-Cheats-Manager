"""Saved custom launch options: presets, validation and persistence."""
from __future__ import annotations

import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import custom_options


class CustomOptionsTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.path = Path(temporary.name) / "custom_options.json"
        patcher = patch.object(custom_options, "PATH", str(self.path))
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_presets_until_first_save_then_only_saved_list(self):
        self.assertEqual([item["id"] for item in custom_options.load()], [item["id"] for item in custom_options.PRESETS])
        saved = custom_options.save([{"id": "user-1", "name": " Overlay ", "definitions": ["MANGOHUD=1"]}])
        self.assertEqual(saved, [{"id": "user-1", "name": "Overlay", "definitions": ["MANGOHUD=1"]}])
        self.assertEqual(custom_options.load(), saved)
        custom_options.save([])
        self.assertEqual(custom_options.load(), [])

    def test_invalid_lists_are_rejected_without_changing_the_file(self):
        custom_options.save([{"id": "keep", "name": "", "detected": True, "definitions": ["-novid"]}])
        for value in (None, [{"id": "../x", "definitions": ["a"]}], [{"id": "a", "definitions": []}],
                      [{"id": "a", "definitions": ["a\nb"]}], [{"id": "a", "definitions": ["x"]}] * 2):
            with self.assertRaises(ValueError):
                custom_options.save(value)
        self.assertEqual(custom_options.load()[0]["id"], "keep")
        self.assertTrue(custom_options.load()[0]["detected"])

    def test_reset_returns_to_presets(self):
        custom_options.save([])
        self.assertEqual([item["id"] for item in custom_options.reset()], [item["id"] for item in custom_options.PRESETS])
        self.assertEqual(custom_options.load(), custom_options.reset())

    def test_damaged_file_falls_back_to_presets(self):
        self.path.write_text('{"options": "broken"}', encoding="utf-8")
        self.assertEqual(len(custom_options.load()), len(custom_options.PRESETS))

    def test_game_options_keep_their_app_id_and_reject_bad_ones(self):
        saved = custom_options.save([{"id": "game-1", "name": "Skip", "app_id": "632360", "definitions": ["-skipintro"]},
                                     {"id": "global-1", "name": "Overlay", "definitions": ["MANGOHUD=1"]}])
        self.assertEqual(saved[0]["app_id"], "632360")
        self.assertNotIn("app_id", saved[1])
        for app_id in ("../1", 42, "", "１２"):
            with self.assertRaises(ValueError):
                custom_options.save([{"id": "x", "app_id": app_id, "definitions": ["-a"]}])

    def test_the_frame_generation_preset_is_where_the_installed_version_put_it(self):
        with tempfile.TemporaryDirectory() as home, patch.object(custom_options.decky, "DECKY_USER_HOME", home):
            def preset():
                return next(item for item in custom_options.load() if item.get("preset") == "lsfg")
            self.assertEqual((preset()["definitions"], preset()["other"]), (["~/.lsfg"], ["~/lsfg"]))
            Path(home, "lsfg").write_text("")  # Version 0.14 and earlier.
            self.assertEqual((preset()["definitions"], preset()["other"]), (["~/lsfg"], ["~/.lsfg"]))
            self.assertTrue(custom_options.installed_presets()["lsfg"])
            # A list saved then follows the update to 0.15, and nothing extra is stored.
            custom_options.save(custom_options.load())
            self.assertNotIn("other", self.path.read_text(encoding="utf-8"))
            Path(home, ".lsfg").write_text("")
            self.assertEqual(preset()["definitions"], ["~/.lsfg"])
            custom_options.save([{"id": "preset-lsfg", "preset": "lsfg", "definitions": ["~/my-lsfg"]}])
            self.assertEqual(custom_options.load(), [{"id": "preset-lsfg", "name": "", "definitions": ["~/my-lsfg"], "preset": "lsfg"}])

    def test_installed_presets_only_check_the_launcher_files(self):
        with tempfile.TemporaryDirectory() as home, patch.object(custom_options.decky, "DECKY_USER_HOME", home):
            launcher = Path(home, ".local/bin/mako-run")
            launcher.parent.mkdir(parents=True)
            launcher.write_text("#!/bin/sh\n")
            Path(home, "lsfg").mkdir()  # A folder is not the launcher file.
            installed = custom_options.installed_presets()
        self.assertEqual(installed, {"lsfg": False, "optiscaler": False, "optiscalerRemove": False, "mako": True})
