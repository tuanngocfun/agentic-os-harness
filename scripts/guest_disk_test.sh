#!/usr/bin/env bash
# Files made in the guest must survive ordinary `make run-serial` launches,
# rebuilds, and `make clean`; only `make reset-disk` may delete them.
set -u
# Options meant for the outer make, such as -B, would change the ones below.
unset MAKEFLAGS MFLAGS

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
guest=""
cleanup() {
  [ -z "$guest" ] || kill "$guest" 2>/dev/null
  rm -rf "$work" ${inside:+"$inside"}
}
trap cleanup EXIT
# Characters that make, the shell, or QEMU would treat specially.
disk="$work/my disk,\$HOME:1.img"

fail() {
  echo "[FAIL] $*" >&2
  exit 1
}

# Stands in for QEMU to hash the disk at the moment it boots.
cat > "$work/qemu" <<'QEMU'
#!/usr/bin/env bash
sha256sum < "$BOOT_DISK" > "$BOOT_HASH" || exit 1
exec "$REAL_QEMU" "$@"
QEMU
chmod +x "$work/qemu"

# launch SCENARIO EXPECTED: boot $disk, which must equal EXPECTED at that time.
launch() {
  scenario="$1"
  expected="$(sha256sum < "$2" | cut -d ' ' -f 1)"
  TASK_NAME="guest-disk-$scenario"
  SERIAL_LOG="$BUILD_DIR/serial.guest_disk.log"
  QEMU_LOG="$BUILD_DIR/qemu.guest_disk.log"
  qemu_runtime_begin || exit 1
  echo none > "$work/booted"
  BOOT_DISK="$disk" BOOT_HASH="$work/booted" \
    REAL_QEMU="$QEMU_RUNTIME_QEMU_PATH" \
    timeout 120 python3 "$SCRIPTS/userland_driver.py" "$scenario" \
    "$work/qemu" "$disk" "$SERIAL_LOG" unused 2>"$QEMU_LOG"
  status=$?
  cat "$QEMU_LOG" >&2
  # The machine booted $disk, not the template that the preflight checked.
  QEMU_RUNTIME_BOOTED_SHA="$(cut -d ' ' -f 1 "$work/booted")"
  OS_IMG="$disk" qemu_runtime_verify "$status" interactive ||
    fail "$scenario failed"
  [ "$QEMU_RUNTIME_BOOTED_SHA" = "$expected" ] ||
    fail "$scenario booted a disk that differs from $2"
  tail -n 1 "$QEMU_RUNTIME_EVIDENCE_LOG" | grep -Fq \
    "\"os_image\":\"$disk\",\"os_image_sha256\":\"$(sha256sum < "$disk" |
      cut -d ' ' -f 1)\",\"booted_image_sha256\":\"$expected\"" ||
    fail "the evidence is not about $disk"
}

files_hash() {
  tail -c "+$((FS_PARTITION_LBA * 512 + 1))" "$disk" | sha256sum
}

echo "=== Testing The Guest Disk ==="
[ -f "$OS_IMG" ] || fail "$OS_IMG not found; run make all first"
qemu_runtime_preflight || exit 1

# Exercise both the previous release's partition and the new upper bounds.
python3 -B "$SCRIPTS/capacity_test.py" prepare "$OS_IMG" "$work" ||
  fail "cannot prepare capacity fixtures"
legacy="$work/legacy.img"
cp "$legacy" "$work/legacy.expected" || fail "cannot copy legacy disk"
# Only replacing the old kernel may change the expected boot image.
printf 'old' | dd of="$legacy" bs=1 seek=$((33 * 512)) conv=notrunc status=none ||
  fail "cannot mark old kernel"
disk="$legacy" launch first-launch "$work/legacy.expected"
disk="$legacy" launch next-launch "$legacy"
legacy_hash="$(sha256sum < "$legacy")"
make upgrade-disk DISK="$legacy" || fail "cannot migrate a legacy disk"
[ "$(stat -c %s "$work/legacy.upgraded.img")" = "$(stat -c %s "$OS_IMG")" ] &&
  [ "$(sha256sum < "$legacy")" = "$legacy_hash" ] ||
  fail "migration changed the source or failed to expand the root"
disk="$work/legacy.upgraded.img" launch upgraded-launch "$work/legacy.upgraded.img"
echo "[PASS] legacy boot, write, reboot and upgrade on a larger copy"

large="$work/large.img"
disk="$large" launch capacity-launch "$large"
python3 -B "$SCRIPTS/capacity_test.py" verify "$OS_IMG" "$work" ||
  fail "the large copy differs on disk"
disk="$large" launch capacity-reboot-launch "$large"

launch first-launch "$OS_IMG"
launch next-launch "$disk"

