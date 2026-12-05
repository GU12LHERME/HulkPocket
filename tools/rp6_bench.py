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

def validate(s, v, script, frames, status):
    errors=[]
    for key in ("guest_opt","module_sha256"):
        if s.get(key)!=v[key]: errors.append(key+" mismatch")
    if s.get("apk_sha256")!=v["apk_sha256"]:
        errors.append("installed APK digest mismatch")
    if s.get("apk_revision")!=v["revision"] or "revision="+v["revision"] not in status.splitlines():
        errors.append("runtime/exit revision mismatch")
    if not s.get("launcher","").startswith("result=ok") or s.get("exit") is None:
        errors.append("missing successful launcher or exit status")
    for key in ("crashed","native_crash","timed_out","stalled","overheated","draw_failure"):
        if s.get(key): errors.append(key)
    if s.get("automation")!=f"script={script or 'none'} frame_limit={frames}":
        errors.append("input or frame limit mismatch")
    if script is None and s.get("pad_trace")!="replay":
        errors.append("controller replay not confirmed")
    if s.get("vulkan_options")!="profile=0 legacy=0 guest_profile=0 swapchain=1" or s.get("display")!="widescreen=0 fps60=0":
        errors.append("unexpected graphics options")
    expected_stop=rp6.FRAME_STOP
    stop=s.get("stop","")
    if stop!=expected_stop and not stop.startswith(expected_stop+"; last indirect target="):
        errors.append("unexpected stop (expected bounded frame-budget termination)")
    last_window=frames//60*60
    if s.get("session_intervals")!=last_window-1 or s.get("vk_present_frames")!=last_window or s.get("vk_present_composed")!=last_window or s.get("vk_present_fallbacks")!=0:
        errors.append("incomplete direct-present run")
    if script is None and not s.get("gameplay_windows"):
        errors.append("no complete gameplay segment")
    if script is None and s.get("last_checksum_frame")!=frames:
        errors.append("missing final replay frame")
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
    segments=[r["summary"].get("gameplay_windows") for r in runs]
    if any(segment is not None for segment in segments):
        if not all(segments) or any(
                [w["end"] for w in segment] != [w["end"] for w in segments[0]]
                for segment in segments):
            return False
        for windows in zip(*segments):
            counts=[w["draws"] for w in windows]
            if max(counts)-min(counts)>max(10, max(counts)*0.05):
                return False
    # Reject workload divergence, not a statistical proof of equivalence.
    return min(draws)>0 and max(draws)/min(draws)<=1.05 and max(heavy)-min(heavy)<=2 and all(isinstance(t,(int,float)) for t in temps) and max(temps)-min(temps)<=2

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--serial")
    p.add_argument("--apk-a")
    p.add_argument("--module-a")
    p.add_argument("--apk-b")
    p.add_argument("--module-b")
    route=p.add_mutually_exclusive_group()
    route.add_argument("--script-file")
    route.add_argument("--replay-pad")
    p.add_argument("--gameplay", nargs=2, type=int, metavar=("START", "END"),
                   help="visually verified gameplay range, in guest frames on 60-frame boundaries")
    p.add_argument("--dim", action="store_true")
    p.add_argument("--frames",type=int,default=3600)
    p.add_argument("--rounds",type=int,default=2,choices=(2,4))
    p.add_argument("--max-temp",type=float,default=42)
    p.add_argument("--start-temp",type=float,default=38)
    p.add_argument("--cooldown",type=int,default=180)
    p.add_argument("--self-test",action="store_true")
    a=p.parse_args()
    if a.self_test:
        self_test();return 0
    if not all((a.apk_a,a.module_a,a.script_file or a.replay_pad)) or bool(a.apk_b)!=bool(a.module_b):
        p.error("provide APK A, module A, a route and optionally both B files")
    if not 20<=a.start_temp<a.max_temp<=45 or not 0<=a.cooldown<=600:
        p.error("invalid thermal limits")
    script=None
    if a.replay_pad:
        trace=pathlib.Path(a.replay_pad)
        if trace.stat().st_size>5+19*10800:
            p.error("controller trace too large")
        a.frames=rp6.pad_trace_frames(trace.read_bytes())
        if not a.gameplay:
            p.error("replay benchmark needs a visually verified --gameplay START END")
    else:
        script=script_check(pathlib.Path(a.script_file).read_text(encoding="ascii").strip(),a.frames)
    if a.gameplay:
        start,end=a.gameplay
        if start%60 or end%60 or not 0<=start<=end-300 or end>=a.frames:
            p.error("gameplay range must span at least 300 frames on 60-frame boundaries before the limit")
    variants={"A":variant(a.apk_a,a.module_a)}
    if a.apk_b: variants["B"]=variant(a.apk_b,a.module_b)
    if len({v["xbe_sha256"] for v in variants.values()})!=1:
        raise rp6.Rp6Error("A and B must use the same XBE")
    if a.replay_pad:
        metadata=json.loads(trace.with_suffix(".json").read_text(encoding="utf-8"))
        if not any(metadata["apk_sha256"]==v["apk_sha256"] and metadata["module_sha256"]==v["module_sha256"]
                   for v in variants.values()):
            raise rp6.Rp6Error("one variant must match the recorded APK and module")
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
        before=rp6.save_fingerprint(serial)
        if initial is None: initial=before
        if before!=initial: raise rp6.Rp6Error("save state changed; refusing unmatched repeat")
        v=variants[name]
        if file_hash(pathlib.Path(v["apk"]))!=v["apk_sha256"]:
            raise rp6.Rp6Error("APK changed during experiment")
        folder=out/f"{i:02d}-{name}"
        print(f"Run {i}/{len(order)} {name} {v['revision'][:8]} {v['guest_opt']}",flush=True)
        args=argparse.Namespace(serial=serial,install=True,apk=v["apk"],module=v["module"],script=script,frames=a.frames,gles=False,direct=True,timeout=570,stall=120,max_temp=a.max_temp,poll=5,screenshot_every=0,max_screenshots=0,keep=20,min_free_gb=5,no_compare=True,out_dir=folder,
                                replay_pad=a.replay_pad, benchmark_replay=True, dim=a.dim, gameplay=a.gameplay,
                                verify_apk=True, expected_apk_sha=v["apk_sha256"], expected_module_sha=v["module_sha256"])
        rc=rp6.cmd_run(args)
        summary=json.loads((folder/"summary.json").read_text(encoding="utf-8"))
        status=(folder/"run-status.txt").read_text(encoding="utf-8")
        errors=validate(summary,v,script,a.frames,status)
        if rc: errors.append("automation failed")
        rp6.shell("am force-stop "+rp6.PKG,serial,check=True)
        after=rp6.save_fingerprint(serial)
        if before!=after: errors.append("save contents changed; subsequent repetitions would not match")
        runs.append({"variant":name,"summary":summary,"errors":errors,"save_before":before,"save_after":after})
        aggregates=aggregate(runs)
        result={"frames":a.frames,"script":script,"route_sha256":metadata["sha256"] if a.replay_pad else None,
                "gameplay":a.gameplay,"order":order,"variants":{k:{x:y for x,y in v.items() if x not in ("apk","module")} for k,v in variants.items()},"runs":runs,"aggregates":aggregates,"comparable":len(runs)==len(order) and comparable(runs,variants,aggregates),"mode":"bounded diagnostic; includes checksum overhead; shared pipeline cache not reset"}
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
    v={"revision":"a"*40,"guest_opt":"O2","module_sha256":"b"*64,"apk_sha256":"d"*64}
    s={k:1 for k in METRICS}
    s.update(apk_revision=v["revision"],guest_opt="O2",module_sha256=v["module_sha256"],exit=0,launcher="result=ok",automation="script=0:A frame_limit=600",vulkan_options="profile=0 legacy=0 guest_profile=0 swapchain=1",display="widescreen=0 fps60=0",stop="D3D diagnostic frame budget reached (offscreen; no gameplay claim); last indirect target=00000000",session_intervals=599,vk_present_frames=600,vk_present_composed=600,vk_present_fallbacks=0,perf_windows_retained=10,heavy_windows_retained=6,heavy_draws=500,battery_c_start=35)
    status="revision="+v["revision"]
    s["apk_sha256"]=v["apk_sha256"]
    assert not validate(s,v,"0:A",600,status)
    assert validate(dict(s,vk_present_fallbacks=1),v,"0:A",600,status)
    assert validate(dict(s,overheated=True),v,"0:A",600,status)
    assert validate(dict(s,apk_revision="c"*40),v,"0:A",600,status)
    replay=dict(s,automation="script=none frame_limit=607",pad_trace="replay",
                gameplay_windows=[{"end":600,"draws":500}],last_checksum_frame=607)
    assert not validate(replay,v,None,607,status)
    assert validate(dict(replay,pad_trace="record"),v,None,607,status)
    runs=[{"variant":name,"summary":dict(s),"errors":[],"save_before":"same"} for name in "ABBA"]
    assert comparable(runs,{"A":v,"B":v},aggregate(runs))
    runs[-1]["summary"]["heavy_draws"]=600
    assert not comparable(runs,{"A":v,"B":v},aggregate(runs))
    print("rp6 benchmark validation tests passed")

if __name__=="__main__":
    try: sys.exit(main())
    except (rp6.Rp6Error,OSError,ValueError,KeyError,zipfile.BadZipFile) as exc:
        print("rp6_bench:",exc,file=sys.stderr);sys.exit(3)
