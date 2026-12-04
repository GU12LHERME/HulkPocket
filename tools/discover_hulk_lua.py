#!/usr/bin/env python3
"""Only enable the Lua protected-call replacement after checking the local bodies.

luaD_rawrunprotected (0x002152F0), its continuation after _setjmp3
(0x00215318) and luaD_throw (0x002152B0) must have the instruction
sequences hulk_lua_protect.h relies on: L->errorJmp at +0x50, the record
0x48 below EBP with its status at +0x44, _setjmp3 at 0x00347250 and longjmp
at 0x003471D4. Anything else leaves the original code in place.
"""
import pathlib
import re
import sys

def norm(s):
    s = s.lower().replace("dword ptr", "")
    s = re.sub(r"0x[0-9a-f]+", lambda m: str(int(m[0], 16)), s)
    return re.sub(r"\s+", "", s)

REQUIRED = {
    # luaD_rawrunprotected up to the _setjmp3 call.
    "002152F0": ["pushebp", "movebp,esp", "subesp,72", "moveax,[ebp+8]", "movecx,[eax+80]",
                 "leaedx,[ebp-72]", "pushesi", "mov[eax+80],edx", "leaeax,[ebp-68]", "push0",
                 "pusheax", "mov[ebp-4],0", "mov[ebp-72],ecx", "call%d" % 0x00347250],
    # Continuation: restore L->errorJmp from the record, return its status.
    "00215318": ["moveax,[ebp+8]", "movecx,[ebp-72]", "mov[eax+80],ecx", "moveax,[ebp-4]",
                 "popesi", "movesp,ebp", "popebp", "ret"],
    # luaD_throw: status into errorJmp+0x44, longjmp(errorJmp+4, 1).
    "002152B0": ["moveax,[esp+4]", "movecx,[eax+80]", "testecx,ecx", "movedx,[esp+8]",
                 "mov[ecx+68],edx", "moveax,[eax+80]", "push1", "addeax,4", "pusheax",
                 "call%d" % 0x003471D4],
}

def bodies(folder):
    functions = re.compile(r"^\s*X86_FUNC\(([^)]+)\)\s*\{", re.M)
    found = {name: [] for name in REQUIRED}
    for path in sorted(pathlib.Path(folder).glob("x86_recomp.*.cpp")):
        src = path.read_text(encoding="utf-8", errors="replace")
        for m in functions.finditer(src):
            name = m[1].removeprefix("__imp__sub_")
            if name not in found:
                continue
            if not re.search(r"^\s*X86_WEAK_FUNC\(sub_" + name + r",\s*__imp__sub_" + name + r"\)", src, re.M):
                continue
            end = functions.search(src, m.end())
            chunk = src[m.end():end.start() if end else len(src)]
            found[name].append([norm(i) for i in re.findall(r"^\s*//\s+[0-9a-fA-F]{8}\s+(.*)$", chunk, re.M)])
    return found

def subsequence(ops, required):
    pos = 0
    for op in ops:
        if pos < len(required) and op == required[pos]:
            pos += 1
    return pos == len(required)

def generate_lua(folder, output):
    found = bodies(folder)
    enabled = all(len(found[n]) == 1 and subsequence(found[n][0], REQUIRED[n]) for n in REQUIRED)
    if not enabled:
        for name in REQUIRED:
            state = "missing" if not found[name] else "differs" if not subsequence(found[name][0], REQUIRED[name]) else "ok"
            print("Lua protected-call signature %s: %s" % (name, state), flush=True)
    pathlib.Path(output).write_text("#pragma once\n#define HULK_VERIFIED_LUA_PROTECT " + str(int(enabled)) + "\n")
    return enabled

def _self_test():
    import tempfile
    with tempfile.TemporaryDirectory() as tmp:
        p = pathlib.Path(tmp)
        out = p / "lua.h"
        assert not generate_lua(p, out) and "PROTECT 0" in out.read_text()
        listing = {
            "002152F0": ["push ebp", "mov ebp, esp", "sub esp, 0x48", "mov eax, [ebp+0x08]", "mov ecx, [eax+0x50]",
                         "lea edx, [ebp-0x48]", "push esi", "mov [eax+0x50], edx", "lea eax, [ebp-0x44]",
                         "push 0x00", "push eax", "mov dword ptr [ebp-0x04], 0x00", "mov [ebp-0x48], ecx",
                         "call 0x00347250"],
            "00215318": ["add esp, 0x08", "test eax, eax", "push dword ptr [ebp+0x10]", "call dword ptr [ebp+0x0C]",
                         "mov eax, [ebp+0x08]", "mov ecx, [ebp-0x48]", "mov [eax+0x50], ecx",
                         "mov eax, [ebp-0x04]", "pop esi", "mov esp, ebp", "pop ebp", "ret"],
            "002152B0": ["mov eax, [esp+0x04]", "mov ecx, [eax+0x50]", "test ecx, ecx", "jz 0x002152D0",
                         "mov edx, [esp+0x08]", "mov [ecx+0x44], edx", "mov eax, [eax+0x50]", "push 0x01",
                         "add eax, 0x04", "push eax", "call 0x003471D4"],
        }
        def body(name, ins):
            return ("X86_FUNC(__imp__sub_" + name + ") {\n" +
                    "".join("\t// %08X %s\n" % (int(name, 16) + i, op) for i, op in enumerate(ins)) +
                    "}\nX86_WEAK_FUNC(sub_" + name + ", __imp__sub_" + name + ")\n")
        src = p / "x86_recomp.0.cpp"
        src.write_text("".join(body(n, ops) for n, ops in listing.items()))
        assert generate_lua(p, out) and "PROTECT 1" in out.read_text()
        # A different record offset (another build) must disable it.
        src.write_text(src.read_text().replace("[ecx+0x44], edx", "[ecx+0x40], edx"))
        assert not generate_lua(p, out)
    print("Verified Lua protected-call discovery tests passed")

if __name__ == "__main__":
    if sys.argv[1:] == ["--self-test"]:
        _self_test()
    elif len(sys.argv) == 3:
        print("Verified Lua protected-call replacement:", generate_lua(sys.argv[1], sys.argv[2]))
    else:
        sys.exit("usage: discover_hulk_lua.py --self-test | <generated-folder> <output.h>")
