// Win32 shim: threads (pthread) and thread-related queries. Priority and affinity are recorded only (the PS4 scheduler settings are
// Phase 3: they depend on which cores the title may use); suspension of running threads is a stub (stubs.cpp).
#include <errno.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <orbis/libkernel.h>

#include <map>
#include <mutex>

#include "internal.h"
#include "nxrt/log.h"
#include "vm_api.h"

namespace nxw {
namespace {

std::atomic<DWORD> g_next_tid{1000};
std::mutex g_reg_mu;
std::map<DWORD, struct Thread*> g_registry;      // live threads by id (OpenThread)

struct Thread : Obj {
    pthread_t th{};
    DWORD tid = 0;
    LPTHREAD_START_ROUTINE fn = nullptr;
    LPVOID arg = nullptr;
    bool done = false;
    DWORD exit_code = STILL_ACTIVE;
    int suspend_count = 0;           // CREATE_SUSPENDED start gate
    int priority = THREAD_PRIORITY_NORMAL;
    DWORD_PTR affinity = 0xFF;
    bool joinable = false;
    Thread() : Obj(Kind::Thread) {}
    bool try_acquire(DWORD) override { return done; }
};

thread_local Thread* t_self = nullptr;
thread_local DWORD t_tid = 0;

void finish_thread(Thread* t, DWORD code) {
    {
        std::lock_guard<std::mutex> lk(g_reg_mu);
        g_registry.erase(t->tid);
    }
    pthread_mutex_lock(&t->mu);
    t->exit_code = code;
    t->done = true;
    pthread_cond_broadcast(&t->cv);
    pthread_mutex_unlock(&t->mu);
}

void* thread_main(void* p) {
    Thread* t = static_cast<Thread*>(p);
    nxw_thread_prepare();              // an alternate signal stack, so a fault on this lazily backed stack can be handled
    t_self = t;
    t_tid = t->tid;
    pthread_mutex_lock(&t->mu);
    while (t->suspend_count > 0) pthread_cond_wait(&t->cv, &t->mu);     // CREATE_SUSPENDED: wait for ResumeThread
    pthread_mutex_unlock(&t->mu);
    const DWORD code = t->fn(t->arg);
    finish_thread(t, code);
    // The stack (VirtualAlloc'd in CreateThread) is NOT freed: this thread is still running on it here and again in ExitThread/pthread
    // teardown, and the Thread object (detached) has no later point that is known to be after the last use. Reserved address space is
    // cheap; the backed blocks are what count, and nxw_vm_stats() reports the number of leaked stacks.
    nxw_stack_leaked();
    release(t);                                                          // the thread's own reference
    return nullptr;
}

// The Thread object of the calling thread (made on first use for threads CreateThread did not start, e.g. the main thread).
Thread* self_thread() {
    if (!t_self) {
        Thread* t = new Thread;
        t->th = pthread_self();
        t->tid = current_tid();
        t_self = t;                    // reference owned by the thread-local; never released (lives as long as the thread)
        std::lock_guard<std::mutex> lk(g_reg_mu);
        g_registry[t->tid] = t;
    }
    return t_self;
}

Thread* thread_from(HANDLE h) {
    if (h == (HANDLE)(intptr_t)-2) return self_thread();
    return static_cast<Thread*>(from_handle(h, Kind::Thread));
}

}  // namespace

DWORD current_tid() {
    if (!t_tid) t_tid = g_next_tid.fetch_add(1);
    return t_tid;
}

}  // namespace nxw

using namespace nxw;

