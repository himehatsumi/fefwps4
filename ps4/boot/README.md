# Boot and settings screen (Phase 1)

The eboot entry point and the pre-boot settings screen (pkg `FWPS00001`, "Fortune's Weave PS4"). Drawn by the CPU into a
1920x1080 sceVideoOut framebuffer (double buffered, shared code in `ps4/common/`) and driven by the DualShock 4. Options come from
`settings_schema.json`, generated from the PC launcher; the screen reads and writes `/data/fefwps4/fefw.ini` and `controls.ini`
with the same sections and keys as the PC launcher.

## Controls

| Button | Action |
|---|---|
| D-pad up / down | move between fields (the Play button is the top stop) |
| D-pad left / right | change the value (hold to repeat) |
| L1 / R1 | previous / next tab (Display, Graphics, Audio, Controls, System) |
| X | on Play: save and start; on a field: next value (on the preset row: next preset) |
| Triangle | reset the Graphics settings to the PS4 Slim preset |
| Circle | back to the Play button |
| L1 held at app start | skip the screen and go straight to `launch_game()` |

PC-only fields (DLSS/FSR/XeSS, window, GPU, launcher options ...) are greyed with "not available on PS4". Choices that probably do
not fit in memory (render scale 100%, shadow maps 4096/8192, 1440p and 4K output) show an amber (!) and a warning line.
Missing files or keys start from the **PS4 Slim** preset (the default); the memory fields (`[memory] app_memory_mb`, `[fefw]
file_cache_mb`) are in System > Memory. Saving keeps comments, unknown sections and keys, and the spelling of values you did not change.

`launch_game()` (`launch.cpp`) is the single hand-off to the game. For now it shows "Game not built yet" and returns on Circle.

## Files

- `main.cpp` start-up, L1 check; `ui.cpp` screen and input; `launch.cpp` the hand-off; `log.cpp` file logger (`/data/fefwps4/boot.log`).
- `json.cpp`, `schema.cpp`, `settings.cpp` (+ `ps4/common/ini.cpp`): portable logic, tested on the host.
- `settings_schema.json` and `settings_schema.inc`: generated, committed. The `.inc` is the same JSON as a C++ raw string compiled into the app.

## Regenerating the schema

```
python host/scripts/gen_settings_schema.py          # rewrites both files
python host/scripts/gen_settings_schema.py --check  # exit 1 if they are stale
```

The generator cuts the `TABS` and `PRESETS` literals out of `upstream/launcher/src/pages/settings.js`, evaluates them with Node (stubbed
helpers, `IS_LINUX=false`), resolves labels from the launcher's English locale and applies the PS4 rules kept at the top of the script
(PC-only fields, unavailable choices, warnings, PS4 Slim preset, memory fields). Needs `node`.

## Build and test

```
python host/scripts/build_spike.py --project ps4/boot     # pkg in out/apps/boot/
python -m unittest discover tests                         # includes the host test of the ini/settings logic (needs clang++)
```
