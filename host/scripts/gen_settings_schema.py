"""Generate ps4/boot/settings_schema.json (and settings_schema.inc) from the PC launcher's settings page.

How it works: the TABS and PRESETS array literals are cut out of upstream/launcher/src/pages/settings.js (by bracket matching on the
`const TABS = [` / `const PRESETS = [` lines), evaluated by a short Node script with stubbed helpers (IS_LINUX=false, lowerOf, ...), and
serialised to JSON (functions such as normalize/lockedIf drop out). English labels come from upstream/launcher/src/locales/en.js (a key
that is missing there is kept as the label). Python then maps the result to the PS4 schema: every field gets file / section / key(s),
type, choices [{value,label}], default, and `"ps4": "unavailable"` plus a `reason` for PC-only fields (the table PC_ONLY below, any field
stored in the launcher's own config, any NVIDIA-only field). PS4 extras (the PS4 Slim preset, memory fields, warnings) are added here.

Needs `node` on PATH. Output is deterministic. Usage: python gen_settings_schema.py [--check]
  --check   exit 1 if the committed files differ from what would be generated (no writing).
"""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
SETTINGS_JS = REPO / "upstream" / "launcher" / "src" / "pages" / "settings.js"
LOCALE_EN = REPO / "upstream" / "launcher" / "src" / "locales" / "en.js"
OUT_JSON = REPO / "ps4" / "boot" / "settings_schema.json"
OUT_INC = REPO / "ps4" / "boot" / "settings_schema.inc"
SCHEMA_VERSION = 1

TAB_TITLES = {"display": "Display", "graphics": "Graphics", "audio": "Audio", "controls": "Controls", "launcher": "System"}
TAB_IDS = {"launcher": "system"}

# Fields that cannot work on the PS4 (field id -> reason). Anything in the launcher's own config file or marked NVIDIA-only is added too.
PC_ONLY = {
    "window_mode": "The PS4 always runs full screen",
    "size": "The PS4 has no game window",
    "ultrawide": "The PS4 output is always 16:9",
    "vsync": "The PS4 always syncs to the display",
    "frame_gen": "Frame generation needs a PC graphics card",
    "upscaler": "The PS4 uses TAAU only; DLSS, FSR 3 and XeSS are PC-only",
    "gpu": "The PS4 has one GPU",
    "fsr_dll": "FSR 3 is PC-only",
    "dlss_dll": "DLSS is PC-only",
    "xess_dll": "XeSS is PC-only",
    "mute_unfocused": "The PS4 has no game window",
    "hd_haptics": "Needs a DualSense speaker",
    "jc2_mouse": "The PS4 has no mouse",
    "save_dir": "Saves are kept in /data/fefwps4/save",
    "lsfg": "PC-only (Linux frame generation)",
    "lsfg_multiplier": "PC-only (Linux frame generation)",
    "lsfg_flow_scale": "PC-only (Linux frame generation)",
    "lsfg_performance": "PC-only (Linux frame generation)",
}
# Choices that the PS4 cannot use: field id -> {value: reason}
CHOICE_UNAVAILABLE = {
    "output": {v: "The PS4 output is 16:9 only" for v in ("window", "2560x1080", "3440x1440", "5120x1440")},
    "fps_target": {"120": "The PS4 output is limited to 60 Hz"},
}
WARN_TEXT = "Too heavy for the PS4: may run out of memory"
# Choices that probably do not fit the PS4's memory: field id -> values
CHOICE_WARN = {
    "render_ratio": ["1.0"],
    "shadow_size": ["4096", "8192"],
    "output": ["1440p", "2160p"],
}
# Stored spellings the PC launcher normalises (see the normalize() functions in settings.js): field id -> {alias: value}
ALIASES = {
    "output": {"4k": "2160p"},
    "upscaler": {"fsr": "fsr3"},
    "ambient_occlusion": {"on": "1", "true": "1", "yes": "1", "off": "0", "false": "0", "no": "0"},
}

PS4_SLIM = {
    "output": "1080p", "render_ratio": "0.5", "shadow_size": "1024", "quality": "handheld", "reflections": "reduced",
    "ambient_occlusion": "0", "crowd_detail": "reduced", "scenery_detail": "reduced", "fps_target": "30",
    "texture_detail": "half", "astc_bc": "bc1", "upscaler": "taau",
}

