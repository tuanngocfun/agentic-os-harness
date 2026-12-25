#!/usr/bin/env bash
# Manage the disk that `make run` and `make run-serial` boot from.
#
#   guest_disk.sh prepare IMAGE DISK PARTITION_LBA
#   guest_disk.sh reset BUILD_DIR DISK
#
# prepare copies IMAGE the first time. After that it only refreshes the boot
# sectors and the kernel, so files made in the guest stay. reset deletes DISK.
# Neither accepts a DISK inside the build directory, which `make clean` deletes.
set -euo pipefail

fail() {
  echo "ERROR: $*" >&2
  exit 1
}

partition_entry() {
  od -An -v -tx1 -j 446 -N 64 "$1"
}

command="${1:-}"
case "$command" in
  prepare) image="$2"; disk="$3"; partition_lba="$4"
    build_dir="$(dirname -- "$image")" ;;
  reset) build_dir="$2"; disk="$3" ;;
  *) fail "usage: guest_disk.sh prepare IMAGE DISK PARTITION_LBA |" \
       "reset BUILD_DIR DISK" ;;
esac

# From here on DISK is the real file, whatever links and dots led to it. Parts
# of the path may not exist yet.
[ -n "$disk" ] || fail "DISK is empty"
build_dir="$(realpath -m -- "$build_dir")" || fail "cannot resolve $build_dir"
disk="$(realpath -m -- "$disk")" || fail "cannot resolve DISK"
case "$disk" in
  "$build_dir"/*)
    fail "DISK is inside the build directory, which 'make clean' deletes:" \
      "$disk. Choose a path outside it, and move the disk there if it exists."
    ;;
esac

case "$disk" in
  *.img) ;;
  *) fail "DISK must end in .img: $disk" ;;
esac
if [ -e "$disk" ] && [ ! -f "$disk" ]; then
  fail "DISK is not a regular file: $disk"
fi

if [ "$command" = reset ]; then
  rm -f -- "$disk"
  echo "Deleted $disk. The next 'make run' creates a new one."
  exit 0
fi

if [ ! -e "$disk" ]; then
  [ -d "$(dirname -- "$disk")" ] ||
    fail "the directory for DISK does not exist: $(dirname -- "$disk")"
  cp -- "$image" "$disk.tmp"
  mv -- "$disk.tmp" "$disk"
  echo "Created $disk."
  exit 0
fi

[ ! "$image" -ef "$disk" ] || fail "DISK must not be the build image"
if [ "$(stat -c %s "$image")" != "$(stat -c %s "$disk")" ] ||
   [ "$(partition_entry "$image")" != "$(partition_entry "$disk")" ]; then
  fail "$disk has a different layout from this build. Save what you need" \
    "with tools/simplefs.py, then run 'make reset-disk'."
fi
dd if="$image" of="$disk" bs=512 count="$partition_lba" conv=notrunc 2>/dev/null
echo "Using $disk with the current kernel. Its programs and files are" \
  "unchanged; 'make reset-disk' starts over."
