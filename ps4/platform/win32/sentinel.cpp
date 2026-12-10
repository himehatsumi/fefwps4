// Hang sentinel: a thread that needs no lock and no allocation, for the case where the runtime's own diagnostics are stuck too.
//
// First console run past the thread limit: black screen, fefw.log stopped growing at 10 s, and the watchdog never answered a
// dump_threads request, so its thread (and the async logger) were blocked as well, most likely on a lock (malloc, the VM tracker).
// The sentinel watches the size of fefw.log. When it has not changed for kStallSeconds, at 35 s and 70 s after start, or when
// /data/fefwps4/sentinel_dump exists,
// it sends SIGUSR1 to every thread started through pthread_create (wrapped at link time: --wrap=pthread_create) and to the main
// thread. Each thread's handler writes its rip, rsp and the code addresses found on its stack (each page tested for readability first) (as offsets from __text_start, to be
// symbolized against fefwps4.elf) to /data/fefwps4/hang.log with a single write(). Nothing here takes a lock or calls malloc.
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#include <atomic>

#include <orbis/libkernel.h>

#include "internal.h"      // nxw::current_tid(): the t<id> of fefw.log lines

extern "C" char __text_start[];
extern "C" int __real_pthread_create(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);

namespace {

constexpr int kSigUsr1 = 30;                                  // FreeBSD (the musl header says 10)
constexpr int kSaOnstack = 0x1, kSaSiginfo = 0x40;
constexpr int kUcRip = 28, kUcRsp = 31, kUcRbp = 17, kUcRbx = 16;    // see vm_fault.cpp
constexpr int kMaxThreads = 1024;
constexpr int kScanQwords = 1024;                              // 8 KiB of stack above rsp
constexpr int kMaxFrames = 96;
constexpr uint64_t kStallSeconds = 20, kRedumpSeconds = 120;
constexpr const char* kLog = "/data/fefwps4/fefw.log";
constexpr const char* kOut = "/data/fefwps4/hang.log";
constexpr const char* kRequest = "/data/fefwps4/sentinel_dump";

struct Slot {
    std::atomic<int> state{0};        // 0 free, 1 claimed, 2 live, 3 exited
    pthread_t th{};
    void* (*fn)(void*) = nullptr;
    void* arg = nullptr;
};
Slot g_slots[kMaxThreads];
std::atomic<int> g_nslots{0};
pthread_t g_main{};
bool g_main_set = false;
pthread_key_t g_exit_key;
std::atomic<bool> g_key_ok{false};
int g_out = -1;
int g_pipe[2] = {-1, -1};      // readability test: write() from an unreadable address fails with EFAULT instead of faulting

bool readable(const void* p) {
    if (g_pipe[0] < 0) return false;
    if (write(g_pipe[1], p, 1) != 1) return false;
    char c;
    ssize_t r = read(g_pipe[0], &c, 1);
    (void)r;
    return true;
}
std::atomic<int> g_ack{0};
std::atomic<int> g_dumping_slot{-1};

// ---- tiny formatter (async-signal-safe) --------------------------------------------------------------------------------------------
struct Buf {
    char b[4096];
    int n = 0;
    void s(const char* p) { while (*p && n < (int)sizeof b - 1) b[n++] = *p++; }
    void hex(uint64_t v) {
        char t[17];
        int k = 0;
        do { t[k++] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v && k < 16);
        s("0x");
        while (k && n < (int)sizeof b - 1) b[n++] = t[--k];
    }
    void dec(int64_t v) {
        char t[24];
        int k = 0;
        if (v < 0) { s("-"); v = -v; }
        do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < 23);
        while (k && n < (int)sizeof b - 1) b[n++] = t[--k];
    }
    void flush(int fd) {
        if (fd >= 0 && n > 0) { ssize_t r = write(fd, b, n); (void)r; }
        n = 0;
    }
};

