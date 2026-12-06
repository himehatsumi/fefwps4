// threads: many big-stack threads, one huge-stack thread, per-core affinity, default priority.
#include "common.h"
#include "log.h"
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <vector>
#include <orbis/libkernel.h>

typedef int (*SetAffFn)(pthread_t, uint64_t);
typedef int (*GetAffFn)(pthread_t, uint64_t*);
typedef int (*GetPrioFn)(pthread_t, int*);

struct StackArg { size_t stack; volatile int result; };   // result: 1 ok, -1 bad
static volatile int g_touched = 0, g_go = 0;

// "Barrier": every thread reports in, then waits (<= 30 s) for the controller to release them.
static void* stack_thread(void* p) {
    StackArg* a = (StackArg*)p;
    char local;
    void* base = nullptr; size_t sz = 0;
    pthread_attr_t at;
    scePthreadAttrInit(&at);
    int rc = scePthreadAttrGet(scePthreadSelf(), &at);
    if (rc == 0) rc = scePthreadAttrGetstack(&at, &base, &sz);
    volatile char* lo; volatile char* hi;
    if (rc == 0 && base && sz) { lo = (volatile char*)base; hi = (volatile char*)base + sz - 1; }
    else { lo = &local - (a->stack - 256 * KIB); hi = &local; }
    char keep = *lo; *lo = keep;          // touch bottom (read-modify-write, harmless)
    keep = *hi; *hi = keep;               // touch top
    volatile char* mid = lo + (hi - lo) / 2;   // far below any live frame: safe to scribble
    *mid = 0x5A;
    a->result = (*mid == 0x5A) ? 1 : -1;
    __atomic_fetch_add(&g_touched, 1, __ATOMIC_SEQ_CST);
    for (int i = 0; i < 30000 && !__atomic_load_n(&g_go, __ATOMIC_SEQ_CST); i++) sceKernelUsleep(1000);
    return nullptr;
}

static void mem_state(const char* when) {
    logf("  memory %s: flexible=%s direct(largest free)=%s", when, SZ(flex_available()), SZ(dm_available_largest()));
}

static void stack_test(int nthreads, size_t stack) {
    logf("stack test: %d thread(s) with %s stacks", nthreads, SZ(stack));
    mem_state("before");
    g_touched = 0; g_go = 0;
    std::vector<pthread_t> th; std::vector<StackArg*> args;
    int created = 0, failed = 0;
    for (int i = 0; i < nthreads; i++) {
        pthread_attr_t at; pthread_attr_init(&at);
        int rs = pthread_attr_setstacksize(&at, stack);
        StackArg* a = new StackArg{stack, 0};
        pthread_t t;
        int rc = pthread_create(&t, &at, stack_thread, a);
        if (rc != 0) { failed++; logf("  thread %d create FAILED rc=0x%08x (setstacksize rc=0x%08x)", i, HEX(rc), HEX(rs)); delete a; if (failed >= 3) break; }
        else { created++; th.push_back(t); args.push_back(a); }
    }
    for (int i = 0; i < 300 && __atomic_load_n(&g_touched, __ATOMIC_SEQ_CST) < created; i++) sceKernelUsleep(100000);
    int good = 0;
    for (StackArg* a : args) if (a->result == 1) good++;
    logf("  created=%d failed=%d touched=%d verified=%d", created, failed, __atomic_load_n(&g_touched, __ATOMIC_SEQ_CST), good);
    mem_state("during");
    __atomic_store_n(&g_go, 1, __ATOMIC_SEQ_CST);
    for (pthread_t t : th) pthread_join(t, nullptr);
    for (StackArg* a : args) delete a;
    mem_state("after");
}

struct AffArg { int core; int set_rc, get_rc; uint64_t got_mask; int cpu_before, cpu_after; };

static void* aff_thread(void* p) {
    AffArg* a = (AffArg*)p;
    a->set_rc = ((SetAffFn)&scePthreadSetaffinity)(pthread_self(), 1ull << a->core);
    a->got_mask = 0;
    a->get_rc = ((GetAffFn)&scePthreadGetaffinity)(pthread_self(), &a->got_mask);
    a->cpu_before = sceKernelGetCurrentCpu();
    uint64_t t0 = sceKernelGetProcessTime();
    while (sceKernelGetProcessTime() - t0 < 20000) { }   // spin 20 ms so the scheduler has to honour the mask
    a->cpu_after = sceKernelGetCurrentCpu();
    return nullptr;
}

void test_threads() {
    stack_test(40, 64 * MIB);
    stack_test(1, 128 * MIB);

    logf("affinity test (scePthreadSetaffinity on self, one thread per core 0..7)");
    for (int c = 0; c < 8; c++) {
        AffArg a{c, 0, 0, 0, -1, -1};
        pthread_t t;
        int rc = pthread_create(&t, nullptr, aff_thread, &a);
        if (rc != 0) { logf("  core %d: thread create FAILED rc=0x%08x", c, HEX(rc)); continue; }
        pthread_join(t, nullptr);
        logf("  core %d: set rc=0x%08x get rc=0x%08x mask=0x%llx cpu before/after spin=%d/%d %s", c, HEX(a.set_rc), HEX(a.get_rc),
             (unsigned long long)a.got_mask, a.cpu_before, a.cpu_after, a.set_rc == 0 ? (a.cpu_after == c ? "PINNED" : "set ok, cpu differs") : "FAILED");
    }

    int policy = -1; sched_param sp; memset(&sp, 0, sizeof sp);
    int rc = pthread_getschedparam(pthread_self(), &policy, &sp);
    logf("pthread_getschedparam(self) rc=0x%08x policy=%d priority=%d", HEX(rc), policy, sp.sched_priority);
    int prio = -1;
    rc = ((GetPrioFn)&scePthreadGetprio)(pthread_self(), &prio);
    logf("scePthreadGetprio(self) rc=0x%08x prio=%d", HEX(rc), prio);
}
