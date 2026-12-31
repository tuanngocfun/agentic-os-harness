"""Check both links against the loader and compare the same compiled objects."""

import struct
import sys
from pathlib import Path

HEADER = struct.Struct("<16sHHIIIIIHHHHHH")
PROGRAM = struct.Struct("<8I")
PAGE = 4096
KERNEL_BASE = 0x1000
USER_BASE = 0x40000000
USER_LIMIT = 65536  # ELF_MAX_IMAGE_SIZE and ELF_MAX_LOAD_MEMORY_SIZE


def require(condition, message):
    if not condition:
        raise ValueError(message)


def inspect(image, raw=None):
    """Return PT_LOAD memory bytes and pages, excluding gaps between segments."""
    kernel = raw is not None
    require(len(image) >= HEADER.size + 2 * PROGRAM.size, "short ELF headers")
    ident, kind, cpu, version, entry, phoff, _, _, size, stride, count, *_ = HEADER.unpack_from(image)
    require(ident[:7] == b"\x7fELF\x01\x01\x01" and (kind, cpu, version) == (2, 3, 1),
            "expected an ELF32 little-endian i386 executable")
    require(size == phoff == HEADER.size and stride == PROGRAM.size and count == 2,
            "expected exactly two program headers")
    base, limit = (KERNEL_BASE, 0x80000) if kernel else (USER_BASE, 0x90000000)
    require(entry == (base if kernel else base + phoff + stride * count), "wrong entry point")

    previous_end = base
    memory = pages = 0
    raw_end = 0
    for index, flags in enumerate((5, 6)):  # RX code, RW data
        segment = PROGRAM.unpack_from(image, phoff + stride * index)
        kind, offset, addr, physical, filesz, memsz, permissions, alignment = segment
        require((kind, permissions) == (1, flags), "expected RX then RW PT_LOAD")
        require(0 < memsz and filesz <= memsz, "empty or undersized segment")
        require(offset + filesz <= len(image), "segment extends past EOF")
        require(alignment == PAGE and offset % PAGE == addr % PAGE and addr == physical,
                "incorrect address or alignment")
        require(previous_end <= addr and addr + memsz <= limit, "shared or out-of-range page")
        previous_end = (addr + memsz + PAGE - 1) // PAGE * PAGE
        memory += memsz
        pages += (addr % PAGE + memsz + PAGE - 1) // PAGE
        if index == 0:
            require(addr == entry and filesz > 0, "entry must start file-backed code")
        if kernel and filesz:
            start = addr - base
            raw_end = start + filesz
            require(raw[start:raw_end] == image[offset:offset + filesz],
                    "boot payload differs from ELF")
    if kernel:
        require(raw_end == len(raw), "unexpected bytes in boot payload")
    else:
        require(max(len(image), memory) <= USER_LIMIT, "user loader budget exceeded")
    return memory, pages


def check_rejections(image):
    # Model the empty RW segment produced when collection removes all globals,
    # plus invalid entry, permissions and alignment in a known-good executable.
    for offset, value in ((24, 0), (HEADER.size + 24, 7), (HEADER.size + 28, 1),
                          (HEADER.size + PROGRAM.size + 20, 0)):
        broken = bytearray(image)
        struct.pack_into("<I", broken, offset, value)
        try:
            inspect(broken)
        except ValueError:
            continue
        raise ValueError(f"accepted invalid ELF field at offset {offset}")


def measure(kernel_dir, user_dir, programs):
    raw = (kernel_dir / "kernel.bin").read_bytes()
    kernel_memory, _ = inspect((kernel_dir / "kernel.elf").read_bytes(), raw)
    user_bytes = sectors = pages = 0
    for name in programs:
        path = user_dir / name
        image = path.read_bytes()
        try:
            _, mapped = inspect(image)
            pages += mapped
        except ValueError as exc:
            raise ValueError(f"{path}: {exc}") from exc
        user_bytes += len(image)
        sectors += (len(image) + 511) // 512
    return len(raw), kernel_memory, user_bytes, sectors, pages


def main(root, programs):
    control = root / "link-control"
    before = measure(control, control, programs)
    after = measure(root, root / "user", programs)
    check_rejections((root / "user" / programs[0]).read_bytes())
    print(f"Identical objects, without vs with --gc-sections ({len(programs)} user programs)")
    for label, old, new in zip(("kernel.bin bytes", "kernel PT_LOAD bytes",
                               "user ELF bytes", "user SimpleFS sectors",
                               "user PT_LOAD pages summed across ELFs"), before, after):
        print(f"{label}: {old} -> {new}")
    require(after[0] <= before[0] and after[1] < before[1], "no kernel footprint improvement")
    require(after[2] < before[2] and after[3] < before[3], "no user footprint improvement")
    print("LINK_TEST_OK")


if __name__ == "__main__":
    try:
        main(Path(sys.argv[1]), sys.argv[2:])
    except (OSError, ValueError) as error:
        sys.exit(f"link test failed: {error}")
