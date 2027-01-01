"""Verify the actual QEMU display independently of guest-reported success."""

import signal
import socket
import sys
import tempfile
import time
from pathlib import Path

from userland_driver import (Failure, Machine, PROMPT, boot, end_by_signal,
                             expect, expect_equal, power_off, qemu_command)


def monitor_prompt(sock):
    reply = b""
    while not reply.endswith(b"(qemu) "):
        chunk = sock.recv(4096)
        if not chunk:
            raise Failure("QEMU monitor closed during screendump")
        reply += chunk
    return reply


def screen(sock, path, width):
    # screendump forces a VGA refresh and returns only after writing the PPM.
    sock.sendall(f"screendump {path}\n".encode())
    reply = monitor_prompt(sock)
    if not path.is_file():
        raise Failure(f"no VGA output: {reply[-200:]!r}")
    raw = path.read_bytes()
    header = f"P6\n{width} 400\n255\n".encode()
    if not raw.startswith(header) or len(raw) != len(header) + width * 400 * 3:
        raise Failure(f"expected {width}x400 PPM, got {raw[:32]!r}")
    return raw[len(header):]


def pixel(frame, x, y, color):
    # QEMU displays each logical 320x200 pixel as a 2x2 square.
    i = (640 * 2 * y + 2 * x) * 3
    pair = bytes.fromhex(color) * 2
    if frame[i:i+6] != pair or frame[i+1920:i+1926] != pair:
        raise Failure(f"pixel {x},{y} expected {color}, saw {frame[i:i+3].hex()}")


def palette_frame():
    # QEMU expands a six-bit DAC channel by repeating its low bit twice.
    def channel(level):
        return (level << 2) | ((level & 1) * 3)
    pixels = bytearray()
    for i in range(320 * 200):
        rgb = bytes((channel(((i >> 5) & 7) * 9),
                     channel(((i >> 2) & 7) * 9), channel((i & 3) * 21)))
        pixels.extend(rgb * 2)
    return b"".join(pixels[i:i+1920] * 2 for i in range(0, len(pixels), 1920))


def text_rows(guest, sock, path):
    guest.send(b"clear\r")
    guest.read_until(b"\033[2J\033[H> ", 5)
    expect_equal("text command", guest.run("echo TEXT 123"), "TEXT 123\n")
    # Omit the blinking cursor from the comparison.
    rows = screen(sock, path, 720)[:720 * 32 * 3]
    expect("text glyphs visible", len(set(rows)) > 1)
    return rows


def exercise(guest, sock, work):
    boot(guest)
    guest.wait_marker("SHELL_READY")
    sock.settimeout(5)
    sock.connect(guest.monitor_path)
    monitor_prompt(sock)
    before = text_rows(guest, sock, work / "before.ppm")
    expected = ("exclusive foreground graphics", "graphics bounds and pointers",
                "graphics ownership stays with parent", "background loses graphics",
                "failed exec keeps graphics", "exec releases graphics")
    expect_equal("graphics syscall results", guest.run("usertests graphics"),
                 "".join(f"ok   {name}\n" for name in expected))
    expect("text restored after exit", text_rows(guest, sock, work / "exit.ppm") == before)

    expect_equal("child drew in the foreground", guest.run("usertests graphics-handoff"),
                 "child owns display\n")
    # Check text mode before launching cat can change the foreground group.
    screen(sock, work / "prompt.ppm", 720)
    # The guest sleep command uses seconds. Let QEMU run between probes.
    deadline = time.monotonic() + 5
    while guest.run("cat gfx.done") != "released\n":
        if time.monotonic() >= deadline:
            raise Failure("child retained the display or failed to report its release")
        time.sleep(0.02)
    expect("shell regained text mode during handover",
           text_rows(guest, sock, work / "handover.ppm") == before)
    guest.send(b"usertests graphics-frame\r")
    guest.read_until(b"screen open\r\n", 5)
    expect("new owner starts with a blank display",
           not any(screen(sock, work / "blank.ppm", 640)))
    guest.send(b"\r")
    guest.read_until(b"frame ready\r\n", 5)
    expect("every pixel of a full-frame RGB332 transfer",
           screen(sock, work / "full.ppm", 640) == palette_frame())
    guest.send(b"\r")
    guest.read_until(PROMPT, 5)
    guest.send(b"runas 42 paint\r")
    guest.read_until(b"brush 1 at 157,90\r\n", 10)
    frame = screen(sock, work / "paint.ppm", 640)
    for x, y, color in [(0, 15, "4827ff"), (80, 82, "2700a8"), (208, 76, "ffffa8"),
                        (157, 90, "ffffff"), (120, 183, "2727ff"),
                        (0, 199, "ffffff"), (319, 199, "000000")]:
        pixel(frame, x, y, color)
    expect("foreground landscape and palette", len(set(frame)) > 4)

    guest.send(b"2ddww\r")
    guest.read_until(b"brush 2 at 165,82\r\n", 10)
    drawn = screen(sock, work / "drawn.ppm", 640)
    for y in range(82, 95):
        for x in range(157, 170):
            if y >= 90 or x >= 165:
                pixel(drawn, x, y, "ff0000")
    pixel(drawn, 164, 89, "d848ff")
    pixel(drawn, 170, 82, "d848ff")
    pixel(drawn, 44, 187, "ffffff")
    expect("input changes the rendered stroke", drawn != frame)

    guest.send(b"\r")
    guest.read_until(PROMPT, 5)
    expect("text restored after close", text_rows(guest, sock, work / "close.ppm") == before)
    guest.send(b"paint\r")
    guest.read_until(b"brush 1 at 157,90\r\n", 10)
    expect("can reopen screen", screen(sock, work / "reopen.ppm", 640) == frame)
    guest.send(b"\x03")
    guest.read_until(PROMPT, 5)
    expect("text restored after Ctrl-C", text_rows(guest, sock, work / "kill.ppm") == before)
    power_off(guest)


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, end_by_signal)
    with tempfile.TemporaryDirectory(dir="build") as directory:
        path = str(Path(directory) / "monitor")
        machine = Machine(qemu_command(*sys.argv[1:4], path), sys.argv[3], path)
        try:
            with socket.socket(socket.AF_UNIX) as monitor:
                exercise(machine, monitor, Path(directory))
        finally:
            machine.close()
