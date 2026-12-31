#!/usr/bin/env bash
# Manage the disk that `make run` and `make run-serial` boot from.
#
#   guest_disk.sh prepare IMAGE DISK PARTITION_LBA
#   guest_disk.sh reset BUILD_DIR DISK
#   guest_disk.sh upgrade IMAGE DISK PARTITION_LBA PROGRAM...
#
# prepare copies IMAGE the first time. After that it only refreshes the boot
# sectors and the kernel, so files made in the guest stay. reset deletes DISK.
# All commands refuse a DISK inside the build directory, which `make clean` deletes.
set -euo pipefail

fail() {
  echo "ERROR: $*" >&2
  exit 1
}

partition_entry() {
  od -An -v -tx1 -j 446 -N 64 "$1"
}

# Our boot sector gives the first partition type 7f. The rest of the layout may
# differ, so that reset also takes disks from older builds.
is_guest_disk() {
  [ "$(od -An -v -tx1 -j 450 -N 1 "$1" 2>/dev/null)" = " 7f" ] &&
    [ "$(od -An -v -tx1 -j 510 -N 2 "$1" 2>/dev/null)" = " 55 aa" ]
}

# QEMU holds locks on the disk of a running guest, so this one fails then.
check_not_running() {
  [ -w "$disk" ] || fail "$disk is not writable"
  command -v python3 >/dev/null || fail "python3 is missing"
  python3 -c 'import fcntl, sys
fcntl.lockf(open(sys.argv[1], "r+b"), fcntl.LOCK_EX | fcntl.LOCK_NB)' \
    "$disk" 2>/dev/null ||
    fail "cannot lock $disk; is a guest still running on it?"
}

command="${1:-}"
case "$command" in
  prepare|upgrade) image="$2"; disk="$3"; partition_lba="$4"
    build_dir="$(dirname -- "$image")" ;;
  reset) build_dir="$2"; disk="$3" ;;
  *) fail "usage: guest_disk.sh prepare IMAGE DISK PARTITION_LBA |" \
       "reset BUILD_DIR DISK | upgrade IMAGE DISK PARTITION_LBA PROGRAM..." ;;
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

reset_command="make reset-disk DISK=$(printf %q "$disk")"

# One launch or reset at a time, or two first launches would replace each
# other's disk.
mkdir -p -- "$build_dir"
# Lock the directory itself. Opening a lock file for writing could truncate
# an unrelated file if someone had linked it to the lock path.
exec 9<"$build_dir"
flock 9

if [ "$command" = reset ]; then
  if [ ! -e "$disk" ]; then
    echo "There is no $disk. The next 'make run' creates one."
    exit 0
  fi
  is_guest_disk "$disk" ||
    fail "$disk is not a disk made by 'make run'; not deleting it"
  check_not_running
  rm -f -- "$disk"
  echo "Deleted $disk. The next 'make run' creates a new one."
  exit 0
fi

is_guest_disk "$image" ||
  fail "$image is not a complete disk image; run 'make -B all'"
if [ "$command" = upgrade ]; then
  [ -f "$disk" ] || fail "no guest disk to upgrade: $disk"
  [ ! "$image" -ef "$disk" ] || fail "DISK must not be the build image"
  shift 4
  exec python3 tools/simplefs.py upgrade "$disk" "$image" \
    --lba "$partition_lba" --programs "$@"
fi
if [ ! -e "$disk" ]; then
  [ -d "$(dirname -- "$disk")" ] ||
    fail "the directory for DISK does not exist: $(dirname -- "$disk")"
  # A new name, because "$disk.tmp" could be somebody's file.
  tmp="$(mktemp -- "$disk.XXXXXX.tmp")"
  trap 'rm -f -- "$tmp"' EXIT
  cp -- "$image" "$tmp"
  mv -- "$tmp" "$disk"
  echo "Created $disk."
  exit 0
fi

[ ! "$image" -ef "$disk" ] || fail "DISK must not be the build image"
is_guest_disk "$disk" ||
  fail "$disk is not a disk made by 'make run'; choose another DISK"
if [ "$(stat -c %s "$image")" != "$(stat -c %s "$disk")" ] ||
   [ "$(partition_entry "$image")" != "$(partition_entry "$disk")" ]; then
  fail "$disk has a different layout from this build. Save what you need" \
    "with tools/simplefs.py, then run: $reset_command"
fi
check_not_running
dd if="$image" of="$disk" bs=512 count="$partition_lba" conv=notrunc \
  status=none || fail "could not update the kernel on $disk. Its files are" \
    "unchanged; the next 'make run' tries again."
echo "Using $disk with the current kernel. Its programs and files are" \
  "unchanged. To start over: $reset_command"
