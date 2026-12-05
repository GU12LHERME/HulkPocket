#!/usr/bin/env python3
"""Drive the Retroid Pocket 6 over adb: install, run, monitor, collect, compare.

Commands (all stdlib, Windows or Linux, needs `adb` on PATH or ANDROID_HOME):
  status                 device, Android, battery/thermal, storage, installed app
  connect HOST:PORT      Wi-Fi debugging (pairing is done by the user: adb pair)
  install [--apk P]      adb install -r (keeps saves, imported game and module)
  run [options]          force-stop, optional module import, autoplay, monitor
  summary [RUN]          print the compact summary of a run (default: latest)
  compare [A] [B]        compare two runs (default: the two latest)
  pull-xbe --out DIR     copy the imported default.xbe from the debug app (local only)

Run artifacts go to build/rp6-runs/<stamp>-<rev>/ (ignored by git): report.txt,
summary.json, logcat-crash.txt, screenshots. Only the newest --keep runs are kept.
Safety limits: run timeout, stall timeout (no report growth), battery temperature
ceiling, minimum free disk space; any limit force-stops the app and is recorded.
"""
from __future__ import annotations

import argparse
import collections
import hashlib
import xml.etree.ElementTree as ET
import datetime as dt
import json
import os
import pathlib
import re
import shutil
import shlex
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
PKG = "com.hulkpocket.diagnostic"
EXT = f"/sdcard/Android/data/{PKG}/files"
RUNS = ROOT / "build" / "rp6-runs"
DEFAULT_APK = ROOT / "android/app/build/outputs/apk/debug/app-debug.apk"


class Rp6Error(RuntimeError):
    pass


def adb_path() -> str:
    found = shutil.which("adb")
    if found:
        return found
    home = os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT") or ""
    for name in ("adb.exe", "adb"):
        candidate = pathlib.Path(home) / "platform-tools" / name
        if candidate.is_file():
            return str(candidate)
    raise Rp6Error("adb not found (install platform-tools or set ANDROID_HOME)")


def adb(*args: str, check: bool = True, timeout: float = 120, binary: bool = False, serial: str | None = None):
    cmd = [adb_path()] + (["-s", serial] if serial else []) + list(args)
    result = subprocess.run(cmd, capture_output=True, timeout=timeout)
    if check and result.returncode != 0:
        err = result.stderr.decode("utf-8", "replace").strip() or result.stdout.decode("utf-8", "replace").strip()
        raise Rp6Error(f"adb {' '.join(args[:3])} failed: {err[:300]}")
    return result.stdout if binary else result.stdout.decode("utf-8", "replace")


def normalize_lines(value: str) -> str:
    # adb shell on Windows can expand an Android newline to CR CR LF.
    return re.sub(r"\r+\n?", "\n", value)


def shell(cmd: str, serial: str | None = None, check: bool = False, timeout: float = 60) -> str:
    return normalize_lines(adb("shell", cmd, check=check, timeout=timeout, serial=serial)).strip()


def pick_device(serial: str | None) -> str:
    lines = [l.split() for l in adb("devices").splitlines()[1:] if l.strip()]
    ready = [l[0] for l in lines if len(l) >= 2 and l[1] == "device"]
    if serial:
        if serial not in ready:
            raise Rp6Error(f"device {serial} not ready (adb devices: {lines})")
        return serial
    if not ready:
        states = ", ".join(f"{l[0]}={l[1]}" for l in lines if len(l) >= 2) or "none"
        raise Rp6Error("no authorized device (" + states + "). Connect the RP6 by USB with USB debugging "
                       "enabled, or pair Wi-Fi debugging (adb pair HOST:PORT) and run: rp6.py connect HOST:PORT")
    if len(ready) > 1:
        raise Rp6Error(f"several devices {ready}; pass --serial")
    return ready[0]


def git_revision() -> str:
    try:
        return subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def battery_temp_c(serial: str) -> float | None:
    m = re.search(r"temperature:\s*(\d+)", shell("dumpsys battery", serial))
    return int(m.group(1)) / 10 if m else None


def thermal_status(serial: str) -> str:
    m = re.search(r"Thermal Status:\s*(\d+)", shell("dumpsys thermalservice", serial))
    return m.group(1) if m else "?"


def device_status(serial: str) -> dict:
    prop = lambda k: shell(f"getprop {k}", serial)
    pkg = shell(f"dumpsys package {PKG}", serial)
    version = re.search(r"versionName=(\S+)", pkg)
    df = shell("df -k /sdcard | tail -1", serial).split()
    return {
        "serial": serial,
        "model": f"{prop('ro.product.manufacturer')} {prop('ro.product.model')}",
        "android": prop("ro.build.version.release"),
        "soc": prop("ro.soc.model") or prop("ro.board.platform"),
        "battery_c": battery_temp_c(serial),
        "thermal_status": thermal_status(serial),
        "sdcard_free_gb": round(int(df[3]) / 1048576, 1) if len(df) >= 4 and df[3].isdigit() else None,
        "app_version": version.group(1) if version else None,
    }


def installed_apk_hash(serial):
    paths = shell(f"pm path {PKG}", serial, check=True).splitlines()
    if len(paths) != 1 or not paths[0].startswith("package:"):
        raise Rp6Error("expected one installed APK")
    digest = shell("sha256sum " + shlex.quote(paths[0][8:]), serial, check=True).split()
    if not digest or not re.fullmatch(r"[0-9a-f]{64}", digest[0]):
        raise Rp6Error("can't verify the installed APK")
    return digest[0]


def disk_free_gb(path: pathlib.Path) -> float:
    path.mkdir(parents=True, exist_ok=True)
    return shutil.disk_usage(path).free / 1e9


def prune_runs(keep: int) -> None:
    if not RUNS.is_dir():
        return
    runs = sorted((p for p in RUNS.iterdir() if p.is_dir()), key=lambda p: p.name)
    for old in runs[:-keep] if keep > 0 else []:
        shutil.rmtree(old, ignore_errors=True)


# ---------------------------------------------------------------- reports

PERF = re.compile(r"^D3D PERF (.*)$", re.M)
FRAME_STOP = "D3D diagnostic frame budget reached (offscreen; no gameplay claim)"


