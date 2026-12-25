#!/usr/bin/env bash
# Files made in the guest must survive ordinary `make run-serial` launches,
# rebuilds, and `make clean`; only `make reset-disk` may delete them.
set -u

PATH="${TOOLCHAIN_PATH:-/home/ngocnt/opt/cross/bin:/home/ngocnt/opt/bin}:$PATH"

BUILD_DIR="${BUILD_DIR:-build}"
OS_IMG="${OS_IMG:-build/os.img}"
FS_PARTITION_LBA=2048
QEMU="${QEMU:-qemu-system-i386}"
QEMU_BIOS_DIR="${QEMU_BIOS_DIR:-}"
SCRIPTS="$(dirname "$0")"
source "$SCRIPTS/qemu_runtime.sh"

work="$(mktemp -d)"
inside=""
trap 'rm -rf "$work" ${inside:+"$inside"}' EXIT
disk="$work/disk.img"

fail() {
  echo "[FAIL] $*" >&2
  exit 1
}

launch() {
  scenario="$1"
  TASK_NAME="guest-disk-$scenario"
  SERIAL_LOG="$BUILD_DIR/serial.guest_disk.log"
  QEMU_LOG="$BUILD_DIR/qemu.guest_disk.log"
  qemu_runtime_begin || exit 1
  timeout 120 python3 "$SCRIPTS/userland_driver.py" "$scenario" \
    "$QEMU_RUNTIME_QEMU_PATH" "$disk" "$SERIAL_LOG" unused 2>"$QEMU_LOG"
  status=$?
  cat "$QEMU_LOG" >&2
  # The machine booted $disk, not the template that the preflight checked.
  OS_IMG="$disk" qemu_runtime_verify "$status" interactive ||
    fail "$scenario failed"
  tail -n 1 "$QEMU_RUNTIME_EVIDENCE_LOG" | grep -Fq \
    "\"os_image\":\"$disk\",\"os_image_sha256\":\"$(sha256sum < "$disk" |
      cut -d ' ' -f 1)\"" || fail "the evidence is not about $disk"
}

files_hash() {
  tail -c "+$((FS_PARTITION_LBA * 512 + 1))" "$disk" | sha256sum
}

echo "=== Testing The Guest Disk ==="
[ -f "$OS_IMG" ] || fail "$OS_IMG not found; run make all first"
qemu_runtime_preflight || exit 1

launch first-launch
launch next-launch

before="$(files_hash)"
image_time="$(stat -c %y "$OS_IMG")"
make all >/dev/null || fail "make all failed"
[ "$(stat -c %y "$OS_IMG")" = "$image_time" ] ||
  fail "make all rebuilt an image that was up to date"
make -B all >/dev/null 2>&1 || fail "forced rebuild failed"
make guest-disk DISK="$disk" || fail "make guest-disk failed"
[ "$(files_hash)" = "$before" ] || fail "a rebuild changed the guest's files"
cmp -n "$((FS_PARTITION_LBA * 512))" "$OS_IMG" "$disk" ||
  fail "the new kernel was not installed"
echo "[PASS] a rebuild updates the kernel and keeps the files"
launch next-launch

[ "$(make -n clean | grep -c disk.img)" = 0 ] ||
  fail "make clean touches the guest disk"

# Every spelling of a path in the build directory must be refused before
# anything is created, changed, or deleted.
inside="$(mktemp -d "$BUILD_DIR/guest-disk-test.XXXXXX")" ||
  fail "cannot create a directory in $BUILD_DIR"
cp "$disk" "$inside/x.img" || fail "cannot copy the disk"
name="${inside##*/}"
ln -s "$PWD/$inside" "$work/dir"
ln -s "$PWD/$inside/x.img" "$work/file.img"
ln -s "$PWD/$inside/new.img" "$work/new.img"
before="$(sha256sum < "$disk")"
for path in "$inside/x.img" "./$inside/x.img" "$PWD/$inside/x.img" \
  "$BUILD_DIR/../$inside/x.img" "$BUILD_DIR/missing/../$name/x.img" \
  "$work/dir/x.img" "$work/file.img" "$inside/new.img" "$work/dir/new.img" \
  "$work/new.img" "$inside/missing/new.img"; do
  for target in guest-disk reset-disk; do
    if make "$target" DISK="$path" >"$work/output" 2>&1; then
      fail "make $target accepted $path"
    fi
    grep -q "inside the build directory" "$work/output" ||
      fail "make $target DISK=$path: $(cat "$work/output")"
  done
done
[ "$(ls -A "$inside")" = x.img ] && [ -L "$work/file.img" ] &&
  [ -L "$work/new.img" ] && [ "$(sha256sum < "$inside/x.img")" = "$before" ] ||
  fail "refusing a disk in $BUILD_DIR changed something"
if make guest-disk DISK="$work/missing/new.img" >/dev/null 2>&1 ||
   [ -e "$work/missing" ]; then
  fail "a disk in a missing directory was accepted"
fi
echo "[PASS] a disk in the build directory is refused and unchanged"

cp "$disk" "$work/other.img"
truncate -s +512 "$work/other.img"
before="$(sha256sum < "$work/other.img")"
if make guest-disk DISK="$work/other.img" >/dev/null 2>&1; then
  fail "a disk with another layout was accepted"
fi
[ "$(sha256sum < "$work/other.img")" = "$before" ] ||
  fail "a disk with another layout was modified"
echo "[PASS] a disk with another layout is refused and unchanged"

make reset-disk DISK="$disk" >/dev/null || fail "make reset-disk failed"
[ ! -e "$disk" ] || fail "make reset-disk kept the disk"
if make reset-disk DISK="$work" >/dev/null 2>&1 || [ ! -d "$work" ]; then
  fail "make reset-disk accepted something that is not a disk"
fi
echo "[PASS] only make reset-disk deletes the disk"

echo "GUEST_DISK_TEST_OK"
