#!/usr/bin/env python3
"""Deterministic HulkPocket module ABI: when may an APK load a previously built module?

The APK keeps the renderer, kernel and loader; libhulk-code.so holds the
recompiled guest code plus a few boundary sources. The ABI hashes everything
that decides that contract and the module's compiled code apart from the
private game input itself:

- the module-side native sources and their transitive quoted includes in
  native/ (this covers shared boundary headers such as portable_xbe_dispatch.h
  and xbe_graphics_boundary.h, which the APK compiles too);
- the compile/link recipes: link_hulk_cached.py, build_xbe_android.py and the
  tools modules they import (generators of verified override headers);
- the pinned recompiler SDK and Hulk config revisions, the pinned
  x86_context.h blob, the APK NDK version and the package format;
- EPOCH, bumped by hand for a semantic contract change no hashed byte shows.

Text is hashed with LF line endings, so Windows and Linux checkouts agree.
Game-derived generated code is not hashed here: the launcher still requires
the module's xbe_sha256 to equal the imported disc and its module_sha256 to
match the file.

native/hulk_module_abi.properties stores the current value for the APK build
(read by android/app/build.gradle). legacy_revisions lists commits whose
format-1 modules (bound to a revision, no ABI field) are accepted because
this computation gives the same ABI for their tree. --check (CI) fails when
the file is stale or a listed revision no longer matches.
"""
import argparse, hashlib, pathlib, re, subprocess, sys

EPOCH = 1
PACKAGE_FORMAT = 2
STORE = "native/hulk_module_abi.properties"
NATIVE_SOURCES = ["portable_xbe_dispatch.cpp", "xbe_diagnostic_runtime.cpp", "xbe_first_entry_probe.cpp",
                  "xbe_d3d8_entry_guard.cpp", "hulk_lua_protect_hooks.cpp", "hulk_live_fiber_hooks.cpp",
                  "xbox_fiber_scheduler.cpp", "native_fiber.cpp", "aarch64_context.S"]
RECIPES = ["tools/link_hulk_cached.py", "tools/build_xbe_android.py", "tools/guest_compile_variant.py"]
PINS = [("tools/pc_module.py", r'SDK_REV\s*=\s*.*?"([0-9a-f]{40})"'),
        ("tools/pc_module.py", r'HULK_REV\s*=\s*\(?[^)]*?"([0-9a-f]{40})"'),
        ("tools/fetch_sdk_context.py", r'BLOB_SHA1\s*=\s*"([0-9a-f]{40})"'),
        ("android/app/build.gradle", r"ndkVersion\s+'([0-9.]+)'")]
INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)
IMPORT = re.compile(r"^\s*(?:from\s+(\w+)\s+import|import\s+(\w+))", re.M)
HEX64 = re.compile(r"[0-9a-f]{64}")


class Tree:
    """Reads text files from the working tree or from a git revision."""
    def __init__(self, root, rev=None):
        self.root, self.rev = pathlib.Path(root), rev

    def read(self, rel):
        if self.rev:
            r = subprocess.run(["git", "show", f"{self.rev}:{rel}"], cwd=self.root, capture_output=True)
            return r.stdout.replace(b"\r\n", b"\n") if r.returncode == 0 else None
        p = self.root / rel
        return p.read_bytes().replace(b"\r\n", b"\n") if p.is_file() else None


