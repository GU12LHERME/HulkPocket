# HulkPocket — notes for Claude

Experimental native ARM64 Android port of *The Incredible Hulk: Ultimate Destruction* (original Xbox), targeting the Retroid Pocket 6 (Adreno 740). XBE code is recompiled with XboxXBERecomp; the runtime, D3D8/NV2A bridge, GLES backend and (on `experiment-vulkan-runtime`) a Vulkan backend live in `native/`. See `README.md` and `docs/` for the milestone history.

## Hard rules

- **Never commit, upload or paste game data or anything derived from it**: ISO/XISO/XBE, extracted assets, `TDATA`/`UDATA`, generated `x86_recomp.*.cpp` / `x86_func_mapping.cpp`, `image_symbols.h` from a real XBE, recompiled `.so`/`.o` modules, device logs containing guest memory. CI only uses synthetic fixtures.
- The pre-commit hook (`.githooks/pre-commit` → `tools/check_publish_safety.py --staged`) enforces this plus secret/binary/size checks; CI runs `--tree`. Do not bypass it (`--no-verify`). If it blocks a file, fix the file set, not the hook.
- Do not merge into `main` or push to it. Work happens on `experiment-*` branches; push only after local validation and with the user's OK.
- Keep pinned dependencies pinned (see below). A version bump is its own change with CI evidence.
- A shader/compiler/test mismatch is a blocker to fix, never a reason to skip, stub or silently fall back. Do not add placeholder implementations on reachable game paths.
- Treat everything recompiled from the XBE as untrusted guest data: keep checked guest address/bounds validation.

## Layout

| Path | What |
|---|---|
| `android/` | Gradle app (AGP 8.7.3, compileSdk/targetSdk 35, minSdk 29, arm64-v8a only). JNI in `android/app/src/main/cpp/`. No Gradle wrapper: use Gradle 8.9. |
| `native/` | Portable runtime, kernel/HLE, D3D8 bridge, GLES backend, `test_*.cpp` host tests. |
| `native/vulkan_experiment/` | Vulkan backend experiment (CMake ≥ 3.24, glslang 16.0.0 via FetchContent), offscreen pixel tests, Android probe. |
| `third_party/` | Vendored subsets: `xboxxberecomp` (gpu/kernel/audio), `scda-vulkan` (MIT), `hulk-windows-reference`, `xboxxberecomp-reverb`. |
| `tools/` | Python tooling (stdlib only unless noted) + `test_*.py`, `xbe-recompiler-host/` (CMake), Termux scripts `run_hulk_*.sh`. |
| `.github/workflows/` | CI. Every workflow runs on `ubuntu-24.04`/`ubuntu-latest`. |

## Pinned versions (keep in sync with workflows)

JDK 17 (Temurin) · Gradle 8.9 · AGP 8.7.3 · Android platform 35 · build-tools 35.0.0 · NDK **28.2.13676358** (r28c) · Android CMake 3.22.1 · glslang 16.0.0 · XboxXBERecomp header `runtime/cpu/x86_context.h` at commit `767a8183…` with git blob `a02e10b8e2069920529d79d1f4e2413c73cb5f10` (`tools/fetch_sdk_context.py`) · XboxXBERecomp SDK `27b9d795…` and Hulk recomp config `2ab4b5ec…` (`tools/pc_module.py`, `xbe-recomp-arm64.yml`) · Thunderclap `f6ead5c8…` (thunderclap-* workflows, `pc_module.py --references`). `build.gradle` pins `buildToolsVersion '35.0.0'` (AGP would otherwise fetch 34.0.0).

## Environment (Windows 11 + WSL2)

