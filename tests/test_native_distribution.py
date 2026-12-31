"""Validate the actual installable payload, not the Python audio implementation."""
from io import BytesIO
from pathlib import Path
import configparser
import json
import re
import struct
import unittest
import zipfile

PROJECT = Path(__file__).resolve().parents[1]
NATIVE = PROJECT / "native"
VERSION = json.loads((NATIVE / "version.json").read_text(encoding="utf-8"))["version"]
ARCHIVE = PROJECT / "dist" / f"StreamGuard-OBS-{VERSION}-UNSIGNED-TEST.zip"
PREFIX = "stream-guard/"


@unittest.skipUnless(ARCHIVE.is_file(), "Build the native distribution with native/package.py")
class NativeDistributionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.archive = zipfile.ZipFile(ARCHIVE)
        cls.names = set(cls.archive.namelist())

    @classmethod
    def tearDownClass(cls):
        cls.archive.close()

    def test_modern_obs_layout_and_complete_runtime(self):
        for name in ("stream-guard.dll", "libvosk.dll", "libgcc_s_seh-1.dll",
                     "libstdc++-6.dll", "libwinpthread-1.dll", "data/START-HERE.txt"):
            self.assertIn(PREFIX + name, self.names)
        self.assertFalse(any("/bin/" in name for name in self.names))
        self.assertFalse(any(not name.startswith(PREFIX) for name in self.names))

    def test_plugin_is_x64_pe_dll(self):
        binary = self.archive.read(PREFIX + "stream-guard.dll")
        self.assertEqual(binary[:2], b"MZ")
        header = struct.unpack_from("<I", binary, 60)[0]
        self.assertEqual(binary[header:header + 4], b"PE\0\0")
        self.assertEqual(struct.unpack_from("<H", binary, header + 4)[0], 0x8664)
        self.assertTrue(struct.unpack_from("<H", binary, header + 22)[0] & 0x2000)

    def test_both_offline_models_and_required_licenses_are_present(self):
        for model in ("vosk-model-small-ru-0.22", "vosk-model-small-en-us-0.15"):
            info = self.archive.getinfo(PREFIX + f"data/models/{model}/am/final.mdl")
            self.assertGreater(info.file_size, 1_000_000)
        for license_name in ("OBS-GPL-2.0.txt", "vosk-LICENSE", "json-LICENSE.MIT", "wordlist-LICENSE",
                             "GCC-COPYING3", "GCC-RUNTIME-EXCEPTION", "winpthreads-COPYING"):
            self.assertIn(PREFIX + "data/licenses/" + license_name, self.names)

    def test_translations_cover_user_controls_and_statuses(self):
        translations = []
        for language in ("en-US", "ru-RU"):
            parser = configparser.ConfigParser(interpolation=None)
            parser.optionxform = str
            parser.read_string("[locale]\n" + self.archive.read(PREFIX + f"data/locale/{language}.ini").decode("utf-8-sig"))
            translations.append(set(parser["locale"]))
        self.assertEqual(translations[0], translations[1])
        source = (NATIVE / "src/plugin.cpp").read_text(encoding="utf-8")
        used = set(re.findall(r'obs_module_text\("([^"]+)"\)', source))
        used.update(("StatusMuted", "StatusLoading", "StatusWarmup", "StatusActive"))
        self.assertTrue(used <= translations[0], used - translations[0])

    def test_distribution_has_no_python_runtime_or_automatic_attachment_default(self):
        self.assertFalse(any(name.lower().endswith((".py", ".pyc", ".lib", ".exp", ".pdb")) for name in self.names))
        self.assertNotIn(PREFIX + "data/auto-attach.flag", self.names)

    def test_shipped_source_matches_current_native_sources(self):
        with zipfile.ZipFile(BytesIO(self.archive.read(PREFIX + "data/source.zip"))) as sources:
            for name in ("engine.hpp", "plugin.cpp", "disposer.hpp", "version.hpp"):
                self.assertEqual(sources.read("native/src/" + name), (NATIVE / "src" / name).read_bytes())
            for script in ("check-release.ps1", "sign-release.ps1", "build.ps1", "installer.nsi", "version.json"):
                self.assertEqual(sources.read("native/" + script), (NATIVE / script).read_bytes())

    def test_archive_has_valid_crc_for_every_file(self):
        self.assertIsNone(self.archive.testzip())


if __name__ == "__main__":
    unittest.main()
