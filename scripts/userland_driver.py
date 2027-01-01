#!/usr/bin/env python3
"""Drive the user-mode system over COM2 while COM1 records kernel evidence.

Usage: userland_driver.py SCENARIO QEMU IMAGE KERNEL_LOG MONITOR_SOCKET
"""

import os
import re
import select
import signal
import socket
import statistics
import subprocess
import sys
import time

PROMPT = b"\n> "
# A new shell, up to its first prompt.
BANNER = b"for commands.\r\n> "
MAX_PROCESSES = 16


class Failure(Exception):
    pass


class Machine:
    def __init__(self, command, kernel_log, monitor_path, *, pass_fds=()):
        self.kernel_log = kernel_log
        self.process = subprocess.Popen(
            command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0,
            start_new_session=True, pass_fds=pass_fds)
        self.monitor_path = monitor_path
        self.monitor = None
        self.unread = b""

    def read_until(self, wanted, timeout):
        """Return the output up to `wanted`; the rest stays for the next call."""
        data = self.unread
        end = time.monotonic() + timeout
        while wanted not in data:
            left = end - time.monotonic()
            if left <= 0:
                raise Failure(f"timed out waiting for {wanted!r}; got "
                              f"{data[-600:].decode(errors='replace')!r}")
            if select.select([self.process.stdout], [], [], left)[0]:
                chunk = self.process.stdout.read(4096)
                if not chunk:
                    raise Failure("QEMU closed the console early: "
                                  f"{data[-600:].decode(errors='replace')!r}")
                data += chunk
        end_of_match = data.index(wanted) + len(wanted)
        self.unread = data[end_of_match:]
        data = data[:end_of_match]
        return data.decode(errors="replace").replace("\r", "")

    def send(self, data):
        self.process.stdin.write(data)

    def run(self, command, timeout=20):
        """Run one command and return its output without echo and prompt."""
        self.send(command.encode() + b"\r")
        text = self.read_until(PROMPT, timeout)
        head, _, body = text.partition("\n")
        if head != command:
            raise Failure(f"sent {command!r} but the console echoed {head!r}")
        return body[: -len("> ")]

    def press(self, *keys):
        if self.monitor is None:
            self.monitor = socket.socket(socket.AF_UNIX)
            self.monitor.settimeout(5)
            self.monitor.connect(self.monitor_path)
        for key in keys:
            self.monitor.sendall(f"sendkey {key} 1\n".encode())
            time.sleep(0.05)

    def kernel_text(self):
        with open(self.kernel_log, encoding="utf-8", errors="replace") as log:
            return log.read().replace("\r", "")

    def wait_marker(self, marker, timeout=15):
        end = time.monotonic() + timeout
        while marker not in self.kernel_text().splitlines():
            if time.monotonic() > end or self.process.poll() is not None:
                raise Failure(f"COM1 never showed {marker}: "
                              f"{self.kernel_text()[-400:]!r}")
            time.sleep(0.05)

    def wait_exit(self, timeout=15):
        try:
            return self.process.wait(timeout)
        except subprocess.TimeoutExpired as error:
            raise Failure("the machine did not power off") from error

    def close(self):
        """End the whole group: `make run-serial` has QEMU as a child."""
        try:
            os.killpg(self.process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        self.process.wait()


def qemu_command(qemu, image, kernel_log, monitor_path):
    return [qemu, "-L", os.environ["QEMU_BIOS_DIR"],
            "-drive", f"file={image},format=raw", "-m", "512M",
            "-serial", f"file:{kernel_log}", "-serial", "stdio",
            "-monitor", f"unix:{monitor_path},server,nowait",
            "-nic", "none", "-display", "none", "-no-reboot"]


def make_command(qemu, image, kernel_log, _):
    """The launch the README tells users to type."""
    return ["make", "--no-print-directory", "run-serial", f"QEMU={qemu}",
            f"DISK={image}", f"KERNEL_LOG={kernel_log}"]


def expect(name, condition, detail=""):
    if not condition:
        raise Failure(f"{name}: {detail!r}")
    print(f"[PASS] {name}", flush=True)


def expect_equal(name, actual, wanted):
    expect(name, actual == wanted, f"got {actual!r}, wanted {wanted!r}")


def free_values(machine):
    text = machine.run("free")
    return [int(value) for value in re.findall(r"(\d+) KB free", text)]


def boot(machine):
    text = machine.read_until(BANNER, 20)
    expect("user shell starts", "Shell ready." in text, text)


def power_off(machine):
    machine.send(b"poweroff\r")
    expect_equal("poweroff ends QEMU cleanly", machine.wait_exit(), 0)


def scenario_main(machine):
    boot(machine)
    machine.wait_marker("SHELL_READY")
    log = machine.kernel_text()
    for marker in ("ROOT_DISK_OK", "USERLAND_START", "SHELL_READY"):
        expect(f"COM1 has {marker}", marker in log.splitlines(), log)

    expect("help", "Available commands:" in machine.run("help"))
    listing = machine.run("ls")
    expect("ls shows programs", " sh\n" in listing and " init\n" in listing,
           listing)
    expect_equal("echo", machine.run("echo hello world"), "hello world\n")
    expect_equal("UDP without a NIC", machine.run("udp"), "udp: device unavailable\n")
    expect("unknown command is reported",
           "no-such-program" in machine.run("no-such-program"))

    machine.run("echo one > notes.txt")
    machine.run("echo two >> notes.txt")
    expect_equal("redirection", machine.run("cat notes.txt"), "one\ntwo\n")
    expect_equal("input redirection", machine.run("cat < notes.txt"),
                 "one\ntwo\n")
    expect_equal("pipe", machine.run("cat notes.txt | wc"), "2 2 8\n")
    expect_equal("three-stage pipe",
                 machine.run("cat notes.txt | cat | wc"), "2 2 8\n")
    machine.run("echo stale > kept.txt")
    expect_equal("cp replaces an existing file",
                 machine.run("cp notes.txt kept.txt"), "")
    expect_equal("copy has exactly the new data", machine.run("cat kept.txt"),
                 "one\ntwo\n")
    expect("cp refuses its own source",
           "same file" in machine.run("cp kept.txt /kept.txt"))
    machine.run("rm notes.txt")
    listing = machine.run("ls")
    expect("cp and rm", "kept.txt" in listing and "notes.txt" not in listing,
           listing)

    machine.send(b"echo mistakex\x7f\r")
    text = machine.read_until(PROMPT, 10)
    expect("backspace edits the line", "\nmistake\n" in text, text)

    before = free_values(machine)
    machine.run("sleep 60000 &")
    listing = machine.run("ps")
    match = re.search(r"^\s*(\d+) .* sleep$", listing, re.M)
    expect("background job is listed", match, listing)
    machine.run(f"kill {match.group(1)}")
    machine.run("echo reap")
    listing = machine.run("ps")
    expect("killed job is gone", " sleep\n" not in listing, listing)

    machine.send(b"sleep 60000\r")
    machine.read_until(b"\n", 5)
    time.sleep(0.5)
    machine.send(b"\x03")
    machine.read_until(PROMPT, 5)
    expect_equal("Ctrl-C stops the foreground job only",
                 machine.run("echo alive"), "alive\n")

    expect_equal("built-in command in a pipe",
                 machine.run("help | wc").split()[0], "7")
    machine.run("version > version.txt")
    expect("built-in command redirected",
           "OS v" in machine.run("cat version.txt"))
    machine.run("rm version.txt")

    for sender in ("kill -USR1", "/kill -12", "kill -SIGALRM"):
        job = machine.run("sleep 60000 &")
        match = re.fullmatch(r"\[(\d+)\]\n", job)
        expect("start a signal target", match, job)
        pid = match.group(1)
        expect_equal("unsupported signal leaves the job alive",
                     machine.run(f"kill -SEGV {pid}"), "usage: kill [-SIGNAL] PID...\n")
        expect_equal(f"{sender} ends a sleeping job", machine.run(f"{sender} {pid}"),
                     f"[{pid}] done\n")

    check_shell_restart(machine)
    check_terminal_handover(machine)
    check_shell_input(machine)
    check_failed_launches(machine)
    check_failed_copy(machine)
    expected = usertests_counts()
    expect_equal("wc across file buffers", machine.run("wc usertests"), expected)
    expect_equal("wc on synchronous pipe", machine.run("cat usertests | wc"), expected)
    expect("wc refuses files it would ignore",
           "usage" in machine.run("wc kept.txt readme.txt"))

    machine.send(b"usertests poll-console\r")
    machine.read_until(b"waiting for line\r\n", 10)
    machine.send(b"line\r")
    text = machine.read_until(b"waiting for EOF\r\n", 10)
    expect("poll wakes for input without consuming it",
           "ok   poll console line\n" in text, text)
    machine.send(b"\x04")
    text = machine.read_until(PROMPT, 10)
    expect("poll reports terminal EOF once",
           "ok   poll console EOF\n" in text, text)

    machine.send(b"usertests signal-console\r")
    machine.read_until(b"waiting for interrupt\r\n", 10)
    machine.send(b"\x03")
    text = machine.read_until(PROMPT, 10)
    expect("foreground program handles Ctrl-C", "ok   caught Ctrl-C\n" in text, text)

    machine.send(b"usertests signal-console\r")
    machine.read_until(b"waiting for interrupt\r\n", 10)
    machine.press("ctrl-c")
    text = machine.read_until(PROMPT, 10)
    expect("PS/2 Ctrl-C reaches the handler", "ok   caught Ctrl-C\n" in text, text)

    text = machine.run("usertests", 90)
    expect("usertests", "usertests: all passed" in text and "FAIL" not in text,
           "\n".join(line for line in text.splitlines()
                     if not line.startswith("ok ")))

    for test in ("async private across fork and cleared by exec",
                 "async snapshot survives replacement and close",
                 "small writes are all or nothing", "select counts ready bits",
                 "hangup cannot appear as a timeout on an infinite wait",
                 "poll wakes for the second descriptor before the deadline",
                 "dropped uid and same-user signal", "group range",
                 "all supplementary groups round trip", "bounded group query",
                 "bad groups leave credentials unchanged",
                 "only root can replace or clear groups",
                 "root clears supplementary groups",
                 "background read is refused",
                 "background key poll is refused",
                 "background poll reports a terminal error",
                 "background output and clear are refused",
                 "background child cannot join foreground or take ownership",
                 "only a controller launches a foreground job",
                 "blocked reader loses access on group change",
                 "masked signals coalesce",
                 "user signals block and coalesce independently",
                 "user signal delivery respects UID",
                 "alarm range replace and cancel",
                 "masked alarm stays pending while canceled parent stays quiet",
                 "alarm interrupts a blocked poll once",
                 "fork clears alarm and exec preserves it with default action",
                 "interrupted wait poll and sleep preserve child status",
                 "masked child stays blocked and caught signal interrupts read",
                 "exec resets caught signals and retains mask pending and ignore",
                 "handler return restores masks and delivers deferred signal once",
                 "kill bypasses mask and child handler preserves wait status",
                 "4096 heap cycles reuse a pinned gap",
                 "fork isolates heap metadata and data", "heap trim releases pages",
                 "64 exits release heap frames and descriptors",
                 "copies release space"):
        expect(test, f"ok   {test}" in text.splitlines(), "missing guest result")

    for mode, signal_number in CRASHES:  # RT-USER-001
        text = machine.run(f"crash {mode}")
        expect(f"crash {mode} stays in one process",
               f"(signal {signal_number})" in text, text)

    # RT-USER-002: the keyboard interrupt must not trust the segment registers of the
    # program it interrupts, so type while such a program is running.
    machine.send(b"crash segments\r")
    machine.press("a", "b", "backspace", "backspace")
    machine.read_until(PROMPT, 15)
    machine.send(b"\x03")
    machine.read_until(b"> ", 5)

    machine.press("e", "c", "h", "o", "spc", "shift-k", "ret")
    text = machine.read_until(PROMPT, 10)
    expect("PS/2 keyboard reaches the shell", "\nK\n" in text, text)

    expect_equal("no memory or disk leak", free_values(machine), before)

    check_permissions(machine)
    check_groups(machine)
    machine.run("echo KERNEL_PANIC")
    machine.run("echo FORGED_MARKER")
    log = machine.kernel_text()
    expect("programs cannot write to COM1", "FORGED" not in log, log[-400:])
    expect("no kernel panic", "PANIC" not in log, log[-400:])
    power_off(machine)


def restart_shell(machine, how, keys):
    machine.send(keys)
    machine.read_until(BANNER, 10)
    expect_equal(f"new shell works after {how}",
                 machine.run("echo still here | cat"), "still here\n")


def check_shell_restart(machine):
    for _ in range(2):
        restart_shell(machine, "exit", b"exit\r")
        restart_shell(machine, "Ctrl-D", b"\x04")
    machine.run("sleep 60000 &")
    restart_shell(machine, "exit with a job left behind", b"exit\r")
    match = re.search(r"^\s*(\d+) .* sleep$", machine.run("ps"), re.M)
    expect("the job kept running", match)
    machine.run(f"kill {match.group(1)}")

    # The shell dies while its foreground job is reading from the terminal. The
    # job must not stay behind and take the new shell's input.
    shell = re.search(r"^\s*(\d+) .* sh$", machine.run("ps"), re.M).group(1)
    restart_shell(machine, "being killed", f"cat | kill {shell}\r".encode())
    listing = machine.run("ps")
    expect("its foreground job is gone", " cat\n" not in listing, listing)
    machine.send(b"\x03")
    machine.read_until(PROMPT, 5)
    expect_equal("Ctrl-C at the prompt keeps the new shell",
                 machine.run("echo alive"), "alive\n")

    # A foreground subshell can ignore Ctrl-C. It must still be removed
    # when its terminal owner dies and init has to start a new shell.
    owner = re.search(r"^\s*(\d+) .* sh$", machine.run("ps"), re.M).group(1)
    machine.send(b"usertests ignore-int-shell\r")
    machine.read_until(BANNER, 10)
    listing = machine.run("ps")
    expect("foreground subshell active", listing.count(" sh\n") == 2, listing)
    restart_shell(machine, "terminal owner loss", f"kill {owner}\r".encode())
    listing = machine.run("ps")
    expect("no ignored foreground job left", listing.count(" sh\n") == 1, listing)

    # A background writer can log to a file during the restart. Input
    # queued for its old shell must never run under the new owner.
    owner = re.search(r"^\s*(\d+) .* sh$", machine.run("ps"), re.M).group(1)
    machine.run("usertests orphan-console > tty.log &")
    deadline = time.monotonic() + 4
    while machine.run("cat tty.log") != "watching\n":
        if time.monotonic() > deadline:
            raise Failure("background file output never arrived")
        time.sleep(0.02)
    restart_shell(machine, "ownerless terminal",
                  f"kill {owner}\recho stale >> tty.log\r".encode())
    expect_equal("orphan cannot claim terminal and queued input is discarded",
                 machine.run("cat tty.log"), "watching\ndetached\n")
    machine.run("rm tty.log")


def read_foreground_pair(machine, completions):
    """Require both the terminal echo and cat's reply under one deadline."""
    deadline = time.monotonic() + 10
    for source in ("terminal", "cat"):
        while True:
            line = machine.read_until(b"\r\n", deadline - time.monotonic())
            if line == "line\n":
                break
            # The shell can reap a child between reading the command and
            # starting cat. Only the jobs launched by this test may report.
            if line not in completions:
                raise Failure(f"expected line from {source}, got {line!r}")
            completions.remove(line)


def check_terminal_handover(machine):
    """Exercise repeated foreground handover under competing CPU load."""
    completions = set()
    for _ in range(3):
        output = machine.run("crash segments &")
        job = re.search(r"^\[([1-9][0-9]*)\]$", output, re.M)
        if not job:
            raise Failure(f"missing background job ID in {output!r}")
        completions.add(f"[{job.group(1)}] done\n")
    for _ in range(20):
        machine.send(b"cat\r")
        machine.read_until(b"cat\r\n", 10)
        machine.send(b"line\r")
        read_foreground_pair(machine, completions)
        machine.send(b"\x04")
        machine.read_until(b"> ", 10)
    print("[PASS] 20 foreground readers got their input under load",
          flush=True)
    end = time.monotonic() + 60
    while " crash\n" in machine.run("ps"):
        if time.monotonic() > end:
            raise Failure("background jobs did not finish")
        time.sleep(0.2)


def check_shell_input(machine):
    # Ctrl-D hands over the line so far. Ctrl-C must still cancel all of it.
    # The space makes the name complete whatever is added to the line.
    machine.run("echo precious > victim")
    machine.send(b"rm victim ")
    machine.read_until(b"rm victim ", 5)
    machine.send(b"\x04")
    time.sleep(0.2)
    machine.send(b"\x03")
    machine.read_until(PROMPT, 5)
    expect_equal("Ctrl-C after Ctrl-D cancels the command",
                 machine.run("cat victim"), "precious\n")
    machine.run("rm victim")

    command = "echo " + "x" * 250
    machine.send(command.encode() + b"\r")
    text = machine.read_until(PROMPT, 10)
    machine.send(b"echo next\r")
    text += machine.read_until(b"\nnext\r\n> ", 10)
    expect("the longest line is read whole",
           text.endswith("x\n> echo next\nnext\n> "), text[-60:])

    machine.run("echo echo one > script.txt")
    machine.run("echo wc >> script.txt")
    machine.run("echo for wc >> script.txt")
    for command in ("sh < script.txt", "cat script.txt | sh"):
        machine.send(command.encode() + b"\r")
        text = machine.read_until(b"> 1 2 7\r\n> \r\n> ", 10)
        expect(f"{command!r} runs line by line", "> one\n" in text, text)
    machine.run("rm script.txt")

    # A second shell does not own the terminal, but its jobs can still use it.
    machine.send(b"sh\r")
    machine.read_until(BANNER, 10)
    machine.send(b"cat\r")
    machine.read_until(b"cat\r\n", 5)
    machine.send(b"line\r")
    machine.read_until(b"line\r\nline\r\n", 5)
    machine.send(b"\x04")
    machine.read_until(b"> ", 5)
    machine.send(b"sleep 60000\r")
    machine.read_until(b"\n", 5)
    time.sleep(0.5)
    machine.send(b"\x03")
    machine.read_until(PROMPT, 5)
    listing = machine.run("ps")
    expect("Ctrl-C ends a second shell with its job",
           " sleep\n" not in listing and listing.count(" sh\n") == 1, listing)


def processes(machine):
    """Every process but the ps that lists them: (pid, name)."""
    found = re.findall(r"^\s*(\d+) .* (\S+)$", machine.run("ps"), re.M)
    return [(pid, name) for pid, name in found if name != "ps"]


def end_sleepers(machine):
    pids = [pid for pid, name in processes(machine) if name == "sleep"]
    for i in range(0, len(pids), 10):
        machine.run("kill " + " ".join(pids[i:i + 10]))
    machine.run("echo reap")


def check_failed_launches(machine):
    """A job that cannot start must cost the shell nothing."""
    clean = "3 descriptors, 6 pipes\n"
    expect_equal("nothing leaked so far", machine.run("leaks"), clean)

    # One pipe is now enough for a two-stage foreground job. A third
    # stage still requires another pipe, so verify partial launch cleanup.
    machine.run("sleep 60000 | sleep 60000 | sleep 60000 | sleep 60000 | "
                "sleep 60000 | sleep 60000 &")
    machine.run("sleep 60000 | sleep 60000 | sleep 60000 &")
    expect_equal("pipeline uses the last free pipe", machine.run("echo x | cat"), "x\n")
    for _ in range(10):
        text = machine.run("echo x | cat | cat")
        if text != "sh: pipe: too many open files\n":
            raise Failure(f"launch without pipes: {text!r}")
        expect_equal("a launch without pipes leaks nothing",
                     machine.run("leaks"), "3 descriptors, 1 pipes\n")
    machine.run("sleep 60000 | sleep 60000 &")
    expect_equal("commands still start when every pipe is taken",
                 machine.run("leaks"), "3 descriptors, 0 pipes\n")
    end_sleepers(machine)
    expect_equal("all pipes are back", machine.run("leaks"), clean)
    expect_equal("a later pipeline works", machine.run("echo x | cat | wc"),
                 "1 1 2\n")

    # Leave one free process slot: the second stage cannot start, and the
    # first would sleep on.
    for _ in range(MAX_PROCESSES - 1 - len(processes(machine))):
        machine.run("sleep 60000 &")
    before = processes(machine)
    for command in ("sleep 60000 | cat", "cat | cat", "sleep 60000 | cat &"):
        text = machine.run(command)
        expect_equal(f"{command!r} ends when it cannot fork", text,
                     "sh: fork: out of memory\n")
        expect_equal("no stage is left behind", processes(machine), before)
    job = machine.run("sleep 60000 &")
    match = re.fullmatch(r"\[(\d+)\]\n", job)
    expect("the last process slot is occupied", match, job)
    pid = match.group(1)
    for _ in range(10):
        text = machine.run("echo x | cat")
        if text != "sh: fork: out of memory\n":
            raise Failure(f"launch without a process slot: {text!r}")
    # A real long-lived job holds the last slot. Neither inspection nor
    # recovery can rely on forking a helper or on a job timing out.
    listing = processes(machine)
    expect("ps identifies the last job at capacity",
           len(listing) == MAX_PROCESSES and (pid, "sleep") in listing, listing)
    init = next(p for p, name in listing if name == "init")
    expect_equal("kill requires a target even after -9", machine.run("kill -9"),
                 "usage: kill [-SIGNAL] PID...\n")
    expect_equal("kill checks targets at capacity",
                 machine.run(f"kill xyz 4294967296 0 {init}"),
                 "kill: xyz: invalid argument\n"
                 "kill: 4294967296: invalid argument\n"
                 "kill: 0: no such process\n"
                 f"kill: {init}: not permitted\n")
    expect_equal("failed kills leave all jobs alone", processes(machine),
                 listing)
    expect_equal("kill frees the last slot despite another invalid target",
                 machine.run(f"kill -9 nope {pid}"),
                 f"kill: nope: invalid argument\n[{pid}] done\n")
    expect_equal("only the selected job is gone", processes(machine), before)
    job = machine.run("sleep 1 &")
    match = re.fullmatch(r"\[(\d+)\]\n", job)
    expect("fill the last slot with a short job", match, job)
    time.sleep(2)
    expect_equal("the first command reuses a slot freed while at the prompt",
                 machine.run("echo recovered"), f"[{match.group(1)}] done\nrecovered\n")
    expect_equal("a launch without a process slot leaks nothing",
                 machine.run("leaks"), clean)
    end_sleepers(machine)
    expect_equal("a reader gets the terminal afterwards",
                 machine.run("echo x | cat"), "x\n")
    for command in ("ps | cat", "/ps"):
        listing = machine.run(command)
        expect(f"{command!r} still runs the ps program",
               " ps\n" in listing and " sh\n" in listing, listing)
    for command in ("kill -9 | cat", "/kill -9"):
        expect_equal(f"{command!r} still runs the kill program",
                     machine.run(command), "usage: kill [-SIGNAL] PID...\n")


def check_failed_copy(machine):
    # Make a file just over half the remaining disk. The size of usertests
    # changes whenever new system calls and their regression tests are added.
    expect_equal("build the first copy fixture",
                 machine.run("cat" + " usertests" * 14 + " > part.tmp", 60), "")
    size = int(machine.run("wc part.tmp").split()[-1])
    expect_equal("cat concatenates all 14 input files", size,
                 14 * os.path.getsize("build/user/usertests"))
    repeats = (free_values(machine)[1] * 1024 + 512) // (2 * size) + 1
    # Fit every command within the exec argument limit on larger disks.
    redirect = " > big.tmp"
    while repeats:
        chunk = min(repeats, 14)
        expect_equal("build the large copy fixture",
                     machine.run("cat" + " part.tmp" * chunk + redirect, 90), "")
        redirect = " >> big.tmp"
        repeats -= chunk
    before = free_values(machine)
    text = machine.run("cp big.tmp copy.tmp", 60)
    expect("cp reports a full disk", "no space left" in text, text)
    expect("cp leaves no partial copy", "copy.tmp" not in machine.run("ls"))
    expect_equal("cp gives the space back", free_values(machine), before)
    text = machine.run("cp big.tmp kept.txt", 60)
    expect("cp reports a refused overwrite", "no space left" in text, text)
    expect_equal("cp preserves an existing target on a full disk",
                 machine.run("cat kept.txt"), "one\ntwo\n")
    expect_equal("a refused overwrite leaks no space", free_values(machine),
                 before)
    machine.run("rm part.tmp big.tmp")


def check_permissions(machine):
    expect_equal("shell starts as root", machine.run("id"), "uid=0\n")
    expect_equal("largest numeric uid", machine.run("runas 65535 /id"),
                 "uid=65535\n")
    for command in ("runas -1 id", "runas 65536 id", "runas 42", "ls -x",
                    "chmod 0789 kept.txt", "chmod 1644 kept.txt", "chmod '' x"):
        text = machine.run(command)
        expect(f"{command!r} rejects invalid arguments",
               text.startswith("usage:"), text)

    # Open the redirected file inside the unprivileged shell, so it is that
    # shell's child which creates the file and chooses its owner.
    machine.send(b"runas 42 sh\r")
    machine.read_until(BANNER, 10)
    expect_equal("uid survives fork and exec", machine.run("id"), "uid=42\n")
    expect_equal("cannot regain root", machine.run("runas 0 id"),
                 "runas: 0: not permitted\n")
    for command in ("reboot", "poweroff"):
        expect_equal(f"uid 42 cannot {command}", machine.run(command),
                     f"sh: {command}: not permitted\n")
    expect_equal("create a guest file", machine.run("echo owner > private"), "")
    expect_equal("copy a program", machine.run("cp id myid"), "")
    expect_equal("return to original shell", machine.run("exit"), "")
    expect_equal("runas leaves caller unchanged", machine.run("id"), "uid=0\n")

    listing = machine.run("ls -l")
    for name, uid, mode in (("sh", 0, "755"), ("private", 42, "644"),
                            ("myid", 42, "644")):
        expect(f"ls -l shows {name} owner and mode",
               re.search(rf"^ *{uid} +{mode} +\d+ +{name}$", listing, re.M),
               listing)
    expect_equal("copy cannot execute by default", machine.run("runas 42 myid"),
                 "runas: myid: not permitted\n")
    expect_equal("owner grants execute", machine.run("runas 42 chmod 700 myid"),
                 "")
    expect_equal("owner can execute copy", machine.run("runas 42 myid"),
                 "uid=42\n")
    expect_equal("other uid cannot execute copy", machine.run("runas 43 myid"),
                 "runas: myid: not permitted\n")
    expect_equal("owner can remove copy", machine.run("runas 42 rm myid"), "")
    expect_equal("owner can set private mode",
                 machine.run("runas 42 chmod 0640 private"), "")
    for command in ("cat private", "chmod 777 private", "rm private",
                    "cp private denied", "cp kept.txt private"):
        text = machine.run(f"runas 43 {command}")
        expect(f"other uid cannot {command}", text.endswith(": not permitted\n"),
               text)
    expect("denied copy did not create a target", " denied\n" not in
           machine.run("ls"))
    expect_equal("root can read the original file", machine.run("cat private"),
                 "owner\n")

    job = machine.run("sleep 60000 &")
    match = re.fullmatch(r"\[(\d+)\]\n", job)
    expect("start a root process", match, job)
    pid = match.group(1)
    expect_equal("other uid cannot signal it", machine.run(f"runas 42 kill {pid}"),
                 f"kill: {pid}: not permitted\n")
    expect_equal("root process was still alive", machine.run(f"kill {pid}"),
                 f"[{pid}] done\n")


def check_groups(machine):
    for spec in ("42:", ":1", "42:1:2", "42:-1", "42:64", "42:4294967296",
                 "42,1", "42:1,", "42:1,,2", "42:1,0", "42:1,-1", "42:1,64",
                 "42:1,4294967296", "42:1,1", "42:1,2,02"):
        text = machine.run(f"runas {spec} id")
        expect(f"runas rejects {spec}", text.startswith("usage:"), text)
    expect_equal("maximum uid and group",
                 machine.run("runas 65535:63 id"), "uid=65535 gid=63\n")
    expect_equal("explicit group zero selects no group",
                 machine.run("runas 42:0 id"), "uid=42\n")
    expect_equal("plain runas clears the invoking root group",
                 machine.run("runas 0:63 runas 42 id"), "uid=42\n")

    all_groups = ",".join(map(str, range(1, 64)))
    expect_equal("runas and id accept every supplementary group",
                 machine.run(f"runas 42:0,{all_groups} id"), f"uid=42 groups={all_groups}\n")
    expect_equal("root drops inherited supplementary groups",
                 machine.run("runas 0:2,63,1 runas 42 id"), "uid=42\n")
    expect_equal("root replaces inherited supplementary groups",
                 machine.run("runas 0:2,63,1 runas 42:0,7 id"), "uid=42 groups=7\n")

    machine.send(b"runas 42:63 sh\r")
    machine.read_until(BANNER, 10)
    expect_equal("group survives fork and exec", machine.run("id"),
                 "uid=42 gid=63\n")
    for spec in ("42:1", "42:0", "42", "0:63"):
        expect_equal(f"unprivileged runas cannot switch to {spec}",
                     machine.run(f"runas {spec} id"),
                     f"runas: {spec}: not permitted\n")
    expect_equal("create grouped data", machine.run("echo team > shared"), "")
    expect_equal("grant group read and write", machine.run("chmod 660 shared"), "")
    expect_equal("copy inherits group", machine.run("cp id groupid"), "")
    expect_equal("grant only group execute", machine.run("chmod 010 groupid"), "")
    expect_equal("owner rights take precedence over group",
                 machine.run("groupid"), "sh: groupid: not permitted\n")
    expect_equal("leave owner shell", machine.run("exit"), "")

    expect_equal("group member runs the copy", machine.run("runas 43:63 groupid"),
                 "uid=43 gid=63\n")
    expect_equal("another group cannot execute it",
                 machine.run("runas 43:1 groupid"),
                 "runas: groupid: not permitted\n")
    expect_equal("group member reads", machine.run("runas 43:63 cat shared"),
                 "team\n")
    for spec, command in (("43:63", "chmod 777 shared"), ("43:63", "rm shared"),
                          ("43:1", "cp shared denied"), ("43", "cp kept.txt shared")):
        text = machine.run(f"runas {spec} {command}")
        expect(f"{spec} cannot {command}", text.endswith(": not permitted\n"), text)
    expect("denied group read creates no file", " denied\n" not in
           machine.run("ls"))
    expect_equal("denied group write preserves the destination",
                 machine.run("cat shared"), "team\n")
    expect_equal("supplementary member executes",
                 machine.run("runas 43:2,63,1 groupid"), "uid=43 gid=2 groups=1,63\n")
    expect_equal("owner cannot borrow supplementary execute permission",
                 machine.run("runas 42:2,63 groupid"), "runas: groupid: not permitted\n")
    expect_equal("unrelated supplementary groups cannot read",
                 machine.run("runas 43:2,31,32 cat shared"), "cat: shared: not permitted\n")

    machine.send(b"runas 43:2,63,1 sh\r")
    machine.read_until(BANNER, 10)
    expect_equal("supplementary groups survive fork and exec", machine.run("id"),
                 "uid=43 gid=2 groups=1,63\n")
    expect_equal("supplementary member opens for writing",
                 machine.run("echo more >> shared"), "")
    expect_equal("supplementary member copies", machine.run("cp shared mine"), "")
    expect_equal("supplementary member reads", machine.run("cat mine"), "team\nmore\n")
    listing = machine.run("ls -l")
    expect("new file uses primary group",
           re.search(r"^ *43:2 +644 +10 +mine$", listing, re.M), listing)
    expect_equal("owner removes the copy", machine.run("rm mine"), "")
    for command in ("chmod 777 shared", "rm shared"):
        text = machine.run(command)
        expect(f"supplementary membership cannot authorize {command}",
               text.endswith(": not permitted\n"), text)
    expect_equal("supplementary member replaces data", machine.run("cp kept.txt shared"), "")
    expect_equal("leave supplementary shell", machine.run("exit"), "")
    expect_equal("replacement reaches the file", machine.run("cat shared"), "one\ntwo\n")
    expect_equal("group member replaces data",
                 machine.run("runas 43:63 cp kept.txt shared"), "")
    expect_equal("root keeps its original credentials", machine.run("id"), "uid=0\n")
    expect_equal("remove temporary program", machine.run("rm groupid"), "")


def usertests_counts():
    # Count a multi-sector ELF independently, using wc's three separators.
    with open("build/user/usertests", "rb") as program:
        data = program.read()
    words = len(re.findall(rb"[^ \t\n]+", data))
    return f"{data.count(bytes([10]))} {words} {len(data)}\n"


def scenario_repeated_commands(machine):
    """Measure full serial command round trips. Time is diagnostic only."""
    boot(machine)
    machine.wait_marker("SHELL_READY")
    initial = free_values(machine)
    expect("free reports both memory and disk", len(initial) == 2, initial)
    expect_equal("create a copy to replace", machine.run("cp readme.txt dest"), "")
    for command, result in (("id", "uid=0\n"), ("echo bench >> log", ""),
                            ("cp readme.txt dest", ""),
                            ("wc usertests", usertests_counts())):
        expect_equal("warm up " + command, machine.run(command), result)
        samples = []
        for _ in range(100):
            start = time.monotonic_ns()
            output = machine.run(command)
            samples.append((time.monotonic_ns() - start) / 1e6)
            if output != result:
                raise Failure(f"{command!r} returned {output!r}, expected {result!r}")
        print(f"[TIME] {command} (100 runs) median {statistics.median(samples):.2f} ms, "
              f"p95 {sorted(samples)[94]:.2f} ms")
    expect_equal("all appends reached the file", machine.run("cat log"), "bench\n" * 101)
    with open("user/root/readme.txt", encoding="utf-8") as source:
        expect_equal("final copy is complete", machine.run("cat dest"), source.read())
    for name in ("log", "dest"):
        expect_equal("remove " + name, machine.run("rm " + name), "")
    expect_equal("repeated commands return memory and disk", free_values(machine), initial)
    power_off(machine)


def scenario_second_boot(machine):
    boot(machine)
    expect_equal("file survives a reboot", machine.run("cat kept.txt"),
                 "one\ntwo\n")
    listing = machine.run("ls -l")
    expect("uid and mode survive reboot",
           re.search(r"^ *42 +640 +6 +private$", listing, re.M), listing)
    expect_equal("owner can read after reboot", machine.run("runas 42 cat private"),
                 "owner\n")
    expect_equal("other uid still cannot read after reboot",
                 machine.run("runas 43 cat private"), "cat: private: not permitted\n")
    expect("group and owner survive replacement and reboot",
           re.search(r"^ *42:63 +660 +8 +shared$", listing, re.M), listing)
    expect_equal("group member still reads after reboot",
                 machine.run("runas 43:63 cat shared"), "one\ntwo\n")
    expect_equal("supplementary member still reads after reboot",
                 machine.run("runas 43:2,63 cat shared"), "one\ntwo\n")
    expect_equal("ungrouped user still refused after reboot",
                 machine.run("runas 43 cat shared"), "cat: shared: not permitted\n")
    machine.run("echo from the guest > guest.txt")
    power_off(machine)


def scenario_write_error(machine):
    """The last directory entries and the end of /sh cannot be written."""
    boot(machine)
    before = free_values(machine)
    readme = machine.run("cat readme.txt")
    for command in ("echo x > new.txt", "echo x > readme.txt",
                    "rm readme.txt", "echo x >> sh",
                    "cp sh readme.txt", "cp sh new.txt"):
        text = machine.run(command)
        expect(f"{command!r} reports the error", "input/output error" in text,
               text)
    expect_equal("the file is unchanged", machine.run("cat readme.txt"),
                 readme)
    expect("the failed file does not exist",
           "new.txt" not in machine.run("ls"))
    expect_equal("no space was lost", free_values(machine), before)
    power_off(machine)


def scenario_overwrite_error(machine):
    """The disk rejects the data flush of the first patch to a copy."""
    boot(machine)
    expect_equal("prepare overwrite fixture", machine.run("cp readme.txt ut.patch"), "")
    before = free_values(machine)
    expect_equal("failed write and retry through a single open descriptor",
                 machine.run("usertests overwrite-error"),
                 "ok   read original\n"
                 "ok   failed overwrite keeps offset\n"
                 "ok   failed overwrite keeps contents\n"
                 "ok   overwrite retry succeeds\n")
    expect_equal("no space was lost", free_values(machine), before)
    power_off(machine)


def scenario_append_error(machine):
    """The directory sector was written, but its flush failed."""
    boot(machine)
    expect_equal("create a durable copy", machine.run("cp readme.txt durable"), "")
    expect_equal("failed append publication reaches the writer",
                 machine.run("echo whole line >> durable"), "write error: input/output error\n")
    expect_equal("retry flush on the same disk", machine.run("sync"), "")
    expect_equal("sync alone cannot restore the allocation map",
                 machine.run("cat durable"), "sh: cat: input/output error\n")
    machine.send(b"reboot\r")
    expect_equal("reboot after uncertain append", machine.wait_exit(), 0)
    machine.wait_marker("SYSTEM_RESTART")


def scenario_append_recovery(machine):
    boot(machine)
    machine.wait_marker("ROOT_DISK_OK")
    with open("user/root/readme.txt", encoding="utf-8") as source:
        expected = source.read() + "whole line\n"
    expect_equal("remount recovers the flushed append", machine.run("cat durable"), expected)
    expect_equal("append after remount", machine.run("echo next >> durable"), "")
    expect_equal("remount allows further changes", machine.run("cat durable"), expected + "next\n")
    power_off(machine)


def scenario_read_error(machine):
    """From the first sync on, readme.txt and the last entries are unreadable."""
    boot(machine)
    expect_equal("prepare read fault fixture", machine.run("echo old > copy.txt"), "")
    expect_equal("trigger read faults after sync", machine.run("sync"), "")
    expect_equal("async read propagates a disk error",
                 machine.run("usertests aio-error"),
                 "ok   async data error reaches caller\n")
    for command in ("ls", "cat readme.txt", "wc readme.txt",
                    "hexdump readme.txt", "cp readme.txt copy.txt"):
        text = machine.run(command)
        expect(f"{command!r} reports the error", "input/output error" in text,
               text)
    expect_equal("cp keeps the target when it cannot read the source",
                 machine.run("cat copy.txt"), "old\n")
    power_off(machine)


def scenario_flush_error(machine, command):
    """A failed final flush must return to the same shell and allow retry."""
    boot(machine)
    expect_equal("write before flush", machine.run("echo retry > dirty"), "")
    expect_equal("dirty the device with an unpublished append",
                 machine.run("echo >> dirty"), "write error: input/output error\n")
    expect_equal(f"{command} reports a failed flush", machine.run(command),
                 f"sh: {command}: input/output error\n")
    log = machine.kernel_text().splitlines()
    expect("no shutdown after failed flush",
           "SYSTEM_POWEROFF" not in log and "SYSTEM_RESTART" not in log)
    expect_equal("disk still usable after failed flush",
                 machine.run("cat dirty"), "retry\n")
    machine.send(command.encode() + b"\r")
    # -no-reboot makes both kinds of shutdown exit QEMU.
    expect_equal(f"{command} succeeds on retry", machine.wait_exit(), 0)
    machine.wait_marker("SYSTEM_RESTART" if command == "reboot"
                        else "SYSTEM_POWEROFF")


def scenario_capacity_launch(machine):
    boot(machine)
    machine.wait_marker("ROOT_DISK_OK")
    expect("8 MiB root is persistent", "of 8192 KB (persistent)" in machine.run("free"))
    expect_equal("copy over 2 MiB into slot 128",
                 machine.run("cp source.dat final.dat", 60), "")
    expect_equal("slot 129 is refused",
                 machine.run("cp readme.txt overflow"),
                 "cp: readme.txt to overflow: no space left\n")
    power_off(machine)


def scenario_capacity_reboot_launch(machine):
    boot(machine)
    machine.wait_marker("ROOT_DISK_OK")
    listing = machine.run("ls").splitlines()
    expect("128 slots survive a reboot", len(listing) == 128 and
           listing[-1].split() == ["2420004", "final.dat"], listing[-3:])
    expect_equal("read every byte of the last file after reboot",
                 machine.run("wc final.dat", 60), "220000 440001 2420004\n")
    expect_equal("free the last slot", machine.run("rm final.dat"), "")
    expect_equal("reuse the slot", machine.run("echo reused > again"), "")
    expect_equal("read the reused slot", machine.run("cat again"), "reused\n")
    power_off(machine)


def scenario_first_launch(machine):
    boot(machine)
    machine.run("echo keep me > mine.txt")
    expect_equal("create a grouped file for upgrade",
                 machine.run("runas 42:1 cp mine.txt team"), "")
    expect_equal("restrict upgrade file to owner and group",
                 machine.run("runas 42:1 chmod 640 team"), "")
    # Simulate an outdated program on a disk containing user files.
    machine.run("echo obsolete > wc")
    power_off(machine)


def scenario_next_launch(machine):
    boot(machine)
    expect_equal("the guest's file is still there",
                 machine.run("cat mine.txt"), "keep me\n")
    power_off(machine)


def scenario_upgraded_launch(machine):
    boot(machine)
    expect_equal("upgrade keeps group read access",
                 machine.run("runas 43:1 cat team"), "keep me\n")
    expect_equal("upgrade keeps supplementary access",
                 machine.run("runas 43:63,1 cat team"), "keep me\n")
    expect_equal("upgrade keeps other groups out",
                 machine.run("runas 43:2 cat team"), "cat: team: not permitted\n")
    expect_equal("upgrade installs wc", machine.run("wc mine.txt"), "1 2 8\n")
    expect_equal("upgrade keeps guest content", machine.run("cat mine.txt"),
                 "keep me\n")
    power_off(machine)


def scenario_damaged(machine):
    machine.wait_marker("SHELL_READY")
    log = machine.kernel_text().splitlines()
    for marker in ("ROOT_DISK_DAMAGED", "ROOT_RAMDISK",
                   "USERLAND_UNAVAILABLE"):
        expect(f"COM1 has {marker}", marker in log, log)
    machine.press("r", "e", "b", "o", "o", "t", "ret")
    expect_equal("rescue shell restarts after disk fallback", machine.wait_exit(), 0)
    machine.wait_marker("SYSTEM_RESTART")


CRASHES = [
    ("divide", 8), ("opcode", 4), ("privileged", 11), ("port", 11),
    ("breakpoint", 5), ("step", 5), ("fpu", 8), ("kernel-read", 11),
    ("kernel-write", 11), ("code-write", 11), ("null", 11), ("stack", 11),
    ("segments", 4),
]

SCENARIOS = {
    "main": scenario_main,
    "repeated-commands": scenario_repeated_commands,
    "second-boot": scenario_second_boot,
    "damaged": scenario_damaged,
    "write-error": scenario_write_error,
    "read-error": scenario_read_error,
    "overwrite-error": scenario_overwrite_error,
    "append-error": scenario_append_error,
    "append-recovery": scenario_append_recovery,
    "flush-reboot": lambda guest: scenario_flush_error(guest, "reboot"),
    "flush-poweroff": lambda guest: scenario_flush_error(guest, "poweroff"),
    "capacity-launch": scenario_capacity_launch,
    "capacity-reboot-launch": scenario_capacity_reboot_launch,
    "first-launch": scenario_first_launch,
    "next-launch": scenario_next_launch,
    "upgraded-launch": scenario_upgraded_launch,
}


def end_by_signal(number, _):
    """Exit through close(). `timeout` may signal twice; do not disturb that."""
    signal.signal(number, signal.SIG_IGN)
    sys.exit(1)


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, end_by_signal)
    launch = make_command if sys.argv[1].endswith("-launch") else qemu_command
    guest = Machine(launch(*sys.argv[2:6]), *sys.argv[4:6])
    try:
        SCENARIOS[sys.argv[1]](guest)
    except Failure as error:
        print(f"[FAIL] {sys.argv[1]}: {error}", file=sys.stderr)
        sys.exit(1)
    finally:
        guest.close()