# Install updated programs on a new disk. The source keeps its old wc.
upgraded="${disk%.img}.upgraded.img"
original="$(sha256sum < "$disk")"
[ "$(python3 tools/simplefs.py cat "$disk" wc --lba "$FS_PARTITION_LBA")" = obsolete ] ||
  fail "the guest did not replace wc"
make upgrade-disk DISK="$disk" || fail "cannot upgrade the disk"
disk="$upgraded" launch upgraded-launch "$upgraded"
[ "$(sha256sum < "$disk")" = "$original" ] || fail "upgrade changed the source disk"
if make upgrade-disk DISK="$disk" >"$work/output" 2>&1; then
  fail "a second upgrade overwrote an existing disk"
fi
echo "[PASS] updated user programs boot on a separate disk"

before="$(files_hash)"
image_time="$(stat -c %y "$OS_IMG")"
make all >/dev/null || fail "make all failed"
[ "$(stat -c %y "$OS_IMG")" = "$image_time" ] ||
  fail "make all rebuilt an image that was up to date"
rm -f "$BUILD_DIR/guest-disk-link.img"
ln "$OS_IMG" "$BUILD_DIR/guest-disk-link.img" || fail "cannot link the image"
make -B all >/dev/null 2>&1 || fail "forced rebuild failed"
[ ! "$OS_IMG" -ef "$BUILD_DIR/guest-disk-link.img" ] ||
  fail "a rebuild writes into files linked to the old image"
rm -f "$BUILD_DIR/guest-disk-link.img"
make guest-disk DISK="$disk" || fail "make guest-disk failed"
[ "$(files_hash)" = "$before" ] || fail "a rebuild changed the guest's files"
cmp -n "$((FS_PARTITION_LBA * 512))" "$OS_IMG" "$disk" ||
  fail "the new kernel was not installed"
echo "[PASS] a rebuild updates the kernel and keeps the files"
launch next-launch "$disk"

[ "$(make --no-print-directory -n clean | grep -v '^test ')" = \
  "rm -rf $BUILD_DIR" ] ||
  fail "make clean does more than delete $BUILD_DIR"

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
  for target in guest-disk reset-disk upgrade-disk; do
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
if make guest-disk DISK="$work/other.img" >"$work/output" 2>&1; then
  fail "a disk with another layout was accepted"
fi
grep -Fq "make reset-disk DISK=$work/other.img" "$work/output" ||
  fail "the advice would reset another disk: $(cat "$work/output")"
[ "$(sha256sum < "$work/other.img")" = "$before" ] ||
  fail "a disk with another layout was modified"
echo "[PASS] a disk with another layout is refused and unchanged"

# A hard link at the old lock path must never truncate a guest disk.
mkdir "$work/build" || fail "cannot create a test build directory"
cp "$OS_IMG" "$work/build/os.img" || fail "cannot copy the build image"
cp "$disk" "$work/.img" || fail "cannot prepare a hidden disk"
ln "$work/.img" "$work/build/guest_disk.lock" || fail "cannot link the disk"
bash "$SCRIPTS/guest_disk.sh" upgrade "$work/build/os.img" "$work/.img" \
  "$FS_PARTITION_LBA" wc || fail "could not upgrade a hidden disk"
[ -s "$work/.upgraded.img" ] && cmp "$disk" "$work/.img" ||
  fail "a link at the old lock path damaged a guest disk"
echo "[PASS] disk operations leave the old lock path untouched"

# Two first launches at once: hold the first one in the middle of its copy.
mkdir "$work/bin"
cat > "$work/bin/cp" <<CP
#!/usr/bin/env bash
"$(command -v cp)" "\$@" || exit 1
touch "$work/paused"
while [ -d "$work" ] && [ ! -e "$work/go" ]; do sleep 0.1; done
CP
chmod +x "$work/bin/cp"
prepare() {
  bash "$SCRIPTS/guest_disk.sh" prepare "$OS_IMG" "$1" "$FS_PARTITION_LBA"
}
PATH="$work/bin:$PATH" prepare "$work/twice.img" >"$work/first" 2>&1 &
first=$!
for _ in {1..100}; do
  [ ! -e "$work/paused" ] || break
  sleep 0.1
done
[ -e "$work/paused" ] || fail "the first launch did not start copying"
prepare "$work/twice.img" >"$work/second" 2>&1 &
second=$!
sleep 1
[ ! -e "$work/twice.img" ] || fail "two launches created one disk at once"
touch "$work/go"
wait "$first" && wait "$second" && grep -q "^Created" "$work/first" &&
  grep -q "^Using" "$work/second" ||
  fail "two launches: $(cat "$work/first" "$work/second")"
echo "[PASS] a second launch waits for the first to create the disk"

