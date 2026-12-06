// fefwps4 probe 2: memory-model facts for the runtime port. No GPU. Every test logs "begin X" (flushed) first.
#include "fw_common.h"
#include "fw_log.h"
#include "pad.h"
#include "screen.h"
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <orbis/libkernel.h>

constexpr int FIXED = 0x10, NOOVER = 0x80;             // SCE_KERNEL_MAP_FIXED, FW_MAP_NO_OVERWRITE
constexpr uint64_t PAGE = 16 * KIB;
typedef int (*AvailFlexFn)(size_t*);

// ---- logging: file (fsync per line), stdout, a ring for the screen -------------------------------------------------------
static FILE* g_log;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_ring[28][150];
static int g_ring_n;
static char g_current[100] = "starting";
static volatile uint64_t g_test_start;

void logf(const char* fmt, ...) {
    char body[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);
    uint64_t us = sceKernelGetProcessTime();
    char line[460];
    snprintf(line, sizeof line, "[%4llu.%03llu] %s\n", (unsigned long long)(us / 1000000), (unsigned long long)((us / 1000) % 1000), body);
    pthread_mutex_lock(&g_lock);
    fputs(line, stdout);
    if (g_log) { fputs(line, g_log); fflush(g_log); fsync(fileno(g_log)); }
    snprintf(g_ring[g_ring_n++ % 28], sizeof g_ring[0], "%.148s", line);
    pthread_mutex_unlock(&g_lock);
}

static void begin(const char* name) {
    snprintf(g_current, sizeof g_current, "%s", name);
    g_test_start = sceKernelGetProcessTime();
    logf("begin %s", name);
}

// ---- helpers --------------------------------------------------------------------------------------------------------------
struct VqInfo { void* start; void* end; int64_t offset; int prot; int mtype; unsigned bits; char name[32]; };
typedef int (*VqFn)(const void*, int, VqInfo*, size_t);

static bool region_free(uint64_t a, uint64_t len) {
    VqInfo i; memset(&i, 0, sizeof i);
    if (((VqFn)&sceKernelVirtualQuery)((void*)a, 1, &i, sizeof i) != 0) return true;
    return (uint64_t)i.start >= a + len;
}

static int dalloc(size_t len, size_t align, int64_t* off) {
    return sceKernelAllocateDirectMemory(0, (int64_t)dm_total(), len, align, 0, off);
}
static int dmap(void** a, size_t len, int prot, int flags, int64_t off, size_t align = 0) {
    return sceKernelMapDirectMemory(a, len, prot, flags, off, align);
}
static uint64_t flex() { size_t s = 0; return ((AvailFlexFn)&sceKernelAvailableFlexibleMemorySize)(&s) == 0 ? s : 0; }
#define MIBS(x) ((unsigned long long)((x) / MIB))

// ---- fault handler (tests 2 and 5) ------------------------------------------------------------------------------------------
enum Mode { M_OFF, M_MAP, M_JUMP };
static volatile int g_mode = M_OFF;
static sigjmp_buf g_jmp;
static volatile int g_hits, g_hit_sig, g_hit_code, g_map_rc;
static void* volatile g_hit_addr;
static volatile uint64_t g_hit_rip, g_hit_mcaddr, g_hit_trap;
static volatile uint64_t g_pool_off, g_pool_len, g_pool_used;     // direct memory handed out by M_MAP
static volatile int g_pool_ready;

// FreeBSD amd64 ucontext_t: sigset (16 bytes), then mcontext_t: mc_trapno at +128, mc_addr at +136, mc_rip at +160.
static uint64_t uc_u64(void* uc, int off) { return uc ? *(uint64_t*)((char*)uc + 16 + off) : 0; }

