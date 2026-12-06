// The hand-off from the settings screen to the game.
#pragma once

// Called after the settings are saved (or at once when L1 is held at start). Phase 1: shows a "game not built yet" screen and
// returns when the user presses the circle button. Later phases replace the body with the game start; it must not return on success.
void launch_game();

constexpr const char* DATA_DIR = "/data/fefwps4";
