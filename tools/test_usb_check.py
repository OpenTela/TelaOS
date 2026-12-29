"""Offline checks for the board console. Run python -m unittest tools.test_usb_check."""

import unittest

import lz4.block

from .tela_screen import decode_screenshot
from .usb_check import read_reply


class ConsoleTest(unittest.TestCase):
    def test_interleaved_logs(self):
        lines = [b"[ 100][I][Console] app list", b"[17] OK", b"  count = 2",
                 b"  [binary: 4 bytes]", b"  base64: YQBiAA==", b"[18] OK"]
        self.assertEqual(read_reply(lines), ({"count": 2}, b"a\0b\0"))

    def test_truncated_frame(self):
        for frame in ([b"  [binary: 2 bytes]"], [b"  [binary: 3 bytes]", b"  base64: AQI="],
                      [b"  [binary: 3 bytes]", b"  base64: ???"]):
            with self.assertRaises(ValueError):
                read_reply([b"[1] OK", *frame, b"[2] OK"])

    def test_missing_ping(self):
        with self.assertRaises(TimeoutError):
            read_reply([b"[3] OK"])

    def test_reset_or_error(self):
        for lines in ([b"[1] ERROR [invalid]: Fail", b"[2] OK"],
                      [b"[1] OK", b"[3] OK"], [b"Guru Meditation Error: panic"]):
            with self.assertRaises(RuntimeError):
                read_reply(lines)


class FrameTest(unittest.TestCase):
    def decode(self, raw, color, w=3, h=1):
        block = lz4.block.compress(raw, store_size=False)
        return decode_screenshot(block, w, h, color, "lz4", len(raw))

    def test_primary_colors(self):
        expected = [(255, 0, 0), (0, 255, 0), (0, 0, 255)]
        pixels = bytes.fromhex("00 f8 e0 07 1f 00")
        for mode, data in [("rgb16", pixels), ("rgb8", bytes.fromhex("e0 1c 03")),
                           ("pal", b"\x03" + pixels + b"\x01\x20")]:
            image = self.decode(data, mode)
            self.assertEqual([image.getpixel((x, 0)) for x in range(3)], expected)

    def test_full_palette(self):
        palette = b"\0" * 510 + b"\x00\xf8"
        self.assertEqual(self.decode(b"\0" + palette + b"\xff", "pal", 1).getpixel((0, 0)),
                         (255, 0, 0))

    def test_unaligned_bit_rows(self):
        image = self.decode(b"\xa8", "bw", 3, 2)
        self.assertEqual(list(image.convert("L").tobytes()), [255, 0, 255, 0, 255, 0])

    def test_invalid_length(self):
        with self.assertRaises(ValueError):
            self.decode(b"\0", "gray")
