"""The undefined-symbol parser of build_ps4.py link (lld output with --no-demangle --error-limit=0)."""
import sys
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "host" / "scripts"))

try:
    import build_ps4
except (OSError, KeyError, ImportError):      # no toolchain/env.json on this checkout
    build_ps4 = None

SAMPLE = r"""ld.lld: error: undefined symbol: call_indirect
>>> referenced by c_005.cpp
>>>               c_005.o:(f_71000100)
>>> referenced by c_006.cpp
>>>               c_006.o:(f_71000200)
>>> referenced 12 more times

ld.lld: error: undefined symbol: _ZN4nxrt6configEv
>>> referenced by main.cpp
>>>               game.o:(fefw_ps4_run())
ld.lld: error: duplicate symbol: foo
>>> defined at a.o
"""


@unittest.skipIf(build_ps4 is None, "toolchain/env.json missing")
class ParseUndefinedTest(unittest.TestCase):
    def test_parse(self):
        und, other = build_ps4.parse_undefined(SAMPLE)
        self.assertEqual(set(und), {"call_indirect", "_ZN4nxrt6configEv"})
        self.assertEqual(und["call_indirect"][0], 14)
        self.assertEqual(und["_ZN4nxrt6configEv"][0], 1)
        self.assertEqual(other, ["ld.lld: error: duplicate symbol: foo"])


if __name__ == "__main__":
    unittest.main()
