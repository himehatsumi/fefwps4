// Host test driver for ps4/platform/win32/vm_core.cpp with the mock backend. Usage: vm_core_driver --list | <test name>.
// Exit code 0 = pass. No PS4 and no Windows header needed.
#include <stdio.h>
#include <string.h>

#include <functional>
#include <string>
#include <vector>

#include "vm_core.h"
#include "vm_mock.h"

using namespace nxw;

static int g_fail = 0;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            fprintf(stderr, "  CHECK failed line %d: %s\n", __LINE__, #c);        \
            g_fail++;                                                             \
        }                                                                         \
    } while (0)
#define CHECK_EQ(a, b) CHECK((uint64_t)(a) == (uint64_t)(b))

constexpr uint64_t K = 1024;
constexpr uint32_t RES = w32::kMEM_RESERVE, COM = w32::kMEM_COMMIT;

struct Env {
    MockBackend mb;
    VmTracker t;
    uint32_t err = 0;
    explicit Env(uint32_t pool_blocks = 4096) : mb(pool_blocks), t(&mb) {}

    uint64_t alloc(uint64_t addr, uint64_t size, uint32_t type, uint32_t prot) { return t.alloc(addr, size, type, prot, &err); }
    bool release(uint64_t a) { return t.free(a, 0, w32::kMEM_RELEASE, &err); }
    bool decommit(uint64_t a, uint64_t n) { return t.free(a, n, w32::kMEM_DECOMMIT, &err); }
    bool prot(uint64_t a, uint64_t n, uint32_t p, uint32_t* old = nullptr) { return t.protect(a, n, p, old, &err); }
    VmQuery q(uint64_t a) {
        VmQuery r{};
        CHECK(t.query(a, &r));
        return r;
    }
    // What the CPU would do: an access that the host mapping allows succeeds; otherwise the fault handler runs once and the access retries.
    VmFault last = VmFault::NotMine;
    uint8_t* touch(uint64_t a, bool write = false) {
        for (int i = 0; i < 3; i++) {
            const int p = mb.prot_of(a);
            if (p >= 0 && ((write && p == kHostRW) || (!write && p >= kHostR))) return mb.ptr(a);
            VmFaultResult r = t.fault(a);
            last = r.kind;
            if (r.kind != VmFault::Backed) return nullptr;
        }
        return nullptr;
    }
};

static bool all_zero(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (p[i]) return false;
    return true;
}

static void t_fresh_zero() {
    Env e;
    const uint64_t a = e.alloc(0, 64 * K, RES | COM, w32::kPAGE_READWRITE);
    CHECK(a != 0);
    CHECK_EQ(a % kVmGranule, 0);
    CHECK_EQ(e.mb.mapped_blocks(), 0);                      // lazy: nothing backed by MEM_COMMIT
    CHECK_EQ(e.t.stats().blocks_backed, 0);
    uint8_t* p = e.touch(a + 5 * K, true);
    CHECK(p != nullptr);
    CHECK_EQ(e.mb.mapped_blocks(), 1);
    CHECK(all_zero(e.mb.ptr(a), 16 * K));                     // the whole block, though the pool was filled with 0xAA
    CHECK_EQ(e.q(a).state, w32::kMEM_COMMIT);                  // reported committed before any touch
    CHECK_EQ(e.q(a + 40 * K).state, w32::kMEM_COMMIT);
    CHECK_EQ(e.t.stats().faults_served, 1);
    CHECK_EQ(e.t.stats().phys_bytes_in_use, 16 * K);
}

