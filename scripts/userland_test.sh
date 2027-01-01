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
  rm -f "$work/monitor.$scenario"
  qemu_runtime_begin || exit 1
  QEMU_BIOS_DIR="$QEMU_BIOS_DIR" timeout 300 python3 \
    "$SCRIPTS/userland_driver.py" "$scenario" "$QEMU_RUNTIME_QEMU_PATH" \
    "${DRIVE:-$OS_IMG}" "$SERIAL_LOG" "$work/monitor.$scenario" 2>"$QEMU_LOG"
  status=$?
  cat "$QEMU_LOG" >&2
  qemu_runtime_verify "$status" interactive || fail "$scenario scenario failed"
}

echo "=== Testing User-Mode System ==="
[ -f "$SOURCE_IMG" ] || fail "$SOURCE_IMG not found; run make all first"
cp "$SOURCE_IMG" "$OS_IMG" || fail "cannot copy the image"
qemu_runtime_preflight || exit 1

python3 -B "$SCRIPTS/userland_driver_test.py" || fail "terminal output regression"
run_scenario main
run_scenario second-boot

python3 tools/simplefs.py check "$OS_IMG" --lba "$FS_PARTITION_LBA" ||
  fail "filesystem is inconsistent after use"
text="$(python3 tools/simplefs.py cat "$OS_IMG" guest.txt \
  --lba "$FS_PARTITION_LBA")" || fail "host cannot read the guest's file"
[ "$text" = "from the guest" ] || fail "unexpected guest file: $text"
echo "[PASS] host reads the file the guest wrote"

cp "$SOURCE_IMG" "$OS_IMG" || fail "cannot copy the image"
run_scenario repeated-commands

entry_field() {  # file number, byte offset in its directory entry
  od -An -tu4 -N 4 -j "$((FS_PARTITION_LBA * 512 + 512 + $1 * 64 + $2))" \
    "$SOURCE_IMG" | tr -d ' '
}

# The packed template ends with readme.txt. Fail writes to its directory
# sector, the first free slot and the end of /sh, even across slot boundaries.
readme="$(python3 tools/simplefs.py list "$SOURCE_IMG" \
  --lba "$FS_PARTITION_LBA" | grep -n ' readme[.]txt$' | cut -d: -f1)"
[ -n "$readme" ] || fail "missing readme.txt"
sh_last="$((FS_PARTITION_LBA + $(entry_field 1 36) + $(entry_field 1 44) - 1))"
cp "$SOURCE_IMG" "$OS_IMG" || fail "cannot copy the image"
for sector in "$((FS_PARTITION_LBA + 1 + (readme - 1) / 8))" \
              "$((FS_PARTITION_LBA + 1 + readme / 8))" "$sh_last"; do
  cat >> "$work/write-error.conf" <<CONF
[inject-error]
event = "write_aio"
iotype = "write"
errno = "5"
sector = "$sector"
once = "off"
CONF
done
DRIVE="blkdebug:$work/write-error.conf:$OS_IMG" run_scenario write-error
python3 tools/simplefs.py check "$OS_IMG" --lba "$FS_PARTITION_LBA" ||
  fail "filesystem is inconsistent after failed writes"

# Start counting only at the first write, past any startup flushes.
after_flushes() {
  local completed=$1 event=${2:-flush_to_disk} i
  cat <<CONF
[set-state]
event = "write_aio"
state = "1"
new_state = "2"
CONF
  for ((i = 2; i < completed + 2; i++)); do
    cat <<CONF
[set-state]
event = "$event"
state = "$i"
new_state = "$((i + 1))"
CONF
  done
}

fail_flush_rule() {
  cat <<CONF
[inject-error]
event = "flush_to_disk"
iotype = "flush"
state = "$(($1 + 2))"
errno = "5"
once = "on"
CONF
}

# Allow the fixture copy's data and directory, then fail the patch data.
cp "$SOURCE_IMG" "$OS_IMG" || fail "cannot copy the image"
{ after_flushes 2; fail_flush_rule 2; } > "$work/overwrite-error.conf" ||
  fail "cannot prepare overwrite error"
