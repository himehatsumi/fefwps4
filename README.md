# fefwps4

PS4 port of [fefw-recomp](https://github.com/metrist38/fefw-recomp), the static recompilation of *Fire Emblem: Fortune's Weave*.
Builds an fpkg for consoles running GoldHEN.

This repo contains no game code or data. You need your own dump (update 131072). See [LEGAL.md](LEGAL.md).

## Status

Does not run yet. Rough estimates:

```
build pipeline     ███████████████████░  95%   lift, compile, link, fself, pkg
settings screen    ██████████████████░░  90%   pre-boot UI, writes fefw.ini
platform layer     ██████████████░░░░░░  70%   Win32 subset on libkernel: memory, threads, files, time
headless boot      █████████████████░░░  85%   null GPU, stable; past the title into the opening with pad input
input              ██████████░░░░░░░░░░  50%   DualShock 4 as player 1 via scePad, rumble; no gyro or touch yet
audio              ████████████████░░░░  80%   sceAudioOut main port, 48 kHz stereo (6 ch downmixed)
graphics           ░░░░░░░░░░░░░░░░░░░░   0%   software Vulkan (lavapipe) first
performance        ░░░░░░░░░░░░░░░░░░░░   0%
─────────────────────────────────────────
overall            ██████░░░░░░░░░░░░░░  30%
```

Graphics will start as software rendering (Mesa lavapipe under upstream's Vulkan renderer). A native GNM backend may come later.

Console measurements are logged in [docs/GATES.md](docs/GATES.md).

## Overview

The lifted game code is compiled for x86_64 FreeBSD (`btver2`, no FMA) and linked with upstream's runtime into a single eboot.
The runtime is Windows-only, so `ps4/platform/win32/` implements the subset of Win32 it uses on top of libkernel. Upstream is
otherwise untouched, apart from the patches in `patches/upstream/`.

The romfs (~250k files) is packed into one `.nup` file and read in place, since copying that many files to the console takes hours.

## Building

Requirements:

- Windows, Python 3, Git, Vulkan SDK headers
- PS4 with GoldHEN (FTP and fpkg install enabled)
- decrypted dump at update 131072 (`exefs/`, `romfs/`)
- ~30 GB free on the console, exFAT USB drive for the 27 GiB `.nup`

```
git clone --recurse-submodules https://github.com/himehatsumi/fefwps4
cd fefwps4
git config core.hooksPath .githooks
python host/scripts/setup_toolchain.py
copy host\device.example.json host\device.json
python host/scripts/build_ps4.py all
python host/scripts/pack_nup.py --romfs <dump>/romfs --out out/data/fefw.nup
python host/scripts/deploy.py push-pkg out/pkg/fefwps4.pkg
```

Copy `out/data/fefw.nup` and `out/ps4build/exefs/` to `/data/fefwps4/`, then install the pkg from GoldHEN.
See [docs/BUILDING.md](docs/BUILDING.md) and [docs/PS4_SETUP.md](docs/PS4_SETUP.md).

## Layout

```
upstream/           fefw-recomp v0.6.1 (submodule)
patches/upstream/   patches applied to upstream at build time
ps4/boot/           eboot entry, settings screen
ps4/game/           game main
ps4/platform/       Win32 compatibility layer
ps4/gfx/            graphics backend (not started)
ps4/spikes/         console probes
host/scripts/       build, pkg, deploy, data tools
host/gcnc/          shader compiler (on hold)
docs/               design notes, setup, measurements
tests/              host tests
```

## License

GPL-3.0-or-later, same as upstream.
