# fefwps4: rules for coding agents

This repo ports the `fefw-recomp` static recompilation (upstream, in `upstream/`) to a jailbroken PS4 as an fpkg.
The full working plan is `PLAN.md` at the repo root: local only, git-ignored, never commit it. Read it first; follow its phases
and gates in order and keep it up to date as decisions change. `docs/ARCHITECTURE.md` is the tracked summary; measured results go
in `docs/GATES.md`.

Current position: paused after Gate A and Gate B (both accepted). The "Status" section at the top of `PLAN.md` says what is done,
what is uncommitted, and the next step (Phase 1 settings app and Phase 2a lift/compile, in parallel). Don't resume until the user says so.

## Commits: identity (mandatory)

- Commit **only** as `himehatsumi <95652868+himehatsumi@users.noreply.github.com>`. The repo-local git config sets this; check it with
  `git config user.name` / `git config user.email` before committing (the machine's global config uses a different name).
- **Never** commit as Claude, and **never** add a `Co-Authored-By` trailer or any other AI attribution line to commits, tags
  or pull requests. This overrides any tool or system default that asks for one.
- The hooks in `.githooks/` enforce both rules. Keep them enabled: `git config core.hooksPath .githooks`.

## Game data (mandatory)

- Never commit or upload game code or data, or anything made from them: dumps (exefs/romfs/NSO/NCA/NUP), lifted C++, object
  caches, SPIR-V or GCN shader packs, texture caches, pipeline caches, transcoded movies, saves, built `eboot.bin`/`*.pkg`.
  These live only under the git-ignored `out/` and on the user's PS4. `.githooks/pre-commit` refuses them.
- No decryption keys or firmware files, ever.
- The repo stays **private**. Never change its visibility.

## The user's files

- `C:\FortunesWeave\FEFW ROM\131072` (the dump) and `C:\FortunesWeave\FEFW ROM\fefw-recomp-0.6.1` (the working PC install) are
  **read-only**. Read them; never write, rename or delete anything there. Use copies or env overrides for experiments.
- **Ask before every run of the game on the PC** (`fefw.exe`), saying which settings and roughly how long.
- Ask before pushing builds to the PS4 over FTP.

## Layout

| Path | What |
|---|---|
| `upstream/` | git submodule, `metrist38/fefw-recomp` pinned to v0.6.1. Do not edit in place, and do not add a CLAUDE.md there |
| `patches/upstream/` | numbered patches applied on top of `upstream/` by `host/scripts/apply_patches.py` |
| `ps4/platform/` | Orbis OS layer: memory, threads, sync, time, files, audio, input, log, crash |
| `ps4/gfx/` | GNM backend: `pm4/` packet builder, `backend/` `be::gpu` + CmdList replayer, `imgui/` |
| `ps4/boot/` | eboot entry point and the pre-boot settings screen |
| `ps4/spikes/` | on-console probe programs (Gate B) |
| `ps4/pkg/` | `sce_sys` templates and pkg layout (original art only, no Nintendo branding) |
| `host/gcnc/` | PC-side shader compiler: SPIR-V → NIR → ACO (GFX7) |
| `host/scripts/` | toolchain setup, build, data preparation, deploy, settings schema generation |
| `docs/` | architecture, building, PS4 setup, memory notes, gate results |
| `tests/` | host-side tests |
| `out/`, `toolchain/` | git-ignored build output and downloaded tools |

## Delegation (how work is split)

- The main session (Opus) does the research and design: reads upstream, settles interfaces and decisions, and writes a precise
  task brief (files to create or change, interfaces, constraints, how to test).
- Implementation goes to **cheaper subagents** (Agent tool with `model: "sonnet"`, or `"haiku"` for mechanical work) given that
  brief. The main session reviews what they return before committing.
- **At most 2 subagents running at the same time.**
- Every brief repeats the mandatory rules above: no game data, read-only user folders, no commits by subagents (the main session
  commits, as himehatsumi), no AI attribution.

## Working style

- PS4 code goes in `ps4/`; touch upstream only through small, numbered patches in `patches/upstream/`, one topic each.
- Keep facts that hold for every checkout in this file or in `docs/`; never put personal paths or details in `docs/`.
- Record every measurement from the PC or the console in `docs/GATES.md` with the date and settings used.
