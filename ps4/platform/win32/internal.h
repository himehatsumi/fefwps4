// Internals shared by the Win32 shim implementation files (not visible to runtime code).
#pragma once
#include <windows.h>

#include <atomic>
#include <pthread.h>
#include <string>

namespace nxw {

// ---- logging: stderr now; Phase 3 routes it to the PS4 log --------------------------------------------------------------------
void log_stub(const char* fn);             // "win32 stub: <fn> not implemented" once per function
DWORD fail_stub(const char* fn);           // log + SetLastError(ERROR_CALL_NOT_IMPLEMENTED); returns 0
#define NXW_STUB(name) (nxw::fail_stub(name))

// ---- UTF-8 <-> wchar_t (32 bit here) -------------------------------------------------------------------------------------------
std::string to_utf8(const wchar_t* w, size_t n = (size_t)-1);
std::wstring to_wide(const char* s, size_t n = (size_t)-1);
std::string host_path(const char* win_path);            // backslashes to slashes, \\?\ prefix dropped
std::string host_path(const wchar_t* win_path);
DWORD errno_to_win(int e);                              // errno -> GetLastError code

// ---- kernel objects ------------------------------------------------------------------------------------------------------------
enum class Kind : uint32_t { Thread = 1, Event, Mutex, Semaphore, Timer, File, Find, Snapshot, Mapping };

// Every HANDLE the shim hands out points at an Obj. Pseudo handles (current process/thread) are small negative values.
struct Obj {
    uint32_t magic = 0x4e585748;  // 'NXWH'
    Kind kind;
    std::atomic<int> refs{1};
    pthread_mutex_t mu;
    pthread_cond_t cv;
    explicit Obj(Kind k);
    virtual ~Obj();
    // WaitForSingleObject support: true if the object is signalled now (and consumes the signal if it is auto-reset). Called with mu held.
    virtual bool try_acquire(DWORD tid) { (void)tid; return false; }
    // Earliest absolute deadline (CLOCK_MONOTONIC ns) at which try_acquire may start to succeed, or 0 (timers).
    virtual uint64_t wake_deadline_ns() { return 0; }
};

HANDLE to_handle(Obj* o);
Obj* from_handle(HANDLE h, Kind k);   // nullptr (and ERROR_INVALID_HANDLE) if h is not a live object of that kind
void add_ref(Obj* o);
void release(Obj* o);                  // deletes at zero

uint64_t now_ns();                     // CLOCK_MONOTONIC
void abs_deadline(timespec* ts, DWORD ms, clockid_t clock = CLOCK_REALTIME);
// parking lot: wait until woken (or timeout) if *addr still equals `expect`
bool park(const volatile void* addr, bool (*still_waiting)(const volatile void*, uint64_t), uint64_t arg, DWORD ms);
void unpark(const volatile void* addr, bool all);

DWORD current_tid();
// wait on a single Obj with a timeout; the core of WaitForSingleObject
DWORD wait_obj(Obj* o, DWORD ms);

}  // namespace nxw
