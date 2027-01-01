"""Verify source-free release imports and artifact boundaries."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

from scripts import package_release


class ReleasePackageTest(unittest.TestCase):
    def test_protected_packages_and_decky_entry_point_execute(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "example").mkdir()
            (root / "example/__init__.py").write_text("from .auth import sign\n")
            (root / "example/auth.py").write_text(
                "import hmac\nKEY = 'fixture-release-key'\n"
                "def sign(value):\n return hmac.digest(KEY.encode(), value, 'sha256').hex()\n")
            (root / "main.py").write_text(
                "from __future__ import annotations\nfrom example import sign\n"
                "class Plugin:\n def result(self):\n  return sign(b'payload')\n")
            for source in root.rglob("*.py"):
                package_release.protect_python(source, root)
            self.assertEqual(list(root.rglob("*.py")), [root / "main.py"])
            for artifact in root.rglob("*"):
                if artifact.is_file():
                    self.assertNotIn(b"fixture-release-key", artifact.read_bytes())
            result = subprocess.run([sys.executable, "-c",
                "import sys,importlib.util; sys.path.insert(0,sys.argv[1]); "
                "s=importlib.util.spec_from_file_location('plugin',sys.argv[1]+'/main.py'); "
                "m=importlib.util.module_from_spec(s); s.loader.exec_module(m); "
                "print(m.Plugin().result())", str(root)], capture_output=True, text=True, check=True)
            import hmac
            self.assertEqual(result.stdout.strip(), hmac.digest(b"fixture-release-key", b"payload", "sha256").hex())

    def test_zip_allowlist_and_root(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary) / "source"
            root.mkdir()
            for name in ("package.json", "LICENSE", "README.md", "README.zh-CN.md", "README.zh-TW.md"):
                (root / name).write_text("{}")
            (root / "plugin.json").write_text('{"name": "DeckyGCM", "flags": ["debug", "root"]}')
            (root / "main.py").write_bytes(b"class Plugin: pass\r\n")
            for name in ("py_modules/_gcm_core", "py_modules/_vendor/requests", "resources", "py_modules/data", "dist", "db", "gcm", "bin"):
                (root / name).mkdir(parents=True)
            (root / "py_modules/_vendor/requests/__init__.py").write_text("pass\n")
            (root / "py_modules/_vendor/requests/emscripten_fetch_worker.js").write_text("DO_NOT_SHIP")
            (root / "resources/decky_gcm.lua").write_bytes(b"return 1\r\n")
            (root / "py_modules/_gcm_core/auth.py").write_text("KEY = 'fixture-only'\n")
            (root / "py_modules/secret_config.py").write_text("DO_NOT_SHIP = True\n")
            (root / "py_modules/data/library.json").write_text("{}")
            (root / "dist/index.js").write_text("export default {};\n")
            (root / "dist/index.js.map").write_text("DO_NOT_SHIP")
            (root / "gcm/LICENSE.txt").write_text("license")
            (root / "db/catalog.json").write_text("{}")
            (root / "bin/gcm-start.exe").write_bytes(b"MZ")
            (root / "bin/gcm-pipewait.dll").write_bytes(b"MZ")
            (root / "bin/gcm-ce-context.dll").write_bytes(b"MZ")
            for name in package_release.SEVEN_ZIP:
                (root / "bin" / name).write_bytes(b"\x7fELF")
                (root / "bin" / name).chmod(0o755)
            output = Path(temporary) / "release.zip"
            def javascript(args, **kwargs):
                Path(args[-1]).write_text("export default {};\n")
            # What goes into the ZIP does not depend on the interpreter; only a real release needs Decky's.
            with patch.object(package_release, "ROOT", root), patch.object(package_release, "release_python", return_value=True), \
                    patch.object(package_release.subprocess, "run", side_effect=javascript):
                package_release.package(output)
            with zipfile.ZipFile(output) as archive:
                names = archive.namelist()
                self.assertTrue(all(name.startswith("DeckyGCM/") for name in names))
                self.assertIn("DeckyGCM/py_modules/_gcm_core/auth.pyc", names)
                self.assertIn("DeckyGCM/package.json", names)
                # Only the English README ships; the About page opens the translations on GitLab.
                self.assertEqual([name for name in names if "README" in name], ["DeckyGCM/README.md"])
                # The backend reads its values from these at runtime.
                self.assertIn("DeckyGCM/py_modules/data/library.json", names)
                self.assertIn("DeckyGCM/bin/gcm-start.exe", names)
                self.assertIn("DeckyGCM/bin/gcm-pipewait.dll", names)
                self.assertIn("DeckyGCM/bin/gcm-ce-context.dll", names)
                # 7-Zip for both machines, still allowed to run, with the licence it must travel with.
                self.assertIn("DeckyGCM/bin/7zz-LICENSE.txt", names)
                for name in ("7zz-x86_64", "7zz-aarch64"):
                    self.assertTrue(archive.getinfo("DeckyGCM/bin/" + name).external_attr >> 16 & 0o100)
                self.assertEqual([name for name in names if name.endswith(".py")], ["DeckyGCM/main.py"])
                # Published source is compared with the repository: same content, LF line endings.
                self.assertEqual(archive.read("DeckyGCM/main.py"), b"class Plugin: pass\n")
                self.assertEqual(archive.read("DeckyGCM/resources/decky_gcm.lua"), b"return 1\n")
                self.assertEqual([name for name in names if name.endswith(".js")], ["DeckyGCM/dist/index.js"])
                self.assertFalse(any("secret_config" in name or name.endswith(".map") for name in names))
                metadata = json.loads(archive.read("DeckyGCM/plugin.json"))
                self.assertEqual(metadata, {"name": "DeckyGCM", "flags": ["root"]})
            self.assertTrue((root / "py_modules/_gcm_core/auth.py").exists())


if __name__ == "__main__":
    unittest.main()
