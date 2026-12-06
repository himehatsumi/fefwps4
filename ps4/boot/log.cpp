// File + stdout logger for the boot app (the shared code calls logf()).
#include "boot_log.h"
#include "fw_log.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <orbis/libkernel.h>

static FILE* g_log = nullptr;

void log_open(const char* path) {
    if (g_log) return;
    g_log = fopen(path, "ab");
}

void logf(const char* fmt, ...) {
    char body[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);
    uint64_t us = sceKernelGetProcessTime();
    char line[600];
    snprintf(line, sizeof line, "[%4llu.%03llu] %s\n", (unsigned long long)(us / 1000000), (unsigned long long)((us / 1000) % 1000), body);
    fputs(line, stdout);
    if (g_log) { fputs(line, g_log); fflush(g_log); }
}