def pad_trace_frames(data: bytes) -> int:
    payload = data[5:]
    frames, remainder = divmod(len(payload), 19)
    if (data[:5] != b"HPAD1" or remainder or not 1 <= frames <= 10800
            or any(flag > 1 for flag in payload[::19])):
        raise Rp6Error("invalid HPAD1 controller trace")
    return frames


def pad_hold(data: bytes, start: int, frames: int) -> bytes:
    original_frames = pad_trace_frames(data)
    if not 0 < start <= original_frames or not start < frames <= 10800:
        raise Rp6Error("pad hold needs a recorded prefix and a bounded neutral tail")
    return data[:5 + 19 * start] + (b"\x01" + bytes(18)) * (frames - start)


def cmd_pad_hold(a) -> int:
    source, output = map(pathlib.Path, (a.source, a.output))
    if source.suffix != ".hpad" or output.suffix != ".hpad":
        raise Rp6Error("controller trace paths must end in .hpad")
    if output.exists() or output.with_suffix(".json").exists():
        raise Rp6Error("choose a new output path for the derived trace")
    if source.stat().st_size > 5 + 19 * 10800:
        raise Rp6Error("controller trace too large")
    data = source.read_bytes()
    meta = json.loads(source.with_suffix(".json").read_text(encoding="utf-8"))
    digest = hashlib.sha256(data).hexdigest()
    if meta["sha256"] != digest or meta["frames"] != pad_trace_frames(data):
        raise Rp6Error("source capture identity mismatch")
    derived = pad_hold(data, a.from_frame, a.frames)
    meta.update(frames=a.frames, sha256=hashlib.sha256(derived).hexdigest(),
                source_sha256=digest, neutral_from_frame=a.from_frame)
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("xb") as file:
        file.write(derived)
    with output.with_suffix(".json").open("x", encoding="utf-8") as file:
        json.dump(meta, file, indent=2)
    print(f"Derived route: {output} ({a.frames} frames, neutral from {a.from_frame})")
    return 0


def save_fingerprint(serial):
    """Hash save paths and contents on device, without copying or writing saves."""
    listing = shell("run-as "+PKG+" sh -c 'if [ -d files/preview-partition1 ]; then "
                    "find files/preview-partition1 -type f -exec sha256sum {} +; fi'",
                    serial, check=True, timeout=120)
    lines = sorted(listing.splitlines())
    if any(not re.match(r"^[0-9a-f]{64}\s+files/preview-partition1/", line) for line in lines):
        raise Rp6Error("cannot fingerprint save state")
    return hashlib.sha256("\n".join(lines).encode()).hexdigest()


def stop_kind(summary):
    for key in ("overheated", "timed_out", "stalled", "host_interrupt",
                "device_error", "guest_watchdog", "native_crash"):
        if summary.get(key):
            return key
    if "result=error" in summary.get("launcher", ""):
        return "launcher_error"
    stop = summary.get("stop", "").split("; last indirect target=", 1)[0]
    if stop == FRAME_STOP and summary.get("exit") is not None:
        return "frame_limit"
    if stop == "Android preview stop requested":
        source = summary.get("stop_source")
        return source if source in ("android_back", "activity_destroyed") else "android_stop_unknown"
    if summary.get("process_disappeared"):
        return "process_disappeared"
    return "guest_stop" if stop else "unknown"


