#!/usr/bin/env python3
"""Bounded, local RP6 benchmark runner. No save reset, root or uploads."""
from __future__ import annotations
import argparse
import datetime as dt
import hashlib
import json
import pathlib
import re
import statistics
import sys
import time
import zipfile
import rp6

ROOT = rp6.ROOT
OUT = ROOT / "build" / "rp6-bench"
BUTTONS = set("UP DOWN LEFT RIGHT START BACK LS RS A B X Y BLACK WHITE LT RT LX+ LX- LY+ LY- RX+ RX- RY+ RY-".split())

def script_check(script, frames):
    if not 120 <= frames <= 10800 or frames % 60:
        raise rp6.Rp6Error("frames must be a multiple of 60 between 120 and 10800")
    if not script or len(script)>2048 or len(script.split(","))>64:
        raise rp6.Rp6Error("supply 1..64 native input pulses, <=2048 characters")
    last = -13
    for entry in script.split(","):
        m = re.fullmatch(r"([0-9]+):([A-Z]+[+-]?)",entry)
        if not m or m[2] not in BUTTONS:
            raise rp6.Rp6Error("invalid input pulse: "+entry)
        frame = int(m[1])
        if frame < last+13 or frame>frames-12:
            raise rp6.Rp6Error("overlapping or out-of-range input pulse")
        last = frame
    return script

