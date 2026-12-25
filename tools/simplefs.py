#!/usr/bin/env python3
"""Create and inspect SimpleFS images on the host.

    simplefs.py create --sectors N IMAGE FILE...
    simplefs.py list   IMAGE [--lba N]
    simplefs.py cat    IMAGE NAME [--lba N]
    simplefs.py check  IMAGE [--lba N]

--lba is the first sector of the filesystem, for reading it out of a whole
disk image. The filesystem must reach the end of the image, as it does on ours.

The layout and the rules in load() must match kernel/simplefs.c. All numbers are
32-bit little endian.

    sector 0      superblock, see SUPERBLOCK below
    sectors 1-4   32 directory entries of 64 bytes, see ENTRY below
    sectors 5-    file data; each file is one unbroken run of sectors
"""
import argparse
import struct
import sys
from pathlib import Path

SECTOR = 512
MAGIC = 0x31534653
VERSION = 1
DIR_START = 1
DIR_SECTORS = 4
MAX_FILES = 32
NAME_MAX = 32
DATA_START = DIR_START + DIR_SECTORS
MAX_SECTORS = 4096
# magic, version, sector size, total sectors, directory start, directory sectors,
# data start, next free sector (a hint), maximum number of files
SUPERBLOCK = struct.Struct("<9I")
# used, name (NUL-terminated), first sector, size in bytes, allocated sectors, flags
ENTRY = struct.Struct("<I32sIIII12x")


class SimpleFSError(Exception):
    pass


def sectors_for(size):
    return (size + SECTOR - 1) // SECTOR


def valid_name(name):
    return (0 < len(name) < NAME_MAX and b"/" not in name and
            name not in (b".", b".."))


def create(image, sectors, files):
    if not DATA_START < sectors <= MAX_SECTORS:
        raise SimpleFSError(f"sector count must be {DATA_START + 1}..{MAX_SECTORS}")
    if len(files) > MAX_FILES:
        raise SimpleFSError(f"at most {MAX_FILES} files fit, got {len(files)}")

    disk = bytearray(sectors * SECTOR)
    next_sector = DATA_START
    seen = set()
    for index, path in enumerate(files):
        name = path.name.encode("ascii")
        if not valid_name(name) or name in seen:
            raise SimpleFSError(f"bad or repeated file name: {path.name}")
        seen.add(name)
        data = path.read_bytes()
        count = sectors_for(len(data))
        if next_sector + count > sectors:
            raise SimpleFSError(f"image is full at {path.name}")
        ENTRY.pack_into(disk, DIR_START * SECTOR + index * ENTRY.size, 1, name,
                        next_sector if count else 0, len(data), count, 0)
        disk[next_sector * SECTOR:next_sector * SECTOR + len(data)] = data
        next_sector += count
    SUPERBLOCK.pack_into(disk, 0, MAGIC, VERSION, SECTOR, sectors, DIR_START,
                         DIR_SECTORS, DATA_START, next_sector, MAX_FILES)
    image.write_bytes(disk)


def load(image, lba):
    """Return {name: bytes}, raising SimpleFSError on any inconsistency."""
    disk = image.read_bytes()[lba * SECTOR:]
    if not DATA_START < len(disk) // SECTOR <= MAX_SECTORS:
        raise SimpleFSError("image has an unsupported size")
    fields = SUPERBLOCK.unpack_from(disk, 0)
    total = fields[3]
    expected = (MAGIC, VERSION, SECTOR, total, DIR_START, DIR_SECTORS, DATA_START)
    if fields[:7] != expected or fields[8] != MAX_FILES:
        raise SimpleFSError("bad superblock")
    if total * SECTOR != len(disk):
        raise SimpleFSError("filesystem and image differ in size")
    if not DATA_START <= fields[7] <= total:
        raise SimpleFSError("bad free sector hint")

    files = {}
    used = {}
    for index in range(MAX_FILES):
        flag, raw, start, size, count, _ = ENTRY.unpack_from(
            disk, DIR_START * SECTOR + index * ENTRY.size)
        if not flag:
            continue
        raw_name = raw.split(b"\0", 1)[0]
        # Latin-1 maps each byte to one character, so names stay distinct.
        name = raw_name.decode("latin-1")
        if not valid_name(raw_name) or name in files:
            raise SimpleFSError(f"bad or repeated name in slot {index}")
        if sectors_for(size) > count:
            raise SimpleFSError(f"{name}: size exceeds its allocation")
        if count and not DATA_START <= start <= total - count:
            raise SimpleFSError(f"{name}: data lies outside the filesystem")
        for sector in range(start, start + count):
            if sector in used:
                raise SimpleFSError(f"{name} and {used[sector]} share a sector")
            used[sector] = name
        files[name] = disk[start * SECTOR:start * SECTOR + size]
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawTextHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    make = commands.add_parser("create")
    make.add_argument("image", type=Path)
    make.add_argument("--sectors", type=int, required=True)
    make.add_argument("files", type=Path, nargs="*")
    for name in ("list", "cat", "check"):
        command = commands.add_parser(name)
        command.add_argument("image", type=Path)
        if name == "cat":
            command.add_argument("name")
        command.add_argument("--lba", type=int, default=0)
    args = parser.parse_args()

    try:
        if args.command == "create":
            create(args.image, args.sectors, args.files)
            return 0
        files = load(args.image, args.lba)
        if args.command == "cat":
            if args.name not in files:
                raise SimpleFSError(f"no such file: {args.name}")
            sys.stdout.buffer.write(files[args.name])
        elif args.command == "list":
            for name, data in files.items():
                print(f"{len(data):7}  {name}")
        else:
            print(f"SIMPLEFS_CHECK_OK {len(files)} files")
        return 0
    except (OSError, UnicodeError, SimpleFSError) as error:
        print(f"simplefs: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
