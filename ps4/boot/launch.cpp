#include "launch.h"
#include "screen.h"
#include "pad.h"
#include "fw_log.h"
#include <stdio.h>
#include <orbis/libkernel.h>
#include <orbis/Pad.h>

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
