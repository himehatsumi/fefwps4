// fefwps4 probe (Gate B): measures facts the PS4 port design depends on.
#include "common.h"
#include "log.h"
#include "screen.h"
#include "screen_log.h"
#include "pad.h"
#include "net_log.h"
#include <stdio.h>
#include <pthread.h>
#include <signal.h>
#include <orbis/libkernel.h>

static volatile int g_all_done = 0;

std::string fw_sz(uint64_t b) {
    char buf[64];
    snprintf(buf, sizeof buf, "%llu B (%.2f MiB)", (unsigned long long)b, (double)b / (double)MIB);
    return buf;
}

static void* orchestrator(void*) {
    logf("fefwps4 probe start; tests run in this order, riskiest last");
    run_test("system", test_system, 30);
    run_test("io", test_io, 240);
    run_test("memory", test_memory, 180);
    run_test("threads", test_threads, 120);
    run_test("timing", test_timing, 60);
    run_test("audio", test_audio, 30);
    run_test("fixed", test_fixed, 120);
    run_test("gpu", test_gpu, 30);
    run_test("signals", test_signals, 30);
    logf("PROBE DONE");
    __atomic_store_n(&g_all_done, 1, __ATOMIC_SEQ_CST);
    return nullptr;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    signal(SIGPIPE, SIG_IGN);
    log_init();
    logf("fefwps4 probe starting");
    bool video = screen_init();
    pad_init();
    log_open_file();
    net_log_start();

    pthread_attr_t at; pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 1 * MIB);
    pthread_t t;
    int rc = pthread_create(&t, &at, orchestrator, nullptr);
    if (rc != 0) logf("orchestrator thread create FAILED rc=0x%08x", HEX(rc));

    uint64_t frame = 0;
    for (;;) {
        char status[200], header[100];
        pad_describe(pad_buttons(), status, sizeof status);
        snprintf(header, sizeof header, "%s%s", g_all_done ? "PROBE DONE (close with PS button) | log: " : "running: ",
                 g_all_done ? log_file_path() : runner_current());
        if (video) screen_render(frame, header, status);
        frame++;
        if (!video || g_all_done) sceKernelUsleep(16000);
    }
    return 0;
}