static void t_commit_idempotent() {
    Env e;
    const uint64_t a = e.alloc(0x20000000, 64 * K, RES, w32::kPAGE_NOACCESS);
    CHECK_EQ(a, 0x20000000);
    CHECK(e.alloc(a, 16 * K, COM, w32::kPAGE_READWRITE) == a);
    uint8_t* p = e.touch(a + 4 * K, true);
    CHECK(p != nullptr);
    p[0] = 0x77;
    e.touch(a, true)[0] = 0x11;
    const uint64_t z0 = e.mb.zeroed_bytes;
    CHECK(e.alloc(a, 16 * K, COM, w32::kPAGE_READWRITE) == a);   // again: contents stay, nothing is zeroed
    CHECK_EQ(e.mb.ptr(a + 4 * K)[0], 0x77);
    CHECK_EQ(e.mb.ptr(a)[0], 0x11);
    CHECK_EQ(e.mb.zeroed_bytes, z0);
    CHECK(e.alloc(a + 8 * K, 16 * K, COM, w32::kPAGE_READWRITE) == a + 8 * K);   // overlaps committed and new pages
    CHECK_EQ(e.mb.ptr(a + 4 * K)[0], 0x77);
    CHECK_EQ(e.mb.ptr(a)[0], 0x11);
    // recommit with a new protection changes it, keeps the data
    CHECK(e.alloc(a, 8 * K, COM, w32::kPAGE_READONLY) == a);
    CHECK_EQ(e.mb.ptr(a + 4 * K)[0], 0x77);
    CHECK_EQ(e.q(a).protect, w32::kPAGE_READONLY);
}

static void t_recommit_zero() {
    Env e;
    const uint64_t a = e.alloc(0x30000000, 64 * K, RES | COM, w32::kPAGE_READWRITE);
    for (int i = 0; i < 4; i++) e.touch(a + i * 4 * K, true)[0] = (uint8_t)(0x50 + i);
    CHECK_EQ(e.mb.mapped_blocks(), 1);
    CHECK(e.decommit(a + 4 * K, 4 * K));
    CHECK_EQ(e.mb.mapped_blocks(), 1);                       // neighbours keep the block alive
    CHECK_EQ(e.q(a + 4 * K).state, w32::kMEM_RESERVE);
    CHECK(e.alloc(a + 4 * K, 4 * K, COM, w32::kPAGE_READWRITE) == a + 4 * K);
    CHECK_EQ(e.mb.ptr(a + 4 * K)[0], 0);                     // recommitted page reads zero
    CHECK(all_zero(e.mb.ptr(a + 4 * K), 4 * K));
    CHECK_EQ(e.mb.ptr(a)[0], 0x50);                          // the others are untouched
    CHECK_EQ(e.mb.ptr(a + 8 * K)[0], 0x52);
    CHECK_EQ(e.mb.ptr(a + 12 * K)[0], 0x53);
    // the same with a read-only block: the zeroing must raise the host protection temporarily (the mock aborts otherwise)
    CHECK(e.prot(a, 16 * K, w32::kPAGE_READONLY));
    CHECK_EQ(e.mb.prot_of(a), kHostR);
    CHECK(e.decommit(a + 8 * K, 4 * K));
    CHECK(e.alloc(a + 8 * K, 4 * K, COM, w32::kPAGE_READONLY) == a + 8 * K);
    CHECK_EQ(e.mb.ptr(a + 8 * K)[0], 0);
    CHECK_EQ(e.mb.prot_of(a), kHostR);
}

static void t_partial_decommit() {
    Env e(16);
    const uint64_t a = e.alloc(0x40000000, 64 * K, RES | COM, w32::kPAGE_READWRITE);
    e.touch(a, true);
    CHECK_EQ(e.mb.free_phys(), 15);
    CHECK(e.decommit(a, 4 * K));
    CHECK(e.decommit(a + 4 * K, 4 * K));
    CHECK(e.decommit(a + 8 * K, 4 * K));
    CHECK_EQ(e.mb.mapped_blocks(), 1);
    CHECK_EQ(e.mb.free_phys(), 15);
    CHECK(e.decommit(a + 12 * K, 4 * K));                    // the fourth page: the block goes
    CHECK_EQ(e.mb.mapped_blocks(), 0);
    CHECK_EQ(e.mb.free_phys(), 16);
    CHECK(e.mb.is_reserved(a));                              // and the VA stays reserved
    CHECK_EQ(e.q(a).state, w32::kMEM_RESERVE);
    CHECK(e.touch(a) == nullptr);                            // a real access violation now
    CHECK(e.last == VmFault::NotMine);
    // decommit of a range that is partly not committed is fine; a whole-allocation decommit with size 0
    CHECK(e.alloc(a, 32 * K, COM, w32::kPAGE_READWRITE) == a);
    e.touch(a + 20 * K, true);
    CHECK(e.t.free(a, 0, w32::kMEM_DECOMMIT, &e.err));
    CHECK_EQ(e.mb.mapped_blocks(), 0);
    CHECK_EQ(e.q(a).state, w32::kMEM_RESERVE);
    CHECK_EQ(e.q(a).region_size, 64 * K);
}

