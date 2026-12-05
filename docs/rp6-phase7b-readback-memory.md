# Phase 7B — cached memory for CPU-read readback buffers

## Finding

`VulkanCore::CreateBuffer` allocated every buffer, including the three the CPU reads (`readback` for color, `depth_readback`, `stencil_readback`), from the first `HOST_VISIBLE|HOST_COHERENT` memory type. Mobile drivers commonly list an uncached, write-combined coherent type first. Such memory suits sequential CPU writes such as uploads, uniforms and geometry, but CPU reads from it are many times slower than reads from cached memory. Every color readback then reads the full 640x480x4 buffer at least once: `PackedColorMirror` does the BGRA swap, `SameCurrentColor` falls back to an RGBA comparison and `SwitchAuxColor` parks the auxiliary color. `ReplaceColor` also read the whole write-combined staging buffer back to refresh the mirror. None of this CPU time is in `t_readback_ms`, which covers only the GPU copy and the fence wait.

The last physical report (4560 frames) had 25342 color readbacks, about 5.6 per frame. If the Adreno 740 driver lists its uncached type first, as is common, this time falls in the untimed draw-path share.

## Change

- Buffers marked `host_read` (the three readbacks) take the first `HOST_VISIBLE|HOST_COHERENT|HOST_CACHED` type their requirements allow. If there is none, they take the previous type, so devices without one behave as before. Memory stays coherent, so no invalidation is added and the synchronous submit, fence wait and read order is unchanged.
- Upload-only buffers (staging, texture uploads, uniforms, geometry) keep write-combined memory.
- `ReplaceColor` writes the channel swap into the cached readback mirror and then streams that into staging. It no longer reads staging back. `readback_valid` is cleared before the mirror is written, so an exception cannot leave a valid-looking mirror that differs from the GPU image. The CPU owns `readback` at that point: no command writes it outside `ColorPixels`, and `ColorPixels` always waits for its copy.
- No readback was skipped, deferred or made conditional. Guest-visible coherence and strict semantics are unchanged.

## Telemetry

The PERF line adds `vk_readback_buffers_cached` and `vk_readback_buffers_uncached`, summed over the main and auxiliary cores. A device report with `cached=0` means the driver offers no cached coherent type and nothing changed on that device.

## Tests

`test_offscreen` checks that the readback buffer is cached exactly when the device offers a cached coherent type for it. It also checks that after `ReplaceColor` both the CPU mirror and a forced GPU re-read equal the swapped input, ignoring guest row padding, and that an identical replacement stays a no-op. On lavapipe every host-visible type is cached, so the test proves the selection logic and the mirror contents, not the Adreno speedup.

## Also fixed: the Phase 6I test

The XBE Vulkan renderer experiment workflow had failed since `dd7cbcd` with `Extended batch telemetry mismatch`. The extended-draw and budget-flush counters are cumulative per core, and earlier cases had already used extended slots (479 in total, where the test asserted 256). The test now checks this batch's own deltas. Core logic is unchanged.

## Still to measure

There is no physical measurement yet. On the same replayed route, compare against `c2dafc8`:

- `draw_ms` and its untimed part;
- frame-time percentiles: median, P95, P99 and 1% low;
- `t_readback_ms`;
- RSS.

Confirm `vk_readback_buffers_cached>0` in the report. If the driver lists no cached coherent type, expect no change.