NODE_SCRIPT = r"""
const fs = require('fs');
const [,, jsPath, localePath] = process.argv;
const src = fs.readFileSync(jsPath, 'utf8');
function literal(startRe) {
  const m = startRe.exec(src);
  if (!m) throw new Error('not found: ' + startRe);
  let i = m.index + m[0].length - 1;            // at the opening bracket
  let depth = 0, q = null;
  for (let j = i; j < src.length; j++) {
    const c = src[j];
    if (q) { if (c === '\\') j++; else if (c === q) q = null; continue; }
    if (c === "'" || c === '"' || c === '`') { q = c; continue; }
    if (c === '/' && src[j + 1] === '/') { j = src.indexOf('\n', j); continue; }
    if (c === '/' && src[j + 1] === '*') { j = src.indexOf('*/', j) + 1; continue; }
    if (c === '[' || c === '{') depth++;
    if (c === ']' || c === '}') { depth--; if (depth === 0) return src.slice(i, j + 1); }
  }
  throw new Error('unbalanced: ' + startRe);
}
const IS_LINUX = false;
const lowerOf = (x) => String(x ?? '').trim().toLowerCase();
const switchOn = (x) => !['0', 'false', 'off', 'no'].includes(lowerOf(x));
const normalizeNumChoice = (v) => v, outputAllowsUltrawide = () => false;
const DETAIL_FULL = eval('(' + literal(/const DETAIL_FULL = \{/) + ')');
const TABS = eval('(' + literal(/const TABS = \[/) + ')');
const PRESETS = eval('(' + literal(/const PRESETS = \[/) + ')');
const lsrc = fs.readFileSync(localePath, 'utf8').replace(/^export const en\b/m, 'const en');
const en = new Function(lsrc + '\nreturn en;')();
process.stdout.write(JSON.stringify({ tabs: TABS, presets: PRESETS, strings: en.strings }));
"""


def run_node() -> dict:
    """Evaluate the launcher's TABS / PRESETS and English strings with Node; return the parsed JSON."""
    try:
        proc = subprocess.run(["node", "-", str(SETTINGS_JS), str(LOCALE_EN)], input=NODE_SCRIPT, capture_output=True,
                              text=True, encoding="utf-8", check=False)
    except FileNotFoundError:
        raise SystemExit("error: node not found on PATH (needed to evaluate settings.js)")
    if proc.returncode != 0:
        raise SystemExit(f"error: node failed:\n{proc.stderr}")
    return json.loads(proc.stdout)


ASCII_MAP = {"—": "-", "–": "-", "‘": "'", "’": "'", "“": '"', "”": '"', "→": "->",
             "×": "x", "≥": ">=", "≤": "<=", "…": "...", "·": "-", " ": " "}


def ascii_text(s: str) -> str:
    """The PS4 font is ASCII only: map common punctuation and drop the rest."""
    for k, v in ASCII_MAP.items():
        s = s.replace(k, v)
    return s.encode("ascii", "replace").decode("ascii")


