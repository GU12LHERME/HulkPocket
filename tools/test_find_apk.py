import io, json, os, pathlib, re, subprocess, sys, tempfile, unittest, zipfile
from contextlib import redirect_stdout

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import find_apk

TOOLS = pathlib.Path(__file__).resolve().parent


def dex(rev):
    # Unrelated 40-hex text without the dex length/NUL framing must not match.
    return b"dex\n035\x00" + b"x" * 7 + b"\x28" + rev.encode() + b"\x00" + b"0" * 40 + b"\x10other\x00"


def write_apk(path, rev):
    path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("classes.dex", dex(rev)); z.writestr("AndroidManifest.xml", b"m")


def write_ci_zip(path, rev):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as z:
        z.writestr("classes.dex", dex(rev))
    path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("app-debug.apk", buf.getvalue())


class FindApkTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(); t = pathlib.Path(self.tmp.name)
        self.root, self.dl = t / "repo", t / "Downloads"; self.root.mkdir(); self.dl.mkdir()
        git = lambda *a: subprocess.check_output(["git", *a], cwd=self.root, text=True).strip()
        git("init", "-q"); git("config", "user.email", "t@t"); git("config", "user.name", "t")
        self.revs = []
        for n in range(3):
            git("commit", "-q", "--allow-empty", "-m", str(n)); self.revs.append(git("rev-parse", "HEAD"))
        git("update-ref", "refs/remotes/origin/experiment-vulkan-runtime", "HEAD")
        self.old, self.new = self.revs[0], self.revs[1]

    def tearDown(self):
        self.tmp.cleanup()

    def run_main(self, chooser=None):
        if chooser:
            orig = find_apk.ask; find_apk.ask = chooser
        try:
            out = io.StringIO()
            with redirect_stdout(out):
                find_apk.main(["--root", str(self.root), "--downloads", str(self.dl)])
            return json.loads(out.getvalue().strip().splitlines()[-1])
        finally:
            if chooser:
                find_apk.ask = orig

    def touch(self, p, t):
        os.utime(p, (t, t))

    def test_revision_from_apk_and_ci_artifact(self):
        write_apk(self.root / "a.apk", self.new); write_ci_zip(self.root / "a.zip", self.new)
        self.assertEqual(find_apk.apk_revision(self.root / "a.apk"), self.new)
        self.assertEqual(find_apk.apk_revision(self.root / "a.zip"), self.new)

    def test_module_abi_extracted_when_present(self):
        apk = self.root / "abi.apk"; apk.parent.mkdir(parents=True, exist_ok=True)
        with zipfile.ZipFile(apk, "w") as z:
            z.writestr("classes.dex", dex(self.new) + b"\x40" + b"ab" * 32 + b"\x00")
        self.assertEqual(find_apk.apk_identity(apk), (self.new, "ab" * 32))
        write_apk(self.root / "old.apk", self.new)
        self.assertEqual(find_apk.apk_identity(self.root / "old.apk"), (self.new, None))

    def test_fresh_ci_download_beats_older_extracted_apk(self):
        # Regression: an older build\ci-apk APK (5f3481a) was picked over the new CI zip (ad5eb83).
        old = self.root / "build/ci-apk/5f3481a/app-debug.apk"; write_apk(old, self.old); self.touch(old, 2000)
        new = self.dl / "HulkPocket-0.3.1-playable-preview-dev.zip"; write_ci_zip(new, self.new); self.touch(new, 1000)
        got = self.run_main(lambda o: self.fail("unexpected prompt"))
        self.assertEqual((got["revision"], got["source"]), (self.new, "download"))

    def test_newest_download_with_older_revision_asks(self):
        a = self.dl / "HulkPocket-a.zip"; write_ci_zip(a, self.new); self.touch(a, 1000)
        b = self.dl / "HulkPocket-b.zip"; write_ci_zip(b, self.old); self.touch(b, 2000)
        seen = []
        got = self.run_main(lambda o: (seen.append([i["revision"] for i in o]), o[1])[1])
        self.assertEqual(seen, [[self.new, self.old]])
        self.assertEqual(got["revision"], self.old)

    def test_off_branch_and_unreadable_are_ignored(self):
        write_apk(self.dl / "app-debug.apk", "f" * 40)
        (self.dl / "HulkPocket-broken.zip").write_bytes(b"not a zip")
        good = self.root / "build/local-apk/x/app-debug.apk"; write_apk(good, self.new)
        self.assertEqual(self.run_main()["revision"], self.new)

    def test_nothing_valid_fails(self):
        with self.assertRaises(SystemExit):
            self.run_main()


class GerarModuloScriptTest(unittest.TestCase):
    text = (TOOLS / "Gerar-Modulo.ps1").read_text(encoding="utf-8")

    def test_no_self_recursive_git_function(self):
        # Regression: "function Git" calling "git" recursed (PowerShell names are case-insensitive).
        self.assertIsNone(re.search(r"(?im)^\s*function\s+git\b", self.text))
        self.assertRegex(self.text, r"function Invoke-Git \{[^}]*& git\.exe @args")
        code = "\n".join(l for l in self.text.splitlines() if not l.lstrip().startswith("#"))
        self.assertIsNone(re.search(r"(?i)(^|[\s(&;])git(?!\.exe)\s+[a-z-]+", code.replace("Invoke-Git", "")))

    def test_apk_selection_uses_find_apk(self):
        self.assertIn("tools\\find_apk.py", self.text)
        self.assertIn("--expected-revision $rev", self.text)


if __name__ == "__main__":
    unittest.main()
