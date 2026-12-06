# PS4 setup

1. GoldHEN running, with its FTP server enabled (port 2121) and Debug Settings → Package Installer available.
2. Copy `out/pkg/fefwps4.pkg` to the console (USB or FTP) and install it from Package Installer.
3. Copy the game data to `/data/fefwps4/` (needed from Phase 3 on; about 30 GB, mostly the 28 GB romfs):
   - **USB (default for the big first copy):** format the drive as **exFAT** (FAT32 can't hold files over 4 GB). Copy the
     dump's `romfs/` and the contents of `out/data/` to `fefwps4/` on the drive, plug it into the PS4 and copy that folder to
     `/data/fefwps4/` with GoldHEN's file manager.
   - **FTP (small updates):** `host/scripts/deploy.py` sends only files that changed.
4. Start the app. The settings screen opens first; press ✕ on **Play**.

Logs are written to `/data/fefwps4/` and pulled back with `deploy.py --pull-logs`.
