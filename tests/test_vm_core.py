"""Host tests for the Win32 virtual-memory tracker (ps4/platform/win32/vm_core.cpp) against the mock backend (vm_mock.h).
Compiles tests/host/vm_core_driver.cpp with the host clang++ (toolchain/env.json, else PATH) and runs each test of the driver.
No PS4 header is involved; skipped when there is no host C++ compiler."""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WIN32 = os.path.join(ROOT, 'ps4', 'platform', 'win32')
DRIVER = os.path.join(ROOT, 'tests', 'host', 'vm_core_driver.cpp')


def find_cxx():
    try:
        env = json.load(open(os.path.join(ROOT, 'toolchain', 'env.json'), encoding='utf-8'))
        if os.path.isfile(env.get('clang++', '')):
            return env['clang++']
    except OSError:
        pass
    for n in ('clang++', 'g++', 'c++'):
        p = shutil.which(n)
        if p:
            return p
    return None


CXX = find_cxx()


@unittest.skipUnless(CXX, 'no host C++ compiler')
class VmCoreTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix='vmcore_')
        cls.exe = os.path.join(cls.tmp, 'vm_core_driver.exe' if os.name == 'nt' else 'vm_core_driver')
        cmd = [CXX, '-std=c++17', '-O1', '-g0', '-Wall', '-Wno-unused-function', '-I', WIN32, DRIVER,
               os.path.join(WIN32, 'vm_core.cpp'), '-o', cls.exe]
        p = subprocess.run(cmd, capture_output=True, text=True, errors='replace')
        if p.returncode:
            raise RuntimeError('compile failed:\n' + p.stdout + p.stderr)
        cls.names = subprocess.run([cls.exe, '--list'], capture_output=True, text=True).stdout.split()

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def test_every_driver_test_passes(self):
        self.assertGreaterEqual(len(self.names), 10)
        for n in self.names:
            with self.subTest(n):
                p = subprocess.run([self.exe, n], capture_output=True, text=True, errors='replace', timeout=120)
                self.assertEqual(p.returncode, 0, p.stdout + p.stderr)


if __name__ == '__main__':
    unittest.main()
