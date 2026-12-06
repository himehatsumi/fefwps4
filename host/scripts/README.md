# Host scripts

| Script | What |
|---|---|
| `setup_toolchain.py` | downloads and pins OpenOrbis, LLVM, PkgTool, Mesa and a Python 3.13 venv into `toolchain/` |
| `apply_patches.py` | applies `patches/upstream/` to `upstream/` |
| `build_ps4.py` | dump → verify → lift → compile → link → fself → pkg |
| `prepare_data.py` | romfs, shader pack, texture cache, transcoded movies → `out/data/` |
| `deploy.py` | FTP to GoldHEN (`push-pkg`, `pull`, `ls`, `pull-logs`) and TCP `log` stream; settings in git-ignored `host/device.json` |
| `gen_settings_schema.py` | PC launcher settings → `ps4/boot/settings_schema.json` |
| `check_staged.py` | used by `.githooks/pre-commit`: refuses game data and wrong author identity |
| `ps4pkg.py` | builds a project's `spike.json` into an fpkg (compile, link, fself, param.sfo, gp4, pkg) under `out/spikes/<name>/` |
| `build_spike.py` | `build_spike.py <name> [--pad-mb N]`: builds `ps4/spikes/<name>/` via ps4pkg; `--pad-mb` makes the big-ELF variant with the next title id |
| `make_icon.py` | generates the original 512x512 `icon0.png` (code-drawn emblem + pixel-font label) |
