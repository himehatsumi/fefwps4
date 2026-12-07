// clock_gettime / clock_getres with musl's clock ids translated to the FreeBSD ids libkernel expects (--wrap at link time).
//
// Everything in the image is compiled against the OpenOrbis headers, which carry musl's values: CLOCK_MONOTONIC 1, CLOCK_PROCESS_CPUTIME_ID 2,
// CLOCK_THREAD_CPUTIME_ID 3. libkernel is FreeBSD, where 1 is CLOCK_VIRTUAL (this process's user CPU time) and 2 is CLOCK_PROF. So
// "monotonic" time, std::chrono::steady_clock included (libc++ asks for clock 1), only advanced while the CPU was busy: on the console
// the log's clock moved 0.35 s in 26 s of a waiting game, the watchdog (steady_clock) never fired, and every timed wait ran long.
#include <errno.h>
#include <time.h>

extern "C" int __real_clock_gettime(clockid_t, struct timespec*);
extern "C" int __real_clock_getres(clockid_t, struct timespec*);

namespace {

// FreeBSD sys/_clock_id.h
constexpr clockid_t kFbsdRealtime = 0, kFbsdMonotonic = 4, kFbsdUptime = 5, kFbsdRealtimeFast = 10, kFbsdMonotonicFast = 12,
                    kFbsdThreadCputime = 14, kFbsdProcessCputime = 15;

clockid_t to_fbsd(clockid_t musl) {
    switch (musl) {
        case 0: return kFbsdRealtime;          // CLOCK_REALTIME
        case 1: return kFbsdMonotonic;         // CLOCK_MONOTONIC
        case 2: return kFbsdProcessCputime;    // CLOCK_PROCESS_CPUTIME_ID
        case 3: return kFbsdThreadCputime;     // CLOCK_THREAD_CPUTIME_ID
        case 4: return kFbsdMonotonic;         // CLOCK_MONOTONIC_RAW
        case 5: return kFbsdRealtimeFast;      // CLOCK_REALTIME_COARSE
        case 6: return kFbsdMonotonicFast;     // CLOCK_MONOTONIC_COARSE
        case 7: return kFbsdUptime;            // CLOCK_BOOTTIME
        default: return musl;                  // CPU-time clock ids from clock_getcpuclockid and the like pass through
    }
}

}  // namespace

extern "C" {

int __wrap_clock_gettime(clockid_t id, struct timespec* ts) { return __real_clock_gettime(to_fbsd(id), ts); }
int __wrap_clock_getres(clockid_t id, struct timespec* ts) { return __real_clock_getres(to_fbsd(id), ts); }

}  // extern "C"
