# HulkPocket — status (0.4.0 RC1 track)

Updated 2026-12-05. Reference device: Retroid Pocket 6 (Adreno 740). Durable rules: CLAUDE.md.

## Baseline (physical, d0da38a, Vulkan + swapchain, widescreen, 30 FPS, profiling off, guest O2)

5,280 presents / 177.7 s: mean 29.71 FPS, 33.66 ms; P95 35 ms, P99 40.5 ms, 1% low 15.0 FPS; RSS peak 308.7 MiB.
Stutters: 28 intervals > 50 ms, 16 > 67 ms, worst 364 ms (draw 281 ms), all in the first ~1,200 intervals.
Readbacks 5.41/frame (aux guest 18,140, present 5,302, CopyRects 5,137); fences 3.69 ms/frame; audio clean.

## RC1 gates

| Gate | Target | State |
|---|---|---|
| Mean FPS / P95 / P99 | ≥29.9 / ≤34 / ≤38 ms | open (29.71 / 35 / 40.5) |
| Recurring stutters | none in gameplay | cold-start fix pending device test |
| RSS peak | < 350 MiB | met (308.7) |
| Swapchain, Vulkan errors, audio | persistent, 0, 0 | met at d0da38a |
| APK↔module by ABI | validated | ABI ad3400ae… unchanged since d0da38a |

## Changes after d0da38a (not yet tested on hardware)

- Persistent runtime SPIR-V cache + quiet-checkpoint pipeline-cache saves (docs/rp6-phase8-cold-start-caches.md).
- Slow-frame attribution: slow_compiles/pipelines/decodes, slow_over50_compile.

## Findings for next steps (from the d0da38a report)

- Steady state per frame: main submit 2.56 ms, readback 1.75 ms, aux submit 1.89 ms, core draw 1.8 ms.
- Present and aux-guest readbacks publish color to guest memory by design; removing them needs deferred
  guest writeback with proof that no CPU path reads those ranges — device validation of bloom/blur/HUD required.
- All 9,350 texture evictions are version evictions in 5 dynamic groups (~2 decodes/frame, 1.24 GB churn):
  candidate GPU→GPU path for partial CopyRects destinations.
- Pipeline/shader lookups cost ~0.35 ms/frame in steady state (1.4 M lookups).
- Guest residual ~15 ms: profile with `tools/rp6.py profile` (simpleperf) before compiler-flag trials.
- Android pause/resume: guest and audio keep running in background; needs a device-validated design.
- "HULK DSP SEND UNPROCESSED bin=10": unconfirmed audible effect; check on device.
