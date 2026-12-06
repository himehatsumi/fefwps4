// Function declarations and inline intrinsics of the fake <windows.h> (part 3 of 3; see windows.h).
// Implemented in ps4/platform/win32/*.cpp (extern "C"). stubs.cpp holds the logging stubs that fail.
#pragma once

// ---- Interlocked and friends (inline: __atomic builtins) ---------------------------------------------------------------------
static inline LONG InterlockedIncrement(volatile LONG* p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedDecrement(volatile LONG* p) { return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedExchange(volatile LONG* p, LONG v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedExchangeAdd(volatile LONG* p, LONG v) { return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedCompareExchange(volatile LONG* p, LONG x, LONG c) {
    __atomic_compare_exchange_n(p, &c, x, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return c;
}
static inline LONG InterlockedOr(volatile LONG* p, LONG v) { return __atomic_fetch_or(p, v, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedAnd(volatile LONG* p, LONG v) { return __atomic_fetch_and(p, v, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedXor(volatile LONG* p, LONG v) { return __atomic_fetch_xor(p, v, __ATOMIC_SEQ_CST); }
static inline LONGLONG InterlockedIncrement64(volatile LONGLONG* p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
static inline LONGLONG InterlockedDecrement64(volatile LONGLONG* p) { return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST); }
static inline LONGLONG InterlockedExchange64(volatile LONGLONG* p, LONGLONG v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
static inline LONGLONG InterlockedExchangeAdd64(volatile LONGLONG* p, LONGLONG v) { return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST); }
static inline LONGLONG InterlockedCompareExchange64(volatile LONGLONG* p, LONGLONG x, LONGLONG c) {
    __atomic_compare_exchange_n(p, &c, x, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return c;
}
static inline LONGLONG InterlockedOr64(volatile LONGLONG* p, LONGLONG v) { return __atomic_fetch_or(p, v, __ATOMIC_SEQ_CST); }
static inline LONGLONG InterlockedAnd64(volatile LONGLONG* p, LONGLONG v) { return __atomic_fetch_and(p, v, __ATOMIC_SEQ_CST); }
static inline PVOID InterlockedExchangePointer(PVOID volatile* p, PVOID v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
static inline PVOID InterlockedCompareExchangePointer(PVOID volatile* p, PVOID x, PVOID c) {
    __atomic_compare_exchange_n(p, &c, x, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return c;
}
static inline void MemoryBarrier(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
static inline void YieldProcessor(void) { __builtin_ia32_pause(); }
#define MAXLONGLONG 0x7fffffffffffffffLL
#define RtlZeroMemory(p, n) memset((p), 0, (n))
#define RtlCopyMemory(d, s, n) memcpy((d), (s), (n))
#define RtlMoveMemory(d, s, n) memmove((d), (s), (n))
#define ZeroMemory(p, n) memset((p), 0, (n))
#define CopyMemory(d, s, n) memcpy((d), (s), (n))
#define MoveMemory(d, s, n) memmove((d), (s), (n))
#define FillMemory(p, n, v) memset((p), (v), (n))
#define SecureZeroMemory(p, n) memset((p), 0, (n))

NXW_EXTERN_C_BEGIN
// error state, process and thread identity
DWORD GetLastError(void);
void SetLastError(DWORD e);
HANDLE GetCurrentProcess(void);
DWORD GetCurrentProcessId(void);
HANDLE GetCurrentThread(void);
DWORD GetCurrentThreadId(void);
DWORD GetProcessId(HANDLE h);
DWORD GetThreadId(HANDLE h);
DWORD GetCurrentProcessorNumber(void);
void GetCurrentProcessorNumberEx(PPROCESSOR_NUMBER n);
BOOL GetProcessAffinityMask(HANDLE p, PDWORD_PTR proc, PDWORD_PTR sys);
BOOL SetProcessAffinityMask(HANDLE p, DWORD_PTR mask);
DWORD_PTR SetThreadAffinityMask(HANDLE t, DWORD_PTR mask);
BOOL GetThreadIdealProcessorEx(HANDLE t, PPROCESSOR_NUMBER n);
BOOL SetThreadIdealProcessorEx(HANDLE t, PPROCESSOR_NUMBER n, PPROCESSOR_NUMBER old);
DWORD SetThreadIdealProcessor(HANDLE t, DWORD n);
BOOL SetThreadPriority(HANDLE t, int p);
int GetThreadPriority(HANDLE t);
BOOL SetThreadPriorityBoost(HANDLE t, BOOL disable);
BOOL SetThreadInformation(HANDLE t, THREAD_INFORMATION_CLASS c, LPVOID info, DWORD size);
BOOL SetPriorityClass(HANDLE p, DWORD c);
DWORD GetPriorityClass(HANDLE p);
BOOL SetThreadStackGuarantee(PULONG size);
HRESULT SetThreadDescription(HANDLE t, PCWSTR name);
HRESULT GetThreadDescription(HANDLE t, PWSTR* name);
BOOL GetThreadTimes(HANDLE t, LPFILETIME c, LPFILETIME e, LPFILETIME k, LPFILETIME u);
BOOL GetProcessTimes(HANDLE p, LPFILETIME c, LPFILETIME e, LPFILETIME k, LPFILETIME u);
BOOL GetSystemTimes(LPFILETIME idle, LPFILETIME kernel, LPFILETIME user);
BOOL QueryThreadCycleTime(HANDLE t, PULONG64 cycles);
BOOL GetProcessHandleCount(HANDLE p, PDWORD n);
DWORD GetGuiResources(HANDLE p, DWORD flags);
HANDLE OpenThread(DWORD access, BOOL inherit, DWORD tid);
HANDLE OpenProcess(DWORD access, BOOL inherit, DWORD pid);
HANDLE CreateThread(LPSECURITY_ATTRIBUTES sa, SIZE_T stack, LPTHREAD_START_ROUTINE fn, LPVOID arg, DWORD flags, LPDWORD tid);
DECLSPEC_NORETURN void ExitThread(DWORD code);
DECLSPEC_NORETURN void ExitProcess(UINT code);
BOOL TerminateProcess(HANDLE p, UINT code);
BOOL TerminateThread(HANDLE t, DWORD code);
BOOL GetExitCodeThread(HANDLE t, LPDWORD code);
DWORD SuspendThread(HANDLE t);
DWORD ResumeThread(HANDLE t);
BOOL GetThreadContext(HANDLE t, PCONTEXT c);
BOOL SetThreadContext(HANDLE t, const CONTEXT* c);
void RtlCaptureContext(PCONTEXT c);
PRUNTIME_FUNCTION RtlLookupFunctionEntry(DWORD64 pc, PDWORD64 image_base, PUNWIND_HISTORY_TABLE h);
PEXCEPTION_ROUTINE RtlVirtualUnwind(DWORD type, DWORD64 base, DWORD64 pc, PRUNTIME_FUNCTION fn, PCONTEXT ctx, PVOID* handler_data,
                                    PDWORD64 establisher, PKNONVOLATILE_CONTEXT_POINTERS ptrs);
PVOID RtlPcToFileHeader(PVOID pc, PVOID* base);
BOOL SwitchToThread(void);
void Sleep(DWORD ms);
DWORD SleepEx(DWORD ms, BOOL alertable);
// handles and waiting
BOOL CloseHandle(HANDLE h);
BOOL DuplicateHandle(HANDLE sp, HANDLE src, HANDLE tp, LPHANDLE dst, DWORD access, BOOL inherit, DWORD options);
DWORD WaitForSingleObject(HANDLE h, DWORD ms);
DWORD WaitForSingleObjectEx(HANDLE h, DWORD ms, BOOL alertable);
DWORD WaitForMultipleObjects(DWORD n, const HANDLE* h, BOOL all, DWORD ms);
HANDLE CreateEventA(LPSECURITY_ATTRIBUTES sa, BOOL manual, BOOL initial, LPCSTR name);
HANDLE CreateEventW(LPSECURITY_ATTRIBUTES sa, BOOL manual, BOOL initial, LPCWSTR name);
HANDLE CreateEventExW(LPSECURITY_ATTRIBUTES sa, LPCWSTR name, DWORD flags, DWORD access);
BOOL SetEvent(HANDLE h);
BOOL ResetEvent(HANDLE h);
HANDLE CreateMutexA(LPSECURITY_ATTRIBUTES sa, BOOL owned, LPCSTR name);
HANDLE CreateMutexW(LPSECURITY_ATTRIBUTES sa, BOOL owned, LPCWSTR name);
BOOL ReleaseMutex(HANDLE h);
HANDLE CreateSemaphoreA(LPSECURITY_ATTRIBUTES sa, LONG initial, LONG max, LPCSTR name);
HANDLE CreateSemaphoreW(LPSECURITY_ATTRIBUTES sa, LONG initial, LONG max, LPCWSTR name);
BOOL ReleaseSemaphore(HANDLE h, LONG n, LPLONG prev);
HANDLE CreateWaitableTimerExW(LPSECURITY_ATTRIBUTES sa, LPCWSTR name, DWORD flags, DWORD access);
HANDLE CreateWaitableTimerW(LPSECURITY_ATTRIBUTES sa, BOOL manual, LPCWSTR name);
BOOL SetWaitableTimer(HANDLE h, const LARGE_INTEGER* due, LONG period, PTIMERAPCROUTINE fn, LPVOID arg, BOOL resume);
BOOL SetWaitableTimerEx(HANDLE h, const LARGE_INTEGER* due, LONG period, PTIMERAPCROUTINE fn, LPVOID arg, PVOID ctx, ULONG delay);
BOOL CancelWaitableTimer(HANDLE h);
// SRW locks, condition variables, critical sections, WaitOnAddress
void InitializeSRWLock(PSRWLOCK l);
void AcquireSRWLockExclusive(PSRWLOCK l);
void AcquireSRWLockShared(PSRWLOCK l);
BOOLEAN TryAcquireSRWLockExclusive(PSRWLOCK l);
BOOLEAN TryAcquireSRWLockShared(PSRWLOCK l);
void ReleaseSRWLockExclusive(PSRWLOCK l);
void ReleaseSRWLockShared(PSRWLOCK l);
void InitializeConditionVariable(PCONDITION_VARIABLE c);
BOOL SleepConditionVariableSRW(PCONDITION_VARIABLE c, PSRWLOCK l, DWORD ms, ULONG flags);
BOOL SleepConditionVariableCS(PCONDITION_VARIABLE c, PCRITICAL_SECTION cs, DWORD ms);
void WakeConditionVariable(PCONDITION_VARIABLE c);
void WakeAllConditionVariable(PCONDITION_VARIABLE c);
void InitializeCriticalSection(LPCRITICAL_SECTION cs);
BOOL InitializeCriticalSectionAndSpinCount(LPCRITICAL_SECTION cs, DWORD spin);
void DeleteCriticalSection(LPCRITICAL_SECTION cs);
void EnterCriticalSection(LPCRITICAL_SECTION cs);
BOOL TryEnterCriticalSection(LPCRITICAL_SECTION cs);
void LeaveCriticalSection(LPCRITICAL_SECTION cs);
BOOL WaitOnAddress(volatile VOID* addr, PVOID undesired, SIZE_T size, DWORD ms);
void WakeByAddressSingle(PVOID addr);
void WakeByAddressAll(PVOID addr);
// time
BOOL QueryPerformanceCounter(LARGE_INTEGER* c);
BOOL QueryPerformanceFrequency(LARGE_INTEGER* f);
ULONGLONG GetTickCount64(void);
DWORD GetTickCount(void);
void GetSystemTimeAsFileTime(LPFILETIME ft);
void GetSystemTimePreciseAsFileTime(LPFILETIME ft);
void GetSystemTime(LPSYSTEMTIME st);
void GetLocalTime(LPSYSTEMTIME st);
BOOL FileTimeToSystemTime(const FILETIME* ft, LPSYSTEMTIME st);
BOOL SystemTimeToFileTime(const SYSTEMTIME* st, LPFILETIME ft);
DWORD GetTimeZoneInformation(PTIME_ZONE_INFORMATION tz);
DWORD GetDynamicTimeZoneInformation(PDYNAMIC_TIME_ZONE_INFORMATION tz);
BOOL GetTimeZoneInformationForYear(USHORT year, PDYNAMIC_TIME_ZONE_INFORMATION dtz, PTIME_ZONE_INFORMATION tz);
LANGID GetUserDefaultUILanguage(void);
int GetUserDefaultLocaleName(LPWSTR name, int n);
// virtual memory and file mappings (stubs until Phase 3)
LPVOID VirtualAlloc(LPVOID addr, SIZE_T size, DWORD type, DWORD protect);
BOOL VirtualFree(LPVOID addr, SIZE_T size, DWORD type);
BOOL VirtualProtect(LPVOID addr, SIZE_T size, DWORD protect, PDWORD old);
SIZE_T VirtualQuery(LPCVOID addr, PMEMORY_BASIC_INFORMATION mbi, SIZE_T len);
HANDLE CreateFileMappingW(HANDLE file, LPSECURITY_ATTRIBUTES sa, DWORD protect, DWORD hi, DWORD lo, LPCWSTR name);
HANDLE CreateFileMappingA(HANDLE file, LPSECURITY_ATTRIBUTES sa, DWORD protect, DWORD hi, DWORD lo, LPCSTR name);
LPVOID MapViewOfFile(HANDLE m, DWORD access, DWORD hi, DWORD lo, SIZE_T bytes);
LPVOID MapViewOfFileEx(HANDLE m, DWORD access, DWORD hi, DWORD lo, SIZE_T bytes, LPVOID base);
BOOL UnmapViewOfFile(LPCVOID base);
BOOL FlushViewOfFile(LPCVOID base, SIZE_T bytes);
BOOL FlushInstructionCache(HANDLE p, LPCVOID base, SIZE_T bytes);
BOOL IsBadReadPtr(const void* p, UINT_PTR n);
BOOL IsBadWritePtr(LPVOID p, UINT_PTR n);
BOOL ReadProcessMemory(HANDLE p, LPCVOID base, LPVOID buf, SIZE_T n, SIZE_T* read);
HANDLE GetProcessHeap(void);
DWORD GetProcessHeaps(DWORD n, PHANDLE h);
LPVOID HeapAlloc(HANDLE h, DWORD flags, SIZE_T n);
LPVOID HeapReAlloc(HANDLE h, DWORD flags, LPVOID p, SIZE_T n);
BOOL HeapFree(HANDLE h, DWORD flags, LPVOID p);
SIZE_T HeapSize(HANDLE h, DWORD flags, LPCVOID p);
BOOL HeapValidate(HANDLE h, DWORD flags, LPCVOID p);
HLOCAL LocalFree(HLOCAL p);
HLOCAL LocalAlloc(UINT flags, SIZE_T n);
BOOL GlobalMemoryStatusEx(LPMEMORYSTATUSEX m);
void GetSystemInfo(LPSYSTEM_INFO si);
void GetNativeSystemInfo(LPSYSTEM_INFO si);
BOOL GetLogicalProcessorInformationEx(LOGICAL_PROCESSOR_RELATIONSHIP rel, PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX buf, PDWORD len);
BOOL GetSystemCpuSetInformation(PSYSTEM_CPU_SET_INFORMATION info, ULONG len, PULONG ret, HANDLE p, ULONG flags);
BOOL SetThreadSelectedCpuSets(HANDLE t, const ULONG* ids, ULONG n);
// exceptions and diagnostics
PVOID AddVectoredExceptionHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER h);
ULONG RemoveVectoredExceptionHandler(PVOID h);
LPTOP_LEVEL_EXCEPTION_FILTER SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER f);
UINT SetErrorMode(UINT mode);
DECLSPEC_NORETURN void RaiseException(DWORD code, DWORD flags, DWORD n, const ULONG_PTR* args);
void OutputDebugStringA(LPCSTR s);
void OutputDebugStringW(LPCWSTR s);
BOOL IsDebuggerPresent(void);
void DebugBreak(void);
int MessageBoxA(HWND w, LPCSTR text, LPCSTR caption, UINT type);
int MessageBoxW(HWND w, LPCWSTR text, LPCWSTR caption, UINT type);
// files
HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl);
HANDLE CreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl);
BOOL ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD read, LPOVERLAPPED ov);
BOOL WriteFile(HANDLE h, LPCVOID buf, DWORD n, LPDWORD written, LPOVERLAPPED ov);
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER dist, PLARGE_INTEGER newpos, DWORD method);
DWORD SetFilePointer(HANDLE h, LONG lo, PLONG hi, DWORD method);
BOOL GetFileSizeEx(HANDLE h, PLARGE_INTEGER size);
DWORD GetFileSize(HANDLE h, LPDWORD hi);
BOOL SetEndOfFile(HANDLE h);
BOOL FlushFileBuffers(HANDLE h);
BOOL GetFileTime(HANDLE h, LPFILETIME c, LPFILETIME a, LPFILETIME w);
DWORD GetFileType(HANDLE h);
HANDLE GetStdHandle(DWORD id);
BOOL MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags);
BOOL MoveFileExA(LPCSTR from, LPCSTR to, DWORD flags);
BOOL MoveFileW(LPCWSTR from, LPCWSTR to);
BOOL CopyFileA(LPCSTR from, LPCSTR to, BOOL fail_if_exists);
BOOL CopyFileW(LPCWSTR from, LPCWSTR to, BOOL fail_if_exists);
BOOL DeleteFileA(LPCSTR path);
BOOL DeleteFileW(LPCWSTR path);
BOOL CreateDirectoryA(LPCSTR path, LPSECURITY_ATTRIBUTES sa);
BOOL CreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES sa);
BOOL RemoveDirectoryA(LPCSTR path);
BOOL RemoveDirectoryW(LPCWSTR path);
DWORD GetFileAttributesA(LPCSTR path);
DWORD GetFileAttributesW(LPCWSTR path);
BOOL GetFileAttributesExW(LPCWSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID info);
BOOL SetFileAttributesW(LPCWSTR path, DWORD attrs);
HANDLE FindFirstFileExW(LPCWSTR pattern, FINDEX_INFO_LEVELS info, LPVOID data, FINDEX_SEARCH_OPS op, LPVOID filter, DWORD flags);
HANDLE FindFirstFileW(LPCWSTR pattern, LPWIN32_FIND_DATAW data);
BOOL FindNextFileW(HANDLE h, LPWIN32_FIND_DATAW data);
BOOL FindClose(HANDLE h);
DWORD GetFullPathNameA(LPCSTR path, DWORD n, LPSTR buf, LPSTR* file);
DWORD GetFullPathNameW(LPCWSTR path, DWORD n, LPWSTR buf, LPWSTR* file);
DWORD GetCurrentDirectoryA(DWORD n, LPSTR buf);
DWORD GetCurrentDirectoryW(DWORD n, LPWSTR buf);
BOOL SetCurrentDirectoryW(LPCWSTR path);
DWORD GetTempPathA(DWORD n, LPSTR buf);
DWORD GetTempPathW(DWORD n, LPWSTR buf);
DWORD GetPrivateProfileStringA(LPCSTR app, LPCSTR key, LPCSTR def, LPSTR out, DWORD n, LPCSTR file);
// strings
int MultiByteToWideChar(UINT cp, DWORD flags, LPCCH src, int n, LPWSTR dst, int cch);
int WideCharToMultiByte(UINT cp, DWORD flags, LPCWCH src, int n, LPSTR dst, int cb, LPCCH def, LPBOOL used);
int lstrlenA(LPCSTR s);
int lstrlenW(LPCWSTR s);
// modules and environment
HMODULE GetModuleHandleA(LPCSTR name);
HMODULE GetModuleHandleW(LPCWSTR name);
BOOL GetModuleHandleExA(DWORD flags, LPCSTR name, HMODULE* out);
BOOL GetModuleHandleExW(DWORD flags, LPCWSTR name, HMODULE* out);
DWORD GetModuleFileNameA(HMODULE m, LPSTR buf, DWORD n);
DWORD GetModuleFileNameW(HMODULE m, LPWSTR buf, DWORD n);
FARPROC GetProcAddress(HMODULE m, LPCSTR name);
HMODULE LoadLibraryA(LPCSTR name);
HMODULE LoadLibraryW(LPCWSTR name);
HMODULE LoadLibraryExA(LPCSTR name, HANDLE f, DWORD flags);
HMODULE LoadLibraryExW(LPCWSTR name, HANDLE f, DWORD flags);
BOOL FreeLibrary(HMODULE m);
BOOL SetDllDirectoryW(LPCWSTR path);
DWORD GetEnvironmentVariableA(LPCSTR name, LPSTR buf, DWORD n);
DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR buf, DWORD n);
BOOL SetEnvironmentVariableA(LPCSTR name, LPCSTR value);
BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value);
LPWSTR GetCommandLineW(void);
LPSTR GetCommandLineA(void);
LONG RegGetValueW(HKEY k, LPCWSTR sub, LPCWSTR val, DWORD flags, LPDWORD type, PVOID data, LPDWORD size);
LONG RegGetValueA(HKEY k, LPCSTR sub, LPCSTR val, DWORD flags, LPDWORD type, PVOID data, LPDWORD size);
// COM (stubs)
HRESULT CoInitializeEx(LPVOID reserved, DWORD flags);
HRESULT CoInitialize(LPVOID reserved);
void CoUninitialize(void);
void CoTaskMemFree(LPVOID p);
LPVOID CoTaskMemAlloc(SIZE_T n);
// psapi
BOOL K32GetProcessMemoryInfo(HANDLE p, PPROCESS_MEMORY_COUNTERS c, DWORD cb);
BOOL K32QueryWorkingSetEx(HANDLE p, PVOID info, DWORD cb);
NXW_EXTERN_C_END

// ---- A/W selection (UNICODE is not defined by the runtime: the generic names map to the A versions) -------------------------
#ifdef UNICODE
#define CreateFile CreateFileW
#define CreateEvent CreateEventW
#define CreateMutex CreateMutexW
#define GetModuleHandle GetModuleHandleW
#define GetModuleFileName GetModuleFileNameW
#define LoadLibrary LoadLibraryW
#define DeleteFile DeleteFileW
#define CreateDirectory CreateDirectoryW
#define GetFileAttributes GetFileAttributesW
#define MessageBox MessageBoxW
#define GetEnvironmentVariable GetEnvironmentVariableW
#define OutputDebugString OutputDebugStringW
#else
#define CreateFile CreateFileA
#define CreateEvent CreateEventA
#define CreateMutex CreateMutexA
#define GetModuleHandle GetModuleHandleA
#define GetModuleFileName GetModuleFileNameA
#define LoadLibrary LoadLibraryA
#define DeleteFile DeleteFileA
#define CreateDirectory CreateDirectoryA
#define GetFileAttributes GetFileAttributesA
#define MessageBox MessageBoxA
#define GetEnvironmentVariable GetEnvironmentVariableA
#define OutputDebugString OutputDebugStringA
#endif
#define GetProcessMemoryInfo K32GetProcessMemoryInfo
#define QueryWorkingSetEx K32QueryWorkingSetEx
#define PSAPI_VERSION 2
