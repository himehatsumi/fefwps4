// Win32 shim: synchronisation. SRWLOCK, CONDITION_VARIABLE and WaitOnAddress share a hashed parking lot (pthread mutex + cond per
// bucket) so that a zero-initialised 8-byte word is a complete lock, as on Windows. Kernel objects (events, mutexes, semaphores,
// waitable timers, threads) are nxw::Obj with their own mutex/cond; WaitForSingleObject drives try_acquire().
#include <errno.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>

#include "internal.h"

namespace nxw {

// ---- parking lot -----------------------------------------------------------------------------------------------------------------
namespace {
struct Bucket {
    pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
};
constexpr int kBuckets = 64;
Bucket g_buckets[kBuckets];
Bucket& bucket_of(const volatile void* a) { return g_buckets[(((uintptr_t)a) >> 3) % kBuckets]; }
}  // namespace

// Returns false on timeout. `still_waiting` is evaluated with the bucket locked, so a wake that follows the state change cannot be lost.
bool park(const volatile void* addr, bool (*still_waiting)(const volatile void*, uint64_t), uint64_t arg, DWORD ms) {
    Bucket& b = bucket_of(addr);
    pthread_mutex_lock(&b.mu);
    bool ok = true;
    if (still_waiting(addr, arg)) {
        if (ms == INFINITE) {
            pthread_cond_wait(&b.cv, &b.mu);
        } else {
            timespec ts;
            abs_deadline(&ts, ms);
            ok = pthread_cond_timedwait(&b.cv, &b.mu, &ts) != ETIMEDOUT;
        }
    }
    pthread_mutex_unlock(&b.mu);
    return ok;
}

void unpark(const volatile void* addr, bool) {
    Bucket& b = bucket_of(addr);
    pthread_mutex_lock(&b.mu);
    pthread_cond_broadcast(&b.cv);      // buckets are shared between addresses: wake all, waiters re-check
    pthread_mutex_unlock(&b.mu);
}

// ---- SRW lock: state word = bit0 writer | bits1..30 readers*2 | bit62 waiters --------------------------------------------------------
namespace {
constexpr uint64_t kW = 1, kRUnit = 2, kRMask = 0x7FFFFFFEull, kWaiters = 1ull << 62;
std::atomic<uint64_t>& st(PSRWLOCK l) { return *reinterpret_cast<std::atomic<uint64_t>*>(&l->Ptr); }
bool excl_blocked(const volatile void* a, uint64_t) {
    return (reinterpret_cast<const volatile std::atomic<uint64_t>*>(a)->load() & (kW | kRMask)) != 0;
}
bool shared_blocked(const volatile void* a, uint64_t) { return (reinterpret_cast<const volatile std::atomic<uint64_t>*>(a)->load() & kW) != 0; }
void wake_if_waiters(PSRWLOCK l, uint64_t old) {
    if (old & kWaiters) {
        st(l).fetch_and(~kWaiters);
        unpark(l, true);
    }
}
}  // namespace

}  // namespace nxw

using namespace nxw;

