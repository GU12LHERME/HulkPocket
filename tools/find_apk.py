#!/usr/bin/env python3
"""Pick the HulkPocket APK whose module should be built (used by Gerar-Modulo.ps1).

Reads BuildConfig.PREVIEW_REVISION from each candidate (APK or CI artifact zip),
drops revisions that are not on origin/<branch>, prefers CI downloads, then the
revision nearest the branch tip. If the newest download carries an older
revision than that choice, or files disagree in a way the rule cannot settle,
the user chooses. Prints one JSON line {"path","revision","abi","source"} on stdout.
"""
import argparse, io, json, pathlib, re, subprocess, sys, zipfile

DEX = re.compile(r"classes\d*\.dex")
REV = re.compile(rb"\x28([0-9a-f]{40})\x00")  # dex string: uleb128 length 40, bytes, NUL
ABI = re.compile(rb"\x40([0-9a-f]{64})\x00")  # BuildConfig.MODULE_ABI (64 hex), absent in older APKs


def apk_revision(path):
    return apk_identity(path)[0]


def apk_identity(path):
    """(revision, module ABI or None)."""
    with zipfile.ZipFile(path) as z:
        names = z.namelist()
        if not any(DEX.fullmatch(n) for n in names):  # CI artifact: zip holding the .apk
            inner = next((n for n in names if n.endswith(".apk")), None)
            if not inner:
                raise ValueError("no APK inside")
            with zipfile.ZipFile(io.BytesIO(z.read(inner))) as apk:
                return _dex_revision(apk)
        return _dex_revision(z)


def _dex_revision(apk):
    hits, abis = set(), set()
    for n in apk.namelist():
        if DEX.fullmatch(n):
            data = apk.read(n)
            hits |= {m.decode() for m in REV.findall(data)}
            abis |= {m.decode() for m in ABI.findall(data)}
    if len(hits) != 1:
        raise ValueError(f"{len(hits)} embedded revision candidates")
    if len(abis) > 1:
        raise ValueError(f"{len(abis)} embedded module ABI candidates")
    return hits.pop(), (abis.pop() if abis else None)


def candidates(root, downloads):
    out = []
    if downloads.is_dir():
        for p in downloads.iterdir():
            n = p.name.lower()
            if p.is_file() and (n.startswith("hulkpocket") and n.endswith((".zip", ".apk")) or
                                n.startswith("app-debug") and n.endswith(".apk")):
                out.append((p, "download"))
    for sub, src in (("build/ci-apk", "ci-apk"), ("build/local-apk", "local-apk"),
                     ("android/app/build/outputs/apk/debug", "gradle")):
        d = root / sub
        if d.is_dir():
            out += [(p, src) for p in d.rglob("app-debug.apk")]
    return out


def tip_distance(root, rev, ref):
    """Commits from rev to ref, or None if rev is not an ancestor of ref."""
    if subprocess.run(["git", "merge-base", "--is-ancestor", rev, ref], cwd=root,
                      capture_output=True).returncode:
        return None
    return int(subprocess.check_output(["git", "rev-list", "--count", f"{rev}..{ref}"], cwd=root, text=True))


def select(items, choose):
    """items: dicts with path, revision, source, mtime, distance (all on the branch)."""
    if not items:
        raise SystemExit("Nenhum APK do HulkPocket com revisao valida do branch foi encontrado. Use -Apk CAMINHO.")
    pool = [i for i in items if i["source"] == "download"] or items
    best = min(i["distance"] for i in pool)
    top = sorted((i for i in pool if i["distance"] == best), key=lambda i: -i["mtime"])
    newest = max(pool, key=lambda i: i["mtime"])
    if newest["revision"] != top[0]["revision"]:
        # The most recent download is older code: never guess between them.
        options = sorted({id(i): i for i in (top[0], newest)}.values(), key=lambda i: i["distance"])
        return choose(options)
    return top[0]


def ask(options):
    sys.stderr.write("Mais de um APK plausivel. Escolha:\n")
    for k, i in enumerate(options, 1):
        sys.stderr.write(f"  [{k}] {i['revision'][:7]}  {i['source']:9}  {i['path']}\n")
    while True:
        sys.stderr.write("Numero: "); sys.stderr.flush()
        line = sys.stdin.readline()
        if not line:
            raise SystemExit("Selecao cancelada")
        if line.strip().isdigit() and 1 <= int(line) <= len(options):
            return options[int(line) - 1]


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", default=str(pathlib.Path(__file__).resolve().parent.parent))
    p.add_argument("--downloads", default=str(pathlib.Path.home() / "Downloads"))
    p.add_argument("--ref", default="origin/experiment-vulkan-runtime")
    p.add_argument("--apk", help="explicit APK or CI zip; only its revision is read")
    a = p.parse_args(argv)
    root = pathlib.Path(a.root)
    if a.apk:
        found = [(pathlib.Path(a.apk), "explicit")]
    else:
        found = candidates(root, pathlib.Path(a.downloads))
    items = []
    for path, src in found:
        try:
            rev, abi = apk_identity(path)
        except (ValueError, zipfile.BadZipFile, OSError) as e:
            sys.stderr.write(f"ignorado {path}: {e}\n"); continue
        dist = tip_distance(root, rev, a.ref)
        if dist is None:
            sys.stderr.write(f"ignorado {path}: revisao {rev[:7]} fora de {a.ref}\n"); continue
        items.append({"path": str(path), "revision": rev, "abi": abi, "source": src,
                      "mtime": path.stat().st_mtime, "distance": dist})
    chosen = select(items, ask)
    print(json.dumps({k: chosen[k] for k in ("path", "revision", "abi", "source")}))
    return 0


if __name__ == "__main__":
    sys.exit(main())
