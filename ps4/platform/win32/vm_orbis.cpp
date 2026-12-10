// Orbis backend of the VM tracker: PS4 direct memory. The only file of the VM layer that calls the console's kernel.
// Facts it relies on (docs/GATES.md, Gate B and probe v2): the host page is 16 KiB; sceKernelReserveVirtualRange and
// sceKernelMapDirectMemory work at fixed addresses up to 0x80_0000_0000; plain FIXED maps over our own reservation (FIXED|NO_OVERWRITE
// does not); 16 KiB maps cost about 8 us.
#include <stdio.h>
#include <string.h>

#include <vector>

#include <orbis/libkernel.h>

#include "vm_api.h"
#include "vm_internal.h"

namespace nxw {
namespace {

constexpr int kFixed = 0x10, kNoOverwrite = 0x80;             // SCE_KERNEL_MAP_FIXED, NO_OVERWRITE (probe2)
constexpr uint64_t kChunkBytes = 64ull << 20;                 // the pool grows by this much per kernel call
constexpr uint64_t kDmemAlign = 64 * 1024;
constexpr uint64_t kKeepFree = 64ull << 20;                   // default cap: everything available minus this
constexpr unsigned kChunkShift = 12;                          // a 64 MiB chunk holds 4096 blocks: id = chunk << 12 | block
constexpr size_t kMaxChunks = 128;

// The OpenOrbis header declares this with the wrong parameter types (see ps4/common/sysmem.cpp).
typedef int (*AvailDmemFn)(int64_t start, int64_t end, size_t align, int64_t* physOut, size_t* sizeOut);

uint64_t g_cap_request = 0;                                   // nxw_vm_set_pool_cap

class OrbisBackend : public VmBackend {
public:
    OrbisBackend() {
        total_ = (uint64_t)sceKernelGetDirectMemorySize();
        uint64_t cap = g_cap_request;
        if (!cap) {
            int64_t phys = 0;
            size_t sz = 0;
            const int rc = ((AvailDmemFn)&sceKernelAvailableDirectMemorySize)(0, (int64_t)total_, kDmemAlign, &phys, &sz);
            cap = rc == 0 && sz > kKeepFree ? sz - kKeepFree : 0;
        }
        if (cap > (kMaxChunks - 1) * kChunkBytes) cap = (kMaxChunks - 1) * kChunkBytes;
        cap_ = cap & ~(kDmemAlign - 1);
        // The fault path must not allocate (it may run while malloc holds its lock): size the free list for the whole cap now.
        free_.reserve((size_t)(cap_ / kVmBlock) + 1);
    }

    bool reserve(uint64_t addr, uint64_t len, uint64_t* out) override {
        void* p = (void*)addr;
        const int rc = addr ? sceKernelReserveVirtualRange(&p, len, kFixed | kNoOverwrite, 0)
                            : sceKernelReserveVirtualRange(&p, len, 0, kVmGranule);
        if (rc != 0) return false;
        *out = (uint64_t)p;
        return true;
    }
    void unreserve(uint64_t addr, uint64_t len) override { sceKernelMunmap((void*)addr, len); }

    bool alloc_phys_block(uint32_t* id) override {
        if (free_.empty() && !grow()) return false;           // the one kernel call the fault path may make
        *id = free_.back();
        free_.pop_back();
        return true;
    }
    void free_phys_block(uint32_t id) override {
        if (free_.size() >= free_.capacity()) vm_fatal("direct-memory free list overflow");   // cannot happen: sized for the cap
        free_.push_back(id);
    }

    bool map_block(uint64_t va, uint32_t id, int prot) override {
        void* p = (void*)va;
        if (sceKernelMapDirectMemory(&p, kVmBlock, kHostRW, kFixed, phys_off(id), kVmBlock) != 0) return false;   // FIXED over our own reservation
        if (prot != kHostRW) sceKernelMprotect((void*)va, kVmBlock, prot);
        return true;
    }
    void unmap_block(uint64_t va) override {
        sceKernelMunmap((void*)va, kVmBlock);
        void* p = (void*)va;                                   // never leave a hole libc could land in
        if (sceKernelReserveVirtualRange(&p, kVmBlock, kFixed | kNoOverwrite, 0) != 0) {
            fprintf(stderr, "[vm] could not re-reserve 0x%llx after unmapping it\n", (unsigned long long)va);
        }
    }
    bool protect_block(uint64_t va, int prot) override { return sceKernelMprotect((void*)va, kVmBlock, prot) == 0; }
    void zero(uint64_t va, uint64_t len) override { memset((void*)va, 0, (size_t)len); }
    // Zero the physical block through a private alias first, then map it at va: the block is never visible to other threads with
    // stale contents, and a store they make the moment it appears is not wiped (the old map-then-memset order did that).
    bool map_fresh_block(uint64_t va, uint32_t id, int prot) override {
        if (!scratch_ && !scratch_failed_) {
            void* p = nullptr;
            if (sceKernelReserveVirtualRange(&p, kVmBlock, 0, kVmBlock) == 0) scratch_ = (uint64_t)p;
            else scratch_failed_ = true;
        }
        if (scratch_) {
            void* p = (void*)scratch_;
            if (sceKernelMapDirectMemory(&p, kVmBlock, kHostRW, kFixed, phys_off(id), kVmBlock) == 0) {
                memset(p, 0, kVmBlock);
                return map_block(va, id, prot);
            }
            scratch_failed_ = true;
            scratch_ = 0;
            fprintf(stderr, "[vm] scratch alias map failed: zeroing blocks in place (racy)\n");
        }
        return VmBackend::map_fresh_block(va, id, prot);
    }
    uint64_t pool_bytes() override { return pool_; }

private:
    int64_t phys_off(uint32_t id) const {
        return chunk_off_[id >> kChunkShift] + (int64_t)(id & ((1u << kChunkShift) - 1)) * (int64_t)kVmBlock;
    }
    bool grow() {
        if (nchunks_ >= kMaxChunks || pool_ >= cap_) return false;
        uint64_t len = cap_ - pool_;
        if (len > kChunkBytes) len = kChunkBytes;
        len &= ~(kDmemAlign - 1);
        if (len < kDmemAlign) return false;
        int64_t off = 0;
        if (sceKernelAllocateDirectMemory(0, (int64_t)total_, len, kDmemAlign, 0, &off) != 0) {
            cap_ = pool_;                                      // the kernel has no more: this is the cap now
            return false;
        }
        chunk_off_[nchunks_] = off;
        const uint32_t blocks = (uint32_t)(len / kVmBlock);
        for (uint32_t k = blocks; k-- > 0;) free_.push_back(((uint32_t)nchunks_ << kChunkShift) | k);   // pops come out ascending
        nchunks_++;
        pool_ += len;
        return true;
    }

    uint64_t total_ = 0, cap_ = 0, pool_ = 0;
    size_t nchunks_ = 0;
    int64_t chunk_off_[kMaxChunks] = {};
    std::vector<uint32_t> free_;
    uint64_t scratch_ = 0;                                    // 16 KiB of our own address space for map_fresh_block
    bool scratch_failed_ = false;
};

}  // namespace

VmBackend* make_orbis_backend() { return new OrbisBackend; }

}  // namespace nxw

extern "C" void nxw_vm_set_pool_cap(uint64_t bytes) { nxw::g_cap_request = bytes; }
