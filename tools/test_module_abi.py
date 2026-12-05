import pathlib, shutil, subprocess, sys, tempfile, unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import module_abi

ROOT = pathlib.Path(__file__).resolve().parent.parent


class ModuleAbiTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.base = pathlib.Path(cls.tmp.name) / "base"
        for d in ("native", "tools"):
            shutil.copytree(ROOT / d, cls.base / d, ignore=shutil.ignore_patterns("__pycache__"))
        (cls.base / "android/app").mkdir(parents=True)
        shutil.copy(ROOT / "android/app/build.gradle", cls.base / "android/app/build.gradle")
        cls.abi = module_abi.compute(cls.base)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def variant(self, rel, edit):
        root = pathlib.Path(self.tmp.name) / "v"
        shutil.rmtree(root, ignore_errors=True)
        shutil.copytree(self.base, root)
        p = root / rel
        p.write_bytes(edit(p.read_bytes()))
        return module_abi.compute(root)

    # --- compatible: APK-side or formatting-only changes keep the module ---
    def test_deterministic_and_line_ending_independent(self):
        self.assertEqual(module_abi.compute(self.base), self.abi)
        self.assertEqual(self.variant("native/portable_xbe_dispatch.h", lambda b: b.replace(b"\n", b"\r\n")), self.abi)

    def test_apk_only_renderer_and_kernel_changes_keep_abi(self):
        for rel in ("native/vulkan_experiment/vulkan_core.h", "native/xbe_kernel_session.h"):
            self.assertEqual(self.variant(rel, lambda b: b + b"\n// apk-side change\n"), self.abi, rel)

    def test_unrelated_driver_edits_keep_abi(self):
        self.assertEqual(self.variant("tools/pc_module.py", lambda b: b + b"\n# driver change\n"), self.abi)
        self.assertEqual(self.variant("android/app/build.gradle", lambda b: b + b"\n// gradle change\n"), self.abi)

    # --- incompatible: anything the module compiles or the contract pins ---
    def test_boundary_header_and_module_sources_change_abi(self):
        for rel in ("native/portable_xbe_dispatch.h", "native/xbe_graphics_boundary.h",  # shared with the APK
                    "native/xbe_d3d8_entry_guard.cpp", "native/aarch64_context.S",
                    "native/xbox_guest_fiber_state.h"):                                  # transitive include
            self.assertNotEqual(self.variant(rel, lambda b: b + b"\n// abi change\n"), self.abi, rel)

    def test_recipes_and_generators_change_abi(self):
        for rel in ("tools/link_hulk_cached.py", "tools/build_xbe_android.py",
                    "tools/guest_compile_variant.py", "tools/discover_hulk_lua.py"):
            self.assertNotEqual(self.variant(rel, lambda b: b + b"\n# recipe change\n"), self.abi, rel)

    def test_pins_change_abi(self):
        sdk = module_abi.Tree(self.base).read("tools/pc_module.py").decode()
        rev = __import__("re").search(r'SDK_REV\s*=\s*.*?"([0-9a-f]{40})"', sdk).group(1)
        self.assertNotEqual(self.variant("tools/pc_module.py", lambda b: b.replace(rev.encode(), b"0" * 40)), self.abi)
        self.assertNotEqual(self.variant("android/app/build.gradle",
                                         lambda b: b.replace(b"28.2.13676358", b"29.0.13113456")), self.abi)
        self.assertNotEqual(self.variant("tools/fetch_sdk_context.py",
                                         lambda b: b.replace(b"a02e10b8", b"b02e10b8")), self.abi)

    def test_epoch_changes_abi(self):
        old = module_abi.EPOCH
        try:
            module_abi.EPOCH = old + 1
            self.assertNotEqual(module_abi.compute(self.base), self.abi)
        finally:
            module_abi.EPOCH = old

    def test_missing_module_source_is_an_error(self):
        root = pathlib.Path(self.tmp.name) / "missing"
        shutil.rmtree(root, ignore_errors=True); shutil.copytree(self.base, root)
        (root / "native/portable_xbe_dispatch.cpp").unlink()
        with self.assertRaises(FileNotFoundError):
            module_abi.compute(root)

    # --- the committed store the APK embeds ---
    def test_committed_store_matches_tree_and_legacy_revisions(self):
        if subprocess.run(["git", "rev-parse", "--is-shallow-repository"], cwd=ROOT,
                          capture_output=True, text=True).stdout.strip() == "true":
            self.skipTest("shallow clone: legacy revisions need fetch-depth 0 (CI sets it)")
        self.assertEqual(module_abi.main(["--root", str(ROOT), "--check"]), 0)
        abi, legacy = module_abi.load(ROOT)
        self.assertRegex(abi, r"^[0-9a-f]{64}$")
        self.assertEqual(len(legacy), len(set(legacy)))

    def test_store_format_is_what_gradle_accepts(self):
        text = module_abi.render("a" * 64, ["b" * 40, "c" * 40])
        self.assertIn("\nmodule_abi=" + "a" * 64 + "\n", text)
        self.assertIn("\nlegacy_revisions=" + "b" * 40 + "," + "c" * 40 + "\n", text)


if __name__ == "__main__":
    unittest.main()