void on_usr1(int, siginfo_t*, void* uc) {
    const int slot = g_dumping_slot.load(std::memory_order_acquire);
    const uint64_t* q = static_cast<const uint64_t*>(uc);
    const uint64_t text = (uint64_t)__text_start, text_end = text + (256ull << 20);
    Buf o;
    o.s("thread ");
    if (slot >= 0) { o.s("slot "); o.dec(slot); } else o.s("main");
    o.s(" t"); o.dec((int64_t)nxw::current_tid());          // a thread-local and an atomic add: fine in a handler
    o.s(" pthread "); o.hex((uint64_t)pthread_self());
    if (q) {
        const uint64_t rip = q[kUcRip], rsp = q[kUcRsp];
        o.s(" rip "); o.hex(rip);
        if (rip >= text && rip < text_end) { o.s(" (text+"); o.hex(rip - text); o.s(")"); }
        o.s(" rsp "); o.hex(rsp); o.s(" rbp "); o.hex(q[kUcRbp]); o.s(" rbx "); o.hex(q[kUcRbx]);
        o.s("\n  stack text:");
        if (rsp && !(rsp & 7)) {
            const uint64_t* s = reinterpret_cast<const uint64_t*>(rsp);
            int frames = 0;
            uint64_t checked_page = 0;
            for (int i = 0; i < kScanQwords && frames < kMaxFrames; i++) {
                const uint64_t page = (uint64_t)&s[i] & ~(uint64_t)4095;
                if (page != checked_page) {             // the first crash: the scan ran past the top of the main thread's stack
                    if (!readable((const void*)page)) { o.s(" [end of readable stack]"); break; }
                    checked_page = page;
                }
                const uint64_t v = s[i];
                if (v >= text && v < text_end) { o.s(" +"); o.hex(v - text); frames++; }
            }
        }
    }
    o.s("\n");
    o.flush(g_out);
    g_ack.store(1, std::memory_order_release);
}

void mark_exited(void* p) {
    if (Slot* s = static_cast<Slot*>(p)) s->state.store(3, std::memory_order_release);
}

void* trampoline(void* p) {
    Slot* s = static_cast<Slot*>(p);
    if (g_key_ok.load(std::memory_order_acquire)) pthread_setspecific(g_exit_key, s);   // runs on pthread_exit too
    void* r = s->fn(s->arg);
    mark_exited(s);
    if (g_key_ok.load(std::memory_order_acquire)) pthread_setspecific(g_exit_key, nullptr);
    return r;
}

uint64_t now_s() { return sceKernelGetProcessTime() / 1000000; }

void dump_all(const char* why) {
    Buf o;
    o.s("==== hang dump at "); o.dec((int64_t)now_s()); o.s(" s: "); o.s(why); o.s("; text_start "); o.hex((uint64_t)__text_start); o.s("\n");
    o.flush(g_out);
    auto one = [&](pthread_t th, int slot) {
        g_ack.store(0, std::memory_order_relaxed);
        g_dumping_slot.store(slot, std::memory_order_release);
        const int rc = pthread_kill(th, kSigUsr1);
        if (rc != 0) {
            o.s("thread "); o.dec(slot); o.s(": pthread_kill rc "); o.dec(rc); o.s("\n");
            o.flush(g_out);
            return;
        }
        for (int i = 0; i < 300 && !g_ack.load(std::memory_order_acquire); i++) usleep(1000);
        if (!g_ack.load(std::memory_order_acquire)) {
            o.s("thread "); o.dec(slot); o.s(": no answer in 300 ms (signal blocked, or stuck in the kernel)\n");
            o.flush(g_out);
        }
    };
    if (g_main_set) one(g_main, -1);
    const int n = g_nslots.load(std::memory_order_acquire);
    for (int i = 0; i < n; i++)
        if (g_slots[i].state.load(std::memory_order_acquire) == 2) one(g_slots[i].th, i);
    o.s("==== end of dump\n");
    o.flush(g_out);
    fsync(g_out);
}