static void on_fault(int sig, siginfo_t* si, void* uc) {
    g_hits++;
    g_hit_sig = sig;
    g_hit_addr = si ? si->si_addr : nullptr;
    g_hit_code = si ? si->si_code : -1;
    g_hit_rip = uc_u64(uc, 160);
    g_hit_mcaddr = uc_u64(uc, 136);
    g_hit_trap = uc_u64(uc, 128) & 0xFFFFFFFFull;
    if (g_mode == M_MAP && g_hits <= 8 && g_hit_addr && g_pool_used + PAGE <= g_pool_len) {
        void* page = (void*)((uint64_t)g_hit_addr & ~(PAGE - 1));
        g_map_rc = dmap(&page, PAGE, FW_PROT_CPU_RW, FIXED, (int64_t)(g_pool_off + g_pool_used), PAGE);
        if (g_map_rc != 0) g_map_rc = dmap(&page, PAGE, FW_PROT_CPU_RW, FIXED | NOOVER, (int64_t)(g_pool_off + g_pool_used), PAGE);
        g_pool_used += PAGE;
        if (g_map_rc == 0) return;                    // resume the faulting instruction
    }
    siglongjmp(g_jmp, 1);                             // M_JUMP, a failed map, or a fault loop: leave the test
}

static void install_handler() {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.__sa_handler.__sa_sigaction = (void (*)(int, struct __siginfo*, void*))on_fault;   // header macro is misspelled
    sa.sa_flags = 0x40 | 0x10;                        // FreeBSD SA_SIGINFO | SA_NODEFER (the OpenOrbis header has musl values)
    sigemptyset(&sa.sa_mask);
    logf("sigaction SIGSEGV rc=%d, SIGBUS rc=%d", sigaction(SIGSEGV, &sa, nullptr), sigaction(SIGBUS, &sa, nullptr));
}

static void log_hit(const char* what) {
    logf("  %s: hits=%d sig=%d si_code=%d si_addr=%p mc_addr=0x%llx mc_rip=0x%llx trapno=%llu map_rc=0x%08x", what, g_hits, g_hit_sig,
         g_hit_code, g_hit_addr, (unsigned long long)g_hit_mcaddr, (unsigned long long)g_hit_rip, (unsigned long long)g_hit_trap, HEX(g_map_rc));
}