extern "C" {

void InitializeSRWLock(PSRWLOCK l) { l->Ptr = nullptr; }

void AcquireSRWLockExclusive(PSRWLOCK l) {
    auto& s = st(l);
    for (;;) {
        uint64_t v = s.load();
        if ((v & (kW | kRMask)) == 0) {
            if (s.compare_exchange_weak(v, v | kW)) return;
            continue;
        }
        if (!(v & kWaiters) && !s.compare_exchange_weak(v, v | kWaiters)) continue;
        park(l, excl_blocked, 0, INFINITE);
    }
}
BOOLEAN TryAcquireSRWLockExclusive(PSRWLOCK l) {
    uint64_t v = st(l).load();
    while ((v & (kW | kRMask)) == 0) {
        if (st(l).compare_exchange_weak(v, v | kW)) return TRUE;
    }
    return FALSE;
}
void ReleaseSRWLockExclusive(PSRWLOCK l) { wake_if_waiters(l, st(l).fetch_and(~kW)); }

void AcquireSRWLockShared(PSRWLOCK l) {
    auto& s = st(l);
    for (;;) {
        uint64_t v = s.load();
        if (!(v & kW)) {
            if (s.compare_exchange_weak(v, v + kRUnit)) return;
            continue;
        }
        if (!(v & kWaiters) && !s.compare_exchange_weak(v, v | kWaiters)) continue;
        park(l, shared_blocked, 0, INFINITE);
    }
}
BOOLEAN TryAcquireSRWLockShared(PSRWLOCK l) {
    uint64_t v = st(l).load();
    while (!(v & kW)) {
        if (st(l).compare_exchange_weak(v, v + kRUnit)) return TRUE;
    }
    return FALSE;
}
void ReleaseSRWLockShared(PSRWLOCK l) {
    const uint64_t old = st(l).fetch_sub(kRUnit);
    if ((old & kRMask) == kRUnit) wake_if_waiters(l, old);     // the last reader out wakes a waiting writer
}

// ---- condition variable: low 32 bits a wake sequence, high 32 the number of sleepers ----------------------------------------------------
namespace {
std::atomic<uint64_t>& cvs(PCONDITION_VARIABLE c) { return *reinterpret_cast<std::atomic<uint64_t>*>(&c->Ptr); }
bool seq_unchanged(const volatile void* a, uint64_t seq) {
    return (uint32_t)reinterpret_cast<const volatile std::atomic<uint64_t>*>(a)->load() == (uint32_t)seq;
}
}  // namespace

void InitializeConditionVariable(PCONDITION_VARIABLE c) { c->Ptr = nullptr; }

BOOL SleepConditionVariableSRW(PCONDITION_VARIABLE c, PSRWLOCK l, DWORD ms, ULONG flags) {
    const uint64_t seq = (uint32_t)cvs(c).fetch_add(1ull << 32);      // register as a sleeper, read the sequence
    const bool shared = (flags & CONDITION_VARIABLE_LOCKMODE_SHARED) != 0;
    if (shared) ReleaseSRWLockShared(l); else ReleaseSRWLockExclusive(l);
    const bool woken = park(c, seq_unchanged, seq, ms);
    cvs(c).fetch_sub(1ull << 32);
    if (shared) AcquireSRWLockShared(l); else AcquireSRWLockExclusive(l);
    if (!woken) SetLastError(ERROR_TIMEOUT);
    return woken;
}
void WakeConditionVariable(PCONDITION_VARIABLE c) {
    if ((cvs(c).load() >> 32) == 0) return;
    cvs(c).fetch_add(1);                // changes the sequence: sleepers wake (all of them; spurious wakeups are allowed)
    unpark(c, true);
}
void WakeAllConditionVariable(PCONDITION_VARIABLE c) { WakeConditionVariable(c); }

// ---- critical sections (recursive pthread mutex stored in the structure) ---------------------------------------------------------------
static_assert(sizeof(pthread_mutex_t) <= sizeof(CRITICAL_SECTION), "pthread_mutex_t must fit in CRITICAL_SECTION");
static pthread_mutex_t* cs_mutex(LPCRITICAL_SECTION cs) { return reinterpret_cast<pthread_mutex_t*>(cs); }

void InitializeCriticalSection(LPCRITICAL_SECTION cs) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(cs_mutex(cs), &a);
    pthread_mutexattr_destroy(&a);
}
BOOL InitializeCriticalSectionAndSpinCount(LPCRITICAL_SECTION cs, DWORD) { InitializeCriticalSection(cs); return TRUE; }
void DeleteCriticalSection(LPCRITICAL_SECTION cs) { pthread_mutex_destroy(cs_mutex(cs)); }
void EnterCriticalSection(LPCRITICAL_SECTION cs) { pthread_mutex_lock(cs_mutex(cs)); }
BOOL TryEnterCriticalSection(LPCRITICAL_SECTION cs) { return pthread_mutex_trylock(cs_mutex(cs)) == 0; }
void LeaveCriticalSection(LPCRITICAL_SECTION cs) { pthread_mutex_unlock(cs_mutex(cs)); }
BOOL SleepConditionVariableCS(PCONDITION_VARIABLE c, PCRITICAL_SECTION cs, DWORD ms) {
    const uint64_t seq = (uint32_t)cvs(c).fetch_add(1ull << 32);
    pthread_mutex_unlock(cs_mutex(cs));
    const bool woken = park(c, seq_unchanged, seq, ms);
    cvs(c).fetch_sub(1ull << 32);
    pthread_mutex_lock(cs_mutex(cs));
    if (!woken) SetLastError(ERROR_TIMEOUT);
    return woken;
}

