// A mock VmBackend for host tests: a sparse simulated address space and a fake map table, no real memory is mapped. Every physical block
// owns a real 16 KiB buffer (filled with 0xAA when new and when freed, so a missing zeroing shows up as a wrong read).
// Header only: not compiled into the PS4 build.
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <iterator>
#include <map>
#include <vector>

#include "vm_core.h"

namespace nxw {

class MockBackend : public VmBackend {
public:
    explicit MockBackend(uint32_t pool_blocks) : data_(pool_blocks, std::vector<uint8_t>(kVmBlock, 0xAA)), taken_(pool_blocks, false) {
        for (uint32_t i = pool_blocks; i-- > 0;) free_.push_back(i);
    }

    // ---- VmBackend ----
    bool reserve(uint64_t addr, uint64_t len, uint64_t* out) override {
        if (len == 0 || (len & (kVmBlock - 1))) bad("reserve: length not a multiple of 16 KiB");
        if (addr == 0) {
            addr = next_;
            while (overlaps(addr, len)) addr += kVmGranule;
            next_ = (addr + len + kVmGranule - 1) & ~(kVmGranule - 1);
        } else {
            if (addr & (kVmBlock - 1)) bad("reserve: address not 16 KiB aligned");
            if (overlaps(addr, len)) return false;
        }
        res_[addr] = addr + len;
        *out = addr;
        reserves++;
        return true;
    }
    void unreserve(uint64_t addr, uint64_t len) override {
        const uint64_t end = addr + len;
        for (uint64_t va = addr; va < end; va += kVmBlock)
            if (maps_.count(va)) bad("unreserve over a mapped block");
        for (uint64_t cur = addr; cur < end;) {          // the range may span several reservations made earlier
            auto it = res_.upper_bound(cur);
            if (it == res_.begin()) bad("unreserve of an unreserved range");
            --it;
            if (it->second <= cur) bad("unreserve of a range that is not (wholly) reserved");
            const uint64_t s = it->first, e = it->second;
            const uint64_t cut = e < end ? e : end;
            res_.erase(it);
            if (s < cur) res_[s] = cur;
            if (cut < e) res_[cut] = e;
            cur = cut;
        }
        unreserves++;
    }
    bool alloc_phys_block(uint32_t* id) override {
        if (free_.empty()) return false;
        *id = free_.back();
        free_.pop_back();
        taken_[*id] = true;
        return true;
    }
    void free_phys_block(uint32_t id) override {
        if (id >= taken_.size() || !taken_[id]) bad("free_phys_block of a block not allocated");
        for (auto& m : maps_)
            if (m.second.first == id) bad("free_phys_block of a mapped block");
        taken_[id] = false;
        memset(data_[id].data(), 0xAA, kVmBlock);
        free_.push_back(id);
    }
    bool map_block(uint64_t va, uint32_t id, int prot) override {
        if (va & (kVmBlock - 1)) bad("map_block: unaligned");
        if (!is_reserved(va)) bad("map_block outside a reservation");
        if (maps_.count(va)) bad("map_block over a mapped block");
        for (auto& m : maps_)
            if (m.second.first == id) bad("physical block mapped twice");
        maps_[va] = {id, prot};
        return true;
    }
    void unmap_block(uint64_t va) override {
        if (!maps_.erase(va)) bad("unmap_block of an unmapped block");
        if (!is_reserved(va)) bad("unmap left the block unreserved");
    }
    bool protect_block(uint64_t va, int prot) override {
        auto it = maps_.find(va);
        if (it == maps_.end()) bad("protect_block of an unmapped block");
        it->second.second = prot;
        return true;
    }
    void zero(uint64_t va, uint64_t len) override {
        auto it = maps_.find(va & ~(kVmBlock - 1));
        if (it == maps_.end()) bad("zero on an unmapped block");
        if (it->second.second != kHostRW) bad("zero on a block that is not mapped read-write");
        memset(&data_[it->second.first][va & (kVmBlock - 1)], 0, len);
        zeroed_bytes += len;
    }
    uint64_t pool_bytes() override { return (uint64_t)data_.size() * kVmBlock; }

    // ---- test access ----
    uint8_t* ptr(uint64_t va) {         // the byte behind a guest address, whatever the protection; null when not mapped
        auto it = maps_.find(va & ~(kVmBlock - 1));
        return it == maps_.end() ? nullptr : &data_[it->second.first][va & (kVmBlock - 1)];
    }
    int prot_of(uint64_t va) const {    // -1: not mapped
        auto it = maps_.find(va & ~(kVmBlock - 1));
        return it == maps_.end() ? -1 : it->second.second;
    }
    size_t mapped_blocks() const { return maps_.size(); }
    size_t free_phys() const { return free_.size(); }
    bool is_reserved(uint64_t va) const {
        auto it = res_.upper_bound(va);
        if (it == res_.begin()) return false;
        --it;
        return va < it->second;
    }
    size_t reserved_ranges() const { return res_.size(); }
    uint64_t reserved_total() const {
        uint64_t t = 0;
        for (auto& r : res_) t += r.second - r.first;
        return t;
    }

    uint64_t zeroed_bytes = 0, reserves = 0, unreserves = 0;

private:
    bool overlaps(uint64_t addr, uint64_t len) const {
        auto it = res_.upper_bound(addr);
        if (it != res_.begin() && std::prev(it)->second > addr) return true;
        return it != res_.end() && it->first < addr + len;
    }
    [[noreturn]] static void bad(const char* msg) {
        fprintf(stderr, "MockBackend contract violation: %s\n", msg);
        abort();
    }

    std::vector<std::vector<uint8_t>> data_;
    std::vector<bool> taken_;
    std::vector<uint32_t> free_;
    std::map<uint64_t, uint64_t> res_;                              // reserved [start, end)
    std::map<uint64_t, std::pair<uint32_t, int>> maps_;             // block va -> (phys, host prot)
    uint64_t next_ = 0x100000000ull;
};

}  // namespace nxw
