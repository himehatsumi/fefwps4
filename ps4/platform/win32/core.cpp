// Win32 shim: handle objects, last error, strings, environment, modules, system info, process info, heap. See windows.h.
#include <errno.h>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <map>
#include <mutex>

#include <avrt.h>
#include <mmsystem.h>

#include "internal.h"

extern "C" char __text_start[];   // image base (OpenOrbis link.x); GetModuleHandle(nullptr) and the dispatch flat-host base
extern "C" int sceKernelGetCurrentCpu(void);

namespace nxw {

// ---- logging ---------------------------------------------------------------------------------------------------------------------
void log_stub(const char* fn) {
    static std::mutex mu;
    static std::map<std::string, bool> seen;
    std::lock_guard<std::mutex> lk(mu);
    if (seen.emplace(fn, true).second) fprintf(stderr, "[win32] stub: %s is not implemented (Phase 3)\n", fn);
}
DWORD fail_stub(const char* fn) {
    log_stub(fn);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return 0;
}

// ---- last error ------------------------------------------------------------------------------------------------------------------
static thread_local DWORD t_last_error = 0;

DWORD errno_to_win(int e) {
    switch (e) {
        case 0: return ERROR_SUCCESS;
        case ENOENT: return ERROR_FILE_NOT_FOUND;
        case ENOTDIR: return ERROR_PATH_NOT_FOUND;
        case EACCES: case EPERM: case EROFS: return ERROR_ACCESS_DENIED;
        case EEXIST: return ERROR_ALREADY_EXISTS;
        case ENOMEM: return ERROR_NOT_ENOUGH_MEMORY;
        case EINVAL: return ERROR_INVALID_PARAMETER;
        case EBADF: return ERROR_INVALID_HANDLE;
        case ENOTEMPTY: return 145;      // ERROR_DIR_NOT_EMPTY
        case ENOSPC: return 112;         // ERROR_DISK_FULL
        case EBUSY: return ERROR_SHARING_VIOLATION;
        default: return ERROR_ACCESS_DENIED;
    }
}

// ---- UTF-8 <-> wchar_t -----------------------------------------------------------------------------------------------------------
std::string to_utf8(const wchar_t* w, size_t n) {
    std::string out;
    if (!w) return out;
    if (n == (size_t)-1) n = wcslen(w);
    for (size_t i = 0; i < n; i++) {
        uint32_t c = (uint32_t)w[i];
        if (c < 0x80) out += (char)c;
        else if (c < 0x800) { out += (char)(0xC0 | (c >> 6)); out += (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { out += (char)(0xE0 | (c >> 12)); out += (char)(0x80 | ((c >> 6) & 0x3F)); out += (char)(0x80 | (c & 0x3F)); }
        else { out += (char)(0xF0 | (c >> 18)); out += (char)(0x80 | ((c >> 12) & 0x3F)); out += (char)(0x80 | ((c >> 6) & 0x3F)); out += (char)(0x80 | (c & 0x3F)); }
    }
    return out;
}

std::wstring to_wide(const char* s, size_t n) {
    std::wstring out;
    if (!s) return out;
    if (n == (size_t)-1) n = strlen(s);
    for (size_t i = 0; i < n;) {
        const unsigned char c = (unsigned char)s[i];
        uint32_t cp = 0xFFFD;
        size_t len = 1;
        if (c < 0x80) cp = c;
        else if ((c >> 5) == 6 && i + 1 < n) { cp = ((c & 0x1F) << 6) | (s[i + 1] & 0x3F); len = 2; }
        else if ((c >> 4) == 14 && i + 2 < n) { cp = ((c & 0xF) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F); len = 3; }
        else if ((c >> 3) == 30 && i + 3 < n) { cp = ((c & 7) << 18) | ((s[i + 1] & 0x3F) << 12) | ((s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F); len = 4; }
        out += (wchar_t)cp;
        i += len;
    }
    return out;
}

std::string host_path(const char* p) {
    std::string s = p ? p : "";
    if (s.compare(0, 4, "\\\\?\\") == 0) {            // long-path prefix
        s.erase(0, 4);
        if (s.compare(0, 4, "UNC\\") == 0) s.replace(0, 3, "");   // \\?\UNC\server -> \server
    }
    for (char& c : s) if (c == '\\') c = '/';
    if (s.size() >= 2 && s[1] == ':' && (s[0] >= 'A' && s[0] <= 'z')) s.erase(0, 2);   // drive letters mean nothing here
    return s;
}
std::string host_path(const wchar_t* p) { return host_path(to_utf8(p).c_str()); }

// ---- objects ---------------------------------------------------------------------------------------------------------------------
Obj::Obj(Kind k) : kind(k) {
    pthread_mutex_init(&mu, nullptr);
    pthread_cond_init(&cv, nullptr);
}
Obj::~Obj() {
    magic = 0;
    pthread_cond_destroy(&cv);
    pthread_mutex_destroy(&mu);
}
HANDLE to_handle(Obj* o) { return o; }
Obj* from_handle(HANDLE h, Kind k) {
    Obj* o = static_cast<Obj*>(h);
    if (!o || h == INVALID_HANDLE_VALUE || (uintptr_t)h < 0x10000 || o->magic != 0x4e585748 || o->kind != k) {
        SetLastError(ERROR_INVALID_HANDLE);
        return nullptr;
    }
    return o;
}
void add_ref(Obj* o) { o->refs.fetch_add(1); }
void release(Obj* o) {
    if (o->refs.fetch_sub(1) == 1) delete o;
}

uint64_t now_ns() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
void abs_deadline(timespec* ts, DWORD ms, clockid_t clock) {
    clock_gettime(clock, ts);
    ts->tv_sec += ms / 1000;
    ts->tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) { ts->tv_sec++; ts->tv_nsec -= 1000000000L; }
}

}  // namespace nxw

using namespace nxw;

extern "C" {

DWORD GetLastError(void) { return t_last_error; }
void SetLastError(DWORD e) { t_last_error = e; }

BOOL CloseHandle(HANDLE h) {
    if (!h || h == INVALID_HANDLE_VALUE) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    if ((intptr_t)h < 0 && (intptr_t)h >= -16) return TRUE;           // pseudo handles
    Obj* o = static_cast<Obj*>(h);
    if ((uintptr_t)h < 0x10000 || o->magic != 0x4e585748) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    nxw::release(o);
    return TRUE;
}

// ---- strings -------------------------------------------------------------------------------------------------------------------
int MultiByteToWideChar(UINT, DWORD, LPCCH src, int n, LPWSTR dst, int cch) {
    if (!src) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    const size_t len = n < 0 ? strlen(src) + 1 : (size_t)n;
    const std::wstring w = to_wide(src, len);
    if (!dst || cch == 0) return (int)w.size();
    if ((int)w.size() > cch) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    memcpy(dst, w.data(), w.size() * sizeof(wchar_t));
    return (int)w.size();
}
int WideCharToMultiByte(UINT, DWORD, LPCWCH src, int n, LPSTR dst, int cb, LPCCH, LPBOOL used) {
    if (used) *used = FALSE;
    if (!src) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    const size_t len = n < 0 ? wcslen(src) + 1 : (size_t)n;
    const std::string s = to_utf8(src, len);
    if (!dst || cb == 0) return (int)s.size();
    if ((int)s.size() > cb) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    memcpy(dst, s.data(), s.size());
    return (int)s.size();
}
int lstrlenA(LPCSTR s) { return s ? (int)strlen(s) : 0; }
int lstrlenW(LPCWSTR s) { return s ? (int)wcslen(s) : 0; }

// ---- modules and environment ---------------------------------------------------------------------------------------------------
// There is one image: the eboot. GetModuleHandle(nullptr) and any address inside it give the image base (&__text_start); named
// system DLLs (kernel32, ntdll, ...) do not exist, so lookups of those return null and callers fall back (they all test for null).
HMODULE GetModuleHandleA(LPCSTR name) {
    if (!name) return (HMODULE)__text_start;
    SetLastError(ERROR_MOD_NOT_FOUND);
    return nullptr;
}
HMODULE GetModuleHandleW(LPCWSTR name) {
    if (!name) return (HMODULE)__text_start;
    SetLastError(ERROR_MOD_NOT_FOUND);
    return nullptr;
}
BOOL GetModuleHandleExA(DWORD, LPCSTR name, HMODULE* out) {
    if (out) *out = (HMODULE)__text_start;
    return name != nullptr || true;
}
BOOL GetModuleHandleExW(DWORD, LPCWSTR name, HMODULE* out) {
    if (out) *out = (HMODULE)__text_start;
    return name != nullptr || true;
}
DWORD GetModuleFileNameA(HMODULE, LPSTR buf, DWORD n) {
    // a path in the writable data folder: upstream puts files next to the exe (freeze reports, dumps, logs); /app0 is read-only
    static const char kExe[] = "/data/fefwps4/fefw.elf";
    if (!buf || n == 0) return 0;
    const DWORD l = (DWORD)strlen(kExe);
    const DWORD c = l < n ? l : n - 1;
    memcpy(buf, kExe, c);
    buf[c] = 0;
    if (c < l) SetLastError(ERROR_INSUFFICIENT_BUFFER);
    return c;
}
DWORD GetModuleFileNameW(HMODULE, LPWSTR buf, DWORD n) {
    char tmp[64];
    GetModuleFileNameA(nullptr, tmp, sizeof tmp);
    const std::wstring w = to_wide(tmp);
    if (!buf || n == 0) return 0;
    const DWORD c = (DWORD)w.size() < n ? (DWORD)w.size() : n - 1;
    memcpy(buf, w.data(), c * sizeof(wchar_t));
    buf[c] = 0;
    return c;
}
FARPROC GetProcAddress(HMODULE, LPCSTR) { SetLastError(ERROR_PROC_NOT_FOUND); return nullptr; }
HMODULE LoadLibraryA(LPCSTR) { SetLastError(ERROR_MOD_NOT_FOUND); return nullptr; }
HMODULE LoadLibraryW(LPCWSTR) { SetLastError(ERROR_MOD_NOT_FOUND); return nullptr; }
HMODULE LoadLibraryExA(LPCSTR, HANDLE, DWORD) { SetLastError(ERROR_MOD_NOT_FOUND); return nullptr; }
HMODULE LoadLibraryExW(LPCWSTR, HANDLE, DWORD) { SetLastError(ERROR_MOD_NOT_FOUND); return nullptr; }
BOOL FreeLibrary(HMODULE) { return TRUE; }
BOOL SetDllDirectoryW(LPCWSTR) { return TRUE; }

DWORD GetEnvironmentVariableA(LPCSTR name, LPSTR buf, DWORD n) {
    const char* v = name ? getenv(name) : nullptr;
    if (!v) { SetLastError(ERROR_ENVVAR_NOT_FOUND); return 0; }
    const DWORD l = (DWORD)strlen(v);
    if (l >= n) return l + 1;
    memcpy(buf, v, l + 1);
    return l;
}
DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR buf, DWORD n) {
    const char* v = name ? getenv(to_utf8(name).c_str()) : nullptr;
    if (!v) { SetLastError(ERROR_ENVVAR_NOT_FOUND); return 0; }
    const std::wstring w = to_wide(v);
    if (w.size() >= n) return (DWORD)w.size() + 1;
    memcpy(buf, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
    return (DWORD)w.size();
}
BOOL SetEnvironmentVariableA(LPCSTR name, LPCSTR value) {
    return (value ? setenv(name, value, 1) : unsetenv(name)) == 0;
}
BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value) {
    return SetEnvironmentVariableA(to_utf8(name).c_str(), value ? to_utf8(value).c_str() : nullptr);
}
LPWSTR GetCommandLineW(void) { static wchar_t s[] = L"eboot.bin"; return s; }
LPSTR GetCommandLineA(void) { static char s[] = "eboot.bin"; return s; }
LONG RegGetValueW(HKEY, LPCWSTR, LPCWSTR, DWORD, LPDWORD, PVOID, LPDWORD) { return ERROR_FILE_NOT_FOUND; }   // no registry
LONG RegGetValueA(HKEY, LPCSTR, LPCSTR, DWORD, LPDWORD, PVOID, LPDWORD) { return ERROR_FILE_NOT_FOUND; }
DWORD GetPrivateProfileStringA(LPCSTR, LPCSTR, LPCSTR def, LPSTR out, DWORD n, LPCSTR) {
    if (!out || !n) return 0;
    strncpy(out, def ? def : "", n - 1);
    out[n - 1] = 0;
    return (DWORD)strlen(out);
}
LANGID GetUserDefaultUILanguage(void) { return 0x0409; }
int GetUserDefaultLocaleName(LPWSTR name, int n) {
    static const wchar_t kName[] = L"en-US";
    if (n < 6) return 0;
    memcpy(name, kName, sizeof kName);
    return 6;
}
int LCIDToLocaleName(LCID, LPWSTR name, int n, DWORD) { return GetUserDefaultLocaleName(name, n); }

// ---- process and system info ------------------------------------------------------------------------------------------------------
HANDLE GetCurrentProcess(void) { return (HANDLE)(intptr_t)-1; }
DWORD GetCurrentProcessId(void) { return (DWORD)getpid(); }
DWORD GetProcessId(HANDLE) { return (DWORD)getpid(); }
HANDLE OpenProcess(DWORD, BOOL, DWORD pid) { return pid == (DWORD)getpid() ? GetCurrentProcess() : nullptr; }
BOOL GetProcessHandleCount(HANDLE, PDWORD n) { if (n) *n = 0; return TRUE; }
DWORD GetGuiResources(HANDLE, DWORD) { return 0; }
DWORD GetCurrentProcessorNumber(void) { const int c = sceKernelGetCurrentCpu(); return c < 0 ? 0 : (DWORD)c; }
void GetCurrentProcessorNumberEx(PPROCESSOR_NUMBER n) {
    n->Group = 0;
    n->Number = (BYTE)GetCurrentProcessorNumber();
    n->Reserved = 0;
}
BOOL GetProcessAffinityMask(HANDLE, PDWORD_PTR proc, PDWORD_PTR sys) {
    if (proc) *proc = 0xFF;      // eight Jaguar cores; the title can use six, which Phase 3 settles
    if (sys) *sys = 0xFF;
    return TRUE;
}
BOOL SetProcessAffinityMask(HANDLE, DWORD_PTR) { return TRUE; }
BOOL SetPriorityClass(HANDLE, DWORD) { return TRUE; }
DWORD GetPriorityClass(HANDLE) { return NORMAL_PRIORITY_CLASS; }
BOOL TerminateProcess(HANDLE, UINT code) { _exit((int)code); }
void ExitProcess(UINT code) { exit((int)code); }
UINT SetErrorMode(UINT) { return 0; }

void GetSystemInfo(LPSYSTEM_INFO si) {
    memset(si, 0, sizeof *si);
    long ps = sysconf(_SC_PAGESIZE);
    si->wProcessorArchitecture = PROCESSOR_ARCHITECTURE_AMD64;
    si->dwPageSize = ps > 0 ? (DWORD)ps : 16384;
    si->lpMinimumApplicationAddress = (LPVOID)0x10000;
    si->lpMaximumApplicationAddress = (LPVOID)0x7FFFFFFEFFFFull;
    si->dwActiveProcessorMask = 0xFF;
    si->dwNumberOfProcessors = 8;
    si->dwProcessorType = 8664;
    si->dwAllocationGranularity = 65536;
}
void GetNativeSystemInfo(LPSYSTEM_INFO si) { GetSystemInfo(si); }

BOOL GlobalMemoryStatusEx(LPMEMORYSTATUSEX m) {
    // Placeholder figures until the Phase 3 memory model (flexible + direct memory) is settled; PS4 retail has 5.5 GiB for titles.
    const DWORDLONG total = 5ull << 30;
    m->dwMemoryLoad = 50;
    m->ullTotalPhys = total;
    m->ullAvailPhys = total / 2;
    m->ullTotalPageFile = total;
    m->ullAvailPageFile = total / 2;
    m->ullTotalVirtual = 1ull << 47;
    m->ullAvailVirtual = 1ull << 46;
    m->ullAvailExtendedVirtual = 0;
    return TRUE;
}
BOOL K32GetProcessMemoryInfo(HANDLE, PPROCESS_MEMORY_COUNTERS c, DWORD cb) {
    if (!c || cb < sizeof(PROCESS_MEMORY_COUNTERS)) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    rusage ru{};
    getrusage(RUSAGE_SELF, &ru);
    const SIZE_T rss = (SIZE_T)ru.ru_maxrss * 1024;     // peak RSS (kB on FreeBSD)
    memset(c, 0, cb);
    c->cb = cb;
    c->PeakWorkingSetSize = c->WorkingSetSize = rss;
    c->PeakPagefileUsage = c->PagefileUsage = rss;
    if (cb >= sizeof(PROCESS_MEMORY_COUNTERS_EX)) reinterpret_cast<PROCESS_MEMORY_COUNTERS_EX*>(c)->PrivateUsage = rss;
    return TRUE;
}

// ---- heap (the C heap) ---------------------------------------------------------------------------------------------------------
static char g_heap_token;
HANDLE GetProcessHeap(void) { return &g_heap_token; }
DWORD GetProcessHeaps(DWORD n, PHANDLE h) { if (n && h) h[0] = &g_heap_token; return 1; }
LPVOID HeapAlloc(HANDLE, DWORD flags, SIZE_T n) { return (flags & 8) ? calloc(1, n ? n : 1) : malloc(n ? n : 1); }
LPVOID HeapReAlloc(HANDLE, DWORD, LPVOID p, SIZE_T n) { return realloc(p, n); }
BOOL HeapFree(HANDLE, DWORD, LPVOID p) { free(p); return TRUE; }
BOOL HeapValidate(HANDLE, DWORD, LPCVOID) { return TRUE; }
HLOCAL LocalFree(HLOCAL p) { free(p); return nullptr; }
HLOCAL LocalAlloc(UINT flags, SIZE_T n) { return (flags & 0x40) ? calloc(1, n ? n : 1) : malloc(n ? n : 1); }   // LPTR/LMEM_ZEROINIT

// ---- diagnostics ---------------------------------------------------------------------------------------------------------------
void OutputDebugStringA(LPCSTR s) { if (s) fputs(s, stderr); }
void OutputDebugStringW(LPCWSTR s) { if (s) fputs(to_utf8(s).c_str(), stderr); }
BOOL IsDebuggerPresent(void) { return FALSE; }
void DebugBreak(void) { __builtin_debugtrap(); }
int MessageBoxA(HWND, LPCSTR text, LPCSTR caption, UINT) {
    fprintf(stderr, "[win32] MessageBox \"%s\": %s\n", caption ? caption : "", text ? text : "");
    return 1;   // IDOK
}
int MessageBoxW(HWND w, LPCWSTR text, LPCWSTR caption, UINT t) {
    return MessageBoxA(w, to_utf8(text).c_str(), to_utf8(caption).c_str(), t);
}
void RaiseException(DWORD code, DWORD, DWORD, const ULONG_PTR*) {
    fprintf(stderr, "[win32] RaiseException 0x%08X: aborting\n", code);
    abort();
}

// ---- misc audio/timer shims -------------------------------------------------------------------------------------------------------
HANDLE AvSetMmThreadCharacteristicsW(LPCWSTR, LPDWORD index) { if (index) *index = 0; return (HANDLE)(intptr_t)-3; }   // no MMCSS
BOOL AvSetMmThreadPriority(HANDLE, AVRT_PRIORITY) { return TRUE; }
BOOL AvRevertMmThreadCharacteristics(HANDLE) { return TRUE; }
MMRESULT timeBeginPeriod(UINT) { return 0; }
MMRESULT timeEndPeriod(UINT) { return 0; }

}  // extern "C"

// _wfopen helper of nxw_crt.h (C++ linkage)
FILE* nxw_wfopen(const wchar_t* path, const wchar_t* mode) {
    return fopen(nxw::host_path(path).c_str(), nxw::to_utf8(mode).c_str());
}
