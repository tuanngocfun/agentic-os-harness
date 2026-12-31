# Agentic OS harness

A small teaching operating system for 32-bit x86, written in C and NASM. It boots
in QEMU into a user-mode shell. It is not production software.

## Features done

The runtime tests boot the system in QEMU. Host tests exercise SimpleFS,
pipes, ATA reads and the user heap under sanitizers. Python tests check
the disk upgrade tool. These
results cover the cases listed below on one emulated machine.

| Feature | Test |
|---|---|
| Two-stage bootloader, protected mode, shell on screen and keyboard | `make test` |
| User-mode system: `/init`, a shell with pipes, redirection, background jobs, and Ctrl-C | `make test-userland` |
| Programs include `ls cat echo wc rm cp hexdump ps kill sleep free uptime id chmod runas` | `make test-userland` |
| Standalone `ps` and `kill` work with all 16 process slots occupied | `make test-userland` |
| Numeric users, primary groups and persistent owner/group/other modes | `make test-simplefs test-userland test-guest-disk` |
| `poll`, `select` and nonblocking transfers on pipes and the console | `make test-ipc test-userland` |
| `cp` keeps an existing target on insufficient space, read errors and rejected writes | `make test-simplefs test-userland` |
| Staged file overwrites and ordered sector reuse under the disk model below | `make test-simplefs test-userland` |
| Flush changed directory entries before success and remount without sector writes | `make test-simplefs test-userland` |
| Catch, mask and ignore signals, interrupt waits and handle Ctrl-C from serial or PS/2 | `make test-userland test-ipc` |
| Start, collect or cancel a positional read of up to one sector | `make test-ata-read test-userland` |
| Reuse heap blocks and return unused pages while a program runs | `make test-user-heap test-userland` |
| Reclaim heap pages, open files and pipes across 64 child exits | `make test-userland` |
| Remove unused code and data from kernel and programs at link time | `make test-link test-userland` |
| Inventory of the guest image and build tools | `make test-foundations` |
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

The OS runs on one CPU. It lacks networking, graphics, swap, full POSIX
signals, authenticated logins, supplementary groups and terminal isolation.
SimpleFS is flat, with up to 32 files in 2 MB.

### What survives a failed write

When a `write` changes an existing byte, SimpleFS stages a complete replacement
in a free contiguous run. It flushes the data before changing the directory
entry and flushes that change before reusing the old sectors. A rejected data
write or data flush leaves the original bytes and file offset intact. `cp`
uses the same ordering and also requires the target to be closed.

Even a one-byte patch can fail for lack of space. Large synchronous writes
can delay other tasks. Appends can extend a file in place. SimpleFS flushes
each changed directory entry before returning success, including length,
creation, mode and deletion changes. Redirected `echo` writes its whole
line in one call.

If a directory write has an uncertain outcome or its flush fails, file
access stops. Reboot and check which version survived. Mount flushes pending
writes, validates the directory and rebuilds the allocation map in memory
without writing any sectors. Existing version 1 disks keep their format.

The power-cut tests start with a durable disk. They model atomic 512-byte
sector writes, ordered updates to each sector and reliable flushes. They
check one operation at a time, including reuse of released sectors. Torn
sectors and multi-call transactions remain outside that guarantee. In
particular, shell `>` truncates a file before the program starts writing.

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
boot code while keeping installed programs and guest files. If you have an
older disk, stop the guest and upgrade it to get the current shell, `echo`,
`wc`, `usertests` and other programs. Repeat after changing `user/`.

```bash
make upgrade-disk                  # disk.img -> disk.upgraded.img
make run-serial DISK=disk.upgraded.img
```

