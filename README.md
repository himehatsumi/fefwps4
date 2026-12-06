# fefwps4

A port of [fefw-recomp](https://github.com/metrist38/fefw-recomp), the static recompilation of *Fire Emblem: Fortune's Weave*, to a
jailbroken PS4, packaged as an fpkg.

No game code or data is included here or ever will be. You need your own dump of the game (update 131072), made from a copy you
own; everything built from it stays on your PC and your PS4. See [LEGAL.md](LEGAL.md).

## Status

**Early: the game does not run yet.** A fun project with no promise that it ever will.

| | |
|---|---|
| Works on the console | The pkg installs and starts, the pre-boot settings screen works, the ~170 MB eboot loads, the game reads its data from `/data/fefwps4` |
| Partly working on the console | The memory layer (Win32 virtual memory over PS4 direct memory, pages backed on first touch): the address layout is reserved and the first game module loads, then the game still crashes (an uncaught C++ exception on a background thread) |
| Next | Boot the game headless (no graphics) to its title screen; then controller input and audio |
| Graphics | Plan: **software rendering** first. Mesa's lavapipe (Vulkan on the CPU) under upstream's own Vulkan renderer, if the PS4 lets the app run generated code. A native GPU backend may follow later as a speed-up |

Measured console and PC results are in [docs/GATES.md](docs/GATES.md), the design in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## How it fits together

```
your dump ─► host/scripts/build_ps4.py all ─► out/pkg/fefwps4.pkg  (settings screen + game, one eboot) ─► install with GoldHEN
          ├─► out/ps4build/exefs/            (game modules, main unpacked)                            ─► /data/fefwps4/exefs/
          └─► host/scripts/pack_nup.py ─────► out/data/fefw.nup      (the romfs as one 27 GiB file)    ─► /data/fefwps4/fefw.nup
```

- The game code is lifted from your dump by upstream's recompiler and compiled for the PS4's CPU. Upstream's Windows-only runtime
  runs on top of a small Win32 compatibility layer (`ps4/platform/win32/`), so upstream stays unmodified apart from tiny patches.
- On the PS4 the app opens a settings screen first: the same options as the PC launcher, with PC-only ones greyed out and a
  PS4 Slim preset. ✕ on **Play** starts the game; holding L1 at launch skips the screen.
- The romfs is packed into one `.nup` file because copying its ~250,000 small files to a USB drive or over FTP takes hours.
  The game reads the package in place.

## Requirements

- PS4 with GoldHEN (fpkg install and FTP enabled), and a homebrew file manager to copy from USB
- Windows PC with Python, Git, the Vulkan SDK (headers only) and the tools installed by `host/scripts/setup_toolchain.py`
- Your own decrypted dump at update 131072 (`exefs/` + `romfs/`)
- About 30 GB free on the PS4 and an exFAT USB drive (FAT32 can't hold the 27 GiB file)

## Quick start

```
git clone --recurse-submodules https://github.com/himehatsumi/fefwps4
cd fefwps4
git config core.hooksPath .githooks
python host/scripts/setup_toolchain.py
copy host\device.example.json host\device.json      # your PS4's IP and your dump folder
python host/scripts/build_ps4.py all                 # verify, lift, compile (about 10 minutes), link, pkg
python host/scripts/pack_nup.py --romfs <dump>/romfs --out out/data/fefw.nup
python host/scripts/deploy.py push-pkg out/pkg/fefwps4.pkg
```

Then copy `fefw.nup` and `out/ps4build/exefs/` to `/data/fefwps4/` on the console and install the pkg from GoldHEN's
Package Installer. Details: [docs/BUILDING.md](docs/BUILDING.md) and [docs/PS4_SETUP.md](docs/PS4_SETUP.md).

Optional, local only: `host/scripts/make_art.py <cover> [--wide <16:9 art>]` makes the home-screen icon and splash from your own
images into the git-ignored `out/art/`, and `pkg_title` in `host/device.json` sets the home-screen title.

## Repo layout

| Path | What |
|---|---|
| `upstream/` | fefw-recomp at v0.6.1 (git submodule) |
| `patches/upstream/` | small numbered patches on top of upstream |
| `ps4/boot/`, `ps4/common/` | the eboot entry point and the pre-boot settings screen |
| `ps4/game/` | the PS4 game main: loads the modules and starts the guest |
| `ps4/platform/` | the Win32 compatibility layer (threads, sync, files, time, memory, faults) and the runtime source manifest |
| `ps4/gfx/` | graphics backend (not started) |
| `ps4/spikes/` | console probe programs used to measure the PS4 |
| `host/scripts/` | build, runtime compile, pkg, data packing, art, deploy and settings-schema tools |
| `host/gcnc/` | native shader compiler (on hold while software rendering is tried first) |
| `docs/` | architecture, building, PS4 setup, memory notes, measured results |
| `tests/` | host-side tests (`python -m unittest discover -s tests`) |

## Licence

GPL-3.0-or-later, as upstream. See [LICENSE](LICENSE) and [LEGAL.md](LEGAL.md).
