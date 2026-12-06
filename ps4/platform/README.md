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
  environment) and `stubs.cpp`, the logging stubs that fail with `ERROR_CALL_NOT_IMPLEMENTED` (VirtualAlloc/Free/Protect/Query,
  file mappings, vectored exception handlers, Suspend/GetThreadContext, COM, stack walking, toolhelp, logical-processor info).
  `GetModuleHandle(nullptr)` is `&__text_start`; named system DLLs are not found.
- `replace/`: neutral stubs for excluded upstream files that other code references (Vulkan-side texture services, play-mode
  vocabulary, audio devices, movie/album/HDR hooks, zstd compressor).
- Thread priority/affinity are recorded only; QPC is CLOCK_MONOTONIC in ns; the time zone is UTC. All of that is Phase 3.
