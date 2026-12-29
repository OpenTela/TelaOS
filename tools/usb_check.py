#!/usr/bin/env python3
"""Check a live TelaOS board using its existing USB console, without flashing it."""

import argparse
import base64
import json
import re
import time
from pathlib import Path

import serial

if __package__:
    from .tela_screen import decode_screenshot
else:
    from tela_screen import decode_screenshot


STATUS = re.compile(rb"\[(\d+)\] (OK|ERROR)(.*)")
FIELD = re.compile(rb"  (\w+) = (.+)")
BINARY = re.compile(rb"  \[binary: (\d+) bytes\]")


def read_reply(lines):
    """The following sys ping marks the end of a reply, including replies with no fields."""
    first = None
    size = None
    content = None
    fields = {}
    for line in lines:
        if line.startswith((b"Guru Meditation", b"Backtrace:", b"ESP-ROM:", b"Rebooting...", b"CORRUPT HEAP")):
            raise RuntimeError("Board crashed or restarted: " + line.decode(errors="replace")[:200])
        status = STATUS.fullmatch(line)
        if status:
            number = int(status[1])
            if first is None:
                first = status
                continue
            if number != int(first[1]) + 1 or status[2] != b"OK":
                raise RuntimeError("Lost USB response or board reset")
            if first[2] == b"ERROR":
                raise RuntimeError(first[3].decode(errors="replace").strip())
            if size is not None and (content is None or len(content) != size):
                raise ValueError(f"Incomplete binary response, expected {size} bytes")
            if size is None and content is not None:
                raise ValueError("Unexpected binary response")
            return fields, content
        if first is None:
            continue
        if match := FIELD.fullmatch(line):
            fields[match[1].decode()] = json.loads(match[2])
        elif match := BINARY.fullmatch(line):
            size = int(match[1])
        elif line.startswith(b"  base64: "):
            content = base64.b64decode(line[10:], validate=True)
    raise TimeoutError("Missing USB response or trailing ping")