DRIVE="blkdebug:$work/overwrite-error.conf:$OS_IMG" run_scenario overwrite-error
python3 tools/simplefs.py check "$OS_IMG" --lba "$FS_PARTITION_LBA" ||
  fail "filesystem is inconsistent after failed overwrite"
python3 tools/simplefs.py cat "$OS_IMG" ut.patch --lba "$FS_PARTITION_LBA" |
  cmp - <(sed '1s/^Welcome/WXlcome/' user/root/readme.txt) ||
  fail "host did not recover the retried overwrite"

# Allow the copy and the appended line. Reject the new length's flush.
cp "$SOURCE_IMG" "$OS_IMG" || fail "cannot copy the image"
{ after_flushes 3; fail_flush_rule 3; } > "$work/append-error.conf" ||
  fail "cannot prepare append error"
DRIVE="blkdebug:$work/append-error.conf:$OS_IMG" run_scenario append-error
run_scenario append-recovery

# Creating the file commits its entry. Echo then writes the whole line
# with one data flush and one directory flush.
echo_flushes=3

# Make the first file after the programs and the last directory sector unreadable
# once the guest has run sync.
cp "$SOURCE_IMG" "$OS_IMG" || fail "cannot copy the image"
directory="$(od -An -tu4 -N 4 -j "$((FS_PARTITION_LBA * 512 + 20))" "$SOURCE_IMG")"
# An explicit sync with no pending writes reaches flush_to_os only in QEMU.
after_flushes "$((echo_flushes + 1))" flush_to_os > "$work/read-error.conf" ||
  fail "cannot prepare read error"
for sector in "$((FS_PARTITION_LBA + directory))" \
  "$((FS_PARTITION_LBA + $(entry_field "$((readme - 1))" 36)))"; do
  cat >> "$work/read-error.conf" <<CONF
[inject-error]
event = "read_aio"
iotype = "read"
errno = "5"
state = "$((echo_flushes + 3))"
sector = "$sector"
once = "off"
CONF
done
DRIVE="blkdebug:$work/read-error.conf:$OS_IMG" run_scenario read-error

# QEMU skips flush_to_disk after committed writes. Fail a further append's
# data flush to leave dirty sectors, then fail the first shutdown flush.
{
  after_flushes "$((echo_flushes + 1))"
  fail_flush_rule "$echo_flushes"
  fail_flush_rule "$((echo_flushes + 1))"
} > "$work/flush-error.conf" || fail "cannot prepare flush error"
for action in reboot poweroff; do
  cp "$SOURCE_IMG" "$OS_IMG" || fail "cannot copy the image"
  DRIVE="blkdebug:$work/flush-error.conf:$OS_IMG" run_scenario "flush-$action"
  [ "$(python3 tools/simplefs.py cat "$OS_IMG" dirty --lba "$FS_PARTITION_LBA")" = retry ] ||
    fail "file did not survive $action after a failed flush"
done

# RT-FS-003: damage the filesystem in different ways: the superblock, two files sharing
# their sectors, and two files with one name. The kernel must fall back without
# touching the disk.
patch_image() {
  printf "$2" | dd of="$OS_IMG" bs=1 conv=notrunc 2>/dev/null \
    seek="$((FS_PARTITION_LBA * 512 + $1))" || fail "cannot damage the image"
}
first_data="$(printf '\\%03o' "$(entry_field 0 36)")"
for damage in "0 XXXX" "$((512 + 64 + 36)) $first_data" "$((512 + 64 + 4)) init\\000"; do
  cp "$SOURCE_IMG" "$OS_IMG" || fail "cannot copy the image"
  patch_image "${damage%% *}" "${damage#* }"
  if python3 tools/simplefs.py check "$OS_IMG" --lba "$FS_PARTITION_LBA" \
    >/dev/null 2>&1; then
    fail "the host tool accepts a damaged filesystem"
  fi
  before="$(sha256sum < "$OS_IMG")"
  run_scenario damaged
  [ "$(sha256sum < "$OS_IMG")" = "$before" ] ||
    fail "a damaged filesystem was modified"
  echo "[PASS] damaged filesystem is left untouched"
done

echo "USERLAND_TEST_OK"
