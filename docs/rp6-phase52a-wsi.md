# Phase 5.2A — persistent Android WSI candidate

Baseline 253e87a: 3600 successful compositions and 3600 swapchain builds, zero fallbacks. Retained capability logs show current transform 0x2, selected 0x1, extent 1920x1080. Previous code recreated on either SUBOPTIMAL result; window generation is another possible cause. The actual return code was not recorded, so causality is not proven on-device.

Match supported currentTransform, preserve existing pre-rotation composition and extent policy. Recheck capabilities on the first SUBOPTIMAL and at bounded intervals (60 successful presents after SUBOPTIMAL, otherwise 120). Rebuild on changed extent/transform/unsupported alpha or usage, changed native-window generation, or hard WSI errors. Four recovery attempts without 60 uninterrupted successful presents trigger existing fallback. Keep fence and per-image present semaphore ownership, existing guest readbacks, and device-idle teardown. No cache/guest/audio changes in this commit.

References: https://developer.android.com/games/optimize/vulkan-prerotation ; https://docs.vulkan.org/refpages/latest/refpages/source/VK_KHR_swapchain.html

Validation: existing offscreen rotation test plus selection, extent, changed/unchanged capabilities and bounded recovery assertions. Android physical WSI still requires an actual device. Check orientation, aspect ratio, pause/resume, restart, same-route O2 A/B and 15-minute capture. Expected stable-window builds near 1, not equal to frames; check acquire/present SUBOPTIMAL, caps probes/changes, generation, hard errors, recovery exhausted, fallback and frame pacing. Do not treat passing offscreen tests as physical confirmation.
