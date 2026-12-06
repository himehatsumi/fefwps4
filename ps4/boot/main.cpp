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
#include <string.h>
#include <sys/stat.h>
#include <orbis/libkernel.h>
#include <orbis/Pad.h>
#include <orbis/SystemService.h>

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

    // Holding L1 at start skips the menu. The pad can report nothing for the first few frames, so look for ~0.3 s.
    bool skip = false;
    for (int i = 0; i < 20 && !skip; i++) {
        skip = (pad_buttons() & ORBIS_PAD_BUTTON_L1) != 0;
        sceKernelUsleep(16000);
    }
    if (!video) {
        logf("no video out: running headless");
        if (skip) launch_game();
        for (;;) sceKernelUsleep(1000000);
    }
    if (skip) { logf("L1 held: skipping the settings screen"); launch_game(); }
    ui_run(schema, settings);
    return 0;
}
