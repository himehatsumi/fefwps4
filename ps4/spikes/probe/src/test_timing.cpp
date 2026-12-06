// timing: cost of the clock calls and the real duration of sceKernelUsleep(1000).
#include "common.h"
#include "log.h"
#include <orbis/libkernel.h>

void test_timing() {
    double hz = (double)sceKernelGetTscFrequency();
    logf("tsc frequency %.0f Hz", hz);
    const int N = 100000;
    volatile uint64_t sink = 0;

    uint64_t a = sceKernelReadTsc();
    for (int i = 0; i < N; i++) sink += sceKernelGetProcessTime();
    uint64_t b = sceKernelReadTsc();
    logf("sceKernelGetProcessTime: %.1f ns/call (%.0f cycles)", (double)(b - a) / N / hz * 1e9, (double)(b - a) / N);

    a = sceKernelReadTsc();
    for (int i = 0; i < N; i++) sink += sceKernelReadTsc();
    b = sceKernelReadTsc();
    logf("sceKernelReadTsc: %.1f ns/call (%.0f cycles)", (double)(b - a) / N / hz * 1e9, (double)(b - a) / N);

    uint64_t total = 0, mx = 0, mn = ~0ull;
    for (int i = 0; i < 100; i++) {
        uint64_t s = sceKernelReadTsc();
        sceKernelUsleep(1000);
        uint64_t d = sceKernelReadTsc() - s;
        total += d; if (d > mx) mx = d; if (d < mn) mn = d;
    }
    logf("sceKernelUsleep(1000) x100: avg %.1f us, min %.1f us, max %.1f us",
         (double)total / 100 / hz * 1e6, (double)mn / hz * 1e6, (double)mx / hz * 1e6);
}