static void t_query_runs() {
    Env e;
    const uint64_t a = e.alloc(0x50000000, 256 * K, RES, w32::kPAGE_NOACCESS);
    const uint64_t b = e.alloc(a + 256 * K, 64 * K, RES | COM, w32::kPAGE_READWRITE);   // adjacent allocation
    CHECK_EQ(b, a + 256 * K);
    CHECK(e.alloc(a + 16 * K, 32 * K, COM, w32::kPAGE_READWRITE));
    CHECK(e.alloc(a + 48 * K, 16 * K, COM, w32::kPAGE_READONLY));
    CHECK(e.alloc(a + 64 * K, 4 * K, COM, w32::kPAGE_READWRITE));
    VmQuery r = e.q(a);
    CHECK_EQ(r.base, a);
    CHECK_EQ(r.alloc_base, a);
    CHECK_EQ(r.alloc_protect, w32::kPAGE_NOACCESS);
    CHECK_EQ(r.state, w32::kMEM_RESERVE);
    CHECK_EQ(r.protect, 0);
    CHECK_EQ(r.type, w32::kMEM_PRIVATE);
    CHECK_EQ(r.region_size, 16 * K);
    r = e.q(a + 16 * K);
    CHECK_EQ(r.state, w32::kMEM_COMMIT);
    CHECK_EQ(r.protect, w32::kPAGE_READWRITE);
    CHECK_EQ(r.region_size, 32 * K);
    r = e.q(a + 20 * K + 123);                               // mid page: the base is the page, the run starts there
    CHECK_EQ(r.base, a + 20 * K);
    CHECK_EQ(r.region_size, 28 * K);
    r = e.q(a + 48 * K);
    CHECK_EQ(r.protect, w32::kPAGE_READONLY);
    CHECK_EQ(r.region_size, 16 * K);
    r = e.q(a + 64 * K);
    CHECK_EQ(r.protect, w32::kPAGE_READWRITE);
    CHECK_EQ(r.region_size, 4 * K);
    r = e.q(a + 68 * K);
    CHECK_EQ(r.state, w32::kMEM_RESERVE);
    CHECK_EQ(r.region_size, 256 * K - 68 * K);               // up to the end of the allocation, not into the next one
    r = e.q(b);
    CHECK_EQ(r.alloc_base, b);
    CHECK_EQ(r.protect, w32::kPAGE_READWRITE);
    CHECK_EQ(r.region_size, 64 * K);
    r = e.q(b + 64 * K);                                     // free
    CHECK_EQ(r.state, w32::kMEM_FREE);
    CHECK_EQ(r.alloc_base, 0);
    CHECK_EQ(r.region_size, kVmMaxVa - (b + 64 * K));
    r = e.q(a - 8 * K);
    CHECK_EQ(r.state, w32::kMEM_FREE);
    CHECK_EQ(r.region_size, 8 * K);                          // free up to the next allocation
    // backing state does not change what a query says
    e.touch(a + 16 * K, true);
    CHECK_EQ(e.q(a + 16 * K).region_size, 32 * K);
    VmQuery big{};
    CHECK(!e.t.query(kVmMaxVa, &big));
}

static void t_protect_uncommitted() {
    Env e;
    const uint64_t a = e.alloc(0x60000000, 64 * K, RES, w32::kPAGE_NOACCESS);
    CHECK(e.alloc(a, 16 * K, COM, w32::kPAGE_READWRITE));
    uint32_t old = 0;
    CHECK(!e.prot(a + 8 * K, 16 * K, w32::kPAGE_READONLY, &old));     // runs into reserved pages
    CHECK_EQ(e.err, w32::kERROR_INVALID_ADDRESS);
    CHECK_EQ(e.q(a + 8 * K).protect, w32::kPAGE_READWRITE);            // nothing changed
    CHECK(!e.prot(a + 32 * K, 4 * K, w32::kPAGE_READONLY, &old));
    CHECK_EQ(e.err, w32::kERROR_INVALID_ADDRESS);
    CHECK(!e.prot(a, 4 * K, 0x3, &old));                              // not a protection
    CHECK_EQ(e.err, w32::kERROR_INVALID_PARAMETER);
    CHECK(!e.prot(a, 0, w32::kPAGE_READONLY, &old));
    e.touch(a, true)[0] = 9;
    CHECK(e.prot(a + 4 * K, 8 * K, w32::kPAGE_READONLY, &old));
    CHECK_EQ(old, w32::kPAGE_READWRITE);
    CHECK_EQ(e.q(a + 4 * K).protect, w32::kPAGE_READONLY);
    CHECK_EQ(e.q(a + 4 * K).region_size, 8 * K);
    CHECK_EQ(e.q(a).region_size, 4 * K);
    CHECK_EQ(e.mb.ptr(a)[0], 9);
}

