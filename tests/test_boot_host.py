"""Compiles tests/host/settings_host_test.cpp (ini + settings logic of the boot app) with the system clang and runs it."""
import json
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]


def find_clang():
    env = REPO / "toolchain" / "env.json"
    if env.exists():
        cxx = json.loads(env.read_text(encoding="utf-8")).get("clang++")
        if cxx and Path(cxx).exists():
            return cxx
    return shutil.which("clang++")


@unittest.skipUnless(find_clang(), "clang++ not found")
class BootHostTest(unittest.TestCase):
    def test_ini_and_settings(self):
        sources = ["tests/host/settings_host_test.cpp", "ps4/common/ini.cpp", "ps4/boot/json.cpp", "ps4/boot/schema.cpp",
                   "ps4/boot/settings.cpp"]
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "settings_host_test.exe"
            cmd = [find_clang(), "-std=c++17", "-D_CRT_SECURE_NO_WARNINGS", "-Wall", "-Ips4/common", "-Ips4/boot",
                   *sources, "-o", str(exe)]
            build = subprocess.run(cmd, cwd=REPO, capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(exe), str(REPO / "ps4" / "boot" / "settings_schema.json")], cwd=tmp,
                                 capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)


if __name__ == "__main__":
    unittest.main()