// ---- WaitOnAddress -------------------------------------------------------------------------------------------------------------------
namespace {
struct WaitArg { const void* undesired; size_t size; };
bool still_equal(const volatile void* a, uint64_t arg) {
    const WaitArg* w = reinterpret_cast<const WaitArg*>(arg);
    return memcmp(const_cast<const void*>(a), w->undesired, w->size) == 0;
}
}  // namespace

BOOL WaitOnAddress(volatile VOID* addr, PVOID undesired, SIZE_T size, DWORD ms) {
    WaitArg w{undesired, size};
    const uint64_t start = now_ns();
    for (;;) {
        if (!still_equal(addr, (uint64_t)&w)) return TRUE;
        DWORD left = ms;
        if (ms != INFINITE) {
            const uint64_t el = (now_ns() - start) / 1000000ull;
            if (el >= ms) { SetLastError(ERROR_TIMEOUT); return FALSE; }
            left = ms - (DWORD)el;
        }
        if (!park(addr, still_equal, (uint64_t)&w, left)) { SetLastError(ERROR_TIMEOUT); return FALSE; }
        return TRUE;     // woken (or spuriously): the caller re-checks the value, as with Windows
    }
}
void WakeByAddressSingle(PVOID addr) { unpark(addr, false); }
void WakeByAddressAll(PVOID addr) { unpark(addr, true); }

