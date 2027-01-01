"""Two private disk copies and one unnamed Unix socket pair as an Ethernet link."""
import os
import select
import shutil
import signal
import socket
import struct
import sys
import tempfile
from pathlib import Path

from userland_driver import (Machine, PROMPT, boot, end_by_signal, expect, expect_equal,
                             power_off, qemu_command)


def launch(qemu, directory, node, wire, capture):
    disk = directory / f"node{node}.img"
    log = str(directory / f"node{node}.log")
    mon = str(directory / f"node{node}.mon")
    cmd = qemu_command(qemu, disk, log, mon)
    start = cmd.index("-nic")
    cmd[start:start + 2] = [
        "-netdev", f"socket,id=lan,fd={wire.fileno()}",
        "-device", f"ne2k_isa,netdev=lan,iobase=0x300,mac=52:54:00:23:45:{node:02x}"]
    if capture:
        cmd.extend(["-object", f"filter-dump,id=trace,netdev=lan,file={directory}/node{node}.pcap"])
    return Machine(cmd, log, mon, pass_fds=(wire.fileno(),))


def display(node, data):
    # Prefix output and quote control bytes on the host terminal.
    text = "".join(chr(c) if 32 <= c <= 126 else f"\\x{c:02x}" for c in data)
    print(f"[{node}] {text}", flush=True)


def interactive(a, b):
    print("Private link. Prefix commands with 1 or 2. Ctrl-D closes both guests.")
    print("For example, enter '2 udp echo 7000', then '1 echo hello | udp ask 2 7000'.", flush=True)
    sources = {guest.process.stdout: str(i) for i, guest in enumerate((a, b), 1)}
    pending = {stream: b"" for stream in sources}
    while sources:
        ready = select.select([sys.stdin, *sources], [], [])[0]
        for source in ready:
            if source is sys.stdin:
                line = sys.stdin.buffer.raw.readline()
                if not line:
                    return
                if line[:2] not in (b"1 ", b"2 "):
                    print("Use 1 COMMAND or 2 COMMAND.", flush=True)
                    continue
                guest = a if line.startswith(b"1 ") else b
                if guest.process.stdout in sources:
                    guest.send(line[2:].rstrip(b"\n") + b"\r")
            else:
                data = os.read(source.fileno(), 4096)
                if not data:
                    print(f"Guest {sources.pop(source)} stopped.", flush=True)
                    continue
                # The two consoles can become ready between any two bytes.
                # Keep unfinished lines private to the guest that wrote them.
                pending[source] += data
                while b"\n" in pending[source]:
                    line, pending[source] = pending[source].split(b"\n", 1)
                    display(sources[source], line.rstrip(b"\r"))
                if pending[source].endswith(b"> "):
                    if len(pending[source]) > 2:
                        display(sources[source], pending[source][:-2])
                    pending[source] = b""
                elif len(pending[source]) >= 4096:
                    display(sources[source], pending[source])
                    pending[source] = b""


def valid_checksum(data):
    data += bytes(len(data) % 2)
    total = sum(word for word, in struct.iter_unpack("!H", data))
    while total > 65535:
        total = (total & 65535) + (total >> 16)
    return total == 65535


def frames(path):
    with path.open("rb") as stream:
        head = stream.read(24)
        order = "<" if head[:4] == bytes.fromhex("d4c3b2a1") else ">"
        if struct.unpack(order + "I", head[20:])[0] != 1:
            raise ValueError("expected Ethernet")
        while record := stream.read(16):
            _, _, size, full = struct.unpack(order + "4I", record)
            frame = stream.read(size)
            if size != full or size != len(frame) or size < 60:
                raise ValueError("short Ethernet capture")
            yield frame


