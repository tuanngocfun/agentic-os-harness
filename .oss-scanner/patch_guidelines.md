# How we would like patches made

## Size and scope of a fix

Change only what the root cause needs. If the same mistake exists in sibling
functions, fix them in the same patch. No unrelated refactoring.

## Code style

- C (gnu11), freestanding, no libc, four-space indent, 80 columns.
- Comments only where the reason is not obvious from the code.
- `make test-static-analysis` must pass.

## Tests

- Add a check that fails without the fix: `user/usertests.c` for system calls,
  `user/crash.c` for CPU faults, `scripts/userland_driver.py` for the shell and
  programs, `scripts/simplefs_host.c` for failed disk writes,
  `scripts/simplefs_test.py` for disk images, `scripts/guest_disk_test.sh` for
  the disk that `make run` uses.
- `make test test-userland test-simplefs test-guest-disk` must pass.
- Never let ring-3 output reach COM1.

## Branch and commit message

Against `main`. Subject in the form `fix(kernel/simplefs): what changed`.
