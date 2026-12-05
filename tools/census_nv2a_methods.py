#!/usr/bin/env python3
"""List the NV2A push-buffer methods the recompiled title can emit (heuristic).

Runs where the generated sources live (Termux: ~/hulk-generated). Scans the
disassembly comments of x86_recomp.*.cpp (`// ADDRESS  instruction`) for
32-bit immediates shaped like an NV2A method header: count in bits 18-28,
subchannel in bits 13-15, method in bits 2-12, bits 0-1, 16-17, 29 and 31
clear (bit 30: non-incrementing). Prints only method numbers, counts,
subchannels and instruction addresses: no code, no strings, no data.
The output is a local diagnostic: send it, never commit it.

Plausibility filter: method >= 0x100 (below that are object/DMA binds) and
count <= 128. Expect false positives (constants that happen to look like a
header) and misses (headers built at run time); the PC side filters them by
the public NV097 register map before any change.

  python tools/census_nv2a_methods.py ~/hulk-generated [--output FILE]
  python tools/census_nv2a_methods.py --self-test
"""
from __future__ import annotations

import argparse
import collections
import pathlib
import re
import sys
import tempfile

INSN = re.compile(r"^\s*//\s+([0-9A-Fa-f]{8})\s+(.*)$")
FUNC = re.compile(r"X86_FUNC\((?:__imp__)?sub_([0-9A-Fa-f]{8})\)")
HEX = re.compile(r"\b0x([0-9A-Fa-f]{5,8})\b|\b([0-9A-Fa-f]{5,8})h\b")


def header(value: int) -> tuple[int, int, int, bool] | None:
    """(subchannel, method, count, non_incrementing) or None."""
    if value & 0xA0030003:
        return None
    count = (value >> 18) & 0x7FF
    method = value & 0x1FFC
    sub = (value >> 13) & 7
    if not count or count > 128 or method < 0x100:
        return None
    return sub, method, count, bool(value & 0x40000000)


def scan(folder: pathlib.Path):
    sites: dict[tuple[int, int], dict] = {}
    files = sorted(folder.glob("x86_recomp.*.cpp"))
    for path in files:
        function = 0
        with path.open(encoding="utf-8", errors="replace") as src:
            for line in src:
                f = FUNC.search(line)
                if f:
                    function = int(f[1], 16)
                    continue
                m = INSN.match(line)
                if not m:
                    continue
                address = int(m[1], 16)
                for h in HEX.finditer(m[2]):
                    parsed = header(int(h[1] or h[2], 16))
                    if not parsed:
                        continue
                    sub, method, count, fixed = parsed
                    entry = sites.setdefault((sub, method), {"counts": collections.Counter(), "addresses": [],
                                                             "functions": set(), "fixed": 0})
                    entry["counts"][count] += 1
                    entry["functions"].add(function)
                    entry["fixed"] += fixed
                    if len(entry["addresses"]) < 4:
                        entry["addresses"].append(address)
    return files, sites


def report(files, sites) -> str:
    lines = [f"HulkPocket NV2A method census: files={len(files)} methods={len(sites)}",
             "sub method sites functions counts first_addresses non_incrementing"]
    for (sub, method), e in sorted(sites.items()):
        counts = ",".join(f"{c}x{n}" for c, n in sorted(e["counts"].items()))
        addresses = ",".join(f"{a:08X}" for a in e["addresses"])
        lines.append(f"{sub} {method:04X} {sum(e['counts'].values())} {len(e['functions'])} {counts} {addresses} {e['fixed']}")
    return "\n".join(lines) + "\n"


def self_test() -> None:
    assert header(0x00041E70) == (0, 0x1E70, 1, False)
    assert header(0x000C1E70) == (0, 0x1E70, 3, False)
    assert header(0x40040100) == (0, 0x0100, 1, True)
    assert header(0x00042000 | 0x0300) == (1, 0x0300, 1, False)   # subchannel 1
    assert header(0x00040003) is None and header(0x80041E70) is None and header(0x00040050) is None
    assert header(0x0FFC0100) is None                               # count 1023: implausible
    with tempfile.TemporaryDirectory() as tmp:
        d = pathlib.Path(tmp)
        (d / "x86_recomp.0.cpp").write_text(
            "X86_FUNC(__imp__sub_0037EC20) {\n"
            "    // 0037EC20  mov dword ptr [eax], 0x41e70\n"
            "    // 0037EC26  mov dword ptr [eax + 8], 0xc0a20\n"
            "    // 0037EC2D  mov ecx, 0x12345\n"          # not a header (bits 0-1)
            "    // 0037EC32  push 40100h\n"
            "    ctx.eax = 0x41e70;\n"                    # code, not a comment: ignored
            "}\n"
            "X86_FUNC(__imp__sub_0037F3B0) {\n"
            "\t// 0037F3B0 mov dword ptr [esi], 0x41E70\n"   # XboxXBERecomp codegen_emit: tab, "%08X ", Zydis Intel
            "}\n")
        files, sites = scan(d)
        text = report(files, sites)
        assert "0 1E70 2 2 1x2 0037EC20,0037F3B0 0" in text, text
        assert "0 0A20 1 1 3x1 0037EC26 0" in text, text
        assert "0 0100 1 1 1x1 0037EC32 0" in text, text
        assert "methods=3" in text, text
    print("census_nv2a_methods tests passed")


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("generated", nargs="?", type=pathlib.Path)
    p.add_argument("--output", type=pathlib.Path)
    p.add_argument("--self-test", action="store_true")
    a = p.parse_args()
    if a.self_test:
        self_test()
        return 0
    if not a.generated or not a.generated.is_dir():
        p.error("generated source folder required (Termux: ~/hulk-generated)")
    files, sites = scan(a.generated)
    if not files:
        raise SystemExit(f"no x86_recomp.*.cpp in {a.generated}")
    text = report(files, sites)
    if a.output:
        a.output.write_text(text, encoding="utf-8")
        print(f"census written: {a.output} ({len(sites)} methods from {len(files)} files)")
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
