// fefwps4 boot app: settings screen, then the game (Phase 1: the game is not built yet).
#include "boot_log.h"
#include "fw_log.h"
#include "launch.h"
#include "pad.h"
#include "schema.h"
#include "screen.h"
#include "settings.h"
#include "ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <orbis/libkernel.h>
#include <orbis/Pad.h>
#include <orbis/SystemService.h>

// A development launcher can leave a one-shot file holding the console's
// realtime clock: "time=0x...". It is deleted when seen and honoured only when under 2 minutes old, so a failed dev launch
// never makes a later manual start skip the settings screen.
static bool take_autostart() {
    std::string path_s = std::string(DATA_DIR) + "/autostart";
    const char *path = path_s.c_str();
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char buf[64] = {};
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    unlink(path);
    buf[n] = 0;
    const char *t = strstr(buf, "time=");
    long long written = t ? strtoll(t + 5, nullptr, 0) : 0;
    long long now = (long long)time(nullptr);
    logf("autostart file: written %lld, now %lld", written, now);
    return written > 0 && now - written >= -5 && now - written <= 120;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    mkdir("/data", 0777);
    mkdir(DATA_DIR, 0777);
    log_open("/data/fefwps4/boot.log");
    logf("fefwps4 boot starting");

    bool video = screen_init();
    if (video) {
        // the system's launch splash (sce_sys/pic0.png) covers the app until it is hidden explicitly
        screen_clear(rgb(18, 20, 32));
        screen_flip();
        logf("hide splash rc=0x%08x", (unsigned)sceSystemServiceHideSplashScreen());
    }
    pad_init();

    Schema schema;
    std::string err;
    if (!schema_parse(schema_embedded_text(), schema, &err)) {
        logf("embedded settings schema is invalid: %s", err.c_str());
        for (;;) sceKernelUsleep(1000000);
    }
    Settings settings(schema);
    bool existed = settings.load(DATA_DIR);
    if (!existed) {
        bool ok = settings.save(DATA_DIR);
        logf("settings files missing: created from defaults (%s)", ok ? "ok" : "FAILED");
    }

    bool autostart = take_autostart();
    if (autostart) logf("autostart: skipping the settings screen");

    // Holding L1 at start skips the menu. The pad can report nothing for the first few frames, so look for ~0.3 s.
    bool skip = autostart;
    for (int i = 0; i < 20 && !skip; i++) {
        skip = (pad_buttons() & ORBIS_PAD_BUTTON_L1) != 0;
        sceKernelUsleep(16000);
    }
    if (!video) {
        logf("no video out: running headless");
        if (skip) launch_game();
        for (;;) sceKernelUsleep(1000000);
    }
    if (skip) { if (!autostart) logf("L1 held: skipping the settings screen"); launch_game(); }
    ui_run(schema, settings);
    return 0;
}
