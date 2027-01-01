#!/usr/bin/env python3
"""Host tests for publishing an upgraded copy of a guest disk."""
import struct
import sys
import tempfile
import unittest
from contextlib import contextmanager
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import simplefs as fs  # noqa: E402

LBA = 2
SPLIT = LBA * fs.SECTOR
SECTORS = fs.DIR_START + fs.V1_DIR_SECTORS + 6
GUEST = [(b"sh", b"old", 1), (b"readme.txt", b"edited", 3),
         (b"\xff.dat", bytes(range(256)) * 3, 0xfe000001), (b"empty", b"", 7)]
BUILD = [(b"sh", b"s" * 513, 5), (b"kill", b"new", 0),
         (b"readme.txt", b"default", 0), (b"extra", b"unused", 0)]


def disk(version, files, sectors=SECTORS):
    boot = bytearray(SPLIT)
    boot[0] = boot[fs.SECTOR] = version
    boot[450] = 0x7f
    struct.pack_into("<II", boot, 454, LBA, sectors)
    boot[510:512] = b"\x55\xaa"
    return bytes(boot + fs.pack(sectors, files))


class UpgradeTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name).resolve()
        self.source = self.folder / "my disk.img"
        self.build = self.folder / "build.img"
        self.output = self.folder / "my disk.upgraded.img"
        self.source.write_bytes(disk(1, GUEST))
        self.build.write_bytes(disk(2, BUILD))

    def upgrade(self):
        return fs.upgrade(self.source, self.build, LBA, ["sh", "kill"])

    def check_rejected(self, reason="", error=fs.SimpleFSError):
        # Include the directory listing to catch abandoned partial images.
        before = set(self.folder.iterdir())
        original = self.source.read_bytes()
        template = self.build.read_bytes()
        with self.assertRaisesRegex(error, reason):
            self.upgrade()
        self.assertEqual(set(self.folder.iterdir()), before)
        self.assertEqual(self.source.read_bytes(), original)
        self.assertEqual(self.build.read_bytes(), template)

    def test_pack_unpack(self):
        root = fs.pack(SECTORS, GUEST)
        self.assertEqual(len(root), SECTORS * fs.SECTOR)
        self.assertEqual(fs.unpack(root),
                         {name: (data, flags) for name, data, flags in GUEST})

    def test_ambiguous_name(self):
        with self.assertRaisesRegex(fs.SimpleFSError, "bad or repeated"):
            fs.pack(SECTORS, [(b"foo\0bar", b"", 0)])

    def test_upgrade_replaces_only_named_programs(self):
        self.assertEqual(self.upgrade(), self.output)
        upgraded = self.output.read_bytes()
        self.assertEqual(upgraded[:SPLIT], self.build.read_bytes()[:SPLIT])
        expected = GUEST[1:] + BUILD[:2]
        self.assertEqual(fs.unpack(upgraded[SPLIT:]),
                         {name: (data, flags) for name, data, flags in expected})
        self.assertEqual(self.source.read_bytes(), disk(1, GUEST))
        self.assertEqual(self.build.read_bytes(), disk(2, BUILD))

    def test_legacy_disk_expands_on_copy_only(self):
        legacy = disk(1, GUEST, 4096)
        current = disk(2, BUILD, 16384)
        self.source.write_bytes(legacy)
        self.build.write_bytes(current)
        upgraded = self.upgrade().read_bytes()
        self.assertEqual(self.source.read_bytes(), legacy)
        self.assertEqual(upgraded[:SPLIT], current[:SPLIT])
        self.assertEqual(len(upgraded), len(current))
        self.assertEqual(fs.unpack(upgraded[SPLIT:]),
                         {name: (data, flags) for name, data, flags in GUEST[1:] + BUILD[:2]})
        fs.refresh(self.source, self.build, LBA)
        self.assertEqual(self.source.read_bytes(), disk(2, GUEST, 4096))

    def test_bad_legacy_partition_count_rejected_before_refresh_or_upgrade(self):
        source = bytearray(disk(1, GUEST, 4096))
        struct.pack_into("<I", source, 458, 16384)
        self.source.write_bytes(source)
        self.build.write_bytes(disk(2, BUILD, 16384))
        self.check_rejected("partition layout")
        with self.assertRaisesRegex(fs.SimpleFSError, "partition layout"):
            fs.refresh(self.source, self.build, LBA)
        self.assertEqual(self.source.read_bytes(), source)

    def test_no_room_for_larger_program(self):
        files = [GUEST[0], (b"large", bytes(5 * fs.SECTOR), 0)]
        self.source.write_bytes(disk(1, files))
        self.check_rejected("image is full")

    def test_no_directory_slots_for_new_program(self):
        files = [(str(i).encode(), b"", 0) for i in range(32)]
        self.source.write_bytes(disk(1, files))
        self.check_rejected("at most")

    def test_missing_program(self):
        self.build.write_bytes(disk(2, BUILD[:1]))
        self.check_rejected("missing program")

    def test_damaged_filesystem_or_mismatched_partition(self):
        for image, offset, reason in ((self.source, SPLIT, "bad superblock"),
                                      (self.build, SPLIT, "bad superblock"),
                                      (self.source, 454, "partition layout")):
            with self.subTest(image=image, offset=offset):
                data = bytearray(image.read_bytes())
                data[offset] ^= 1
                image.write_bytes(data)
                self.check_rejected(reason)
                data[offset] ^= 1
                image.write_bytes(data)

    def test_disk_size_mismatch(self):
        self.source.write_bytes(self.source.read_bytes()[:-fs.SECTOR])
        self.check_rejected("disk size")

    def test_existing_destination(self):
        self.output.write_bytes(b"keep me")
        self.check_rejected(error=FileExistsError)
        self.assertEqual(self.output.read_bytes(), b"keep me")

    def test_dangling_destination(self):
        self.output.symlink_to("missing")
        self.check_rejected(error=FileExistsError)
        self.assertTrue(self.output.is_symlink())

    def test_partial_write(self):
        create = tempfile.NamedTemporaryFile

        @contextmanager
        def failing_file(**kwargs):
            with create(**kwargs) as tmp:
                write = tmp.write

                def partial(data):
                    write(data[:len(data) // 2])
                    tmp.flush()
                    raise OSError("disk full")

                with patch.object(tmp, "write", partial):
                    yield tmp

        with patch.object(tempfile, "NamedTemporaryFile", failing_file):
            self.check_rejected("disk full", OSError)

    def test_failed_flush(self):
        with patch.object(fs.os, "fsync", side_effect=OSError("flush failed")):
            self.check_rejected("flush failed", OSError)


if __name__ == "__main__":
    unittest.main()
