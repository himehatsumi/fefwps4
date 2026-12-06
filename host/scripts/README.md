# Host scripts

| Script | What |
|---|---|
| `setup_toolchain.py` | downloads and pins OpenOrbis, LLVM, PkgTool, Mesa and a Python 3.13 venv into `toolchain/` |
| `apply_patches.py` | applies `patches/upstream/` to `upstream/` |
| `build_ps4.py` | dump → verify → lift → compile → link → fself → pkg |
| `prepare_data.py` | romfs, shader pack, texture cache, transcoded movies → `out/data/` |
| `deploy.py` | FTP to GoldHEN: data to `/data/fefwps4/`, logs back |
| `gen_settings_schema.py` | PC launcher settings → `ps4/boot/settings_schema.json` |
| `check_staged.py` | used by `.githooks/pre-commit`: refuses game data and wrong author identity |
