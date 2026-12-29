#!/usr/bin/env python3
"""Tests for resolving the bundled Windows runtime without copying system DLLs."""

import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import package_windows


class RuntimeDlls(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        root = Path(work.name)
        self.runtime = root / "runtime"
        self.runtime.mkdir()
        self.system = root / "Windows" / "System32"
        self.system.mkdir(parents=True)
        self.exe = root / "telaos_sim.exe"
        self.exe.touch()

    def test_sdl_loader_and_indirect_imports(self):
        (self.runtime / "SDL2.dll").write_bytes(b"SDL3.dll\0")
        (self.runtime / "SDL3.dll").touch()
        (self.runtime / "libiconv-2.dll").touch()
        (self.system / "kernel32.dll").touch()
        imports = {
            "telaos_sim.exe": "DLL Name: SDL2.dll\nDLL Name: kernel32.dll",
            "SDL2.dll": "DLL Name: api-ms-win-crt-runtime-l1-1-0.dll",
            "SDL3.dll": "DLL Name: libiconv-2.dll",
            "libiconv-2.dll": "DLL Name: kernel32.dll",
        }
        with patch.object(package_windows.subprocess, "check_output",
                          side_effect=lambda command, **_: imports[command[-1]]):
            dlls = package_windows.runtime_dlls(self.exe, [self.runtime], self.system, "objdump")
        self.assertEqual({dll.name for dll in dlls}, {"SDL2.dll", "SDL3.dll", "libiconv-2.dll"})

    def test_stage_curl_and_its_dependencies_for_explorer(self):
        imports = {"telaos_sim.exe": {"libcurl-4.dll"}, "libcurl-4.dll": {"libssl.dll"}}
        for name in ("libcurl-4.dll", "libssl.dll"):
            (self.runtime / name).write_bytes(b"new")
        (self.exe.parent / "libssl.dll").write_bytes(b"old")
        with patch.object(package_windows, "imports", side_effect=lambda image, _: imports.get(image.name, set())):
            package_windows.stage_runtime(self.exe, [self.runtime], self.system, "objdump")
            with patch.object(package_windows.shutil, "copy2") as copy:
                package_windows.stage_runtime(self.exe, [self.runtime], self.system, "objdump")
                copy.assert_not_called()
        for name in ("libcurl-4.dll", "libssl.dll"):
            self.assertEqual((self.exe.parent / name).read_bytes(), b"new")

    def test_missing_import_names_the_dll_and_the_importer(self):
        with patch.object(package_windows, "imports", return_value={"libmissing.dll"}):
            with self.assertRaisesRegex(RuntimeError, r"libmissing\.dll required by telaos_sim\.exe"):
                package_windows.runtime_dlls(self.exe, [self.runtime], self.system, "objdump")


if __name__ == "__main__":
    unittest.main()
