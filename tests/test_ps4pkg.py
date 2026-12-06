"""Tests for host/scripts ps4pkg, build_spike and make_icon (no toolchain required)."""
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "host" / "scripts"))

import build_spike  # noqa: E402
import make_icon  # noqa: E402
import ps4pkg  # noqa: E402

SPEC = {
    "title": "T", "title_id": "FWPS00090", "content_id": "IV0000-FWPS00090_00-FEFWPS4PROBE0000",
    "version": "01.00", "sources": ["src/*.cpp"],
}


class IdValidationTests(unittest.TestCase):
    def test_valid_spec(self) -> None:
        ps4pkg.validate_spec(SPEC)

    def test_bad_title_ids(self) -> None:
        for bad in ("fwps00090", "FWP000090", "FWPS0009", "FWPS000900"):
            with self.assertRaises(ps4pkg.BuildError, msg=bad):
                ps4pkg.validate_title_id(bad)

    def test_bad_content_ids(self) -> None:
        for bad in ("IV0000-FWPS00090_00-SHORT", "IV0000-FWPS00091_00-FEFWPS4PROBE0000",
                    "IV0000-FWPS00090_01-FEFWPS4PROBE0000", "IV0000-FWPS00090_00-fefwps4probe0000"):
            with self.assertRaises(ps4pkg.BuildError, msg=bad):
                ps4pkg.validate_content_id(bad, "FWPS00090")

    def test_missing_key_and_version(self) -> None:
        with self.assertRaises(ps4pkg.BuildError):
            ps4pkg.validate_spec({k: v for k, v in SPEC.items() if k != "title"})
        with self.assertRaises(ps4pkg.BuildError):
            ps4pkg.validate_spec({**SPEC, "version": "1.0"})

    def test_pad_variant_is_valid(self) -> None:
        over = build_spike.pad_overrides(SPEC)
        self.assertEqual(over["title_id"], "FWPS00091")
        self.assertTrue(over["content_id"].endswith("PAD"))
        ps4pkg.validate_spec({**SPEC, **over})


class BuildPieceTests(unittest.TestCase):
    def test_gp4_file_list(self) -> None:
        with tempfile.TemporaryDirectory() as d:
            mods = Path(d) / "sce_module"
            mods.mkdir()
            (mods / "libc.prx").touch()
            (mods / "libSceFios2.prx").touch()
            self.assertEqual(ps4pkg.gp4_file_list(Path(d)), [
                "eboot.bin", "sce_sys/about/right.sprx", "sce_sys/param.sfo", "sce_sys/icon0.png",
                "sce_module/libSceFios2.prx", "sce_module/libc.prx"])

    def test_sfo_entries(self) -> None:
        entries = {k: v for k, _, _, v in ps4pkg.sfo_entries(SPEC)}
        self.assertEqual(entries["CATEGORY"], "gd")
        self.assertEqual(entries["TITLE_ID"], "FWPS00090")
        self.assertEqual(len(entries), 10)

    def test_object_path_and_staleness(self) -> None:
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "src").mkdir()
            src = root / "src" / "a.cpp"
            src.touch()
            obj = ps4pkg.object_path(root, src, root / "obj")
            self.assertEqual(obj.name, "src__a.o")
            self.assertTrue(ps4pkg.is_stale(obj, src, 0.0))
            obj.parent.mkdir()
            obj.touch()
            self.assertFalse(ps4pkg.is_stale(obj, src, 0.0))
            self.assertTrue(ps4pkg.is_stale(obj, src, obj.stat().st_mtime + 10))

    def test_compile_command(self) -> None:
        env = {"clang": "clang", "clang++": "clang++", "compile_flags": ["-fPIC"]}
        cmd = ps4pkg.compile_command(env, Path("a.cpp"), Path("a.o"), {"include_dirs": ["src"], "defines": ["X"]},
                                     Path("proj"), ["Y=2"])
        self.assertEqual(cmd[0], "clang++")
        for flag in ("-O2", "-std=gnu++17", "-DX", "-DY=2", "-fPIC"):
            self.assertIn(flag, cmd)
        self.assertNotIn("-std=gnu++17", ps4pkg.compile_command(env, Path("a.c"), Path("a.o"), {}, Path("p"), []))


class IconTests(unittest.TestCase):
    def test_png_valid(self) -> None:
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "icon0.png"
            make_icon.write_icon(path, "PS4 PROBE")
            data = path.read_bytes()
        self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n")
        length, tag = struct.unpack(">I4s", data[8:16])
        self.assertEqual((length, tag), (13, b"IHDR"))
        width, height, depth, color = struct.unpack(">IIBB", data[16:26])
        self.assertEqual((width, height, depth, color), (512, 512, 8, 2))
        self.assertEqual(struct.unpack(">I", data[29:33])[0], zlib.crc32(data[12:29]))
        idat = data[data.index(b"IDAT") + 4:data.rindex(b"IEND") - 8]
        self.assertEqual(len(zlib.decompress(idat)), 512 * (512 * 3 + 1))
        self.assertTrue(data.endswith(b"IEND\xaeB`\x82"))

    def test_tracked_icon_exists(self) -> None:
        icon = Path(__file__).resolve().parents[1] / "ps4" / "pkg" / "sce_sys" / "icon0.png"
        self.assertEqual(icon.read_bytes()[:8], b"\x89PNG\r\n\x1a\n")


if __name__ == "__main__":
    unittest.main()
