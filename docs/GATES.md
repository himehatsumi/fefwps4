# Gate results

Every measurement from the PC or the console goes here, newest first, with the date, the settings and the source log.

## Gate A: PC memory test

Pass: stable through boot, title screen and a battle map, with CPU footprint + video memory within about 4.5 GB.

| Date | app_memory_mb | file_cache_mb | Preset / output / fps | Footprint (peak) | Video memory | Result |
|---|---|---|---|---|---|---|
| 2026-12-06 | 6144 | 1536 | same Low settings as run 1 | 3.39 GB peak (3.1–3.2 GB steady) | 1.61 GB in use (driver allocations 2.6 GB) | **Stable for 128 s**, quit normally. The game's own file-cache figure was 1938 MiB at this budget. PC figures include PC-only copies (GPU mirrors of guest pools, texture-prep buffers) that unified memory on the PS4 avoids |
| 2026-12-06 | 4096 | 512 | Low: 720p, ratio 0.5, shadows 1024, handheld, reductions on, AO off, textures half + BC1, 30 fps, TAAU | 3.41 GB at the crash | 1.36 GB | **Crash at 28 s** while loading the save: the game's file-cache budget came out negative (logged as 17592186044306 MiB, overridden to 512), then a zstd decompression found its destination buffer too small (30 MB into 38 MB) → guest trap. Too small for the game's fixed budgets |
| 2026-12-06 | (default, 9 GiB guest) | (default) | user's Ultra-like: ratio 1.0, shadows 8192, 1080p, 60 fps, DLSS | 3.9 GB (4.13 GB) | 7.4 GB | Baseline from the existing install's log, not a test run |

## Gate B: console probe

### Run 1: 2026-12-06, PS4 Slim, FW 14.02 (GoldHEN), probe v01.00 (`cad314b`)

| Topic | Result | What it means for the port |
|---|---|---|
| CPU | 8 cores, TSC 1.594 GHz. SSE4.2, POPCNT, AVX, F16C, BMI1, CX16, MOVBE: yes. AVX2, FMA, BMI2: no | `-march=btver2` is right; the `compat` (no FMA) build is required |
| Cores for the app | Threads can be pinned to cores 0–5; 6 and 7 refuse (0x80020001) | Map the console's 3 guest cores plus helpers onto 6 host cores |
| Page size | `hw.pagesize` = 16 KiB | Upstream assumes 4 KiB pages: guest protection changes at 4 KiB granularity need care |
| Direct memory | 4608 MiB total, 4574 MiB free; one 4574 MiB allocation mapped CPU+GPU read/write works | The whole budget (CPU and GPU together) is about **4.5 GiB**, plus 413 MiB flexible memory |
| Fixed mappings | Reserve and direct-memory map at the exact address work at 0x10, 0x20, 0x40, 0x60, 0x71, 0x75, 0x78, 0x7C, 0x7E and 0x80 `_0000_0000` | **Upstream's address layout can stay as it is**: no module-base changes needed |
| Above that | 0x100_0000_0000: map fails (0x80020016). 0x800_0000_0000: map call hung (test timed out) | Stay below 0x100_0000_0000 |
| libc `mmap` MAP_FIXED | Fails everywhere (probe used the wrong flag values) | Use `sceKernelReserveVirtualRange` + `sceKernelMapDirectMemory`, not libc mmap |
| Thread stacks | Stacks come out of the 413 MiB flexible memory: only 6 threads with 64 MiB stacks fit; a 128 MiB stack fails | Upstream's 64 MiB host stacks per guest thread and the 128 MiB main stack don't fit: use smaller stacks or stacks carved from direct memory (`scePthreadAttrSetstackaddr`) |
| Storage | `/data` and `/data/fefwps4` writable; `/app0` read-only; `/user/data`, `/download0`, `/temp0` absent; no USB plugged in. 256 MiB: write 84.6 MiB/s (with fsync), read 78.1 MiB/s | Data on `/data/fefwps4/` works |
| Timing | `sceKernelReadTsc` 30 ns, `sceKernelGetProcessTime` 635 ns, `sceKernelUsleep(1000)` sleeps 1.8 ms on average | Use the TSC for timing; sleeps are coarse |
| Audio | Main port 48 kHz stereo s16, 187 grains in 1 s, no failures | AudioSink on sceAudioOut works |
| Pad, video out | Pad opened; 1920x1080 CPU framebuffer flips | Pre-boot settings screen can be CPU-drawn as planned |
| GPU submit | Log stops at `BEGIN gpu`: no result written | To redo in probe v2 |
| Signals | Not reached | To redo in probe v2 |
| TCP log server | Listening, but the PC's connection timed out | Fix in probe v2; FTP pull works |

### Probe v2: 2026-12-06, PS4 Slim, FW 14.02 (GoldHEN), `ps4/spikes/probe2` (FWPS00091)

Memory-model questions for the runtime port. All five tests completed; nothing hung.

