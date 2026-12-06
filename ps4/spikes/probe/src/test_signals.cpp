// signals (last, riskiest): do SIGSEGV / SIGBUS / SIGILL handlers run, and with what fault address?
#include "common.h"
#include "log.h"
#include <string.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/mman.h>
#include <orbis/libkernel.h>

extern "C" int sceKernelInstallExceptionHandler(int sig, void (*handler)(int, void*));   // libkernel, not in the headers

static sigjmp_buf g_env;
static volatile int g_armed = 0, g_ran = 0, g_sig = 0, g_code = 0, g_siginfo_ok = 0;
static void* volatile g_addr = nullptr;
static volatile void* g_ctx = nullptr;
// FreeBSD values (the OpenOrbis bits/signal.h carries musl numbers for SA_SIGINFO).
static const int FW_SA_SIGINFO = 0x40, FW_SA_NODEFER = 0x10;

static void on_signal(int sig, siginfo_t* si, void* uc) {
    g_ran = 1; g_sig = sig; g_ctx = uc;
    if (si) { g_addr = si->si_addr; g_code = si->si_code; g_siginfo_ok = (si->si_signo == sig); }
    if (g_armed) { g_armed = 0; siglongjmp(g_env, 1); }
}

static void on_exception(int sig, void* ctx) {   // sceKernelInstallExceptionHandler fallback: no siginfo
    g_ran = 1; g_sig = sig; g_ctx = ctx;
    if (g_armed) { g_armed = 0; siglongjmp(g_env, 1); }
}

enum Kind { READ_NULL, WRITE_RO, UD2 };

static void fault(Kind k, void* ro_page) {
    switch (k) {
    case READ_NULL: { volatile int v = *(volatile int*)0x10; (void)v; break; }
    case WRITE_RO: *(volatile char*)ro_page = 1; break;
    case UD2: __asm__ volatile("ud2"); break;
    }
}

static bool run_case(const char* name, Kind k, void* ro_page) {
    g_ran = 0; g_sig = 0; g_code = 0; g_addr = nullptr; g_siginfo_ok = 0;
    logf("signals: case '%s' ...", name);
    if (sigsetjmp(g_env, 0) == 0) {
        g_armed = 1;
        fault(k, ro_page);
        g_armed = 0;
        logf("signals: '%s' did NOT fault (execution continued)", name);
        return false;
    } else {
        logf("signals: '%s' handler ran=%d signal=%d si_code=%d si_addr=%p siginfo_valid=%d ctx=%p", name, g_ran, g_sig, g_code, g_addr, g_siginfo_ok, (void*)g_ctx);
    }
    return g_ran != 0;
}

void test_signals() {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.__sa_handler.__sa_sigaction = (void (*)(int, struct __siginfo*, void*))on_signal;   // header macro sa_sigaction is misspelled
    sa.sa_flags = FW_SA_SIGINFO | FW_SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    const int sigs[3] = {SIGSEGV, SIGBUS, SIGILL};
    for (int s : sigs) {
        int rc = sigaction(s, &sa, nullptr);
        logf("sigaction(%d) rc=0x%08x", s, HEX(rc));
    }

    void* page = nullptr;
    int rc = sceKernelMapFlexibleMemory(&page, 64 * KIB, FW_PROT_CPU_RW, 0);
    logf("signals: flexible page for mprotect test rc=0x%08x addr=%p", HEX(rc), page);
    bool ro = false;
    if (rc == 0) {
        *(volatile char*)page = 7;
        int mr = mprotect(page, 64 * KIB, PROT_READ);
        logf("mprotect(PROT_READ) rc=%d", mr);
        ro = (mr == 0);
    }

    bool segv_ok = run_case("read unmapped 0x10", READ_NULL, nullptr);
    if (ro) run_case("write to PROT_READ page", WRITE_RO, page);
    else logf("signals: write-to-RO case skipped (no read-only page)");
    run_case("execute ud2", UD2, nullptr);

    // Fallback path: sceKernelInstallExceptionHandler (only meaningful if the sigaction path did not catch SIGSEGV).
    if (segv_ok) { logf("signals: sigaction path works; exception-handler fallback not needed"); }
    else {
    int er = sceKernelInstallExceptionHandler(SIGSEGV, on_exception);
    logf("sceKernelInstallExceptionHandler(SIGSEGV) rc=0x%08x", HEX(er));
    if (er == 0) {
        // Remove our sigaction handler first so the exception handler is the one that gets the fault.
        struct sigaction dfl; memset(&dfl, 0, sizeof dfl); dfl.sa_handler = SIG_DFL; sigaction(SIGSEGV, &dfl, nullptr);
        run_case("read unmapped 0x10 (exception handler)", READ_NULL, nullptr);
    }
    }
    if (rc == 0) sceKernelMunmap(page, 64 * KIB);
}
