# fefwps4

A port of [fefw-recomp](https://github.com/metrist38/fefw-recomp), the static recompilation of *Fire Emblem: Fortune's Weave*, to a
jailbroken PS4, packaged as an fpkg.

> **Status: early.** The repo, plan and tooling are being set up. Nothing runs on the console yet. See
> [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the plan and [docs/GATES.md](docs/GATES.md) for measured results.

No game code or data is included here or ever will be. You need your own dump of the game (update 131072), made from a copy you
own; everything built from it stays on your PC and your PS4. See [LEGAL.md](LEGAL.md).

## How it fits together

```
your dump ──► host/scripts/build_ps4.py ──► out/pkg/fefwps4.pkg      (program only)   ──► install with GoldHEN
          └─► host/scripts/prepare_data.py ──► out/data/              (romfs, shaders,  ──► FTP to /data/fefwps4/
                                                                       textures, movies)
```

On the PS4, the app opens a settings screen first (the same options as the PC launcher, with PC-only ones greyed out), then
starts the game.

## Requirements

- PS4 with GoldHEN (fpkg install and FTP enabled)
- Windows PC with Python, Git and the tools installed by `host/scripts/setup_toolchain.py`
- Your own decrypted dump at update 131072 (`exefs/` + `romfs/`)

## Repo layout

| Path | What |
|---|---|
| `upstream/` | fefw-recomp at v0.6.1 (git submodule) |
| `patches/upstream/` | small patches on top of upstream |
| `ps4/` | console code: platform layer, GNM graphics, boot and settings screen, probes, pkg templates |
| `host/` | PC tools: shader compiler, build, data preparation and deploy scripts |
| `docs/` | architecture, building, PS4 setup, memory notes, gate results |
| `tests/` | host-side tests |

## Getting the source

```
git clone --recurse-submodules https://github.com/himehatsumi/fefwps4
git config core.hooksPath .githooks
```

## Licence

GPL-3.0-or-later, as upstream. See [LICENSE](LICENSE) and [LEGAL.md](LEGAL.md).