| Test | Result |
|---|---|
| Alias: one 64 KiB direct block mapped at 0x60_0000_0000 and 0x78_0000_0000 | **Works**, with CPU-only prot and with GPU bits. Writes through either view are seen through the other. `FIXED\|NO_OVERWRITE` over our own reservation fails (0x8002000c); plain `FIXED` over the reservation succeeds |
| 4096 separate 16 KiB fixed direct mappings | All 4096 mapped, 7.9 µs per map, 0 readback errors; unmapping one by one 12.8 ms |
| Thread stacks in direct memory (`pthread_attr_setstack`) | 1 × 8 MiB and 16 × 8 MiB, 6 MiB recursion each: OK, flexible memory unchanged (438 MiB). Default stacks for comparison take 8 MiB each from flexible memory (438 → 310 MiB) |
| SIGSEGV handler maps direct memory at the faulting 16 KiB page and returns | **Works**: execution resumes and the value is written; `si_addr` is exact. A fresh page reads 0 |
| `sceKernelMprotect` / `mprotect` on 4 KiB inside a 16 KiB page | Call succeeds, but the whole enclosing 16 KiB page takes the protection (writes 4 KiB before and after also fault). Protection is effectively 16 KiB granular |

- Direct memory: 4608 MiB total, 4574 MiB largest free; flexible 438 MiB at start.
- The `ucontext` offsets the probe guessed for `mc_rip`/`mc_addr` are wrong (`mc_addr` read 0x246, which looks like rflags). Only crash reports need them; lazy commit needs `si_addr` alone. OpenOrbis ships no ucontext header; find the layout by dumping the raw words of a ucontext from a known fault.
- Consequences for the runtime: lazy commit through a SIGSEGV handler is viable; heap alias views can double-map the same direct memory; host thread stacks go in direct memory; the Win32 memory shim must track protection per 16 KiB page and apply the most permissive of its four 4 KiB guest pages.

## Headless boot (null GPU)

### Run: 2026-12-10, PS4 Slim, FW 14.02 (GoldHEN 2.4), `d5904ce` + boot-screen autostart, saved settings, empty save

Started without the settings screen, as the console's signed-in user (`sceUserServiceGetInitialUser` returned the real
user; the pad opened). Watched for 290 s, then closed from outside.

| What | Result |
|---|---|
| Module load | rtld, main, subsdk0-2 and sdk mapped and registered by 0.91 s; RomFS (`fefw.nup`, 252,686 files) indexed by 6.8 s |
| Services | hid, audren (REV16, 64 voices), hwopus up by 7.8 s; account save data opened at 16.4 s (0 files: fresh save) |
| Frames | From ~20 s, steady: 588 presents and ~3,530 command lists per 10 s (58.8 fps, median 17.0 ms, 1% low ~42 fps) |
| GPU work | ~2,940 draws/s and ~3,350 dispatches/s skipped (no translated shaders); fences and counters written on the CPU |
| Audio | Renderer updating at 200/s, 2 ADPCM voices playing throughout (null sink) |
| Memory | Footprint 1.83 GB, flat from 30 s on; system RAM 2.5 GB free of 5.0 GB |
| Stability | No crash, throw, watchdog freeze or log stall in 290 s. Log clock checked against the PC: 241.7 s over 241.9 s |
| State | Nothing new after the save opened: same pattern as the PC title screen before a button is pressed. Not proven without video; the game has no pad input yet |

### Run: 2026-12-10, same console, + DualShock 4 input (`ps4/game/pad_source.cpp`), scripted taps

The pad source feeds scePad through upstream's `map_pad` (Cross = A). A one-shot `auto_press` file tapped A for 150 ms
every 5 s from 25 s to 70 s; no person at the pad.

| What | Result |
|---|---|
| Pad | Opened for the signed-in user; every scripted tap reached the hid service (`pad: buttons 0x0001`, released after 150 ms) |
| First tap (25.0 s) | The game asks for the opening movie `Movie/Product/MV00_00.webm` at 26.2 s; skipped (no video decoder in the build) |
| After | PCM16 voices start by ~37 s (none before); 18 playing voices at 47 s, 19 from 57 s (title: 2 ADPCM voices) |
| Stability | No crash, throw or stall through 120 s; closed from outside |
| State | Past the title, into the opening scene (inferred from the movie request and the audio; no video yet) |

### Run: 2026-12-10, same console, + sceAudioOut sink (`ps4/platform/replace/audio_out_orbis.cpp`)

| | |
|---|---|
| Sink | `host audio sink: sceAudioOut`, main port 48000 Hz, 2 channels, grain 256, output thread at priority 320 |
| Queue | avg 39.2–41.7 ms (35–45 ms) per 10 s window; guest delivers 47976–48189 frames/s |
| Underruns | 1 in 110 s (at 63 s, a 39 ms renderer frame); no drops |
| Stability | alive at 150 s (sentinel), killed cleanly |
| Not checked | sound heard on the TV; 6-channel downmix; volume above 100% |
