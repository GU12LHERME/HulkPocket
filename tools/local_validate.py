#!/usr/bin/env python3
"""Pick the workflows a push of the current changes would run, for local CI.

Reads each .github/workflows/*.yml `on: push:` block (branches and paths
filters, stdlib parser for this repository's simple layout) and the files
changed against BASE (default: the published branch, origin/<branch>), plus
uncommitted and untracked files. Prints one workflow name per line:

  github  - GitHub would run it on a push of this branch
  extra   - its paths match but its branch filter excludes this branch;
            still worth running locally (more coverage than the remote)

`android-apk` is listed with kind `windows`: build it on Windows with
`tools/dev.ps1 apk-vk` (run_ci_local.py cannot run Gradle in WSL).

  python tools/local_validate.py [--base REF] [--branch NAME]
  python tools/local_validate.py --self-test
"""
from __future__ import annotations

import argparse
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
WINDOWS_BUILT = {"android-apk"}


def glob_regex(pattern: str) -> re.Pattern[str]:
    """GitHub filter glob: ** crosses '/', * and ? do not."""
    out, i = "", 0
    while i < len(pattern):
        if pattern.startswith("**", i):
            out += ".*"
            i += 2
        elif pattern[i] == "*":
            out += "[^/]*"
            i += 1
        elif pattern[i] == "?":
            out += "[^/]"
            i += 1
        else:
            out += re.escape(pattern[i])
            i += 1
    return re.compile(out + r"\Z")


def push_filters(text: str) -> tuple[bool, list[str] | None, list[str] | None]:
    """(has push trigger, branches or None, paths or None) from the `on:` block."""
    lines = text.splitlines()
    try:
        start = next(i for i, l in enumerate(lines) if re.match(r"^on:\s*$", l))
    except StopIteration:
        return False, None, None
    block = []
    for l in lines[start + 1:]:
        if l and not l.startswith((" ", "\t")) and not l.startswith("#"):
            break
        block.append(l)
    push_at = next((i for i, l in enumerate(block) if re.match(r"^\s+push:\s*$", l)), None)
    if push_at is None:
        return False, None, None
    indent = len(block[push_at]) - len(block[push_at].lstrip())
    branches = paths = None
    key = None
    for l in block[push_at + 1:]:
        if not l.strip() or l.strip().startswith("#"):
            continue
        ind = len(l) - len(l.lstrip())
        if ind <= indent:
            break
        m = re.match(r"^\s+(branches|paths):\s*(\[(.*)\])?\s*$", l)
        if m:
            key = m[1]
            items = [x.strip().strip("'\"") for x in m[3].split(",")] if m[3] is not None else []
            if key == "branches":
                branches = items
            else:
                paths = items
            continue
        m = re.match(r"^\s+-\s*['\"]?([^'\"]+)['\"]?\s*$", l)
        if m and key:
            (branches if key == "branches" else paths).append(m[1])
            continue
        key = None
    return True, branches, paths


def select(workflows: dict[str, str], changed: list[str], branch: str) -> list[tuple[str, str]]:
    result = []
    for name in sorted(workflows):
        has_push, branches, paths = push_filters(workflows[name])
        if not has_push:
            continue
        if paths is not None and not any(glob_regex(p).match(f) for p in paths if not p.startswith("!") for f in changed):
            continue
        branch_ok = branches is None or any(glob_regex(b).match(branch) for b in branches)
        if name in WINDOWS_BUILT:
            kind = "windows" if branch_ok else ""
        else:
            kind = "github" if branch_ok else "extra"
        if kind:
            result.append((name, kind))
    return result


def git(*args: str) -> str:
    return subprocess.check_output(["git", *args], cwd=ROOT, text=True)


def changed_files(base: str) -> list[str]:
    files = set(git("diff", "--name-only", base).split())
    files |= set(git("ls-files", "--others", "--exclude-standard").split())
    return sorted(files)


def self_test() -> None:
    assert glob_regex("native/**").match("native/vulkan_experiment/a.h")
    assert glob_regex("native/*xbe_kernel*").match("native/xbe_kernel_session.h")
    assert not glob_regex("native/*xbe_kernel*").match("native/sub/xbe_kernel.h")
    assert glob_regex("native/xbox_guest_address_space.*").match("native/xbox_guest_address_space.cpp")
    assert not glob_regex("tools/x.py").match("tools/x.pyc")
    wf = {
        "always": "name: a\non:\n  push:\n  workflow_dispatch:\njobs:\n",
        "vk": "on:\n  push:\n    branches: [experiment-vulkan-runtime]\n    paths:\n      - 'native/vulkan_experiment/**'\n  workflow_dispatch:\njobs:\n",
        "other": "on:\n  push:\n    branches: [experiment-xbe-recomp-android, experiment-runtime-integration]\n"
                 "    paths:\n      - 'native/xbe_nv2a_push.h'\njobs:\n",
        "manual": "on:\n  workflow_dispatch:\njobs:\n",
        "android-apk": "on:\n  push:\n    paths:\n      - 'android/**'\n      - 'native/**'\n  workflow_dispatch:\njobs:\n",
    }
    assert push_filters(wf["vk"]) == (True, ["experiment-vulkan-runtime"], ["native/vulkan_experiment/**"])
    assert push_filters(wf["manual"]) == (False, None, None)
    got = select(wf, ["native/xbe_nv2a_push.h"], "experiment-vulkan-runtime")
    assert got == [("always", "github"), ("android-apk", "windows"), ("other", "extra")], got
    got = select(wf, ["native/vulkan_experiment/t.cpp"], "experiment-vulkan-runtime")
    assert got == [("always", "github"), ("android-apk", "windows"), ("vk", "github")], got
    assert select(wf, ["docs/x.md"], "experiment-vulkan-runtime") == [("always", "github")]
    # Real workflows parse: every push-triggered one yields a filter tuple.
    for path in sorted((ROOT / ".github/workflows").glob("*.yml")):
        push_filters(path.read_text(encoding="utf-8"))
    print("local_validate tests passed")


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--base")
    p.add_argument("--branch")
    p.add_argument("--self-test", action="store_true")
    a = p.parse_args()
    if a.self_test:
        self_test()
        return 0
    branch = a.branch or git("rev-parse", "--abbrev-ref", "HEAD").strip()
    base = a.base or f"origin/{branch}"
    changed = changed_files(base)
    workflows = {f.stem: f.read_text(encoding="utf-8") for f in sorted((ROOT / ".github/workflows").glob("*.yml"))}
    print(f"changed against {base}: {len(changed)} file(s)", file=sys.stderr)
    for name, kind in select(workflows, changed, branch):
        print(f"{name} {kind}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
