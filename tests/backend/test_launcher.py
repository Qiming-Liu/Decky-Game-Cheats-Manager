"""The shared launcher script and the settings that shape it."""
from __future__ import annotations

import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import launcher
import plugin_settings
import cheat_engine
import library_settings
import library_storage
import trainer_library


class LauncherTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.library = self.root / "library"
        for target, name, value in ((launcher, "LEGACY_PATH", str(self.root / "launch.bat")),
                                    (launcher, "STARTER", str(self.root / "plugin/bin/gcm-start.exe")),
                                    (launcher, "PIPE_WAIT", str(self.root / "plugin/bin/gcm-pipewait.dll")),
                                    (launcher, "CE_CONTEXT", str(self.root / "plugin/bin/gcm-ce-context.dll")),
                                    (launcher, "ALIAS", str(self.root / "data/library")),
                                    (library_settings, "SETTINGS_PATH", str(self.root / "library.json")),
                                    (library_settings, "DEFAULT_DIRECTORY", str(self.library)),
                                    (plugin_settings, "PATH", str(self.root / "settings.json"))):
            patcher = patch.object(target, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)

    def read(self):
        return Path(launcher.script()["path"]).read_bytes().decode("ascii")

    def test_script_lives_in_the_library_and_the_old_one_stays(self):
        result = launcher.script()
        self.assertEqual(result, {"path": str(self.library.resolve() / ".gcm.bat"),
                                  "legacy": [str(self.root / "launch.bat")]})
        self.assertEqual((self.root / "launch.bat").read_bytes(), Path(result["path"]).read_bytes())
        # Hidden, so the library does not list it as a trainer.
        self.assertEqual(trainer_library.scan()["trainers"], [])
        # Without a writable library, new launch options use the old place.
        with patch.object(library_settings, "DEFAULT_DIRECTORY", str(self.root / "launch.bat" / "x")):
            self.assertEqual(launcher.script(), {"path": str(self.root / "launch.bat"), "legacy": []})

    def test_pollers_get_the_paths_without_writing_anything(self):
        self.assertEqual(launcher.paths(), {"path": str(self.library.resolve() / ".gcm.bat"),
                                            "legacy": [str(self.root / "launch.bat")]})
        self.assertFalse((self.root / "launch.bat").exists())
        self.assertFalse(self.library.exists())

    def test_relative_programs_start_from_the_script_folder(self):
        self.assertIn('if not "%GCM_PROGRAM:~1,1%"==":" set "GCM_PROGRAM=%~dp0%GCM_PROGRAM_NAME%"\r\n', self.read())

    def test_the_space_before_an_argument_is_taken_off(self):
        text = self.read()
        for name, argument in (("GCM_PROGRAM", 1), ("GCM_CE", 2)):
            self.assertIn(f'set "{name}=%~{argument}"\r\nif "%{name}:~0,1%"==" " set "{name}=%{name}:~1%"\r\n'
                          f'set "{name}_NAME=%{name}%"\r\n', text)

    def test_nothing_starts_once_the_plugin_is_uninstalled(self):
        with patch.object(launcher, "PLUGIN_FILE", "/home/deck/homebrew/plugins/DeckyGCM/plugin.json"):
            plugins = "Z:\\home\\deck\\homebrew\\plugins"
            text = self.read()
            line = f'if exist "{plugins}\\*" if not exist "{plugins}\\DeckyGCM\\plugin.json" goto :eof\r\n'
            self.assertIn(line, text)
            self.assertLess(text.index(line), text.index("launcher: started"))
        # A path the ASCII script cannot name leaves the check out.
        with patch.object(launcher, "PLUGIN_FILE", "/home/\u7528\u6237/plugins/DeckyGCM/plugin.json"):
            self.assertNotIn("plugin.json", self.read())

    def test_script_follows_the_shared_settings(self):
        text = self.read()
        self.assertIn('start "" /d "%GCM_FOLDER%" "%GCM_PROGRAM%"\r\ngoto started\r\n', text)
        self.assertIn(':started\r\ngoto :eof', text)
        # Tables are handed to Cheat Engine, named by the --ce pair before the programs.
        self.assertIn('if not "%GCM_CE:~1,1%"==":" set "GCM_CE=%~dp0%GCM_CE_NAME%"\r\n', text)
        self.assertIn('if /i "%GCM_TYPE%"==".ct" goto table\r\n', text)
        self.assertIn(f'if not exist "%GCM_CE_DIR%{cheat_engine.MANAGED_MARKER}" goto started\r\n', text)
        # Cheat Engine is told the table, and where to log, by ASCII short paths.
        self.assertIn('for %%i in ("%GCM_PROGRAM%") do set "GCM_TABLE=%%~si"\r\n', text)
        self.assertIn('for %%i in ("%GCM_START%") do set "GCM_STARTER=%%~si"\r\n', text)
        # The bridge folder is in the library, by its short path, and for the first table only.
        self.assertIn('set "GCM_RUNTIME=%~dps0.gcm-runtime"\r\n', text)
        self.assertIn('if defined GCM_BRIDGED set "GCM_RUNTIME="\r\nset "GCM_BRIDGED=1"\r\n', text)
        self.assertIn('for %%i in ("%GCM_CE%") do set "GCM_LOG=%%~dpsiautorun\\decky_gcm.log"\r\n', text)
        self.assertIn('set "LANG=en_US"\r\nreg add "HKCU\\Software\\Cheat Engine\\ceshare" /v enabled /d 0 /f >nul 2>&1', text)
        # A library with an ASCII path is named by its short paths, with no link.
        self.assertIn('set "GCM_HOME="\r\n', text)
        self.assertFalse(Path(launcher.ALIAS).is_symlink())
        # The welcome question and the table Lua question are answered once; a later choice stays.
        for name in ("First Time User", "LuaScriptAction"):
            self.assertIn(f'reg query "HKCU\\Software\\Cheat Engine" /v "{name}" >nul 2>&1 || '
                          f'reg add "HKCU\\Software\\Cheat Engine" /v "{name}" /t REG_DWORD /d 0 /f >nul 2>&1\r\n', text)
        # A signed table is not handed over: the bridge opens it without its signature.
        self.assertIn('set "GCM_UNSIGN="\r\nif /i "%GCM_TYPE%"==".ct" findstr /m /c:"<Signature" "%GCM_PROGRAM%" '
                      '>nul 2>&1 && set "GCM_UNSIGN=1"\r\n', text)
        self.assertIn('if defined GCM_UNSIGN "%GCM_START%" --ce "%GCM_CE%" && goto started\r\n'
                      'if not defined GCM_UNSIGN "%GCM_START%" --ce "%GCM_CE%" "%GCM_PROGRAM%" && goto started\r\n'
                      'if errorlevel 2 goto started\r\n'
                      ':direct\r\nif defined GCM_UNSIGN start "" /d "%GCM_CE_DIR%" "%GCM_CE%"\r\n'
                      'if not defined GCM_UNSIGN start "" /d "%GCM_CE_DIR%" "%GCM_CE%" "%GCM_PROGRAM%"\r\n:started', text)
        # Without a table: the same preparations, and the exit code of the starter is the script's.
        self.assertIn('if "%~1"=="--alone" goto alone\r\n', text)
        alone = text.index(":alone\r\n")
        self.assertLess(alone, text.index('set "LANG='))
        self.assertLess(alone, text.index('set "GCM_STARTER='))
        self.assertIn('if defined GCM_ALONE "%GCM_START%" --ce "%GCM_CE%"\r\nif defined GCM_ALONE goto :eof\r\n', text)
        self.assertNotIn("ping", text)
        plugin_settings.update({"launch_delay": 10, "allow_multiple": True})
        text = self.read()
        self.assertIn("if not defined GCM_GAME_RUNNING ping -n 11 127.0.0.1 >nul", text)
        self.assertNotIn(':started\r\ngoto :eof', text)
        self.assertTrue(text.endswith("shift\r\ngoto next\r\n"))

    def test_a_library_without_an_ascii_path_is_named_through_a_link(self):
        library = self.root / "修改器"
        patcher = patch.object(library_settings, "DEFAULT_DIRECTORY", str(library))
        patcher.start()
        try:
            (self.root / "probe").symlink_to(self.root, target_is_directory=True)
        except OSError:
            self.skipTest("needs symbolic links")
        text = self.read()
        link = Path(launcher.ALIAS)
        self.assertEqual(link.resolve(), library.resolve())
        alias = "Z:" + str(link).replace("/", "\\") + "\\"
        self.assertIn(f'set "GCM_HOME={alias}"\r\nset "GCM_TRAINER=1"\r\n', text)
        # Cheat Engine starts through it, and everything Lua opens goes through it:
        # the bridge folder, the starter, the log, a library table.
        self.assertIn('if defined GCM_HOME if not "%GCM_CE:~1,1%"==":" set "GCM_CE=%GCM_HOME%%GCM_CE_NAME%"\r\n'
                      'if not "%GCM_CE:~1,1%"==":" set "GCM_CE=%~dp0%GCM_CE_NAME%"\r\n', text)
        self.assertIn('if defined GCM_HOME set "GCM_RUNTIME=%GCM_HOME%.gcm-runtime"\r\n', text)
        self.assertIn('if defined GCM_HOME set "GCM_STARTER=%GCM_HOME%.gcm-start.exe"\r\n', text)
        self.assertIn('if defined GCM_PROGRAM_HOME for %%i in ("%GCM_PROGRAM_HOME%") do set "GCM_TABLE=%%~si"', text)
        # The old place keeps the plain script; an ASCII library again drops the link.
        self.assertIn('set "GCM_HOME="\r\n', (self.root / "launch.bat").read_bytes().decode("ascii"))
        patcher.stop()
        launcher.script()
        self.assertFalse(link.is_symlink())

    def test_cheat_engine_speaks_chinese_only_when_steam_does(self):
        for steam, expected in (("schinese", "zh_CN"), ("tchinese", "zh_CN"), ("japanese", "en_US"), ("", "en_US")):
            with patch.object(launcher.steam_library, "language", return_value=steam):
                self.assertIn(f'set "LANG={expected}"\r\n', self.read())

    def test_exe_programs_use_the_starter_beside_the_script(self):
        text = self.read()
        self.assertIn('set "GCM_START=%~dp0.gcm-start.exe"', text)
        self.assertIn('if not exist "%GCM_START%" goto plain\r\n"%GCM_START%" "%GCM_PROGRAM%" && goto started\r\n'
                      'if errorlevel 2 goto started\r\n', text)
        # Every step is appended to the launch log beside the script.
        self.assertIn('echo %date% %time% launcher: started>>"%~dp0.gcm-launch.log"\r\n', text)
        copies = (self.root / ".gcm-start.exe", self.library / ".gcm-start.exe")
        self.assertFalse(any(copy.exists() for copy in copies))
        # Earlier versions' copy is removed.
        (self.root / "gcm-start.exe").write_bytes(b"MZ old")
        starter = self.root / "plugin/bin/gcm-start.exe"
        starter.parent.mkdir(parents=True)
        starter.write_bytes(b"MZ first")
        self.read()
        self.assertFalse((self.root / "gcm-start.exe").exists())
        self.assertEqual([copy.read_bytes() for copy in copies], [b"MZ first"] * 2)
        starter.write_bytes(b"MZ second")
        self.read()
        self.assertEqual([copy.read_bytes() for copy in copies], [b"MZ second"] * 2)
        starter.unlink()
        self.read()
        self.assertFalse(any(copy.exists() for copy in copies))

    def test_the_pipe_wait_library_sits_beside_the_starter(self):
        library = self.root / "plugin/bin/gcm-pipewait.dll"
        library.parent.mkdir(parents=True)
        library.write_bytes(b"MZ hook")
        self.read()
        copies = (self.root / ".gcm-pipewait.dll", self.library / ".gcm-pipewait.dll")
        self.assertEqual([copy.read_bytes() for copy in copies], [b"MZ hook"] * 2)
        library.unlink()
        self.read()
        self.assertFalse(any(copy.exists() for copy in copies))

    def test_the_context_adapter_is_updated_and_removed_with_the_starter(self):
        library = Path(launcher.CE_CONTEXT)
        library.parent.mkdir(parents=True)
        library.write_bytes(b"MZ context v1")
        copies = (self.root / launcher.CE_CONTEXT_NAME, self.library / launcher.CE_CONTEXT_NAME)
        self.read()
        self.assertEqual([copy.read_bytes() for copy in copies], [b"MZ context v1"] * 2)
        library.write_bytes(b"MZ context v2")
        self.read()
        self.assertEqual([copy.read_bytes() for copy in copies], [b"MZ context v2"] * 2)
        library.unlink()
        self.read()
        self.assertFalse(any(copy.exists() for copy in copies))

    def test_reset_restores_default_settings(self):
        plugin_settings.update({"launch_delay": 10, "skip_launcher_check": True})
        self.assertEqual(plugin_settings.reset(), plugin_settings.DEFAULTS)
        self.assertEqual(plugin_settings.load(), plugin_settings.DEFAULTS)

    def test_ignores_the_removed_auto_select_setting(self):
        Path(plugin_settings.PATH).write_text('{"auto_select": false, "allow_multiple": true}', encoding="utf-8")
        self.assertEqual(plugin_settings.load(), {**plugin_settings.DEFAULTS, "allow_multiple": True})

    def test_settings_reject_unknown_keys_and_values(self):
        self.assertEqual(plugin_settings.load(), plugin_settings.DEFAULTS)
        self.assertTrue(plugin_settings.DEFAULTS["auto_attach"])
        self.assertFalse(plugin_settings.update({"auto_attach": False})["auto_attach"])
        plugin_settings.reset()
        for changes in ({}, {"launch_delay": 7}, {"launch_delay": True}, {"auto_select": False}, {"auto_attach": "no"},
                        {"skip_launcher_check": "yes"}, {"other": True}, None):
            with self.assertRaises(ValueError):
                plugin_settings.update(changes)
        self.assertEqual(plugin_settings.load(), plugin_settings.DEFAULTS)
