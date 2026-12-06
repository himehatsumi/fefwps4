// Video-out setup adapted from OpenOrbis samples/_common/graphics.cpp (GPL-3.0).
#include "screen.h"
#include "common.h"
#include "log.h"
#include "font8x8.h"
#include <string.h>
#include <string>
#include <vector>
#include <orbis/libkernel.h>
#include <orbis/VideoOut.h>

static const int W = 1920, H = 1080;
static const int SCALE = 2, CELL_W = 8 * SCALE, CELL_H = 9 * SCALE;   // 16x18 cells
static const int COLS = W / CELL_W, ROWS = H / CELL_H;                // 120 x 60
static const size_t FB_BYTES = (size_t)W * H * 4;
static const size_t FB_ALLOC = 32 * MIB;                              // 2 buffers, 2 MiB aligned

static int g_video = -1;
static OrbisKernelEqueue g_queue;
static uint32_t* g_fb[2];
static int g_back = 0;
static int g_flip_id = 0;
static bool g_ok = false;

bool screen_init() {
    g_video = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, 0);
    if (g_video < 0) { logf("sceVideoOutOpen failed rc=0x%08x", HEX(g_video)); return false; }
    int rc = sceKernelCreateEqueue(&g_queue, "probe flip queue");
    if (rc < 0) { logf("sceKernelCreateEqueue failed rc=0x%08x", HEX(rc)); return false; }
    sceVideoOutAddFlipEvent(g_queue, g_video, 0);

    off_t off = 0;
    rc = sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), FB_ALLOC, 0x200000, 3 /*WC_GARLIC*/, &off);
    if (rc < 0) { logf("framebuffer dmem alloc failed rc=0x%08x", HEX(rc)); return false; }
    void* mem = nullptr;
    rc = sceKernelMapDirectMemory(&mem, FB_ALLOC, FW_PROT_CPU_GPU_RW, 0, off, 0x200000);
    if (rc < 0) { logf("framebuffer map failed rc=0x%08x", HEX(rc)); return false; }
    g_fb[0] = (uint32_t*)mem;
    g_fb[1] = (uint32_t*)((char*)mem + FB_BYTES);

    OrbisVideoOutBufferAttribute attr;
    sceVideoOutSetBufferAttribute(&attr, 0x80000000, 1, 0, W, H, W);
    rc = sceVideoOutRegisterBuffers(g_video, 0, (void**)g_fb, 2, &attr);
    if (rc != 0) { logf("sceVideoOutRegisterBuffers failed rc=0x%08x", HEX(rc)); return false; }
    sceVideoOutSetFlipRate(g_video, 0);
    g_ok = true;
    logf("video out ok: %dx%d, 2 framebuffers in %s of direct memory (not available to tests)", W, H, SZ(FB_ALLOC));
    return true;
}

static inline uint32_t rgb(uint8_t r, uint8_t g, uint8_t b) { return 0x80000000u | (r << 16) | (g << 8) | b; }

static void fill_rect(uint32_t* fb, int x, int y, int w, int h, uint32_t c) {
    for (int yy = y; yy < y + h && yy < H; yy++) {
        uint32_t* row = fb + (size_t)yy * W;
        for (int xx = x; xx < x + w && xx < W; xx++) row[xx] = c;
    }
}

static void draw_text(uint32_t* fb, int col, int row, const char* s, uint32_t color, int max_cols) {
    for (int i = 0; s[i] && i < max_cols; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (ch < 0x20 || ch > 0x7E) ch = '?';
        const uint8_t* g = FONT8X8[ch - 0x20];
        int px = (col + i) * CELL_W, py = row * CELL_H;
        for (int gy = 0; gy < 8; gy++)
            for (int gx = 0; gx < 8; gx++)
                if (g[gy] & (1u << gx))
                    for (int sy = 0; sy < SCALE; sy++)
                        for (int sx = 0; sx < SCALE; sx++)
                            fb[(size_t)(py + gy * SCALE + sy) * W + px + gx * SCALE + sx] = color;
    }
}

static uint32_t line_color(const std::string& l) {
    if (l.find("FAIL") != std::string::npos || l.find("TIMEOUT") != std::string::npos) return rgb(255, 110, 110);
    if (l.find("BEGIN ") != std::string::npos) return rgb(120, 220, 255);
    if (l.find("END ") != std::string::npos || l.find("PROBE DONE") != std::string::npos) return rgb(130, 255, 130);
    return rgb(215, 215, 215);
}

void screen_render(uint64_t frame, const char* header, const char* status) {
    if (!g_ok) return;
    uint32_t* fb = g_fb[g_back];
    fill_rect(fb, 0, 0, W, H, rgb(12, 12, 24));
    char hdr[160];
    snprintf(hdr, sizeof hdr, "fefwps4 probe | frame %llu | %s", (unsigned long long)frame, header);
    fill_rect(fb, 0, 0, W, CELL_H, rgb(40, 40, 90));
    draw_text(fb, 0, 0, hdr, rgb(255, 255, 255), COLS);

    std::vector<std::string> lines;
    log_screen_tail(lines, ROWS - 2);
    int row = 1 + (int)((ROWS - 2) - lines.size());
    for (const std::string& l : lines) draw_text(fb, 0, row++, l.c_str(), line_color(l), COLS);

    fill_rect(fb, 0, (ROWS - 1) * CELL_H, W, CELL_H, rgb(40, 70, 40));
    draw_text(fb, 0, ROWS - 1, status, rgb(255, 255, 255), COLS);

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
