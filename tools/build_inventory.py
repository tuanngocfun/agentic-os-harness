#!/usr/bin/env python3
"""Write a CycloneDX 1.6 inventory for the current build, entirely offline."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from urllib.parse import quote

import simplefs

BUILD = Path("build")
RECIPE = Path(".oss-scanner/Dockerfile")
ARCHIVES = ("binutils-2.41.tar.xz", "gcc-13.2.0.tar.xz", "qemu-4.2.1.tar.xz")


def command(*args):
    return subprocess.check_output(args, text=True, env={**os.environ, "LC_ALL": "C"}).strip()


def digest(path):
    sha = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            sha.update(chunk)
    return sha.hexdigest()


def component(kind, name, role, sha=None, **fields):
    result = {"type": kind, "name": name,
              "properties": [{"name": "agentic-os:role", "value": role}], **fields}
    if sha:
        result["hashes"] = [{"alg": "SHA-256", "content": sha}]
    return result


def sources(recipe, directory=None):
    """Distinguish the recipe's declared inputs from locally verified archives."""
    pins = re.findall(r'echo "([0-9a-f]{64})  ([^"]+)" \| sha256sum -c -;', recipe)
    if sorted(name for _, name in pins) != sorted(ARCHIVES):
        raise ValueError("expected one checksum per pinned toolchain archive")
    inputs = []
    for sha, name in sorted(pins, key=lambda item: item[1]):
        if directory is not None and digest(directory / name) != sha:
            raise ValueError(f"archive checksum mismatch: {name}")
        role = "verified-archive" if directory is not None else "recipe-archive"
        inputs.append(component("file", name, role, sha))
    return inputs


def debian_packages(rows):
    packages = {}
    for line in rows.splitlines():
        status, name, version, arch = line.split("\t")
        if status != "installed":
            continue
        if not all((name, version, arch)) or (name, arch) in packages:
            raise ValueError("invalid or duplicate installed package")
        purl = f"pkg:deb/debian/{quote(name, safe='')}@{quote(version, safe='')}?arch={arch}"
        packages[name, arch] = component("library", name, "builder-package",
                                         version=version, purl=purl)
    if not packages:
        raise ValueError("no installed packages reported")
    return [packages[key] for key in sorted(packages)]


def verify_toolchain(target, gcc, ld, qemu):
    if (target != "i686-elf" or gcc != "13.2.0" or
            not ld.endswith(" 2.41") or qemu != "QEMU emulator version 4.2.1"):
        raise ValueError("expected i686-elf GCC 13.2.0, binutils 2.41 and QEMU 4.2.1")


def build_tools():
    gcc = command("i686-elf-gcc", "-dumpfullversion")
    ld = command("i686-elf-ld", "--version").splitlines()[0]
    qemu = command("qemu-system-i386", "--version").splitlines()[0]
    verify_toolchain(command("i686-elf-gcc", "-dumpmachine"), gcc, ld, qemu)
    versions = {"i686-elf-gcc": gcc, "i686-elf-ld": ld.split()[-1],
                "qemu-system-i386": qemu.split()[-1], "nasm": command("nasm", "-v").split()[-1]}
    tools = [component("application", name, "builder-tool",
                       digest(Path(shutil.which(name))), version=version)
             for name, version in versions.items()]
    lib = Path(command("i686-elf-gcc", "-print-libgcc-file-name"))
    tools.append(component("library", "libgcc.a", "link-input", digest(lib), version=gcc))
    bios = Path(os.environ["QEMU_BIOS_DIR"])
    for name in ("bios-256k.bin", "vgabios-stdvga.bin", "kvmvapic.bin"):
        tools.append(component("firmware", name, "emulator", digest(bios / name)))
    return tools


def guest_files(image, directory):
    """Use the actual disk image. A stale kernel or filesystem is an error."""
    parts = []
    for name, lba in (("boot.bin", 0), ("stage2.bin", 1), ("kernel.bin", 33),
                      ("root.img", 2048)):
        data = (directory / name).read_bytes()
        offset = lba * simplefs.SECTOR
        if not data or image[offset:offset + len(data)] != data:
            raise ValueError(f"disk image differs from {name}")
        parts.append(component("file", name, "guest", hashlib.sha256(data).hexdigest()))
    files = simplefs.unpack(image[2048 * simplefs.SECTOR:])
    for name, (data, _) in sorted(files.items()):
        parts.append(component("file", "/" + name.decode("latin-1"), "guest",
                               hashlib.sha256(data).hexdigest()))
    return parts


def inventory(archives=None, packages=False):
    image = (BUILD / "os.img").read_bytes()
    components = guest_files(image, BUILD)
    components.extend(build_tools())
    components.extend(sources(RECIPE.read_text(), archives))
    if packages:
        rows = command("dpkg-query", "-W",
                       "-f=${db:Status-Status}\\t${Package}\\t${Version}\\t${Architecture}\\n")
        components.extend(debian_packages(rows))
    version = command("git", "rev-parse", "HEAD")
    if command("git", "status", "--porcelain", "--untracked-files=normal"):
        version += "-dirty"
    root = component("operating-system", "agentic-os-harness", "guest-image",
                     hashlib.sha256(image).hexdigest(), version=version)
    return {"bomFormat": "CycloneDX", "specVersion": "1.6", "version": 1,
            "metadata": {"component": root}, "components": components}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archives", type=Path, help="verify local source archives")
    parser.add_argument("--debian-packages", action="store_true",
                        help="include installed Debian packages inside the CI builder")
    args = parser.parse_args()
    try:
        data = inventory(args.archives, args.debian_packages)
    except (KeyError, OSError, ValueError, subprocess.CalledProcessError,
            simplefs.SimpleFSError) as exc:
        parser.exit(1, f"inventory: {exc}\n")
    json.dump(data, sys.stdout, sort_keys=True, indent=2)
    print()


if __name__ == "__main__":
    main()
