"""Build a PS4 fpkg from a project directory described by a spike.json, using the OpenOrbis toolchain.

Steps: compile (incremental) -> link -> fself -> stage sce_sys/sce_module -> param.sfo -> gp4 -> pkg.
Toolchain paths come from toolchain/env.json (written by setup_toolchain.py). Output goes to out/spikes/<name>/.

Usage: python ps4pkg.py <project_dir> [--out-dir DIR] [-D NAME[=VALUE] ...]
"""
from __future__ import annotations

import argparse
import glob
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import make_icon

REPO = Path(__file__).resolve().parents[2]
ENV_JSON = REPO / "toolchain" / "env.json"
TITLE_ID_RE = re.compile(r"^[A-Z]{4}[0-9]{5}$")
CONTENT_ID_RE = re.compile(r"^[A-Z]{2}[A-Z0-9]{4}-([A-Z]{4}[0-9]{5})_00-[A-Z0-9]{16}$")
VERSION_RE = re.compile(r"^[0-9]{2}\.[0-9]{2}$")
HEADER_SUFFIXES = {".h", ".hpp", ".hh", ".inl"}
REQUIRED_KEYS = ("title", "title_id", "content_id", "version", "sources")


class BuildError(Exception):
    """A build step failed or the project description is invalid."""


def validate_title_id(title_id: str) -> None:
    """Require 4 uppercase letters followed by 5 digits."""
    if not TITLE_ID_RE.match(title_id):
        raise BuildError(f"invalid title_id {title_id!r}: expected 4 uppercase letters + 5 digits (e.g. FWPS00090)")


def validate_content_id(content_id: str, title_id: str) -> None:
    """Require XXYYYY-TITLEID_00-<16 chars A-Z0-9> with TITLEID equal to title_id."""
    m = CONTENT_ID_RE.match(content_id)
    if not m:
        raise BuildError(f"invalid content_id {content_id!r}: expected XXYYYY-TITLEID_00-<16 of A-Z0-9>")
    if m.group(1) != title_id:
        raise BuildError(f"content_id {content_id!r} names title {m.group(1)}, but title_id is {title_id}")


def validate_spec(spec: dict) -> None:
    """Check required keys and id formats of a spike.json mapping."""
    missing = [k for k in REQUIRED_KEYS if k not in spec]
    if missing:
        raise BuildError(f"spike.json is missing keys: {', '.join(missing)}")
    validate_title_id(spec["title_id"])
    validate_content_id(spec["content_id"], spec["title_id"])
    if not VERSION_RE.match(spec["version"]):
        raise BuildError(f"invalid version {spec['version']!r}: expected NN.NN")


def load_env() -> dict:
    """Read toolchain/env.json and compute the environment for toolchain executables."""
    if not ENV_JSON.exists():
        raise BuildError(f"{ENV_JSON} not found; run host/scripts/setup_toolchain.py")
    return json.loads(ENV_JSON.read_text(encoding="utf-8"))


def tool_environment(env: dict) -> dict[str, str]:
    """Process environment with OO_PS4_TOOLCHAIN (and DOTNET_ROLL_FORWARD if pinned) set."""
    out = dict(os.environ)
    out["OO_PS4_TOOLCHAIN"] = env["OO_PS4_TOOLCHAIN"]
    if env.get("dotnet_roll_forward"):
        out["DOTNET_ROLL_FORWARD"] = env["dotnet_roll_forward"]
    return out


def run(cmd: list[str], cwd: Path, tool_env: dict[str, str]) -> None:
    """Run a command; raise BuildError with its output on failure."""
    proc = subprocess.run(cmd, cwd=cwd, env=tool_env, capture_output=True, text=True)
    if proc.returncode != 0:
        raise BuildError(
            f"command failed (exit {proc.returncode}): {subprocess.list2cmdline(cmd)}\n{proc.stderr}{proc.stdout}"
        )


def expand_sources(project: Path, patterns: list[str]) -> list[Path]:
    """Expand source globs relative to the project directory into a sorted, de-duplicated list."""
    found = sorted({Path(p).resolve() for pat in patterns for p in glob.glob(str(project / pat), recursive=True) if Path(p).is_file()})
    if not found:
        raise BuildError(f"no sources matched {patterns} in {project}")
    return found


def object_path(project: Path, src: Path, obj_dir: Path) -> Path:
    """Object file path for a source, flattening its relative directory into the name."""
    try:
        rel = src.relative_to(project).with_suffix(".o")
        return obj_dir / "__".join(rel.parts)
    except ValueError:  # a shared source outside the project dir (e.g. ../../common/x.cpp)
        try:
            rel = src.relative_to(REPO).with_suffix(".o")
        except ValueError:
            rel = Path(src.name).with_suffix(".o")
        return obj_dir / ("ext__" + "__".join(rel.parts))


