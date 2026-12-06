"""Tests for host/scripts/gen_settings_schema.py and the generated ps4/boot/settings_schema.json."""
import json
import shutil
import sys
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "host" / "scripts"))

import gen_settings_schema as gen  # noqa: E402

SCHEMA = REPO / "ps4" / "boot" / "settings_schema.json"
TAB_IDS = ["display", "graphics", "audio", "controls", "system"]
PC_ONLY_IDS = ["window_mode", "size", "upscaler", "frame_gen", "gpu", "fsr_dll", "dlss_dll", "xess_dll", "game_dir", "minimize_on_play"]


def fields(schema):
    return [f for t in schema["tabs"] for g in t["groups"] for f in g["fields"]]


class CommittedSchemaTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.schema = json.loads(SCHEMA.read_text(encoding="utf-8"))
        cls.by_id = {f["id"]: f for f in fields(cls.schema)}

    def test_shape(self):
        self.assertEqual([t["id"] for t in self.schema["tabs"]], TAB_IDS)
        ids = [f["id"] for f in fields(self.schema)]
        self.assertEqual(len(ids), len(set(ids)), "field ids are unique")
        for f in fields(self.schema):
            self.assertIn(f["type"], {"select", "toggle", "rate", "range", "size", "path", "text", "number", "preset"})
            if f["type"] != "preset":
                self.assertIn(f["file"], {"game", "controls", "config"})
                self.assertTrue(f.get("key") or f.get("keys"), f["id"])
                self.assertIn("default", f)
            if f["type"] in {"select", "toggle", "rate"}:
                self.assertTrue(f["choices"], f["id"])
                for c in f["choices"]:
                    self.assertTrue(c["value"] != "" and c["label"], (f["id"], c))
            for text in (f["label"], f.get("hint", "")):
                text.encode("ascii")  # the console font is ASCII only

    def test_presets(self):
        presets = {p["id"]: p for p in self.schema["presets"]}
        self.assertEqual(self.schema["default_preset"], "ps4_slim")
        for pid in ("ps4_slim", "low", "medium", "high", "ultra"):
            self.assertIn(pid, presets)
        slim = presets["ps4_slim"]["values"]
        self.assertEqual(slim, {
            "output": "1080p", "render_ratio": "0.5", "shadow_size": "1024", "quality": "handheld", "reflections": "reduced",
            "ambient_occlusion": "0", "crowd_detail": "reduced", "scenery_detail": "reduced", "fps_target": "30",
            "texture_detail": "half", "astc_bc": "bc1", "upscaler": "taau"})
        for p in presets.values():  # every preset key names a field, and its value is one of that field's choices
            for fid, val in p["values"].items():
                self.assertIn(fid, self.by_id, p["id"])
                self.assertIn(val, [c["value"] for c in self.by_id[fid]["choices"]], (p["id"], fid))

    def test_unavailable_fields(self):
        for fid in PC_ONLY_IDS:
            self.assertEqual(self.by_id[fid].get("ps4"), "unavailable", fid)
            self.assertTrue(self.by_id[fid]["reason"], fid)
        for f in fields(self.schema):
            if f.get("file") == "config":
                self.assertEqual(f.get("ps4"), "unavailable", f["id"])
        for fid in ("output", "render_ratio", "shadow_size", "volume", "language"):
            self.assertNotIn("ps4", self.by_id[fid])

    def test_memory_fields(self):
        mem, cache = self.by_id["app_memory_mb"], self.by_id["file_cache_mb"]
        self.assertEqual((mem["section"], mem["key"], mem["default"]), ("memory", "app_memory_mb", "6144"))
        self.assertEqual([c["value"] for c in mem["choices"]], ["5120", "6144", "7168"])
        self.assertEqual((cache["section"], cache["key"], cache["default"]), ("fefw", "file_cache_mb", "1536"))
        self.assertEqual([c["value"] for c in cache["choices"]], ["1024", "1536", "2048"])

    def test_warnings(self):
        def warned(fid):
            return {c["value"] for c in self.by_id[fid]["choices"] if c.get("warn")}
        self.assertEqual(warned("render_ratio"), {"1.0"})
        self.assertEqual(warned("shadow_size"), {"4096", "8192"})
        self.assertEqual(warned("output"), {"1440p", "2160p"})


@unittest.skipUnless(shutil.which("node"), "node not installed")
class GeneratorTests(unittest.TestCase):
    def test_committed_files_are_up_to_date_and_deterministic(self):
        text1, inc1 = gen.generate()
        text2, inc2 = gen.generate()
        self.assertEqual((text1, inc1), (text2, inc2))
        self.assertEqual(SCHEMA.read_text(encoding="utf-8"), text1, "run host/scripts/gen_settings_schema.py")
        self.assertEqual(gen.OUT_INC.read_text(encoding="utf-8"), inc1)


if __name__ == "__main__":
    unittest.main()
