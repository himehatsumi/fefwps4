// Win32 virtual-memory tracker (see vm_core.h). Platform independent.
#include "vm_core.h"

#include <stdio.h>
#include <stdlib.h>

#include <iterator>

namespace nxw {

namespace {

#if defined(__FreeBSD__)
#define NXW_TLS_IE __attribute__((tls_model("initial-exec")))     // no __tls_get_addr call inside a signal handler
#else
#define NXW_TLS_IE
#endif
thread_local char t_owner_tag NXW_TLS_IE;

void (*g_fatal_hook)(const char*) = nullptr;

constexpr uint64_t down4k(uint64_t v) { return v & ~(kVmPage - 1); }
constexpr uint64_t up4k(uint64_t v) { return (v + kVmPage - 1) & ~(kVmPage - 1); }
constexpr uint64_t down16k(uint64_t v) { return v & ~(kVmBlock - 1); }
constexpr uint64_t up16k(uint64_t v) { return (v + kVmBlock - 1) & ~(kVmBlock - 1); }

bool prot_writable(uint32_t p) { return vm_host_prot(p) == kHostRW; }

}  // namespace

void vm_set_fatal_hook(void (*hook)(const char*)) { g_fatal_hook = hook; }

void vm_fatal(const char* msg) {
    if (g_fatal_hook) g_fatal_hook(msg);
    fprintf(stderr, "[vm] fatal: %s\n", msg);
    fflush(stderr);
    abort();
}

uint32_t vm_base_protect(uint32_t p) {
    p &= ~(w32::kPAGE_GUARD | w32::kPAGE_NOCACHE | w32::kPAGE_WRITECOMBINE);
    switch (p) {
        case w32::kPAGE_NOACCESS: case w32::kPAGE_READONLY: case w32::kPAGE_READWRITE: case w32::kPAGE_WRITECOPY: case w32::kPAGE_EXECUTE:
        case w32::kPAGE_EXECUTE_READ: case w32::kPAGE_EXECUTE_READWRITE: case w32::kPAGE_EXECUTE_WRITECOPY:
            return p;
        default:
            return 0;
    }
}

int vm_host_prot(uint32_t p) {
    switch (p) {
        case w32::kPAGE_READONLY: case w32::kPAGE_EXECUTE: case w32::kPAGE_EXECUTE_READ:
            return kHostR;
        case w32::kPAGE_READWRITE: case w32::kPAGE_WRITECOPY: case w32::kPAGE_EXECUTE_READWRITE: case w32::kPAGE_EXECUTE_WRITECOPY:
            return kHostRW;
        default:
            return kHostNone;
    }
}

struct VmLock {
    VmTracker& t;
    explicit VmLock(VmTracker& tr) : t(tr) {
        t.mu_.lock();
        t.owner_.store(&t_owner_tag);
    }
    ~VmLock() {
        t.owner_.store(nullptr);
        t.mu_.unlock();
    }
};

VmTracker::VmTracker(VmBackend* b) : be_(b) {}

bool VmTracker::owned_by_this_thread() const { return owner_.load() == &t_owner_tag; }

const VmTracker::Alloc* VmTracker::find_alloc(uint64_t a) const {
    auto it = allocs_.upper_bound(a);
    if (it == allocs_.begin()) return nullptr;
    --it;
    return a < it->second.end ? &it->second : nullptr;
}

int VmTracker::merged(const Block& b) {
    int m = kHostNone;
    for (int i = 0; i < 4; i++)
        if (b.prot[i]) m |= vm_host_prot(b.prot[i]);
    return m;
}

void VmTracker::set_host(Block& b, uint64_t va, int host) {
    if (b.host == host) return;
    if (!be_->protect_block(va, host)) vm_fatal("protect_block failed");
    b.host = (uint8_t)host;
}

void VmTracker::unback(Blocks::iterator it) {
    Block& b = it->second;
    if (!b.backed) return;
    be_->unmap_block(it->first * kVmBlock);
    be_->free_phys_block(b.phys);
    b.backed = false;
    blocks_backed_--;
}

// [hs, he): the 16 KiB blocks this allocation owns at the backend: its hull minus a first/last block shared with a neighbour.
void VmTracker::hull_of(uint64_t s, uint64_t e, const Alloc* self, uint64_t* hs, uint64_t* he) const {
    uint64_t a = down16k(s), b = up16k(e);
    auto it = allocs_.lower_bound(s);
    if (it != allocs_.begin()) {
        auto pred = std::prev(it);
        if (&pred->second != self && pred->second.end > a) a += kVmBlock;
    }
    auto sc = allocs_.lower_bound(e);
    if (sc != allocs_.end() && &sc->second != self && sc->first < b) b -= kVmBlock;
    if (a >= b) a = b = 0;
    *hs = a;
    *he = b;
}

void VmTracker::unreserve_hull(const Alloc& a) {
    uint64_t hs, he;
    hull_of(a.base, a.end, &a, &hs, &he);
    if (he > hs) be_->unreserve(hs, he - hs);
}

bool VmTracker::commit_range(uint64_t s, uint64_t e, uint8_t prot) {
    for (uint64_t bi = s >> 14; bi <= (e - 1) >> 14; ++bi) {
        Block& b = blocks_.try_emplace(bi).first->second;
        const uint64_t va = bi * kVmBlock;
        unsigned zero_mask = 0;
        for (int i = 0; i < 4; i++) {
            const uint64_t pa = va + (uint64_t)i * kVmPage;
            if (pa < s || pa >= e) continue;
            if (!b.prot[i]) zero_mask |= 1u << i;      // a page that was committed already keeps its contents (Windows)
            b.prot[i] = prot;
        }
        if (!b.backed) continue;
        if (zero_mask) {                               // decommitted -> committed while the block lives on: the page reads zero
            if (b.host != kHostRW) {
                if (!be_->protect_block(va, kHostRW)) vm_fatal("protect_block failed");
                b.host = kHostRW;
            }
            for (int i = 0; i < 4; i++)
                if (zero_mask & (1u << i)) be_->zero(va + (uint64_t)i * kVmPage, kVmPage);
        }
        set_host(b, va, merged(b));
    }
    return true;
}

void VmTracker::decommit_range(uint64_t s, uint64_t e) {
    if (e <= s) return;
    const uint64_t last = (e - 1) >> 14;
    for (auto it = blocks_.lower_bound(s >> 14); it != blocks_.end() && it->first <= last;) {
        Block& b = it->second;
        const uint64_t va = it->first * kVmBlock;
        for (int i = 0; i < 4; i++) {
            const uint64_t pa = va + (uint64_t)i * kVmPage;
            if (pa >= s && pa < e) b.prot[i] = 0;
        }
        if (!(b.prot[0] | b.prot[1] | b.prot[2] | b.prot[3])) {
            auto next = std::next(it);
            unback(it);
            blocks_.erase(it);
            it = next;
        } else {
            if (b.backed) set_host(b, va, merged(b));
            ++it;
        }
    }
}

uint64_t VmTracker::alloc(uint64_t addr, uint64_t size, uint32_t type, uint32_t protect, uint32_t* err) {
    *err = 0;
    const bool res = (type & w32::kMEM_RESERVE) != 0, com = (type & w32::kMEM_COMMIT) != 0;
    const uint32_t bp = vm_base_protect(protect);
    if ((!res && !com) || size == 0 || size > kVmMaxVa || !bp) {
        *err = w32::kERROR_INVALID_PARAMETER;
        return 0;
    }
    VmLock lk(*this);
    if (addr == 0 || res) {
        Alloc a{};
        a.protect = bp;
        if (addr == 0) {
            const uint64_t len = up4k(size);
            uint64_t out = 0;
            if (!be_->reserve(0, up16k(len), &out)) {
                *err = w32::kERROR_NOT_ENOUGH_MEMORY;
                return 0;
            }
            a.base = out;
            a.end = out + len;
        } else {
            const uint64_t s = down4k(addr), e = up4k(addr + size);
            if (e < s || e > kVmMaxVa || s >= kVmMaxVa) {
                *err = w32::kERROR_INVALID_ADDRESS;
                return 0;
            }
            const Alloc* over = find_alloc(s);
            auto nx = allocs_.lower_bound(s);
            if (over || (nx != allocs_.end() && nx->first < e)) {          // an occupied range
                *err = w32::kERROR_INVALID_ADDRESS;
                return 0;
            }
            uint64_t hs, he;
            hull_of(s, e, nullptr, &hs, &he);
            uint64_t out = 0;
            if (he > hs && !be_->reserve(hs, he - hs, &out)) {
                *err = w32::kERROR_INVALID_ADDRESS;
                return 0;
            }
            a.base = s;
            a.end = e;
        }
        allocs_[a.base] = a;
        reserved_ += a.end - a.base;
        if (com) commit_range(a.base, a.end, (uint8_t)bp);
        return a.base;
    }
    const uint64_t s = down4k(addr), e = up4k(addr + size);
    const Alloc* a = find_alloc(s);
    if (!a || e < s || e > a->end) {
        *err = w32::kERROR_INVALID_ADDRESS;
        return 0;
    }
    commit_range(s, e, (uint8_t)bp);
    return s;
}

bool VmTracker::free(uint64_t addr, uint64_t size, uint32_t type, uint32_t* err) {
    *err = 0;
    const bool rel = (type & w32::kMEM_RELEASE) != 0, dec = (type & w32::kMEM_DECOMMIT) != 0;
    if (rel == dec || (rel && size != 0)) {
        *err = w32::kERROR_INVALID_PARAMETER;
        return false;
    }
    VmLock lk(*this);
    if (rel) {
        auto it = allocs_.find(addr);
        if (it == allocs_.end()) {
            *err = w32::kERROR_INVALID_ADDRESS;
            return false;
        }
        const Alloc a = it->second;
        decommit_range(a.base, a.end);
        unreserve_hull(a);                              // needs the allocation still listed to tell its neighbours apart
        reserved_ -= a.end - a.base;
        allocs_.erase(it);
        return true;
    }
    uint64_t s, e;
    const Alloc* a;
    if (size == 0) {
        auto it = allocs_.find(addr);
        if (it == allocs_.end()) {
            *err = w32::kERROR_INVALID_PARAMETER;
            return false;
        }
        a = &it->second;
        s = a->base;
        e = a->end;
    } else {
        s = down4k(addr);
        e = up4k(addr + size);
        a = find_alloc(s);
        if (!a || e < s || e > a->end) {
            *err = w32::kERROR_INVALID_ADDRESS;
            return false;
        }
    }
    decommit_range(s, e);
    return true;
}

bool VmTracker::protect(uint64_t addr, uint64_t size, uint32_t newp, uint32_t* oldp, uint32_t* err) {
    *err = 0;
    const uint32_t bp = vm_base_protect(newp);
    if (size == 0 || !bp) {
        *err = w32::kERROR_INVALID_PARAMETER;
        return false;
    }
    const uint64_t s = down4k(addr), e = up4k(addr + size);
    if (e < s || e > kVmMaxVa) {
        *err = w32::kERROR_INVALID_ADDRESS;
        return false;
    }
    VmLock lk(*this);
    for (uint64_t p = s; p < e; p += kVmPage) {                      // every page committed, or nothing changes
        auto it = blocks_.find(p >> 14);
        if (it == blocks_.end() || !it->second.prot[(p >> 12) & 3]) {
            *err = w32::kERROR_INVALID_ADDRESS;
            return false;
        }
    }
    if (oldp) *oldp = blocks_.find(s >> 14)->second.prot[(s >> 12) & 3];
    for (uint64_t bi = s >> 14; bi <= (e - 1) >> 14; ++bi) {
        Block& b = blocks_.find(bi)->second;
        const uint64_t va = bi * kVmBlock;
        for (int i = 0; i < 4; i++) {
            const uint64_t pa = va + (uint64_t)i * kVmPage;
            if (pa >= s && pa < e) b.prot[i] = (uint8_t)bp;
        }
        if (b.backed) set_host(b, va, merged(b));
    }
    return true;
}

bool VmTracker::query(uint64_t addr, VmQuery* q) {
    if (addr >= kVmMaxVa) return false;
    VmLock lk(*this);
    const uint64_t p0 = down4k(addr);
    *q = VmQuery{};
    q->base = p0;
    const Alloc* a = find_alloc(p0);
    if (!a) {
        auto nx = allocs_.upper_bound(p0);
        q->region_size = (nx == allocs_.end() ? kVmMaxVa : nx->first) - p0;
        q->state = w32::kMEM_FREE;
        return true;
    }
    q->alloc_base = a->base;
    q->alloc_protect = a->protect;
    q->type = w32::kMEM_PRIVATE;
    auto it = blocks_.find(p0 >> 14);
    const uint8_t pr0 = it != blocks_.end() ? it->second.prot[(p0 >> 12) & 3] : 0;
    uint64_t end = a->end;
    if (!pr0) {                                                      // reserved: up to the next committed page of this allocation
        q->state = w32::kMEM_RESERVE;
        for (auto b = blocks_.lower_bound(p0 >> 14); b != blocks_.end() && b->first * kVmBlock < end; ++b) {
            for (int i = 0; i < 4; i++) {
                const uint64_t pa = b->first * kVmBlock + (uint64_t)i * kVmPage;
                if (pa >= p0 && pa < end && b->second.prot[i]) {
                    end = pa;
                    break;
                }
            }
            if (end != a->end) break;
        }
    } else {                                                         // committed: while the protection stays the same
        q->state = w32::kMEM_COMMIT;
        q->protect = pr0;
        end = p0 + kVmPage;
        for (; end < a->end; end += kVmPage) {
            if (it == blocks_.end() || it->first != (end >> 14)) {
                it = blocks_.find(end >> 14);
                if (it == blocks_.end()) break;
            }
            if (it->second.prot[(end >> 12) & 3] != pr0) break;
        }
    }
    q->region_size = end - p0;
    return true;
}

bool VmTracker::access_ok(uint64_t addr, uint64_t len, bool write) {
    if (len == 0) return true;
    if (addr + len < addr) return false;
    VmLock lk(*this);
    for (uint64_t p = down4k(addr); p < addr + len; p += kVmPage) {
        auto it = blocks_.find(p >> 14);
        if (it == blocks_.end()) return false;
        const uint8_t pr = it->second.prot[(p >> 12) & 3];
        if (!pr || vm_host_prot(pr) == kHostNone || (write && !prot_writable(pr))) return false;
    }
    return true;
}

bool VmTracker::back_block(uint64_t bi, Blocks::iterator it, VmFaultResult* r) {
    Block& b = it->second;
    const int m = merged(b);
    if (m == kHostNone) {
        *r = {VmFault::NotMine, 0};
        return false;
    }
    const uint64_t va = bi * kVmBlock;
    uint32_t id = 0;
    if (!be_->alloc_phys_block(&id)) {
        *r = {VmFault::OutOfMemory, 0};
        return false;
    }
    if (!be_->map_block(va, id, kHostRW)) {
        be_->free_phys_block(id);
        *r = {VmFault::MapFailed, 0};
        return false;
    }
    be_->zero(va, kVmBlock);                       // a recycled physical block holds old data
    b.host = kHostRW;
    if (m != kHostRW) {
        if (!be_->protect_block(va, m)) vm_fatal("protect_block failed");
        b.host = (uint8_t)m;
    }
    b.phys = id;
    b.backed = true;
    blocks_backed_++;
    *r = {VmFault::Backed, m};
    return true;
}

VmFaultResult VmTracker::fault(uint64_t addr) {
    if (owner_.load() == &t_owner_tag) return {VmFault::Reentry, 0};
    VmLock lk(*this);
    auto it = blocks_.find(addr >> 14);
    if (it == blocks_.end() || !it->second.prot[(addr >> 12) & 3]) return {VmFault::NotMine, 0};
    if (it->second.backed) return {VmFault::AlreadyBacked, it->second.host};
    VmFaultResult r{};
    if (back_block(addr >> 14, it, &r)) faults_++;
    return r;
}

int VmTracker::prebind(uint64_t addr, uint64_t len) {
    if (len == 0) return 0;
    int missed = 0;
    VmLock lk(*this);
    for (uint64_t bi = addr >> 14; bi <= (addr + len - 1) >> 14; ++bi) {
        auto it = blocks_.find(bi);
        if (it == blocks_.end()) { missed++; continue; }
        if (it->second.backed) continue;
        VmFaultResult r{};
        if (back_block(bi, it, &r)) faults_++;
        else missed++;
    }
    return missed;
}

VmPeek VmTracker::peek(uint64_t addr, bool wait) {
    VmPeek v{};
    if (owned_by_this_thread()) return v;
    if (wait) {
        mu_.lock();
    } else if (!mu_.try_lock()) {
        return v;
    }
    owner_.store(&t_owner_tag);
    v.known = true;
    const Alloc* a = find_alloc(down4k(addr));
    v.state = a ? w32::kMEM_RESERVE : w32::kMEM_FREE;
    v.alloc_base = a ? a->base : 0;
    auto it = blocks_.find(addr >> 14);
    if (a && it != blocks_.end()) {
        const uint8_t pr = it->second.prot[(addr >> 12) & 3];
        if (pr) {
            v.state = w32::kMEM_COMMIT;
            v.protect = pr;
        }
        v.backed = it->second.backed;
        v.host_prot = it->second.backed ? it->second.host : 0;
    }
    owner_.store(nullptr);
    mu_.unlock();
    return v;
}

NxwVmStats VmTracker::stats() {
    NxwVmStats s{};
    VmLock lk(*this);
    s.blocks_backed = blocks_backed_;
    s.phys_bytes_in_use = blocks_backed_ * kVmBlock;
    s.pool_bytes = be_->pool_bytes();
    s.faults_served = faults_;
    s.reserved_bytes = reserved_;
    s.leaked_stacks = leaked_stacks_.load();
    return s;
}

}  // namespace nxw
