// gpu submit: one PM4 WRITE_DATA through sceGnmSubmitCommandBuffers; the GPU should write a label dword.
#include "common.h"
#include "log.h"
#include <string.h>
#include <orbis/libkernel.h>
#include <orbis/GnmDriver.h>

static uint32_t pm4_type3(uint32_t opcode, uint32_t ndw_after_header) {
    return (3u << 30) | ((ndw_after_header - 1) << 16) | (opcode << 8);
}

void test_gpu() {
    Dm d; int ra = 0, rm = 0;
    int r = dm_alloc_map(64 * KIB, FW_DMEM_ALIGN, d, &ra, &rm);
    logf("gpu: 64 KiB WB_ONION CPU+GPU RW: alloc=0x%08x map=0x%08x addr=%p", HEX(ra), HEX(rm), d.addr);
    if (r != 0) return;

    volatile uint32_t* label = (volatile uint32_t*)d.addr;            // offset 0
    uint32_t* cmd = (uint32_t*)((char*)d.addr + 256);                 // command buffer at +256
    memset(d.addr, 0, 64 * KIB);
    uint64_t la = (uint64_t)(uintptr_t)label;
    int n = 0;
    cmd[n++] = pm4_type3(0x37, 4);                    // WRITE_DATA, 4 dwords follow
    cmd[n++] = (5u << 8) | (1u << 20);                // DST_SEL=5 (memory), WR_CONFIRM
    cmd[n++] = (uint32_t)(la & 0xFFFFFFFCu);
    cmd[n++] = (uint32_t)(la >> 32);
    cmd[n++] = 0xC0FFEE01u;
    uint32_t bytes = (uint32_t)(n * 4);
    logf("gpu: label=%p cmdbuf=%p (%u bytes) header=0x%08x ctrl=0x%08x", (void*)label, (void*)cmd, bytes, cmd[0], cmd[1]);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);

    void* dcb[1] = {cmd};
    uint32_t sz[1] = {bytes};
    int rc = sceGnmSubmitCommandBuffers(1, dcb, sz, nullptr, nullptr);
    logf("sceGnmSubmitCommandBuffers rc=0x%08x", HEX(rc));
    rc = sceGnmSubmitDone();
    logf("sceGnmSubmitDone rc=0x%08x", HEX(rc));

    uint64_t t0 = sceKernelGetProcessTime();
    bool seen = false;
    while (sceKernelGetProcessTime() - t0 < 2000000) {
        if (*label == 0xC0FFEE01u) { seen = true; break; }
        sceKernelUsleep(500);
    }
    logf("gpu: label = 0x%08x after %.1f ms -> GPU WROTE VALUE: %s", *label, (double)(sceKernelGetProcessTime() - t0) / 1000.0, seen ? "YES" : "NO");
    logf("gpu: other submit entry points declared in GnmDriver.h (sceGnmSubmitAndFlipCommandBuffers, ...ForWorkload) were NOT called");
    if (seen) dm_free(d);
    else logf("gpu: memory intentionally leaked (GPU may still touch it)");
}
