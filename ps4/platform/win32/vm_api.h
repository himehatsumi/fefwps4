// The VM layer's C interface: plain types only, safe to include from any TU (game main, tests, the shim).
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NxwVmStats {
    uint64_t phys_bytes_in_use;   // direct memory backing guest blocks right now (blocks_backed * 16 KiB)
    uint64_t pool_bytes;          // direct memory the pool has taken from the kernel so far
    uint64_t blocks_backed;       // 16 KiB host blocks with a physical block mapped
    uint64_t faults_served;       // lazy-backing faults served (a block backed from the fault handler)
    uint64_t reserved_bytes;      // sum of all live VirtualAlloc reservations
    uint64_t leaked_stacks;       // thread stacks not freed (see thread.cpp)
} NxwVmStats;

void nxw_vm_stats(NxwVmStats* out);
// Cap of the physical pool in bytes (default: all available direct memory minus 64 MiB). Call before the first VirtualAlloc.
void nxw_vm_set_pool_cap(uint64_t bytes);
// Back [addr, addr+len) now (as if each of its 16 KiB blocks had faulted). Used for the top of a new thread stack, which is touched
// before the thread has an alternate signal stack. Returns 0 when every block that can be backed is.
int nxw_vm_prebind(void* addr, size_t len);
// Gives the calling thread an alternate signal stack (64 KiB) so a fault on a lazily backed stack can be handled. Safe to call twice.
void nxw_thread_prepare(void);
// Describes the calling thread's alternate signal stack as the kernel reports it ("sigaltstack rc=0 sp=0x.. size=.. flags=.."), for the
// first-boot log.
void nxw_thread_altstack_report(char* out, size_t n);

// A lazily backed thread stack: `bytes` (rounded up to 16 KiB) of read-write memory above a 16 KiB no-access guard block, its top
// 64 KiB backed at once. Returns the lowest usable address (what pthread_attr_setstack wants) or NULL.
void* nxw_stack_alloc(size_t bytes);
// Releases a stack from nxw_stack_alloc. Never while a thread still runs on it.
void nxw_stack_free(void* usable_base);
// Counts a stack that was not freed (thread.cpp leaks the stacks of detached threads).
void nxw_stack_leaked(void);

#ifdef __cplusplus
}
#endif