// ---- test 1: alias mapping -----------------------------------------------------------------------------------------------
static void test_alias() {
    begin("alias: one 64 KiB direct block at two fixed addresses");
    const size_t LEN = 64 * KIB;
    const uint64_t A1 = 0x6000000000ull, A2 = 0x7800000000ull;
    int64_t off = 0;
    int rc = dalloc(LEN, FW_DMEM_ALIGN, &off);
    logf("  dmem alloc 64 KiB rc=0x%08x off=0x%llx", HEX(rc), (unsigned long long)off);
    if (rc) return;
    static const int prots[2] = {FW_PROT_CPU_RW, FW_PROT_CPU_GPU_RW};
    for (int v = 0; v < 2; v++) {
        uint64_t a1 = A1 + v * 0x100000, a2 = A2 + v * 0x100000;
        logf("  -- variant prot=0x%02x (%s) at 0x%llx and 0x%llx", prots[v], v ? "with GPU bits" : "CPU only", (unsigned long long)a1, (unsigned long long)a2);
        if (!region_free(a1, LEN) || !region_free(a2, LEN)) { logf("  address range occupied: skipped"); continue; }
        void *p1 = (void*)a1, *p2 = (void*)a2;
        int r1 = sceKernelReserveVirtualRange(&p1, LEN, FIXED | NOOVER, 0);
        int r2 = sceKernelReserveVirtualRange(&p2, LEN, FIXED | NOOVER, 0);
        logf("  reserve: rc1=0x%08x rc2=0x%08x", HEX(r1), HEX(r2));
        p1 = (void*)a1; p2 = (void*)a2;
        int m1 = dmap(&p1, LEN, prots[v], FIXED | NOOVER, off, FW_DMEM_ALIGN);
        logf("  map #1 FIXED|NO_OVERWRITE rc=0x%08x addr=%p", HEX(m1), p1);
        if (m1) { p1 = (void*)a1; m1 = dmap(&p1, LEN, prots[v], FIXED, off, FW_DMEM_ALIGN); logf("  map #1 FIXED (over our reservation) rc=0x%08x addr=%p", HEX(m1), p1); }
        int m2 = dmap(&p2, LEN, prots[v], FIXED | NOOVER, off, FW_DMEM_ALIGN);
        logf("  map #2 FIXED|NO_OVERWRITE rc=0x%08x addr=%p", HEX(m2), p2);
        if (m2) { p2 = (void*)a2; m2 = dmap(&p2, LEN, prots[v], FIXED, off, FW_DMEM_ALIGN); logf("  map #2 FIXED (over our reservation) rc=0x%08x addr=%p", HEX(m2), p2); }
        if (!m1 && !m2) {
            volatile uint64_t* w = (volatile uint64_t*)a1; volatile uint64_t* r = (volatile uint64_t*)a2;
            w[0] = 0x1122334455667788ull; w[LEN / 8 - 1] = 0xCAFEF00DCAFEF00Dull;
            bool fwd = r[0] == 0x1122334455667788ull && r[LEN / 8 - 1] == 0xCAFEF00DCAFEF00Dull;
            r[5] = 0xDEADBEEFull;
            bool back = w[5] == 0xDEADBEEFull;
            logf("  ALIAS %s: write via #1 read via #2 = %s; write via #2 read via #1 = %s", fwd && back ? "WORKS" : "does NOT alias", fwd ? "ok" : "MISMATCH", back ? "ok" : "MISMATCH");
        } else logf("  plain double map FAILED: the aliasing libs (libkernel_dmem_aliasing*.so) would be the next thing to try");
        logf("  munmap #1 rc=0x%08x #2 rc=0x%08x", HEX(sceKernelMunmap((void*)a1, LEN)), HEX(sceKernelMunmap((void*)a2, LEN)));
    }
    sceKernelReleaseDirectMemory(off, LEN);
}

// ---- test 4: many small mappings -------------------------------------------------------------------------------------------
static void test_many_maps() {
    begin("many: 4096 separate 16 KiB fixed direct-memory mappings");
    const int N = 4096;
    const uint64_t BASE = 0x4000000000ull;
    const size_t TOTAL = (size_t)N * PAGE;
    if (!region_free(BASE, TOTAL)) { logf("  range occupied: skipped"); return; }
    int64_t off = 0;
    int rc = dalloc(TOTAL, FW_DMEM_ALIGN, &off);
    logf("  dmem alloc %llu MiB rc=0x%08x", MIBS(TOTAL), HEX(rc));
    if (rc) return;
    uint64_t t0 = sceKernelGetProcessTime();
    int done = 0, err = 0;
    for (; done < N; done++) {
        void* p = (void*)(BASE + (uint64_t)done * PAGE);
        err = dmap(&p, PAGE, FW_PROT_CPU_RW, FIXED | NOOVER, off + (int64_t)done * PAGE, PAGE);
        if (err) break;
        *(volatile uint64_t*)p = (uint64_t)done;
        if (done % 1024 == 0) logf("  ... %d mapped", done);
    }
    uint64_t t1 = sceKernelGetProcessTime();
    logf("  mapped %d of %d, first error 0x%08x, %.1f ms total (%.1f us/map)", done, N, HEX(err), (t1 - t0) / 1000.0, done ? (double)(t1 - t0) / done : 0.0);
    int bad = 0;
    for (int i = 0; i < done; i++) if (*(volatile uint64_t*)(BASE + (uint64_t)i * PAGE) != (uint64_t)i) bad++;
    logf("  readback mismatches: %d", bad);
    t0 = sceKernelGetProcessTime();
    int urc = 0;
    for (int i = 0; i < done; i++) { int r = sceKernelMunmap((void*)(BASE + (uint64_t)i * PAGE), PAGE); if (r) urc = r; }
    t1 = sceKernelGetProcessTime();
    logf("  munmap one by one: %.1f ms, last error 0x%08x", (t1 - t0) / 1000.0, HEX(urc));
    logf("  release dmem rc=0x%08x", HEX(sceKernelReleaseDirectMemory(off, TOTAL)));
}

