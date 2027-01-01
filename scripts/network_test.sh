#!/usr/bin/env bash
set -eu
source scripts/qemu_runtime.sh
BUILD_DIR=build
work="$(mktemp -d build/lan.XXXXXX)"
OS_IMG=build/os.img
qemu_runtime_preflight

# Separate copies, logs and hashes. Both VMs start from the same image.
select_guest() {
  TASK_NAME="network-node$1"
  OS_IMG="$work/node$1.img"
  SERIAL_LOG="$work/node$1.log"
  QEMU_LOG="$work/node$1.stderr"
}

for i in 1 2; do
  select_guest "$i"
  cp build/os.img "$OS_IMG"
  qemu_runtime_begin
  ids[$i]="$QEMU_RUNTIME_RUN_ID-$i"
  starts[$i]="$QEMU_RUNTIME_STARTED_AT"
  epochs[$i]="$QEMU_RUNTIME_STARTED_EPOCH"
  hashes[$i]="$QEMU_RUNTIME_BOOTED_SHA"
done

timeout 100 python3 -B scripts/guest_pair.py "$QEMU_RUNTIME_QEMU_PATH" "$work"
for i in 1 2; do
  select_guest "$i"
  QEMU_RUNTIME_RUN_ID="${ids[$i]}"
  QEMU_RUNTIME_STARTED_AT="${starts[$i]}"
  QEMU_RUNTIME_STARTED_EPOCH="${epochs[$i]}"
  QEMU_RUNTIME_BOOTED_SHA="${hashes[$i]}"
  QEMU_RUNTIME_RECORDED=0
  qemu_runtime_require_exact_marker SHELL_READY
  qemu_runtime_verify "$(cat "$work/node$i.status")" interactive
done
echo NETWORK_TEST_OK
