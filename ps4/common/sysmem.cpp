#include "fw_common.h"
#include <orbis/libkernel.h>

// The OpenOrbis header declares this with the wrong parameter types; call it with the real ones.
typedef int (*AvailDmemFn)(int64_t start, int64_t end, size_t align, int64_t* physOut, size_t* sizeOut);

uint64_t dm_total() { return (uint64_t)sceKernelGetDirectMemorySize(); }

uint64_t dm_available_largest() {
    int64_t phys = 0; size_t sz = 0;
    int rc = ((AvailDmemFn)&sceKernelAvailableDirectMemorySize)(0, (int64_t)dm_total(), FW_DMEM_ALIGN, &phys, &sz);
    return rc == 0 ? sz : 0;
}