extern "C" {

DWORD GetCurrentThreadId(void) { return current_tid(); }
HANDLE GetCurrentThread(void) { return (HANDLE)(intptr_t)-2; }
DWORD GetThreadId(HANDLE h) {
    Thread* t = thread_from(h);
    return t ? t->tid : 0;
}

HANDLE CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T stack, LPTHREAD_START_ROUTINE fn, LPVOID arg, DWORD flags, LPDWORD tid_out) {
    Thread* t = new Thread;
    t->fn = fn;
    t->arg = arg;
    t->tid = g_next_tid.fetch_add(1);
    t->suspend_count = (flags & CREATE_SUSPENDED) ? 1 : 0;
    t->refs.store(2);                  // the returned handle + the thread itself
    {
        std::lock_guard<std::mutex> lk(g_reg_mu);
        g_registry[t->tid] = t;
    }
    // The stack comes from the VM tracker, lazily backed (the 64 MiB host stacks upstream asks for would not fit in flexible memory):
    // the requested size (reservation or not; 1 MiB when 0) above a 16 KiB no-access guard block.
    const size_t want = stack ? stack : (size_t)1 << 20;
    void* stk = nxw_stack_alloc(want);
    int rc = stk ? 0 : ENOMEM;
    if (stk) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        rc = pthread_attr_setstack(&attr, stk, (want < 65536 ? 65536 : (want + 16383) & ~(size_t)16383));
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);    // lifetime is the Thread object's, not a join
        if (rc == 0) rc = pthread_create(&t->th, &attr, thread_main, t);
        for (int retry = 0; rc == EAGAIN && retry < 3; retry++) {       // EAGAIN can be a passing shortage: try again briefly
            usleep(10000);
            rc = pthread_create(&t->th, &attr, thread_main, t);
        }
        pthread_attr_destroy(&attr);
        if (rc != 0) nxw_stack_free(stk);                                // no thread ever ran on it
    }
    if (rc != 0) {
        // What ran out: flexible memory (libkernel allocates per-thread data there), the process's map entries, or a thread limit.
        size_t flex = 0;
        const int frc = ((int (*)(size_t*))&sceKernelAvailableFlexibleMemorySize)(&flex);    // the OpenOrbis prototype lacks the '*'
        void* probe = mmap(nullptr, 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        const int perr = probe == MAP_FAILED ? errno : 0;
        if (probe != MAP_FAILED) munmap(probe, 65536);
        size_t live = 0;
        {
            std::lock_guard<std::mutex> lk(g_reg_mu);
            live = g_registry.size();
        }
        NXLOG_E("thread", "pthread_create failed: rc %d (%s), stack %zu KiB at %p; flexible memory free %zu KiB (rc 0x%x); 64 KiB anonymous "
                "mmap %s (errno %d); %zu threads registered",
                rc, strerror(rc), want >> 10, stk, flex >> 10, (unsigned)frc, perr ? "FAILED" : "ok", perr, live);
        {
            std::lock_guard<std::mutex> lk(g_reg_mu);
            g_registry.erase(t->tid);
        }
        SetLastError(errno_to_win(rc));
        delete t;
        return nullptr;
    }
    if (tid_out) *tid_out = t->tid;
    return to_handle(t);
}

DWORD ResumeThread(HANDLE h) {
    Thread* t = thread_from(h);
    if (!t) return (DWORD)-1;
    pthread_mutex_lock(&t->mu);
    const int prev = t->suspend_count;
    if (prev > 0) {
        t->suspend_count--;
        pthread_cond_broadcast(&t->cv);
    }
    pthread_mutex_unlock(&t->mu);
    return (DWORD)prev;
}

void ExitThread(DWORD code) {
    Thread* t = self_thread();
    finish_thread(t, code);
    pthread_exit(nullptr);
}
BOOL GetExitCodeThread(HANDLE h, LPDWORD code) {
    Thread* t = thread_from(h);
    if (!t) return FALSE;
    pthread_mutex_lock(&t->mu);
    if (code) *code = t->exit_code;
    pthread_mutex_unlock(&t->mu);
    return TRUE;
}
HANDLE OpenThread(DWORD, BOOL, DWORD tid) {
    std::lock_guard<std::mutex> lk(g_reg_mu);
    auto it = g_registry.find(tid);
    if (it == g_registry.end()) { SetLastError(ERROR_INVALID_PARAMETER); return nullptr; }
    add_ref(it->second);
    return to_handle(it->second);
}
BOOL DuplicateHandle(HANDLE, HANDLE src, HANDLE, LPHANDLE dst, DWORD, BOOL, DWORD) {
    if (src == GetCurrentThread()) {
        Thread* t = self_thread();
        add_ref(t);
        if (dst) *dst = to_handle(t);
        return TRUE;
    }
    Obj* o = static_cast<Obj*>(src);
    if (!o || (uintptr_t)src < 0x10000 || o->magic != 0x4e585748) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    add_ref(o);
    if (dst) *dst = src;
    return TRUE;
}

