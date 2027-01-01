#!/usr/bin/env python3
"""Create, inspect and upgrade SimpleFS images on the host.

    simplefs.py create --sectors N IMAGE FILE...
    simplefs.py list   IMAGE [--lba N]
    simplefs.py cat    IMAGE NAME [--lba N]
    simplefs.py check  IMAGE [--lba N]
    simplefs.py refresh IMAGE TEMPLATE --lba N
    simplefs.py upgrade IMAGE TEMPLATE --lba N --programs NAME...

--lba is the first sector of the filesystem, for reading it out of a whole
disk image. The filesystem must reach the end of the image, as it does on ours.

The layout and the rules in load() must match kernel/simplefs.c. All numbers are
32-bit little endian.

    sector 0      superblock, see SUPERBLOCK below
    sectors 1-4   32 directory entries of 64 bytes for version 1 (up to 2 MiB)
    sectors 1-16  128 directory entries for version 2 (over 2 MiB, up to 8 MiB)
    remaining     each file occupies one contiguous run of sectors
"""
import argparse
import fcntl
import os
import struct
import sys
import tempfile
from contextlib import contextmanager
from pathlib import Path

SECTOR = 512
MAGIC = 0x31534653
DIR_START = 1
NAME_MAX = 32
V1_DIR_SECTORS = 4
V1_MAX_SECTORS = 4096
DIR_SECTORS = 16
MAX_SECTORS = 16384
# magic, version, sector size, total sectors, directory start, directory sectors,
# data start, next free sector (a hint), maximum number of files
SUPERBLOCK = struct.Struct("<9I")
# used, name (NUL-terminated), first sector, size in bytes, allocated sectors, flags
ENTRY = struct.Struct("<I32sIIII12x")


class SimpleFSError(Exception):
    pass