def summarize(report: str, extra: dict | None = None, gameplay=None) -> dict:
    report = normalize_lines(report)
    s: dict = dict(extra or {})
    swaps = re.findall(r"D3D ORIGINAL SWAP OFFSCREEN PASS: presents=(\d+) draws=(\d+) vertices=(\d+) waits=(\d+)", report)
    if swaps:
        p, d, v, w = map(int, swaps[-1])
        s.update(presents=p, draws=d, vertices=v, waits=w)
    checksums = re.findall(r"^D3D FRAME CHECKSUM frame=(\d+)/", report, re.M)
    if checksums:
        s["last_checksum_frame"] = max(map(int, checksums))
    perf = PERF.findall(report)
    if perf:
        def parse_fields(line):
            return dict(kv.split("=", 1) for kv in line.split() if "=" in kv)
        windows = [parse_fields(line) for line in perf if not line.startswith("COUNTERS ")]
        if not windows:
            windows = [{}]
        # Legacy reports have one record; new records contain primary timing
        # and separate counter parts. Never borrow a previous window's counters.
        # Exports repeat the tail, so merge by the exact interval and part.
        unique = {int(w["session_intervals"]): w for w in windows if w.get("session_intervals", "").isdigit()}
        parts = {}
        for line in perf:
            if not line.startswith("COUNTERS "):
                continue
            p = parse_fields(line)
            interval, part = p.pop("session_intervals", ""), p.pop("perf_part", "")
            if interval.isdigit() and part.isdigit() and int(interval) in unique:
                parts[(int(interval), int(part))] = p
        for (interval, part), p in sorted(parts.items()):
            unique[interval].update(p)
        fields = unique[max(unique)] if unique else windows[-1]
        if unique:
            s["perf_windows_retained"] = len(unique)
            # Ordinary windows end at multiples of 60; the final bounded
            # present can report one fewer interval. Only use full windows
            # inside an explicitly selected gameplay segment.
            selected = sorted(unique.items())
            if gameplay:
                start, end = gameplay
                selected = [(i + 1, w) for i, w in selected if (i + 1) % 60 == 0 and start + 60 <= i + 1 <= end]
                s["gameplay_windows"] = [{"end": i, "draws": float(w.get("draws", 0))}
                                         for i, w in selected]
            heavy = [w for _, w in selected if float(w.get("draws", 0)) > 450]
            s["heavy_windows_retained"] = len(heavy)
            if heavy:
                for name in ("frame_ms","draw_ms","draws","replay_ms","guest_ms","decl_ms","tables_ms","push_ms","window_ms","present_thread_cpu_ms"):
                    values = [float(w[name]) for w in heavy if name in w]
                    if values:
                        s["heavy_" + name] = sum(values) / len(values)
                if s.get("heavy_frame_ms", 0) > 0:
                    s["heavy_fps"] = 1000 / s["heavy_frame_ms"]
        for m in re.finditer(r"^HULK REVISION apk=([0-9a-f]{40})(?: guest_opt=(O2|O3|unknown) module_sha256=([0-9a-f]{64})?)?",report,re.M):
            s["apk_revision"] = m.group(1)
            s["guest_opt"] = m.group(2) or "unknown"
            if m.group(3):
                s["module_sha256"] = m.group(3)
        for key in ("fps", "frame_ms", "draw_ms", "draws", "geom_ms", "guest_ms", "vblank_sleep_ms", "readback_ms",
                    "window_ms", "t_submit_ms", "t_decode_ms", "t_shader_ms", "t_pipeline_ms", "diag_draw_snapshots_avoided",
                    "replay_ms", "gpu_wait_ms", "rss_mb", "pss_mb", "rss_peak_mb", "pss_peak_mb",
                    "session_intervals", "session_ms", "session_fps", "session_frame_ms", "session_p95_upper_ms",
                    "session_p99_upper_ms", "session_1pct_low_est_fps", "pss_sample_frame",
                    "vk_total_submits", "vk_total_batches", "vk_total_color_reads", "vk_total_depth_reads",
                    "vk_total_tex_decodes", "vk_total_tex_hits", "vk_total_raw_hits", "vk_total_tex_evictions",
                    "vk_total_buffer_mb", "vk_total_image_req_mb", "vk_total_image_reserved_mb", "vk_total_image_blocks",
                    "vk_total_texture_host_mb", "vk_total_texture_entries", "vk_total_descriptor_copies",
                    "vk_total_descriptor_copy_calls", "vk_devices", "vk_gpu_color_copies", "vk_gpu_color_reuses",
                    "vk_gpu_color_bytes", "vk_gpu_color_guest_mismatches", "vk_total_render_passes", "vk_total_pass_reuses",
                    "vk_total_pipeline_binds", "vk_viewport_skips", "vk_scissor_skips", "vk_blend_constant_skips", "t_total_fence_wait_ms", "vk_cpu_to_gpu_bytes", "vk_gpu_to_cpu_bytes",
                    "vk_transient_decodes", "vk_transient_deferred_uploads", "vk_cache_snapshot_bytes_avoided", "vk_packed_color_compares", "vk_shader_local_hits", "vk_main_draw_batch_limit", "vk_main_peak_pending_draws", "vk_main_extended_draws", "vk_main_extended_geometry_capacity", "vk_main_extended_budget_flushes", "vk_gpu_timed_submits", "vk_gpu_timestamp_errors", "t_gpu_execution_ms",
                    "vk_submit_batch", "vk_submit_color_read", "vk_submit_depth_read", "vk_submit_texture",
                    "vk_submit_color_copy", "vk_submit_depth_copy", "vk_submit_restore", "vk_submit_init",
                    "vk_aux_color_reuses", "vk_aux_color_misses", "vk_aux_color_cpu_changes", "vk_restore_noops",
                    "vk_parked_color_host_bytes", "vk_deferred_color_copies", "vk_combined_color_copy_submits", "vk_color_mirror_builds", "vk_color_mirror_hits", "vk_guest_color_stores", "vk_texture_index_lookups", "vk_texture_index_candidates", "vk_descriptor_set_reuses", "vk_descriptor_set_misses",
                    "vk_descriptor_base_writes", "t_descriptor_ms", "vk_deferred_texture_uploads", "vk_combined_texture_submits", "vk_deferred_restores", "vk_combined_restore_submits", "slow_max_ms", "slow_max_interval", "slow_draw_ms", "slow_replay_ms",
                    "slow_guest_residual_ms", "slow_draws", "slow_readback_ms", "slow_window_ms", "slow_wait_ms", "slow_vblank_ms",
                    "slow_post_ms", "slow_over50", "slow_over67", "slow_over50_compile", "slow_compiles", "slow_pipelines", "slow_decodes", "vk_read_other", "vk_read_aux_guest", "vk_read_aux_entry",
                    "vk_read_target_switch", "vk_read_copyrects", "vk_read_present", "vk_read_sync", "vk_read_hit_other",
                    "vk_read_hit_aux_guest", "vk_read_hit_aux_entry", "vk_read_hit_target_switch", "vk_read_hit_copyrects",
                    "vk_read_hit_present", "vk_read_hit_sync", "vk_present_frames", "vk_present_submits", "vk_present_rebuilds",
                    "vk_present_fallbacks", "vk_present_unavailable", "vk_present_acquire_us", "vk_present_queue_us", "vk_present_wait_us", "vk_present_composed", "present_thread_cpu_ms",
                    "vk_present_suboptimal_acquire", "vk_present_suboptimal_present", "vk_present_caps_probes", "vk_present_caps_changes",
                    "vk_present_out_of_date", "vk_present_surface_lost", "vk_present_recovery_exhausted", "vk_present_generation_changes",
                    "vk_image_live_bytes", "vk_image_free_bytes", "vk_image_largest_free_bytes", "vk_image_freed_bytes",
                    "vk_image_released_bytes", "vk_image_free_ranges", "vk_image_allocations", "vk_image_frees",
                    "vk_image_pool_reuses", "vk_image_blocks_created", "vk_image_blocks_released", "vk_texture_version_groups",
                    "vk_texture_max_versions", "vk_texture_extra_version_bytes", "vk_texture_version_evictions",
                    "vk_texture_version_evicted_bytes", "vk_texture_version_prune_flushes", "vk_copy_full_overwrites",
                    "vk_copy_readbacks_avoided", "vk_copy_readback_bytes_avoided", "vk_copy_bulk_regions"):
            if key in fields:
                try:
                    s[key] = float(fields[key])
                except ValueError:
                    pass
        for key in ("shaders", "pipelines", "tex_cache", "vk_submits", "tex_decodes"):
            if key in fields:
                s[key] = fields[key]
    s["wsi_diagnostics"] = list(dict.fromkeys(re.findall(r"^HULK SWAPCHAIN (.*)$",report,re.M)))
    stops = [l for l in re.findall(r"^Guest stopped: (.*)$", report, re.M) if "Diagnostic session stopping" not in l]
    if stops:
        s["stop"] = stops[-1][:240]
    fails = re.findall(r"^(D3D VULKAN DRAW FAILURE .*)$", report, re.M)
    if fails:
        s["draw_failure"] = fails[-1][:240]
    m = re.search(r"underrun_frames=(\d+)", report)
    if m:
        s["audio_underruns"] = int(m.group(1))
    for key, pat in (("renderer", r"^HULK RENDERER (.*)$"), ("observers", r"^HULK OBSERVERS (.*)$"),
                     ("automation", r"^HULK AUTOMATION (.*)$"), ("vulkan_options", r"^HULK VULKAN OPTIONS (.*)$"),
                     ("display", r"^HULK DISPLAY (.*)$"), ("session", r"^HULK SESSION (.*)$"), ("vulkan_device", r"^Vulkan device: (.*)$"),
                     ("pad_trace", r"^HULK PAD TRACE mode=(record|replay)$"),
                     ("vblank", r"^HULK VBLANK SUMMARY (.*)$")):
        m = re.search(pat, report, re.M)
        if m:
            s[key] = m.group(1).strip()
    return s


