#!/usr/bin/env python3
"""Build HulkPocket-module.zip on the PC (WSL2/Linux) instead of Termux on the RP6.

Pipeline (same tools as tools/run_hulk_next.sh, unchanged):
  pinned XboxXBERecomp + Hulk recomp config -> xbe_recomp_host (x86-64, cached)
  -> recompile_hulk_local.py -> XPP seeds (discover_hulk_xpp + extend_hulk_generated)
  -> parallel object compilation into the exact cache layout/fingerprint that
     build_xbe_android.py and link_hulk_cached.py use (identical flags)
  -> link_hulk_cached.py -> export_hulk_preview.py -> build/pc-module/HulkPocket-module.zip

The NDK r28c clang is wrapped as `clang++ --target=aarch64-linux-android29`
(the Termux-style compiler name the link tool expects). Game inputs and outputs
stay local: the XBE comes from game-data/ (git-ignored, see rp6.py pull-xbe),
work files live in ~/hulk-pc, and the zip in build/ (git-ignored).

  python3 tools/pc_module.py [--xbe PATH] [--jobs N]
  python3 tools/pc_module.py --self-test        # equivalence test, no game data
"""
from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from prepare_xbe_elf import prepare  # noqa: E402
from build_xbe_android import generated_sources  # noqa: E402
from guest_compile_variant import compile_flags, variant_fingerprint, VARIANTS  # noqa: E402

# Pinned external revisions (also used by .github/workflows/xbe-recomp-arm64.yml).
SDK_URL, SDK_REV = "https://github.com/TGP482/XboxXBERecomp.git", "27b9d7951e64a75967e41dd5c067dc3aa9ca28c1"
HULK_URL, HULK_REV = ("https://github.com/lookingcoding/hulk-ultimate-destruction-recomp-xbox-ver-.git",
                      "2ab4b5ec0edb414cf19baf457a8d603768536d86")
THUNDERCLAP_URL, THUNDERCLAP_REV = "https://github.com/matthewfcarlson/thunderclap.git", "f6ead5c8ad63fde00786aad0aeaacba0e8000f9a"
NDK_VERSION = "28.2.13676358"
COMPILE_FLAGS = compile_flags()


def log(msg: str) -> None:
    print(f"[pc-module {time.strftime('%H:%M:%S')}] {msg}", flush=True)


def run(cmd: list[str], **kw) -> subprocess.CompletedProcess:
    return subprocess.run([str(c) for c in cmd], check=True, **kw)


