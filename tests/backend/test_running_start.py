"""Starting a program beside a game that already runs."""
from __future__ import annotations

import os
import tempfile
import time
import unittest
from pathlib import Path
from unittest.mock import patch

import running_start


class RunningStartTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.proc = self.root / "proc"
        self.program = self.root / "Trainer.exe"
        self.program.write_bytes(b"MZ")
        library = self.root / "library"
        library.mkdir()
        (library / ".gcm-start.exe").write_bytes(b"MZ")
        wine = self.root / "Proton" / "files" / "bin" / "wine"
        wine.parent.mkdir(parents=True)
        wine.write_text("")
        self.wine = str(wine)
        self.process(10, 1, "reaper", [b"reaper", b"SteamLaunch", b"AppId=620"], {})
        # Proton's script names the game as well and may use more memory than it.
        self.process(15, 10, "python3", [b"python3", b"/x/proton", b"waitforexitandrun", b"/g/Game.exe"], {}, pages=900)
        self.process(20, 15, "Game.exe", [rb"Z:\g\Game.exe"],
                     {"PATH": f"/nowhere:{wine.parent}:/usr/bin", "WINEPREFIX": "/pfx", "WINESERVERSOCKET": "9"})
        self.namespaces("self", "host")
        self.namespaces("20", "game")
        for target, value in (("launcher.script", {"path": str(library / ".gcm.bat")}), ("launch_check.log_files", []),
                              ("steam_library._steam_root", str(self.root / "steam"))):
            patcher = patch(f"running_start.{target}", return_value=value)
            patcher.start()
            self.addCleanup(patcher.stop)

    def process(self, pid, parent, comm, command, environment, pages=50):
        folder = self.proc / str(pid)
        folder.mkdir(parents=True)
        (folder / "comm").write_text(comm + "\n")
        (folder / "stat").write_text(f"{pid} ({comm}) S {parent} 0 0")
        (folder / "cmdline").write_bytes(b"\0".join(command) + b"\0")
        (folder / "environ").write_bytes(b"".join(f"{key}={value}\0".encode() for key, value in environment.items()))
        (folder / "statm").write_text(f"100 {pages}")
        (folder / "root").symlink_to("/")

    def namespaces(self, pid, name):
        folder = self.proc / pid / "ns"
        folder.mkdir(parents=True)
        for kind in ("mnt", "user"):
            (folder / kind).symlink_to(f"{kind}:[{name}]")

    def start(self, code="0", path=None):
        with patch.object(running_start, "_run", return_value=code) as run:
            running_start.start("620", str(path or self.program), self.proc)
        return run.call_args.args

    def test_the_program_runs_in_the_games_container_and_environment(self):
        reaper = self.root / "steam" / "ubuntu12_32" / "reaper"
        reaper.parent.mkdir(parents=True)
        reaper.write_text("")
        reaper.chmod(0o755)
        command, environment = self.start()
        self.assertEqual(command[:4], [str(reaper), "SteamLaunch", "AppId=620", "--"])
        # What is left under the reaper ends with the game's own reaper.
        self.assertEqual(command[4:8], ["/bin/sh", "-c", running_start._REPORT_AND_END, "10"])
        self.assertEqual(command[9:15], ["-t", "20", "-U", "--preserve-credentials", "-m", "--"])
        self.assertEqual(command[15], self.wine)
        self.assertTrue(command[16].endswith(".gcm-start.exe"))
        self.assertTrue(command[17].endswith("Trainer.exe"))
        self.assertEqual(environment[b"WINEPREFIX"], b"/pfx")
        self.assertEqual(environment[b"GCM_GAME_RUNNING"], b"1")
        self.assertNotIn(b"WINESERVERSOCKET", environment)

    def test_the_plugin_log_keeps_what_earlier_starts_left_apart(self):
        log = self.root / "launch.log"
        log.write_text("this morning's start\n")
        with patch.object(running_start.launch_check, "log_files", return_value=[log]), \
                patch.object(running_start, "_run", side_effect=lambda *_: log.write_text("this start\n") and "0"), \
                self.assertLogs(running_start.decky.logger, "INFO") as logged:
            running_start.start("620", str(self.program), self.proc)
        self.assertEqual([record.getMessage() for record in logged.records],
                         ["Earlier trainer launch: this morning's start", "Start beside the running game: this start"])

    def test_without_steams_reaper_nothing_is_ended(self):
        command, _ = self.start()
        self.assertEqual(command[:4], ["/bin/sh", "-c", running_start._REPORT, "10"])

    def test_an_arm_client_has_a_reaper_of_its_own(self):
        for folder in ("ubuntu12_32", "steamrtarm64"):
            reaper = self.root / "steam" / folder / "reaper"
            reaper.parent.mkdir(parents=True)
            reaper.write_text("")
            reaper.chmod(0o755)
        for arm, folder in ((True, "steamrtarm64"), (False, "ubuntu12_32")):
            with self.subTest(folder), patch.object(running_start.table_scan, "arm_device", return_value=arm):
                self.assertEqual(Path(self.start()[0][0]).parent.name, folder)

    def test_android_has_no_user_namespaces_and_no_container(self):
        # DroidDeck: every start beside a game ended in "gameNotReady".
        for pid in ("self", "20"):
            (self.proc / pid / "ns" / "user").unlink()
        command, _ = self.start()
        self.assertEqual(command[:5], ["/bin/sh", "-c", running_start._REPORT, "10", self.wine])

    def cheat_engine(self, attach=True, path="/l/Cheat Engine 1/Cheat Engine.exe"):
        with patch.object(running_start.cheat_engine, "status", return_value={"path": path}), \
                patch.object(running_start.plugin_settings, "load", return_value={"auto_attach": attach}), \
                patch.object(running_start, "_run", return_value="0") as run:
            self.assertEqual(running_start.start_cheat_engine("620", self.proc), path)
        return run.call_args.args

    def test_cheat_engine_opens_without_a_table_and_with_the_game(self):
        command, environment = self.cheat_engine()
        # Through the launcher script, which answers its first questions.
        self.assertTrue(command[-4].endswith("\\library\\.gcm.bat"), command)
        self.assertEqual(command[-3:], ["--ce", "Cheat Engine 1\\Cheat Engine.exe", "--alone"])
        self.assertEqual(environment[b"GCM_ATTACH"], b"Game.exe")
        self.assertEqual(environment[b"GCM_GAME_RUNNING"], b"1")

    def test_a_trainer_bigger_than_the_game_is_not_taken_for_it(self):
        # It has the game's Steam ID too, and a table's Cheat Engine leaves its variables behind.
        self.process(30, 15, "Big Trainer.exe", [rb"Z:\home\deck\DeckyGCM\Big Trainer.exe"],
                     {"PATH": "/nowhere", "SteamAppId": "620", "GCM_TABLE": "x.ct"}, pages=5000)
        (self.proc / "20" / "environ").write_bytes((self.proc / "20" / "environ").read_bytes() + b"GCM_TABLE=x.ct\0")
        for known in ("session", "beside"):
            with self.subTest(known), patch.dict(running_start.trainer_events._sessions, clear=True), \
                    patch.dict(running_start.trainer_events._beside_programs, clear=True):
                if known == "session":
                    running_start.trainer_events.begin("620", ["/home/deck/DeckyGCM/Big Trainer.exe"])
                else:
                    running_start.trainer_events.beside("620", program="/home/deck/DeckyGCM/Big Trainer.exe")
                environment = self.cheat_engine()[1]
                self.assertEqual(environment[b"GCM_ATTACH"], b"Game.exe")
                self.assertEqual(environment[b"WINEPREFIX"], b"/pfx")
                self.assertNotIn(b"GCM_TABLE", environment)

    def test_what_a_started_program_opens_is_not_taken_for_the_game(self):
        # A .bat opened Notepad, which takes more memory than a small game and has a name nobody knows.
        self.process(30, 15, "notepad.exe", [rb"C:\windows\notepad.exe"],
                     {"PATH": "/nowhere", "SteamAppId": "620", "GCM_TRAINER": "1"}, pages=5000)
        self.assertEqual(self.cheat_engine()[1][b"GCM_ATTACH"], b"Game.exe")
        self.assertEqual(self.start()[1][b"GCM_TRAINER"], b"1")
        # A mod's launcher may have opened the game itself: then it is all there is.
        mark = running_start.game_environment.TRAINER_MARK + b"\0"
        (self.proc / "20" / "environ").write_bytes((self.proc / "20" / "environ").read_bytes() + mark)
        (self.proc / "30" / "cmdline").write_bytes(b"explorer.exe\0")
        self.assertEqual(self.cheat_engine()[1][b"GCM_ATTACH"], b"Game.exe")

    def test_a_started_program_that_ended_is_gone(self):
        # Left as a zombie it counts as running, and what waits for it stays for ever.
        popen, children = running_start.subprocess.Popen, []
        with patch.object(running_start.subprocess, "Popen",
                          side_effect=lambda *args, **kwargs: children.append(popen(*args, **kwargs)) or children[-1]):
            self.assertEqual(running_start._run(["/bin/sh", "-c", "echo 0"], dict(os.environb)), "0")
        for _ in range(100):
            if not os.path.exists(f"/proc/{children[0].pid}"):
                break
            time.sleep(0.02)
        self.assertFalse(os.path.exists(f"/proc/{children[0].pid}"))

    def test_the_player_can_turn_attaching_off(self):
        self.assertNotIn(b"GCM_ATTACH", self.cheat_engine(attach=False)[1])

    def test_why_cheat_engine_did_not_start(self):
        with self.assertRaisesRegex(ValueError, "cheat_engine_missing"):
            self.cheat_engine(path="")
        with self.assertRaisesRegex(ValueError, "invalid_app_id"):
            running_start.start_cheat_engine("x", self.proc)

    def test_a_script_opens_as_explorer_would(self):
        script = self.root / "run.bat"
        script.write_text("")
        self.assertEqual(self.start(path=script)[0][-3:], ["start", "/unix", str(script)])

    def test_why_nothing_started(self):
        table = self.root / "a.ct"
        table.write_text("")
        for app_id, path, reason in (("620", self.root / "gone.exe", "unknownFile"), ("620", table, "executableRequired"),
                                     ("999", self.program, "gameNotReady"), ("x", self.program, "invalid_app_id")):
            with self.subTest(reason), self.assertRaisesRegex(ValueError, reason):
                running_start.start(app_id, str(path), self.proc)
        with self.assertRaisesRegex(ValueError, "startFailed"):
            self.start(code="1")
        self.start(code=None)  # Slow, but it may still open.

    def test_the_exit_code_arrives_while_the_program_still_runs(self):
        environment = {b"PATH": os.fsencode(os.environ.get("PATH", "/usr/bin:/bin"))}
        begun = time.monotonic()
        code = running_start._run(["/bin/sh", "-c", running_start._REPORT + "; exec >/dev/null; sleep 3", "sh", "/bin/sh", "-c", "exit 7"], environment)
        self.assertEqual(code, "7")
        self.assertLess(time.monotonic() - begun, 2)


if __name__ == "__main__":
    unittest.main()
