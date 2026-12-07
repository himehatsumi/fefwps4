"""Build the GoldHEN BinLoader launcher payload: ps4/devtools/launcher/launcher.c -> out/devtools/launcher.bin.

The payload is a freestanding flat binary (entry at offset 0). Whether it installs the pkg is decided at run time by
/data/fefwps4/launcher.cfg (see devloop.py), so there is a single build.

Usage: python build_launcher.py
Needs clang, ld.lld and llvm-objcopy (found through toolchain/env.json, else next to clang).
"""
from __future__ import annotations

import json
import re
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
SRC = REPO / "ps4" / "devtools" / "launcher"
OUT = REPO / "out" / "devtools"
ENV_JSON = REPO / "toolchain" / "env.json"

CFLAGS = [
    "--target=x86_64-unknown-none-elf", "-ffreestanding", "-fno-builtin", "-nostdlib", "-fno-stack-protector",
    "-fPIE", "-fno-jump-tables", "-fno-asynchronous-unwind-tables", "-fno-unwind-tables", "-O2", "-Wall", "-Wextra",
    "-mno-red-zone", "-std=c11",
]
# Relocation types that would need a loader to fix up. The BinLoader copies the blob and jumps in, so none may remain.
BAD_RELOCS = re.compile(r"R_X86_64_(64|32|32S|RELATIVE|GLOB_DAT)\b")


class BuildError(Exception):
    """A build step failed."""


def tools() -> dict[str, Path]:
    """Locate clang, ld.lld, llvm-objcopy, llvm-readobj."""
    env = json.loads(ENV_JSON.read_text(encoding="utf-8")) if ENV_JSON.exists() else {}
    clang = Path(env.get("clang", r"C:\Program Files\LLVM\bin\clang.exe"))
    bindir = clang.parent
    found = {"clang": clang, "ld": Path(env.get("ld.lld", bindir / "ld.lld.exe"))}
    for name in ("llvm-objcopy", "llvm-readobj"):
        found[name] = bindir / f"{name}.exe"
    for key, path in found.items():
        if not path.exists():
            raise BuildError(f"{key} not found at {path}")
    return found


def run(cmd: list[object]) -> str:
    """Run a command, return stdout, raise BuildError with its output on failure."""
    res = subprocess.run([str(c) for c in cmd], capture_output=True, text=True)
    if res.returncode:
        raise BuildError(f"{' '.join(str(c) for c in cmd)}\n{res.stdout}{res.stderr}")
    return res.stdout + res.stderr


def build() -> Path:
    """Compile, link with linker.ld, check for relocations, flatten to a .bin."""
    t = tools()
    OUT.mkdir(parents=True, exist_ok=True)
    obj, elf, binf = OUT / "launcher.o", OUT / "launcher.elf", OUT / "launcher.bin"
    print("build_launcher: compiling launcher.c")
    print(run([t["clang"], *CFLAGS, "-c", SRC / "launcher.c", "-o", obj]), end="")
    relocs = run([t["llvm-readobj"], "--relocations", obj])
    bad = sorted({m.group(0) for m in BAD_RELOCS.finditer(relocs)})
    if bad:
        raise BuildError(f"object needs load-time relocations ({', '.join(bad)}); a flat payload cannot have them:\n{relocs}")
    print("build_launcher: linking")
    run([t["ld"], "-static", "-z", "norelro", "-T", SRC / "linker.ld", "-o", elf, obj])
    run([t["llvm-objcopy"], "-O", "binary", elf, binf])
    size = binf.stat().st_size
    print(f"build_launcher: wrote {binf} ({size} bytes)")
    return binf


def main() -> int:
    """CLI entry point."""
    try:
        build()
    except (BuildError, OSError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
