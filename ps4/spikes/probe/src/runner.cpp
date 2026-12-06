// Runs each test in its own thread so that a hung test cannot stall the probe.
#include "common.h"
#include "log.h"
#include <pthread.h>
#include <orbis/libkernel.h>

static const char* volatile g_current = "init";

struct Job { void (*fn)(); volatile int done; };

static void* job_main(void* p) {
    Job* j = (Job*)p;
    j->fn();
    __atomic_store_n(&j->done, 1, __ATOMIC_SEQ_CST);
    return nullptr;
}

const char* runner_current() { return g_current; }

void run_test(const char* name, void (*fn)(), int timeout_seconds) {
    g_current = name;
    logf("BEGIN %s", name);
    Job* job = new Job{fn, 0};     // leaked on timeout: the abandoned thread may still use it
    pthread_attr_t at; pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 8 * MIB);
    pthread_t t;
    int rc = pthread_create(&t, &at, job_main, job);
    if (rc != 0) {
        logf("test thread create FAILED rc=0x%08x; running inline", HEX(rc));
        fn();
    } else {
        uint64_t start = sceKernelGetProcessTime();
        while (!__atomic_load_n(&job->done, __ATOMIC_SEQ_CST)) {
            sceKernelUsleep(10000);
            if (sceKernelGetProcessTime() - start > (uint64_t)timeout_seconds * 1000000ull) {
                logf("TIMEOUT: %s still running after %d s; abandoning it", name, timeout_seconds);
                g_current = "init";
                logf("END %s (timeout)", name);
                return;
            }
        }
        pthread_join(t, nullptr);
        delete job;
    }
    g_current = "idle";
    logf("END %s", name);
}
