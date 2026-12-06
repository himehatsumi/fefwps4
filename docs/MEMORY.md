# Memory budget

Known from upstream (v0.6.1):

- The guest is told it has 9 GiB (`switch2_memory`, `runtime/games/fefw/fefw_data.cpp`). The game budgets
  `min(available - 128 MiB, 8664 MiB)`; `[memory] app_memory_mb` lowers what it is told.
- The game's file cache defaults to about 4.7 GiB; `[fefw] file_cache_mb` caps it.
- The render-target pool is about 1 GiB, plus up to `[fefw] rt_pool_overflow_mb` (3072) of overflow.
- Other resident memory: indirect-call table 64 MiB, shader pack about 170 MB, video decode-ahead about 175 MiB at 1440p,
  lifted code about 150 MB.

On the PS4 the CPU and GPU share one pool; the figure available to the app is measured in Gate B, not assumed.
