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

    def test_without_steams_reaper_nothing_is_ended(self):
        command, _ = self.start()
        self.assertEqual(command[:4], ["/bin/sh", "-c", running_start._REPORT, "10"])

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
