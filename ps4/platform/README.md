# Orbis platform layer (Phase 3)

PS4 versions of the Windows-only parts of the upstream runtime: memory (direct memory, fixed GPU-visible mappings), threads and
scheduling (scePthread), sync (pthread), time, files and saves under `/data/fefwps4/`, audio (`AudioSink` on sceAudioOut),
input (scePad into `nxrt::input`), logging and crash reports.

## Phase 2b A: compiling the upstream runtime (Win32 shim)

`python host/scripts/ps4_runtime.py compile [--jobs N]` compiles the runtime to `out/ps4build/rtobj/` (resumable, hash cached);
`list` prints every non-`as_is` source with its note (the Phase 3 work list); `undefined` prints symbols no runtime object defines.
Build agents import `compile_runtime(jobs)` (object paths) and `RUNTIME_LINK_FLAGS`/`RUNTIME_LINK_LIBS`.

- `runtime_manifest.json`: one disposition per upstream source (`as_is`, `replaced`, `stubbed`, `excluded`), first matching glob wins.
- `win32/include/`: fake Windows headers (`windows.h`, `psapi.h`, `tlhelp32.h`, `dbghelp.h`, `bcrypt.h`, `avrt.h`, `mmsystem.h`,
  `intrin.h`) first on the include path, plus two force-included headers: `nxw_crt.h` (MSVC CRT names, `__try/__except` as plain
  `if/else`: nothing is caught) and `nxw_std.h` (`std::atomic_ref`, `convertible_to`, `bit_width`, `u8string` = `std::string`; the
  runtime is compiled with `-fno-char8_t` because OpenOrbis' libc++ 11 `filesystem::path` is UTF-8 `char` only).
  Path-taking `...W` functions have `const char*` (UTF-8) overloads for `path.c_str()`.
- `win32/*.cpp`: real implementations (sync on a parking lot, handles, threads on pthread, clocks, POSIX files, strings,
  environment) and `stubs.cpp`, the logging stubs that fail with `ERROR_CALL_NOT_IMPLEMENTED` (Suspend/GetThreadContext, COM, stack walking, toolhelp, logical-processor info).
  `GetModuleHandle(nullptr)` is `&__text_start`; named system DLLs are not found.
- `replace/`: neutral stubs for excluded upstream files that other code references (Vulkan-side texture services, play-mode
  vocabulary, audio devices, movie/album/HDR hooks, zstd compressor).
- Thread priority/affinity are recorded only; QPC is CLOCK_MONOTONIC in ns; the time zone is UTC. All of that is Phase 3.

## VM layer (virtual memory, faults, stacks)

`win32/vm_*.{h,cpp}` implement VirtualAlloc/Free/Protect/Query on PS4 direct memory.
- `vm_core`: platform-independent tracker. Per 4 KiB guest page state (free/reserved/committed + logical protect), backing per 16 KiB host
  block across allocations. `MEM_COMMIT` only marks pages; a block gets a zeroed physical block at its first touch, mapped with the union of
  its committed pages' protections, EXEC stripped (a block whose pages are all NOACCESS is never backed). Re-commit of a committed page keeps
  its contents; a decommitted-then-committed page in a live block is zeroed. The backend is an interface (`VmBackend`): `vm_orbis.cpp`
  (64 MiB direct-memory chunks up to `nxw_vm_set_pool_cap()`, default all available minus 64 MiB; fixed reservations; unmap re-reserves) and
  `vm_mock.h` (host tests, `tests/test_vm_core.py`).
- `vm_fault.cpp`: SIGSEGV/SIGBUS handler (FreeBSD flag values spelled out; the OpenOrbis headers are musl): lazy backing, then vectored
  handlers (`AddVectoredExceptionHandler`), then the unhandled filter, then `/data/fefwps4/crash.log` (includes 64 raw ucontext qwords and
  `__text_start`: find `rip` from them). Pool exhaustion is fatal with "out of PS4 direct memory". `nxw_thread_prepare()` gives a thread a
  64 KiB alternate signal stack.
- Thread stacks (`CreateThread`) and the 128 MiB game thread are `nxw_stack_alloc()` memory: lazy, 16 KiB no-access guard below, top 64 KiB
  backed at once. CreateThread stacks are leaked at thread end (counted in the stats).
- File mappings fail with `ERROR_NOT_SUPPORTED` (`[memory] heap_section = 0`).
- Known limit: protection is 16 KiB granular, so a read-only 4 KiB page that shares a block with a writable one does not trap writes
  (write watch can miss them).
