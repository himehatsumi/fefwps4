"""Host tests for the runtime compile manifest (ps4/platform/runtime_manifest.json): every upstream source has a disposition,
non-as_is entries carry a note, and the replacement files it names exist and are all referenced."""
import os
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'host', 'scripts'))
import ps4_runtime as rt  # noqa: E402

UPSTREAM = os.path.isdir(os.path.join(rt.UP, 'runtime', 'src'))


@unittest.skipUnless(UPSTREAM, 'upstream submodule not checked out')
class ManifestTest(unittest.TestCase):
    def setUp(self):
        self.man = rt.load_manifest()
        self.cls = rt.classify(self.man, rt.enumerate_sources())

    def test_every_source_has_a_disposition(self):
        self.assertTrue(self.cls)
        for rule in self.cls.values():
            self.assertIn(rule['disposition'], ('as_is', 'replaced', 'stubbed', 'excluded'))

    def test_notes_on_non_as_is(self):
        for src, rule in self.cls.items():
            if rule['disposition'] != 'as_is':
                self.assertTrue(rule.get('note'), src)

    def test_replacements_exist_and_are_used(self):
        used = set()
        for rule in self.man['sources']:
            for f in rule.get('replace', []):
                self.assertTrue(os.path.isfile(os.path.join(ROOT, f)), f)
                used.add(os.path.normpath(os.path.join(ROOT, f)))
            if rule['disposition'] in ('replaced', 'stubbed'):
                self.assertTrue(rule.get('replace'), rule['glob'])
        for a in self.man.get('additional', []):
            self.assertTrue(a.get('note'))
            used.add(os.path.normpath(os.path.join(ROOT, a['replace'])))
        have = {os.path.normpath(os.path.join(rt.PLAT, 'replace', n)) for n in os.listdir(os.path.join(rt.PLAT, 'replace'))}
        self.assertEqual(have - used, set())


if __name__ == '__main__':
    unittest.main()
