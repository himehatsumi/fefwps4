// The PS4 entry into the game: what upstream's fefw_run (game-build/fefw/src/fefw_main.cpp) does, without windows.h.
#pragma once

struct FefwPs4Options {
    const char* data_dir = "/data/fefwps4";   // fefw.ini, controls.ini, exefs/, romfs/ and fefw.log live here
};

// Cheap checks to run before anything is torn down: false with a one-line reason when the game cannot start
// (exefs or romfs missing, a module file missing or ZBIC-compressed, the CPU lacks SSE4.2/POPCNT/CX16/AVX).
bool fefw_ps4_preflight(const FefwPs4Options& opt, char* why, int why_size);

// Registers the game, starts the runtime, loads the six modules and runs the guest on this thread. Returns the guest's exit code
// (or a non-zero start-up error code) when the guest ends; does not return while the game runs.
int fefw_ps4_run(const FefwPs4Options& opt);
