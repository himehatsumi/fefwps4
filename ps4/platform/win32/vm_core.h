// Win32 virtual-memory tracker on top of a 16 KiB-block backend (PS4 direct memory, or a mock for the host tests).
// Platform independent: no windows.h, no PS4 headers. All policy lives here:
//   - guest/Win32 pages are 4 KiB, the host maps and protects 16 KiB blocks; state is kept per 4 KiB page, backing per 16 KiB block
//     across allocations (two allocations can share a block);
//   - MEM_COMMIT only marks pages; a block gets physical memory on its first touch (fault()), zeroed, with the union of the
//     logical protections of its committed pages, EXEC stripped (guest code never runs natively);
//   - the fault path never allocates: every container entry it needs was created by alloc()/protect() beforehand.
#pragma once
#include <stdint.h>

#include <atomic>
#include <map>
#include <mutex>

#include "vm_api.h"

namespace nxw {

constexpr uint64_t kVmPage = 4096;                 // guest (Win32) page
constexpr uint64_t kVmBlock = 16384;               // host page / mapping unit
constexpr uint64_t kVmGranule = 65536;             // Win32 allocation granularity
constexpr uint64_t kVmMaxVa = 0x800000000000ull;   // 47-bit user space, as on Windows (the console maps reliably up to 0x80_0000_0000, Gate B)

// Win32 numeric values (own copies: this file must not need windows.h)
namespace w32 {
constexpr uint32_t kPAGE_NOACCESS = 0x01, kPAGE_READONLY = 0x02, kPAGE_READWRITE = 0x04, kPAGE_WRITECOPY = 0x08, kPAGE_EXECUTE = 0x10,
                   kPAGE_EXECUTE_READ = 0x20, kPAGE_EXECUTE_READWRITE = 0x40, kPAGE_EXECUTE_WRITECOPY = 0x80, kPAGE_GUARD = 0x100,
                   kPAGE_NOCACHE = 0x200, kPAGE_WRITECOMBINE = 0x400;
constexpr uint32_t kMEM_COMMIT = 0x1000, kMEM_RESERVE = 0x2000, kMEM_DECOMMIT = 0x4000, kMEM_RELEASE = 0x8000, kMEM_FREE = 0x10000,
                   kMEM_PRIVATE = 0x20000, kMEM_RESET = 0x80000, kMEM_TOP_DOWN = 0x100000;
constexpr uint32_t kERROR_NOT_ENOUGH_MEMORY = 8, kERROR_INVALID_PARAMETER = 87, kERROR_INVALID_ADDRESS = 487;
}  // namespace w32

// Host protection bits (equal to the Orbis CPU_READ / CPU_WRITE bits).
constexpr int kHostNone = 0, kHostR = 1, kHostRW = 3;

// Base protection (flag bits PAGE_GUARD/NOCACHE/WRITECOMBINE stripped); 0 when it is not one valid Win32 protection.
uint32_t vm_base_protect(uint32_t p);
// Host protection a logical protection asks for, EXEC stripped.
int vm_host_prot(uint32_t base_protect);

// The memory a backend manages. All addresses are guest virtual addresses; blocks are 16 KiB. Calls come with the tracker lock held.
struct VmBackend {
    virtual ~VmBackend() {}
    // Reserve [addr, addr+len) (fixed; len is a multiple of 16 KiB), or anywhere (addr == 0, 64 KiB aligned). False when taken.
    virtual bool reserve(uint64_t addr, uint64_t len, uint64_t* out) = 0;
    virtual void unreserve(uint64_t addr, uint64_t len) = 0;
    // A 16 KiB physical block (contents undefined). False when the pool is exhausted.
    virtual bool alloc_phys_block(uint32_t* id) = 0;
    virtual void free_phys_block(uint32_t id) = 0;
    // Map a physical block at a reserved block; prot is kHostNone/kHostR/kHostRW (kHostNone: mapped, no access).
    virtual bool map_block(uint64_t va, uint32_t id, int prot) = 0;
    // Remove the mapping and leave the 16 KiB reserved.
    virtual void unmap_block(uint64_t va) = 0;
    virtual bool protect_block(uint64_t va, int prot) = 0;
    // Zero guest memory that is mapped writable right now.
    virtual void zero(uint64_t va, uint64_t len) = 0;
    // Map a physical block at va already zeroed, with prot. Other threads may touch va the moment it is mapped (a block shares 16 KiB
    // with other pages), so a backend that can should zero the block before it becomes visible: mapping it read-write and zeroing it
    // afterwards wipes a store another thread makes in between. This default does exactly that and is for the mock only.
    virtual bool map_fresh_block(uint64_t va, uint32_t id, int prot) {
        if (!map_block(va, id, kHostRW)) return false;
        zero(va, kVmBlock);
        return prot == kHostRW || protect_block(va, prot);
    }
    virtual uint64_t pool_bytes() = 0;     // physical bytes the pool owns (for stats)
};

struct VmQuery {
    uint64_t base, alloc_base, region_size;
    uint32_t alloc_protect, state, protect, type;     // Win32 values (MEM_*, PAGE_*)
};

enum class VmFault { Backed, AlreadyBacked, NotMine, OutOfMemory, MapFailed, Reentry };
struct VmFaultResult {
    VmFault kind;
    int host_prot;       // AlreadyBacked: protection of the block now
};

struct VmPeek {          // what the tracker knows about one address, for the crash log and the fault heuristics
    bool known;          // false: could not take the lock
    uint32_t state;      // MEM_FREE / MEM_RESERVE / MEM_COMMIT
    uint32_t protect;
    bool backed;
    int host_prot;
    uint64_t alloc_base;
};

class VmTracker {
public:
    explicit VmTracker(VmBackend* b);