static void t_shared_block() {
    Env e;
    const uint64_t base = 0x20000000;
    const uint64_t A = e.alloc(base, 8 * K, RES | COM, w32::kPAGE_READWRITE);
    const uint64_t B = e.alloc(base + 8 * K, 8 * K, RES | COM, w32::kPAGE_READWRITE);
    CHECK_EQ(A, base);
    CHECK_EQ(B, base + 8 * K);                               // a 16 KiB host block shared by two allocations
    CHECK_EQ(e.mb.reserved_total(), 16 * K);                 // reserved once at the backend
    CHECK(e.alloc(base + 4 * K, 8 * K, RES, w32::kPAGE_READWRITE) == 0);   // fixed reserve over occupied pages
    CHECK_EQ(e.err, w32::kERROR_INVALID_ADDRESS);
    e.touch(base, true)[0] = 1;
    CHECK(e.touch(base + 8 * K, true) != nullptr);
    e.mb.ptr(base + 8 * K)[0] = 2;
    CHECK_EQ(e.mb.mapped_blocks(), 1);                       // one block serves both
    CHECK_EQ(e.q(base).region_size, 8 * K);                  // runs stop at the allocation boundary
    CHECK_EQ(e.q(base + 8 * K).alloc_base, B);
    CHECK(e.release(A));
    CHECK_EQ(e.mb.mapped_blocks(), 1);                       // B's pages keep it
    CHECK(e.mb.is_reserved(base));
    CHECK_EQ(e.mb.ptr(base + 8 * K)[0], 2);
    CHECK_EQ(e.q(base).state, w32::kMEM_FREE);
    CHECK(e.release(B));
    CHECK_EQ(e.mb.mapped_blocks(), 0);
    CHECK_EQ(e.mb.reserved_total(), 0);
    CHECK_EQ(e.mb.free_phys(), 4096);
    // the other order, and a three-way share
    const uint64_t C = e.alloc(base, 4 * K, RES | COM, w32::kPAGE_READWRITE);
    const uint64_t D = e.alloc(base + 4 * K, 4 * K, RES | COM, w32::kPAGE_READWRITE);
    const uint64_t E = e.alloc(base + 8 * K, 8 * K, RES | COM, w32::kPAGE_READONLY);
    CHECK(C && D && E);
    CHECK_EQ(e.mb.reserved_total(), 16 * K);
    e.touch(base, true);
    CHECK_EQ(e.mb.prot_of(base), kHostRW);                   // RW pages and RO pages in one block: the union
    CHECK(e.release(D));
    CHECK(e.release(C));
    CHECK_EQ(e.mb.prot_of(base), kHostR);                    // only the read-only pages are left
    CHECK_EQ(e.mb.reserved_total(), 16 * K);
    CHECK(e.release(E));
    CHECK_EQ(e.mb.reserved_total(), 0);
    CHECK_EQ(e.mb.mapped_blocks(), 0);
    // an allocation that is not 16 KiB aligned at either end, between two neighbours
    const uint64_t L = e.alloc(base, 12 * K, RES | COM, w32::kPAGE_READWRITE);
    const uint64_t M = e.alloc(base + 12 * K, 8 * K, RES | COM, w32::kPAGE_READWRITE);
    const uint64_t N = e.alloc(base + 20 * K, 12 * K, RES | COM, w32::kPAGE_READWRITE);
    CHECK(L && M && N);
    CHECK_EQ(e.mb.reserved_total(), 32 * K);
    CHECK(e.release(M));
    CHECK_EQ(e.mb.reserved_total(), 32 * K);                 // both its blocks are shared
    CHECK(e.release(L));
    CHECK_EQ(e.mb.reserved_total(), 16 * K);
    CHECK(e.release(N));
    CHECK_EQ(e.mb.reserved_total(), 0);
}

