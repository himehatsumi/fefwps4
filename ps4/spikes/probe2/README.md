# Probe 2 (FWPS00091)

Memory-model questions for the runtime port. No GPU. Results go to `/data/fefwps4/probe2.log` and the screen; every test logs
`begin <name>` (and flushes) before it starts, so the last `begin` line shows which test hung. Tests: alias mapping of one direct-memory
block at two fixed addresses, a SIGSEGV handler that maps memory at the faulting 16 KiB page, thread stacks carved from direct memory
(1 and 16 threads), 4096 single-page fixed mappings, 4 KiB `sceKernelMprotect` inside a 16 KiB page.

    python host/scripts/build_spike.py probe2      # pkg in out/spikes/probe2/