def layout(sectors):
    """Only the two known geometries are valid. Derive both from the partition."""
    if not DIR_START + V1_DIR_SECTORS < sectors <= MAX_SECTORS:
        raise SimpleFSError("image has an unsupported size")
    legacy = sectors <= V1_MAX_SECTORS
    directory = V1_DIR_SECTORS if legacy else DIR_SECTORS
    return (1 if legacy else 2, directory, DIR_START + directory,
            directory * SECTOR // ENTRY.size)


def sectors_for(size):
    return (size + SECTOR - 1) // SECTOR


def valid_name(name):
    return (0 < len(name) < NAME_MAX and b"/" not in name and b"\0" not in name and
            name not in (b".", b".."))


def create(image, sectors, files):
    entries = [(path.name.encode("ascii"), path.read_bytes(), 0)
               for path in files]
    image.write_bytes(pack(sectors, entries))


def pack(sectors, files):
    """Pack (raw name, contents, flags) entries into a new filesystem."""
    version, directory, data_start, slots = layout(sectors)
    if len(files) > slots:
        raise SimpleFSError(f"at most {slots} files fit, got {len(files)}")

    disk = bytearray(sectors * SECTOR)
    next_sector = data_start
    seen = set()
    for index, (name, data, flags) in enumerate(files):
        if not valid_name(name) or name in seen:
            raise SimpleFSError(f"bad or repeated file name: {name!r}")
        seen.add(name)
        count = sectors_for(len(data))
        if next_sector + count > sectors:
            raise SimpleFSError(f"image is full at {name!r}")
        ENTRY.pack_into(disk, DIR_START * SECTOR + index * ENTRY.size, 1, name,
                        next_sector if count else 0, len(data), count, flags)
        disk[next_sector * SECTOR:next_sector * SECTOR + len(data)] = data
        next_sector += count
    SUPERBLOCK.pack_into(disk, 0, MAGIC, version, SECTOR, sectors, DIR_START,
                         directory, data_start, next_sector, slots)
    return disk


def load(image, lba):
    """Return {name: bytes}, raising SimpleFSError on any inconsistency."""
    return {name.decode("latin-1"): data for name, (data, _) in
            unpack(image.read_bytes()[lba * SECTOR:]).items()}


def unpack(disk):
    """Keep names as bytes. No guest filename is ever used as a host path."""
    version, directory, data_start, slots = layout(len(disk) // SECTOR)
    fields = SUPERBLOCK.unpack_from(disk, 0)
    total = fields[3]
    expected = (MAGIC, version, SECTOR, total, DIR_START, directory, data_start)
    if fields[:7] != expected or fields[8] != slots:
        raise SimpleFSError("bad superblock")
    if total * SECTOR != len(disk):
        raise SimpleFSError("filesystem and image differ in size")
    if not data_start <= fields[7] <= total:
        raise SimpleFSError("bad free sector hint")

    files = {}
    used = {}
    for index in range(slots):
        flag, raw, start, size, count, flags = ENTRY.unpack_from(
            disk, DIR_START * SECTOR + index * ENTRY.size)
        if not flag:
            continue
        name = raw.split(b"\0", 1)[0]
        if not valid_name(name) or name in files:
            raise SimpleFSError(f"bad or repeated name in slot {index}")
        if sectors_for(size) > count:
            raise SimpleFSError(f"{name}: size exceeds its allocation")
        if count and not data_start <= start <= total - count:
            raise SimpleFSError(f"{name}: data lies outside the filesystem")
        for sector in range(start, start + count):
            if sector in used:
                raise SimpleFSError(f"{name} and {used[sector]} share a sector")
            used[sector] = name
        files[name] = (disk[start * SECTOR:start * SECTOR + size], flags)
    return files


@contextmanager
def locked_disk(image, template, lba):
    """Validate both layouts and keep QEMU out until publishing is complete."""
    if not image.name.endswith(".img") or not image.is_file() or lba < 1:
        raise SimpleFSError("expected a regular guest disk with a partition")
    if image.samefile(template):
        raise SimpleFSError("guest disk must differ from the build image")
    current = template.read_bytes()
    split = lba * SECTOR
    sectors = (len(current) - split) // SECTOR
    if (len(current) <= split or current[510:512] != b"\x55\xaa" or
            current[450] != 0x7f or struct.unpack_from("<II", current, 454) !=
            (lba, sectors) or len(current) % SECTOR):
        raise SimpleFSError("invalid build image")
    layout(sectors)
    with image.open("r+b") as source:
        try:
            fcntl.lockf(source, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as error:
            raise SimpleFSError("cannot lock disk. Is a guest still running?") from error
        size = os.fstat(source.fileno()).st_size
        # Only the previous default disk may be smaller than the current
        # template. All MBR fields except its sector count must still match.
        if size != len(current) and not (
                sectors == MAX_SECTORS and size == split + V1_MAX_SECTORS * SECTOR):
            raise SimpleFSError("disk size differs from this build")
        boot = bytearray(current[:split])
        struct.pack_into("<I", boot, 458, (size - split) // SECTOR)
        source.seek(446)
        if source.read(66) != boot[446:512]:
            raise SimpleFSError("partition layout differs from this build")
        source.seek(0)
        yield source, current, boot


def refresh(image, template, lba):
    """Refresh boot code in place, preserving the original partition table."""
    with locked_disk(image, template, lba) as (source, _, boot):
        source.write(boot)
        source.flush()
        os.fsync(source.fileno())


def upgrade(image, template, lba, programs):
    """Publish a sibling image with current boot code and programs. Never replace."""
    image = image.resolve(strict=True)
    output = image.with_name(image.name[:-4] + ".upgraded.img")
    split = lba * SECTOR
    with locked_disk(image, template, lba) as (source, current, _):
        fresh = unpack(current[split:])
        source.seek(split)
        files = unpack(source.read())
        for program in programs:
            name = program.encode("ascii")
            if name not in fresh:
                raise SimpleFSError(f"missing program in build image: {program}")
            files[name] = fresh[name]
        entries = [(name, data, flags) for name, (data, flags) in files.items()]
        root = pack((len(current) - split) // SECTOR, entries)
        # Link only after all bytes have reached disk. link() atomically
        # refuses an existing destination, including dangling symlinks.
        with tempfile.NamedTemporaryFile(dir=image.parent) as tmp:
            tmp.write(current[:split])
            tmp.write(root)
            tmp.flush()
            os.fsync(tmp.fileno())
            os.link(tmp.name, output)
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawTextHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    make = commands.add_parser("create")
    make.add_argument("image", type=Path)
    make.add_argument("--sectors", type=int, required=True)
    make.add_argument("files", type=Path, nargs="*")
    refresh_cmd = commands.add_parser("refresh")
    refresh_cmd.add_argument("image", type=Path)
    refresh_cmd.add_argument("template", type=Path)
    refresh_cmd.add_argument("--lba", type=int, required=True)
    update = commands.add_parser("upgrade")
    update.add_argument("image", type=Path)
    update.add_argument("template", type=Path)
    update.add_argument("--lba", type=int, required=True)
    update.add_argument("--programs", nargs="+", required=True)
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
        if args.command == "refresh":
            refresh(args.image, args.template, args.lba)
            return 0
        if args.command == "upgrade":
            output = upgrade(args.image, args.template, args.lba, args.programs)
            print(f"Created {output}. Original guest disk unchanged.")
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