    // VirtualAlloc / VirtualFree / VirtualProtect / VirtualQuery. On failure `*err` holds the Win32 error code.
    uint64_t alloc(uint64_t addr, uint64_t size, uint32_t type, uint32_t protect, uint32_t* err);
    bool free(uint64_t addr, uint64_t size, uint32_t type, uint32_t* err);
    bool protect(uint64_t addr, uint64_t size, uint32_t new_protect, uint32_t* old_protect, uint32_t* err);
    bool query(uint64_t addr, VmQuery* out);

    // IsBadReadPtr / IsBadWritePtr: every page committed and the logical protection allows the access. Never touches the memory.
    bool access_ok(uint64_t addr, uint64_t len, bool write);

    // The fault handler's entry: back the block under `addr` when it is committed, unbacked and has a non-empty protection.
    VmFaultResult fault(uint64_t addr);
    // Back every block of [addr, addr+len) that can be (no fault needed). Returns the number of blocks it could not back.
    int prebind(uint64_t addr, uint64_t len);
    VmPeek peek(uint64_t addr, bool wait);

    NxwVmStats stats();
    bool owned_by_this_thread() const;
    void count_leaked_stack() { leaked_stacks_.fetch_add(1); }

private:
    struct Alloc {
        uint64_t base, end;          // 4 KiB aligned, [base, end)
        uint32_t protect;            // initial protection (normalized)
    };
    struct Block {
        uint8_t prot[4];             // per 4 KiB page: 0 = not committed, else the logical base protection
        uint8_t host;                // host protection of the mapping (when backed)
        bool backed;
        uint32_t phys;
    };
    using Allocs = std::map<uint64_t, Alloc>;
    using Blocks = std::map<uint64_t, Block>;

    const Alloc* find_alloc(uint64_t a) const;
    bool commit_range(uint64_t s, uint64_t e, uint8_t prot);
    void decommit_range(uint64_t s, uint64_t e);
    void unback(Blocks::iterator it);
    static int merged(const Block& b);
    static bool is_committed(const Block* b, uint64_t page) { return b && b->prot[(page >> 12) & 3] != 0; }
    bool reserve_hull(uint64_t s, uint64_t e, uint64_t* out_base, bool anywhere);
    void unreserve_hull(const Alloc& a);
    void hull_of(uint64_t s, uint64_t e, const Alloc* self, uint64_t* hs, uint64_t* he) const;
    void set_host(Block& b, uint64_t va, int host);
    bool back_block(uint64_t bi, Blocks::iterator it, VmFaultResult* r);

    VmBackend* be_;
    std::mutex mu_;
    std::atomic<const void*> owner_{nullptr};
    Allocs allocs_;
    Blocks blocks_;
    uint64_t reserved_ = 0, blocks_backed_ = 0, faults_ = 0;
    std::atomic<uint64_t> leaked_stacks_{0};
    friend struct VmLock;
};

// Test and fatal-path hook: called with a one-line message before the process aborts on an unrecoverable VM error.
void vm_set_fatal_hook(void (*hook)(const char* msg));
[[noreturn]] void vm_fatal(const char* msg);

}  // namespace nxw
