# Agentic OS harness

A small teaching operating system for 32-bit x86, written in C and NASM. It boots
in QEMU into a user-mode shell. It is not production software.

## Features done

Each feature has a test. All of them boot the system in QEMU, except
`test-simplefs`, which runs the kernel's filesystem code on the host. The tests
prove what they check on one emulated machine, not that no bugs are left.

| Feature | Test |
|---|---|
| Two-stage bootloader, protected mode, shell on screen and keyboard | `make test` |
| User-mode system: `/init`, a shell with pipes, redirection, background jobs, and Ctrl-C | `make test-userland` |
| Programs: `ls cat echo wc rm cp hexdump ps kill sleep free uptime` | `make test-userland` |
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

## Not done

Networking, graphics, more than one CPU, swap, users and file permissions, full
POSIX signals, and `select`/`poll`. The filesystem is flat, holds at most 32
files in 2 MB, and can lose recent writes if power is cut. If a write
fails halfway, some of the 512-byte sectors it was replacing are new and the
rest are still old. A disk that reports an error but stores the data anyway can
make two files share sectors. `poweroff` and `reboot` do not report a failed
final flush; run `sync` first to see one. `cp` deletes its target when it fails
halfway, even if that file existed before.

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

Your files live in `disk.img`, which the first launch creates. Later launches
update the boot code and kernel on it and leave its programs and files alone, so
after changing something in `user/` you need `make reset-disk`. That deletes the
disk **with all your files**; no other `make` command does. Use `DISK=other.img`
for a second disk.

`DISK` must end in `.img`, be a regular file or not exist yet, and lie in an
existing directory outside `build/`, because `make clean` deletes everything in
there. Links are followed first, so a link into `build/` is refused too. A disk
that is read-only or that a running guest is using is refused, and `reset-disk`
deletes only files that look like a disk made by `make run`. The name is taken
literally, `$` included, but make drops spaces in front of it.

The tests require QEMU 4.2.1 and check its firmware files:

```bash
export QEMU_BIOS_DIR=/path/to/qemu/share/qemu
make test test-userland     # quick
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
