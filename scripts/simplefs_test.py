#!/usr/bin/env python3
"""Check that the kernel and tools/simplefs.py accept the same images.

Usage: simplefs_test.py SIMPLEFS_HOST WORK_DIR
"""
import random
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import simplefs  # noqa: E402

SECTORS = 64
FIELDS = {"used": 0, "name": 4, "start": 36, "size": 40, "count": 44}


def put(disk, offset, value):
    struct.pack_into("<I", disk, offset, value)


def entry(index, field):
    return simplefs.SECTOR + index * simplefs.ENTRY.size + FIELDS[field]


def rename(disk, index, name):
    offset = entry(index, "name")
    disk[offset:offset + 32] = name.ljust(32, b"\0")


def fixtures(good):
    """Yield (name, image, is it valid)."""
    def changed(name, valid, *edits):
        disk = bytearray(good)
        for edit in edits:
            edit(disk)
        return name, bytes(disk), valid

    yield "unchanged", good, True
    for number, field in enumerate(("magic", "version", "sector size",
                                    "total sectors", "directory start",
                                    "directory sectors", "data start",
                                    "free hint", "file limit")):
        yield changed(f"{field} is huge", False,
                      lambda d, n=number: put(d, n * 4, 0xFFFFFFFF))
    yield changed("free hint too low", False, lambda d: put(d, 28, 4))
    yield changed("free hint at the end", True, lambda d: put(d, 28, SECTORS))
    yield changed("total one too small", False,
                  lambda d: put(d, 12, SECTORS - 1))
    yield "image one sector longer", good + bytes(512), False
    yield "image one sector shorter", good[:-512], False
    yield "v1 image past the legacy size", good + bytes(4096 * 512), False
    yield "image without data sectors", good[:5 * 512], False

    yield changed("empty name", False, lambda d: rename(d, 0, b""))
    yield changed("name with a slash", False, lambda d: rename(d, 0, b"a/b"))
    yield changed("name is one dot", False, lambda d: rename(d, 0, b"."))
    yield changed("name is two dots", False, lambda d: rename(d, 0, b".."))
    yield changed("name is three dots", True, lambda d: rename(d, 0, b"..."))
    yield changed("name not terminated", False,
                  lambda d: rename(d, 0, b"n" * 32))
    yield changed("longest name", True, lambda d: rename(d, 0, b"n" * 31))
    yield changed("name in Latin-1", True, lambda d: rename(d, 0, b"\xe9"))
    yield changed("two names that differ in a high byte", True,
                  lambda d: rename(d, 0, b"\xe9"),
                  lambda d: rename(d, 1, b"\xea"))
    yield changed("repeated name", False, lambda d: rename(d, 1, b"a"))
    yield changed("repeated name of a deleted file", True,
                  lambda d: rename(d, 1, b"a"),
                  lambda d: put(d, entry(1, "used"), 0))

    yield changed("start before the data", False,
                  lambda d: put(d, entry(0, "start"), 4))
    yield changed("start past the end", False,
                  lambda d: put(d, entry(0, "start"), SECTORS))
    yield changed("run past the end", False,
                  lambda d: put(d, entry(1, "start"), SECTORS - 1))
    yield changed("run that wraps around", False,
                  lambda d: put(d, entry(1, "count"), 0xFFFFFFFF))
    yield changed("size beyond the run", False,
                  lambda d: put(d, entry(0, "size"), 513))
    yield changed("size that wraps around", False,
                  lambda d: put(d, entry(0, "size"), 0xFFFFFFFF))
    yield changed("files share a sector", False,
                  lambda d: put(d, entry(1, "start"), 5))
    yield changed("empty file with a stray start", True,
                  lambda d: put(d, entry(2, "start"), 0xFFFFFFFF))


def expanded_fixtures():
    entries = [(str(i).encode(), b"x", i) for i in range(128)]
    disk = simplefs.pack(4097, entries)
    yield "smallest v2 root", bytes(disk), True
    for name, offset, value in (
            ("v1 version on v2 root", 4, 1),
            ("v1 slot count on v2 root", 32, 32),
            ("v1 directory length on v2 root", 20, 4),
            ("free hint in directory", 28, 16),
            ("start in directory", entry(127, "start"), 16),
            ("overlap with first file", entry(127, "start"), 17),
            ("high slot past end", entry(127, "start"), 4097)):
        broken = bytearray(disk)
        put(broken, offset, value)
        yield name, bytes(broken), False
    rename(disk, 127, b"0")
    yield "last file duplicates first", bytes(disk), False
    disk = simplefs.pack(16384, entries)
    put(disk, entry(127, "start"), 16383)
    disk[-512] = ord("x")
    yield "last slot and sector", bytes(disk), True
    disk.extend(bytes(512))
    put(disk, 12, 16385)
    yield "partition too large", bytes(disk), False


def random_images(good, count):
    source = random.Random(1)
    values = (0, 1, 2, 4, 5, 6, 7, 32, 63, 64, 65, 512, 513, 0x2E, 0x2F, 0x61,
              0x7FFFFFFF, 0x80000000, 0xFFFFFFFF)
    for _ in range(count):
        disk = bytearray(good)
        for _ in range(source.randint(1, 3)):
            if source.random() < 0.2:
                offset = source.randrange(9) * 4
            else:
                offset = entry(source.randrange(5),
                               source.choice(tuple(FIELDS)))
            put(disk, offset, source.choice(values))
        yield bytes(disk)


def main():
    host, work = sys.argv[1], Path(sys.argv[2])
    names = {"a": b"a" * 100, "b": b"b" * 1500, "empty": b"", "c": b"c" * 512}
    sources = []
    for name, data in names.items():
        path = work / name
        path.write_bytes(data)
        sources.append(path)
    good_path = work / "good.img"
    simplefs.create(good_path, SECTORS, sources)
    good = good_path.read_bytes()

    cases = list(fixtures(good)) + list(expanded_fixtures())
    cases += [(f"random image {number}", image, None)
              for number, image in enumerate(random_images(good, 2000))]
    paths = []
    tool = []
    for number, (_, image, _) in enumerate(cases):
        path = work / f"case{number}.img"
        path.write_bytes(image)
        paths.append(str(path))
        try:
            simplefs.load(path, 0)
            tool.append("ok")
        except simplefs.SimpleFSError:
            tool.append("bad")
    result = subprocess.run([host, "mount", *paths], check=True,
                            stdout=subprocess.PIPE, text=True)
    kernel = result.stdout.split()
    if len(kernel) != len(cases):
        sys.exit("[FAIL] the kernel did not judge every image")

    failures = 0
    for (name, _, valid), by_tool, by_kernel in zip(cases, tool, kernel):
        wanted = by_tool if valid is None else ("ok" if valid else "bad")
        if by_tool != wanted or by_kernel != wanted:
            print(f"[FAIL] {name}: host tool says {by_tool}, kernel says "
                  f"{by_kernel}", file=sys.stderr)
            failures += 1
    if failures:
        sys.exit(1)
    accepted = kernel.count("ok")
    print(f"[PASS] kernel and host tool agree on {len(cases)} images "
          f"({accepted} valid, {len(cases) - accepted} damaged)")


if __name__ == "__main__":
    main()
