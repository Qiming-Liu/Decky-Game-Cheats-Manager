"""The launch record: the launch log is taken once, and trainer processes are found in /proc."""
from __future__ import annotations

import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest.mock import patch

import launch_check
import launcher
import plugin_settings


class LaunchCheckTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.proc = self.root / "proc"

    def process(self, pid, parent, comm, cmdline, environ=()):
        folder = self.proc / str(pid)
        folder.mkdir(parents=True)
        (folder / "comm").write_text(comm + "\n")
        (folder / "stat").write_text(f"{pid} ({comm}) S {parent} 0 0")
        (folder / "cmdline").write_bytes(b"\0".join(word.encode() for word in cmdline) + b"\0")
        (folder / "environ").write_bytes(b"\0".join(item.encode() for item in environ))

    def test_launch_log_is_read_once(self):
        log = self.root / ".gcm-launch.log"
        line = r"2026-11-10 starter: started Z:\t\训练器.exe as pid 40"
        log.write_bytes(f"{line}\r\n\r\n".encode())
        self.assertEqual(launch_check.take_lines([log, log, self.root / "missing"]), [line])
        self.assertEqual(log.read_bytes(), b"")
        self.assertEqual(launch_check.take_lines([log]), [])

    def test_trainers_are_found_with_their_steam_ids(self):
        self.process(10, 1, "reaper", ["reaper", "SteamLaunch", "AppId=413150", "--", "proton"])
        self.process(20, 10, "Trainer.exe", [r"Z:\trainers\Trainer.exe"],
                     ["SteamAppId=413150", "XAUTHORITY=/run/secret", "HOME=/home/deck"])
        # The starter's watch names the trainer too; it is not a trainer.
        self.process(21, 10, "gcm-start.exe", [r"Z:\t\.gcm-start.exe", "--watch", "20", r"Z:\trainers\Trainer.exe"])
        self.process(30, 1, "Trainer.exe", [r"Z:\other\trainer.exe"])
        found = launch_check.find_processes(["/home/deck/trainers/Trainer.exe"], self.proc)
        self.assertEqual([(item["pid"], item["reaper"]) for item in found], [("20", "413150"), ("30", None)])
        self.assertEqual(found[0]["environment"], {"SteamAppId": "413150", "XAUTHORITY": "/run/secret"})
        described = launch_check._describe(found[0])
        self.assertEqual(described, "trainer.exe pid 20: SteamAppId=413150; reaper AppId=413150")

    def test_a_launcher_that_never_ran_is_reported(self):
        with patch.object(launch_check, "log_files", return_value=[self.root / ".gcm-launch.log"]), \
                patch.object(launch_check, "find_processes", return_value=[]), \
                patch.object(launch_check, "steam_launches", return_value=["413150"]), \
                patch.object(launch_check, "_taken_at", float("-inf")), \
                self.assertLogs(level="WARNING") as logs:
            launch_check.check("413150", ["/t/Trainer.exe"], "GE-Proton11-11")
        self.assertIn("the launcher left no record", logs.output[0])
        self.assertIn("no trainer process runs (trainer.exe)", logs.output[1])

    def test_nothing_is_warned_about_a_start_that_went_as_it_should(self):
        log = self.root / ".gcm-launch.log"
        with patch.object(launch_check, "log_files", return_value=[log]), \
                patch.object(launch_check, "find_processes", return_value=[]), \
                patch.object(launch_check, "steam_launches", return_value=[]), \
                patch.object(launch_check, "_taken_at", float("-inf")), \
                self.assertNoLogs(level="WARNING"):
            # The command names the trainer itself, and the game was closed again.
            launch_check.check("1", ["/t/Trainer.exe"], "", through_launcher=False)
            # One start, checked under the shortcut's ID and the game's own.
            log.write_text("starter: started Trainer.exe")
            launch_check.check("2", ["/t/Trainer.exe"], "")
            launch_check.check("3", ["/t/Trainer.exe"], "")

    def test_lines_of_an_earlier_start_are_not_taken_for_this_games(self):
        lines = ["x launcher: started", "x starter: old", "y launcher: started", "y starter: new"]
        self.assertEqual(launch_check.split_starts(lines), (lines[:2], lines[2:]))
        self.assertEqual(launch_check.split_starts(["starter: only"]), ([], ["starter: only"]))
        self.assertIn(f'{launch_check.STARTED}>>', launcher._render(plugin_settings.DEFAULTS))

    def test_running_games_are_read_from_steams_reapers(self):
        self.process(10, 1, "reaper", ["reaper", "SteamLaunch", "AppId=413150", "--", "proton"])
        self.process(11, 1, "steam", ["steam"])
        self.assertEqual(launch_check.steam_launches(self.proc), ["413150"])

    def test_a_game_started_again_at_once_is_checked_for_its_new_start_only(self):
        checked = []
        with patch.object(launch_check, "WATCH_SECONDS", 0.3), patch.object(launch_check, "_watching", {}), \
                patch.object(launch_check, "_stop", threading.Event()), \
                patch.object(launch_check, "check", side_effect=lambda app, programs, *_: checked.append((app, programs))), \
                patch.object(launch_check.plugin_settings, "load", return_value={}):
            launch_check.watch("10", ["old.ct"])
            launch_check.watch("20", ["other.exe"])
            launch_check.watch("10", ["new.exe"])
            self.assertTrue(launch_check.busy())
            time.sleep(0.8)
            self.assertFalse(launch_check.busy())
        self.assertEqual(sorted(checked), [("10", ["new.exe"]), ("20", ["other.exe"])])


if __name__ == "__main__":
    unittest.main()
