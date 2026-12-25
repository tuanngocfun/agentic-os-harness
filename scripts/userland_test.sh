#!/usr/bin/env bash
# End-to-end test of the user-mode system on a private copy of the disk image.
set -u

PATH="${TOOLCHAIN_PATH:-/home/ngocnt/opt/cross/bin:/home/ngocnt/opt/bin}:$PATH"

BUILD_DIR="${BUILD_DIR:-build}"
SOURCE_IMG="${OS_IMG:-build/os.img}"
OS_IMG="$BUILD_DIR/userland-test.img"
FS_PARTITION_LBA=2048
QEMU="${QEMU:-qemu-system-i386}"
QEMU_BIOS_DIR="${QEMU_BIOS_DIR:-}"
SCRIPTS="$(dirname "$0")"
source "$SCRIPTS/qemu_runtime.sh"

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

fail() {
  echo "[FAIL] $*" >&2
  exit 1
}

run_scenario() {
  scenario="$1"
  TASK_NAME="userland-$scenario"
  SERIAL_LOG="$BUILD_DIR/serial.userland.$scenario.log"
  QEMU_LOG="$BUILD_DIR/qemu.userland.$scenario.log"
  qemu_runtime_begin || exit 1
  QEMU_BIOS_DIR="$QEMU_BIOS_DIR" timeout 300 python3 \
    "$SCRIPTS/userland_driver.py" "$scenario" "$QEMU_RUNTIME_QEMU_PATH" \
    "$OS_IMG" "$SERIAL_LOG" "$work/monitor.$scenario" 2>"$QEMU_LOG"
  status=$?
  cat "$QEMU_LOG" >&2
  qemu_runtime_verify "$status" interactive || fail "$scenario scenario failed"
}

echo "=== Testing User-Mode System ==="
[ -f "$SOURCE_IMG" ] || fail "$SOURCE_IMG not found; run make all first"
cp "$SOURCE_IMG" "$OS_IMG" || fail "cannot copy the image"
qemu_runtime_preflight || exit 1

run_scenario main
run_scenario second-boot

python3 tools/simplefs.py check "$OS_IMG" --lba "$FS_PARTITION_LBA" ||
  fail "filesystem is inconsistent after use"
text="$(python3 tools/simplefs.py cat "$OS_IMG" guest.txt \
  --lba "$FS_PARTITION_LBA")" || fail "host cannot read the guest's file"
[ "$text" = "from the guest" ] || fail "unexpected guest file: $text"
echo "[PASS] host reads the file the guest wrote"

# Damage the superblock. The kernel must fall back without touching the disk.
printf 'XXXXXXXX' | dd of="$OS_IMG" bs=512 seek="$FS_PARTITION_LBA" \
  conv=notrunc 2>/dev/null || fail "cannot damage the image"
before="$(sha256sum < "$OS_IMG")"
run_scenario damaged
[ "$(sha256sum < "$OS_IMG")" = "$before" ] ||
  fail "a damaged filesystem was modified"
echo "[PASS] damaged filesystem is left untouched"

echo "USERLAND_TEST_OK"
