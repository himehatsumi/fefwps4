# Building

Not usable yet; filled in as Phase 0 and Phase 2 land.

1. `git clone --recurse-submodules` and `git config core.hooksPath .githooks`
2. `python host/scripts/setup_toolchain.py`: installs pinned tools into `toolchain/`
3. `python host/scripts/build_ps4.py --dump <dump folder>`: lifts, compiles and packages into `out/pkg/`
4. `python host/scripts/prepare_data.py --dump <dump folder>`: builds `out/data/`
5. `python host/scripts/deploy.py --ps4 <ip>`: installs the data over FTP
