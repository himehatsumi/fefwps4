// memory: direct/flexible memory sizes, largest single mapped allocation, total obtainable in 256 MiB chunks.
#include "common.h"
#include "log.h"
#include <stdio.h>
#include <string.h>
#include <vector>
#include <orbis/libkernel.h>

// The OpenOrbis header declares these with the wrong parameter types; call them with the real ones.
typedef int (*AvailDmemFn)(int64_t start, int64_t end, size_t align, int64_t* physOut, size_t* sizeOut);
typedef int (*AvailFlexFn)(size_t* sizeOut);

uint64_t dm_total() { return (uint64_t)sceKernelGetDirectMemorySize(); }

uint64_t dm_available_largest() {
    int64_t phys = 0; size_t sz = 0;
    int rc = ((AvailDmemFn)&sceKernelAvailableDirectMemorySize)(0, (int64_t)dm_total(), FW_DMEM_ALIGN, &phys, &sz);
    return rc == 0 ? sz : 0;
}

uint64_t flex_available() {
    size_t sz = 0;
    int rc = ((AvailFlexFn)&sceKernelAvailableFlexibleMemorySize)(&sz);
    return rc == 0 ? sz : 0;
}

int dm_alloc_map(size_t len, size_t align, Dm& out, int* rc_alloc, int* rc_map) {
    int64_t off = 0;
    int rc = sceKernelAllocateDirectMemory(0, (int64_t)dm_total(), len, align, FW_MTYPE_WB_ONION, &off);
    if (rc_alloc) *rc_alloc = rc;
    if (rc_map) *rc_map = 0;
    if (rc != 0) return rc;
    void* addr = nullptr;
    rc = sceKernelMapDirectMemory(&addr, len, FW_PROT_CPU_GPU_RW, 0, off, align);
    if (rc_map) *rc_map = rc;
    if (rc != 0) { sceKernelReleaseDirectMemory(off, len); return rc; }
    out.off = off; out.addr = addr; out.len = len;
    return 0;
}

void dm_free(Dm& d) {
    if (!d.addr) return;
    sceKernelMunmap(d.addr, d.len);
    sceKernelReleaseDirectMemory(d.off, d.len);
    d.addr = nullptr; d.len = 0;
}

void test_memory() {
    uint64_t total = dm_total();
    logf("sceKernelGetDirectMemorySize = %s", SZ(total));
    int64_t phys = 0; size_t avail = 0;
    int rc = ((AvailDmemFn)&sceKernelAvailableDirectMemorySize)(0, (int64_t)total, FW_DMEM_ALIGN, &phys, &avail);
    logf("sceKernelAvailableDirectMemorySize(0..total, align 64K) rc=0x%08x start=0x%llx size=%s", HEX(rc), (unsigned long long)phys, SZ(avail));
    size_t flex = 0;
    rc = ((AvailFlexFn)&sceKernelAvailableFlexibleMemorySize)(&flex);
    logf("sceKernelAvailableFlexibleMemorySize rc=0x%08x size=%s", HEX(rc), SZ(flex));

    // 1. largest single allocation mapped CPU RW + GPU RW (WB_ONION)
    uint64_t start = avail & ~(FW_DMEM_ALIGN - 1);
    uint64_t best = 0;
    for (uint64_t sz = start; sz >= FW_DMEM_ALIGN; ) {
        Dm d; int ra = 0, rm = 0;
        int r = dm_alloc_map((size_t)sz, FW_DMEM_ALIGN, d, &ra, &rm);
        if (r == 0) {
            volatile char* p = (volatile char*)d.addr;
            p[0] = 0x11; p[sz - 1] = 0x22;
            bool okw = p[0] == 0x11 && p[sz - 1] == 0x22;
            logf("largest: %s OK at %p (alloc=0x%08x map=0x%08x, rw check %s)", SZ(sz), d.addr, HEX(ra), HEX(rm), okw ? "ok" : "FAIL");
            dm_free(d);
            best = sz;
            break;
        }
        logf("largest: %s failed alloc=0x%08x map=0x%08x", SZ(sz), HEX(ra), HEX(rm));
        if (sz < 128 * MIB + FW_DMEM_ALIGN) break;
        sz -= 128 * MIB;
    }
    logf("LARGEST single direct alloc+map = %s", SZ(best));

    // 2. total obtainable in 256 MiB chunks
    std::vector<Dm> chunks;
    uint64_t t0 = sceKernelGetProcessTime();
    for (int i = 0; i < 160; i++) {
        Dm d; int ra = 0, rm = 0;
        if (dm_alloc_map(256 * MIB, FW_DMEM_ALIGN, d, &ra, &rm) != 0) {
            logf("chunks: chunk %d failed alloc=0x%08x map=0x%08x", i, HEX(ra), HEX(rm));
            break;
        }
        chunks.push_back(d);
    }
    uint64_t got = (uint64_t)chunks.size() * 256 * MIB;
    logf("chunks: %zu x 256 MiB obtained = %s in %.3f s", chunks.size(), SZ(got), (double)(sceKernelGetProcessTime() - t0) / 1e6);
    uint64_t t1 = sceKernelGetProcessTime();
    uint64_t pages = 0;
    for (Dm& d : chunks)
        for (size_t o = 0; o < d.len; o += 4096) { ((volatile char*)d.addr)[o] = (char)o; pages++; }
    logf("chunks: touched 1 byte per 4 KiB page = %llu pages in %.3f s", (unsigned long long)pages, (double)(sceKernelGetProcessTime() - t1) / 1e6);
    logf("chunks: direct memory still available while held = %s", SZ(dm_available_largest()));
    for (Dm& d : chunks) dm_free(d);
    logf("chunks: released; direct memory available now = %s, flexible = %s", SZ(dm_available_largest()), SZ(flex_available()));
}