# A paused guest holds its disk as a running one does.
"$QEMU_RUNTIME_QEMU_PATH" -L "$QEMU_BIOS_DIR" -S -m 512M -no-reboot \
  -drive file="$work/twice.img",format=raw -nic none -display none \
  -serial none -monitor none 2>"$work/output" &
guest=$!
inode="$(stat -c %i "$work/twice.img")"
for _ in {1..100}; do
  ! grep -q ":$inode " /proc/locks || break
  sleep 0.1
done
grep -q ":$inode " /proc/locks || fail "QEMU did not lock its disk"
for target in guest-disk reset-disk upgrade-disk; do
  if make "$target" DISK="$work/twice.img" >"$work/output" 2>&1; then
    fail "make $target accepted the disk of a running guest"
  fi
  grep -q "still running" "$work/output" || fail "$(cat "$work/output")"
done
[ -e "$work/twice.img" ] || fail "the disk of a running guest was deleted"
kill "$guest"
wait "$guest"
guest=""
make reset-disk DISK="$work/twice.img" >/dev/null ||
  fail "the disk stayed locked after its guest ended"
echo "[PASS] the disk of a running guest is left alone"

# Files with names like our temporary ones belong to somebody else.
echo precious > "$work/precious"
cp "$work/precious" "$work/plain.img.tmp"
ln -s "$work/precious" "$work/linked.img.tmp"
mkdir "$work/folder.img.tmp"
for name in plain linked folder; do
  prepare "$work/$name.img" >/dev/null && cmp "$OS_IMG" "$work/$name.img" ||
    fail "a first launch next to $name.img.tmp failed"
done
cmp "$work/precious" "$work/plain.img.tmp" && [ -L "$work/linked.img.tmp" ] &&
  [ "$(cat "$work/precious")" = precious ] &&
  [ -z "$(ls -A "$work/folder.img.tmp")" ] ||
  fail "a first launch damaged a neighbouring file"
echo "[PASS] a first launch leaves neighbouring files alone"

# A file size limit stands in for a full host disk.
mkdir "$work/full"
if (ulimit -c 0 -f 1000; prepare "$work/full/new.img") >/dev/null 2>&1 ||
   [ -n "$(ls -A "$work/full")" ]; then
  fail "a failed first copy left something behind: $(ls -A "$work/full")"
fi
before="$(files_hash)"
if (ulimit -c 0 -f 50; prepare "$disk") >/dev/null 2>&1; then
  fail "a failed kernel update was not reported"
fi
[ "$(files_hash)" = "$before" ] || fail "a failed update changed the files"
prepare "$disk" >/dev/null &&
  cmp -n "$((FS_PARTITION_LBA * 512))" "$OS_IMG" "$disk" ||
  fail "a failed kernel update was not repaired"
cp "$OS_IMG" "$work/image" && cp "$BUILD_DIR/root.img" "$work/root" ||
  fail "cannot copy the images"
for limit in 1000 8704; do  # stops in root.img, then in os.img
  if (ulimit -c 0 -f "$limit"; make -B all) >/dev/null 2>&1; then
    fail "a build that ran out of space succeeded"
  fi
  make all >/dev/null 2>&1 || fail "cannot build after a failed build"
  cmp "$BUILD_DIR/root.img" "$work/root" && cmp "$OS_IMG" "$work/image" ||
    fail "a half-built image was kept"
done
head -c 100000 /dev/zero > "$work/full/part.img"
if bash "$SCRIPTS/guest_disk.sh" prepare "$work/full/part.img" \
  "$work/part.img" "$FS_PARTITION_LBA" >/dev/null 2>&1 ||
   [ -e "$work/part.img" ]; then
  fail "a disk was made from an incomplete image"
fi
echo "[PASS] a full host disk costs neither files nor a broken image"

echo "not a guest disk" > "$work/photo.img"
if make guest-disk DISK="$work/photo.img" >"$work/output" 2>&1 ||
   ! grep -q "choose another DISK" "$work/output"; then
  fail "a file that is not a guest disk: $(cat "$work/output")"
fi
if make reset-disk DISK="$work/photo.img" >/dev/null 2>&1 ||
   [ ! -e "$work/photo.img" ]; then
  fail "make reset-disk deleted a file that is not a guest disk"
fi
ln -s "$disk" "$work/link.img"
make reset-disk DISK="$work/link.img" >/dev/null ||
  fail "make reset-disk failed"
[ ! -e "$disk" ] || fail "make reset-disk kept the disk"
if make reset-disk DISK="$work" >/dev/null 2>&1 || [ ! -d "$work" ]; then
  fail "make reset-disk accepted something that is not a disk"
fi
echo "[PASS] only make reset-disk deletes the disk"

echo "GUEST_DISK_TEST_OK"
