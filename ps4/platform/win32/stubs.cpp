// Win32 shim: LOGGING STUBS that fail (return 0/FALSE/nullptr and SetLastError(ERROR_CALL_NOT_IMPLEMENTED)).
// This file is the Phase 3 work list for the Windows APIs that need PS4-specific implementations once the console memory model is
// settled: virtual memory, file mappings, exception handlers, thread suspension and context, COM, stack walking, toolhelp.
#include <tlhelp32.h>
#include <dbghelp.h>
#include <bcrypt.h>

#include <unistd.h>

#include "internal.h"

using nxw::fail_stub;

extern "C" {

// ---- virtual memory (PS4: sceKernelMapDirectMemory / flexible memory / mmap with fixed addresses) -------------------------------------
LPVOID VirtualAlloc(LPVOID, SIZE_T, DWORD, DWORD) { return (LPVOID)fail_stub("VirtualAlloc"); }
BOOL VirtualFree(LPVOID, SIZE_T, DWORD) { return (BOOL)fail_stub("VirtualFree"); }
BOOL VirtualProtect(LPVOID, SIZE_T, DWORD, PDWORD) { return (BOOL)fail_stub("VirtualProtect"); }
SIZE_T VirtualQuery(LPCVOID, PMEMORY_BASIC_INFORMATION, SIZE_T) { return (SIZE_T)fail_stub("VirtualQuery"); }
HANDLE CreateFileMappingW(HANDLE, LPSECURITY_ATTRIBUTES, DWORD, DWORD, DWORD, LPCWSTR) { return (HANDLE)fail_stub("CreateFileMappingW"); }
HANDLE CreateFileMappingA(HANDLE, LPSECURITY_ATTRIBUTES, DWORD, DWORD, DWORD, LPCSTR) { return (HANDLE)fail_stub("CreateFileMappingA"); }
LPVOID MapViewOfFile(HANDLE, DWORD, DWORD, DWORD, SIZE_T) { return (LPVOID)fail_stub("MapViewOfFile"); }
LPVOID MapViewOfFileEx(HANDLE, DWORD, DWORD, DWORD, SIZE_T, LPVOID) { return (LPVOID)fail_stub("MapViewOfFileEx"); }
BOOL UnmapViewOfFile(LPCVOID) { return (BOOL)fail_stub("UnmapViewOfFile"); }
BOOL FlushViewOfFile(LPCVOID, SIZE_T) { return (BOOL)fail_stub("FlushViewOfFile"); }
BOOL FlushInstructionCache(HANDLE, LPCVOID, SIZE_T) { return TRUE; }        // x86: coherent, nothing to do
BOOL IsBadReadPtr(const void*, UINT_PTR) { return (BOOL)fail_stub("IsBadReadPtr"); }      // FALSE: "readable"
BOOL IsBadWritePtr(LPVOID, UINT_PTR) { return (BOOL)fail_stub("IsBadWritePtr"); }
BOOL ReadProcessMemory(HANDLE, LPCVOID, LPVOID, SIZE_T, SIZE_T*) { return (BOOL)fail_stub("ReadProcessMemory"); }
SIZE_T HeapSize(HANDLE, DWORD, LPCVOID) { return (SIZE_T)fail_stub("HeapSize"); }
BOOL K32QueryWorkingSetEx(HANDLE, PVOID, DWORD) { return (BOOL)fail_stub("QueryWorkingSetEx"); }

// ---- exception handling (PS4: sigaction on SIGSEGV/SIGBUS/SIGILL/SIGFPE; sceKernelInstallExceptionHandler) --------------------------------
PVOID AddVectoredExceptionHandler(ULONG, PVECTORED_EXCEPTION_HANDLER) { return (PVOID)fail_stub("AddVectoredExceptionHandler"); }
ULONG RemoveVectoredExceptionHandler(PVOID) { return (ULONG)fail_stub("RemoveVectoredExceptionHandler"); }
LPTOP_LEVEL_EXCEPTION_FILTER SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER) {
    return (LPTOP_LEVEL_EXCEPTION_FILTER)fail_stub("SetUnhandledExceptionFilter");
}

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
extern "C" NTSTATUS BCryptGenRandom(BCRYPT_ALG_HANDLE, PUCHAR buf, ULONG n, ULONG) {
    for (ULONG off = 0; off < n;) {                       // getentropy takes at most 256 bytes per call
        const size_t c = n - off > 256 ? 256 : n - off;
        if (getentropy(buf + off, c) != 0) return (NTSTATUS)0xC0000001;
        off += (ULONG)c;
    }
    return 0;
}
