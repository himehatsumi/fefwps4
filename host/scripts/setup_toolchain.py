#!/usr/bin/env python3
"""Install and verify the pinned build toolchain into the git-ignored toolchain/ folder.

Components (one status line each: ok / installed / FAILED):
  * OpenOrbis PS4 Toolchain (pinned release, SHA-256 verified) -> toolchain/oo-ps4
  * LLVM (clang, clang++, ld.lld) from an existing install, major version >= 18
  * Python 3.13 venv for the upstream lifter -> toolchain/py313 (via uv)
  * .NET runtime for PkgTool.Core (netcoreapp3.0; roll-forward noted if no 3.x)

Writes toolchain/env.json (absolute paths, versions, official OpenOrbis flags).

Usage:
  python host/scripts/setup_toolchain.py            install / verify everything
  python host/scripts/setup_toolchain.py --check    verify only, never download/install
  python host/scripts/setup_toolchain.py --smoke    also build out/smoke/eboot.bin
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import os
import tarfile
import urllib.error
import urllib.request
from pathlib import Path

OO_VERSION = "v0.5.4"
OO_URL = (
    "https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/"
    f"{OO_VERSION}/toolchain-llvm-18.tar.gz"
)
OO_SHA256 = "3c7cd5bb593ca74fa1c13fd59f3938dc0fc07985167f7275063019e63abe4526"
OO_TAR_TOP = "OpenOrbis/PS4Toolchain"
OO_REQUIRED_FILES = (
    "bin/windows/create-fself.exe",
    "bin/windows/create-gp4.exe",
    "bin/windows/PkgTool.Core.exe",
    "link.x",
    "lib/crt1.o",
    "lib/libc.a",
    "include/orbis/libkernel.h",
)

LLVM_BIN = Path(r"C:\Program Files\LLVM\bin")
LLVM_MIN_MAJOR = 18
PY_VERSION = "3.13"
PKGTOOL_DOTNET_MAJOR = 3  # PkgTool.Core targets netcoreapp3.0
VENV_IMPORTS = "unicorn, capstone, lz4, elftools, zbic, zstandard"

# Official flags, from the OpenOrbis "PS4 SELF Project" template build.bat
# (toolchain/oo-ps4/extra/OpenOrbis PS4 SELF Project.zip). {OO} = toolchain root.
COMPILE_FLAGS = [
    "--target=x86_64-pc-freebsd12-elf", "-fPIC", "-funwind-tables",
    "-I{OO}/include", "-I{OO}/include/c++/v1",
]
LINK_FLAGS = [
    "-m", "elf_x86_64", "-pie", "--script", "{OO}/link.x", "--eh-frame-hdr",
    "-L{OO}/lib",
]
LINK_LIBS = ["-lc", "-lkernel", "-lc++"]
LINK_CRT = "{OO}/lib/crt1.o"
FSELF_FLAGS = ["--paid", "0x3800000000000011"]

SMOKE_C = "int main(void)\n{\n    return 0;\n}\n"

REPO = Path(__file__).resolve().parents[2]
TOOLCHAIN = REPO / "toolchain"
OO_DIR = TOOLCHAIN / "oo-ps4"
DOWNLOAD = TOOLCHAIN / "downloads" / "toolchain-llvm-18.tar.gz"
VENV_DIR = TOOLCHAIN / "py313"
VENV_PY = VENV_DIR / "Scripts" / "python.exe"
REQUIREMENTS = REPO / "upstream" / "recomp" / "requirements.txt"
ENV_JSON = TOOLCHAIN / "env.json"
SMOKE_DIR = REPO / "out" / "smoke"


class SetupError(Exception):
    """A component could not be installed or verified."""


def report(name: str, status: str, detail: str = "") -> None:
    print(f"[{status:>9}] {name}" + (f": {detail}" if detail else ""), flush=True)


def run(cmd: list[str], cwd: Path | None = None, extra_env: dict[str, str] | None = None) -> str:
    """Run a command, returning stdout; raise SetupError with output on failure."""
    try:
        proc = subprocess.run(
            cmd, cwd=cwd, capture_output=True, text=True, env={**os.environ, **(extra_env or {})}
        )
    except OSError as exc:
        raise SetupError(f"cannot run {cmd[0]}: {exc}") from exc
    if proc.returncode != 0:
        tail = (proc.stdout + proc.stderr).strip()[-800:]
        raise SetupError(f"{Path(cmd[0]).name} exited {proc.returncode}: {tail}")
    return proc.stdout


def sha256_of(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def oo_install_valid() -> bool:
    return all((OO_DIR / rel).is_file() for rel in OO_REQUIRED_FILES)


def download_archive() -> None:
    DOWNLOAD.parent.mkdir(parents=True, exist_ok=True)
    part = DOWNLOAD.with_suffix(".part")
    with urllib.request.urlopen(OO_URL) as resp, part.open("wb") as out:
        shutil.copyfileobj(resp, out)
    part.replace(DOWNLOAD)


def extract_archive() -> None:
    """Extract to a scratch dir, then move OpenOrbis/PS4Toolchain to oo-ps4.

    Extracting into a scratch dir avoids a case-insensitive clash between
    the tarball's `OpenOrbis/` and the final `oo-ps4` folder name.
    """
    scratch = TOOLCHAIN / "_extract"
    shutil.rmtree(scratch, ignore_errors=True)
    scratch.mkdir(parents=True)
    with tarfile.open(DOWNLOAD, "r:gz") as tar:
        tar.extractall(scratch, filter="data")
    src = scratch / OO_TAR_TOP
    if not src.is_dir():
        raise SetupError(f"{OO_TAR_TOP} not found in archive")
    shutil.rmtree(OO_DIR, ignore_errors=True)
    src.replace(OO_DIR)
    shutil.rmtree(scratch, ignore_errors=True)


def ensure_openorbis(check_only: bool) -> str:
    if oo_install_valid():
        report("openorbis", "ok", f"{OO_VERSION} at {OO_DIR}")
        return str(OO_DIR)
    if check_only:
        raise SetupError("toolchain/oo-ps4 missing or incomplete")
    if not DOWNLOAD.is_file() or sha256_of(DOWNLOAD) != OO_SHA256:
        download_archive()
        if sha256_of(DOWNLOAD) != OO_SHA256:
            raise SetupError("downloaded archive SHA-256 mismatch")
    extract_archive()
    if not oo_install_valid():
        raise SetupError("extracted toolchain is missing required files")
    report("openorbis", "installed", f"{OO_VERSION} at {OO_DIR}")
    return str(OO_DIR)


def ensure_llvm() -> dict[str, str]:
    tools = {name: LLVM_BIN / f"{name}.exe" for name in ("clang", "clang++", "ld.lld")}
    missing = [str(p) for p in tools.values() if not p.is_file()]
    if missing:
        raise SetupError(f"missing LLVM tools: {', '.join(missing)}")
    out = run([str(tools["clang"]), "--version"])
    match = re.search(r"clang version (\d+)\.(\d+)\.(\d+)", out)
    if not match:
        raise SetupError(f"cannot parse clang version: {out.splitlines()[:1]}")
    if int(match.group(1)) < LLVM_MIN_MAJOR:
        raise SetupError(f"clang {match.group(0)} < required major {LLVM_MIN_MAJOR}")
    version = ".".join(match.groups())
    report("llvm", "ok", f"clang {version} at {LLVM_BIN}")
    return {**{k: str(v) for k, v in tools.items()}, "llvm_version": version}


def venv_importable() -> bool:
    if not VENV_PY.is_file():
        return False
    try:
        run([str(VENV_PY), "-c", f"import {VENV_IMPORTS}"])
    except SetupError:
        return False
    return True


def ensure_venv(check_only: bool) -> tuple[str, str]:
    uv = shutil.which("uv")
    if uv is None:
        raise SetupError("uv not found on PATH")
    if not venv_importable():
        if check_only:
            raise SetupError("toolchain/py313 missing or lifter packages not importable")
        run([uv, "venv", str(VENV_DIR), "--python", PY_VERSION, "--allow-existing"])
        run([uv, "pip", "install", "--python", str(VENV_PY), "-r", str(REQUIREMENTS)])
        if not venv_importable():
            raise SetupError("venv packages still not importable after install")
        status = "installed"
    else:
        status = "ok"
    version = run([str(VENV_PY), "--version"]).strip()
    report("py313-venv", status, f"{version} at {VENV_DIR}")
    return str(VENV_PY), uv


def ensure_dotnet() -> dict[str, object]:
    dotnet = shutil.which("dotnet")
    if dotnet is None:
        raise SetupError("dotnet not found on PATH")
    runtimes = [
        line.split()[1]
        for line in run([dotnet, "--list-runtimes"]).splitlines()
        if line.startswith("Microsoft.NETCore.App ")
    ]
    if not runtimes:
        raise SetupError("no Microsoft.NETCore.App runtime installed")
    has_native = any(v.startswith(f"{PKGTOOL_DOTNET_MAJOR}.") for v in runtimes)
    detail = f"{len(runtimes)} runtimes, 3.x " + ("present" if has_native else "absent")
    if not has_native:
        detail += "; DOTNET_ROLL_FORWARD=Major required"
    report("dotnet", "ok", detail)
    return {
        "dotnet": dotnet,
        "dotnet_runtimes": runtimes,
        "dotnet_roll_forward": None if has_native else "Major",
    }


def expand(flags: list[str], oo: str) -> list[str]:
    return [f.replace("{OO}", oo) for f in flags]


def smoke_build(env: dict[str, object]) -> None:
    oo = str(env["OO_PS4_TOOLCHAIN"])
    SMOKE_DIR.mkdir(parents=True, exist_ok=True)
    src, obj = SMOKE_DIR / "main.c", SMOKE_DIR / "main.o"
    elf, oelf, eboot = SMOKE_DIR / "smoke.elf", SMOKE_DIR / "smoke.oelf", SMOKE_DIR / "eboot.bin"
    for stale in (obj, elf, oelf, eboot):
        stale.unlink(missing_ok=True)
    src.write_text(SMOKE_C, encoding="utf-8")
    run([str(env["clang"]), *expand(COMPILE_FLAGS, oo), "-c", "-o", obj.name, src.name], cwd=SMOKE_DIR)
    run(
        [str(env["ld.lld"]), *expand(LINK_FLAGS, oo), "-o", elf.name,
         *LINK_LIBS, LINK_CRT.replace("{OO}", oo), obj.name],
        cwd=SMOKE_DIR,
    )
    run(
        [str(env["create-fself"]), "-in", elf.name, "--out", oelf.name,
         "--eboot", eboot.name, *FSELF_FLAGS],
        cwd=SMOKE_DIR,
        extra_env={"OO_PS4_TOOLCHAIN": oo},
    )
    if not eboot.is_file() or eboot.stat().st_size == 0:
        raise SetupError("create-fself did not produce eboot.bin")
    sizes = ", ".join(f"{p.name}={p.stat().st_size}B" for p in (obj, elf, oelf, eboot))
    report("smoke", "ok", sizes)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--check", action="store_true", help="verify only; never download or install")
    parser.add_argument("--smoke", action="store_true", help="also build out/smoke/eboot.bin")
    args = parser.parse_args()

    env: dict[str, object] = {}
    failed = False

    def step(name: str, fn):  # noqa: ANN001, ANN202
        nonlocal failed
        try:
            return fn()
        except (SetupError, OSError, tarfile.TarError, urllib.error.URLError) as exc:
            report(name, "FAILED", str(exc))
            failed = True
            return None

    oo = step("openorbis", lambda: ensure_openorbis(args.check))
    llvm = step("llvm", ensure_llvm)
    venv = step("py313-venv", lambda: ensure_venv(args.check))
    dotnet = step("dotnet", ensure_dotnet)
    if failed or oo is None or llvm is None or venv is None or dotnet is None:
        return 1

    oo_bin = Path(oo) / "bin" / "windows"
    env = {
        "OO_PS4_TOOLCHAIN": oo,
        "openorbis_version": OO_VERSION,
        "clang": llvm["clang"],
        "clang++": llvm["clang++"],
        "ld.lld": llvm["ld.lld"],
        "llvm_version": llvm["llvm_version"],
        "python": venv[0],
        "uv": venv[1],
        "create-fself": str(oo_bin / "create-fself.exe"),
        "create-gp4": str(oo_bin / "create-gp4.exe"),
        "PkgTool.Core": str(oo_bin / "PkgTool.Core.exe"),
        **dotnet,
        "compile_flags": expand(COMPILE_FLAGS, oo),
        "link_flags": expand(LINK_FLAGS, oo),
        "link_libs": LINK_LIBS,
        "link_crt": LINK_CRT.replace("{OO}", oo),
        "fself_flags": FSELF_FLAGS,
    }
    if not args.check:
        ENV_JSON.write_text(json.dumps(env, indent=2) + "\n", encoding="utf-8")
        report("env.json", "ok", str(ENV_JSON))
    elif not ENV_JSON.is_file():
        report("env.json", "FAILED", "missing (run without --check)")
        return 1
    else:
        report("env.json", "ok", str(ENV_JSON))

    if args.smoke:
        try:
            smoke_build(env)
        except SetupError as exc:
            report("smoke", "FAILED", str(exc))
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
