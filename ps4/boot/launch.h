// The hand-off from the settings screen to the game.
#pragma once

// With FEFWPS4_WITH_GAME (the combined link, build_ps4.py link) this checks the game's files, closes the screen and runs fefw_ps4_run();
// the process ends when the game does. Without it (settings-only pkg) it shows the stub below.
// Called after the settings are saved (or at once when L1 is held at start). Phase 1: shows a "game not built yet" screen and
// returns when the user presses the circle button. Later phases replace the body with the game start; it must not return on success.
void launch_game();

constexpr const char* DATA_DIR = "/data/fefwps4";