COMPARE_KEYS = ("guest_opt", "presents", "draws", "session_fps", "heavy_fps", "heavy_frame_ms", "session_p95_upper_ms",
                "session_p99_upper_ms", "session_1pct_low_est_fps", "rss_peak_mb", "vk_present_frames", "vk_present_fallbacks", "fps", "frame_ms", "draw_ms", "guest_ms", "vblank_sleep_ms", "t_decode_ms",
                "t_submit_ms", "audio_underruns", "stop", "crashed", "timed_out", "exit")


def compare(a: dict, b: dict) -> list[str]:
    out = [f"{'metric':16} {a.get('revision','?')[:8]:>14} {b.get('revision','?')[:8]:>14}"]
    for key in COMPARE_KEYS:
        va, vb = a.get(key), b.get(key)
        if va is None and vb is None:
            continue
        mark = ""
        if isinstance(va, (int, float)) and isinstance(vb, (int, float)) and va != vb:
            mark = f"  ({vb - va:+.2f})" if isinstance(vb, float) or isinstance(va, float) else f"  ({vb - va:+d})"
        elif va != vb:
            mark = "  (changed)"
        out.append(f"{key:16} {str(va)[:40]:>14} {str(vb)[:40]:>14}{mark}")
    return out


def run_dirs() -> list[pathlib.Path]:
    return sorted((p for p in RUNS.glob("*") if (p / "summary.json").is_file()), key=lambda p: p.name)


def load_run(name: str | None, index: int = -1) -> dict:
    runs = run_dirs()
    if name:
        path = pathlib.Path(name)
        path = path if path.is_dir() else RUNS / name
    else:
        if len(runs) < abs(index):
            raise Rp6Error("not enough recorded runs")
        path = runs[index]
    return json.loads((path / "summary.json").read_text(encoding="utf-8")) | {"run": path.name}


# ---------------------------------------------------------------- commands

def cmd_status(a) -> int:
    serial = pick_device(a.serial)
    print(json.dumps(device_status(serial), indent=1))
    return 0


def cmd_connect(a) -> int:
    print(adb("connect", a.target).strip())
    print(adb("devices").strip())
    return 0


def cmd_install(a) -> int:
    serial = pick_device(a.serial)
    apk = pathlib.Path(a.apk or DEFAULT_APK)
    if not apk.is_file():
        raise Rp6Error(f"APK not found: {apk} (build it with tools/dev.ps1 apk-vk)")
    # -r replaces the app in place: saves, imported game folder and module stay.
    print(adb("install", "-r", str(apk), serial=serial, timeout=300).strip().splitlines()[-1])
    print("installed", apk.name, f"{apk.stat().st_size} bytes, workspace revision {git_revision()[:8]}")
    return 0


