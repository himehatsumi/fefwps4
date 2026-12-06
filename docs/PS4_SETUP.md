# PS4 setup

1. GoldHEN running, with its FTP server enabled (port 2121) and Debug Settings → Package Installer available.
2. Copy `out/pkg/fefwps4.pkg` to the console (USB or FTP) and install it from Package Installer.
3. Run `host/scripts/deploy.py` to copy the game data to `/data/fefwps4/`.
4. Start the app. The settings screen opens first; press ✕ on **Play**.

Logs are written to `/data/fefwps4/` and pulled back with `deploy.py --pull-logs`.
