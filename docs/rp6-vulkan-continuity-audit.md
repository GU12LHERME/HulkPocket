# RP6 Vulkan continuity and profiling — 2026-12-03

## Baseline and reproducibility
Base commit: 643c1eef558e05066d4f3706b6385dd15a421be3.
Input: user-supplied HulkPocket-preview.txt (retained report, 6521 lines; source log reported 328806 lines). No proprietary data is committed. 180 distinct 60-frame performance windows, 10800 frames; elapsed 587.537 s. Aggregate FPS = frames / elapsed seconds, not arithmetic mean of window FPS. Widescreen and experimental 60 FPS were enabled. Do not compare directly against a 30 FPS run as if settings were identical.

| Metric | Baseline | Updated device |
| --- | ---: | --- |
| FPS (whole measured session) | 18.382 | Not measured |
| Mean frame time (ms) | 54.402 | Not measured |
| Min 60-frame window FPS | 12.59 | Not measured |
| Final window FPS / ms | 14.52 / 68.871 | Not measured |
| P95/P99, 1% low | Not available per frame | Instrumented, not measured |
| Mean draw/replay/guest residual (ms) | 25.566 / 19.364 / 17.095 | Not measured |
| Last-window draw/replay/guest residual (ms) | 35.887 / 26.661 / 20.919 | Not measured |
| Mean VBlank sleep / explicit GPU wait (ms) | 7.802 / 0.855 | Not measured |
| GPU execution timestamps | Not available | Not instrumented |
| Main Vulkan submissions / frame | 62694 / 10800 = 5.805 | Not measured |
| Main Vulkan batches / frame | 31258 / 10800 = 2.894 | Not measured |
| Main color readbacks / frame | 19586 / 10800 = 1.814 | Not measured |
| Main texture decodes | 19454 | Not measured |
| Main texture cache hits / raw hits / evictions | 2620578 / 2321063 / 18461 | Not measured |
| Main approximate hit fraction (hits / (hits + decodes)) | 99.61% | Not measured |
| RSS initial / peak sampled / last (MiB) | 212 / 1537 / 1511 | Not measured |
| Exit PSS (KiB) | 1386755 | Not measured |
| Main image requirement peak / last (MiB) | 559.4 / 558 | Not measured |
| Main buffer requirement last (MiB) | 16.5 | Not measured |
| Audio underrun frames | 1404 | Not measured |
| VBlank callbacks / dropped | 35255 / 2 | Not measured |
| Session duration / presents | 587.537 s / 10800 | Not measured |
| Stop | Diagnostic frame budget; subsequent SIGKILL reported | Code changed, device not tested |

## Metric semantics
Window frame/draw/replay/guest/VBlank/readback figures are means in ms. Replay is contained in draw. Guest is a residual, not isolated guest CPU execution. t_* counters, draws/submits/batches/readbacks and texture counts are cumulative where emitted by VulkanCore; subtract adjacent samples then divide by window frames. Submit timings include host fence wait and are not GPU timestamp measurements. Last-window t_rb_ms delta per frame ~25.675, t_rc ~0.368, t_submit ~7.765, t_auxsubmit ~4.51, t_coredraw ~11.213, t_decode ~1.387, t_texcheck ~1.672. They overlap; do not add them as independent wall-clock costs. Legacy VulkanCore fields exclude auxiliary cores; readbacks count main color transfers, not all depth reads. vk_image_mb is image requirements, not backing block reservations or total process RSS. Sampled RSS peak is not an OS high-water mark. Cache hit ratio above is a proxy for main texture lookup outcomes, not an all-resource ratio.

