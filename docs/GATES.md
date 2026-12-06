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
