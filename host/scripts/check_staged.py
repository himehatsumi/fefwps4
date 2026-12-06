"""Commit guard for fefwps4, run by .githooks/pre-commit and .githooks/commit-msg.

  check_staged.py staged          refuse game data and wrong author identity in the staged changes
  check_staged.py message <file>  refuse AI attribution lines in a commit message
"""

import fnmatch
import re
import subprocess
import sys

AUTHOR_NAME = "himehatsumi"
AUTHOR_EMAIL = "95652868+himehatsumi@users.noreply.github.com"
MAX_BYTES = 2 * 1024 * 1024  # large files are almost always build output or game data

# Paths that must never be committed: dumps, lifted code, caches, packages, saves.
BLOCKED = [
    "out/*", "build/*", "toolchain/*", "dump/*", "lifted/*", "save/*", "PLAN.md",
    "*/exefs/*", "exefs/*", "*/romfs/*", "romfs/*", "*/objcache/*", "*/shader_cache/*",
    "*.nso", "*.nro", "*.nca", "*.nsp", "*.xci", "*.nup", "*.npdm",
    "*.spv", "*.gcnpack", "*.texpack", "*.bc7", "*.preload.pack",
    "*pipeline_cache.bin", "*pipeline_keys.bin", "*romfs_cache.bin", "*programs.bin",
    "*.elf", "*.self", "*.prx", "*.sprx", "*eboot.bin", "*.pkg", "*.gp4",
    "*.mp4", "*.webm", "*.ivf",
]
LIFTED_NAME = re.compile(r"(^|/)(c_\d{3}\.cpp|module_[^/]+\.cpp|funcs\.h)$")
ATTRIBUTION = re.compile(r"co-authored-by:|generated with \[?claude|noreply@anthropic\.com", re.IGNORECASE)


def git(*args: str) -> str:
    return subprocess.run(["git", *args], check=True, capture_output=True, text=True).stdout


def check_identity() -> list[str]:
    ident = git("var", "GIT_AUTHOR_IDENT")
    m = re.match(r"(.*) <(.*)>", ident)
    if not m or (m.group(1), m.group(2)) != (AUTHOR_NAME, AUTHOR_EMAIL):
        return [f"author is '{ident.strip()}', expected '{AUTHOR_NAME} <{AUTHOR_EMAIL}>' "
                f"(git config user.name / user.email)"]
    return []


def check_paths() -> list[str]:
    problems = []
    for line in git("diff", "--cached", "--name-only", "--diff-filter=ACMR", "-z").split("\0"):
        path = line.strip()
        if not path or path == "upstream":
            continue
        if any(fnmatch.fnmatch(path, pat) for pat in BLOCKED) or LIFTED_NAME.search(path):
            problems.append(f"{path}: looks like game data or build output")
            continue
        size = int(git("cat-file", "-s", f":{path}").strip() or 0)
        if size > MAX_BYTES:
            problems.append(f"{path}: {size} bytes, over the {MAX_BYTES} byte limit")
    return problems


def main() -> int:
    if len(sys.argv) >= 2 and sys.argv[1] == "message":
        with open(sys.argv[2], encoding="utf-8", errors="replace") as f:
            text = "".join(l for l in f if not l.startswith("#"))
        problems = ["commit message has an AI attribution line"] if ATTRIBUTION.search(text) else []
    else:
        problems = check_identity() + check_paths()
    for p in problems:
        print(f"commit refused: {p}", file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