class Builder:
    def __init__(self, data: dict) -> None:
        self.strings: dict[str, str] = data["strings"]
        self.data = data

    def t(self, key: str) -> str:
        return ascii_text(self.strings.get(key, key))

    def opt_name(self, label) -> str:
        """An option label: a dotted name is a locale key, anything else is shown as written; [a, b] reads 'a (b)'."""
        if isinstance(label, list):
            return f"{self.opt_name(label[0])} ({self.opt_name(label[1])})"
        return self.t(label) if "." in str(label) else str(label)

    def hint(self, key: str | None) -> str:
        if not key:
            return ""
        short = key.rsplit(".", 1)[0] + ".short"
        return self.t(short) if short in self.strings else self.t(key)

    def choices(self, f: dict, fid: str) -> list[dict]:
        out = []
        for o in f.get("options", []):
            value = str(o[0])
            c = {"value": value, "label": self.opt_name(o[1])}
            meta = o[2] if len(o) > 2 else {}
            if fid in CHOICE_UNAVAILABLE and value in CHOICE_UNAVAILABLE[fid]:
                c["ps4"] = "unavailable"
                c["reason"] = CHOICE_UNAVAILABLE[fid][value]
            elif meta.get("nv"):
                c["ps4"] = "unavailable"
                c["reason"] = "NVIDIA only"
            if value in CHOICE_WARN.get(fid, []):
                c["warn"] = WARN_TEXT
            out.append(c)
        return out

    def field(self, f: dict, file: str) -> dict:
        fid, typ = f["id"], f["type"]
        out: dict = {"id": fid, "label": self.t(f["label"]) if f.get("label") else fid}
        h = self.hint(f.get("hint"))
        if h:
            out["hint"] = h
        file = f.get("file", file)
        out["type"] = typ
        out["file"] = file
        if typ == "preset":
            return out
        if "keys" in f:
            out["section"], out["keys"] = f["sec"], f["keys"]
        else:
            out["section"], out["key"] = f["sec"], f["key"]
        if typ == "toggle":
            on, off = f.get("on", "1"), f.get("off", "0")
            out["choices"] = [{"value": on, "label": self.t(f["onLabel"]) if "onLabel" in f else "On"},
                              {"value": off, "label": self.t(f["offLabel"]) if "offLabel" in f else "Off"}]
            out["default"] = on if str(f.get("def", "0")).lower() in ("1", "true", "yes", "on", on.lower()) else off
        elif typ == "rate":
            out["choices"] = self.choices(f, fid)
            out["default"] = "30"
        elif typ == "range":
            out["max_percent"] = int(f.get("max", 1) * 100)
            out["step_percent"] = 10
            out["default"] = str(f.get("def", "1.0"))
        elif typ == "size":
            out["choices"] = self.choices(f, fid)
            out["default"] = "x".join(f["def"])
        else:
            if typ == "select":
                out["choices"] = self.choices(f, fid)
            if typ == "number":
                out["min"], out["max"] = f.get("min", 0), f.get("max", 0)
            out["default"] = str(f.get("def", ""))
        if fid in ALIASES:
            out["aliases"] = ALIASES[fid]
        reason = PC_ONLY.get(fid)
        if reason is None and file == "config":
            reason = "PC launcher option"
        if reason is None and f.get("nv"):
            reason = "NVIDIA only"
        if reason:
            out["ps4"] = "unavailable"
            out["reason"] = reason
        return out

    def build(self) -> dict:
        tabs = []
        for tab in self.data["tabs"]:
            groups = []
            for gi, g in enumerate(tab["groups"]):
                groups.append({
                    "id": g.get("id") or f"{tab['id']}{gi}",
                    "title": self.t(g["title"]),
                    "fields": [self.field(f, g.get("file", "game")) for f in g["fields"]],
                })
            tabs.append({"id": TAB_IDS.get(tab["id"], tab["id"]), "title": TAB_TITLES.get(tab["id"], self.t(tab["title"])),
                         "groups": groups})
        self._add_ps4_extras(tabs)
        presets = [{"id": "ps4_slim", "label": "PS4 Slim (default)", "values": dict(PS4_SLIM)}]
        for pid, label, values in self.data["presets"]:
            presets.append({"id": pid, "label": self.t(label), "values": dict(values)})
        return {"version": SCHEMA_VERSION, "source": "upstream/launcher/src/pages/settings.js", "default_preset": "ps4_slim",
                "tabs": tabs, "presets": presets}

    def _add_ps4_extras(self, tabs: list[dict]) -> None:
        def sel(fid, label, hint, section, key, values, default):
            return {"id": fid, "label": label, "hint": hint, "type": "select", "file": "game", "section": section, "key": key,
                    "choices": [{"value": str(v), "label": f"{v} MB"} for v in values], "default": str(default), "ps4_extra": True}
        system = next(t for t in tabs if t["id"] == "system")
        system["groups"].append({"id": "ps4_memory", "title": "Memory (advanced)", "fields": [
            sel("app_memory_mb", "Game memory", "Physical memory the game is told it has. Lower values leave more of the PS4's memory free.",
                "memory", "app_memory_mb", (5120, 6144, 7168), 6144),
            sel("file_cache_mb", "File cache", "How much game data is kept in memory. Lower values leave more memory for graphics.",
                "fefw", "file_cache_mb", (1024, 1536, 2048), 1536),
        ]})


def generate() -> tuple[str, str]:
    """Return (json text, inc text)."""
    schema = Builder(run_node()).build()
    text = json.dumps(schema, indent=1, ensure_ascii=True) + "\n"
    inc = ("// Generated by host/scripts/gen_settings_schema.py from settings_schema.json. Do not edit.\n"
           f'R"FWJSON({text.rstrip()})FWJSON"\n')
    return text, inc


def main(argv: list[str] | None = None) -> int:
    """CLI entry point."""
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--check", action="store_true", help="fail if the committed files are out of date")
    args = ap.parse_args(argv)
    text, inc = generate()
    if args.check:
        same = OUT_JSON.exists() and OUT_JSON.read_text(encoding="utf-8") == text and OUT_INC.exists() \
            and OUT_INC.read_text(encoding="utf-8") == inc
        if not same:
            print("settings schema is out of date: run host/scripts/gen_settings_schema.py", file=sys.stderr)
        return 0 if same else 1
    OUT_JSON.parent.mkdir(parents=True, exist_ok=True)
    OUT_JSON.write_text(text, encoding="utf-8", newline="\n")
    OUT_INC.write_text(inc, encoding="utf-8", newline="\n")
    schema = json.loads(text)
    fields = [f for t in schema["tabs"] for g in t["groups"] for f in g["fields"]]
    print(f"wrote {OUT_JSON.relative_to(REPO)}: {len(fields)} fields, "
          f"{sum(f.get('ps4') == 'unavailable' for f in fields)} unavailable, {len(schema['presets'])} presets")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