def ensure_repo(url: str, rev: str, dest: pathlib.Path) -> None:
    if (dest / ".git").is_dir():
        head = subprocess.run(["git", "-C", str(dest), "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
        if head == rev:
            return
    if dest.exists():
        shutil.rmtree(dest)
    run(["git", "init", "-q", dest])
    run(["git", "-C", dest, "fetch", "-q", "--depth", "1", url, rev])
    run(["git", "-C", dest, "checkout", "-q", "--detach", "FETCH_HEAD"])
    log(f"pinned {url.rsplit('/', 1)[-1]} at {rev[:12]}")


def ndk_root() -> pathlib.Path:
    for env in ("HULK_NDK", "ANDROID_NDK_HOME"):
        if os.environ.get(env):
            return pathlib.Path(os.environ[env])
    return pathlib.Path(os.environ.get("ANDROID_HOME", pathlib.Path.home() / "Android/Sdk")) / "ndk" / NDK_VERSION


def ndk_wrapper(work: pathlib.Path) -> pathlib.Path:
    """bin dir whose clang++ targets Android ARM64 (link/extend tools expect that name)."""
    real = ndk_root() / "toolchains/llvm/prebuilt/linux-x86_64/bin"
    if not (real / "clang++").is_file():
        raise SystemExit(f"Linux NDK {NDK_VERSION} not found at {real} (run tools/setup_wsl.sh)")
    out = work / "ndk-bin"
    out.mkdir(parents=True, exist_ok=True)
    wrapper = out / "clang++"
    body = f'#!/bin/sh\nexec "{real}/clang++" --target=aarch64-linux-android29 "$@"\n'
    if not wrapper.is_file() or wrapper.read_text() != body:
        wrapper.write_text(body)
        wrapper.chmod(0o755)
    for name in ("llvm-nm", "llvm-readelf", "llvm-cxxfilt", "llvm-objdump", "llvm-strip"):
        link = out / name
        if not link.exists():
            link.symlink_to(real / name)
    return out


def fingerprint(prepared: pathlib.Path, compiler: pathlib.Path, opt: str = "O2") -> str:
    """Byte-for-byte the algorithm of build_xbe_android.py / link_hulk_cached.py."""
    h = hashlib.sha256()
    h.update(subprocess.check_output([str(compiler), "--version"]))
    h.update(str(compiler.resolve()).encode())
    for f in sorted(prepared.rglob("*")):
        if f.is_file():
            h.update(str(f.relative_to(prepared)).encode())
            h.update(hashlib.sha256(f.read_bytes()).digest())
    h.update((ROOT / "tools/build_xbe_android.py").read_bytes())
    return variant_fingerprint(h, opt)


def compile_cache(generated: pathlib.Path, sdk: pathlib.Path, cache: pathlib.Path, ndk_bin: pathlib.Path,
                  jobs: int, opt: str = "O2") -> tuple[pathlib.Path, int, int]:
    compiler = ndk_bin / "clang++"
    with tempfile.TemporaryDirectory(prefix="hulk-pc-prep-") as tmp:
        prepared = pathlib.Path(tmp) / "prepared"
        prepare(generated, sdk, prepared)
        target = cache / fingerprint(prepared, compiler, opt)
        target.mkdir(parents=True, exist_ok=True)
        todo = [s for s in generated_sources(prepared) if not (target / (s.stem + ".o")).is_file()]
        total = len(generated_sources(prepared))

        def build(source: pathlib.Path) -> str:
            obj = target / (source.stem + ".o")
            pending = obj.with_suffix(".partial")
            subprocess.run([str(compiler), *compile_flags(opt), "-I", str(prepared), "-c", str(source), "-o", str(pending)],
                           check=True, capture_output=True)
            pending.replace(obj)
            return source.name

        done = 0
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            for name in pool.map(build, todo):
                done += 1
                if done % 25 == 0 or done == len(todo):
                    log(f"compiled {done}/{len(todo)} ({name})")
        return target, total - len(todo), len(todo)


def stamp_ok(path: pathlib.Path, data: dict) -> bool:
    return path.is_file() and json.loads(path.read_text()) == data


def build_module(a) -> int:
    revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    import module_abi
    abi = module_abi.compute(ROOT)
    if module_abi.load(ROOT)[0] != abi:
        log(f"warning: {module_abi.STORE} is stale; APKs built from this tree will reject the module (run tools/module_abi.py --write)")
    if a.expected_abi and a.expected_abi != abi:
        raise SystemExit(f"Module ABI mismatch: APK expects {a.expected_abi}, this tree builds {abi}")
    if a.expected_revision:
        # Compatibility is the module ABI, not the commit: an APK from another
        # revision is accepted only if that revision's tree has the same ABI.
        expected = subprocess.check_output(["git", "rev-parse", "--verify", a.expected_revision + "^{commit}"], cwd=ROOT, text=True).strip()
        if expected != revision and module_abi.compute(ROOT, expected) != abi:
            raise SystemExit(f"APK revision {expected[:7]} has a different module ABI than this tree ({revision[:7]})")
    log(f"guest optimization {a.guest_opt}, revision {revision}, module ABI {abi[:12]}")
    work = pathlib.Path(a.work).expanduser()
    work.mkdir(parents=True, exist_ok=True)
    xbe_src = pathlib.Path(a.xbe)
    if not xbe_src.is_file():
        raise SystemExit(f"XBE not found: {xbe_src} (on Windows: python tools/rp6.py pull-xbe)")
    free = shutil.disk_usage(work).free / 1e9
    if free < a.min_free_gb:
        raise SystemExit(f"only {free:.1f} GB free in {work}")
    xbe = work / "default.xbe"
    if not xbe.is_file() or xbe.read_bytes() != xbe_src.read_bytes():
        shutil.copyfile(xbe_src, xbe)
    xbe_sha = hashlib.sha256(xbe.read_bytes()).hexdigest()
    t0 = time.monotonic()
    sdk, hulk = work / "XboxXBERecomp", work / "hulk-recomp-config"
    ensure_repo(SDK_URL, SDK_REV, sdk)
    ensure_repo(HULK_URL, HULK_REV, hulk)
    ndk_bin = ndk_wrapper(work)
    recompiler = work / "recompiler" / "xbe_recomp_host"
    if not recompiler.is_file() or not stamp_ok(work / "recompiler.stamp", {"sdk": SDK_REV}):
        launcher = ["-DCMAKE_CXX_COMPILER_LAUNCHER=ccache", "-DCMAKE_C_COMPILER_LAUNCHER=ccache"] if shutil.which("ccache") else []
        run(["cmake", "-S", ROOT / "tools/xbe-recompiler-host", "-B", work / "recompiler", "-G", "Ninja",
             f"-DXBE_SDK_DIR={sdk}", "-DCMAKE_BUILD_TYPE=Release", *launcher], stdout=subprocess.DEVNULL)
        run(["cmake", "--build", work / "recompiler", "--target", "xbe_recomp_host", "--parallel", str(a.jobs)],
            stdout=subprocess.DEVNULL)
        (work / "recompiler.stamp").write_text(json.dumps({"sdk": SDK_REV}))
        log("recompiler built")
    base = work / "generated"
    base_stamp = {"xbe": xbe_sha, "sdk": SDK_REV, "hulk": HULK_REV}
    if not stamp_ok(work / "generated.stamp", base_stamp):
        if base.exists():
            shutil.rmtree(base)
        run([sys.executable, ROOT / "tools/recompile_hulk_local.py", "--xbe", xbe, "--sdk", sdk, "--upstream", hulk,
             "--recompiler", recompiler, "--generated", base])
        (work / "generated.stamp").write_text(json.dumps(base_stamp))
        log("game recompiled to C++ (local, never committed)")
    cache = work / ("object-cache" if a.guest_opt == "O2" else "object-cache-" + a.guest_opt.lower())
    _, reused, built = compile_cache(base, sdk, cache, ndk_bin, a.jobs, a.guest_opt)
    log(f"base objects: {reused} reused, {built} compiled with {a.jobs} jobs")
    seeds = subprocess.run([sys.executable, ROOT / "tools/discover_hulk_xpp.py", xbe, base], check=True,
                           capture_output=True, text=True).stdout.split()
    generated = base
    if seeds:
        key = hashlib.sha256(" ".join(seeds).encode()).hexdigest()[:12]
        generated = work / f"generated-xpp-{key}"
        args = [a for s in seeds for a in ("--seed", s)]
        run([sys.executable, ROOT / "tools/extend_hulk_generated.py", *args, "--recompiler", recompiler, "--base", base,
             "--output", generated, "--sdk", sdk, "--upstream", hulk, "--xbe", xbe, "--cache", cache, "--ndk-bin", ndk_bin,
             "--guest-opt", a.guest_opt])
        log(f"XPP seeds {' '.join(seeds)}")
    fvf = subprocess.run([sys.executable, ROOT / "tools/discover_hulk_fvf.py", xbe, generated], check=True,
                         capture_output=True, text=True).stdout.strip()
    if not re.fullmatch(r"[0-9A-Fa-f]{8}", fvf):
        raise SystemExit(f"FVF pointer unresolved: {fvf!r}")
    module = work / ("libhulk-code-current.so" if a.guest_opt == "O2" else "libhulk-code-" + a.guest_opt.lower() + ".so")
    env = dict(os.environ, HULK_FVF_SHADER=fvf)
    run([sys.executable, ROOT / "tools/link_hulk_cached.py", "--sdk", sdk, "--generated", generated, "--cache", cache,
         "--ndk-bin", ndk_bin, "--output", module, "--guest-opt", a.guest_opt], env=env)
    if subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip() != revision:
        raise SystemExit("Git revision changed during build; refusing to export a mislabeled module")
    out = ROOT / "build" / ("pc-module" if a.guest_opt == "O2" else "pc-module-" + a.guest_opt.lower()) / "HulkPocket-module.zip"
    out.parent.mkdir(parents=True, exist_ok=True)
    run([sys.executable, ROOT / "tools/export_hulk_preview.py", "--module", module, "--xbe", xbe, "--fvf", fvf,
         "--revision", revision, "--module-abi", abi, "--readelf", ndk_bin / "llvm-readelf", "--output", out, "--guest-opt", a.guest_opt])
    meta = {"revision": revision, "module_abi": abi, "guest_opt": a.guest_opt, "xbe_sha256": xbe_sha, "fvf": fvf, "sdk": SDK_REV, "hulk_config": HULK_REV,
            "module_sha256": hashlib.sha256(module.read_bytes()).hexdigest(), "seconds": round(time.monotonic() - t0, 1)}
    (out.parent / "module.json").write_text(json.dumps(meta, indent=1))
    if a.profile_symbols:
        # Exact unstripped ELF for simpleperf's binary cache. Private,
        # revision/variant/hash keyed; never part of the export archive.
        symbols = out.parent / "private-symbols" / (revision + "-" + meta["module_sha256"][:16])
        symbols.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(module, symbols / "libhulk-code.so")
        with (symbols / "guest-symbols.txt").open("w") as dest:
            subprocess.run([str(ndk_bin / "llvm-nm"), "-n", "--defined-only", str(module)], stdout=dest, check=True, text=True)
        (symbols / "module.json").write_text(json.dumps(meta, indent=1))
        log(f"PRIVATE profiling symbols: {symbols}")
    log(f"module ready: {out.relative_to(ROOT)} in {meta['seconds']} s (revision {revision[:8]}, fvf {fvf})")
    return 0


def self_test(jobs: int) -> None:
    """No game data: the synthetic XBE recompile from CI, compiled sequentially by the
    unchanged build_xbe_android.py and in parallel here, must land in the same cache
    directory with byte-identical objects."""
    work = pathlib.Path(tempfile.mkdtemp(prefix="hulk-pc-selftest-"))
    try:
        pinned = pathlib.Path.home() / "hulk-pc"
        sdk = pinned / "XboxXBERecomp"
        ensure_repo(SDK_URL, SDK_REV, sdk)
        ndk_bin = ndk_wrapper(pinned)
        recompiler = pinned / "recompiler" / "xbe_recomp_host"
        if not recompiler.is_file():
            run(["cmake", "-S", ROOT / "tools/xbe-recompiler-host", "-B", pinned / "recompiler", "-G", "Ninja",
                 f"-DXBE_SDK_DIR={sdk}", "-DCMAKE_BUILD_TYPE=Release"], stdout=subprocess.DEVNULL)
            run(["cmake", "--build", pinned / "recompiler", "--target", "xbe_recomp_host", "--parallel", str(jobs)],
                stdout=subprocess.DEVNULL)
            (pinned / "recompiler.stamp").write_text(json.dumps({"sdk": SDK_REV}))
        synth = work / "synthetic"
        run([sys.executable, ROOT / "tools/create_synthetic_xbe_recompile.py", "--output-dir", synth], stdout=subprocess.DEVNULL)
        generated = synth / "generated"
        run([recompiler, synth / "synthetic.toml", synth / "synthetic.xbe", generated], stdout=subprocess.DEVNULL)
        seq, par = work / "cache-seq", work / "cache-par"
        run([sys.executable, ROOT / "tools/build_xbe_android.py", "--sdk", sdk, "--generated", generated,
             "--ndk-bin", ndk_bin, "--termux", "--cache", seq, "--output", work / "seq.so"], stdout=subprocess.DEVNULL)
        target, reused, built = compile_cache(generated, sdk, par, ndk_bin, jobs)
        seq_dirs = [p.name for p in seq.iterdir() if p.is_dir()]
        assert seq_dirs == [target.name], f"fingerprint mismatch: {seq_dirs} vs {target.name}"
        seq_objs = sorted(p.name for p in (seq / target.name).glob("*.o"))
        par_objs = sorted(p.name for p in target.glob("*.o"))
        assert seq_objs == par_objs and seq_objs, f"object sets differ: {seq_objs} vs {par_objs}"
        for name in seq_objs:
            assert (seq / target.name / name).read_bytes() == (target / name).read_bytes(), f"object differs: {name}"
        again = compile_cache(generated, sdk, par, ndk_bin, jobs)
        assert again[2] == 0, "second pass recompiled objects"
        print(f"pc_module equivalence passed: {len(seq_objs)} objects byte-identical, cache {target.name[:12]}, "
              f"incremental rerun compiled 0")
    finally:
        shutil.rmtree(work, ignore_errors=True)


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--xbe", default=str(ROOT / "game-data" / "default.xbe"))
    p.add_argument("--work", default="~/hulk-pc")
    p.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    p.add_argument("--min-free-gb", type=float, default=10)
    p.add_argument("--guest-opt", choices=VARIANTS, default="O2", help="generated guest optimization (O3 experimental; isolated cache/output)")
    p.add_argument("--profile-symbols", action="store_true", help="save private matching ELF and address symbol map for simpleperf")
    p.add_argument("--expected-revision", help="APK git revision; refuse unless its module ABI equals this tree's")
    p.add_argument("--expected-abi", help="APK module ABI (BuildConfig.MODULE_ABI); refuse a different one")
    p.add_argument("--self-test", action="store_true")
    p.add_argument("--references", action="store_true", help="clone pinned Thunderclap into WORK/thunderclap (docs reference)")
    a = p.parse_args()
    if sys.platform != "linux":
        p.error("run in WSL2: wsl -d Ubuntu-24.04 -- python3 tools/pc_module.py")
    if a.self_test:
        self_test(a.jobs)
        return 0
    if a.references:
        dest = pathlib.Path(a.work).expanduser() / "thunderclap"
        ensure_repo(THUNDERCLAP_URL, THUNDERCLAP_REV, dest)
        print(f"Thunderclap reference: {dest} ({THUNDERCLAP_REV[:12]})")
        return 0
    return build_module(a)


if __name__ == "__main__":
    sys.exit(main())
