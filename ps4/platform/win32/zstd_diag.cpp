// Diagnostic for the "zstd decompression stuck in error loop" guest trap (upstream fefw_hle.cpp, hook added by patch 0003).
//
// First seen on the console after the clock fix: Msg/USen/2_XXX_Battle.msbt.zst failed its checksum in both the native and the lifted
// decoder, although the copy in /data/fefwps4/fefw.nup is byte-identical to the dump and decodes on the PC. So the compressed bytes were
// damaged in memory after the read. This writes the buffer the decoder saw to /data/fefwps4/zstd_src_<n>.bin (diff it against the dump
// file: zero runs on 4/16 KiB boundaries point at the VM layer, a cut-off tail at a short read, foreign data at a reused block) and logs
// the VM tracker's view of every 4 KiB page of the source and destination.
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#include <atomic>

#include "nxrt/log.h"
#include "vm_internal.h"

namespace {

void log_pages(const char* what, uint64_t addr, uint64_t len) {
    if (!len) return;
    nxw::VmTracker* t = nxw::vm_if_ready();
    for (uint64_t p = addr & ~4095ull; p < addr + len; p += 4096) {
        if (!t) {
            NXLOG_E("zstd", "  %s page %llx: VM tracker not ready", what, (unsigned long long)p);
            continue;
        }
        const nxw::VmPeek v = t->peek(p, true);
        NXLOG_E("zstd", "  %s page %llx: known %d state %x protect %x, 16 KiB block %llx backed %d host prot %d, allocation %llx", what,
                (unsigned long long)p, (int)v.known, v.state, v.protect, (unsigned long long)(p & ~16383ull), (int)v.backed, v.host_prot,
                (unsigned long long)v.alloc_base);
    }
}

}  // namespace

extern "C" void nx_hle_zstd_bad_input(uint64_t src, uint64_t src_size, uint64_t dst, uint64_t dst_cap) {
    static std::atomic<int> count{0};
    const int k = count.fetch_add(1, std::memory_order_relaxed);
    if (k >= 4) return;
    char path[64];
    snprintf(path, sizeof path, "/data/fefwps4/zstd_src_%d.bin", k);
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ssize_t wrote = -1;
    if (fd >= 0) {
        wrote = write(fd, reinterpret_cast<const void*>(src), static_cast<size_t>(src_size));
        close(fd);
    }
    NXLOG_E("zstd", "bad input #%d: src %llx size %llu, dst %llx capacity %llu; %s: %lld bytes written", k, (unsigned long long)src,
            (unsigned long long)src_size, (unsigned long long)dst, (unsigned long long)dst_cap, path, (long long)wrote);
    log_pages("src", src, src_size);
    log_pages("dst", dst, dst_cap);
}
