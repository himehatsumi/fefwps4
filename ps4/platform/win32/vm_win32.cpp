// Win32 shim: virtual memory (VirtualAlloc/Free/Protect/Query, IsBad*Ptr, ReadProcessMemory) on the VM tracker (vm_core.cpp), plus the
// stack helpers and the file-mapping stubs. [memory] heap_section = 0 on the PS4: no section objects are needed, so the
// mapping APIs fail cleanly with ERROR_NOT_SUPPORTED.
#include <mutex>
#include <set>
#include <string>

#include "internal.h"
#include "vm_internal.h"

#ifndef ERROR_BAD_LENGTH
#define ERROR_BAD_LENGTH 24
#endif
#ifndef ERROR_PARTIAL_COPY
#define ERROR_PARTIAL_COPY 299
#endif

namespace nxw {

namespace {
std::atomic<VmTracker*> g_vm{nullptr};
std::mutex g_vm_mu;
constexpr uint64_t kStackGuard = kVmBlock;          // no-access block below every thread stack
constexpr uint64_t kStackPrebind = 64 * 1024;       // the part of a stack backed at creation (the thread runs there before it has an alt stack)
}  // namespace

VmTracker* vm_if_ready() { return g_vm.load(std::memory_order_acquire); }

VmTracker& vm() {
    if (VmTracker* t = g_vm.load(std::memory_order_acquire)) return *t;
    std::lock_guard<std::mutex> lk(g_vm_mu);
    if (VmTracker* t = g_vm.load(std::memory_order_relaxed)) return *t;
    VmTracker* t = new VmTracker(make_orbis_backend());
    fault_install();                                 // before the first reservation can be touched
    g_vm.store(t, std::memory_order_release);
    return *t;
}

void log_once(const char* what) {
    static std::mutex mu;
    static std::set<std::string> seen;
    {
        std::lock_guard<std::mutex> lk(mu);
        if (!seen.insert(what).second) return;
    }
    fprintf(stderr, "[win32] vm: %s\n", what);
}

}  // namespace nxw

using namespace nxw;

