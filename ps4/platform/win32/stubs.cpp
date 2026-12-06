// Win32 shim: LOGGING STUBS that fail (return 0/FALSE/nullptr and SetLastError(ERROR_CALL_NOT_IMPLEMENTED)).
// This file is the Phase 3 work list for the Windows APIs that need PS4-specific implementations once the console memory model is
// settled: thread suspension and context, COM, stack walking, toolhelp.
#include <tlhelp32.h>
#include <dbghelp.h>
#include <bcrypt.h>

#include <unistd.h>

#include "internal.h"

using nxw::fail_stub;

extern "C" {

// ---- virtual memory and exception handlers: real implementations in vm_win32.cpp / vm_fault.cpp -----------------------------------------
BOOL FlushInstructionCache(HANDLE, LPCVOID, SIZE_T) { return TRUE; }        // x86: coherent, nothing to do
SIZE_T HeapSize(HANDLE, DWORD, LPCVOID) { return (SIZE_T)fail_stub("HeapSize"); }
BOOL K32QueryWorkingSetEx(HANDLE, PVOID, DWORD) { return (BOOL)fail_stub("QueryWorkingSetEx"); }

// ---- thread suspension and context (watchdog/sampler diagnostics; PS4: scePthreadSuspend is not available to titles) ---------------------
DWORD SuspendThread(HANDLE) { fail_stub("SuspendThread"); return (DWORD)-1; }
BOOL GetThreadContext(HANDLE, PCONTEXT) { return (BOOL)fail_stub("GetThreadContext"); }
BOOL SetThreadContext(HANDLE, const CONTEXT*) { return (BOOL)fail_stub("SetThreadContext"); }
BOOL TerminateThread(HANDLE, DWORD) { return (BOOL)fail_stub("TerminateThread"); }
BOOL SetThreadSelectedCpuSets(HANDLE, const ULONG*, ULONG) { return (BOOL)fail_stub("SetThreadSelectedCpuSets"); }
BOOL GetLogicalProcessorInformationEx(LOGICAL_PROCESSOR_RELATIONSHIP, PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, PDWORD) {
    return (BOOL)fail_stub("GetLogicalProcessorInformationEx");
}
BOOL GetSystemCpuSetInformation(PSYSTEM_CPU_SET_INFORMATION, ULONG, PULONG, HANDLE, ULONG) { return (BOOL)fail_stub("GetSystemCpuSetInformation"); }

// ---- stack walking (RtlLookupFunctionEntry reads PE unwind data; PS4 would use libunwind/.eh_frame) ------------------------------------
void RtlCaptureContext(PCONTEXT c) { memset(c, 0, sizeof *c); fail_stub("RtlCaptureContext"); }
PRUNTIME_FUNCTION RtlLookupFunctionEntry(DWORD64, PDWORD64 base, PUNWIND_HISTORY_TABLE) {
    if (base) *base = 0;
    fail_stub("RtlLookupFunctionEntry");
    return nullptr;
}
PEXCEPTION_ROUTINE RtlVirtualUnwind(DWORD, DWORD64, DWORD64, PRUNTIME_FUNCTION, PCONTEXT, PVOID*, PDWORD64, PKNONVOLATILE_CONTEXT_POINTERS) {
    fail_stub("RtlVirtualUnwind");
    return nullptr;
}
PVOID RtlPcToFileHeader(PVOID, PVOID* base) {
    if (base) *base = nullptr;
    fail_stub("RtlPcToFileHeader");
    return nullptr;
}
DWORD UnDecorateSymbolName(PCSTR, PSTR, DWORD, DWORD) { return (DWORD)fail_stub("UnDecorateSymbolName"); }

// ---- toolhelp (thread enumeration for the watchdog) ----------------------------------------------------------------------------------------
HANDLE CreateToolhelp32Snapshot(DWORD, DWORD) { fail_stub("CreateToolhelp32Snapshot"); return INVALID_HANDLE_VALUE; }
BOOL Thread32First(HANDLE, LPTHREADENTRY32) { return (BOOL)fail_stub("Thread32First"); }
BOOL Thread32Next(HANDLE, LPTHREADENTRY32) { return (BOOL)fail_stub("Thread32Next"); }

// ---- COM (WASAPI/WIC/MF paths are excluded; these are what the remaining callers reference) -------------------------------------------------
HRESULT CoInitializeEx(LPVOID, DWORD) { fail_stub("CoInitializeEx"); return E_NOTIMPL; }
HRESULT CoInitialize(LPVOID) { fail_stub("CoInitialize"); return E_NOTIMPL; }
void CoUninitialize(void) {}
void CoTaskMemFree(LPVOID p) { free(p); }
LPVOID CoTaskMemAlloc(SIZE_T n) { return malloc(n); }

}  // extern "C"

// ---- bcrypt: the one real piece here ---------------------------------------------------------------------------------------------------------
// getentropy fails on the PS4 (seen on the console: the game's csrng service aborted on it), and importing libSceRandom killed the
// process (the library is not loaded for us). So: getentropy, then the kernel's arc4random through sysctl kern.arandom (FreeBSD,
// fails cleanly), and as a last resort a time-seeded splitmix64 stream so the game never stops here (it uses these bytes for ids and
// shuffles, not for real cryptography).
extern "C" int sysctl(const int* name, unsigned int namelen, void* oldp, size_t* oldlenp, const void* newp, size_t newlen);
extern "C" NTSTATUS BCryptGenRandom(BCRYPT_ALG_HANDLE, PUCHAR buf, ULONG n, ULONG) {
    static bool arnd_ok = true, ent_ok = true;
    ULONG off = 0;
    while (ent_ok && off < n) {                           // getentropy takes at most 256 bytes per call
        const size_t c = n - off > 256 ? 256 : n - off;
        if (getentropy(buf + off, c) != 0) { ent_ok = false; break; }
        off += (ULONG)c;
    }
    while (arnd_ok && off < n) {                          // CTL_KERN, KERN_ARND: at most 256 bytes per call
        const int mib[2] = {1, 37};
        size_t c = n - off > 256 ? 256 : n - off;
        if (sysctl(mib, 2, buf + off, &c, nullptr, 0) != 0 || c == 0) { arnd_ok = false; break; }
        off += (ULONG)c;
    }
    if (off < n) {
        static uint64_t st = 0;
        if (!st) st = __builtin_ia32_rdtsc() ^ (uint64_t)(uintptr_t)&st ^ 0x9E3779B97F4A7C15ull;
        for (; off < n; off++) {
            uint64_t z = (st += 0x9E3779B97F4A7C15ull);
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            buf[off] = (UCHAR)(z ^ (z >> 31));
        }
    }
    return 0;
}
