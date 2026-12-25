#!/usr/bin/env python3
"""Drive the user-mode system over COM2 while COM1 records kernel evidence.

Usage: userland_driver.py SCENARIO QEMU IMAGE KERNEL_LOG MONITOR_SOCKET
"""

import re
import select
import socket
import subprocess
import sys
import time

PROMPT = b"\n> "


class Failure(Exception):
    pass


class Machine:
    def __init__(self, qemu, image, kernel_log, monitor_path):
        self.kernel_log = kernel_log
        self.process = subprocess.Popen(
            [qemu, "-L", QEMU_BIOS_DIR,
             "-drive", f"file={image},format=raw", "-m", "512M",
             "-serial", f"file:{kernel_log}", "-serial", "stdio",
             "-monitor", f"unix:{monitor_path},server,nowait",
             "-nic", "none", "-display", "none", "-no-reboot"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
        self.monitor_path = monitor_path
        self.monitor = None

    def read_until(self, wanted, timeout):
        data = b""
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
        if self.process.poll() is None:
            self.process.kill()
            self.process.wait()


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
    text = machine.read_until(b"> ", 20)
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
    machine.run("cp notes.txt kept.txt")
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

    text = machine.run("usertests", 90)
    expect("usertests", "usertests: all passed" in text and "FAIL" not in text,
           "\n".join(line for line in text.splitlines()
                     if not line.startswith("ok ")))

    for mode, signal in CRASHES:
        text = machine.run(f"crash {mode}")
        expect(f"crash {mode} stays in one process",
               f"(signal {signal})" in text, text)

    # The keyboard interrupt must not trust the segment registers of the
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

    machine.run("echo KERNEL_PANIC")
    machine.run("echo FORGED_MARKER")
    log = machine.kernel_text()
    expect("programs cannot write to COM1", "FORGED" not in log, log[-400:])
    expect("no kernel panic", "PANIC" not in log, log[-400:])
    power_off(machine)


def scenario_second_boot(machine):
    boot(machine)
    expect_equal("file survives a reboot", machine.run("cat kept.txt"),
                 "one\ntwo\n")
    machine.run("echo from the guest > guest.txt")
    power_off(machine)


def scenario_damaged(machine):
    machine.wait_marker("SHELL_READY")
    log = machine.kernel_text().splitlines()
    for marker in ("ROOT_DISK_DAMAGED", "ROOT_RAMDISK",
                   "USERLAND_UNAVAILABLE"):
        expect(f"COM1 has {marker}", marker in log, log)
    machine.press("a")
    machine.monitor.sendall(b"quit\n")
    expect_equal("QEMU ends cleanly", machine.wait_exit(), 0)


CRASHES = [
    ("divide", 8), ("opcode", 4), ("privileged", 11), ("port", 11),
    ("breakpoint", 5), ("step", 5), ("fpu", 8), ("kernel-read", 11),
    ("kernel-write", 11), ("code-write", 11), ("null", 11), ("stack", 11),
    ("segments", 4),
]

SCENARIOS = {
    "main": scenario_main,
    "second-boot": scenario_second_boot,
    "damaged": scenario_damaged,
}

if __name__ == "__main__":
    import os

    QEMU_BIOS_DIR = os.environ["QEMU_BIOS_DIR"]
    guest = Machine(*sys.argv[2:6])
    try:
        SCENARIOS[sys.argv[1]](guest)
    except Failure as error:
        print(f"[FAIL] {sys.argv[1]}: {error}", file=sys.stderr)
        sys.exit(1)
    finally:
        guest.close()