// ---- test 3: thread stacks in direct memory ---------------------------------------------------------------------------------
static uint64_t g_deepest[16];
static int __attribute__((noinline)) recurse(int depth, volatile uint64_t* deepest, uint64_t limit_bytes) {
    volatile char buf[4096];
    buf[0] = (char)depth; buf[4095] = (char)depth;
    if ((uint64_t)(depth + 1) * 4400 < limit_bytes) {
        int r = recurse(depth + 1, deepest, limit_bytes);
        return r + buf[0] + buf[4095];
    }
    *deepest = (uint64_t)depth * 4400;
    return buf[0];
}
struct StackJob { int idx; uint64_t bytes; };
static void* stack_body(void* p) {
    StackJob* j = (StackJob*)p;
    recurse(0, &g_deepest[j->idx], j->bytes);
    sceKernelUsleep(50000);
    return nullptr;
}

static bool run_stack_threads(int n, size_t stack, uint64_t depth_bytes, bool in_dmem) {
    int64_t off = 0;
    void* mem = nullptr;
    if (in_dmem) {
        int rc = dalloc((size_t)n * stack, 2 * MIB, &off);
        if (!rc) rc = dmap(&mem, (size_t)n * stack, FW_PROT_CPU_RW, 0, off, 2 * MIB);
        logf("    dmem %llu MiB alloc+map rc=0x%08x at %p", MIBS((uint64_t)n * stack), HEX(rc), mem);
        if (rc) return false;
    }
    uint64_t f0 = flex();
    pthread_t th[16]; StackJob jobs[16]; int created = 0;
    for (int i = 0; i < n; i++) {
        jobs[i] = {i, depth_bytes};
        g_deepest[i] = 0;
        pthread_attr_t at; pthread_attr_init(&at);
        int ra = in_dmem ? pthread_attr_setstack(&at, (char*)mem + (size_t)i * stack, stack) : pthread_attr_setstacksize(&at, stack);
        int rc = pthread_create(&th[i], &at, stack_body, &jobs[i]);
        if (rc || ra) logf("    thread %d: setstack rc=0x%08x create rc=0x%08x", i, HEX(ra), HEX(rc));
        if (rc) break;
        created++;
    }
    uint64_t f1 = flex();
    for (int i = 0; i < created; i++) pthread_join(th[i], nullptr);
    int ok = 0;
    for (int i = 0; i < created; i++) ok += g_deepest[i] >= depth_bytes - 8192;
    logf("    %s stacks: created %d/%d, reached depth ~%llu MiB on %d; flexible %llu -> %llu MiB while running", in_dmem ? "dmem" : "default", created, n,
         MIBS(depth_bytes), ok, MIBS(f0), MIBS(f1));
    if (in_dmem) { sceKernelMunmap(mem, (size_t)n * stack); sceKernelReleaseDirectMemory(off, (size_t)n * stack); }
    return ok == n;
}

static void test_stacks() {
    begin("stacks: thread stack in direct memory (1 x 8 MiB, recursing 6 MiB)");
    logf("  flexible memory before: %llu MiB", MIBS(flex()));
    bool one = run_stack_threads(1, 8 * MIB, 6 * MIB, true);
    logf("  single dmem-stack thread: %s", one ? "OK" : "FAILED");
    begin("stacks: 16 threads x 8 MiB in direct memory");
    bool many = run_stack_threads(16, 8 * MIB, 6 * MIB, true);
    logf("  16 dmem-stack threads: %s; flexible memory after: %llu MiB", many ? "OK" : "FAILED", MIBS(flex()));
    begin("stacks: 16 threads x 8 MiB default (flexible) stacks for comparison");
    run_stack_threads(16, 8 * MIB, 6 * MIB, false);
    logf("  flexible memory after: %llu MiB", MIBS(flex()));
}

