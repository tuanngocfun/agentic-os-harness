#!/usr/bin/env bash
# Run with a fresh writable disk and the same preflight as other guest tests.
set -eu
BUILD_DIR=build
OS_IMG="$BUILD_DIR/graphics-test.img"
SERIAL_LOG="$BUILD_DIR/serial.graphics.log"
QEMU_LOG="$BUILD_DIR/qemu.graphics.log"
TASK_NAME=graphics
source scripts/qemu_runtime.sh
cp "$BUILD_DIR/os.img" "$OS_IMG"
qemu_runtime_preflight
qemu_runtime_begin
status=0
timeout 90 python3 -B scripts/graphics_test.py "$QEMU_RUNTIME_QEMU_PATH" \
    "$OS_IMG" "$SERIAL_LOG" 2>"$QEMU_LOG" || status=$?
cat "$QEMU_LOG" >&2
qemu_runtime_verify "$status" interactive
