# Orbis platform layer (Phase 3)

PS4 versions of the Windows-only parts of the upstream runtime: memory (direct memory, fixed GPU-visible mappings), threads and
scheduling (scePthread), sync (pthread), time, files and saves under `/data/fefwps4/`, audio (`AudioSink` on sceAudioOut),
input (scePad into `nxrt::input`), logging and crash reports.
