"""Finding the game's window among the trainers' (values seen on a ROG Xbox Ally X, 2026-11-21)."""
from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import game_window


class GameWindowTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.proc = Path(temporary.name)

    def process(self, pid, words, pages, app="2211630218"):
        folder = self.proc / str(pid)
        folder.mkdir()
        (folder / "environ").write_bytes(f"HOME=/home/deck\0SteamGameId={app}\0".encode())
        (folder / "cmdline").write_bytes("\0".join(words).encode() + b"\0")
        (folder / "statm").write_bytes(f"{pages * 2} {pages} 0 0 0 0 0".encode())

    def test_game_window_is_found_and_a_trainer_in_front_is_noticed(self):
        self.process(26632, [r"Z:\home\deck\DeckyGCM\CE\cheatengine-x86_64-SSE4-AVX2.exe", r"Z:\t\Table.ct"], 900)
        self.process(26611, [r"Z:\home\deck\Games\Sekiro\sekiro.exe"], 800)
        self.process(26700, [r"Z:\home\deck\Games\Sekiro\Launcher.exe"], 50)
        self.process(26800, [r"Z:\home\deck\DeckyGCM\Sekiro Trainer\Trainer.exe"], 300)
        seen = {
            "GAMESCOPE_FOCUSED_WINDOW": [41943045],
            "GAMESCOPE_FOCUSABLE_WINDOWS": [41943045, 2211630218, 26632, 37748737, 2211630218, 26611,
                                            37748990, 2211630218, 26700, 37749000, 2211630218, 26800,
                                            31457333, 769, 22608],
        }
        programs = ["/home/deck/DeckyGCM/[CT] Sekiro/Table.ct", "/home/deck/DeckyGCM/Sekiro Trainer/Trainer.exe"]
        read = lambda display: seen if display == ":0" else {}
        dialogs = set()
        describe = lambda display, window: {"name": "", "dialog": display == ":0" and window in dialogs}
        windows = lambda app: game_window.windows(app, programs, self.proc, read, describe)
        trainers = [37749000, 41943045]
        self.assertEqual(windows("2211630218"),
                         {"game": 37748737, "focused": 41943045, "trainer_in_front": True, "dialog_in_front": False,
                          "hidden_dialog": 0, "trainer_windows": trainers})
        # Cheat Engine asking something (a table's question) stays in front.
        dialogs.add(41943045)
        self.assertEqual(windows("2211630218"),
                         {"game": 37748737, "focused": 41943045, "trainer_in_front": False, "dialog_in_front": True,
                          "hidden_dialog": 0, "trainer_windows": trainers})
        seen["GAMESCOPE_FOCUSED_WINDOW"] = [37748737]
        self.assertFalse(windows("2211630218")["trainer_in_front"])
        # Another app's windows, or no gamescope at all, give nothing to switch to.
        self.assertEqual(windows("42")["game"], 0)
        self.assertEqual(game_window.windows("42", programs, self.proc, lambda display: {}, describe),
                         {"game": 0, "focused": 0, "trainer_in_front": False, "dialog_in_front": False,
                          "hidden_dialog": 0, "trainer_windows": []})

    def test_a_trainers_message_box_behind_its_window_is_found(self):
        # Values seen on the ROG, 2026-11-24: a FLiNG trainer's "game not found" box
        # stayed behind the trainer, and the trainer ignored every tap.
        self.process(129735, [r"Z:\home\deck\Games\God of War\GoW.exe"], 900)
        self.process(129723, [r"Z:\home\deck\DeckyGCM\GTA\Trainer.exe"], 100)
        self.process(129800, [r"Z:\home\deck\DeckyGCM\GTA\Other.exe"], 100)
        seen = {
            "GAMESCOPE_FOCUSED_WINDOW": [29360138],
            "GAMESCOPE_FOCUSABLE_WINDOWS": [29360139, 2211630218, 129723, 41943041, 2211630218, 129735,
                                            29360138, 2211630218, 129723],
        }
        programs = ["/home/deck/DeckyGCM/GTA/Trainer.exe", "/home/deck/DeckyGCM/GTA/Other.exe"]
        dialogs = {29360139}
        owners = {29360139: 129723, 29360138: 129723, 41943041: 129735, 29360100: 129800}

        def describe(display, window):
            # gamescope's lists are on :0, the windows on :1; :0 has unrelated
            # windows with the same IDs (Steam's own, process 3000).
            if display == ":1":
                return {"name": "", "dialog": window in dialogs, "pid": owners.get(window, 0)}
            return {"name": "", "dialog": window == 29360138, "pid": 3000}

        read = lambda display: seen if display == ":0" else {}
        windows = lambda: game_window.windows("2211630218", programs, self.proc, read, describe)
        result = windows()
        self.assertEqual((result["trainer_in_front"], result["hidden_dialog"], result["trainer_windows"]),
                         (True, 29360139, [29360138, 29360139]))
        # The focused trainer's own dialog comes before another trainer's.
        seen["GAMESCOPE_FOCUSABLE_WINDOWS"] = [29360100, 2211630218, 129800] + seen["GAMESCOPE_FOCUSABLE_WINDOWS"]
        dialogs.add(29360100)
        self.assertEqual(windows()["hidden_dialog"], 29360139)
        # Shown, or with the game in front, there is nothing to bring forward.
        seen["GAMESCOPE_FOCUSED_WINDOW"] = [29360139]
        self.assertEqual((windows()["dialog_in_front"], windows()["hidden_dialog"]), (True, 0))
        seen["GAMESCOPE_FOCUSED_WINDOW"] = [41943041]
        self.assertEqual(windows()["hidden_dialog"], 0)

    def test_an_ownerless_message_box_is_known_by_the_title_the_starter_saw(self):
        # Values seen on the ROG, 2026-11-29: the Dragon's Dogma trainer's "Error
        # Message" boxes have no owner, so X types them like any window.
        self.process(13521, [r"Z:\home\deck\Games\DDDA\DDDA.exe"], 900)
        self.process(13511, [r"Z:\home\deck\DeckyGCM\DDDA\Trainer.exe"], 100)
        seen = {"GAMESCOPE_FOCUSED_WINDOW": [33554442],
                "GAMESCOPE_FOCUSABLE_WINDOWS": [69206017, 3815847165, 13511, 33554442, 3815847165, 13511,
                                                41943041, 3815847165, 13521]}
        names = {69206017: "Error Message", 33554442: "Dragon's Dogma: Dark Arisen Trainer", 41943041: "DDDA"}
        owners = {69206017: 13511, 33554442: 13511, 41943041: 13521}
        describe = lambda display, window: {"name": names.get(window, ""), "dialog": False, "pid": owners.get(window, 0)}
        read = lambda display: seen if display == ":0" else {}
        windows = lambda boxes: game_window.windows("3815847165", ["/home/deck/DeckyGCM/DDDA/Trainer.exe"], self.proc,
                                                    read, describe, boxes)
        self.assertEqual(windows(frozenset())["hidden_dialog"], 0)
        self.assertEqual(windows(frozenset({"Error Message"}))["hidden_dialog"], 69206017)
        seen["GAMESCOPE_FOCUSED_WINDOW"] = [69206017]
        self.assertEqual(windows(frozenset({"Error Message"}))["dialog_in_front"], True)

    def test_processes_are_ranked_window_first_then_steams_program_then_memory(self):
        app = "42"
        none = lambda display: {}
        self.assertEqual(game_window.candidates(app, [], self.proc, none), [])
        self.process(10, ["reaper", "SteamLaunch", "AppId=42", "--", "proton", "waitforexitandrun", "/g/Launcher.exe"], 10, app)
        self.process(11, [r"C:\windows\system32\steam.exe", r"Z:\g\Launcher.exe"], 30, app)
        self.process(12, [r"Z:\g\Launcher.exe"], 50, app)
        self.process(13, [r"Z:\g\Game-Win64-Shipping.exe", "-dx12"], 800, app)
        self.process(14, [r"Z:\g\CrashReporter.exe"], 900, app)
        self.process(15, [r"Z:\l\CE\cheatengine-x86_64.exe", r"Z:\t\Table.CT"], 5000, app)
        self.process(16, [r"Z:\l\Trainer\Trainer.exe"], 3000, app)
        self.process(17, [r"C:\windows\system32\explorer.exe", "/desktop"], 70, app)
        self.process(18, [r"Z:\other\Other.exe"], 9000, "7")
        programs = ["/l/Trainer/Trainer.exe", "/l/CT/Table.CT"]
        # Without gamescope: Steam's own program first, then by memory.
        names = [row["name"] for row in game_window.candidates(app, programs, self.proc, none)]
        self.assertEqual(names, ["Launcher.exe", "CrashReporter.exe", "Game-Win64-Shipping.exe"])
        # The process whose window gamescope lists comes first, whatever its size.
        seen = {"GAMESCOPE_FOCUSED_WINDOW": [5], "GAMESCOPE_FOCUSABLE_WINDOWS": [5, 42, 15, 6, 42, 13]}
        rows = game_window.candidates(app, programs, self.proc, lambda display: seen if display == ":0" else {})
        self.assertEqual([row["name"] for row in rows], ["Game-Win64-Shipping.exe", "Launcher.exe", "CrashReporter.exe"])
        self.assertEqual((rows[0]["window"], rows[1]["launched"], rows[0]["memory"]), (True, True, 800 * 4096 // 1048576))
        with self.assertRaises(ValueError):
            game_window.candidates("", programs, self.proc, none)

    def test_a_non_steam_shortcuts_processes_are_found_by_its_app_id(self):
        # As seen on the ROG: a shortcut's SteamGameId is the 64-bit game ID, SteamAppId the app ID.
        folder = self.proc / "27667"
        folder.mkdir()
        (folder / "environ").write_bytes(b"STEAM_COMPAT_APP_ID=0\0SteamAppId=2211630218\0SteamGameId=9498879457188904960\0")
        (folder / "cmdline").write_bytes(b"Z:\\home\\deck\\Games\\Sekiro\\sekiro.exe\0")
        (folder / "statm").write_bytes(b"400 200 0 0 0 0 0")
        names = [row["name"] for row in game_window.candidates("2211630218", [], self.proc, lambda display: {})]
        self.assertEqual(names, ["sekiro.exe"])
        # The shortcut's SteamGameId alone still finds it.
        (folder / "environ").write_bytes(b"SteamGameId=9498879457188904960\0")
        self.assertEqual(len(game_window.candidates("2211630218", [], self.proc, lambda display: {})), 1)

    def test_cheat_engines_own_list_is_ranked_with_what_linux_knows(self):
        # Cheat Engine's list as seen inside Proton on the VM, plus a game and a trainer.
        reported = [
            {"pid": 48, "name": "services.exe", "window": False}, {"pid": 32, "name": "steam.exe", "window": True},
            {"pid": 424, "name": "cheatengine-x86_64-SSE4-AVX2.exe", "window": True},
            {"pid": 352, "name": "Game-Win64-Shipping.exe", "window": False},
            {"pid": 360, "name": "Launcher.exe", "window": True},
            {"pid": 380, "name": "Trainer.exe", "window": True},
            {"pid": 390, "name": "CrashReporter.exe", "window": False},
            {"pid": "x", "name": "Bad.exe"}, "junk",
        ]
        app = "42"
        self.process(13, [r"Z:\g\Game-Win64-Shipping.exe"], 800, app)
        self.process(12, [r"Z:\g\Launcher.exe"], 50, app)
        self.process(14, [r"Z:\g\CrashReporter.exe"], 900, app)
        seen = {"GAMESCOPE_FOCUSABLE_WINDOWS": [6, 42, 13]}
        rows = game_window.rank(reported, app, ["/l/Trainer/Trainer.exe"], self.proc,
                                lambda display: seen if display == ":0" else {})
        # gamescope's window wins over Cheat Engine's own window hint; then memory.
        self.assertEqual([(row["pid"], row["name"]) for row in rows],
                         [(352, "Game-Win64-Shipping.exe"), (360, "Launcher.exe"), (390, "CrashReporter.exe")])
        self.assertTrue(rows[1]["window"])


if __name__ == "__main__":
    unittest.main()
