import pathlib, struct, sys, tempfile, threading, unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import xiso_app
from xiso_app import MAGIC, SECTOR


class Image:
    """Builds a synthetic XDVDFS image: dirs are dicts, files are bytes."""
    def __init__(self, base=0):
        self.base, self.next, self.blobs = base, 34, []

    def alloc(self, data):
        sector = self.next
        self.next += max(1, -(-len(data) // SECTOR))
        self.blobs.append((sector, data))
        return sector

    def directory(self, tree, names=None):
        items = list(tree.items())
        entries, offsets, off = [], [], 0
        for name, _ in items:
            n = len(names.get(name, name.encode()) if names else name.encode())
            offsets.append(off); off += (14 + n + 3) & ~3
        table = bytearray(off)
        for i, (name, value) in enumerate(items):
            raw = names.get(name, name.encode()) if names else name.encode()
            if isinstance(value, dict):
                start, size = self.directory(value); flags = 0x10
            else:
                start, size, flags = self.alloc(value), len(value), 0x20
            right = offsets[i + 1] // 4 if i + 1 < len(items) else 0
            struct.pack_into("<HHIIBB", table, offsets[i], 0, right, start, size, flags, len(raw))
            table[offsets[i] + 14:offsets[i] + 14 + len(raw)] = raw
        return self.alloc(bytes(table)), len(table)

    def write(self, path, tree, names=None, root=None):
        rs, rz = self.directory(tree, names)
        if root:
            rs, rz = root
        header = bytearray(SECTOR); header[:20] = MAGIC; struct.pack_into("<II", header, 20, rs, rz)
        with open(path, "wb") as f:
            f.seek(self.base + 32 * SECTOR); f.write(header)
            for sector, data in self.blobs:
                f.seek(self.base + sector * SECTOR); f.write(data)
            f.truncate(self.base + self.next * SECTOR)


TREE = {"default.xbe": b"XBEH" + b"x" * 5000, "media": {"a.bin": b"A" * 3000, "sub": {"b.txt": b"hello"}}, "empty.dat": b""}


class XisoAppTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(); self.d = pathlib.Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def check_tree(self, out):
        self.assertEqual((out / "default.xbe").read_bytes(), TREE["default.xbe"])
        self.assertEqual((out / "media/a.bin").read_bytes(), b"A" * 3000)
        self.assertEqual((out / "media/sub/b.txt").read_bytes(), b"hello")
        self.assertEqual((out / "empty.dat").read_bytes(), b"")

    def test_xiso_and_full_iso_partitions(self):
        for base, layout in xiso_app.PARTITIONS.items():
            img = self.d / f"{layout}.iso"; Image(base).write(img, TREE)  # XGD offsets: sparse files
            seen = []
            got = xiso_app.extract(img, self.d / f"out-{layout}", lambda d, t, n: seen.append((d, t)))
            self.assertEqual(got, (layout, 4, 8009))
            self.check_tree(self.d / f"out-{layout}")
            self.assertEqual(seen[-1], (8009, 8009))
            img.unlink()

    def test_cli(self):
        img = self.d / "g.xiso"; Image().write(img, TREE)
        self.assertEqual(xiso_app.main([str(img), str(self.d / "cli")]), 0)
        self.check_tree(self.d / "cli")

    def test_existing_destination_refused(self):
        img = self.d / "g.iso"; Image().write(img, TREE); (self.d / "out").mkdir()
        with self.assertRaises(FileExistsError):
            xiso_app.extract(img, self.d / "out")

    def test_not_an_xbox_image(self):
        img = self.d / "x.iso"; img.write_bytes(b"\0" * (40 * SECTOR))
        with self.assertRaises(ValueError):
            xiso_app.extract(img, self.d / "out")

    def assert_rejected(self, img):
        with self.assertRaises(ValueError):
            xiso_app.extract(img, self.d / "out")
        self.assertFalse((self.d / "out").exists())
        self.assertEqual([p for p in self.d.iterdir() if p.name.startswith(".xiso-")], [])

    def test_unsafe_names_rejected(self):
        for bad in (b"..", b"a/b", b"..\\x", b"c:evil", b"nul\x01", b"trail."):
            img = self.d / "bad.iso"; Image().write(img, {"x": b"1"}, names={"x": bad})
            self.assert_rejected(img)

    def test_duplicate_names_rejected(self):
        img = self.d / "dup.iso"; Image().write(img, {"A.txt": b"1", "a.TXT": b"2"})
        self.assert_rejected(img)

    def test_extent_outside_image_rejected(self):
        img = self.d / "big.iso"; Image().write(img, TREE)
        with open(img, "r+b") as f:
            f.truncate(f.seek(0, 2) - SECTOR)  # cut the last file extent
        self.assert_rejected(img)

    def test_cyclic_tree_rejected(self):
        im = Image(); img = self.d / "loop.iso"
        # A directory whose child points back at the root table.
        table = bytearray(20); struct.pack_into("<HHIIBB", table, 0, 0, 0, 40, 20, 0x10, 4); table[14:18] = b"loop"
        im.blobs.append((40, bytes(table))); im.next = 41
        im.write(img, {}, root=(40, 20))
        self.assert_rejected(img)

    def test_cancel_leaves_nothing(self):
        img = self.d / "g.iso"; Image().write(img, TREE)
        stop = threading.Event(); stop.set()
        with self.assertRaises(xiso_app.Cancelled):
            xiso_app.extract(img, self.d / "out", cancel=stop)
        self.assertEqual(sorted(p.name for p in self.d.iterdir()), ["g.iso"])


if __name__ == "__main__":
    unittest.main()