def cmd_run(a) -> int:
    record = getattr(a, "record_pad", False)
    replay = getattr(a, "replay_pad", None)
    if (record or replay) and (a.script or not 1 <= a.frames <= 10800):
        raise Rp6Error("controller capture/replay requires --frames 1..10800 and no --script")
    route = pathlib.Path(replay).resolve() if replay else None
    route_meta = None
    if route:
        if route.stat().st_size != 5 + 19 * a.frames or pad_trace_frames(route.read_bytes()) != a.frames:
            raise Rp6Error("use the exact controller trace frame count")
        route_meta = json.loads(route.with_suffix(".json").read_text(encoding="utf-8"))
        if route_meta["sha256"] != hashlib.sha256(route.read_bytes()).hexdigest():
            raise Rp6Error("controller trace SHA-256 mismatch")
    serial = pick_device(a.serial)
    if disk_free_gb(RUNS) < a.min_free_gb:
        raise Rp6Error(f"less than {a.min_free_gb} GB free for run artifacts")
    if not getattr(a, "out_dir", None):
        prune_runs(a.keep - 1)
    status0 = device_status(serial)
    if status0["battery_c"] is not None and status0["battery_c"] >= a.max_temp:
        raise Rp6Error(f"device already at {status0['battery_c']} C (limit {a.max_temp}); let it cool")
    thermal0 = status0["thermal_status"]
    if thermal0.isdigit() and int(thermal0) >= 3:
        raise Rp6Error(f"Android thermal status {thermal0} is already severe")
    stamp = dt.datetime.now().strftime("%Y%m%d-%H%M%S-%f")
    rev = git_revision()
    out = pathlib.Path(a.out_dir) if getattr(a, "out_dir", None) else RUNS / f"{stamp}-{rev[:8]}"
    out.mkdir(parents=True)
    if a.install:
        cmd_install(argparse.Namespace(serial=serial, apk=a.apk))
    apk_sha = installed_apk_hash(serial) if record or route or getattr(a, "verify_apk", False) else None
    if getattr(a, "expected_apk_sha", None) and apk_sha != a.expected_apk_sha:
        raise Rp6Error("installed APK SHA-256 mismatch")
    if route and not getattr(a, "benchmark_replay", False) and apk_sha != route_meta["apk_sha256"]:
        raise Rp6Error("installed APK differs from the recording")
    shell(f"am force-stop {PKG}", serial, check=True)
    save_before = save_fingerprint(serial) if record or route else None
    if route and save_before != route_meta["save_before"]:
        raise Rp6Error("initial saves differ from the recording")
    if route and route_meta["route_options"] != {"direct": a.direct, "gles": a.gles}:
        raise Rp6Error("renderer options differ from the recording")
    if record:
        # Keep the initial fingerprint even if collection is interrupted.
        (out / "pad-start.json").write_text(json.dumps({
            "save_before": save_before,
            "apk_sha256": apk_sha,
            "route_options": {"direct": a.direct, "gles": a.gles},
        }, indent=2), encoding="utf-8")
    shell(f"mkdir -p {EXT}", serial, check=True)
    shell(f"rm -f {EXT}/run-status.txt {EXT}/last-report.txt {EXT}/launcher-status.txt {EXT}/pad-input.hpad",
          serial, check=True)
    shell(f"run-as {PKG} rm -f files/preview-report.txt files/fault-note.txt", serial, check=True)
    extras = ["--ez", "hulk_autoplay", "true", "--ez", "hulk_vulkan", "false" if a.gles else "true"]
    if getattr(a, "direct", False):
        if a.gles:
            raise Rp6Error("direct presentation requires Vulkan")
        extras += ["--ez", "hulk_vulkan_swapchain", "true"]
    if a.module:
        module = pathlib.Path(a.module)
        if not module.is_file():
            raise Rp6Error(f"module zip not found: {module}")
        adb("push", str(module), f"{EXT}/HulkPocket-module.zip", serial=serial, timeout=300)
        extras += ["--es", "hulk_import_module", f"{EXT}/HulkPocket-module.zip"]
    if a.script:
        extras += ["--es", "hulk_input_script", a.script]
    if record or route:
        if route:
            adb("push", str(route), f"{EXT}/pad-input.hpad", serial=serial)
        extras += ["--ei", "hulk_pad_mode", "1" if record else "2"]
    expected_module = getattr(a, "expected_module_sha", None)
    if route and not expected_module:
        expected_module = route_meta["module_sha256"]
    if expected_module:
        extras += ["--es", "hulk_expected_module_sha", expected_module]
    if getattr(a, "dim", False):
        extras += ["--ez", "hulk_dim", "true"]
    if a.frames:
        extras += ["--ei", "hulk_frame_limit", str(a.frames)]
    adb("logcat", "-c", serial=serial, check=False)
    shell(f"am start -W -n {PKG}/.PreviewLauncherActivity " + " ".join(
        shlex.quote(x) for x in extras), serial, check=True)
    started = time.monotonic()
    last_size, last_growth, shots = -1, started, 0
    outcome = dict.fromkeys(("timed_out", "stalled", "overheated", "process_disappeared",
                             "host_interrupt", "device_error"), False)
    launcher = ""
    peak_temp = status0["battery_c"]
    checkpoints = []
    try:
        while True:
            time.sleep(a.poll)
            elapsed = time.monotonic() - started
            launcher = launcher or shell(f"cat {EXT}/launcher-status.txt 2>/dev/null", serial)
            if "result=error" in launcher:
                break
            status = shell(f"cat {EXT}/run-status.txt 2>/dev/null", serial)
            if status:
                break
            alive = shell(f"pidof {PKG}:game", serial)
            size = shell(f"run-as {PKG} stat -c %s files/preview-report.txt 2>/dev/null", serial)
            size = int(size) if size.isdigit() else -1
            if size != last_size:
                last_size, last_growth = size, time.monotonic()
            temp = battery_temp_c(serial)
            if temp is not None:
                peak_temp = temp if peak_temp is None else max(temp, peak_temp)
            thermal = thermal_status(serial)
            if (temp is not None and temp >= a.max_temp) or (thermal.isdigit() and int(thermal) >= 3):
                outcome["overheated"] = True
                break
            if a.screenshot_every and elapsed >= (shots + 1) * a.screenshot_every and shots < a.max_screenshots and alive:
                png = adb("exec-out", "screencap", "-p", serial=serial, binary=True, check=False)
                if png.startswith(b"\x89PNG"):
                    shots += 1
                    name = f"screen-{shots:02d}-{int(elapsed)}s.png"
                    (out / name).write_bytes(png)
                    if record or route:
                        tail = shell(f"run-as {PKG} tail -c 65536 files/preview-report.txt", serial)
                        frames = re.findall(r"^D3D FRAME CHECKSUM frame=(\d+)/", tail, re.M)
                        checkpoints.append({"file": name, "elapsed_s": round(elapsed, 1),
                                            "frame_near_capture": int(frames[-1]) if frames else None})
            if launcher and "result=ok" in launcher and not alive and elapsed > 20:
                outcome["process_disappeared"] = True
                break
            if time.monotonic() - last_growth > a.stall:
                outcome["stalled"] = True
                break
            if elapsed > a.timeout:
                outcome["timed_out"] = True
                break
    except KeyboardInterrupt:
        outcome["host_interrupt"] = True
    except (Rp6Error, subprocess.TimeoutExpired):
        outcome["device_error"] = True
    if any(outcome.values()) and not outcome["process_disappeared"]:
        shell(f"am force-stop {PKG}", serial)
        time.sleep(2)
    report = shell(f"cat {EXT}/last-report.txt 2>/dev/null", serial, timeout=120)
    if not report:
        report = adb("exec-out", "run-as", PKG, "cat", "files/preview-report.txt", serial=serial, check=False, binary=True).decode("utf-8", "replace")
    (out / "report.txt").write_text(report, encoding="utf-8")
    (out / "launcher-status.txt").write_text(launcher, encoding="utf-8")
    crash_log = adb("logcat", "-d", "-b", "crash", serial=serial, check=False)
    (out / "logcat-crash.txt").write_text(crash_log, encoding="utf-8")
    run_status = shell(f"cat {EXT}/run-status.txt 2>/dev/null", serial)
    (out / "run-status.txt").write_text(run_status, encoding="utf-8")
    exit_code = re.search(r"exit=(-?\d+)", run_status)
    stop_source = re.search(r"^stop_source=(\w+)$", run_status, re.M)
    watchdog = shell(f"run-as {PKG} grep -q 'Guest watchdog timeout' files/fault-note.txt "
                     "2>/dev/null && echo watchdog", serial)
    native_crash = any(PKG in line and re.search(r"Fatal signal|>>>\s*" + re.escape(PKG), line)
                       for line in crash_log.splitlines())
    summary = summarize(report, {
        "revision": rev, "started": stamp, "duration_s": round(time.monotonic() - started, 1),
        "exit": int(exit_code.group(1)) if exit_code else None, "screenshots": shots,
        "battery_c_start": status0["battery_c"], "battery_c_end": battery_temp_c(serial),
        "battery_c_peak": peak_temp, "apk_sha256": apk_sha,
        "checkpoints": checkpoints,
        "thermal_status_end": thermal_status(serial), "launcher": launcher.replace("\n", " ").strip(),
        "stop_source": stop_source[1] if stop_source else None,
        "guest_watchdog": watchdog == "watchdog",
        "native_crash": native_crash and watchdog != "watchdog",
        "crashed": native_crash and watchdog != "watchdog",
        **outcome,
    }, gameplay=getattr(a, "gameplay", None))
    summary["stop_kind"] = stop_kind(summary)
    expected_trace = "record" if record else "replay" if route else None
    if expected_trace and summary.get("pad_trace") != expected_trace:
        summary["pad_error"] = "APK did not confirm controller trace mode"
    if route and not getattr(a, "benchmark_replay", False):
        if summary.get("module_sha256") != route_meta["module_sha256"]:
            summary["pad_error"] = "runtime module differs from the recording"
    if record and not summary.get("pad_error") and exit_code:
        data = adb("exec-out", "cat", f"{EXT}/pad-input.hpad", serial=serial, binary=True, check=False)
        try:
            frames = pad_trace_frames(data)
            if not any(data[5::19]) or not summary.get("module_sha256"):
                raise Rp6Error("missing physical controller or runtime module identity")
            (out / "pad-input.hpad").write_bytes(data)
            (out / "pad-input.json").write_text(json.dumps({
                "frames": frames, "sha256": hashlib.sha256(data).hexdigest(),
                "save_before": save_before, "save_after": save_fingerprint(serial),
                "apk_sha256": apk_sha, "module_sha256": summary["module_sha256"],
                "route_options": {"direct": a.direct, "gles": a.gles},
            }, indent=2), encoding="utf-8")
            summary["pad_frames"] = frames
        except Rp6Error as error:
            summary["pad_error"] = str(error)
    (out / "summary.json").write_text(json.dumps(summary, indent=1), encoding="utf-8")
    print(f"run: {out.relative_to(ROOT)}")
    for key in ("stop_kind", "pad_frames", "pad_error", "presents", "fps", "frame_ms", "draw_ms", "stop", "exit", "crashed", "native_crash", "stalled",
                "timed_out", "overheated", "battery_c_end", "launcher"):
        if key in summary and summary[key] not in (None, False, ""):
            print(f"  {key}: {summary[key]}")
    runs = run_dirs()
    if len(runs) >= 2 and not a.no_compare:
        print("\n".join(compare(load_run(None, -2), summary)))
    bad = (any(outcome.values()) or summary["native_crash"] or summary["guest_watchdog"]
           or "result=error" in launcher or exit_code is None or summary.get("pad_error")
           or (expected_trace and summary["stop_kind"] not in ("frame_limit", "android_back")))
    return 2 if bad else 0