static void t_protect_merge() {
    Env e;
    const uint64_t a = e.alloc(0x70000000, 64 * K, RES, w32::kPAGE_NOACCESS);
    CHECK(e.alloc(a, 4 * K, COM, w32::kPAGE_EXECUTE_READ));
    CHECK(e.alloc(a + 4 * K, 4 * K, COM, w32::kPAGE_NOACCESS));
    CHECK(e.touch(a) != nullptr);                            // read fault backs it
    CHECK_EQ(e.mb.prot_of(a), kHostR);                       // EXEC stripped, NOACCESS contributes nothing
    CHECK(e.touch(a, true) == nullptr);                      // a write to it is an access violation
    CHECK(e.last == VmFault::AlreadyBacked);
    CHECK(e.prot(a + 4 * K, 4 * K, w32::kPAGE_EXECUTE_READWRITE));
    CHECK_EQ(e.mb.prot_of(a), kHostRW);
    CHECK(e.touch(a, true) != nullptr);
    CHECK(e.prot(a + 4 * K, 4 * K, w32::kPAGE_NOACCESS));
    CHECK_EQ(e.mb.prot_of(a), kHostR);
    // all NOACCESS: never backed, the fault is a real access violation
    CHECK(e.alloc(a + 16 * K, 16 * K, COM, w32::kPAGE_NOACCESS));
    CHECK(e.touch(a + 16 * K) == nullptr);
    CHECK(e.last == VmFault::NotMine);
    CHECK_EQ(e.mb.mapped_blocks(), 1);
    CHECK_EQ(e.q(a + 16 * K).state, w32::kMEM_COMMIT);
    CHECK_EQ(e.q(a + 16 * K).protect, w32::kPAGE_NOACCESS);
    CHECK(e.prot(a + 16 * K, 16 * K, w32::kPAGE_READWRITE));  // becoming accessible: backed on first touch, zeroed
    CHECK_EQ(e.mb.mapped_blocks(), 1);
    CHECK(e.touch(a + 20 * K, true) != nullptr);
    CHECK(all_zero(e.mb.ptr(a + 16 * K), 16 * K));
    // a backed block whose pages all turn NOACCESS keeps its data, host protection none
    e.mb.ptr(a + 16 * K)[0] = 0x5A;
    CHECK(e.prot(a + 16 * K, 16 * K, w32::kPAGE_NOACCESS));
    CHECK_EQ(e.mb.prot_of(a + 16 * K), kHostNone);
    CHECK(e.touch(a + 16 * K) == nullptr);
    CHECK(e.last == VmFault::AlreadyBacked);                 // backed already: a genuine violation, not a lazy fault
    CHECK(e.prot(a + 16 * K, 16 * K, w32::kPAGE_WRITECOPY));
    CHECK_EQ(e.mb.prot_of(a + 16 * K), kHostRW);
    CHECK_EQ(e.mb.ptr(a + 16 * K)[0], 0x5A);
    // PAGE_GUARD and friends are stripped
    CHECK(e.alloc(a + 32 * K, 4 * K, COM, w32::kPAGE_READWRITE | w32::kPAGE_GUARD));
    CHECK_EQ(e.q(a + 32 * K).protect, w32::kPAGE_READWRITE);
}

static void t_release_all() {
    Env e(64);
    const uint64_t a = e.alloc(0x28000000, 1024 * K, RES | COM, w32::kPAGE_READWRITE);
    for (int i = 0; i < 20; i++) e.touch(a + (uint64_t)i * 40 * K, true)[0] = 1;
    CHECK_EQ(e.t.stats().blocks_backed, 20);
    CHECK_EQ(e.mb.free_phys(), 44);
    CHECK(e.release(a));
    CHECK_EQ(e.mb.free_phys(), 64);
    CHECK_EQ(e.mb.mapped_blocks(), 0);
    CHECK_EQ(e.mb.reserved_total(), 0);
    CHECK_EQ(e.t.stats().blocks_backed, 0);
    CHECK_EQ(e.t.stats().reserved_bytes, 0);
    CHECK_EQ(e.q(a).state, w32::kMEM_FREE);
    // the address can be taken again and reads zero
    const uint64_t b = e.alloc(a, 64 * K, RES | COM, w32::kPAGE_READWRITE);
    CHECK_EQ(b, a);
    CHECK(e.touch(b, true) != nullptr);
    CHECK(all_zero(e.mb.ptr(b), 16 * K));
    CHECK(!e.release(a + 4 * K));
    CHECK_EQ(e.err, w32::kERROR_INVALID_ADDRESS);
    CHECK(!e.t.free(a, 4 * K, w32::kMEM_RELEASE, &e.err));
    CHECK_EQ(e.err, w32::kERROR_INVALID_PARAMETER);
}

