"""A packaged library has to arrive with the executable bit set.

The loaders extract the archive and call dlopen on the result. An entry written
with Python's ZipInfo default (0600) or a flat 0644 extracts to a file the
dynamic linker refuses to map as code, so the mod imports and then fails to load
— which looks like a broken mod, not a broken package. These tests pin the mode
rule in one place, for both packagers.
"""

import os
import sys
import tempfile
import unittest
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))

from package_mods import check_modes, entry_mode, sha256_file, write_sidecar, write_zip  # noqa: E402


class EntryMode(unittest.TestCase):
    def test_libraries_are_executable(self):
        self.assertEqual(entry_mode("libcaramelui.so"), 0o755)
        self.assertEqual(entry_mode("deep/libgadget.script.so"), 0o755)

    def test_everything_else_is_not(self):
        for name in ("manifest.json", "caramel.ini.example", "INSTRUCTIONS.md",
                     "CaramelUI.levipack", "libgadget.so.txt"):
            self.assertEqual(entry_mode(name), 0o644, name)


class WrittenArchives(unittest.TestCase):
    def test_so_carries_the_exec_bit(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "pkg.zip")
            write_zip(path, [("libcaramelui.so", b"\x7fELF"), ("manifest.json", b"{}")])
            modes = {info.filename: (info.external_attr >> 16) & 0o777
                     for info in zipfile.ZipFile(path).infolist()}
            self.assertEqual(modes["libcaramelui.so"], 0o755)
            self.assertEqual(modes["manifest.json"], 0o644)
            self.assertEqual(check_modes(path), [])

    def test_check_modes_flags_a_plain_library(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "bad.zip")
            with zipfile.ZipFile(path, "w") as archive:
                info = zipfile.ZipInfo("libcaramelui.so")
                info.external_attr = 0o600 << 16
                archive.writestr(info, b"\x7fELF")
            problems = check_modes(path)
            self.assertEqual(len(problems), 1)
            self.assertIn("0600", problems[0])


if __name__ == "__main__":
    unittest.main()


class Sidecars(unittest.TestCase):
    """Every archive ships a checksum a user can verify with `sha256sum -c`."""

    def test_sidecar_names_and_hashes_the_archive(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "CaramelUI-native-2.0.1-arm64-v8a.levipack")
            with open(path, "wb") as handle:
                handle.write(b"PK\x03\x04 not really a zip")
            sidecar = write_sidecar(path)
            self.assertEqual(sidecar, path + ".sha256")
            with open(sidecar, encoding="utf-8") as handle:
                line = handle.read()
            digest, name = line.split("  ")
            self.assertEqual(digest, sha256_file(path))
            self.assertEqual(name, os.path.basename(path) + "\n")
            self.assertEqual(len(digest), 64)