class Board:
    def __init__(self, port, out):
        self.out = Path(out)
        self.out.mkdir(parents=True, exist_ok=True)
        self.serial = serial.Serial(None, 115200, timeout=0.15, write_timeout=2)
        self.serial.dtr = self.serial.rts = False
        self.serial.port = port
        self.serial.open()
        self.report = []
        self.pending = bytearray()
        self.log = (self.out / "console.log").open("wb")

    def lines(self):
        deadline = time.monotonic() + 90
        last = time.monotonic()
        while time.monotonic() < deadline and time.monotonic() - last < 8:
            if b"\n" not in self.pending:
                block = self.serial.read(self.serial.in_waiting or 1)
                if not block:
                    continue
                last = time.monotonic()
                self.pending.extend(block)
            while b"\n" in self.pending:
                line, _, self.pending = self.pending.partition(b"\n")
                line = bytes(line).rstrip(b"\r")
                if not line.startswith(b"  base64: "):
                    self.log.write(line + b"\n")
                yield line

    def request(self, command):
        self.serial.write((command + "\nsys ping\n").encode())
        try:
            fields, data = read_reply(self.lines())
        except (RuntimeError, ValueError, TimeoutError) as error:
            self.report.append(dict(command=command, error=str(error)))
            raise
        self.report.append(dict(command=command, fields=fields, size=len(data or b"")))
        return fields, data

    def close(self):
        self.serial.close()
        self.log.close()
        (self.out / "report.json").write_text(
            json.dumps(self.report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    def cmd(self, command, settle=0):
        fields, _ = self.request(command)
        if settle:
            time.sleep(settle)
        return fields

    def shot(self, name, scale=0, color="rgb16", mode="fixed"):
        fields, data = self.request(f"sys screen {color} {scale} {mode}")
        if not data:
            raise ValueError(f"No screenshot data for {name}")
        image = decode_screenshot(data, fields["w"], fields["h"], fields["color"],
                                  fields["format"], fields["raw_size"])
        image.save(self.out / (name + ".png"))
        self.report[-1]["image"] = name + ".png"
        print(name, image.size, fields["color"], len(data), flush=True)
        return image

    def probe(self):
        self.cmd("sys ping")
        device = self.cmd("sys sync")
        print(device)
        print(self.cmd("sys info"))
        fields, data = self.request("app list")
        apps = [s.decode() for s in (data or b"").split(b"\0") if s]
        if len(apps) != fields["count"]:
            raise ValueError("Application list does not match count")
        print("Apps", len(apps), *apps)
        return device, apps

    def launch(self, name):
        self.cmd("app home", .8)
        self.cmd("app launch " + name, .4)
        for _ in range(10):
            info = self.cmd("sys info")
            if info["app"] == name:
                time.sleep(.6)
                return
            time.sleep(.25)
        raise RuntimeError(f"Failed to launch {name}, current app = {info['app']}")

    def check_transfers(self, device):
        """Use a stable screen and the same file for every measurement."""
        width, height = device["w"], device["h"]
        self.launch("calculator")
        # A first touch on a dim or sleeping panel belongs to its wake blocker.
        self.cmd("ui tap 4 4", .4)
        for x, y in ((.39, .72), (.85, .72), (.61, .72), (.85, .87)):
            self.cmd(f"ui tap {int(x * width)} {int(y * height)}", .25)
        result = self.cmd("ui get display")["value"]
        if result != "5":
            raise RuntimeError(f"Calculator 2+3 gave {result!r}")
        original = None
        free = []
        for n in range(5):
            fields, data = self.request("app pull calculator")
            if not data or len(data) != fields["size"] or (n and data != original):
                raise ValueError("Calculator file missing, incomplete or changed")
            original = data
            scale = 2 if n % 2 else 1
            image = self.shot(f"calculator-{n}", scale)
            if image.size != (width // scale, height // scale):
                raise ValueError("Unexpected screenshot size")
            free.append(self.cmd("sys info")["psram_free"])
            # Abort early on old firmware instead of filling the device with screenshots.
            if free[0] - free[-1] > 4096:
                raise RuntimeError(f"PSRAM decreased after repeated transfers: {free}")
        print("Free PSRAM after each transfer pair", free)

    def check_canvases(self):
        # Warm the font cache once. Pixel storage belongs to each individual canvas.
        free = []
        for _ in range(3):
            for name in ("flappy", "paint", "snake"):
                self.launch(name)
            self.cmd("app home", .9)
            free.append(self.cmd("sys info")["psram_free"])
            if free[0] - free[-1] > 32768:
                raise RuntimeError(f"Canvas storage retained after close: {free}")
        print("Free PSRAM after each canvas round", free)

    def check_settings(self):
        """Exercise the 480x480 panel. Leave configuration values untouched."""
        self.cmd("app home", 1)
        self.cmd("ui tap 4 4", .4)
        home = self.shot("home")
        self.cmd("ui tap 4 4", .4)
        self.cmd("ui swipe 240 8 240 240 300", 1.8)
        shade = self.shot("shade")
        self.cmd("ui tap 388 32", 1.3)
        menu = self.shot("settings")
        # A screen-only capture would leave the launcher visible in all three frames.
        def header(frame):
            return frame.crop((0, 80, 480, 200)).tobytes()

        if len({header(frame) for frame in (home, shade, menu)}) != 3:
            raise RuntimeError("Missing shade or settings overlay")
        for name, y in (("display", 145), ("clock", 263), ("about", 400)):
            self.cmd(f"ui tap 160 {y}", .65)
            frame = self.shot(name)
            if header(frame) == header(menu):
                raise RuntimeError(f"Settings page {name} did not open")
            self.cmd("ui tap 38 42", .55)
        self.cmd("ui tap 441 42", .75)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, help="COM3 or /dev/ttyUSB0")
    parser.add_argument("--out", type=Path, default=Path("build/usb-check"))
    parser.add_argument("--check", action="store_true",
                        help="leave the current app, check Calculator, PSRAM and 480x480 settings")
    parser.add_argument("--apps", nargs="+", help="launch named apps in order and save screenshots")
    args = parser.parse_args()
    if args.apps and any(not re.fullmatch(r"[\w.-]+", name) for name in args.apps):
        parser.error("Use app names without paths or spaces")
    board = Board(args.port, args.out)
    try:
        device, installed = board.probe()
        missing = set(args.apps or []) - set(installed)
        if missing:
            parser.error(f"Not installed: {sorted(missing)}")
        if not (args.check or args.apps):
            board.shot("current")
            return
        if args.check:
            board.check_transfers(device)
            if {"flappy", "paint", "snake"}.issubset(installed):
                board.check_canvases()
            else:
                print("Skipping canvas tests without Flappy, Paint and Snake")
            if (device["w"], device["h"]) == (480, 480):
                board.check_settings()
            else:
                print("Skipping 480x480 settings layout")
        for name in args.apps or []:
            board.launch(name)
            board.shot("app-" + name, 2)
            print(board.cmd("sys info"))
        board.cmd("app home", 1)
        if board.cmd("sys info")["app"] is not None:
            raise RuntimeError("Failed to return to the launcher")
        if board.cmd("sys sync")["uptime"] < device["uptime"]:
            raise RuntimeError("Device restarted")
    finally:
        board.close()


if __name__ == "__main__":
    main()