static void t_pool_exhaustion() {
    Env e(4);
    const uint64_t a = e.alloc(0x32000000, 1024 * K, RES | COM, w32::kPAGE_READWRITE);
    for (int i = 0; i < 4; i++) CHECK(e.touch(a + (uint64_t)i * 16 * K, true) != nullptr);
    CHECK_EQ(e.mb.free_phys(), 0);
    CHECK(e.touch(a + 4 * 16 * K, true) == nullptr);
    CHECK(e.last == VmFault::OutOfMemory);
    NxwVmStats s = e.t.stats();
    CHECK_EQ(s.blocks_backed, 4);
    CHECK_EQ(s.phys_bytes_in_use, 64 * K);
    CHECK_EQ(s.pool_bytes, 64 * K);
    CHECK_EQ(s.faults_served, 4);
    CHECK_EQ(e.t.prebind(a + 4 * 16 * K, 32 * K), 2);        // prebind reports what it could not back
    CHECK(e.decommit(a, 16 * K));                            // freeing a block makes room again
    CHECK(e.touch(a + 4 * 16 * K, true) != nullptr);
}

static void t_alloc_errors() {
    Env e;
    CHECK(e.alloc(0, 0, RES | COM, w32::kPAGE_READWRITE) == 0);
    CHECK_EQ(e.err, w32::kERROR_INVALID_PARAMETER);
    CHECK(e.alloc(0x1000000, 4096, 0, w32::kPAGE_READWRITE) == 0);
    CHECK_EQ(e.err, w32::kERROR_INVALID_PARAMETER);
    CHECK(e.alloc(0x1000000, 4096, RES, 0x3) == 0);
    CHECK_EQ(e.err, w32::kERROR_INVALID_PARAMETER);
    CHECK(e.alloc(0x1000000, 4096, COM, w32::kPAGE_READWRITE) == 0);          // commit outside any reservation
    CHECK_EQ(e.err, w32::kERROR_INVALID_ADDRESS);
    const uint64_t a = e.alloc(0x1000000, 64 * K, RES, w32::kPAGE_NOACCESS);
    CHECK(e.alloc(a + 60 * K, 8 * K, COM, w32::kPAGE_READWRITE) == 0);        // runs past the allocation
    CHECK_EQ(e.err, w32::kERROR_INVALID_ADDRESS);
    CHECK(e.alloc(a, 4096, RES, w32::kPAGE_NOACCESS) == 0);                   // reserving a reserved page
    CHECK_EQ(e.err, w32::kERROR_INVALID_ADDRESS);
    CHECK(e.alloc(a - 4 * K, 8 * K, RES, w32::kPAGE_NOACCESS) == 0);          // overlapping its start
    CHECK(e.alloc(kVmMaxVa - 4 * K, 8 * K, RES, w32::kPAGE_NOACCESS) == 0);   // past the address space
    CHECK(!e.decommit(a + 60 * K, 8 * K));
    CHECK(!e.t.free(a, 0, w32::kMEM_RELEASE | w32::kMEM_DECOMMIT, &e.err));
    // anywhere: distinct, 64 KiB aligned, usable
    const uint64_t x = e.alloc(0, 5 * K, RES | COM, w32::kPAGE_READWRITE);
    const uint64_t y = e.alloc(0, 5 * K, COM, w32::kPAGE_READWRITE);          // MEM_COMMIT without an address allocates too
    CHECK(x && y && x != y);
    CHECK_EQ(x % kVmGranule, 0);
    CHECK_EQ(y % kVmGranule, 0);
    CHECK_EQ(e.q(x).region_size, 8 * K);                                     // rounded to 4 KiB pages
    // a not-4 KiB-aligned fixed address rounds down
    const uint64_t z = e.alloc(0x2000000 + 100, 100, RES | COM, w32::kPAGE_READWRITE);
    CHECK_EQ(z, 0x2000000);
    CHECK_EQ(e.q(z).region_size, 4 * K);
}

