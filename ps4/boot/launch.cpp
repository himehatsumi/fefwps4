#include "launch.h"
#include "screen.h"
#include "pad.h"
#include "fw_log.h"
#include <stdio.h>
#include <orbis/libkernel.h>
#include <orbis/Pad.h>
#ifdef FEFWPS4_WITH_GAME
#include "fefw_ps4.h"      // ps4/game
#include <stdlib.h>
#include <unistd.h>
#endif

#ifdef FEFWPS4_WITH_GAME
// Game linked in: check what the game needs while the screen still works (a problem is shown, Circle goes back), then give the display
// to the game. The settings UI owns the video-out handle and its framebuffer memory: both are closed and freed first. The pad handle
// stays open (the game's input path is separate). The game does not return on success; if it does, the process ends with its code.
void launch_game() {
    FefwPs4Options opt;
    opt.data_dir = DATA_DIR;
    char why[300];
    if (!fefw_ps4_preflight(opt, why, sizeof why)) {
        logf("launch_game: cannot start the game: %s", why);
        uint32_t prev = pad_buttons();
        for (;;) {
            uint32_t b = pad_buttons();
            if ((b & ORBIS_PAD_BUTTON_CIRCLE) && !(prev & ORBIS_PAD_BUTTON_CIRCLE)) return;
            prev = b;
            screen_clear(rgb(18, 20, 32));
            screen_text(120, 360, "Cannot start the game", rgb(255, 120, 90), 5);
            screen_text(120, 450, why, rgb(225, 228, 240), 2);
            screen_text(120, 560, "Press O to go back", rgb(110, 170, 255), 3);
            screen_flip();
        }
    }
    logf("launch_game: starting the game");
    screen_shutdown();
    int rc = fefw_ps4_run(opt);
    logf("launch_game: the game ended with code %d", rc);
    // Show why instead of exiting: a plain exit() here runs static destructors under the runtime's still-running threads and the
    // system reports a crash (CE-34878-0) that says nothing. The details are in fefw.log; the PS button closes the app.
    if (screen_init()) {
        char line[200];
        snprintf(line, sizeof line, "The game stopped (code %d). Details: %s/fefw.log", rc, DATA_DIR);
        for (;;) {
            screen_clear(rgb(18, 20, 32));
            screen_text(120, 360, "Game stopped", rgb(255, 120, 90), 5);
            screen_text(120, 450, line, rgb(225, 228, 240), 2);
            screen_text(120, 560, "Close the app with the PS button", rgb(110, 170, 255), 3);
            screen_flip();
        }
    }
    _exit(rc);
}
#else
void launch_game() {
    logf("launch_game: stub (game not built yet)");
    uint32_t prev = pad_buttons();
    for (;;) {
        uint32_t b = pad_buttons();
        if ((b & ORBIS_PAD_BUTTON_CIRCLE) && !(prev & ORBIS_PAD_BUTTON_CIRCLE)) return;
        prev = b;
        screen_clear(rgb(18, 20, 32));
        screen_text(120, 360, "Game not built yet", rgb(255, 190, 60), 5);
        char line[160];
        snprintf(line, sizeof line, "Settings saved to %s/", DATA_DIR);
        screen_text(120, 450, line, rgb(225, 228, 240), 3);
        screen_text(120, 560, "Press O to go back", rgb(110, 170, 255), 3);
        screen_flip();
    }
}
#endif