// ---- Sleep / yield -----------------------------------------------------------------------------------------------------------------------
void Sleep(DWORD ms) {
    if (ms == 0) { sched_yield(); return; }
    timespec ts{(time_t)(ms / 1000), (long)(ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {}
}
DWORD SleepEx(DWORD ms, BOOL) { Sleep(ms); return 0; }
BOOL SwitchToThread(void) { return sched_yield() == 0; }

}  // extern "C"

// ---- kernel objects: events, mutexes, semaphores, waitable timers --------------------------------------------------------------------------
namespace nxw {

DWORD wait_obj(Obj* o, DWORD ms) {
    const DWORD tid = current_tid();
    const uint64_t t0 = now_ns();
    pthread_mutex_lock(&o->mu);
    for (;;) {
        if (o->try_acquire(tid)) { pthread_mutex_unlock(&o->mu); return WAIT_OBJECT_0; }
        uint64_t left_ns = ~0ull;                    // time left of the caller's timeout
        if (ms != INFINITE) {
            const uint64_t el = now_ns() - t0, tot = (uint64_t)ms * 1000000ull;
            if (el >= tot) { pthread_mutex_unlock(&o->mu); return WAIT_TIMEOUT; }
            left_ns = tot - el;
        }
        const uint64_t dl = o->wake_deadline_ns();   // a timer's due time
        if (dl) {
            const uint64_t now = now_ns();
            const uint64_t until = dl > now ? dl - now : 0;
            if (until < left_ns) left_ns = until;
        }
        if (left_ns == ~0ull) {
            pthread_cond_wait(&o->cv, &o->mu);
        } else {
            timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            const uint64_t ns = (uint64_t)ts.tv_nsec + left_ns % 1000000000ull;
            ts.tv_sec += (time_t)(left_ns / 1000000000ull) + (time_t)(ns / 1000000000ull);
            ts.tv_nsec = (long)(ns % 1000000000ull);
            pthread_cond_timedwait(&o->cv, &o->mu, &ts);
        }
    }
}

namespace {
struct Event : Obj {
    bool manual, signaled;
    Event(bool m, bool s) : Obj(Kind::Event), manual(m), signaled(s) {}
    bool try_acquire(DWORD) override {
        if (!signaled) return false;
        if (!manual) signaled = false;
        return true;
    }
};
struct Mutex : Obj {
    DWORD owner = 0;
    int count = 0;
    Mutex() : Obj(Kind::Mutex) {}
    bool try_acquire(DWORD tid) override {
        if (owner && owner != tid) return false;
        owner = tid;
        count++;
        return true;
    }
};
struct Semaphore : Obj {
    LONG count, max;
    Semaphore(LONG c, LONG m) : Obj(Kind::Semaphore), count(c), max(m) {}
    bool try_acquire(DWORD) override {
        if (count <= 0) return false;
        count--;
        return true;
    }
};
struct Timer : Obj {
    bool manual;
    bool armed = false, fired = false;
    uint64_t due_ns = 0;      // CLOCK_MONOTONIC
    uint64_t period_ns = 0;
    explicit Timer(bool m) : Obj(Kind::Timer), manual(m) {}
    bool try_acquire(DWORD) override {
        if (armed && now_ns() >= due_ns) {
            armed = false;
            fired = true;
            if (period_ns) {
                const uint64_t now = now_ns();
                while (due_ns <= now) due_ns += period_ns;
                armed = true;
            }
        }
        if (!fired) return false;
        if (!manual) fired = false;
        return true;
    }
    uint64_t wake_deadline_ns() override { return armed ? due_ns : 0; }
};

HANDLE finish(Obj* o) { return to_handle(o); }
}  // namespace
}  // namespace nxw

extern "C" {

HANDLE CreateEventA(LPSECURITY_ATTRIBUTES, BOOL manual, BOOL initial, LPCSTR) { return finish(new Event(manual, initial)); }
HANDLE CreateEventW(LPSECURITY_ATTRIBUTES, BOOL manual, BOOL initial, LPCWSTR) { return finish(new Event(manual, initial)); }
HANDLE CreateEventExW(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD flags, DWORD) {
    return finish(new Event((flags & CREATE_EVENT_MANUAL_RESET) != 0, (flags & CREATE_EVENT_INITIAL_SET) != 0));
}
BOOL SetEvent(HANDLE h) {
    auto* e = static_cast<Event*>(from_handle(h, Kind::Event));
    if (!e) return FALSE;
    pthread_mutex_lock(&e->mu);
    e->signaled = true;
    pthread_cond_broadcast(&e->cv);
    pthread_mutex_unlock(&e->mu);
    return TRUE;
}
BOOL ResetEvent(HANDLE h) {
    auto* e = static_cast<Event*>(from_handle(h, Kind::Event));
    if (!e) return FALSE;
    pthread_mutex_lock(&e->mu);
    e->signaled = false;
    pthread_mutex_unlock(&e->mu);
    return TRUE;
}

HANDLE CreateMutexA(LPSECURITY_ATTRIBUTES, BOOL owned, LPCSTR) {
    auto* m = new Mutex;
    if (owned) m->try_acquire(current_tid());
    return finish(m);
}
HANDLE CreateMutexW(LPSECURITY_ATTRIBUTES sa, BOOL owned, LPCWSTR) { return CreateMutexA(sa, owned, nullptr); }
BOOL ReleaseMutex(HANDLE h) {
    auto* m = static_cast<Mutex*>(from_handle(h, Kind::Mutex));
    if (!m) return FALSE;
    pthread_mutex_lock(&m->mu);
    const bool mine = m->owner == current_tid();
    if (mine && --m->count == 0) {
        m->owner = 0;
        pthread_cond_broadcast(&m->cv);
    }
    pthread_mutex_unlock(&m->mu);
    if (!mine) SetLastError(288);    // ERROR_NOT_OWNER
    return mine;
}

HANDLE CreateSemaphoreA(LPSECURITY_ATTRIBUTES, LONG initial, LONG max, LPCSTR) { return finish(new Semaphore(initial, max)); }
HANDLE CreateSemaphoreW(LPSECURITY_ATTRIBUTES, LONG initial, LONG max, LPCWSTR) { return finish(new Semaphore(initial, max)); }
BOOL ReleaseSemaphore(HANDLE h, LONG n, LPLONG prev) {
    auto* s = static_cast<Semaphore*>(from_handle(h, Kind::Semaphore));
    if (!s) return FALSE;
    pthread_mutex_lock(&s->mu);
    if (prev) *prev = s->count;
    const bool ok = s->count + n <= s->max;
    if (ok) {
        s->count += n;
        pthread_cond_broadcast(&s->cv);
    }
    pthread_mutex_unlock(&s->mu);
    if (!ok) SetLastError(298);      // ERROR_TOO_MANY_POSTS
    return ok;
}

HANDLE CreateWaitableTimerExW(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD flags, DWORD) {
    return finish(new Timer((flags & CREATE_WAITABLE_TIMER_MANUAL_RESET) != 0));
}
HANDLE CreateWaitableTimerW(LPSECURITY_ATTRIBUTES, BOOL manual, LPCWSTR) { return finish(new Timer(manual)); }
BOOL SetWaitableTimerEx(HANDLE h, const LARGE_INTEGER* due, LONG period, PTIMERAPCROUTINE, LPVOID, PVOID, ULONG) {
    auto* t = static_cast<Timer*>(from_handle(h, Kind::Timer));
    if (!t || !due) return FALSE;
    pthread_mutex_lock(&t->mu);
    uint64_t when;
    if (due->QuadPart < 0) {                      // relative, in 100 ns
        when = now_ns() + (uint64_t)(-due->QuadPart) * 100ull;
    } else {                                      // absolute FILETIME
        timespec rt;
        clock_gettime(CLOCK_REALTIME, &rt);
        const int64_t now_ft = ((int64_t)rt.tv_sec * 10000000ll) + rt.tv_nsec / 100 + 116444736000000000ll;
        const int64_t d = due->QuadPart - now_ft;
        when = now_ns() + (d > 0 ? (uint64_t)d * 100ull : 0);
    }
    t->due_ns = when;
    t->period_ns = period > 0 ? (uint64_t)period * 1000000ull : 0;
    t->armed = true;
    t->fired = false;
    pthread_cond_broadcast(&t->cv);
    pthread_mutex_unlock(&t->mu);
    return TRUE;
}
BOOL SetWaitableTimer(HANDLE h, const LARGE_INTEGER* due, LONG period, PTIMERAPCROUTINE fn, LPVOID arg, BOOL) {
    return SetWaitableTimerEx(h, due, period, fn, arg, nullptr, 0);
}
BOOL CancelWaitableTimer(HANDLE h) {
    auto* t = static_cast<Timer*>(from_handle(h, Kind::Timer));
    if (!t) return FALSE;
    pthread_mutex_lock(&t->mu);
    t->armed = false;
    pthread_mutex_unlock(&t->mu);
    return TRUE;
}

// threads are Obj too (thread.cpp); any kind is accepted here
static Obj* any_waitable(HANDLE h) {
    Obj* o = static_cast<Obj*>(h);
    if (!o || h == INVALID_HANDLE_VALUE || (uintptr_t)h < 0x10000 || o->magic != 0x4e585748 || o->kind == Kind::File || o->kind == Kind::Find) {
        SetLastError(ERROR_INVALID_HANDLE);
        return nullptr;
    }
    return o;
}
DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
    if (h == GetCurrentProcess()) { Sleep(ms == INFINITE ? 1000000 : ms); return WAIT_TIMEOUT; }
    Obj* o = any_waitable(h);
    return o ? wait_obj(o, ms) : WAIT_FAILED;
}
DWORD WaitForSingleObjectEx(HANDLE h, DWORD ms, BOOL) { return WaitForSingleObject(h, ms); }
// Polled every millisecond: the runtime does not use it, so a proper multi-object wait is not worth the machinery.
DWORD WaitForMultipleObjects(DWORD n, const HANDLE* hs, BOOL all, DWORD ms) {
    if (n == 0 || n > MAXIMUM_WAIT_OBJECTS) { SetLastError(ERROR_INVALID_PARAMETER); return WAIT_FAILED; }
    const uint64_t t0 = now_ns();
    for (;;) {
        if (all) {
            DWORD got = 0;
            for (DWORD i = 0; i < n; i++) if (WaitForSingleObject(hs[i], 0) == WAIT_OBJECT_0) got++;
            if (got == n) return WAIT_OBJECT_0;
        } else {
            for (DWORD i = 0; i < n; i++) if (WaitForSingleObject(hs[i], 0) == WAIT_OBJECT_0) return WAIT_OBJECT_0 + i;
        }
        if (ms != INFINITE && (now_ns() - t0) / 1000000ull >= ms) return WAIT_TIMEOUT;
        Sleep(1);
    }
}

}  // extern "C"
