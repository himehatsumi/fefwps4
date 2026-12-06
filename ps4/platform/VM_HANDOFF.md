# VM layer handoff

## 1. Done (all brief items are implemented; nothing is half-edited)

Created, in `ps4/platform/win32/`: `vm_api.h`, `vm_core.h`, `vm_core.cpp`, `vm_mock.h` (header only, host tests), `vm_orbis.cpp`,
`vm_internal.h`, `vm_win32.cpp` (VirtualAlloc/Free/Protect/Query, IsBad*Ptr, ReadProcessMemory, file-mapping stubs returning
ERROR_NOT_SUPPORTED, stats, `nxw_stack_alloc/free`), `vm_fault.cpp` (SIGSEGV/SIGBUS bridge, vectored handlers, unhandled filter,
crash log, `nxw_thread_prepare`).
Also created: `tests/host/vm_core_driver.cpp`, `tests/test_vm_core.py`, and this file.

Changed: `ps4/platform/win32/stubs.cpp` (memory and exception stubs removed), `ps4/platform/win32/thread.cpp` (tracker stacks,
`nxw_thread_prepare` in the trampoline, stacks leaked at thread end), `ps4/game/fefw_ps4_main.cpp` (128 MiB game thread, VM stats logging
at three points, chdir, env config defaults `heap_section=0`, `heap_lazy_commit=false`, `fs/save_dir=/data/fefwps4/save`),
`ps4/platform/README.md` (VM section). The main session's edits to `core.cpp` and `launch.cpp` were left alone.

## 2. Build state

- `python host/scripts/ps4_runtime.py compile`: 180/180 objects, 0 failed.
- `python host/scripts/build_ps4.py link`: exit 0, ELF produced, no undefined symbols reported.
- `python -m unittest discover -s tests -q`: 32 tests OK (includes `tests/test_vm_core.py`, 14 driver sub-tests).
- No compile errors remain. Two errors hit on the way are fixed: Win32 macros clashing with the `w32::` constants (now prefixed `k`), and
  `sa.__sa_handler.sa_handler` (now `sa.sa_handler`); the `fefw_ps4_main.cpp` string literals with stray newlines are fixed.

## 3. Remaining steps (none are code work; all need the console)

1. Deploy and boot. Look at `fefw.log` for `heap: private memory`, the save path, and the three `vm:` stats lines.
2. If it faults, read `/data/fefwps4/crash.log` (raw ucontext qwords plus `__text_start` locate `rip`).
3. Call `nxw_thread_altstack_report()` once after `nxw_thread_prepare` and log it (main does not call it yet).
4. Console checks: sigaltstack with the FreeBSD layout; null-address 64 KiB-aligned `sceKernelReserveVirtualRange`; re-reserve after
   `sceKernelMunmap`; `sceKernelMprotect` prot 0 on a direct mapping; sigaction rc for signals 10 and 11.

## 4. Decisions and doubts

- tracker covers the 47-bit space; w32 constants prefixed `k`.
- Top 64 KiB of each thread stack is backed at creation (a thread touches its stack before it has an alternate stack).
- Fault path never allocates (free list sized for the pool cap; metadata created at commit time).
- IsBad*Ptr treats pointers the tracker does not know as accessible.
- Host reservation is shared per 16 KiB block via neighbour checks, not a refcount.
- Exhaustion/re-entry: crash.log first, nxrt log best effort (could hang if the faulting thread holds the log lock), then abort.
- Vectored handler list is double-buffered; a reader stalled across two updates could see a torn list.
- Read-only backed blocks get one retry per thread/page before the handlers run (doubles traps for write-watch faults).
- Protection is 16 KiB granular (union of the block's pages), so write_watch can miss writes to a read-only page sharing a block with a
  writable one.
- Environment variables (not `config_set`) carry the pre-init config defaults, because `nxrt::init` reloads the ini.
- `CreateThread` stacks are leaked at thread end and counted in the stats.
