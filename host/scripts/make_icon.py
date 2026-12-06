"""Generate an original 512x512 icon0.png with only the standard library.

The design is a navy background with two interlocking rings (gold and teal) around a small diamond, plus an optional
label drawn with a built-in 5x7 pixel font. Nothing here is derived from any game or platform artwork.

Usage: python make_icon.py [--label "PS4 PROBE"] [--out ps4/pkg/sce_sys/icon0.png]
"""
from __future__ import annotations

import argparse
import math
import struct
import zlib
from pathlib import Path

SIZE = 512
NAVY_TOP = (10, 18, 44)
NAVY_BOTTOM = (22, 34, 70)
GOLD = (232, 184, 64)
TEAL = (40, 190, 180)
TEXT = (226, 232, 244)
RING_R = 124.0
RING_W = 24.0
RING_Y = 214.0
RING_DX = 62.0
GLYPH_SCALE = 8

# 5x7 glyphs, one 5-bit row per entry (bit 4 is the leftmost pixel).
FONT: dict[str, tuple[int, ...]] = {
    "A": (14, 17, 17, 31, 17, 17, 17), "B": (30, 17, 17, 30, 17, 17, 30),
    "C": (14, 17, 16, 16, 16, 17, 14), "D": (30, 17, 17, 17, 17, 17, 30),
    "E": (31, 16, 16, 30, 16, 16, 31), "F": (31, 16, 16, 30, 16, 16, 16),
    "G": (14, 17, 16, 23, 17, 17, 15), "H": (17, 17, 17, 31, 17, 17, 17),
    "I": (14, 4, 4, 4, 4, 4, 14), "J": (7, 2, 2, 2, 2, 18, 12),
    "K": (17, 18, 20, 24, 20, 18, 17), "L": (16, 16, 16, 16, 16, 16, 31),
    "M": (17, 27, 21, 21, 17, 17, 17), "N": (17, 25, 21, 19, 17, 17, 17),
    "O": (14, 17, 17, 17, 17, 17, 14), "P": (30, 17, 17, 30, 16, 16, 16),
    "Q": (14, 17, 17, 17, 21, 18, 13), "R": (30, 17, 17, 30, 20, 18, 17),
    "S": (15, 16, 16, 14, 1, 1, 30), "T": (31, 4, 4, 4, 4, 4, 4),
    "U": (17, 17, 17, 17, 17, 17, 14), "V": (17, 17, 17, 17, 17, 10, 4),
    "W": (17, 17, 17, 21, 21, 27, 17), "X": (17, 17, 10, 4, 10, 17, 17),
    "Y": (17, 17, 10, 4, 4, 4, 4), "Z": (31, 1, 2, 4, 8, 16, 31),
    "0": (14, 17, 19, 21, 25, 17, 14), "1": (4, 12, 4, 4, 4, 4, 14),
    "2": (14, 17, 1, 2, 4, 8, 31), "3": (30, 1, 1, 14, 1, 1, 30),
    "4": (2, 6, 10, 18, 31, 2, 2), "5": (31, 16, 30, 1, 1, 17, 14),
    "6": (6, 8, 16, 30, 17, 17, 14), "7": (31, 1, 2, 4, 8, 8, 8),
    "8": (14, 17, 17, 14, 17, 17, 14), "9": (14, 17, 17, 15, 1, 2, 12),
    "-": (0, 0, 0, 31, 0, 0, 0), " ": (0, 0, 0, 0, 0, 0, 0),
}

Color = tuple[int, int, int]


def _coverage(dist: float) -> float:
    """Anti-aliased coverage for a signed distance (negative = inside)."""
    return max(0.0, min(1.0, 0.5 - dist))


def _blend(base: Color, top: Color, alpha: float) -> Color:
    """Alpha-blend `top` over `base`."""
    return (
        round(base[0] + (top[0] - base[0]) * alpha),
        round(base[1] + (top[1] - base[1]) * alpha),
        round(base[2] + (top[2] - base[2]) * alpha),
    )


def _ring(x: float, y: float, cx: float) -> float:
    """Coverage of a ring of radius RING_R and width RING_W centred at (cx, RING_Y)."""
    d = math.hypot(x - cx, y - RING_Y)
    return _coverage(abs(d - RING_R) - RING_W / 2)


def _diamond(x: float, y: float) -> float:
    """Coverage of the small diamond outline at the centre of the emblem."""
    d = (abs(x - SIZE / 2) + abs(y - RING_Y)) / math.sqrt(2)
    return _coverage(abs(d - 34.0) - 4.0)


def _emblem_pixel(x: float, y: float, base: Color) -> Color:
    """Colour of one emblem pixel; gold passes over teal on the upper half and under it on the lower half."""
    gold = _ring(x, y, SIZE / 2 - RING_DX)
    teal = _ring(x, y, SIZE / 2 + RING_DX)
    first, second = ((TEAL, teal), (GOLD, gold)) if y < RING_Y else ((GOLD, gold), (TEAL, teal))
    out = _blend(base, first[0], first[1])
    out = _blend(out, second[0], second[1])
    return _blend(out, TEXT, _diamond(x, y))


def _background(y: int) -> Color:
    """Vertical navy gradient."""
    return _blend(NAVY_TOP, NAVY_BOTTOM, y / (SIZE - 1))


def _text_mask(label: str) -> set[tuple[int, int]]:
    """Pixel set of the label, centred horizontally near the bottom of the icon."""
    label = "".join(c for c in label.upper() if c in FONT)
    advance = 6 * GLYPH_SCALE
    width = len(label) * advance - GLYPH_SCALE
    left = (SIZE - width) // 2
    top = 410
    pixels: set[tuple[int, int]] = set()
    for i, ch in enumerate(label):
        for row, bits in enumerate(FONT[ch]):
            for col in range(5):
                if bits >> (4 - col) & 1:
                    px = left + i * advance + col * GLYPH_SCALE
                    py = top + row * GLYPH_SCALE
                    pixels.update((px + dx, py + dy) for dx in range(GLYPH_SCALE) for dy in range(GLYPH_SCALE))
    return pixels


def render_rgb(label: str = "") -> bytes:
    """Render the icon as raw RGB scanlines, each prefixed with filter byte 0."""
    mask = _text_mask(label)
    rows = bytearray()
    for y in range(SIZE):
        rows.append(0)
        bg = _background(y)
        for x in range(SIZE):
            if (x, y) in mask:
                rows.extend(TEXT)
            else:
                rows.extend(_emblem_pixel(x + 0.5, y + 0.5, bg))
    return bytes(rows)


def _chunk(tag: bytes, data: bytes) -> bytes:
    """One PNG chunk with length and CRC."""
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))


def encode_png(raw_rows: bytes, width: int = SIZE, height: int = SIZE) -> bytes:
    """Encode filtered RGB8 scanlines as a PNG file."""
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + _chunk(b"IHDR", ihdr) + _chunk(b"IDAT", zlib.compress(raw_rows, 9)) + _chunk(b"IEND", b"")


def write_icon(path: Path, label: str = "") -> None:
    """Write a 512x512 icon0.png to `path`, creating parent directories."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(encode_png(render_rgb(label)))


def main(argv: list[str] | None = None) -> int:
    """CLI entry point."""
    default_out = Path(__file__).resolve().parents[2] / "ps4" / "pkg" / "sce_sys" / "icon0.png"
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--label", default="PS4 PROBE", help="short text under the emblem (A-Z, 0-9, space, dash)")
    ap.add_argument("--out", type=Path, default=default_out)
    args = ap.parse_args(argv)
    write_icon(args.out, args.label)
    print(f"icon: wrote {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
