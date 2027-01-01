"""Build private legacy and nearly full v2 disks, then verify guest output."""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import simplefs as fs  # noqa: E402


def main(action, template, folder):
    split = 2048 * 512
    image = template.read_bytes()
    files = [(name, data, mode) for name, (data, mode) in fs.unpack(image[split:]).items()]
    if action == "prepare":
        boot = bytearray(image[:split])
        struct.pack_into("<I", boot, 458, 4096)
        (folder / "legacy.img").write_bytes(boot + fs.pack(4096, files))

    files.extend((f"stub{i}".encode(), b"", 0) for i in range(len(files), 126))
    payload = b"alpha beta\n" * 220000 + b"tail"
    files.append((b"source.dat", payload, 0))
    volume = folder / "large.img"
    if action == "prepare":
        volume.write_bytes(image[:split] + fs.pack(16384, files))
        return

    # Check all bytes, independently of the guest's counts and return codes.
    disk = volume.read_bytes()[split:]
    seen = fs.unpack(disk)
    if len(seen) != 128 or any(seen.get(name) != (data, mode) for name, data, mode in files):
        sys.exit("copy or failed create damaged a pre-existing file")
    entry = fs.ENTRY.unpack_from(disk, 512 + 127 * 64)
    if (entry[1].rstrip(b"\0") != b"final.dat" or entry[2] < 4096 or
            seen[b"final.dat"][0] != payload):
        sys.exit("the last slot should contain a complete copy beyond the old disk end")
    print("[PASS] host verifies all 2,420,004 copied bytes and all previous files")


if __name__ == "__main__":
    main(sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3]))