// priority / affinity bookkeeping
BOOL SetThreadPriority(HANDLE h, int p) {
    Thread* t = thread_from(h);
    if (!t) return FALSE;
    t->priority = p;
    return TRUE;
}
int GetThreadPriority(HANDLE h) {
    Thread* t = thread_from(h);
    return t ? t->priority : THREAD_PRIORITY_ERROR_RETURN;
}
BOOL SetThreadPriorityBoost(HANDLE, BOOL) { return TRUE; }
BOOL SetThreadInformation(HANDLE, THREAD_INFORMATION_CLASS, LPVOID, DWORD) { return TRUE; }
DWORD_PTR SetThreadAffinityMask(HANDLE h, DWORD_PTR mask) {
    Thread* t = thread_from(h);
    if (!t) return 0;
    const DWORD_PTR prev = t->affinity;
    t->affinity = mask;
    return prev;
}
BOOL GetThreadIdealProcessorEx(HANDLE, PPROCESSOR_NUMBER n) {
    if (n) { n->Group = 0; n->Number = 0; n->Reserved = 0; }
    return TRUE;
}
BOOL SetThreadIdealProcessorEx(HANDLE, PPROCESSOR_NUMBER, PPROCESSOR_NUMBER old) {
    if (old) { old->Group = 0; old->Number = 0; old->Reserved = 0; }
    return TRUE;
}
DWORD SetThreadIdealProcessor(HANDLE, DWORD) { return 0; }
BOOL SetThreadStackGuarantee(PULONG) { return TRUE; }
HRESULT SetThreadDescription(HANDLE h, PCWSTR name) {
    Thread* t = thread_from(h);
    if (!t) return E_FAIL;
    pthread_setname_np(t->th, to_utf8(name).c_str());
    return S_OK;
}
HRESULT GetThreadDescription(HANDLE, PWSTR* name) {
    if (name) *name = nullptr;
    return E_NOTIMPL;
}

// CPU times
static void ns_to_ft(uint64_t ns, LPFILETIME ft) {
    const uint64_t t = ns / 100;
    ft->dwLowDateTime = (DWORD)t;
    ft->dwHighDateTime = (DWORD)(t >> 32);
}
BOOL GetThreadTimes(HANDLE, LPFILETIME c, LPFILETIME e, LPFILETIME k, LPFILETIME u) {
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    if (c) ns_to_ft(0, c);
    if (e) ns_to_ft(0, e);
    if (k) ns_to_ft(0, k);
    if (u) ns_to_ft((uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec, u);
    return TRUE;
}
BOOL GetProcessTimes(HANDLE, LPFILETIME c, LPFILETIME e, LPFILETIME k, LPFILETIME u) {
    timespec ts{};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    if (c) ns_to_ft(0, c);
    if (e) ns_to_ft(0, e);
    if (k) ns_to_ft(0, k);
    if (u) ns_to_ft((uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec, u);
    return TRUE;
}
BOOL QueryThreadCycleTime(HANDLE, PULONG64 cycles) {
    if (cycles) *cycles = __builtin_ia32_rdtsc();      // TSC ticks stand in for cycles
    return TRUE;
}

}  // extern "C"

// thread_local destructors. libc++abi's __cxa_thread_atexit calls this; the OpenOrbis libc does not provide it. Each thread keeps
// its own list; a pthread key destructor runs it in reverse order of registration when the thread exits. The dso handle is
// ignored: nothing here is ever unloaded.
namespace {
struct TlsDtor {
    void (*fn)(void*);
    void* obj;
    TlsDtor* next;
};
pthread_key_t g_tls_dtor_key;
pthread_once_t g_tls_dtor_once = PTHREAD_ONCE_INIT;

void run_tls_dtors(void* head) {
    // a destructor may register another thread_local: keep draining the list the key now holds
    for (auto* d = static_cast<TlsDtor*>(head); d;) {
        pthread_setspecific(g_tls_dtor_key, nullptr);
        while (d) {
            TlsDtor* next = d->next;
            d->fn(d->obj);
            delete d;
            d = next;
        }
        d = static_cast<TlsDtor*>(pthread_getspecific(g_tls_dtor_key));
    }
}
void make_tls_dtor_key() { pthread_key_create(&g_tls_dtor_key, run_tls_dtors); }
}  // namespace

extern "C" int __cxa_thread_atexit_impl(void (*fn)(void*), void* obj, void* /*dso*/) {
    pthread_once(&g_tls_dtor_once, make_tls_dtor_key);
    auto* head = static_cast<TlsDtor*>(pthread_getspecific(g_tls_dtor_key));
    pthread_setspecific(g_tls_dtor_key, new TlsDtor{fn, obj, head});
    return 0;
}