def cmd_summary(a) -> int:
    print(json.dumps(load_run(a.run), indent=1))
    return 0


def cmd_profile(a) -> int:
    """Rootless native instruction sampling of the manually running game."""
    serial = pick_device(a.serial)
    if not 5 <= a.duration <= 120:
        raise Rp6Error("profile duration must be 5..120 seconds")
    pid = shell(f"pidof {PKG}:game", serial)
    if not pid.isdigit():
        raise Rp6Error("start gameplay manually first; expected one :game PID")
    prefs_xml = adb("exec-out", "run-as", PKG, "cat", "shared_prefs/PreviewLauncherActivity.xml", serial=serial)
    try:
        prefs = {x.get("name"): x.text or "" for x in ET.fromstring(prefs_xml)}
    except ET.ParseError as exc:
        raise Rp6Error("cannot read installed module metadata") from exc
    rev, opt, digest, module = (prefs.get(k, "") for k in ("moduleRevision", "moduleGuestOpt", "moduleSha", "module"))
    if rev != git_revision() or opt not in ("O2", "O3") or not re.fullmatch(r"[0-9a-f]{64}", digest) or not re.fullmatch(r"module-[0-9a-f-]{36}", module):
        raise Rp6Error("installed module/revision does not match this checkout")
    actual = shell(f"run-as {PKG} sha256sum files/{module}", serial, check=True, timeout=120).split()
    if not actual or actual[0] != digest:
        raise Rp6Error("installed module digest mismatch")
    symbols = ROOT / "build" / ("pc-module" if opt == "O2" else "pc-module-o3") / "private-symbols" / (rev + "-" + digest[:16])
    elf = symbols / "libhulk-code.so"
    if not elf.is_file():
        raise Rp6Error("matching private ELF missing; rebuild module with --profile-symbols")
    with elf.open("rb") as file:
        if hashlib.file_digest(file, "sha256").hexdigest() != digest:
            raise Rp6Error("private ELF digest mismatch")
    scripts = pathlib.Path(a.simpleperf_dir).resolve()
    for name in ("app_profiler.py", "binary_cache_builder.py", "simpleperf_report_lib.py"):
        if not (scripts / name).is_file():
            raise Rp6Error("invalid NDK simpleperf directory: " + name)
    out = ROOT / "build" / "rp6-profiles" / (dt.datetime.now().strftime("%Y%m%d-%H%M%S") + "-" + rev[:8] + "-" + opt)
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, ANDROID_SERIAL=serial)
    def run_script(name, *args):
        result = subprocess.run([sys.executable, str(scripts / name), *map(str, args)], cwd=out, env=env, timeout=a.duration+180)
        if result.returncode:
            raise Rp6Error(f"{name} failed; see private directory {out}")
    print(f"Profiling :game PID {pid}, {opt}, revision {rev[:8]} (no root)")
    run_script("app_profiler.py", "-p", PKG, "--disable_adb_root", "-nb",
               "-r", f"-e task-clock:u -f 99 --duration {a.duration}")
    if shell(f"pidof {PKG}:game", serial) != pid:
        raise Rp6Error("game process changed during recording; do not compare")
    run_script("binary_cache_builder.py", "-i", "perf.data", "-lib", symbols, "--disable_adb_root")
    sys.path.insert(0, str(scripts))
    from simpleperf_report_lib import ReportLib
    lib = ReportLib()
    lib.SetRecordFile(str(out / "perf.data"))
    lib.SetSymfs(str(out / "binary_cache"))
    threads, functions, events = collections.Counter(), collections.Counter(), collections.Counter()
    samples = 0
    try:
        while (sample := lib.GetNextSample()) is not None:
            if sample.pid != int(pid):
                continue
            symbol = lib.GetSymbolOfCurrentSample()
            event = lib.GetEventOfCurrentSample()
            period = int(sample.period)
            events[str(event.name)] += period
            threads[(int(sample.tid), str(sample.thread_comm))] += period
            functions[(str(symbol.dso_name), str(symbol.symbol_name))] += period
            samples += 1
    finally:
        lib.Close()
    if not samples:
        raise Rp6Error("no samples from :game; device permission or target selection prevented profiling")
    total = sum(functions.values())
    report = {"revision": rev, "guest_opt": opt, "module_sha256": digest, "pid": int(pid),
              "samples": samples, "event_periods": dict(events),
              "threads": [{"tid": k[0], "thread": k[1], "period": v} for k,v in threads.most_common()],
              "hotspots": [{"dso": k[0], "symbol": k[1], "period": v, "percent": 100*v/total if total else 0}
                           for k,v in functions.most_common(80)]}
    (out / "hotspots.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"Private CPU sample summary: {out / 'hotspots.json'}")
    return 0


def cmd_report(a) -> int:
    print(json.dumps(summarize(pathlib.Path(a.file).read_text(encoding="utf-8",errors="replace")),indent=1))
    return 0


def cmd_compare(a) -> int:
    first = load_run(a.a) if a.a else load_run(None, -2)
    second = load_run(a.b) if a.b else load_run(None, -1)
    print("\n".join(compare(first, second)))
    return 0


def cmd_pull_xbe(a) -> int:
    serial = pick_device(a.serial)
    prefs = adb("exec-out", "run-as", PKG, "cat", "shared_prefs/PreviewLauncherActivity.xml", serial=serial, check=False)
    disc = re.search(r'name="disc">([^<]+)<', prefs)
    sha = re.search(r'name="discSha">([0-9a-f]{64})<', prefs)
    if not disc or not sha or not re.fullmatch(r"disc-[0-9a-f-]{36}", disc.group(1)):
        raise Rp6Error("no imported game folder in the debug app (import it once in the launcher)")
    data = adb("exec-out", "run-as", PKG, "cat", f"files/{disc.group(1)}/default.xbe", serial=serial, binary=True, timeout=300)
    import hashlib
    if hashlib.sha256(data).hexdigest() != sha.group(1):
        raise Rp6Error("pulled default.xbe does not match the imported SHA-256")
    out = pathlib.Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    target = out / "default.xbe"
    target.write_bytes(data)
    print(f"default.xbe -> {target} ({len(data)} bytes, sha256 {sha.group(1)[:16]}...) [local only, git-ignored]")
    return 0


def self_test() -> None:
    sample = b"\x01" + bytes([23]) * 18
    assert pad_hold(b"HPAD1" + sample * 2, 1, 3) == b"HPAD1" + sample + (b"\x01" + bytes(18)) * 2
    status = normalize_lines("exit=5\r\r\nstop_source=android_back\r\r\n")
    source = re.search(r"^stop_source=(\w+)$", status, re.M)
    assert source and source[1] == "android_back"
    captured = summarize("HULK PAD TRACE mode=record\r\r\n"
                         "Guest stopped: Android preview stop requested; last indirect target=FE0003A8\r\r\n",
                         {"stop_source": source[1]})
    assert captured["pad_trace"] == "record"
    assert stop_kind(captured) == "android_back"
    assert pad_trace_frames(b"HPAD1" + bytes([1]) + bytes(18)) == 1
    for malformed in (b"HPAD0" + bytes(19), b"HPAD1" + bytes(18), b"HPAD1\x02" + bytes(18)):
        try:
            pad_trace_frames(malformed)
        except Rp6Error:
            pass
        else:
            raise AssertionError("accepted malformed controller trace")
    assert stop_kind({"exit": 0, "stop": FRAME_STOP}) == "frame_limit"
    for source in ("android_back", "activity_destroyed", "android_stop_unknown"):
        summary = {"stop": "Android preview stop requested; last indirect target=00000000",
                   "stop_source": source}
        assert stop_kind(summary) == source
        assert stop_kind(dict(summary, timed_out=True)) == "timed_out"
    assert stop_kind({"process_disappeared": True}) == "process_disappeared"
    segment = summarize("D3D PERF session_intervals=59 draws=900\n"
                        "D3D PERF session_intervals=119 draws=500\n"
                        "D3D PERF session_intervals=179 draws=600\n", gameplay=(60, 180))
    assert segment["heavy_draws"] == 550
    assert [w["end"] for w in segment["gameplay_windows"]] == [120, 180]
    report = "\n".join([
        "HULK RENDERER Vulkan experimental", "HULK OBSERVERS SetMaterial=1 SetBackMaterial=1 SetLight=1 LightEnable=1",
        "D3D ORIGINAL SWAP OFFSCREEN PASS: presents=631 draws=10379 vertices=910032 waits=1261 (reduced diagnostic)",
        "D3D PERF frames=60 elapsed_ms=3234.581 fps=18.55 frame_ms=53.910 draw_ms=26.765 draws=1.0 guest_ms=11.782 shaders=6/20252/0",
        "Guest stopped: Unsupported captured shader replay profile: two-sided lighting without observed back material; last indirect target=0032AA70",
        "Guest stopped: Diagnostic session stopping; last indirect target=FE0003A8",
        "HULK AAUDIO SUMMARY started=1 underrun_frames=54391 overrun_frames=0 error=0",
    ])
    s = summarize(report, {"revision": "abc"})
    assert s["presents"] == 631 and s["fps"] == 18.55 and s["draw_ms"] == 26.765 and s["shaders"] == "6/20252/0"
    assert s["stop"].startswith("Unsupported captured shader replay profile") and s["audio_underruns"] == 54391
    assert s["observers"].endswith("LightEnable=1")
    b = dict(s, presents=700, fps=20.0, revision="def", stop=None)
    lines = compare(s, b)
    assert any(l.startswith("presents") and "(+69)" in l for l in lines)
    assert any(l.startswith("stop") and "(changed)" in l for l in lines)
    heavy="D3D PERF frames=60 draws=500 frame_ms=36 replay_ms=10 session_intervals=59"
    light="D3D PERF frames=60 draws=30 frame_ms=33 session_intervals=119"
    latest="D3D PERF frames=60 draws=510 frame_ms=34 replay_ms=8 session_intervals=179 vk_present_frames=120"
    report2="\n".join(["HULK REVISION apk="+"a"*40+" guest_opt=O3 module_sha256="+"b"*64,heavy,light,latest,latest])
    s2=summarize(report2)
    assert s2["perf_windows_retained"]==3 and s2["heavy_windows_retained"]==2
    assert s2["heavy_frame_ms"]==35 and s2["heavy_replay_ms"]==9
    assert s2["guest_opt"]=="O3" and s2["module_sha256"]=="b"*64 and s2["vk_present_frames"]==120
    primary="D3D PERF frames=60 draws=500 frame_ms=34 session_intervals=239 session_p99_upper_ms=44.5"
    part1="D3D PERF COUNTERS session_intervals=239 perf_part=1 vk_present_frames=240"
    part2="D3D PERF COUNTERS session_intervals=239 perf_part=2 vk_gpu_to_cpu_bytes=123456"
    orphan="D3D PERF COUNTERS session_intervals=299 perf_part=1 vk_present_frames=300"
    old="D3D PERF COUNTERS session_intervals=179 perf_part=1 vk_gpu_to_cpu_bytes=99"
    s3=summarize("\n".join([latest,old,primary,part1,part2,orphan,primary,part2]))
    assert s3["perf_windows_retained"]==2 and s3["heavy_windows_retained"]==2
    assert s3["session_p99_upper_ms"]==44.5 and s3["vk_present_frames"]==240 and s3["vk_gpu_to_cpu_bytes"]==123456
    print("rp6 report parsing tests passed")


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--serial")
    p.add_argument("--self-test", action="store_true")
    sub = p.add_subparsers(dest="cmd")
    sub.add_parser("status")
    c = sub.add_parser("connect"); c.add_argument("target")
    i = sub.add_parser("install"); i.add_argument("--apk")
    r = sub.add_parser("run")
    r.add_argument("--install", action="store_true", help="install the APK first (keeps app data)")
    r.add_argument("--apk")
    r.add_argument("--module", help="HulkPocket-module.zip to import before playing")
    pad = r.add_mutually_exclusive_group()
    pad.add_argument("--script", help="input script, e.g. 600:START,900:A (12-frame pulses, max 64)")
    pad.add_argument("--record-pad", action="store_true", help="record the physical controller by guest frame")
    pad.add_argument("--replay-pad", help="replay a local .hpad capture")
    r.add_argument("--dim", action="store_true", help="dim only the Android game window")
    r.add_argument("--frames", type=int, default=0, help="guest frame limit (default: app's 10800)")
    r.add_argument("--gles", action="store_true")
    r.add_argument("--direct", action="store_true", help="enable direct Vulkan presentation")
    r.add_argument("--timeout", type=float, default=900)
    r.add_argument("--stall", type=float, default=120, help="seconds without report growth")
    r.add_argument("--max-temp", type=float, default=45.0, help="battery temperature ceiling (C)")
    r.add_argument("--poll", type=float, default=5)
    r.add_argument("--screenshot-every", type=float, default=60)
    r.add_argument("--max-screenshots", type=int, default=10)
    r.add_argument("--keep", type=int, default=20)
    r.add_argument("--min-free-gb", type=float, default=5)
    r.add_argument("--no-compare", action="store_true")
    s = sub.add_parser("summary"); s.add_argument("run", nargs="?")
    hold = sub.add_parser("pad-hold", help="derive a new route with a neutral controller tail")
    hold.add_argument("source")
    hold.add_argument("output")
    hold.add_argument("--from-frame", type=int, required=True, help="first neutral frame (zero-based)")
    hold.add_argument("--frames", type=int, required=True, help="total output frame count")
    report = sub.add_parser("report"); report.add_argument("file")
    profile = sub.add_parser("profile"); profile.add_argument("--simpleperf-dir",required=True); profile.add_argument("--duration",type=int,default=30)
    cp = sub.add_parser("compare"); cp.add_argument("a", nargs="?"); cp.add_argument("b", nargs="?")
    x = sub.add_parser("pull-xbe"); x.add_argument("--out", default=str(ROOT / "game-data"))
    a = p.parse_args()
    if a.self_test:
        self_test()
        return 0
    handlers = {"status": cmd_status, "connect": cmd_connect, "install": cmd_install, "run": cmd_run, "pad-hold": cmd_pad_hold,
                "summary": cmd_summary, "report": cmd_report, "profile": cmd_profile, "compare": cmd_compare, "pull-xbe": cmd_pull_xbe}
    if a.cmd not in handlers:
        p.print_help()
        return 1
    try:
        return handlers[a.cmd](a)
    except (Rp6Error, OSError, ValueError, KeyError, subprocess.TimeoutExpired) as error:
        print(f"rp6: {error}", file=sys.stderr)
        return 3


if __name__ == "__main__":
    sys.exit(main())
