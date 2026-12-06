// fixed mappings: which high virtual addresses can be reserved / mapped / mmapped with MAP_FIXED.
#include "common.h"
#include "log.h"
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <orbis/libkernel.h>

struct VqInfo { void* start; void* end; int64_t offset; int prot; int mtype; unsigned bits; char name[32]; };
typedef int (*VqFn)(const void*, int, VqInfo*, size_t);

// true if nothing is mapped in [a, a+len): protects us from MAP_FIXED clobbering real mappings.
static bool region_free(uint64_t a, uint64_t len) {
    VqInfo info; memset(&info, 0, sizeof info);
    int rc = ((VqFn)&sceKernelVirtualQuery)((void*)a, 1 /*FIND_NEXT*/, &info, sizeof info);
    if (rc != 0) return true;                       // nothing mapped at or after a
    return (uint64_t)info.start >= a + len;
}

static bool pattern(void* p, size_t len) {
    volatile uint64_t* q = (volatile uint64_t*)p;
    size_t n = len / 8;
    q[0] = 0x1122334455667788ull; q[n / 2] = 0xA5A5A5A5A5A5A5A5ull; q[n - 1] = 0xFEEDFACECAFEBEEFull;
    return q[0] == 0x1122334455667788ull && q[n / 2] == 0xA5A5A5A5A5A5A5A5ull && q[n - 1] == 0xFEEDFACECAFEBEEFull;
}

static void try_address(uint64_t A) {
    const size_t RES = 1 * GIB, MAPSZ = 64 * MIB;
    logf("---- fixed address 0x%llx", (unsigned long long)A);
    if (!region_free(A, RES)) { logf("  address range already occupied; SKIPPED (not clobbering)"); return; }

    // (a) reserve 1 GiB fixed
    void* a = (void*)A;
    int rc = sceKernelReserveVirtualRange(&a, RES, FW_MAP_FIXED | FW_MAP_NO_OVERWRITE, 0);
    logf("  (a) ReserveVirtualRange 1 GiB fixed: rc=0x%08x addr=%p", HEX(rc), a);
    if (rc == 0) logf("      munmap rc=0x%08x", HEX(sceKernelMunmap(a, RES)));

    // (b) direct memory 64 MiB fixed
    int64_t off = 0;
    rc = sceKernelAllocateDirectMemory(0, (int64_t)dm_total(), MAPSZ, FW_DMEM_ALIGN, FW_MTYPE_WB_ONION, &off);
    if (rc != 0) logf("  (b) direct alloc FAILED rc=0x%08x", HEX(rc));
    else {
        void* p = (void*)A;
        rc = sceKernelMapDirectMemory(&p, MAPSZ, FW_PROT_CPU_GPU_RW, FW_MAP_FIXED | FW_MAP_NO_OVERWRITE, off, FW_DMEM_ALIGN);
        if (rc != 0) logf("  (b) MapDirectMemory fixed FAILED rc=0x%08x addr=%p", HEX(rc), p);
        else {
            logf("  (b) MapDirectMemory fixed rc=0x%08x addr=%p (%s) rw=%s", HEX(rc), p, (uint64_t)p == A ? "exact" : "MOVED", pattern(p, MAPSZ) ? "ok" : "FAIL");
            sceKernelMunmap(p, MAPSZ);
        }
        sceKernelReleaseDirectMemory(off, MAPSZ);
    }

    // (c) anonymous mmap fixed, via libc mmap (header flag values) and via sceKernelMmap (FreeBSD flag values)
    if (!region_free(A, MAPSZ)) { logf("  (c) range occupied after (b); SKIPPED"); return; }
    void* m = mmap((void*)A, MAPSZ, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_ANON | MAP_PRIVATE, -1, 0);
    if (m == MAP_FAILED) logf("  (c1) libc mmap fixed FAILED");
    else { logf("  (c1) libc mmap fixed addr=%p (%s) rw=%s", m, (uint64_t)m == A ? "exact" : "MOVED", pattern(m, MAPSZ) ? "ok" : "FAIL"); munmap(m, MAPSZ); }
    void* sm = (void*)A;
    rc = sceKernelMmap(sm, MAPSZ, PROT_READ | PROT_WRITE, FW_MAP_FIXED | FW_BSD_MAP_ANON | FW_BSD_MAP_PRIVATE, -1, 0, &sm);
    if (rc != 0) logf("  (c2) sceKernelMmap fixed FAILED rc=0x%08x", HEX(rc));
    else { logf("  (c2) sceKernelMmap fixed rc=0x%08x addr=%p (%s) rw=%s", HEX(rc), sm, (uint64_t)sm == A ? "exact" : "MOVED", pattern(sm, MAPSZ) ? "ok" : "FAIL"); sceKernelMunmap(sm, MAPSZ); }
}

void test_fixed() {
    static const uint64_t addrs[] = {0x1000000000ull, 0x2000000000ull, 0x4000000000ull, 0x6000000000ull, 0x7100000000ull,
        0x7500000000ull, 0x7800000000ull, 0x7C00000000ull, 0x7E00000000ull, 0x8000000000ull, 0x10000000000ull,
        0x80000000000ull, 0x100000000000ull};
    for (uint64_t a : addrs) try_address(a);

    logf("---- non-fixed placement");
    const size_t MAPSZ = 64 * MIB;
    Dm d; int ra = 0, rm = 0;
    int r = dm_alloc_map(MAPSZ, FW_DMEM_ALIGN, d, &ra, &rm);
    logf("  MapDirectMemory(addr hint 0) 64 MiB: r=0x%08x alloc=0x%08x map=0x%08x addr=%p", HEX(r), HEX(ra), HEX(rm), d.addr);
    dm_free(d);
    void* m = mmap(nullptr, MAPSZ, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    logf("  libc mmap(NULL) 64 MiB: %s addr=%p", m == MAP_FAILED ? "FAILED" : "ok", m);
    if (m != MAP_FAILED) munmap(m, MAPSZ);
    void* sm = nullptr;
    int rc = sceKernelMmap(nullptr, MAPSZ, PROT_READ | PROT_WRITE, FW_BSD_MAP_ANON | FW_BSD_MAP_PRIVATE, -1, 0, &sm);
    logf("  sceKernelMmap(NULL) 64 MiB: rc=0x%08x addr=%p", HEX(rc), sm);
    if (rc == 0) sceKernelMunmap(sm, MAPSZ);

    logf("---- 32 GiB reserve");
    void* a = nullptr;
    rc = sceKernelReserveVirtualRange(&a, 32 * GIB, 0, 0);
    logf("  non-fixed align 0: rc=0x%08x addr=%p", HEX(rc), a);
    if (rc != 0) { a = nullptr; rc = sceKernelReserveVirtualRange(&a, 32 * GIB, 0, 2 * MIB); logf("  non-fixed align 2 MiB: rc=0x%08x addr=%p", HEX(rc), a); }
    if (rc == 0) logf("  munmap rc=0x%08x", HEX(sceKernelMunmap(a, 32 * GIB)));
    uint64_t F = 0x6000000000ull;
    if (!region_free(F, 32 * GIB)) logf("  fixed at 0x6000000000: range occupied; SKIPPED");
    else {
        a = (void*)F;
        rc = sceKernelReserveVirtualRange(&a, 32 * GIB, FW_MAP_FIXED | FW_MAP_NO_OVERWRITE, 0);
        logf("  fixed at 0x6000000000: rc=0x%08x addr=%p", HEX(rc), a);
        if (rc == 0) logf("  munmap rc=0x%08x", HEX(sceKernelMunmap(a, 32 * GIB)));
    }
}
