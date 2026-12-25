#!/usr/bin/env bash
# Test kernel/simplefs.c on the host: which images it accepts compared with
# tools/simplefs.py, and what is left after every possible failed write.
set -euo pipefail

HOST_CC="${HOST_CC:-gcc}"
SCRIPTS="$(dirname "$0")"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

echo "=== Testing SimpleFS On The Host ==="
"$HOST_CC" -std=gnu11 -g -Wall -Wextra -Werror -Iinclude \
  -fsanitize=address,undefined -fno-sanitize-recover=all \
  "$SCRIPTS/simplefs_host.c" kernel/simplefs.c -o "$work/simplefs_host"
PYTHONDONTWRITEBYTECODE=1 python3 "$SCRIPTS/simplefs_test.py" \
  "$work/simplefs_host" "$work"
"$work/simplefs_host" faults "$work/good.img"
echo "SIMPLEFS_HOST_TEST_OK"