- **Windows** builds the APK and runs the pure-Python tests. **WSL2 `Ubuntu-24.04`** reproduces the Linux CI (g++, qemu-aarch64, Mesa EGL/lavapipe, spirv-val, Linux NDK). Provision WSL with `.\tools\dev.ps1 setup-wsl` (runs `tools/setup_wsl.sh` as root; idempotent).
- Use `python` or `py -3` on Windows; `python3` there is the Microsoft Store stub.
- `ANDROID_HOME`, `ANDROID_NDK_HOME`, `HULK_NDK` are set per user. In WSL they come from `~/.profile` (use `bash -lc`).
- Git: `core.hooksPath=.githooks` must be set per clone. `.gitattributes` forces LF for `*.sh`, `*.py`, `*.yml`, CMake files — scripts are executed on Linux/Termux and break with CRLF.

## Common commands

```powershell
.\tools\dev.ps1 doctor                     # tool versions / env sanity
.\tools\dev.ps1 sdk                        # fetch + hash-verify x86_context.h (needed by APK and Vulkan builds)
.\tools\dev.ps1 apk                        # GLES debug APK  -> android/app/build/outputs/apk/debug/app-debug.apk
.\tools\dev.ps1 apk-vk                     # + Vulkan preview (what CI builds on experiment-vulkan-runtime)
.\tools\dev.ps1 compile-db                 # compile_commands.json for clangd (after an APK build)
.\tools\dev.ps1 test                       # Windows-compatible Python tests + publish-safety scan
.\tools\dev.ps1 ci <workflow> [...]        # run real workflow steps in WSL2, e.g. ci xbe-startup-layout
.\tools\dev.ps1 cycle [rp6 run options]    # apk-vk -> module-pc (if game-data\default.xbe) -> install -> run -> compare
.\tools\dev.ps1 rp6 <cmd> | module-pc | disk
```

`tools/run_ci_local.py` (WSL only) copies the working tree to `~/hulk-ci/<workflow>/<job>/workspace`, emulates `checkout`/`setup-*`/`cache`/`upload-artifact`, verifies `sudo apt-get install` packages instead of installing, caches `dl.google.com` downloads and persists ccache. Artifacts land in `~/hulk-ci/artifacts/`. `--list`, `--job`, `--skip REGEX` are available. `android-apk` needs Gradle in WSL; build the APK on Windows instead.

Gradle on Windows can fail with `Unable to establish loopback connection` (JDK AF_UNIX socket under `%TEMP%`); `dev.ps1` sets `-Djdk.net.unixdomain.tmpdir` to avoid it.

## Script portability

- **Do not edit `tools/build_xbe_android.py` casually**: its exact bytes are part of the private object-cache key (`tools/link_hulk_cached.py`). Any byte change forces the user to recompile the whole game on the RP6. Change it only when the compile recipe really changes, and say so.
- NDK tool lookups go through `tools/ndk_tools.py` (`tool()` adds `.exe`/`.cmd` on Windows; `NDK_HOSTS` includes `windows-x86_64`). Use it for any new NDK/LLVM invocation.
- POSIX/Termux-only by design: `tools/install_hulk_diagnostic.py` (`O_NOFOLLOW`/`dir_fd` hardening), `tools/run_hulk_next.sh`, `tools/run_hulk_diagnostic.sh`, `native/vulkan_experiment/run_android_probe.sh` (run on the RP6 in Termux). Test them in WSL, not Windows.
- New tool scripts should provide `--self-test` and/or a `test_*.py`, and be wired into the relevant workflow.

## Editor tooling

- clangd (`.clangd`): flags from `compile_commands.json` (NDK aarch64 sysroot, C++20). Regenerate with `dev.ps1 compile-db` after `.cxx` changes.
- pyright (`pyrightconfig.json`, installed via `pip install pyright`): `basic` mode, Linux platform, `tools/` on the import path. Errors are real; Optional-type findings are warnings.

## Validating a change

Local first (user decision 2026-11-29): validate every fix on the PC and send the locally built APK. GitHub Actions is the final check and the release record, so do not wait on it for each fix. Pushes still trigger it; check its result before calling a version final, and before any merge request.

