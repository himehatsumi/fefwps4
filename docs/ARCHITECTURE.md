# Architecture

## Starting point

`upstream/` (fefw-recomp v0.6.1) has three layers:

| Layer | Upstream | Portable to PS4? |
|---|---|---|
| Lifted game code | `recomp/` lifts the game's AArch64 code into C++ (`void f_<addr>(Ctx*)`), about 226 translation units | Yes: GNU-style C++, no Windows or MSVC dependency. Built with the `compat` CPU variant (no FMA) for Jaguar |
| OS runtime (`nxrt`) | `runtime/src`: kernel, memory, IPC services, files, audio, exceptions | No: Win32 throughout. Needs an Orbis platform layer (`ps4/platform/`) |
| Graphics | `runtime/src/gfx/nvn`: NVN translated to Vulkan 1.3 | No: the PS4 has no Vulkan. Needs a GNM/PM4 backend (`ps4/gfx/`) behind the `be::gpu` seam (`runtime/src/gfx/nvn/nvn_gpu.h`) and the backend-neutral command records (`nvn_cmd.h`) |

## The PS4 design

- **One ELF image.** The lifted code and the runtime link into one `eboot.bin` (ld.lld, `x86_64-pc-freebsd12-elf`,
  `-march=btver2 -mno-fma`). The upstream indirect-call tables use 32-bit offsets, so everything stays within 4 GiB of one base.
- **Identity-mapped guest memory.** Guest pointers are host pointers. Guest memory is PS4 direct memory, mapped GPU-visible at
  fixed addresses, so the GPU reads guest memory pools with no copies. Module bases are chosen once Gate B shows which ranges
  can be mapped.
- **Shaders compiled on the PC.** Upstream already turns the game's shaders into SPIR-V at setup. `host/gcnc` compiles that
  SPIR-V to GCN (Mesa NIR → ACO, GFX7) into a shader pack.
- **GNM backend.** A PM4 packet builder for GFX7; NVN state becomes register state (GCN has no pipeline objects); the bindless
  texture and sampler pools become T#/S# arrays in memory; fences are end-of-pipe label writes; presenting is a sceVideoOut flip.
- **Pre-boot settings screen.** Drawn by the CPU into a framebuffer, so it works before the GNM backend does. Its option list
  is generated from the PC launcher's settings schema; PC-only options are shown greyed out.
- **Data on `/data/fefwps4/`.** The pkg holds only the program. Romfs, shader pack, texture cache and transcoded movies are
  built on the PC from the user's dump and copied over FTP.

## Phases and gates

| Step | Goal | Done when |
|---|---|---|
| Phase 0 | Repo, toolchain | Private repo pushed; toolchain installs from a script |
| **Gate A** | PC memory test | The game runs on a PS4-sized budget (about 4–4.5 GB, CPU + GPU) at low settings, or the port stops here |
| **Gate B** | Probe pkg on the console | Direct memory size, fixed mappings, large ELF, thread stacks, signals, audio, pad, video out, PM4 triangle measured |
| Phase 1 | Pre-boot settings screen | Settings screen works on the console and writes the same ini keys as the PC launcher |
| Phase 2 | PS4 build pipeline | Lifted code plus runtime link into `eboot.bin` and a pkg |
| Phase 3 | Orbis platform layer | Game boots headless (null GPU) to the title-screen state |
| Phase 4 | Shader compiler | The whole shader corpus compiles to GCN |
| Phase 5 | GNM backend | Clear screen → test scenes → title screen → battle map → full session at 30 fps |
| Phase 6 | Data preparation | `out/data/` built from the dump and synced to the console |
| Phase 7 | Performance | Core pinning, PGO, tuned presets |