def file_hash(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()

def variant(apk,module):
    apk,module = pathlib.Path(apk).resolve(),pathlib.Path(module).resolve()
    if not apk.is_file() or not module.is_file():
        raise rp6.Rp6Error("APK or module not found")
    with zipfile.ZipFile(module) as z:
        if sorted(z.namelist()) != ["libhulk-code.so","preview.properties"] or z.getinfo("preview.properties").file_size>4096:
            raise rp6.Rp6Error("unexpected module archive structure")
        meta = dict(line.split("=",1) for line in z.read("preview.properties").decode("ascii").splitlines() if "=" in line and not line.startswith("#"))
        if z.getinfo("libhulk-code.so").file_size>512*1024*1024:
            raise rp6.Rp6Error("module exceeds launcher size limit")
        with z.open("libhulk-code.so") as stream:
            digest = hashlib.file_digest(stream,"sha256").hexdigest()
    if not re.fullmatch("[0-9a-f]{40}",meta.get("revision","")) or meta.get("guest_opt") not in ("O2","O3") or meta.get("format")!="1" or digest!=meta.get("module_sha256") or not re.fullmatch("[0-9a-f]{64}",meta.get("xbe_sha256","")):
        raise rp6.Rp6Error("invalid module metadata or digest")
    return {"apk":str(apk),"module":str(module),"apk_sha256":file_hash(apk),"revision":meta["revision"],"guest_opt":meta["guest_opt"],"module_sha256":digest,"xbe_sha256":meta["xbe_sha256"]}

def save_fingerprint(serial):
    # No file content copied to host. Only a hash of the sorted path/hash
    # listing is retained, and a changed save rejects subsequent comparison.
    listing=rp6.shell("run-as "+rp6.PKG+" sh -c 'if [ -d files/preview-partition1 ]; then find files/preview-partition1 -type f -exec sha256sum {} +; fi'",serial,check=True,timeout=120)
    lines=sorted(listing.splitlines())
    if any(not re.match(r"^[0-9a-f]{64}\s+files/preview-partition1/",x) for x in lines):
        raise rp6.Rp6Error("cannot fingerprint save state")
    return hashlib.sha256("\n".join(lines).encode()).hexdigest()

def validate(s, v, script, frames, status):
    errors=[]
    for key in ("guest_opt","module_sha256"):
        if s.get(key)!=v[key]: errors.append(key+" mismatch")
    if s.get("apk_revision")!=v["revision"] or "revision="+v["revision"] not in status.splitlines():
        errors.append("runtime/exit revision mismatch")
    if not s.get("launcher","").startswith("result=ok") or s.get("exit") is None:
        errors.append("missing successful launcher or exit status")
    for key in ("crashed","native_crash","timed_out","stalled","overheated","draw_failure"):
        if s.get(key): errors.append(key)
    if s.get("automation")!=f"script={script} frame_limit={frames}":
        errors.append("input or frame limit mismatch")
    if s.get("vulkan_options")!="profile=0 legacy=0 guest_profile=0 swapchain=1" or s.get("display")!="widescreen=0 fps60=0":
        errors.append("unexpected graphics options")
    expected_stop="D3D diagnostic frame budget reached (offscreen; no gameplay claim)"
    stop=s.get("stop","")
    if stop!=expected_stop and not stop.startswith(expected_stop+"; last indirect target="):
        errors.append("unexpected stop (expected bounded frame-budget termination)")
    if s.get("session_intervals")!=frames-1 or s.get("vk_present_frames")!=frames or s.get("vk_present_composed")!=frames or s.get("vk_present_fallbacks")!=0:
        errors.append("incomplete direct-present run")
    if s.get("perf_windows_retained")!=frames//60 or s.get("heavy_windows_retained",0)<5 or not s.get("heavy_draws"):
        errors.append("insufficient complete heavy gameplay windows")
    for key in ("session_fps","heavy_frame_ms","session_p95_upper_ms","session_p99_upper_ms","session_1pct_low_est_fps","rss_peak_mb","t_total_fence_wait_ms","vk_total_submits","vk_total_color_reads","vk_gpu_to_cpu_bytes"):
        if not isinstance(s.get(key),(int,float)): errors.append("missing "+key)
    return errors

METRICS=("session_fps","heavy_frame_ms","heavy_draws","heavy_draw_ms","heavy_replay_ms","heavy_guest_ms","session_p95_upper_ms","session_p99_upper_ms","session_1pct_low_est_fps","rss_peak_mb","t_total_fence_wait_ms","vk_total_submits","vk_total_color_reads","vk_gpu_to_cpu_bytes")
def aggregate(runs):
    result={}
    for name in sorted({r["variant"] for r in runs}):
        selected=[r["summary"] for r in runs if r["variant"]==name and not r["errors"]]
        if not selected: continue
        result[name]={"valid_runs":len(selected),"metrics":{}}
        for key in METRICS:
            vals=[s[key] for s in selected if key in s]
            if len(vals)==len(selected):
                result[name]["metrics"][key]={"median":statistics.median(vals),"min":min(vals),"max":max(vals)}
    return result

def comparable(runs, variants, aggregates):
    if any(r["errors"] for r in runs) or set(aggregates)!=set(variants):
        return False
    if any(aggregates[k]["valid_runs"]<2 for k in variants):
        return False
    if len({r["save_before"] for r in runs})!=1:
        return False
    draws=[r["summary"]["heavy_draws"] for r in runs]
    heavy=[r["summary"]["heavy_windows_retained"] for r in runs]
    temps=[r["summary"].get("battery_c_start") for r in runs]
    # Reject workload divergence, not a statistical proof of equivalence.
    return min(draws)>0 and max(draws)/min(draws)<=1.05 and max(heavy)-min(heavy)<=2 and all(isinstance(t,(int,float)) for t in temps) and max(temps)-min(temps)<=2

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--serial")
    p.add_argument("--apk-a")
    p.add_argument("--module-a")
    p.add_argument("--apk-b")
    p.add_argument("--module-b")
    p.add_argument("--script-file")
    p.add_argument("--frames",type=int,default=3600)
    p.add_argument("--rounds",type=int,default=2,choices=(2,4))
    p.add_argument("--max-temp",type=float,default=42)
    p.add_argument("--start-temp",type=float,default=38)
    p.add_argument("--cooldown",type=int,default=180)
    p.add_argument("--self-test",action="store_true")
    a=p.parse_args()
    if a.self_test:
        self_test();return 0
    if not all((a.apk_a,a.module_a,a.script_file)) or bool(a.apk_b)!=bool(a.module_b):
        p.error("provide APK A, module A, script file and optionally both B files")
    if not 20<=a.start_temp<a.max_temp<=45 or not 0<=a.cooldown<=600:
        p.error("invalid thermal limits")
    script=script_check(pathlib.Path(a.script_file).read_text(encoding="ascii").strip(),a.frames)
    variants={"A":variant(a.apk_a,a.module_a)}
    if a.apk_b: variants["B"]=variant(a.apk_b,a.module_b)
    if len({v["xbe_sha256"] for v in variants.values()})!=1:
        raise rp6.Rp6Error("A and B must use the same XBE")
    serial=rp6.pick_device(a.serial)
    out=OUT/dt.datetime.now().strftime("%Y%m%d-%H%M%S-%f")
    out.mkdir(parents=True)
    if rp6.disk_free_gb(out)<5:
        raise rp6.Rp6Error("insufficient PC disk space")
    runs=[]
    order=list(variants) if len(variants)==2 else ["A"]
    order=[v for i in range(a.rounds) for v in (order if i%2==0 else order[::-1])]
    initial=None
    print("Local bounded diagnostic benchmark; no save reset. Do not interact with the game or disconnect USB.")
    print("Order:",",".join(order),"output:",out)
    for i,name in enumerate(order,1):
        deadline=time.monotonic()+a.cooldown
        while True:
            temp=rp6.battery_temp_c(serial)
            if temp is not None and temp<=a.start_temp: break
            if time.monotonic()>=deadline: raise rp6.Rp6Error("battery temperature unavailable or above start limit")
            time.sleep(5)
        rp6.shell("am force-stop "+rp6.PKG,serial,check=True)
        before=save_fingerprint(serial)
        if initial is None: initial=before
        if before!=initial: raise rp6.Rp6Error("save state changed; refusing unmatched repeat")
        v=variants[name]
        if file_hash(pathlib.Path(v["apk"]))!=v["apk_sha256"]:
            raise rp6.Rp6Error("APK changed during experiment")
        folder=out/f"{i:02d}-{name}"
        print(f"Run {i}/{len(order)} {name} {v['revision'][:8]} {v['guest_opt']}",flush=True)
        args=argparse.Namespace(serial=serial,install=True,apk=v["apk"],module=v["module"],script=script,frames=a.frames,gles=False,direct=True,timeout=570,stall=120,max_temp=a.max_temp,poll=5,screenshot_every=0,max_screenshots=0,keep=20,min_free_gb=5,no_compare=True,out_dir=folder)
        rc=rp6.cmd_run(args)
        summary=json.loads((folder/"summary.json").read_text(encoding="utf-8"))
        status=(folder/"run-status.txt").read_text(encoding="utf-8")
        errors=validate(summary,v,script,a.frames,status)
        if rc: errors.append("automation failed")
        rp6.shell("am force-stop "+rp6.PKG,serial,check=True)
        after=save_fingerprint(serial)
        if before!=after: errors.append("save contents changed; subsequent repetitions would not match")
        runs.append({"variant":name,"summary":summary,"errors":errors,"save_before":before,"save_after":after})
        aggregates=aggregate(runs)
        result={"frames":a.frames,"script":script,"order":order,"variants":{k:{x:y for x,y in v.items() if x not in ("apk","module")} for k,v in variants.items()},"runs":runs,"aggregates":aggregates,"comparable":len(runs)==len(order) and comparable(runs,variants,aggregates),"mode":"bounded diagnostic; includes checksum overhead; shared pipeline cache not reset"}
        (out/"benchmark.json").write_text(json.dumps(result,indent=2),encoding="utf-8")
        if errors:
            print("Rejected run:", "; ".join(errors));return 2
    print("Result:",out/"benchmark.json","comparable:",result["comparable"])
    return 0 if result["comparable"] else 2

def self_test():
    assert script_check("0:START,13:A,40:LY+",120)
    for bad in ("0:A,12:B","1:BOGUS","119:A","1:A;rm",""):
        try: script_check(bad,120)
        except rp6.Rp6Error: pass
        else: raise AssertionError("accepted invalid input")
    v={"revision":"a"*40,"guest_opt":"O2","module_sha256":"b"*64}
    s={k:1 for k in METRICS}
    s.update(apk_revision=v["revision"],guest_opt="O2",module_sha256=v["module_sha256"],exit=0,launcher="result=ok",automation="script=0:A frame_limit=600",vulkan_options="profile=0 legacy=0 guest_profile=0 swapchain=1",display="widescreen=0 fps60=0",stop="D3D diagnostic frame budget reached (offscreen; no gameplay claim); last indirect target=00000000",session_intervals=599,vk_present_frames=600,vk_present_composed=600,vk_present_fallbacks=0,perf_windows_retained=10,heavy_windows_retained=6,heavy_draws=500,battery_c_start=35)
    status="revision="+v["revision"]
    assert not validate(s,v,"0:A",600,status)
    assert validate(dict(s,vk_present_fallbacks=1),v,"0:A",600,status)
    assert validate(dict(s,overheated=True),v,"0:A",600,status)
    assert validate(dict(s,apk_revision="c"*40),v,"0:A",600,status)
    runs=[{"variant":name,"summary":dict(s),"errors":[],"save_before":"same"} for name in "ABBA"]
    assert comparable(runs,{"A":v,"B":v},aggregate(runs))
    runs[-1]["summary"]["heavy_draws"]=600
    assert not comparable(runs,{"A":v,"B":v},aggregate(runs))
    print("rp6 benchmark validation tests passed")

if __name__=="__main__":
    try: sys.exit(main())
    except (rp6.Rp6Error,OSError,ValueError,zipfile.BadZipFile) as exc:
        print("rp6_bench:",exc,file=sys.stderr);sys.exit(3)