void* sentinel_main(void*) {
    int logfd = -1;
    off_t last_size = -1;
    uint64_t last_change = now_s(), last_dump = 0, last_alive = 0;
    static const uint64_t kScheduled[] = {35, 70};               // seconds since the process started
    size_t next_sched = 0;
    for (;;) {
        usleep(1000000);
        const uint64_t t = now_s();
        if (logfd < 0) logfd = open(kLog, O_RDONLY);
        const off_t sz = logfd >= 0 ? lseek(logfd, 0, SEEK_END) : -1;
        if (sz != last_size) { last_size = sz; last_change = t; }
        if (t - last_alive >= 30) {
            Buf o;
            o.s("sentinel alive at "); o.dec((int64_t)t); o.s(" s, fefw.log "); o.dec((int64_t)sz); o.s(" bytes, unchanged for ");
            o.dec((int64_t)(t - last_change)); o.s(" s\n");
            o.flush(g_out);
            last_alive = t;
        }
        const bool requested = access(kRequest, F_OK) == 0;
        if (requested) unlink(kRequest);
        const bool stalled = t - last_change >= kStallSeconds && (last_dump == 0 || t - last_dump >= kRedumpSeconds);
        // Scheduled dumps: a game that is stuck while its audio thread keeps logging never looks stalled (the second console run after
        // the clock fix: black screen, fefw.log growing every 10 s, the guest's audio voices no longer updated).
        const bool scheduled = next_sched < sizeof kScheduled / sizeof kScheduled[0] && t >= kScheduled[next_sched];
        if (scheduled) next_sched++;
        if (requested || stalled || scheduled) {
            dump_all(requested ? "requested (sentinel_dump)" : stalled ? "fefw.log unchanged for 20 s" : "scheduled");
            last_dump = t;
        }
    }
    return nullptr;
}

}  // namespace

extern "C" {

int __wrap_pthread_create(pthread_t* th, const pthread_attr_t* attr, void* (*fn)(void*), void* arg) {
    const int i = g_nslots.load(std::memory_order_relaxed) < kMaxThreads ? g_nslots.fetch_add(1, std::memory_order_acq_rel) : kMaxThreads;
    if (i >= kMaxThreads) return __real_pthread_create(th, attr, fn, arg);     // table full: untracked
    Slot& s = g_slots[i];
    s.fn = fn;
    s.arg = arg;
    s.state.store(1, std::memory_order_release);
    const int rc = __real_pthread_create(th, attr, trampoline, &s);
    if (rc != 0) {
        s.state.store(3, std::memory_order_release);
        return rc;
    }
    s.th = *th;
    int expect = 1;
    s.state.compare_exchange_strong(expect, 2, std::memory_order_acq_rel);    // stays 3 if it already finished
    return rc;
}

// Called once from the main thread at boot.
void nxw_sentinel_start(void) {
    static bool started = false;
    if (started) return;
    started = true;
    g_main = pthread_self();
    g_main_set = true;
    if (pthread_key_create(&g_exit_key, mark_exited) == 0) g_key_ok.store(true, std::memory_order_release);
    g_out = open(kOut, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (pipe(g_pipe) != 0) g_pipe[0] = g_pipe[1] = -1;
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.__sa_handler.__sa_sigaction = (void (*)(int, struct __siginfo*, void*))on_usr1;
    sa.sa_flags = kSaSiginfo | kSaOnstack;
    sigemptyset(&sa.sa_mask);
    const int src = sigaction(kSigUsr1, &sa, nullptr);
    Buf o;
    o.s("sentinel: started, sigaction rc "); o.dec(src); o.s(", text_start "); o.hex((uint64_t)__text_start); o.s("\n");
    o.flush(g_out);
    pthread_t th;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 256 * 1024);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    __real_pthread_create(&th, &a, sentinel_main, nullptr);
    pthread_attr_destroy(&a);
}

}  // extern "C"
