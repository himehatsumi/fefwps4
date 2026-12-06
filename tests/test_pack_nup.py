"""pack_nup.py: a small tree packs, reads back through the reader's layout, and matches byte for byte."""
import os
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'host', 'scripts'))
import pack_nup  # noqa: E402


class PackNupTest(unittest.TestCase):
    def test_round_trip(self):
        with tempfile.TemporaryDirectory() as d:
            tree = os.path.join(d, 'romfs')
            files = {'a/b/big.bin': os.urandom(70000), 'a/zero': b'', 'x.txt': b'hello', 'Ü/f': b'\xc3\xbc', 'empty_dir/.keep': b''}
            for rel, data in files.items():
                p = os.path.join(tree, *rel.split('/'))
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with open(p, 'wb') as f:
                    f.write(data)
            out = os.path.join(d, 't.nup')
            pack_nup.pack(tree, out, 131072, 1)
            got = pack_nup.read_back(out)
            self.assertEqual(set(got), set(files))
            with open(out, 'rb') as f:
                for rel, data in files.items():
                    size, off = got[rel]
                    self.assertEqual(size, len(data))
                    self.assertEqual(off % 16, 0)
                    f.seek(off)
                    self.assertEqual(f.read(size), data)
            pack_nup.check(out, tree)
            self.assertFalse(os.path.exists(out + '.part'))


if __name__ == '__main__':
    unittest.main()
