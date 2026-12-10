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
    # build output, toolchains, local files
    "out/*", "build/*", "toolchain/*", "lifted/*", "save/*", "PLAN.md", "host/device.json", "CLAUDE.local.md",
    ".claude/settings.local.json",
    # console automation (local development tooling only)
    "ps4/devtools/*", "host/scripts/devloop.py", "host/scripts/build_launcher.py", "host/scripts/klog.py",
    "*.elf", "*.self", "*.prx", "*.sprx", "*.exe", "*.dll", "*.so", "*.pdb", "*.bin", "*.pkg", "*.gp4", "*.sfo",
    # game dump, containers, assets
    "dump/*", "*/exefs/*", "exefs/*", "*/romfs/*", "romfs/*", "*/objcache/*", "*/shader_cache/*",
    "*.nso", "*.nro", "*.nca", "*.nsp", "*.nsz", "*.xci", "*.xcz", "*.nup", "*.npdm",
    "*.zs", "*.szs", "*.sarc", "*.bfres", "*.bntx", "*.bfsar", "*.bwav", "*.bars", "*.msbt", "*.byml", "*.bgyml",
    "*.rstbl", "*.astc", "*.at9", "*.dds", "*.ktx",
    # caches and movies
    "*.spv", "*.gcnpack", "*.texpack", "*.bc7", "*.preload.pack", "*.mp4", "*.webm", "*.ivf", "*.mkv", "*.usm",
    # keys, firmware, credentials
    "*.keys", "*.key", "*.pem", "*.p12", "*.pfx", "*.pup", "*.PUP", "PS4UPDATE*", "*/PS4UPDATE*", ".env", ".env.*",
    "*credentials*", "*secrets*",
    # runtime output, archives
    "*.log", "*.dmp", "*.core", "*fefw_crash.txt", "*.sav", "*.zip", "*.7z", "*.rar", "*.tar", "*.gz", "*.zst",
]
IMAGES = ("*.png", "*.jpg", "*.jpeg", "*.webp", "*.bmp")
ALLOWED_IMAGES = {"ps4/pkg/sce_sys/icon0.png"}
# Added lines that point at someone's machine (personal paths, LAN addresses other than the example one).
PERSONAL = re.compile(r"[A-Za-z]:[\\/]+Users[\\/]|/home/[a-z]|192\.168\.(?!0\.100\b)\d+\.\d+")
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
            problems.append(f"{path}: looks like game data, build output, a key or a local file")
            continue
        if any(fnmatch.fnmatch(path.lower(), pat) for pat in IMAGES) and path not in ALLOWED_IMAGES:
            problems.append(f"{path}: images are not tracked (only {', '.join(sorted(ALLOWED_IMAGES))})")
            continue
        size = int(git("cat-file", "-s", f":{path}").strip() or 0)
        if size > MAX_BYTES:
            problems.append(f"{path}: {size} bytes, over the {MAX_BYTES} byte limit")
    return problems


def check_content() -> list[str]:
    problems = []
    diff = git("diff", "--cached", "-U0", "--no-color", "--diff-filter=ACMR", "--", ".", ":!host/scripts/check_staged.py")
    path = ""
    for line in diff.splitlines():
        if line.startswith("+++ "):
            path = line[6:] if line.startswith("+++ b/") else line[4:]
        elif line.startswith("+") and PERSONAL.search(line):
            problems.append(f"{path}: added line has a personal path or LAN address: {line[1:].strip()[:100]}")
    return problems


def main() -> int:
    if len(sys.argv) >= 2 and sys.argv[1] == "message":
        with open(sys.argv[2], encoding="utf-8", errors="replace") as f:
            text = "".join(l for l in f if not l.startswith("#"))
        problems = ["commit message has an AI attribution line"] if ATTRIBUTION.search(text) else []
    else:
        problems = check_identity() + check_paths() + check_content()
    for p in problems:
        print(f"commit refused: {p}", file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
