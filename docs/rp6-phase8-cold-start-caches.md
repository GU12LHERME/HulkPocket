# Phase 8 — cold-start caches (stutter P0)

Evidence (RP6 report, d0da38a): worst interval 364 ms at interval 745 with draw 281 ms. Counters between
intervals 539 and 779: 23 runtime shader compiles (t_shader +105 ms) and 39 pipeline creations
(t_pipeline − t_shader ≈ +175 ms); `HULK PIPELINE CACHE loaded_bytes=0`. No interval > 50 ms after ~1,200.

Causes:
1. Runtime HLSL→SPIR-V (glslang) ran on every launch: no disk persistence.
2. The VkPipelineCache was saved only by the device destructor; a process killed by Android skips it.

Changes:
- `shader_disk_cache.h`: SPIR-V store keyed by RuntimeShaders' exact generator-input keys; identity =
  APK revision + install time (`HULK_SHADER_CACHE_ID` from GameActivity); checksummed, bounds-checked,
  rejected whole when foreign/corrupt/truncated; atomic writes. File: `files/vk-shaders-v1.bin`.
- Both caches saved at quiet checkpoints (new work, then 300 presents without more) on a background
  writer thread; the exit save remains.
- Report lines: `HULK PIPELINE CACHE loaded_bytes=N state=loaded|missing|rejected`,
  `HULK SHADER CACHE state=… entries=…` and `summary … disk_hits=… checkpoints=…`;
  PERF `vk_shader_disk_loaded/hits/added`, `vk_cache_checkpoints`; slow-frame
  `slow_compiles/slow_pipelines/slow_decodes/slow_over50_compile`.

Tests: `hulk_vulkan_pixels` (lavapipe) covers store roundtrip, rejections, compile replaced by a disk hit,
and checkpoint timing/no repetition; `test_hulk_frame_stats` covers work attribution.

Device validation (pending): run 1 after install is cold (state=missing); run 2 must show both caches
`loaded`, `vk_shader_disk_hits` > 0, fewer `slow_over50`, and `slow_over50_compile` near 0.