## Implemented
- 842547f: interactive Vulkan explicitly opts into continuous mode, zero session frame limit and watchdog, no audio duration cap. Diagnostic, scripted, collection and GLES paths retain their previous limits. Both native session and guest swap ABI use the same policy. Back requests cooperative stop; isolated game process exits after native teardown and report publication, rather than killProcess during Activity destruction. A hung guest or driver is not proven recoverable. Per-frame safety ceilings remain.
- 412bd33: versioned descriptor bindings; idle slots copy only changed bindings after fence completion, stable physical format property cache and redundant vertex bind removal. Exact content checks and synchronous lifetime model retained.
- 5533a6b: fixed CI fixture; cumulative bounded histogram of present intervals, sampled RSS/PSS, reduced interactive checksum and viewport/target tracing. Histogram P95/P99 upper bound 0.5 ms bins; -1 if percentile is in overflow >=2 s. 1% low is estimated from the slowest ceil(N/100) intervals using partial-bucket means. Checksums remain for diagnostic mode.
- 8a5fe6c: all-live-core submissions/batches/color and depth readback counters, texture hit/eviction counters, descriptor copies and reserved image pool blocks vs requested sizes; approximate retained texture vector capacity. No cache-size changes or removal of necessary readbacks.

## Root cause and remaining work
Frame budget stop was explicit. Android reason=2 status=9 indicates a signalled exit; the original Activity called killProcess, consistent with SIGKILL but not definitive proof of its sender. No LMK/tombstone proof. RSS rose rapidly and plateaued near 1.5 GiB in this short session; not evidence of an unbounded leak or of stable memory over level transitions.
Main and effect cores use separate Vulkan devices. Auxiliary target entry/exit and CopyRects can move data through guest memory; presentation itself uses a CPU readback. The frame checksum used those same pixels. Removing necessary transfers would risk stale data. Major future work: single-device render target model with lifetime/aliasing tests; tile-friendly pass grouping and fewer synchronous fence waits, GPU timestamps, precise guest profiling, phase transitions/cache accounting, audio scheduling and validated pacing. No blind batch expansion, no VBlank bypass, no unsafe math, no frameskip. No PGO or cache cap changes without comparison.
  
## Verification and deployment
At review, CI for 5533a6b succeeded: [Vulkan ABI/histogram/reference/offscreen/SPIR-V/ARM64 probe](https://github.com/GU12LHERME/HulkPocket/actions/runs/47199248445), [APK](https://github.com/GU12LHERME/HulkPocket/actions/runs/47199248376), [ARM64 smoke](https://github.com/GU12LHERME/HulkPocket/actions/runs/47199248323), [recomp ARM64](https://github.com/GU12LHERME/HulkPocket/actions/runs/47199248303). The previous Vulkan CI failed on a missing generated image_symbols.h fixture; it was repaired. Check [branch Actions](https://github.com/GU12LHERME/HulkPocket/actions?query=branch%3Aexperiment-vulkan-runtime) for the latest commit; no physical RP6 test has been executed.

IMPORTANT: the guest swap guard is built into the locally generated libhulk-code.so. Updating only the APK can leave the old 10800-frame guard active. Rebuild/relink and export the private module using the existing WSL build (in checkout, python3 tools/pc_module.py --xbe /path/to/default.xbe). Existing compatible object cache can be reused. Output build/pc-module/HulkPocket-module.zip. Import it through the launcher. The game binary stays local; CI builds the APK, not the user's game module. Update APK in place (adb install -r) if signing permits; do not uninstall and lose saves. Back up saves first.

## Next device test
Run normal interactive Vulkan, collection off, 60 FPS experimental off, widescreen unchanged. First cross 10800 frames and 600 seconds; then 60 minutes including repeated level transitions, bloom, combat, audio, save/load and deliberate Back exit. Export report from launcher and if exit unexpected capture ApplicationExitInfo and adb logcat. Compare same scenes/settings with baseline; a matched 30 FPS baseline is preferable. Repeat with 60 FPS mode only as a separate experiment. Capture full-run histogram and last-window statistics; distinguish synthetic tests, offscreen, and RP6 gameplay. No assertion of 30 FPS, 60-minute stability or save compatibility until measured.
