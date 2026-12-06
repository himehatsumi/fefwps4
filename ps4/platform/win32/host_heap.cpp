// Host heap memory from direct memory instead of flexible memory.
//
// musl's malloc gets all its memory through __mmap/mmap64 (anonymous, private) and gives large blocks back through __munmap. On the
// PS4 those land in flexible memory, about 440 MiB in all (Gate B), while the 4.5 GiB of direct memory sits unused by the host. The
// first console run past the wide-character fix died in std::bad_alloc after 3 s of building the 252,686-file RomFS index.
//
// These definitions take the place of musl's (this object is linked first, so lld never fetches mmap.lo / munmap.lo): an anonymous
// request without an address gets a piece of one big reserved range, backed at once by its own direct-memory allocation. Everything
// else (file maps, fixed addresses, or direct memory running out) goes to libkernel's mmap as before.
//
// No malloc here (this runs inside malloc): the bookkeeping is in fixed static tables under a spinlock.
#include <stddef.h>
#include <stdint.h>
#include <atomic>

#include <orbis/libkernel.h>

extern "C" void* mmap(void*, size_t, int, int, int, off_t);    // libkernel
extern "C" int munmap(void*, size_t);                          // libkernel

namespace {

constexpr uint64_t kArenaBytes = 16ull << 30;      // virtual only: reserved once, never backed as a whole
constexpr uint64_t kAlign = 64 * 1024;             // direct-memory allocation and map granularity
constexpr int kFixed = 0x10, kNoOverwrite = 0x80;  // SCE_KERNEL_MAP_FIXED, NO_OVERWRITE
constexpr int kCpuRW = 3;                          // SCE_KERNEL_PROT_CPU_READ | WRITE
constexpr size_t kMaxMaps = 1 << 16;               // live mappings (musl maps each large block separately)
constexpr size_t kMaxHoles = 4096;                 // freed virtual ranges kept for reuse

struct Map {
    uint64_t addr, len;
    int64_t phys;
};
struct Hole {
    uint64_t addr, len;
};

std::atomic_flag g_lock = ATOMIC_FLAG_INIT;
bool g_init = false, g_arena_ok = false;
uint64_t g_base = 0, g_bump = 0, g_end = 0;
uint64_t g_dmem_total = 0;
Map g_maps[kMaxMaps];               // open addressing on addr; len 0 = empty, len 1 = deleted
Hole g_holes[kMaxHoles];
size_t g_nholes = 0;
std::atomic<uint64_t> g_bytes{0};   // live bytes, for the log

// Plain lock/unlock, no RAII guard: a destructor would need exception cleanup, whose personality routine drags libc++abi (and through
// it musl's printf and 2-byte wide functions) into the link ahead of wchar32.cpp. This file must reference nothing in libc.
void lock() { while (g_lock.test_and_set(std::memory_order_acquire)) {} }
void unlock() { g_lock.clear(std::memory_order_release); }

size_t slot_of(uint64_t addr) { return (size_t)((addr >> 16) * 0x9E3779B97F4A7C15ull >> 48) & (kMaxMaps - 1); }

bool table_put(uint64_t addr, uint64_t len, int64_t phys) {
    size_t i = slot_of(addr);
    for (size_t n = 0; n < kMaxMaps; n++, i = (i + 1) & (kMaxMaps - 1))
        if (g_maps[i].len <= 1) { g_maps[i] = Map{addr, len, phys}; return true; }
    return false;
}
Map* table_find(uint64_t addr) {
    size_t i = slot_of(addr);
    for (size_t n = 0; n < kMaxMaps; n++, i = (i + 1) & (kMaxMaps - 1)) {
        if (g_maps[i].len == 0) return nullptr;
        if (g_maps[i].len > 1 && g_maps[i].addr == addr) return &g_maps[i];
    }
    return nullptr;
}

void init_locked() {
    g_init = true;
    g_dmem_total = (uint64_t)sceKernelGetDirectMemorySize();
    void* p = nullptr;
    if (sceKernelReserveVirtualRange(&p, kArenaBytes, 0, kAlign) != 0) return;
    g_base = g_bump = (uint64_t)p;
    g_end = g_base + kArenaBytes;
    g_arena_ok = true;
}

// A free virtual range of `len`: a reused hole (first fit) or fresh space from the bump pointer. 0 when the arena is full.
uint64_t take_range(uint64_t len) {
    for (size_t i = 0; i < g_nholes; i++) {
        if (g_holes[i].len < len) continue;
        const uint64_t a = g_holes[i].addr;
        g_holes[i].addr += len;
        g_holes[i].len -= len;
        if (!g_holes[i].len) g_holes[i] = g_holes[--g_nholes];
        return a;
    }
    if (g_end - g_bump < len) return 0;
    const uint64_t a = g_bump;
    g_bump += len;
    return a;
}
void give_range(uint64_t addr, uint64_t len) {
    if (addr + len == g_bump) { g_bump = addr; return; }
    if (g_nholes < kMaxHoles) g_holes[g_nholes++] = Hole{addr, len};    // else the range is simply not reused
}

void* arena_map_locked(size_t want) {
    const uint64_t len = (want + kAlign - 1) & ~(kAlign - 1);
    if (!g_init) init_locked();
    if (!g_arena_ok || !len) return nullptr;
    int64_t phys = 0;
    if (sceKernelAllocateDirectMemory(0, (off_t)g_dmem_total, len, kAlign, 0, &phys) != 0) return nullptr;
    const uint64_t va = take_range(len);
    void* p = (void*)va;
    if (!va || sceKernelMapDirectMemory(&p, len, kCpuRW, kFixed, phys, kAlign) != 0 || (uint64_t)p != va) {
        if (va) give_range(va, len);
        sceKernelReleaseDirectMemory(phys, len);
        return nullptr;
    }
    if (!table_put(va, len, phys)) {
        sceKernelMunmap(p, len);
        void* r = p;
        sceKernelReserveVirtualRange(&r, len, kFixed | kNoOverwrite, 0);
        give_range(va, len);
        sceKernelReleaseDirectMemory(phys, len);
        return nullptr;
    }
    g_bytes.fetch_add(len, std::memory_order_relaxed);
    return p;
}
void* arena_map(size_t want) {
    lock();
    void* p = arena_map_locked(want);
    unlock();
    return p;
}

// true when addr was one of ours (then it is released here)
bool arena_unmap_locked(void* addr) {
    if (!g_arena_ok) return false;
    const uint64_t a = (uint64_t)addr;
    if (a < g_base || a >= g_end) return false;
    Map* m = table_find(a);
    if (!m) return true;                        // inside the arena but not a mapping start: musl never does this; ignore it
    const Map mm = *m;
    m->len = 1;                                 // deleted
    sceKernelMunmap(addr, mm.len);
    void* r = addr;
    sceKernelReserveVirtualRange(&r, mm.len, kFixed | kNoOverwrite, 0);    // keep the range ours: no hole libc could land in
    sceKernelReleaseDirectMemory(mm.phys, mm.len);
    give_range(mm.addr, mm.len);
    g_bytes.fetch_sub(mm.len, std::memory_order_relaxed);
    return true;
}
bool arena_unmap(void* addr) {
    lock();
    const bool ours = arena_unmap_locked(addr);
    unlock();
    return ours;
}

}  // namespace

extern "C" {

void* __mmap(void* addr, size_t len, int prot, int flags, int fd, off_t off) {
    if (!addr && fd == -1 && off == 0 && (prot & 3) == 3)
        if (void* p = arena_map(len)) return p;
    return mmap(addr, len, prot, flags, fd, off);
}
void* mmap64(void* addr, size_t len, int prot, int flags, int fd, off_t off) { return __mmap(addr, len, prot, flags, fd, off); }

int __munmap(void* addr, size_t len) {
    if (arena_unmap(addr)) return 0;
    return munmap(addr, len);
}

uint64_t nxw_host_heap_bytes(void) { return g_bytes.load(std::memory_order_relaxed); }

}  // extern "C"