def verify_wire(path):
    """Derive expected bytes independently of the guest stack and shell."""
    received = []
    arp = set()
    for frame in frames(path):
        if frame[12:14] == b"\x08\x06":
            arp.add((frame[11], frame[21], frame[31], frame[41]))
            continue
        if frame[12:14] != b"\x08\x00":
            continue
        ip = frame[14:34]
        length = int.from_bytes(ip[2:4], "big")
        udp = frame[34:14 + length]
        source, dest, size, check = struct.unpack("!4H", udp[:8])
        src, dst = ip[15], ip[19]
        if (ip[0] != 0x45 or ip[9] != 17 or not valid_checksum(ip)
                or ip[12:15] != b"\x0aM\x00" or ip[16:19] != b"\x0aM\x00"
                or frame[:6] != bytes.fromhex("5254002345") + bytes([dst])
                or frame[6:12] != bytes.fromhex("5254002345") + bytes([src])
                or size != length - 20 or len(udp) != size or not check
                or not valid_checksum(ip[12:] + b"\x00\x11" + udp[4:6] + udp)):
            raise ValueError("wrong Ethernet address, IP header, UDP length or checksum")
        if source in (6100, 6200) or dest in (6100, 6200):
            received.append((src, source, dst, dest, udp[8:]))
    expect("ARP request and reply on the wire",
           (1, 1, 1, 2) in arp and (2, 2, 2, 1) in arp, arp)
    expected = []
    for i, size in enumerate([0, 1, 17, 221, 509, 510, 511, 512] * 6):
        data = bytes((i * 37 + j) & 255 for j in range(size))
        expected.extend([(1, 6200, 2, 6100, data), (2, 6100, 1, 6200, data)])
    expect(f"{path.name} contains all 96 UDP datagrams with exact endpoints and bytes",
           received == expected, len(received))


def exercise(a, b):
    expect_equal("first guest IP", a.run("udp"), "10.77.0.1\n")
    expect_equal("second guest IP", b.run("udp"), "10.77.0.2\n")
    expect_equal("endpoint ownership and lifecycle", a.run("usertests udp-life"),
                 "UDP lifetime verified\n")
    b.send(b"usertests udp-server\r")
    b.read_until(b"UDP ready\r\n", 5)
    expect_equal("client receives every binary reply",
                 a.run("usertests udp-client"), "48 datagrams verified\n")
    expect_equal("server receives every binary request",
                 b.read_until(PROMPT, 10), "48 datagrams verified\n> ")
    word = os.urandom(16).hex()
    b.send(b"udp echo 7300\r")
    b.read_until(b"listening on 7300\r\n", 5)
    expect_equal("pipe through the peer", a.run(f"echo {word} | udp ask 2 7300"), word + "\n")
    expect_equal("echo service finished", b.read_until(b"> ", 5), "> ")
    a.send(b"udp recv 7400 > inbox\r")
    a.read_until(b"listening on 7400\r\n", 5)
    expect_equal("send from the second shell", b.run(f"echo {word} | udp send 1 7400"), "")
    expect_equal("receiver finished", a.read_until(b"> ", 5), "> ")
    expect_equal("first shell reads redirected bytes", a.run("cat inbox"), word + "\n")
    expect_equal("oversize input is refused without sending",
                 a.run("cat usertests | udp send 2 7400"), "udp: message exceeds 512 bytes\n")
    expect_equal("missing neighbor times out", a.run("udp send 3 7400 undelivered"),
                 "udp: timeout\n")
    for guest in (a, b):
        power_off(guest)


def pair(qemu, directory, test):
    guests = []
    try:
        first, second = socket.socketpair()
        with first, second:
            for node, end in enumerate((first, second), 1):
                guests.append(launch(qemu, directory, node, end, test))
        for guest in guests:
            boot(guest)
            guest.wait_marker("SHELL_READY")
            guest.wait_marker("ROOT_DISK_OK")
        if test:
            exercise(*guests)
            for node, guest in enumerate(guests, 1):
                (directory / f"node{node}.status").write_text(str(guest.process.returncode))
                verify_wire(directory / f"node{node}.pcap")
        else:
            interactive(*guests)
    finally:
        for guest in guests:
            if guest.process.poll() is None:
                guest.close()


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, end_by_signal)
    if len(sys.argv) == 3:
        pair(sys.argv[1], Path(sys.argv[2]), True)
    else:
        with tempfile.TemporaryDirectory() as tmp:
            for number in (1, 2):
                shutil.copyfile("build/os.img", Path(tmp) / f"node{number}.img")
            pair(sys.argv[1], Path(tmp), False)