def inputs(tree):
    """Ordered (name, sha256) pairs; raises if a required input is missing."""
    out, seen, queue = [], set(), [f"native/{s}" for s in NATIVE_SOURCES]
    while queue:
        rel = queue.pop(0)
        if rel in seen:
            continue
        seen.add(rel)
        data = tree.read(rel)
        if data is None:
            if rel.startswith("native/") and rel[len("native/"):] in NATIVE_SOURCES:
                raise FileNotFoundError(rel)
            out.append(("external:" + rel, ""))  # generated or SDK header: covered by pins/recipes
            continue
        out.append((rel, hashlib.sha256(data).hexdigest()))
        for name in INCLUDE.findall(data.decode("utf-8", "replace")):
            queue.append(f"native/{name}" if tree.read(f"native/{name}") is not None else f"external/{name}")
    tools, todo = set(), list(RECIPES)
    while todo:
        rel = todo.pop()
        if rel in tools:
            continue
        data = tree.read(rel)
        if data is None:
            raise FileNotFoundError(rel)
        tools.add(rel)
        out.append((rel, hashlib.sha256(data).hexdigest()))
        for a, b in IMPORT.findall(data.decode("utf-8", "replace")):
            dep = f"tools/{a or b}.py"
            if tree.read(dep) is not None:
                todo.append(dep)
    for rel, pattern in PINS:
        data = tree.read(rel)
        m = re.search(pattern, data.decode() if data else "", re.S)
        if not m:
            raise ValueError(f"pin not found in {rel}: {pattern}")
        out.append((f"pin:{rel}:{pattern}", m.group(1)))
    return sorted(out)


def compute(root, rev=None):
    h = hashlib.sha256(f"hulk-module-abi epoch={EPOCH} format={PACKAGE_FORMAT}\n".encode())
    for name, digest in inputs(Tree(root, rev)):
        h.update(f"{name}\0{digest}\n".encode())
    return h.hexdigest()


def load(root):
    p = pathlib.Path(root) / STORE
    values = {}
    if p.is_file():
        for line in p.read_text().splitlines():
            if "=" in line and not line.startswith("#"):
                k, v = line.split("=", 1); values[k.strip()] = v.strip()
    legacy = [r for r in values.get("legacy_revisions", "").split(",") if r]
    return values.get("module_abi", ""), legacy


def render(abi, legacy):
    return ("# Generated by tools/module_abi.py --write; checked in CI. Do not edit by hand.\n"
            f"module_abi={abi}\nlegacy_revisions={','.join(legacy)}\n")


def matching(root, revs, abi):
    keep = []
    for r in revs:
        try:
            if compute(root, r) == abi:
                keep.append(r)
        except (FileNotFoundError, ValueError):
            pass
    return keep


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--root", default=str(pathlib.Path(__file__).resolve().parent.parent))
    g = p.add_mutually_exclusive_group(required=True)
    g.add_argument("--print", action="store_true", help="print the working tree ABI")
    g.add_argument("--rev", help="print the ABI of a git revision")
    g.add_argument("--write", action="store_true", help="update the store; drop non-matching legacy revisions")
    g.add_argument("--check", action="store_true", help="fail if the store is stale")
    p.add_argument("--seed-legacy", type=int, default=0, metavar="N",
                   help="with --write: also accept format-1 modules of the last N first-parent commits that match")
    a = p.parse_args(argv)
    root = pathlib.Path(a.root)
    if a.print or a.rev:
        print(compute(root, a.rev)); return 0
    abi = compute(root)
    stored, legacy = load(root)
    if a.write:
        if a.seed_legacy:
            hist = subprocess.check_output(["git", "rev-list", "--first-parent", f"-{a.seed_legacy}", "HEAD"],
                                           cwd=root, text=True).split()
            legacy = list(dict.fromkeys(legacy + hist))
        legacy = sorted(matching(root, legacy, abi))
        (root / STORE).write_text(render(abi, legacy))
        print(f"module_abi={abi} legacy_revisions={len(legacy)}"); return 0
    errors = []
    if stored != abi:
        errors.append(f"{STORE} has module_abi={stored or 'missing'}, tree computes {abi}")
    for r in legacy:
        if not re.fullmatch(r"[0-9a-f]{40}", r) or matching(root, [r], abi) != [r]:
            errors.append(f"legacy revision {r} no longer has this ABI")
    if errors:
        print("\n".join(errors) + "\nRun: python3 tools/module_abi.py --write", file=sys.stderr); return 1
    print(f"module_abi={abi} ok ({len(legacy)} legacy revisions)"); return 0


if __name__ == "__main__":
    sys.exit(main())
