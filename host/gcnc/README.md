# gcnc: shader compiler (Phase 4)

Runs on the PC. Takes upstream's SPIR-V output (`spirv_harness --batch` and `results.tsv`), applies upstream's load-time
SPIR-V patches, and compiles through Mesa NIR and ACO for GFX7 into a GCN shader pack for `/data/fefwps4/`.
