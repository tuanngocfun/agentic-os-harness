# Agentic OS harness

A small teaching operating system for 32-bit x86, written in C and NASM. It boots
in QEMU into a user-mode shell. It is not production software.

## Features done

The runtime tests boot the system in QEMU. Host tests exercise SimpleFS and
pipe code under sanitizers and check the disk upgrade tool with Python. These
results cover the cases listed below on one emulated machine.

| Feature | Test |
|---|---|
| Two-stage bootloader, protected mode, shell on screen and keyboard | `make test` |
| User-mode system: `/init`, a shell with pipes, redirection, background jobs, and Ctrl-C | `make test-userland` |
| Programs include `ls cat echo wc rm cp hexdump ps kill sleep free uptime id chmod runas` | `make test-userland` |
| Standalone `ps` and `kill` work with all 16 process slots occupied | `make test-userland` |
| Numeric user IDs and persistent owner and other file permissions | `make test-simplefs test-userland` |
| `poll`, `select` and nonblocking transfers on pipes and the console | `make test-ipc test-userland` |
| `cp` keeps an existing target on insufficient space, read errors and rejected writes | `make test-simplefs test-userland` |
| A failed final flush cancels shutdown or reboot and allows retry | `make test-userland` |
| Update programs on a copy of an existing guest disk | `make test-guest-disk` |
| Files on disk that survive a clean reboot; a damaged disk is left untouched | `make test-userland` |
| Your disk survives `make run`, rebuilds, and `make clean` | `make test-guest-disk` |
| A disk write that fails without storing anything is reported and damages no other file | `make test-simplefs`, `test-userland` |
| A crashing program is killed and the system carries on | `make test-userland` |
| Stack that grows on demand, up to 64 KiB | `make test-userland` |
| System calls, with bad numbers and pointers refused | `make test-syscall`, `test-syscall-negative`, `test-syscall-file` |
| Kernel exception reports | `make test-exception` and its `-div0`, `-gpf`, `-pagefault` variants |
| Timer, preemptive scheduling, priorities | `make test-timer`, `test-timer-preemption`, `test-scheduler`, `test-scheduler-safety` |
| Paging and a separate address space per process | `make test-paging`, `test-address-space`, `test-usermode` |
| Copy-on-write fork, demand-paged heap, stack guard | `make test-vm` |
| Memory detection, frame allocator, kernel heap | `make test-memory`, `test-e820-frame`, `test-allocator` |
| fork, exec with arguments, wait, exit, per-process files | `make test-process-lifecycle`, `test-exec-args`, `test-process-fd`, `test-process-syscall` |
| waitpid, basic signals, blocking pipes | `make test-ipc` |
| ELF loader, ramdisk, SimpleFS filesystem | `make test-elf-loader`, `test-ramdisk`, `test-vfs` |
| Rescue shell inside the kernel, used when user mode cannot start | `make test-shell-io` |
| 22 known attacks and faults blocked | `make test-red-team`, `test-red-team-tooling`, `test-userland` |

## Limits

Networking, graphics, multiple CPUs, swap, full POSIX signal handling, logins
and groups are still missing. SimpleFS is flat, with up to 32 files in 2 MB.
A power cut can lose data. Ordinary writes that fail partway through can leave
a mix of old and new sectors.

`cp` needs a closed destination and enough contiguous free space to hold the
entire new file alongside the old one. It switches the directory entry only
after copying the data. If a failed directory write may have changed the
sector, SimpleFS stops serving files until remount. Reboot and check the disk
in that case. A device that stored the change despite reporting failure may
show the new file after reboot.

## Try it

You need Linux with GNU coreutils and util-linux, `i686-elf-gcc` 13.2.0, NASM,
GNU Make, Python 3, and `qemu-system-i386`. `.oss-scanner/Dockerfile` installs or builds all of them.

```bash
export TOOLCHAIN_PATH=/path/to/cross/bin:/path/to/qemu/bin
make all
make run-serial    # shell in this terminal; the kernel log is build/kernel.log
make run           # shell in a QEMU window
```

Type `help` for the commands and `poweroff` to leave.

### Update a guest disk

The first launch creates `disk.img`. Later launches refresh the kernel and
boot code while keeping installed programs and guest files. After changing
`user/`, stop the guest and install the new programs on a separate disk.