// ---- test 2: SIGSEGV handler maps memory ---------------------------------------------------------------------------------
static void test_segv_map() {
    begin("segv: handler maps direct memory at the faulting 16 KiB page");
    const uint64_t BASE = 0x6800000000ull;
    const size_t RES = 1 * MIB;
    install_handler();
    if (!region_free(BASE, RES)) { logf("  range occupied: skipped"); return; }
    void* a = (void*)BASE;
    int rc = sceKernelReserveVirtualRange(&a, RES, FIXED | NOOVER, 0);
    int64_t off = 0;
    int rd = dalloc(256 * KIB, FW_DMEM_ALIGN, &off);
    logf("  reserve 1 MiB at 0x%llx rc=0x%08x; pool dmem 256 KiB rc=0x%08x", (unsigned long long)BASE, HEX(rc), HEX(rd));
    if (rc || rd) return;
    g_pool_off = (uint64_t)off; g_pool_len = 256 * KIB; g_pool_used = 0; g_hits = 0; g_map_rc = 0;
    volatile uint64_t* target = (volatile uint64_t*)(BASE + 5 * PAGE + 8);
    if (sigsetjmp(g_jmp, 1) == 0) {
        g_mode = M_MAP;
        *target = 0xABCDEF0123456789ull;              // faults: the page is only reserved
        g_mode = M_OFF;
        bool ok = *target == 0xABCDEF0123456789ull;
        log_hit("write to reserved page");
        logf("  RESULT: execution resumed after the handler mapped the page; value %s", ok ? "written and read back OK" : "MISMATCH");
        g_hits = 0;
        g_mode = M_MAP;
        volatile uint64_t* t2 = (volatile uint64_t*)(BASE + 9 * PAGE);
        uint64_t v = *t2;                             // a read fault on another reserved page
        g_mode = M_OFF;
        log_hit("read of second reserved page");
        logf("  second page read value=0x%llx (fresh direct memory)", (unsigned long long)v);
    } else {
        g_mode = M_OFF;
        log_hit("handler gave up (map failed or fault loop)");
        logf("  RESULT: FAILED to resume");
    }
    g_mode = M_OFF;
    sceKernelMunmap((void*)BASE, RES);
    sceKernelReleaseDirectMemory(off, 256 * KIB);
}

// ---- test 5: 4 KiB mprotect inside 16 KiB pages ------------------------------------------------------------------------------
static bool probe_write(volatile char* p, const char* what) {
    g_hits = 0;
    if (sigsetjmp(g_jmp, 1) == 0) {
        g_mode = M_JUMP;
        *p = 0x42;
        g_mode = M_OFF;
        logf("  write to %s: no fault", what);
        return true;
    }
    g_mode = M_OFF;
    log_hit(what);
    return false;
}

