# PS4 setup

1. GoldHEN running, with its FTP server enabled (port 2121) and Debug Settings → Package Installer available.
2. Copy `out/pkg/fefwps4.pkg` to the console (USB or FTP) and install it from Package Installer.
3. Put the game data in `/data/fefwps4/` (about 27 GB):
   ```
   /data/fefwps4/fefw.nup     the RomFS as one package file: python host/scripts/pack_nup.py --romfs <dump>/romfs --out out/data/fefw.nup
   /data/fefwps4/exefs/       the dump's exefs, with main replaced by the uncompressed out/ps4build/exefs/main (build_ps4.py lift)
   ```
   A loose `romfs/` folder works too, but copying its ~250k small files to a USB drive or over FTP takes hours; the package
   copies at full speed and the game reads it in place. The game uses `romfs/` when that folder exists, else `fefw.nup`.
   - **USB:** format the drive as **exFAT** (FAT32 can't hold files over 4 GB), copy the above to `fefwps4/` on the drive,
     plug it into the PS4 and copy that folder to `/data/fefwps4/` with a homebrew file manager.
   - **FTP:** GoldHEN's FTP server on port 2121 (`host/scripts/deploy.py`).
4. Start the app. The settings screen opens first; press ✕ on **Play**.

Logs are written to `/data/fefwps4/` and pulled back with `deploy.py pull-logs`.
