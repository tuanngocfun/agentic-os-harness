#!/usr/bin/env bash
# Manage the disk that `make run` and `make run-serial` boot from.
#
#   guest_disk.sh prepare IMAGE DISK PARTITION_LBA
#   guest_disk.sh reset DISK
#
# prepare copies IMAGE the first time. After that it only refreshes the boot
# sectors and the kernel, so files made in the guest stay. reset deletes DISK.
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
  prepare) image="$2"; disk="$3"; partition_lba="$4" ;;
  reset) disk="$2" ;;
  *) fail "usage: guest_disk.sh prepare IMAGE DISK PARTITION_LBA | reset DISK" ;;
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