static void test_mprotect() {
    begin("mprotect: 4 KiB granularity inside a 16 KiB mapping");
    install_handler();
    int64_t off = 0;
    void* p = nullptr;
    int rc = dalloc(64 * KIB, FW_DMEM_ALIGN, &off);
    if (!rc) rc = dmap(&p, 64 * KIB, FW_PROT_CPU_RW, 0, off, FW_DMEM_ALIGN);
    logf("  64 KiB direct mapping rc=0x%08x at %p", HEX(rc), p);
    if (rc) return;
    char* c = (char*)p;
    for (int i = 0; i < 16; i++) ((volatile char*)c)[i * 4096] = 1;
    int r = sceKernelMprotect(c + 4096, 4096, PROT_READ);
    logf("  sceKernelMprotect(base+4 KiB, 4 KiB, READ) rc=0x%08x", HEX(r));
    probe_write((volatile char*)c + 4096, "the protected 4 KiB (base+4096)");
    probe_write((volatile char*)c + 0, "4 KiB before it, same 16 KiB page (base+0)");
    probe_write((volatile char*)c + 8192, "4 KiB after it, same 16 KiB page (base+8192)");
    int r2 = sceKernelMprotect(c + 4096, 4096, PROT_READ | PROT_WRITE);
    logf("  restore RW rc=0x%08x; write now %s", HEX(r2), probe_write((volatile char*)c + 4096, "restored 4 KiB") ? "ok" : "still faults");
    int r3 = mprotect((void*)(c + 4096), 4096, PROT_READ);
    logf("  libc mprotect(base+4 KiB, 4 KiB, READ) rc=%d", r3);
    if (r3 == 0) probe_write((volatile char*)c + 4096, "libc-protected 4 KiB");
    mprotect((void*)(c + 4096), 4096, PROT_READ | PROT_WRITE);
    int r4 = sceKernelMprotect(c + 2 * PAGE, PAGE, PROT_READ);
    logf("  16 KiB-aligned sceKernelMprotect(base+32 KiB, 16 KiB, READ) rc=0x%08x", HEX(r4));
    probe_write((volatile char*)c + 2 * PAGE + 100, "the protected 16 KiB page");
    int r5 = sceKernelMprotect(c + 3 * PAGE + 4096, 8192, PROT_READ);
    logf("  8 KiB unaligned-to-16K sceKernelMprotect(base+52 KiB, 8 KiB, READ) rc=0x%08x", HEX(r5));
    probe_write((volatile char*)c + 3 * PAGE + 4096 + 100, "first protected 4 KiB of the 8 KiB range");
    probe_write((volatile char*)c + 3 * PAGE + 100, "the unprotected 4 KiB before it");
    sceKernelMunmap(p, 64 * KIB);
    sceKernelReleaseDirectMemory(off, 64 * KIB);
}

// ---- driver -------------------------------------------------------------------------------------------------------------------
static volatile int g_done;
static void* runner(void*) {
    logf("probe2 start; riskiest tests last. dmem total %llu MiB, largest free %llu MiB, flexible %llu MiB", MIBS(dm_total()), MIBS(dm_available_largest()), MIBS(flex()));
    test_alias();
    test_many_maps();
    test_stacks();
    test_segv_map();
    test_mprotect();
    snprintf(g_current, sizeof g_current, "ALL DONE");
    logf("PROBE2 DONE");
    g_done = 1;
    return nullptr;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    mkdir("/data", 0777);
    mkdir("/data/fefwps4", 0777);
    g_log = fopen("/data/fefwps4/probe2.log", "ab");
    logf("fefwps4 probe2 starting");
    bool video = screen_init();
    pad_init();
    pthread_attr_t at; pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 1 * MIB);
    pthread_t t;
    int rc = pthread_create(&t, &at, runner, nullptr);
    if (rc) logf("runner thread create FAILED rc=0x%08x", HEX(rc));
    for (;;) {
        if (video) {
            screen_clear(rgb(14, 16, 28));
            char head[200];
            uint64_t el = (sceKernelGetProcessTime() - g_test_start) / 1000000;
            snprintf(head, sizeof head, "probe2: %s%s (%llus in this test)", g_done ? "" : "running ", g_current, (unsigned long long)el);
            screen_text(30, 20, head, g_done ? rgb(120, 255, 140) : rgb(255, 210, 90), 2);
            pthread_mutex_lock(&g_lock);
            int n = g_ring_n < 28 ? g_ring_n : 28;
            for (int i = 0; i < n; i++) {
                const char* l = g_ring[(g_ring_n - n + i) % 28];
                screen_text(30, 70 + i * 34, l, rgb(225, 228, 240), 2);
            }
            pthread_mutex_unlock(&g_lock);
            screen_flip();
        } else sceKernelUsleep(100000);
    }
}
