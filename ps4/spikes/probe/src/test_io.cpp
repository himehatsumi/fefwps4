// io: which paths are readable/writable, plus sequential speed of a 256 MiB file.
#include "common.h"
#include "log.h"
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <vector>
#include <orbis/libkernel.h>

static bool dir_listable(const char* path, int* count) {
    DIR* d = opendir(path);
    if (!d) return false;
    int n = 0;
    while (readdir(d) && n < 100000) n++;
    closedir(d);
    *count = n;
    return true;
}

// create + write + read back + delete a small file; true if the whole cycle worked
static bool file_cycle(const char* dir, int* err) {
    char p[200];
    snprintf(p, sizeof p, "%s/fefwps4_probe.tmp", dir);
    *err = 0;
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) { *err = errno; return false; }
    const char msg[] = "fefwps4-probe-0123456789";
    ssize_t w = write(fd, msg, sizeof msg);
    fsync(fd);
    close(fd);
    if (w != (ssize_t)sizeof msg) { *err = errno; unlink(p); return false; }
    char back[64] = {0};
    fd = open(p, O_RDONLY);
    ssize_t r = fd >= 0 ? read(fd, back, sizeof back) : -1;
    if (fd >= 0) close(fd);
    unlink(p);
    if (r != (ssize_t)sizeof msg || memcmp(back, msg, sizeof msg) != 0) { *err = errno ? errno : -1; return false; }
    return true;
}

static void probe_path(const char* path, bool expect_ro) {
    int cnt = 0;
    bool listed = dir_listable(path, &cnt);
    int le = errno;
    int werr = 0;
    bool wr = file_cycle(path, &werr);
    char sub[200];
    snprintf(sub, sizeof sub, "%s/fefwps4_probe_dir", path);
    int mk = mkdir(sub, 0777);
    int mkerr = errno;
    if (mk == 0) rmdir(sub);
    logf("%-14s list=%s write_cycle=%s mkdir=%s%s", path, listed ? "ok" : "FAIL", wr ? "ok" : "FAIL",
         mk == 0 ? "ok" : "FAIL", expect_ro ? " (read only expected)" : "");
    if (listed) logf("%-14s   entries=%d", path, cnt);
    else logf("%-14s   list errno=%d", path, le);
    if (!wr) logf("%-14s   write errno=%d", path, werr);
    if (mk != 0) logf("%-14s   mkdir errno=%d", path, mkerr);
}

static void speed_test(const char* dir) {
    const size_t total = 256 * MIB, chunk = 4 * MIB;
    char p[200];
    snprintf(p, sizeof p, "%s/fefwps4_speed.tmp", dir);
    std::vector<char> buf(chunk, 0x5A);
    for (size_t i = 0; i < chunk; i += 4096) buf[i] = (char)(i >> 12);

    uint64_t t0 = sceKernelGetProcessTime();
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) { logf("speed: open for write FAILED errno=%d (%s)", errno, p); return; }
    size_t done = 0;
    bool ok = true;
    while (done < total) {
        ssize_t w = write(fd, buf.data(), chunk);
        if (w <= 0) { logf("speed: write FAILED at %s errno=%d", SZ(done), errno); ok = false; break; }
        done += (size_t)w;
        if (sceKernelGetProcessTime() - t0 > 90ull * 1000000) { logf("speed: write aborted after 90 s at %s", SZ(done)); ok = false; break; }
    }
    int fr = fsync(fd);
    close(fd);
    uint64_t t1 = sceKernelGetProcessTime();
    double ws = (double)(t1 - t0) / 1e6;
    logf("speed: wrote %s in %.3f s incl. fsync(rc=%d) = %.1f MiB/s", SZ(done), ws, fr, ws > 0 ? (double)done / MIB / ws : 0.0);

    if (ok) {
        fd = open(p, O_RDONLY);
        if (fd < 0) { logf("speed: open for read FAILED errno=%d", errno); }
        else {
            uint64_t r0 = sceKernelGetProcessTime();
            size_t rd = 0;
            for (;;) {
                ssize_t r = read(fd, buf.data(), chunk);
                if (r <= 0) break;
                rd += (size_t)r;
                if (sceKernelGetProcessTime() - r0 > 90ull * 1000000) { logf("speed: read aborted after 90 s"); break; }
            }
            close(fd);
            double rs = (double)(sceKernelGetProcessTime() - r0) / 1e6;
            logf("speed: read %s in %.3f s = %.1f MiB/s (may be served from page cache)", SZ(rd), rs, rs > 0 ? (double)rd / MIB / rs : 0.0);
        }
    }
    int ur = unlink(p);
    logf("speed: unlink rc=%d", ur);
}

void test_io() {
    logf("log file: '%s'", log_file_path());
    static const char* paths[] = {"/data", "/data/fefwps4", "/user/data", "/download0", "/temp0", "/app0", "/mnt/usb0", "/mnt/usb1"};
    for (const char* p : paths) probe_path(p, strcmp(p, "/app0") == 0);

    static const char* data_dirs[] = {"/data/fefwps4", "/data", "/user/data", "/download0", "/temp0"};
    for (const char* d : data_dirs) {
        int e;
        if (file_cycle(d, &e)) { logf("speed test directory: %s", d); speed_test(d); return; }
    }
    logf("speed test SKIPPED: no writable data directory");
}
