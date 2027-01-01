# Threat model

## What this project does

A teaching operating system for 32-bit x86. It boots from a disk image in QEMU
and runs ring-3 programs from a small filesystem. Two guests can exchange
IPv4 UDP datagrams over an optional private Ethernet link. The project
focuses on the boundary between user programs and the kernel.

## Where untrusted input enters

1. System calls (`int 0x80`) from any ring-3 program: `kernel/syscall.c`,
   `kernel/uaccess.c`. All registers, pointers, and lengths are hostile.
2. CPU state at kernel entry: `kernel/isr.asm`, `kernel/idt.c`. Segment
   registers, flags, and the user stack pointer are hostile.
3. ELF files passed to exec: `kernel/elf.c`.
4. The filesystem on disk: `kernel/simplefs.c`, `kernel/partition.c`. Treat every
   on-disk field as hostile, as if someone handed the user a disk image.
5. Bytes from the PS/2 keyboard and COM2: `kernel/keyboard.c`,
   `kernel/console.c`.
6. Ethernet frames from the other guest enter through `kernel/ne2000.c`
   and `kernel/net.c`. The peer is untrusted. There is no authentication
   or encryption on the private link.

## What must hold

- A ring-3 program cannot read or write kernel memory, or the memory of a
  process it does not share pages with.
- A ring-3 program cannot run code in ring 0, halt or reset the machine except
  through the reboot call, or cause a kernel panic.
- A ring-3 program cannot write to COM1. Tests treat COM1 as kernel evidence.
- Only the foreground display owner can submit pixels. Background jobs
  cannot read console input or take over a foreground job.
- A damaged disk image cannot corrupt kernel memory or cause a panic.
- Memory, processes, descriptors, and disk sectors are returned when a process
  ends or an operation fails.

## Out of scope

- Login authentication and separate sessions. The initial shell has UID 0.
  Open, exec and copy check numeric UIDs, primary and supplementary groups,
  and file modes. Inherited file descriptors retain their rights after an
  ID change.
- Code built only with an `ENABLE_*_SELFTEST` define, and test scripts.
- Physical attacks, malicious hardware, side channels, SMP, bugs in QEMU.
- Torn sectors, devices that ignore flushes and multi-operation transactions.

## How we rate severity

- Critical: ring-3 code gains ring-0 execution or writes chosen kernel memory.
- High: any other kernel memory corruption reachable from ring 3 or a disk
  image; disclosure of kernel memory or of another process's memory.
- Medium: one unprivileged program panics or permanently hangs the machine.
- Low: resource leaks that need many repetitions, and forged COM1 output.
- Not a vulnerability: a program using up memory, CPU, processes, or disk space
  that is available again once it is killed.

## How to exercise it

- `make all`, then `make test-userland` for the end-to-end run. All tests work
  offline in the image built from `.oss-scanner/Dockerfile`.
- `scripts/userland_driver.py` drives the shell over COM2. To run a proof of
  concept, add `user/<name>.c`, list it in `USER_PROGRAMS` in the `Makefile`, and
  type its name in the shell.
- `user/crash.c` and `user/usertests.c` show direct system calls and faults.
- `tools/simplefs.py` creates and checks filesystem images on the host.
- `make test-red-team` replays earlier attacks. Known limits are listed under
  `scope_limits` in `harness-engineering/harness_profile.yaml`.