def newest_mtime(paths: list[Path]) -> float:
    """Newest modification time among paths (0 if empty)."""
    return max((p.stat().st_mtime for p in paths), default=0.0)


def header_files(include_dirs: list[Path]) -> list[Path]:
    """All header files below the include directories."""
    return [p for d in include_dirs if d.is_dir() for p in d.rglob("*") if p.suffix in HEADER_SUFFIXES]


def is_stale(obj: Path, src: Path, deps_mtime: float) -> bool:
    """True when the object is missing or older than its source, spike.json or any project header."""
    return not obj.exists() or obj.stat().st_mtime < max(src.stat().st_mtime, deps_mtime)


def compile_command(env: dict, src: Path, obj: Path, spec: dict, project: Path, defines: list[str]) -> list[str]:
    """clang/clang++ command line for one source file."""
    cxx = src.suffix in {".cpp", ".cc", ".cxx"}
    cmd = [env["clang++"] if cxx else env["clang"], *env["compile_flags"], "-O2"]
    if cxx:
        cmd.append("-std=gnu++17")  # OpenOrbis libc++ needs GNU extensions (nanosleep)
    cmd += [f"-I{project / d}" for d in spec.get("include_dirs", [])]
    cmd += [f"-D{d}" for d in [*spec.get("defines", []), *defines]]
    return [*cmd, "-c", "-o", str(obj), str(src)]


def compile_all(env: dict, spec: dict, project: Path, out_dir: Path, defines: list[str], tool_env: dict) -> list[Path]:
    """Compile every source that is stale; return all object paths."""
    obj_dir = out_dir / "obj"
    obj_dir.mkdir(parents=True, exist_ok=True)
    include_dirs = [project / d for d in spec.get("include_dirs", [])]
    deps_mtime = newest_mtime([project / "spike.json", *header_files(include_dirs)])
    objs: list[Path] = []
    built = skipped = 0
    for src in expand_sources(project, spec["sources"]):
        obj = object_path(project, src, obj_dir)
        objs.append(obj)
        if is_stale(obj, src, deps_mtime):
            run(compile_command(env, src, obj, spec, project, defines), project, tool_env)
            built += 1
        else:
            skipped += 1
    print(f"[1/6] compile: {built} built, {skipped} up to date")
    return objs


def link(env: dict, spec: dict, objs: list[Path], elf: Path, tool_env: dict) -> None:
    """Link objects into an ELF with ld.lld."""
    libs = spec.get("libs", env["link_libs"])
    cmd = [env["ld.lld"], *env["link_flags"], "-o", str(elf), *libs, env["link_crt"], *map(str, objs)]
    run(cmd, elf.parent, tool_env)
    print(f"[2/6] link: {elf.name}")


def make_fself(env: dict, elf: Path, stage: Path, tool_env: dict) -> None:
    """Convert the ELF into stage/eboot.bin."""
    oelf = elf.with_suffix(".oelf")
    cmd = [env["create-fself"], "-in", str(elf), "--out", str(oelf), "--eboot", "eboot.bin", *env["fself_flags"]]
    run(cmd, stage, tool_env)
    print("[3/6] fself: eboot.bin")


def sfo_entries(spec: dict) -> list[tuple[str, str, int, str]]:
    """param.sfo entries as (key, type, maxsize, value), matching OpenOrbis build.bat."""
    return [
        ("APP_TYPE", "Integer", 4, "1"),
        ("APP_VER", "Utf8", 8, spec["version"]),
        ("ATTRIBUTE", "Integer", 4, "0"),
        ("CATEGORY", "Utf8", 4, "gd"),
        ("CONTENT_ID", "Utf8", 48, spec["content_id"]),
        ("DOWNLOAD_DATA_SIZE", "Integer", 4, "0"),
        ("SYSTEM_VER", "Integer", 4, "0"),
        ("TITLE", "Utf8", 128, spec["title"]),
        ("TITLE_ID", "Utf8", 12, spec["title_id"]),
        ("VERSION", "Utf8", 8, spec["version"]),
    ]


def make_sfo(env: dict, spec: dict, stage: Path, tool_env: dict) -> None:
    """Create stage/sce_sys/param.sfo with PkgTool."""
    pkgtool = env["PkgTool.Core"]
    sfo = "sce_sys/param.sfo"
    (stage / "sce_sys").mkdir(parents=True, exist_ok=True)
    run([pkgtool, "sfo_new", sfo], stage, tool_env)
    for key, typ, maxsize, value in sfo_entries(spec):
        run([pkgtool, "sfo_setentry", sfo, key, "--type", typ, "--maxsize", str(maxsize), "--value", value], stage, tool_env)
    print("[4/6] param.sfo")


