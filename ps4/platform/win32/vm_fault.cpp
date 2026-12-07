// Fault bridge: SIGSEGV / SIGBUS -> lazy backing -> vectored exception handlers -> unhandled filter -> crash log.
// The OpenOrbis headers carry musl values for signal constants and structs while the kernel is FreeBSD: everything the headers get
// wrong (SA_ONSTACK, SIGBUS, the sigaltstack layout) is spelled out here. The ucontext layout is unknown, so no register is read; the
// crash log dumps the raw words instead.
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <mutex>

#include "internal.h"
#include "nxrt/log.h"
#include "vm_internal.h"

extern "C" char __text_start[];

namespace nxw {
namespace {

constexpr int kSigBus = 10, kSigSegv = 11;                   // FreeBSD numbers (the header says SIGBUS = 7: that is SIGEMT here)
constexpr int kSaOnstack = 0x1, kSaSiginfo = 0x40, kSaNodefer = 0x10;
constexpr size_t kAltStackBytes = 64 * 1024;
constexpr int kMaxVeh = 64;
constexpr const char* kCrashLog = "/data/fefwps4/crash.log";
// The PS4's ucontext_t: FreeBSD amd64's mcontext_t (onstack, rdi, rsi, rdx, rcx, r8, r9, rax, rbx, rbp, r10..r15, trapno, addr, flags,
// err, rip, cs, rflags, rsp, ss) starting at qword 8. Measured from a null read: addr 0 at 25, err 4 (user read, not present) at 27,
// cs 0x43 at 29, ss 0x3b at 32, rip inside lifted code at 28, rbx = the lifted code's Ctx pointer.
constexpr int kUcRdi = 9, kUcRsi = 10, kUcRdx = 11, kUcRcx = 12, kUcR8 = 13, kUcR9 = 14, kUcRax = 15, kUcRbx = 16, kUcRbp = 17,
              kUcR10 = 18, kUcR11 = 19, kUcR12 = 20, kUcR13 = 21, kUcR14 = 22, kUcR15 = 23, kUcErr = 27, kUcRip = 28, kUcCs = 29,
              kUcRflags = 30, kUcRsp = 31;
constexpr int kUcGpr[] = {kUcRax, kUcRcx, kUcRdx, kUcRbx, kUcRsp, kUcRbp, kUcRsi, kUcRdi, kUcR8, kUcR9, kUcR10, kUcR11, kUcR12,
                          kUcR13, kUcR14, kUcR15};   // CONTEXT's order: Rax .. R15

#if defined(__FreeBSD__)
#define NXW_TLS_IE __attribute__((tls_model("initial-exec")))     // keep __tls_get_addr out of the handler
#else
#define NXW_TLS_IE
#endif
thread_local int t_depth NXW_TLS_IE = 0;                     // nested fault inside the handler: straight to the crash log
thread_local uint64_t t_retry_page NXW_TLS_IE = 0;           // page of the last "backed meanwhile, try again" return
thread_local void* t_altstack NXW_TLS_IE = nullptr;

// FreeBSD's stack_t (the header's is musl's: ss_sp, ss_flags, ss_size)
struct FbsdStack {
    void* ss_sp;
    size_t ss_size;
    int ss_flags;
};
typedef int (*SigAltFn)(const FbsdStack*, FbsdStack*);

// ---- vectored exception handlers: written under a mutex, read by the handler without any lock --------------------------------------------
struct VehList {
    PVECTORED_EXCEPTION_HANDLER fn[kMaxVeh];
    uintptr_t id[kMaxVeh];
    int n;
};
VehList g_veh[2];
std::atomic<int> g_veh_active{0};
std::mutex g_veh_mu;
uintptr_t g_veh_next = 0x56454801;
std::atomic<LPTOP_LEVEL_EXCEPTION_FILTER> g_filter{nullptr};

// ---- crash log: plain open/write/fsync ------------------------------------------------------------------------------------------------------
struct CrashOut {
    int fd;
    void put(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        char b[600];
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(b, sizeof b, fmt, ap);
        va_end(ap);
        if (n > 0 && fd >= 0) {
            ssize_t r = write(fd, b, n < (int)sizeof b ? n : (int)sizeof b - 1);
            (void)r;
        }
    }
};

void dump_vm_view(CrashOut& o, uint64_t addr) {
    VmTracker* t = vm_if_ready();
    if (!t) {
        o.put("tracker: not created yet\n");
        return;
    }
    const VmPeek v = t->peek(addr, false);
    if (!v.known) {
        o.put("tracker view of 0x%llx: unavailable (lock busy or held by this thread)\n", (unsigned long long)addr);
        return;
    }
    o.put("tracker view of 0x%llx: %s, logical protect 0x%x, block %s host prot %d, allocation base 0x%llx\n", (unsigned long long)addr,
          v.state == 0x1000 ? "COMMIT" : v.state == 0x2000 ? "RESERVE" : "FREE", v.protect, v.backed ? "backed" : "not backed", v.host_prot,
          (unsigned long long)v.alloc_base);
    const NxwVmStats s = t->stats();
    o.put("stats: %llu MiB physical in use, pool %llu MiB, %llu blocks backed, %llu faults served, %llu MiB reserved, %llu stacks leaked\n",
          (unsigned long long)(s.phys_bytes_in_use >> 20), (unsigned long long)(s.pool_bytes >> 20), (unsigned long long)s.blocks_backed,
          (unsigned long long)s.faults_served, (unsigned long long)(s.reserved_bytes >> 20), (unsigned long long)s.leaked_stacks);
}

void write_crash_log(const char* why, int sig, const siginfo_t* si, const void* uc, uint64_t addr) {
    CrashOut o{open(kCrashLog, O_WRONLY | O_CREAT | O_APPEND, 0644)};
    o.put("---- fefwps4 crash: %s\n", why);
    o.put("signal %d, si_code %d, si_addr 0x%llx, thread %p\n", sig, si ? si->si_code : -1, (unsigned long long)addr, (void*)pthread_self());
    o.put("__text_start = %p\n", (void*)__text_start);
    dump_vm_view(o, addr);
    if (uc) {                                                   // find rip empirically: compare with __text_start and the lifted symbols
        o.put("raw ucontext, first 64 qwords:\n");
        const uint64_t* q = (const uint64_t*)uc;
        for (int i = 0; i < 64; i += 4)
            o.put("  [%2d] %016llx %016llx %016llx %016llx\n", i, (unsigned long long)q[i], (unsigned long long)q[i + 1],
                  (unsigned long long)q[i + 2], (unsigned long long)q[i + 3]);
        // PS4 layout (measured 2026-12-07: the FreeBSD amd64 mcontext_t, 6 qwords later than FreeBSD's ucontext_t puts it): see kUc*.
        const uint64_t rip = q[kUcRip], rsp = q[kUcRsp], text = (uint64_t)__text_start, text_end = text + (256ull << 20);
        o.put("rip 0x%llx (text+0x%llx), rsp 0x%llx, rbp 0x%llx, rbx 0x%llx, err %llu, cs 0x%llx\n", (unsigned long long)rip,
              (unsigned long long)(rip - text), (unsigned long long)rsp, (unsigned long long)q[kUcRbp], (unsigned long long)q[kUcRbx],
              (unsigned long long)q[kUcErr], (unsigned long long)q[kUcCs]);
        if (rsp && !(rsp & 7)) {
            const uint64_t* s = (const uint64_t*)rsp;
            o.put("stack at rsp, 64 qwords:\n");
            for (int i = 0; i < 64; i++) {
                const uint64_t v = s[i];
                if (v >= text && v < text_end) o.put("  [rsp+0x%03x] %016llx  text+0x%llx\n", i * 8, (unsigned long long)v, (unsigned long long)(v - text));
                else o.put("  [rsp+0x%03x] %016llx\n", i * 8, (unsigned long long)v);
            }
        }
    }
    if (o.fd >= 0) {
        fsync(o.fd);
        close(o.fd);
    }
}

void note_to_crash_log(const char* msg) {
    CrashOut o{open(kCrashLog, O_WRONLY | O_CREAT | O_APPEND, 0644)};
    o.put("---- fefwps4 fatal: %s\n", msg);
    if (o.fd >= 0) {
        fsync(o.fd);
        close(o.fd);
    }
}

void restore_default_handlers() {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = SIG_DFL;
    sigemptyset(&sa.sa_mask);
    sigaction(kSigSegv, &sa, nullptr);
    sigaction(kSigBus, &sa, nullptr);
}

[[noreturn]] void fatal(const char* why, int sig, const siginfo_t* si, const void* uc, uint64_t addr) {
    write_crash_log(why, sig, si, uc, addr);
    fprintf(stderr, "[vm] fatal: %s (si_addr 0x%llx)\n", why, (unsigned long long)addr);
    // The nxrt log last and best effort: the faulting thread may be inside it, holding its lock. crash.log is already on disk.
    NXLOG_E("vm", "%s (si_addr 0x%llx)", why, (unsigned long long)addr);
    nxrt::log_flush();
    abort();
}

// ---- the handler ----------------------------------------------------------------------------------------------------------------------------
void on_fault(int sig, siginfo_t* si, void* uc) {
    const uint64_t addr = si ? (uint64_t)(uintptr_t)si->si_addr : 0;
    struct Depth {
        Depth() { t_depth++; }
        ~Depth() { t_depth--; }
    } depth;
    if (t_depth > 1) {                                           // a fault inside this handler: do not run any more of it
        write_crash_log("fault inside the fault handler", sig, si, uc, addr);
        restore_default_handlers();
        return;
    }

    // 1. lazy backing
    VmTracker* t = vm_if_ready();
    if (t) {
        const VmFaultResult r = t->fault(addr);
        switch (r.kind) {
            case VmFault::Backed:
                return;
            case VmFault::AlreadyBacked: {
                // Another thread backed the block between our fault and now. A read-write block cannot refuse a data access:
                // just retry. A read-only one is retried once per page; a second fault there is a real violation.
                const uint64_t page = addr & ~(kVmPage - 1);
                if (r.host_prot == kHostRW) return;
                if (r.host_prot == kHostR && t_retry_page != page) {
                    t_retry_page = page;
                    return;
                }
                t_retry_page = 0;
                break;
            }
            case VmFault::OutOfMemory: {
                const NxwVmStats s = t->stats();
                char msg[160];
                snprintf(msg, sizeof msg, "out of PS4 direct memory: %llu MiB in use", (unsigned long long)(s.phys_bytes_in_use >> 20));
                fatal(msg, sig, si, uc, addr);
            }
            case VmFault::MapFailed:
                fatal("sceKernelMapDirectMemory failed while backing a block", sig, si, uc, addr);
            case VmFault::Reentry:
                fatal("fault while the VM tracker lock is held by the faulting thread", sig, si, uc, addr);
            case VmFault::NotMine:
                break;
        }
    }

    // 2. vectored handlers, with a synthesized EXCEPTION_RECORD. The access kind is a guess: a block that is backed and readable
    // faulted on a write; anything else on a read.
    EXCEPTION_RECORD er;
    memset(&er, 0, sizeof er);
    er.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
    er.NumberParameters = 2;
    er.ExceptionInformation[1] = (ULONG_PTR)addr;
    if (t) {
        const VmPeek v = t->peek(addr, true);
        er.ExceptionInformation[0] = (v.known && v.backed && v.host_prot != kHostNone) ? 1 : 0;
    }
    // The registers from the kernel's ucontext (PS4 layout, kUc*), so handlers see where the fault is; a handler that continues may have
    // changed them (skipped the instruction, redirected rip): written back. The page-fault error code gives the access kind exactly.
    CONTEXT ctx;
    memset(&ctx, 0, sizeof ctx);
    uint64_t* q = (uint64_t*)uc;
    DWORD64* gpr = &ctx.Rax;
    if (q) {
        for (int i = 0; i < 16; i++) gpr[i] = q[kUcGpr[i]];
        ctx.Rip = q[kUcRip];
        ctx.EFlags = (DWORD)q[kUcRflags];
        ctx.SegCs = (WORD)q[kUcCs];
        ctx.ContextFlags = 0x10000B;                          // CONTEXT_AMD64 | CONTROL | INTEGER
        const uint64_t err = q[kUcErr];
        er.ExceptionInformation[0] = (err & 0x10) ? 8 : (err & 2) ? 1 : 0;   // instruction fetch / write / read
        er.ExceptionAddress = (PVOID)(uintptr_t)ctx.Rip;
    }
    auto resume = [&] {
        if (!q) return;
        for (int i = 0; i < 16; i++) q[kUcGpr[i]] = gpr[i];
        q[kUcRip] = ctx.Rip;
        q[kUcRflags] = ctx.EFlags;
    };
    EXCEPTION_POINTERS ep{&er, &ctx};
    const VehList& l = g_veh[g_veh_active.load(std::memory_order_acquire)];
    for (int i = 0, n = l.n; i < n; i++)
        if (l.fn[i] && l.fn[i](&ep) == EXCEPTION_CONTINUE_EXECUTION) { resume(); return; }

    // 3. crash log first: upstream's crash reporter (the unhandled-exception filter) ends the process and never returns
    write_crash_log("unhandled access violation", sig, si, uc, addr);

    // 4. the unhandled-exception filter; then the default action when the faulting instruction runs again
    if (LPTOP_LEVEL_EXCEPTION_FILTER f = g_filter.load()) {
        if (f(&ep) == EXCEPTION_CONTINUE_EXECUTION) { resume(); return; }
    }
    restore_default_handlers();
}

std::atomic<bool> g_installed{false};
std::mutex g_install_mu;

}  // namespace

void fault_install() {
    if (g_installed.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lk(g_install_mu);
    if (g_installed.load()) return;
    vm_set_fatal_hook(note_to_crash_log);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.__sa_handler.__sa_sigaction = (void (*)(int, struct __siginfo*, void*))on_fault;      // the header macro is misspelled
    sa.sa_flags = kSaSiginfo | kSaOnstack | kSaNodefer;           // FreeBSD values (probe2 used 0x40 | 0x10 successfully)
    sigemptyset(&sa.sa_mask);
    const int r1 = sigaction(kSigSegv, &sa, nullptr), r2 = sigaction(kSigBus, &sa, nullptr);
    if (r1 || r2) fprintf(stderr, "[vm] sigaction failed: SIGSEGV rc=%d SIGBUS rc=%d\n", r1, r2);
    g_installed.store(true, std::memory_order_release);
}

}  // namespace nxw

using namespace nxw;

extern "C" {

void nxw_thread_prepare(void) {
    if (t_altstack) return;
    fault_install();
    void* mem = malloc(kAltStackBytes);
    if (!mem) return;
    FbsdStack ss{mem, kAltStackBytes, 0};
    const int rc = ((SigAltFn)&sigaltstack)(&ss, nullptr);
    if (rc != 0) {
        fprintf(stderr, "[vm] sigaltstack failed rc=%d\n", rc);
        free(mem);
        return;
    }
    t_altstack = mem;                                            // lives as long as the thread
}

void nxw_thread_altstack_report(char* out, size_t n) {
    FbsdStack cur{};
    const int rc = ((SigAltFn)&sigaltstack)(nullptr, &cur);
    snprintf(out, n, "sigaltstack(read) rc=%d sp=%p size=%llu flags=0x%x (ours %p)", rc, cur.ss_sp, (unsigned long long)cur.ss_size, cur.ss_flags,
             t_altstack);
}

PVOID AddVectoredExceptionHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER h) {
    if (!h) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    fault_install();
    std::lock_guard<std::mutex> lk(g_veh_mu);
    const int cur = g_veh_active.load();
    const VehList& a = g_veh[cur];
    if (a.n >= kMaxVeh) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return nullptr;
    }
    VehList& b = g_veh[cur ^ 1];
    const uintptr_t id = g_veh_next++;
    int k = 0;
    if (first) {
        b.fn[k] = h;
        b.id[k++] = id;
    }
    for (int i = 0; i < a.n; i++, k++) {
        b.fn[k] = a.fn[i];
        b.id[k] = a.id[i];
    }
    if (!first) {
        b.fn[k] = h;
        b.id[k++] = id;
    }
    b.n = k;
    g_veh_active.store(cur ^ 1, std::memory_order_release);
    return (PVOID)id;
}

ULONG RemoveVectoredExceptionHandler(PVOID handle) {
    std::lock_guard<std::mutex> lk(g_veh_mu);
    const int cur = g_veh_active.load();
    const VehList& a = g_veh[cur];
    VehList& b = g_veh[cur ^ 1];
    int k = 0;
    bool found = false;
    for (int i = 0; i < a.n; i++) {
        if (a.id[i] == (uintptr_t)handle) {
            found = true;
            continue;
        }
        b.fn[k] = a.fn[i];
        b.id[k++] = a.id[i];
    }
    if (!found) return 0;
    b.n = k;
    g_veh_active.store(cur ^ 1, std::memory_order_release);
    return 1;
}

LPTOP_LEVEL_EXCEPTION_FILTER SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER f) {
    fault_install();
    return g_filter.exchange(f);
}

}  // extern "C"