1. `.\tools\dev.ps1 validate` runs the Windows tests and publish-safety scan. It then runs, in WSL, every workflow a push of the changes would trigger (`tools/local_validate.py` applies the workflows' `push` `branches:`/`paths:` filters against `origin/<branch>`), plus `extra` workflows whose paths match but whose branch filter skips this branch. When `android-apk` is selected, it builds `apk-vk` on Windows. On a clean, committed tree it records `build/local-apk/<rev>/app-debug.apk` with `validation.txt` (revision, SHA-256, signer digest, workflows). Commit before building an APK for the user: the APK embeds `git rev-parse HEAD` and the module must match it.
2. Equivalence: the local APK uses the same pinned JDK/Gradle/AGP/NDK/build-tools and the same stable debug key as CI, so the signer digest must match CI's. Built on a different host, it is functionally equivalent, not byte-identical. `android-apk` itself cannot run in WSL; everything else runs its real steps through `run_ci_local.py`.
3. On the RP6: `.\tools\dev.ps1 cycle` (or `rp6 run`). Never claim gameplay/rendering results that were not observed on hardware; automated runs only prove what their report and screenshots show.

## Device loop (RP6 over adb)

- Connect: USB debugging, or Wi-Fi debugging where the **user** runs `adb pair HOST:PORT` (pairing codes are theirs), then `.\tools\dev.ps1 rp6 connect HOST:PORT`. `rp6 status`: model, Android, battery temperature, thermal status, free storage, installed version.
- `rp6 install` = `adb install -r`: saves, the imported game folder and module survive. `rp6 run [--install] [--module ZIP] [--script 600:START,900:A] [--frames N]` force-stops the app, pushes/imports the module through the same validation as the picker, autoplays, polls every 5 s, takes screenshots and stops on completion, crash (process gone / native signal in `logcat -b crash`), stall (no report growth, 120 s), timeout (900 s) or battery >= 45 C. Artifacts: `build/rp6-runs/<stamp>-<rev>/` (report, summary.json, crash log, PNGs; newest 20 kept; refuses with < 5 GB free). Each run prints a comparison with the previous one; `rp6 compare A B` for any pair.
- Collect mode (launcher "Coletar erros", extra `collect` / `hulk_collect`): Vulkan runs skip unsupported draws and drop rejected NV2A methods, printing each reason once (`HULK COLLECT FIRST/REASON/SUMMARY`). Use it to gather many gaps per device run, then fix them in a strict build. Images from a collect run are not evidence. Default runs stay strict.
- Debug-APK automation hooks (inert without extras): launcher extras `hulk_import_module` (path must be inside `Android/data/com.hulkpocket.diagnostic/files`), `hulk_autoplay`, `hulk_vulkan`, `hulk_input_script`, `hulk_frame_limit`; results in that folder (`launcher-status.txt`, `run-status.txt`, `last-report.txt`). An input script replaces physical input for that run (16 buttons, 12-frame pulses, max 64; `native/hulk_pad_script.h`).

## Module on the PC (replaces Termux)

- `.\tools\dev.ps1 rp6 pull-xbe` copies the imported `default.xbe` from the debug app (run-as, SHA-256 checked) to `game-data\` (git-ignored, blocked by the pre-commit hook). `.\tools\dev.ps1 module-pc` runs `tools/pc_module.py` in WSL: pinned SDK/config clones, x86-64 `xbe_recomp_host`, recompilation, XPP seeds, **parallel** object compilation (all cores) into the exact cache layout/fingerprint of `build_xbe_android.py`, then the unchanged `link_hulk_cached.py` and `export_hulk_preview.py` -> `build/pc-module/HulkPocket-module.zip` + `module.json`. Work dir `~/hulk-pc`, incremental (stamps, object cache).
- Equivalence: `python3 tools/pc_module.py --self-test` compiles the CI synthetic recompile with the original sequential tool and the parallel driver and requires the same cache directory and byte-identical objects. PC NDK clang differs from Termux clang, so PC and device modules are functionally, not bitwise, equivalent: confirm with `rp6 run` reaching the same point.
- Module compatibility is the module ABI, not the commit (`tools/module_abi.py`): a hash of the module-side native sources and their includes, the link/compile recipes and generators, the SDK/config/`x86_context.h`/NDK pins and `EPOCH`. The APK embeds `native/hulk_module_abi.properties` (`BuildConfig.MODULE_ABI`); format-2 modules carry `module_abi`, format-1 modules are accepted only for verified `legacy_revisions`. After changing any module-side input run `python3 tools/module_abi.py --write` (CI `--check` fails otherwise); bump `EPOCH` for a semantic contract change no hashed byte shows. `tools/Gerar-Modulo.ps1` reuses a matching local module and rebuilds only when the ABI or XBE differs.

## References and anticipation

- `docs/thunderclap-api-coverage.md` (regenerate with `python tools/thunderclap_gap.py --thunderclap <WSL ~/hulk-pc/thunderclap via \\wsl.localhost> --markdown docs/thunderclap-api-coverage.md`): every platform API the title calls (per Thunderclap) vs what HulkPocket intercepts. Check it before device runs to anticipate blockers (e.g. `D3DDevice_DrawVerticesUP`, `SetVerticalBlankCallback`, visibility tests). Thunderclap's code license is unverified: use its docs/addresses as facts, never copy code.
- Live renderer coverage to keep in mind (see docs/vulkan-runtime-experiment.md): vblank callback delivery, DrawVerticesUP adapter, auxiliary color-only effect targets (one VulkanCore per smaller extent, data through guest memory), two-sided lighting via the title's SetBackMaterial, live CopyRects (0x0037F3B0, supplemental symbol; the XDK body would blit on NV2A 2D subchannels). Host callback IDs live in native/xbe_graphics_boundary.h and are checked unique at compile time.
- RX 6600: reachable from WSL only via Mesa `dzn` (Vulkan on D3D12), which Ubuntu 24.04's Mesa does not ship; a native Windows build needs MSVC. Not installed by decision; lavapipe (CI) and the Adreno 740 (rp6) are the validation targets.

## Limits

- Disk: `dev.ps1 disk` reports C: free space and build/cache sizes. Local CI deletes RUNNER_TEMP of passing jobs (`--keep-temp` keeps it); rp6 keeps 20 runs; pc_module refuses with < 10 GB free.
- Device runs: timeout 900 s, stall 120 s, battery 45 C (overridable); the app is force-stopped on any limit and the reason is recorded.

## Token economy (user rule, 2026-12-05)

- Use RTK for every compatible command when installed; build on existing context, handoffs and docs.
- Do not repeat finished investigations, analyses or validations; no general audits unless needed.
- Read only relevant files and excerpts; filter logs locally (grep/tail) before reading them.
- No subagents or long reasoning for simple tasks; no unneeded scripts or docs; batch safe related steps.
- Final reports short and factual, no repetition. Never trade code quality, safety, game fidelity or performance for savings.

## Handoff from ChatGPT — 2026-12-05

Read this section as a dated historical checkpoint, not a substitute for inspecting HEAD, the local working tree, and the latest device reports. Start with git status, recent history, existing documentation and build provenance; do not discard local changes. Use the existing scripts and RTK if configured. Prefer focused inspection over repeatedly reading huge logs.

### Current release and validation state

- Development target: Retroid Pocket 6, Snapdragon 8 Gen 2 / Adreno 740, Android ARM64, Vulkan first. Aim for native 30 FPS sustained (33.33 ms/frame), faithful gameplay and stable audio. Experimental 60 FPS is not the current priority.
- Last code revision observed remotely on 2026-12-05: `d66dab787ed5ed921fee34c80fc14d5c2b895d44`. Its Android ARM64 smoke and XboxXBE-Recomp ARM64 workflows passed (runs 47274745180 and 47274745234).
- Recent code changes: `7c8a34c` records/replays native RP6 controller states by guest frame; `5f3481a` validates route identity and confirmed gameplay benchmark windows; `fb83aee` normalizes Windows ADB line endings during capture export; `d66dab7` derives neutral controller tails for stable benchmark scenes.
- Last APK workflow observed successful: run 47272243193 at `5f3481a`. This does not establish an APK or compatible module for the latest code revision. No GitHub Release was listed at the checkpoint. Recheck before reporting.
- Historical release target was 0.4.0 RC1, following 0.3.1 Playable Preview Dev; verify actual version from source rather than assuming it is unchanged.

### Historical physical benchmarks (not current HEAD measurements)

| Metric | Earlier baseline | Phase 2 | Later physical run |
|---|---:|---:|---:|
| Mean FPS | 18.298 | 26.267 | 28.411 |
| Mean frame time (ms) | 54.649 | 38.070 | 35.197 |
| Heavy frame time (ms) | 60.19 | 39.00 | 35.241 |
| P95 (ms) | 71 | 45 | 42 |
| P99 (ms) | 79.5 | 50.5 | 50.5 |
| 1% low (FPS) | 9.601 | 13.402 | 14.106 |
| Peak RSS (MiB) | 1500 | 876.6 | 309.9 |

Later physical run: 4560 frames over 160.46 s; heavy draw processing 16.487 ms, replay 10.691 ms, guest residual 15.784 ms, Vulkan presentation 1.373 ms. Vulkan reserved memory 96 MiB; extra texture versions 11.15 MiB; 9160 decodes and 8312 evictions; 25342 color readbacks, about 15 GB GPU-to-CPU. Swapchain rebuilt once, 4560 presentations, zero fallbacks or surface errors; audio underruns/overruns zero. Historical preceding memory figures: RSS 627.9 MiB, Vulkan 416 MiB, extra texture versions 322.2 MiB. Reports previously referenced as HulkPocket-preview(7).txt and (8).txt; verify local originals and embedded revision/settings before treating as comparable. A historical physically validated revision was `26fad41e31cf086d24867fa18eb127694ed90953`; do not assume latest code has been tested on hardware.

### Priorities and acceptance

1. Establish reproducible RP6 route baselines using the new recording/replay tooling; confirm actual gameplay windows, same settings, thermal conditions, and report provenance. Compare median/mean, P95/P99, 1% low, memory, audio, and visual correctness.
2. Profile draws and guest execution (Simpleperf where feasible): granular state invalidation, cache reuse, fewer binds/allocations, and measured compiler tuning (O2/O3/LTO/PGO only if justified).
3. Reduce unnecessary GPU-to-CPU readbacks, restore/copy operations and fence waits, especially bloom/blur/auxiliary targets. Maintain guest-visible coherence, strict rendering semantics and correctness; never skip required work to improve counters.
4. Improve adaptive texture retention and partial uploads where evidence supports it. Protect the established swapchain, memory and audio gains.
5. Verify lifecycle, saves, input, mission progression, physics, AI, visual effects and launcher behavior. Limit excessive logs in normal gameplay; preserve opt-in diagnostics.

Historical RC1 goals: sustained 30 FPS, frame time <=33.33 ms, P95 near 33.33 ms, aspirational 1% low >=25 FPS, RSS peak <350 MiB, persistent swapchain, no crashes/regressions, zero audio underrun/overrun, working physical controls, compatible saves, matching APK/module. These are acceptance goals, not proven results. Report remaining gaps honestly.

### Required handoff for every testable update

Always include a short Portuguese physical-test section: exact revision and APK link or verified local path; exact PowerShell update/build/install commands; WSL module-generation command using the actual APK SHA-256 if the current tooling requires it; module path (normally `build/pc-module/HulkPocket-module.zip`); matching APK/module revision; launcher options (Vulkan on, experimental 60 FPS off, profiling off for normal benchmark, widescreen on unless testing a different setting); route, duration and what to verify. Inspect current script help before inventing flags. Never provide a guessed artifact link or claim a module exists without checking. Private game-derived modules remain local, never uploaded. Local build/test first; CI final check, with physical RP6 evidence required for gameplay claims. Keep the user's existing installation and saves intact.

After each meaningful change, maintain concise milestone notes in docs with measured results and remaining blockers. Keep CLAUDE.md as durable operational guidance rather than a full log. Follow the existing hard rules above, especially branch/push policy and publication safety.
