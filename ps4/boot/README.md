# Boot and settings screen (Phase 1)

The eboot entry point and the pre-boot settings screen. Drawn by the CPU into a sceVideoOut framebuffer and driven by the
DualShock 4. Options come from `settings_schema.json`, generated from the PC launcher by `host/scripts/gen_settings_schema.py`;
the screen writes `/data/fefwps4/fefw.ini` and `controls.ini` with the same keys as the PC launcher.