extern "C" {

LPVOID VirtualAlloc(LPVOID addr, SIZE_T size, DWORD type, DWORD protect) {
    if (protect & PAGE_GUARD) log_once("PAGE_GUARD ignored (no guard-page semantics)");
    if (type & MEM_TOP_DOWN) log_once("MEM_TOP_DOWN ignored");
    if (type & MEM_RESET) log_once("MEM_RESET ignored (contents are kept)");
    const bool reset = (type & MEM_RESET) != 0;
    type &= ~(DWORD)(MEM_TOP_DOWN | MEM_RESET);
    if (reset && !type) return addr;                  // MEM_RESET alone: a hint, nothing to do
    if (addr && (type & MEM_RESERVE) && ((uintptr_t)addr & (kVmGranule - 1)))
        log_once("fixed MEM_RESERVE not 64 KiB aligned (two allocations can share a 16 KiB host block)");
    uint32_t err = 0;
    uint64_t r = 0;
    try {
        r = vm().alloc((uint64_t)(uintptr_t)addr, size, type, protect, &err);
    } catch (...) {
        err = ERROR_NOT_ENOUGH_MEMORY;
    }
    if (!r) SetLastError(err);
    return (LPVOID)(uintptr_t)r;
}

BOOL VirtualFree(LPVOID addr, SIZE_T size, DWORD type) {
    uint32_t err = 0;
    bool ok = false;
    try {
        ok = vm().free((uint64_t)(uintptr_t)addr, size, type, &err);
    } catch (...) {
        err = ERROR_NOT_ENOUGH_MEMORY;
    }
    if (!ok) SetLastError(err);
    return ok ? TRUE : FALSE;
}

BOOL VirtualProtect(LPVOID addr, SIZE_T size, DWORD protect, PDWORD old) {
    if (protect & PAGE_GUARD) log_once("PAGE_GUARD ignored (no guard-page semantics)");
    uint32_t err = 0, prev = 0;
    bool ok = false;
    try {
        ok = vm().protect((uint64_t)(uintptr_t)addr, size, protect, &prev, &err);
    } catch (...) {
        err = ERROR_NOT_ENOUGH_MEMORY;
    }
    if (!ok) {
        SetLastError(err);
        return FALSE;
    }
    if (old) *old = prev;
    return TRUE;
}

SIZE_T VirtualQuery(LPCVOID addr, PMEMORY_BASIC_INFORMATION mbi, SIZE_T len) {
    if (len < sizeof *mbi || !mbi) {
        SetLastError(ERROR_BAD_LENGTH);
        return 0;
    }
    VmQuery q;
    if (!vm().query((uint64_t)(uintptr_t)addr, &q)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    memset(mbi, 0, sizeof *mbi);
    mbi->BaseAddress = (PVOID)(uintptr_t)q.base;
    mbi->AllocationBase = (PVOID)(uintptr_t)q.alloc_base;
    mbi->AllocationProtect = q.alloc_protect;
    mbi->RegionSize = (SIZE_T)q.region_size;
    mbi->State = q.state;
    mbi->Protect = q.protect;
    mbi->Type = q.type;
    return sizeof *mbi;
}

// Pointers the tracker does not know (the native stack, libc's heap) cannot be judged: they count as accessible. A reserved page,
// a decommitted page or a protection that refuses the access is "bad".
static BOOL bad_ptr(uint64_t a, uint64_t n, bool write) {
    if (!n) return FALSE;
    VmTracker& t = vm();
    VmQuery q;
    if (!t.query(a, &q) || q.state == MEM_FREE) return FALSE;
    return t.access_ok(a, n, write) ? FALSE : TRUE;
}
BOOL IsBadReadPtr(const void* p, UINT_PTR n) { return bad_ptr((uint64_t)(uintptr_t)p, n, false); }
BOOL IsBadWritePtr(LPVOID p, UINT_PTR n) { return bad_ptr((uint64_t)(uintptr_t)p, n, true); }

// Own process only: a copy that cannot fault on a reserved or no-access page.
BOOL ReadProcessMemory(HANDLE, LPCVOID base, LPVOID buf, SIZE_T n, SIZE_T* got) {
    if (got) *got = 0;
    if (bad_ptr((uint64_t)(uintptr_t)base, n, false)) {
        SetLastError(ERROR_PARTIAL_COPY);
        return FALSE;
    }
    memcpy(buf, base, n);
    if (got) *got = n;
    return TRUE;
}

// ---- file mappings: not used with [memory] heap_section = 0 -----------------------------------------------------------------------------
static DWORD no_mapping(const char* fn) {
    log_once(fn);
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}
HANDLE CreateFileMappingW(HANDLE, LPSECURITY_ATTRIBUTES, DWORD, DWORD, DWORD, LPCWSTR) { return (HANDLE)no_mapping("CreateFileMappingW is not supported"); }
HANDLE CreateFileMappingA(HANDLE, LPSECURITY_ATTRIBUTES, DWORD, DWORD, DWORD, LPCSTR) { return (HANDLE)no_mapping("CreateFileMappingA is not supported"); }
LPVOID MapViewOfFile(HANDLE, DWORD, DWORD, DWORD, SIZE_T) { return (LPVOID)no_mapping("MapViewOfFile is not supported"); }
LPVOID MapViewOfFileEx(HANDLE, DWORD, DWORD, DWORD, SIZE_T, LPVOID) { return (LPVOID)no_mapping("MapViewOfFileEx is not supported"); }
BOOL UnmapViewOfFile(LPCVOID) { return (BOOL)no_mapping("UnmapViewOfFile is not supported"); }
BOOL FlushViewOfFile(LPCVOID, SIZE_T) { return (BOOL)no_mapping("FlushViewOfFile is not supported"); }

// ---- stats and stacks -------------------------------------------------------------------------------------------------------------------
void nxw_vm_stats(NxwVmStats* out) {
    if (VmTracker* t = vm_if_ready()) *out = t->stats();
    else memset(out, 0, sizeof *out);
}

int nxw_vm_prebind(void* addr, size_t len) { return vm().prebind((uint64_t)(uintptr_t)addr, len); }

void* nxw_stack_alloc(size_t bytes) {
    if (bytes < 64 * 1024) bytes = 64 * 1024;
    bytes = (bytes + kVmBlock - 1) & ~(size_t)(kVmBlock - 1);
    uint32_t err = 0, old = 0;
    VmTracker& t = vm();
    uint64_t base = 0;
    try {
        base = t.alloc(0, bytes + kStackGuard, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE, &err);
        if (!base) return nullptr;
        if (!t.protect(base, kStackGuard, PAGE_NOACCESS, &old, &err)) throw 0;
    } catch (...) {
        if (base) t.free(base, 0, MEM_RELEASE, &err);
        return nullptr;
    }
    t.prebind(base + kStackGuard + bytes - kStackPrebind, kStackPrebind);
    return (void*)(uintptr_t)(base + kStackGuard);
}

void nxw_stack_free(void* usable_base) {
    if (!usable_base) return;
    uint32_t err = 0;
    vm().free((uint64_t)(uintptr_t)usable_base - kStackGuard, 0, MEM_RELEASE, &err);
}

void nxw_stack_leaked(void) { vm().count_leaked_stack(); }

}  // extern "C"
