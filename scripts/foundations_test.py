"""Exercise the build inventory and the sensitivity of the design ranking."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import build_inventory as inventory
import rank_designs


class InventoryTest(unittest.TestCase):
    def test_current_image(self):
        bom = json.loads(Path("build/os.cdx.json").read_text())
        self.assertEqual(bom, inventory.inventory())
        image = Path("build/os.img").read_bytes()
        self.assertEqual(bom["metadata"]["component"]["hashes"][0]["content"],
                         hashlib.sha256(image).hexdigest())
        parts = {part["name"]: part for part in bom["components"]}
        for name in ("kernel.bin", "/init", "/sh", "libgcc.a", "bios-256k.bin"):
            self.assertIn(name, parts)
        self.assertEqual(parts["/sh"]["properties"][0]["value"], "guest")
        self.assertEqual(parts["libgcc.a"]["properties"][0]["value"], "link-input")
        for offset in (0, 512, 33 * 512, 2048 * 512):
            with self.subTest(offset=offset), self.assertRaisesRegex(ValueError, "differs"):
                changed = bytearray(image)
                changed[offset] ^= 1
                inventory.guest_files(changed, Path("build"))

    def test_version_gate(self):
        tools = ["i686-elf", "13.2.0", "GNU ld (GNU Binutils) 2.41",
                 "QEMU emulator version 4.2.1"]
        inventory.verify_toolchain(*tools)
        for i in range(len(tools)):
            with self.subTest(tool=i), self.assertRaises(ValueError):
                changed = tools.copy()
                changed[i] += "-changed"
                inventory.verify_toolchain(*changed)

    def test_archives(self):
        recipe = inventory.RECIPE.read_text()
        pins = inventory.sources(recipe)
        self.assertEqual(len(pins), 3)
        for text in ("", recipe + recipe, recipe.replace("sha256sum", "skip")):
            with self.assertRaises(ValueError):
                inventory.sources(text)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            with self.assertRaises(FileNotFoundError):
                inventory.sources(recipe, root)
            for pin in pins:
                path = root / pin["name"]
                path.write_bytes(pin["name"].encode())
                recipe = recipe.replace(pin["hashes"][0]["content"], inventory.digest(path))
            self.assertEqual(len(inventory.sources(recipe, root)), 3)
            path.write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "checksum mismatch"):
                inventory.sources(recipe, root)

    def test_builder_packages(self):
        a = "installed\tlibc6\t2.36-9+deb12u3\tamd64"
        b = "installed\tgit\t1:2.39.5\tamd64"
        rows = inventory.debian_packages(a + "\n" + b)
        self.assertEqual(rows, inventory.debian_packages(b + "\n" + a))
        self.assertEqual(rows[0]["purl"], "pkg:deb/debian/git@1%3A2.39.5?arch=amd64")
        self.assertEqual(len(rows), 2)
        self.assertEqual(rows, inventory.debian_packages(
            a + "\n" + b + "\nconfig-files\told\t1\tall"))
        for bad in ("", "unknown", a + "\n" + a, "installed\tname\t\tamd64"):
            with self.assertRaises(ValueError):
                inventory.debian_packages(bad)


class RankingTest(unittest.TestCase):
    def setUp(self):
        self.panel = {"criteria": ["impact", "simplicity"], "weights": [3, 1],
                      "proposals": [
                          {"name": "one", "votes": {"a": [5, 1], "b": [5, 1]}},
                          {"name": "two", "votes": {"a": [1, 5], "b": [3, 5]}}]}

    def test_weights_and_disagreement(self):
        first, second = rank_designs.rank(self.panel)
        self.assertEqual(first, ("one", 4, 1))
        self.assertEqual(second[:2], ("two", 2.75))
        self.assertAlmostEqual(second[2], 2 ** 0.75)
        self.assertEqual(rank_designs.rank(self.panel, [0, 1])[0], ("two", 5, 1))
        self.assertEqual(rank_designs.rank(self.panel, [6, 2]), [first, second])

    def test_incomplete_or_invalid_panel(self):
        for weights in ([], [0, 0], [-1, 2], [1]):
            with self.assertRaises(ValueError):
                rank_designs.rank(self.panel, weights)
        votes = self.panel["proposals"][0]["votes"]
        for invalid in ([5], [0, 3], [1, 6], [True, 2]):
            votes["b"] = invalid
            with self.assertRaises(ValueError):
                rank_designs.rank(self.panel)
        del votes["b"]
        with self.assertRaises(ValueError):
            rank_designs.rank(self.panel)


if __name__ == "__main__":
    unittest.main()