static void t_access_ok() {
    Env e;
    const uint64_t a = e.alloc(0x3c000000, 64 * K, RES, w32::kPAGE_NOACCESS);
    CHECK(e.alloc(a, 8 * K, COM, w32::kPAGE_READWRITE));
    CHECK(e.alloc(a + 8 * K, 4 * K, COM, w32::kPAGE_READONLY));
    CHECK(e.t.access_ok(a, 12 * K, false));
    CHECK(e.t.access_ok(a, 8 * K, true));
    CHECK(!e.t.access_ok(a, 12 * K, true));                  // runs into read-only
    CHECK(!e.t.access_ok(a, 12 * K + 1, false));             // runs into reserved
    CHECK(!e.t.access_ok(a + 100 * K, 1, false));            // free
    CHECK(e.t.access_ok(a + 100 * K, 0, true));              // empty ranges are fine, as in Windows
    CHECK_EQ(e.mb.mapped_blocks(), 0);                       // never touches (or backs) the memory
}

static void t_decommit_unreserved_neighbour() {
    // two allocations in one block; decommit in one must not disturb the other's pages or the host protection union
    Env e;
    const uint64_t base = 0x24000000;
    const uint64_t A = e.alloc(base, 8 * K, RES | COM, w32::kPAGE_READWRITE);
    const uint64_t B = e.alloc(base + 8 * K, 8 * K, RES | COM, w32::kPAGE_READONLY);
    e.touch(base, true)[0] = 3;
    CHECK(e.decommit(A, 8 * K));
    CHECK_EQ(e.mb.prot_of(base), kHostR);
    CHECK_EQ(e.mb.mapped_blocks(), 1);
    CHECK(e.release(B));
    CHECK_EQ(e.mb.mapped_blocks(), 0);
    CHECK(e.release(A));
    CHECK_EQ(e.mb.reserved_total(), 0);
}

static void t_prebind() {
    Env e;
    const uint64_t a = e.alloc(0, 256 * K, RES | COM, w32::kPAGE_READWRITE);
    CHECK_EQ(e.t.prebind(a + 192 * K, 64 * K), 0);
    CHECK_EQ(e.mb.mapped_blocks(), 4);
    CHECK_EQ(e.t.prebind(a + 192 * K, 64 * K), 0);          // idempotent
    CHECK_EQ(e.mb.mapped_blocks(), 4);
    CHECK(e.t.peek(a + 200 * K, true).backed);
    CHECK(!e.t.peek(a, true).backed);
    CHECK_EQ(e.t.peek(a, true).state, w32::kMEM_COMMIT);
    CHECK_EQ(e.t.peek(a - 64 * K, true).state, w32::kMEM_FREE);
}

struct Test {
    const char* name;
    void (*fn)();
};
static const Test kTests[] = {
    {"fresh_pages_read_zero", t_fresh_zero},
    {"commit_idempotent", t_commit_idempotent},
    {"recommit_after_decommit_reads_zero", t_recommit_zero},
    {"partial_decommit_frees_block_only_when_all_four_gone", t_partial_decommit},
    {"query_run_lengths", t_query_runs},
    {"protect_fails_on_uncommitted", t_protect_uncommitted},
    {"two_allocations_share_a_block", t_shared_block},
    {"protection_merge_and_exec_strip", t_protect_merge},
    {"release_returns_every_block", t_release_all},
    {"pool_exhaustion_reported", t_pool_exhaustion},
    {"alloc_errors_and_anywhere", t_alloc_errors},
    {"access_ok", t_access_ok},
    {"decommit_next_to_other_allocation", t_decommit_unreserved_neighbour},
    {"prebind_and_peek", t_prebind},
};

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    if (!strcmp(argv[1], "--list")) {
        for (const Test& t : kTests) printf("%s\n", t.name);
        return 0;
    }
    for (const Test& t : kTests) {
        if (strcmp(argv[1], t.name) && strcmp(argv[1], "--all")) continue;
        const int before = g_fail;
        t.fn();
        printf("%s: %s\n", t.name, g_fail == before ? "ok" : "FAILED");
        if (strcmp(argv[1], "--all")) return g_fail ? 1 : 0;
    }
    return g_fail ? 1 : 0;
}
