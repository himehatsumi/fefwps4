#include "log.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>
#include <deque>
#include <orbis/libkernel.h>

static pthread_mutex_t g_state_mx;   // guards g_all / g_screen
static pthread_mutex_t g_file_mx;    // serialises file writes
static std::string g_all;
static std::deque<std::string> g_screen;
static int g_fd = -1;
static char g_path[128];
static char g_dir[128];
static const size_t kMaxAll = 4u << 20;
static const size_t kMaxScreen = 400;

void log_init() {
    pthread_mutex_init(&g_state_mx, nullptr);
    pthread_mutex_init(&g_file_mx, nullptr);
    g_path[0] = g_dir[0] = 0;
}

static void write_all(int fd, const char* p, size_t n) {
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w <= 0) return;
        p += w; n -= (size_t)w;
    }
}

void logf(const char* fmt, ...) {
    char body[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);

    uint64_t us = sceKernelGetProcessTime();
    char line[1100];
    int n = snprintf(line, sizeof line, "[%4llu.%03llu] %s\n",
                     (unsigned long long)(us / 1000000), (unsigned long long)((us / 1000) % 1000), body);
    if (n < 0) return;
    if ((size_t)n >= sizeof line) n = (int)sizeof line - 1;

    pthread_mutex_lock(&g_file_mx);
    pthread_mutex_lock(&g_state_mx);
    if (g_all.size() < kMaxAll) g_all.append(line, (size_t)n);
    g_screen.emplace_back(line, (size_t)n - 1);
    if (g_screen.size() > kMaxScreen) g_screen.pop_front();
    pthread_mutex_unlock(&g_state_mx);
    if (g_fd >= 0) { write_all(g_fd, line, (size_t)n); fsync(g_fd); }
    pthread_mutex_unlock(&g_file_mx);
}

bool log_open_file() {
    struct Cand { const char* mkdir_path; const char* file; };
    static const Cand cands[] = {
        {"/data/fefwps4", "/data/fefwps4/probe.log"},
        {"/user/data/fefwps4", "/user/data/fefwps4/probe.log"},
        {nullptr, "/download0/probe.log"},
        {nullptr, "/temp0/probe.log"},
    };
    for (const Cand& c : cands) {
        if (c.mkdir_path) { int mr = mkdir(c.mkdir_path, 0777); logf("mkdir %s -> %d", c.mkdir_path, mr); }
        int fd = open(c.file, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd < 0) { logf("log file %s: open failed (errno %d)", c.file, errno); continue; }
        pthread_mutex_lock(&g_file_mx);
        pthread_mutex_lock(&g_state_mx);
        std::string earlier = g_all;
        pthread_mutex_unlock(&g_state_mx);
        write_all(fd, earlier.data(), earlier.size());
        fsync(fd);
        g_fd = fd;
        snprintf(g_path, sizeof g_path, "%s", c.file);
        snprintf(g_dir, sizeof g_dir, "%s", c.file);
        char* slash = strrchr(g_dir, '/');
        if (slash) *slash = 0;
        pthread_mutex_unlock(&g_file_mx);
        logf("log file in use: %s", c.file);
        return true;
    }
    logf("NO LOG FILE could be opened; screen+TCP only");
    return false;
}

const char* log_file_path() { return g_path; }
const char* log_file_dir() { return g_dir; }

std::string log_snapshot() {
    pthread_mutex_lock(&g_state_mx);
    std::string s = g_all;
    pthread_mutex_unlock(&g_state_mx);
    return s;
}

void log_screen_tail(std::vector<std::string>& out, size_t max_lines) {
    out.clear();
    pthread_mutex_lock(&g_state_mx);
    size_t n = g_screen.size() < max_lines ? g_screen.size() : max_lines;
    for (size_t i = g_screen.size() - n; i < g_screen.size(); i++) out.push_back(g_screen[i]);
    pthread_mutex_unlock(&g_state_mx);
}