For a custom disk, use `make upgrade-disk DISK=other.img`. The new image
replaces **every name in `USER_PROGRAMS`** with the built version, including
`id`, `chmod` and `runas`. It preserves the contents, owner, group and mode
of all other files. The original stays untouched. The command refuses to overwrite an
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
runas 42:7 sh
id
echo hello > note
chmod 640 note
exit
ls -l
runas 43:7 cat note
runas 43:8 cat note
```

The first `cat` prints `hello`. The second reports a permission error.
`runas UID[:GID] COMMAND` accepts UIDs 0–65535 and one primary group 1–63.
Omit the GID or use 0 for no group. Group 0 never matches and is hidden by
`id` and `ls -l`. Only root can change IDs or shut down the OS. Fork and exec
preserve both IDs. Nonroot processes can signal only the same UID.

New files inherit both IDs with mode 644. Older untagged files and the
supplied programs have UID 0, no group and mode 755. The kernel selects
exactly one octal digit, in order of owner, matching group, then other.
Only the owner and root can remove a file or change its mode. Replacing a
file with `cp` keeps the target's IDs and mode.

Open descriptors keep their rights across an ID change. For example,
`runas 42 echo text > note` opens `note` with the invoking shell's IDs.

### Wait for I/O

The interfaces in `user/lib/ulib.h` support up to 16 descriptors per call.
`poll` checks pipes, console input and regular files. A negative millisecond
timeout waits indefinitely. `select` takes read and write sets and an optional
`timeval`. Its exception set must be empty or null. The kernel samples waiting
tasks every 10 ms. A ready descriptor can change before the next operation.
Use `try_read` or `try_write` to get `SYSCALL_EAGAIN` when a transfer would
block. These calls still access regular files synchronously.

For a regular file, `aio_read_start(fd, offset, count)` starts a positional
read of 1–512 bytes, limited by the next sector boundary and EOF. The file
offset stays put. Do other work, then call `aio_read_result(buf, capacity)`.
Retry on `SYSCALL_EAGAIN`, fix the buffer on `SYSCALL_E2BIG` or
`SYSCALL_EFAULT`, or discard the request with `aio_read_cancel()`.
The kernel holds one result per process. Closing the file preserves it.
Fork leaves it with the parent. Successful exec and exit discard it.

Metadata lookup and writes are synchronous. One ATA transfer can overlap
user code. A timer tick or a result call polls the device. Another command
waits for the transfer to drain. A stuck transfer can take the channel
offline until reset. For sequential reads, `wc FILE` batches four sectors
per call. This was faster in QEMU than starting and collecting each sector.

### Handle a signal

Use `signal(signum, handler)`, `SIG_IGN` or `SIG_DFL` for `SIGINT`,
`SIGTERM` and `SIGCHLD`. With `sigprocmask`, bit `1u << signum` represents
a signal. `sigpending_mask()` reports pending bits. Repeats coalesce.
`SIGKILL` cannot be caught or blocked. CPU faults still terminate the task.

The kernel saves one return context per process. Handlers run one at a
time on the user stack. A caught signal can interrupt a pipe read, sleep,
poll or wait with `SYSCALL_EINTR`. Decide whether to retry in the caller.
Fork copies dispositions and masks and clears pending signals in the child.
Exec resets caught handlers and keeps ignored signals, masks and pending bits.

### Reuse heap memory

`alloc(size)` returns 16-byte aligned storage or `NULL`. `dealloc(ptr)`
accepts `NULL` or a live allocation exactly once. Reused bytes may contain
old data. The allocator splits free blocks, joins adjacent holes and
returns whole unused pages at the top of the heap. Keep it out of signal
handlers and avoid mixing it with manual `brk` changes.

### Run the tests

The tests require QEMU 4.2.1 and check its firmware files.

```bash
export QEMU_BIOS_DIR=/path/to/qemu/share/qemu
make test test-userland     # quick
make test-simplefs test-ipc test-guest-disk  # host and guest regressions
make test-user-heap test-ata-read  # allocator and driver under sanitizers
make test-link test-foundations  # ELF layout, footprint, inventory and ranking
make test-deep              # every feature on its own
make test-static-analysis   # compiler warnings and cppcheck
make test-meta-loop         # known attacks, and claims match the tests
```

GitHub builds a test image on every push and runs the tests offline.

### Design choices and costs

At revision `3dba03c`, six agents rated nine options from 1 to 5. The default weights give risk
reduction 35%, user impact 25%, CPU and runtime 10%, memory and disk 10%,
simplicity 5%, confidence 5% and testability 10%. The first four choices
were ordered overwrites, group permissions, build inventory and unused
section removal. Equal weights change their order but keep the same four.

```bash
python3 -B tools/rank_designs.py
python3 -B tools/rank_designs.py --weights 1 1 1 1 1 1 1
```

The [ballots](harness-engineering/design_votes.json) are estimates at the
recorded base revision. The score averages weighted votes. Rating perplexity
is two raised to the weighted mean entropy in bits across criteria. A value
of 1 means unanimous ratings. Larger values indicate more disagreement.
It does not affect the score.

| Measurement on this revision | Result |
|---|---|
| `make test-link`, same 20 programs linked without and with `--gc-sections` | 107,376 to 68,624 bytes, freeing 78 sectors inside the fixed-size image |
| Kernel boot payload in that comparison | 69,650 bytes in both links due to alignment |
| One primary GID per process | 64 bytes across 16 slots, six previously unused bits per disk entry |
| Signal state and asynchronous read pointer | 108 bytes per process slot, plus 528 bytes and allocator overhead per outstanding read |
| `make test-simplefs`, 32 directory slots | A complete name search reads 4 sectors, down from 32. No directory cache survives the call. |
| `make test-simplefs`, 3,000-byte file | Appending 700 bytes takes 4 sector writes and 2 flushes. Patching 1 or 2,000 bytes takes 7 writes and 2 flushes. |

`make test-userland` reports median and p95 wall time for 100 runs each of
`id`, an append, a replacement copy and `wc usertests`. These include QEMU, serial I/O and
host scheduling. The test checks results and resource recovery without a
timing threshold.

This build keeps the freestanding i686 C toolchain. The linker drops unused
sections before boot. Explicit release costs 16 bytes per block plus alignment,
and a first-fit search can visit every hole. The host test mixes 20,000
operations in a 4 KiB arena. The guest test runs 4,096 reuse cycles and
checks that freeing the tail restores the free frame count. A tracing
collector would require identifying live pointers and budgeting pauses.

### Inspect a build

`make inventory` writes `build/os.cdx.json` in CycloneDX 1.6 format. It checks
the boot components against the disk and records hashes for guest files,
tools on PATH, libgcc and emulator firmware. Local reports mark an edited
checkout with `-dirty`. A local tool list cannot establish how old or
custom-built objects were compiled. To verify the three pinned archives
directly, run `python3 -B tools/build_inventory.py --archives /path/to/archives`
after building.

CI also records installed Debian builder packages in an
`os-inventory-<commit>` artifact. Use the component roles to distinguish
guest contents from build and emulation dependencies when reviewing
advisories. The inventory does not check a CVE database or certify safety.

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
