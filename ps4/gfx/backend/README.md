# GNM backend (Phase 5)

Implements the upstream `be::gpu` seam (`runtime/src/gfx/nvn/nvn_gpu.h`) and replays the NVN command records (`nvn_cmd.h`)
as PM4: register state, draws, dispatches, copies, EOP fences, sceVideoOut present.
