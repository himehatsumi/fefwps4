// OpenOrbis' prebuilt libc++.a was compiled with Linux errno values: after pthread_cond_timedwait it treats only 110 (Linux
// ETIMEDOUT) as a timeout, and throws std::system_error for anything else. The PS4 kernel returns FreeBSD's ETIMEDOUT (60), so
// every condition_variable::wait_for / wait_until that times out threw, and the thread died in std::terminate.
//
// libc++ calls std::__1::__libcpp_condvar_timedwait, a weak (inline) symbol inside its condition_variable.cpp.o. This strong
// definition replaces it at link time and reports a timeout the way that libc++ expects. Written in C with an asm label so the
// libc++ headers (which define the inline version) are not included here.
#include <pthread.h>
#include <time.h>

#define FREEBSD_ETIMEDOUT 60
#define LINUX_ETIMEDOUT 110

int fefw_libcpp_condvar_timedwait(pthread_cond_t* cv, pthread_mutex_t* m, struct timespec* ts)
    __asm__("_ZNSt3__126__libcpp_condvar_timedwaitEP14pthread_cond_tP15pthread_mutex_tP8timespec");

int fefw_libcpp_condvar_timedwait(pthread_cond_t* cv, pthread_mutex_t* m, struct timespec* ts) {
    const int r = pthread_cond_timedwait(cv, m, ts);
    return r == FREEBSD_ETIMEDOUT ? LINUX_ETIMEDOUT : r;
}
