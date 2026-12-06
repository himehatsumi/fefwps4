# fefwps4 probe (Gate B)

Console-style PS4 program (C++17, OpenOrbis). It runs the tests below in order, riskiest last, and logs to three places:
the screen (scrolling log + live pad status line), a log file (fsync after every line) and a TCP server.

- Log file: first that works of `/data/fefwps4/probe.log`, `/user/data/fefwps4/probe.log`, `/download0/probe.log`, `/temp0/probe.log`.
- TCP: connect to PS4 port 9025 (`nc <ps4-ip> 9025`); it sends the whole log so far and closes.
- Each test is bracketed by `BEGIN <test>` / `END <test>`. If the last line in the file is a `BEGIN` with no `END`, that test crashed
  the process; `TIMEOUT:` means a test hung and was abandoned. `PROBE DONE` means all tests finished. Close with the PS button.
- Return codes are `0x%08x` (0 = success). Sizes print as bytes and MiB. Timestamps are seconds since process start.
- Built-in framebuffers use 32 MiB of direct memory, so memory results are 32 MiB lower than a bare process would see.

| Test | Measures |
|---|---|
| system | `kern.sdk_version`, `hw.ncpu`, firmware string, CPU mode, TSC frequency, CPUID (SSE4.2 POPCNT AVX AVX2 FMA F16C BMI1 BMI2 CX16 MOVBE) |
| io | list / file create-write-read-delete / mkdir on `/data`, `/data/fefwps4`, `/user/data`, `/download0`, `/temp0`, `/app0` (read only), `/mnt/usb0`, `/mnt/usb1`; 256 MiB sequential write (incl. fsync) and read speed (read may hit page cache) |
| memory | direct memory total/available, flexible available; `LARGEST` = biggest single direct alloc mapped CPU+GPU RW (WB_ONION); total obtainable in 256 MiB chunks, one byte touched per 4 KiB page |
| fixed | per candidate address: (a) reserve 1 GiB fixed, (b) map 64 MiB direct memory fixed + rw check, (c1/c2) anon mmap fixed via libc and `sceKernelMmap`; non-fixed placement; 32 GiB reserve. Occupied ranges are skipped, never overwritten |
| threads | 40 x 64 MiB stack threads (memory before/during/after), 1 x 128 MiB, `scePthreadSetaffinity` per core 0..7 (with the CPU the thread actually ran on), default priority |
| timing | ns per `sceKernelGetProcessTime` / `sceKernelReadTsc`; `sceKernelUsleep(1000)` avg/min/max over 100 |
| audio | 1 s of 440 Hz on the main port, 48 kHz S16 stereo, 256-sample grains |
| gpu | PM4 WRITE_DATA via `sceGnmSubmitCommandBuffers` + `sceGnmSubmitDone`; label polled for 2 s |
| signals | sigaction SIGSEGV/SIGBUS/SIGILL: read 0x10, write to PROT_READ page, `ud2`; reports signal, `si_code`, `si_addr`. Falls back to `sceKernelInstallExceptionHandler` if the first case is not caught |

Sources: `main.cpp` (init, orchestration, UI loop), `log.*`, `screen.*` + `font8x8.h`, `pad.*`, `net_log.*`, `runner.cpp` (per-test thread + timeout),
`test_*.cpp`, `common.h`. Build metadata is in `spike.json`.
