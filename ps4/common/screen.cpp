// Video-out setup adapted from OpenOrbis samples/_common/graphics.cpp (GPL-3.0).
#include "screen.h"
#include "fw_common.h"
#include "fw_log.h"
#include "font8x8.h"
#include <string.h>
#include <orbis/libkernel.h>
#include <orbis/VideoOut.h>

static const int W = SCREEN_W, H = SCREEN_H;
static const size_t FB_BYTES = (size_t)W * H * 4;
static const size_t FB_ALLOC = 32 * MIB;                              // 2 buffers, 2 MiB aligned

static int g_video = -1;
static OrbisKernelEqueue g_queue;
static uint32_t* g_fb[2];
static int g_back = 0;
static int g_flip_id = 0;
static bool g_ok = false;
static off_t g_dmem_off = -1;
static void* g_fb_mem = nullptr;

bool screen_init() {
    g_video = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, 0);
    if (g_video < 0) { logf("sceVideoOutOpen failed rc=0x%08x", HEX(g_video)); return false; }
    int rc = sceKernelCreateEqueue(&g_queue, "flip queue");
    if (rc < 0) { logf("sceKernelCreateEqueue failed rc=0x%08x", HEX(rc)); return false; }
    sceVideoOutAddFlipEvent(g_queue, g_video, 0);

    off_t off = 0;
    rc = sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), FB_ALLOC, 0x200000, 3 /*WC_GARLIC*/, &off);
    if (rc < 0) { logf("framebuffer dmem alloc failed rc=0x%08x", HEX(rc)); return false; }
    g_dmem_off = off;
    void* mem = nullptr;
    rc = sceKernelMapDirectMemory(&mem, FB_ALLOC, FW_PROT_CPU_GPU_RW, 0, off, 0x200000);
    if (rc < 0) { logf("framebuffer map failed rc=0x%08x", HEX(rc)); return false; }
    g_fb_mem = mem;
    g_fb[0] = (uint32_t*)mem;
    g_fb[1] = (uint32_t*)((char*)mem + FB_BYTES);

    OrbisVideoOutBufferAttribute attr;
    sceVideoOutSetBufferAttribute(&attr, 0x80000000, 1, 0, W, H, W);
    rc = sceVideoOutRegisterBuffers(g_video, 0, (void**)g_fb, 2, &attr);
    if (rc != 0) { logf("sceVideoOutRegisterBuffers failed rc=0x%08x", HEX(rc)); return false; }
    sceVideoOutSetFlipRate(g_video, 0);
    g_ok = true;
    logf("video out ok: %dx%d, 2 framebuffers in %llu MiB of direct memory", W, H, (unsigned long long)(FB_ALLOC / MIB));
    return true;
}

void screen_fill_rect(int x, int y, int w, int h, uint32_t c) {
    if (!g_ok) return;
    uint32_t* fb = g_fb[g_back];
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > W ? W : x + w, y1 = y + h > H ? H : y + h;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t* row = fb + (size_t)yy * W;
        for (int xx = x0; xx < x1; xx++) row[xx] = c;
    }
}

void screen_clear(uint32_t c) { screen_fill_rect(0, 0, W, H, c); }

int screen_text_width(const char* s, int scale) { return (int)strlen(s) * 8 * scale; }

void screen_text(int x, int y, const char* s, uint32_t color, int scale) {
    if (!g_ok) return;
    uint32_t* fb = g_fb[g_back];
    for (int i = 0; s[i]; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (ch < 0x20 || ch > 0x7E) ch = '?';
        const uint8_t* g = FONT8X8[ch - 0x20];
        int px = x + i * 8 * scale;
        if (px + 8 * scale <= 0 || px >= W) continue;
        for (int gy = 0; gy < 8; gy++)
            for (int gx = 0; gx < 8; gx++) {
                if (!(g[gy] & (1u << gx))) continue;
                for (int sy = 0; sy < scale; sy++) {
                    int yy = y + gy * scale + sy;
                    if (yy < 0 || yy >= H) continue;
                    for (int sx = 0; sx < scale; sx++) {
                        int xx = px + gx * scale + sx;
                        if (xx >= 0 && xx < W) fb[(size_t)yy * W + xx] = color;
                    }
                }
            }
    }
}

void screen_flip() {
    if (!g_ok) return;
    ++g_flip_id;
    sceVideoOutSubmitFlip(g_video, g_back, ORBIS_VIDEO_OUT_FLIP_VSYNC, g_flip_id);
    // Wait for this flip, but never longer than ~100 ms per wait and ~0.5 s overall.
    for (int tries = 0; tries < 5; tries++) {
        OrbisVideoOutFlipStatus fs;
        sceVideoOutGetFlipStatus(g_video, &fs);
        if (fs.flipArg == g_flip_id) break;
        OrbisKernelEvent ev; int cnt = 0; OrbisKernelUseconds to = 100000;
        sceKernelWaitEqueue(g_queue, &ev, 1, &cnt, &to);
    }
    g_back ^= 1;
}

void screen_shutdown() {
    if (g_video >= 0) {
        sceVideoOutClose(g_video);
        g_video = -1;
    }
    if (g_queue) { sceKernelDeleteEqueue(g_queue); g_queue = 0; }
    if (g_fb_mem) { sceKernelMunmap(g_fb_mem, FB_ALLOC); g_fb_mem = nullptr; }
    if (g_dmem_off >= 0) { sceKernelReleaseDirectMemory(g_dmem_off, FB_ALLOC); g_dmem_off = -1; }
    g_ok = false;
}