ART = ("icon0.png", "pic0.png", "pic1.png")


def stage_assets(env: dict, spec: dict, project: Path, stage: Path, art_dir: Path | None = None) -> None:
    """Copy icon, right.sprx and sce_module/*.prx into the staging directory. Files of ART found in art_dir (a local, git-ignored
    folder, see make_art.py) take precedence over the project's own icon."""
    sample = Path(env["OO_PS4_TOOLCHAIN"]) / "samples" / "hello_world"
    about = stage / "sce_sys" / "about"
    about.mkdir(parents=True, exist_ok=True)
    shutil.copy2(sample / "sce_sys" / "about" / "right.sprx", about / "right.sprx")
    modules = stage / "sce_module"
    shutil.rmtree(modules, ignore_errors=True)
    modules.mkdir()
    for prx in sorted((sample / "sce_module").glob("*.prx")):
        shutil.copy2(prx, modules / prx.name)
    for name in ART:
        (stage / "sce_sys" / name).unlink(missing_ok=True)
        if art_dir and (art_dir / name).is_file():
            shutil.copy2(art_dir / name, stage / "sce_sys" / name)
    own_icon = project / "sce_sys" / "icon0.png"
    icon = stage / "sce_sys" / "icon0.png"
    if icon.exists():
        pass
    elif own_icon.exists():
        shutil.copy2(own_icon, icon)
    else:
        make_icon.write_icon(icon, spec.get("icon_label", spec["title"])[:12])


def gp4_file_list(stage: Path) -> list[str]:
    """Stage-relative package file list: eboot.bin, sce_sys files, then sce_module/*."""
    modules = sorted(p.name for p in (stage / "sce_module").glob("*"))
    return [
        "eboot.bin",
        "sce_sys/about/right.sprx",
        "sce_sys/param.sfo",
        "sce_sys/icon0.png",
        *[f"sce_sys/{n}" for n in ART[1:] if (stage / "sce_sys" / n).is_file()],
        *[f"sce_module/{m}" for m in modules],
    ]


def make_pkg(env: dict, spec: dict, stage: Path, out_dir: Path, tool_env: dict) -> Path:
    """Run create-gp4 and PkgTool pkg_build; return the path of the produced .pkg."""
    files = " ".join(gp4_file_list(stage))
    run([env["create-gp4"], "-out", "pkg.gp4", f"--content-id={spec['content_id']}", "--files", files], stage, tool_env)
    print("[5/6] gp4")
    before = {p: p.stat().st_mtime for p in out_dir.glob("*.pkg")}
    run([env["PkgTool.Core"], "pkg_build", "pkg.gp4", str(out_dir)], stage, tool_env)
    produced = [p for p in out_dir.glob("*.pkg") if before.get(p) != p.stat().st_mtime]
    if not produced:
        raise BuildError(f"pkg_build reported success but no .pkg appeared in {out_dir}")
    pkg = max(produced, key=lambda p: p.stat().st_mtime)
    print(f"[6/6] pkg: {pkg} ({pkg.stat().st_size} bytes)")
    return pkg


def build(project: Path, out_dir: Path, spec_overrides: dict | None = None, defines: list[str] | None = None) -> Path:
    """Build the project into out_dir and return the .pkg path."""
    project = project.resolve()
    spec_file = project / "spike.json"
    if not spec_file.exists():
        raise BuildError(f"{spec_file} not found")
    spec = {**json.loads(spec_file.read_text(encoding="utf-8")), **(spec_overrides or {})}
    validate_spec(spec)
    env = load_env()
    tool_env = tool_environment(env)
    out_dir.mkdir(parents=True, exist_ok=True)
    stage = out_dir / "stage"
    stage.mkdir(exist_ok=True)
    objs = compile_all(env, spec, project, out_dir, defines or [], tool_env)
    elf = out_dir / "app.elf"
    link(env, spec, objs, elf, tool_env)
    make_fself(env, elf, stage, tool_env)
    stage_assets(env, spec, project, stage)
    make_sfo(env, spec, stage, tool_env)
    return make_pkg(env, spec, stage, out_dir, tool_env)


def main(argv: list[str] | None = None) -> int:
    """CLI entry point."""
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("project", type=Path, help="directory containing spike.json")
    ap.add_argument("--out-dir", type=Path, help="default: out/spikes/<project dir name>")
    ap.add_argument("-D", dest="defines", action="append", default=[], metavar="NAME[=VALUE]")
    args = ap.parse_args(argv)
    out_dir = args.out_dir or REPO / "out" / "spikes" / args.project.resolve().name
    try:
        build(args.project, out_dir, defines=args.defines)
    except BuildError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
