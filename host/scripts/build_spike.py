"""Build ps4/spikes/<name>/spike.json into a pkg under out/spikes/<name>/.

With --pad-mb N the build adds -DPROBE_PAD_MB=N and uses the next title id and a PAD content-id suffix, so the
big-ELF variant installs beside the normal one (output in out/spikes/<name>-pad<N>/).

Usage: python build_spike.py <name> [--pad-mb N]
       python build_spike.py --project <dir>   (a project outside ps4/spikes, e.g. ps4/boot; output in out/apps/<dir name>/)
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

import ps4pkg

REPO = ps4pkg.REPO
PAD_SUFFIX = "PAD"


def pad_overrides(spec: dict) -> dict:
    """Spec overrides for the padded variant: title id + 1, content id suffix ending in PAD."""
    prefix, number = spec["title_id"][:4], int(spec["title_id"][4:]) + 1
    if number > 99999:
        raise ps4pkg.BuildError(f"cannot increment title_id {spec['title_id']}")
    title_id = f"{prefix}{number:05d}"
    head = spec["content_id"].split("-")[0]
    suffix = spec["content_id"].rpartition("-")[2]
    content_id = f"{head}-{title_id}_00-{suffix[: len(suffix) - len(PAD_SUFFIX)]}{PAD_SUFFIX}"
    return {"title_id": title_id, "content_id": content_id, "title": f"{spec['title']} PAD"}


def main(argv: list[str] | None = None) -> int:
    """CLI entry point."""
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("name", nargs="?", help="directory name under ps4/spikes/")
    ap.add_argument("--project", type=Path, metavar="DIR", help="build this project directory (relative to the repo root or absolute)")
    ap.add_argument("--pad-mb", type=int, metavar="N", help="build the big-ELF variant padded by N MB")
    args = ap.parse_args(argv)
    if bool(args.name) == bool(args.project):
        ap.error("give either a spike name or --project DIR")
    if args.project:
        project = (REPO / args.project).resolve()
        out_name = project.name
        out_root = REPO / "out" / "apps"
    else:
        project = REPO / "ps4" / "spikes" / args.name
        out_name = args.name
        out_root = REPO / "out" / "spikes"
    overrides: dict | None = None
    defines: list[str] = []
    try:
        if args.pad_mb is not None:
            if args.pad_mb <= 0:
                raise ps4pkg.BuildError("--pad-mb must be positive")
            overrides = pad_overrides(json.loads((project / "spike.json").read_text(encoding="utf-8")))
            defines = [f"PROBE_PAD_MB={args.pad_mb}"]
            out_name = f"{out_name}-pad{args.pad_mb}"
        ps4pkg.build(project, out_root / out_name, overrides, defines)
    except (ps4pkg.BuildError, OSError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
