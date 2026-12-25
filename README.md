# Agentic OS harness

A small operating system for 32-bit x86, written in C and NASM, that boots in
QEMU into a user-mode shell. The repository also holds the harness that keeps AI
agents working on it honest: every claim needs a runtime test.

It is a teaching system, not production software.

## What it does

- Boots from a disk image through its own two-stage loader.
- Runs each program in ring 3 with its own address space, copy-on-write fork,
  demand-paged heap, and a stack that grows.
- Schedules preemptively. A program that crashes is killed; the system carries on.
- Keeps files on a disk partition across reboots.
- Provides a shell with pipes, redirection, background jobs, and Ctrl-C, plus
  `ls cat echo wc rm cp hexdump ps kill sleep free uptime`.

It has no networking, graphics, multiprocessor support, swap, users, or file
permissions. The filesystem is flat and holds at most 32 files in 2 MB, with no
journal.

## Try it

You need `i686-elf-gcc` 13.2.0, NASM, GNU Make, Python 3, and
`qemu-system-i386`. `.oss-scanner/Dockerfile` builds all of them from source.

```bash
export TOOLCHAIN_PATH=/path/to/cross/bin:/path/to/qemu/bin
make all
make run-serial    # shell in this terminal; the kernel log is build/kernel.log
make run           # shell in a QEMU window
```

Type `help` for the commands and `poweroff` to leave. `make all` creates a new
disk whenever something changed, so files you made in the guest are lost then.

## Tests

The tests require QEMU 4.2.1 and check its firmware files:

```bash
export QEMU_BIOS_DIR=/path/to/qemu/share/qemu
make test             # boots, and the shell answers
make test-userland    # end to end: shell, files, reboot, crashes, damaged disk
make test-deep        # every subsystem on its own
make test-red-team    # replays known attacks
```

## Layout

| Path | Contents |
|---|---|
| `boot/` | Boot sector and stage 2 |
| `kernel/`, `include/` | The kernel |
| `user/` | Programs, and the library they link against in `user/lib/` |
| `tools/simplefs.py` | Makes and inspects filesystem images on the host |
| `scripts/` | Tests |
| `harness-engineering/` | Rules, evidence, and claim status for agents |
| `.oss-scanner/` | Build image and threat model for Anthropic's OSS Scanner |

The kernel log goes to COM1 and the user's console to COM2. User programs can
never write to COM1, so tests can trust what appears there.

See [SECURITY.md](SECURITY.md) to report a vulnerability.
