"""Proton's log: who wrote PROTON_LOG, what the export takes along, and the build-dependent default."""
from __future__ import annotations

import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import plugin_log
import plugin_settings
import proton_log
from library_storage import read_json


class ProtonLogTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)

    def test_ownership_is_remembered_per_game(self):
        with patch.object(proton_log, "PATH", str(self.root / "proton_log.json")):
            self.assertFalse(proton_log.owned("10"))
            proton_log.set_owned("10", True)
            proton_log.set_owned("20", True)
            proton_log.set_owned("10", False)
            self.assertFalse(proton_log.owned("10"))
            self.assertTrue(proton_log.owned("20"))
            with self.assertRaises(ValueError):
                proton_log.set_owned("../x", True)

    def test_a_day_old_logs_the_plugin_caused_are_deleted_and_no_others(self):
        home, hour = self.root / "home", 3600
        home.mkdir()
        now = 1_000_000_000
        def log(name, hours):
            (home / name).write_text("x", encoding="utf-8")
            os.utime(home / name, (now - hours * hour,) * 2)
        def at(hours):
            return patch.object(proton_log.time, "time", return_value=now - hours * hour)
        def left():
            return {file.name for file in home.iterdir()}
        shortcut = 3216377338
        log("steam-10.log", 25)
        log(f"steam-{shortcut << 32 | 0x02000000}-cachyos-11.0.log", 25)
        log("steam-20.log", 23)
        log("steam-30.log", 90)  # the player's, from before the plugin's
        log("steam-40.log", 30)  # the player's, from after the plugin's was taken out
        log("steam-50.log", 60)  # the plugin's was taken out since
        log("steam-60.log", 25)  # still runs
        log("steam-70.log", 25)  # never the plugin's
        log("notes.log", 90)
        (home / "steam-10-link.log").symlink_to(home / "notes.log")
        os.utime(home / "steam-10-link.log", (now - 25 * hour,) * 2, follow_symlinks=False)
        with patch.object(proton_log, "PATH", str(self.root / "proton_log.json")), \
                patch.object(proton_log.launch_check, "steam_launches", return_value=[]) as running:
            with at(80):
                for app in ("10", str(shortcut), "20", "30", "40", "50", "60"):
                    proton_log.set_owned(app, True)
            with at(50):
                proton_log.set_owned("40", False)
                proton_log.set_owned("50", False)
            running.return_value = ["60"]
            with at(0):
                before = left()
                proton_log.clean(home)
                self.assertEqual(before - left(), {"steam-10.log", f"steam-{shortcut << 32 | 0x02000000}-cachyos-11.0.log", "steam-50.log"})
                self.assertTrue(proton_log.owned("10"), "the next start of the game writes a log again")
                self.assertNotIn("50", read_json(str(self.root / "proton_log.json"))["spans"])

    def test_a_log_that_grew_after_its_trainer_was_turned_off_is_deleted_too(self):
        log, now = self.root / "steam-10.log", 1_000_000_000
        log.write_text("x", encoding="utf-8")
        with patch.object(proton_log, "PATH", str(self.root / "proton_log.json")), \
                patch.object(proton_log.time, "time", return_value=now) as clock, \
                patch.object(proton_log.launch_check, "steam_launches", return_value=["10"]) as running:
            proton_log.set_owned("10", True)
            proton_log.set_owned("10", False)
            os.utime(log, (now + 600,) * 2)
            running.return_value = []
            clock.return_value = now + 700
            self.assertEqual(proton_log.clean(self.root), [])
            clock.return_value = now + 90000
            self.assertEqual(proton_log.clean(self.root), ["steam-10.log"])

    def test_games_turned_on_by_an_earlier_build_are_cleaned_too(self):
        path, log = self.root / "proton_log.json", self.root / "steam-10.log"
        path.write_text('{"apps": ["10"]}', encoding="utf-8")
        log.write_text("x", encoding="utf-8")
        os.utime(log, (1, 1))
        with patch.object(proton_log, "PATH", str(path)), patch.object(proton_log.launch_check, "steam_launches", return_value=[]):
            self.assertEqual(proton_log.clean(self.root), ["steam-10.log"])

    def test_export_appends_the_end_of_the_newest_proton_logs_as_they_are(self):
        home = self.root / "home"
        home.mkdir()
        old, new = home / "steam-10.log", home / "steam-20-cachyos-11.0-20261015-slr.log"
        old.write_text("old\n", encoding="utf-8")
        new.write_text("".join(f"/home/deck line {index}\n" for index in range(1500)), encoding="utf-8")
        (home / "steam-other.log").write_text("not proton\n", encoding="utf-8")
        os.utime(old, (1, 1))
        log = plugin_log.PluginLog(self.root / "logs", "deckygcm")
        (self.root / "logs").mkdir()
        (self.root / "logs" / "deckygcm.log").write_text("plugin\n", encoding="utf-8")
        path = log.export(home, home, proton_log.sections(home))
        text = (home / path.removeprefix("~/")).read_text(encoding="utf-8")
        self.assertTrue(text.startswith("plugin\n"))
        self.assertLess(text.index("~/steam-20-cachyos-11.0-20261015-slr.log"), text.index("~/steam-10.log"))
        self.assertNotIn("line 499\n", text)
        self.assertIn("/home/deck line 500\n", text)
        self.assertIn("/home/deck line 1499\n", text)
        self.assertNotIn("not proton", text)


class ProtonLogSettingTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.path = Path(temporary.name) / "settings.json"
        patcher = patch.object(plugin_settings, "PATH", str(self.path))
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_only_a_chosen_value_is_saved_so_the_default_follows_the_build(self):
        with patch.dict(plugin_settings.DEFAULTS, {"proton_log": True}):
            self.assertTrue(plugin_settings.load()["proton_log"])
            plugin_settings.update({"allow_multiple": True})
            self.assertNotIn("proton_log", read_json(str(self.path)))
        with patch.dict(plugin_settings.DEFAULTS, {"proton_log": False}):
            self.assertFalse(plugin_settings.load()["proton_log"])
            plugin_settings.update({"proton_log": True})
            plugin_settings.update({"launch_delay": 5})
            self.assertIs(read_json(str(self.path))["proton_log"], True)


if __name__ == "__main__":
    unittest.main()