```bash
make upgrade-disk                  # disk.img -> disk.upgraded.img
make run-serial DISK=disk.upgraded.img
```

For a custom disk, use `make upgrade-disk DISK=other.img`. The new image
replaces **every name in `USER_PROGRAMS`** with the built version, including
`id`, `chmod` and `runas`. It preserves the contents, owner and mode of all
other files. The original stays untouched. The command refuses to overwrite an
existing output or publish an image that cannot fit the files. Only use
`make reset-disk` if you want to **delete the entire selected guest disk**.

`DISK` must end in `.img`, be a regular file or not exist yet, and lie in an
existing directory outside `build/`, because `make clean` deletes everything in
there. Links are followed first, so a link into `build/` is refused too. A disk
that is read-only or that a running guest is using is refused, and `reset-disk`
deletes only files that look like a disk made by `make run`. The name is taken
literally, `$` included, but make drops spaces in front of it.

### Try file permissions

The initial shell runs as UID 0, which can access every file. Try these
commands in the guest. Entering the second shell before using redirection
makes that shell create the file as UID 42.

```text
runas 42 sh
id
echo hello > note
chmod 600 note
exit
ls -l
runas 43 cat note
runas 42 cat note
```

UID 43 should see a permission error and UID 42 should see `hello`. UIDs
range from 0 to 65535. Only UID 0 can change identity or shut down the OS.
A nonzero UID can signal only processes of the same UID. A process keeps its
UID across fork and exec. The original shell keeps its own UID.

New files default to mode 644. Older untagged files and the supplied programs
use UID 0 and mode 755. `chmod` stores three octal digits. The first and last
control owner and other access. The middle digit is stored for display.
Only the owner and UID 0 can remove a file or change its mode. Replacing a file
with `cp` retains the target's ownership and mode.

These checks teach file access. They provide no login or terminal isolation.
Open descriptors retain their rights across a UID change. For example,
`runas 42 echo text > note` opens `note` as the invoking shell's UID.

### Wait for I/O

The interfaces in `user/lib/ulib.h` support up to 16 descriptors per call.
`poll` checks pipes, console input and regular files. A negative millisecond
timeout waits indefinitely. `select` takes read and write sets and an optional
`timeval`. Its exception set must be empty or null. The kernel samples waiting
tasks every 10 ms. A ready descriptor can change before the next operation.
Use `try_read` or `try_write` to get `SYSCALL_EAGAIN` when a transfer would
block. Regular files use synchronous disk I/O.

### Run the tests

The tests require QEMU 4.2.1 and check its firmware files:

```bash
export QEMU_BIOS_DIR=/path/to/qemu/share/qemu
make test test-userland     # quick
make test-simplefs test-ipc test-guest-disk  # host and guest regressions
make test-deep              # every feature on its own
make test-static-analysis   # compiler warnings and cppcheck
make test-meta-loop         # known attacks, and claims match the tests
```

Every push runs all of these on GitHub, without a network.

## Layout

| Path | Contents |
|---|---|
| `boot/` | Boot sector and stage 2 |
| `kernel/`, `include/` | The kernel |
| `user/` | Programs, and the library they link against in `user/lib/` |
| `tools/simplefs.py` | Makes and inspects filesystem images on the host |
| `scripts/` | Tests |
| `harness-engineering/` | Claim status (`harness_profile.yaml`) and the scripts that check it |
| `.oss-scanner/` | Build image and settings for Anthropic's OSS Scanner |

On disk, the kernel starts at sector 33 and the filesystem at sector 2048. The
kernel log goes to COM1 and the user's console to COM2.

## Rules for changes

- Say a feature works only when a runtime test proves it, and update
  `harness_profile.yaml` with it.
- User programs must never be able to write to COM1. Tests trust what is there.
- Build with `i686-elf-gcc`, not the host `gcc`. There is no libc in the kernel.
- Run QEMU as a normal user, and never give it host disks or devices.
- Work on a branch and stage files by name. Do not commit build output, force-push,
  or delete files without the owner's agreement.

## Security

Email tuanngocfun@gmail.com with the commit, steps to reproduce, and the COM1
output, rather than opening a public issue. Only `main` is maintained. What
counts as a vulnerability is defined in `.oss-scanner/threat_model.md`.
