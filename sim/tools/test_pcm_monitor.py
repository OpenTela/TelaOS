"""TPCM serial stream regression tests. No board, sound device or pyserial required."""
import importlib.util
from pathlib import Path
import unittest
from unittest.mock import Mock, patch

spec = importlib.util.spec_from_file_location(
    "monitor", Path(__file__).resolve().parents[2] / "tools/pcm_monitor.py")
monitor = importlib.util.module_from_spec(spec)
spec.loader.exec_module(monitor)


def packet(number):
    # Independent byte-level example with negative samples and signed extrema.
    pcm = b"\x00\x80\xff\x7f\xff\xff\x07\x00" * 32
    checksum = (number + 5 * 32) & 0xFFFF
    return b"TPCM" + number.to_bytes(2, "little") + checksum.to_bytes(2, "little") + pcm


class MonitorTests(unittest.TestCase):
    def test_check_requires_audio_for_the_requested_duration(self):
        complete = (187, 2000, 0, 0)
        self.assertTrue(monitor.check_stream(complete, 1))
        with patch("sys.stderr"):
            self.assertFalse(monitor.check_stream((1, 2000, 0, 0), 1))
            self.assertFalse(monitor.check_stream(complete, 5))
        for damaged in ((187, 0, 0, 0), (187, 2048, 1, 0), (187, 2048, 0, 1)):
            self.assertFalse(monitor.check_stream(damaged, 1))

    def test_fragmentation_noise_and_wrap(self):
        decoder = monitor.Decoder()
        data = b"boot\r\n" * 100 + packet(65535) + b"\r\n" + packet(0)
        blocks = [samples for byte in data for samples in decoder.feed(bytes([byte]))]
        self.assertEqual(blocks, [(-32768, 32767, -1, 7) * 32] * 2)
        self.assertEqual((decoder.lost, decoder.corrupt), (0, 0))

    def test_corruption_and_recovery(self):
        decoder = monitor.Decoder()
        broken = bytearray(packet(42))
        broken[-1] ^= 0x40
        blocks = list(decoder.feed(packet(41) + broken + packet(43)))
        self.assertEqual(len(blocks), 2)
        self.assertEqual((decoder.lost, decoder.corrupt), (1, 1))

    def test_device_is_released_on_playback_error(self):
        uart = Mock(in_waiting=264)
        uart.read.return_value = packet(1)
        speaker = Mock()
        speaker.queue.side_effect = OSError("audio device removed")
        with self.assertRaises(OSError):
            monitor.monitor(uart, speaker, 1)
        self.assertEqual([call.args[0] for call in uart.write.call_args_list],
                         [b"audio keep\n", b"audio off\n"])
        uart.close.assert_called_once()

    def test_invalid_check_cannot_start_a_speaker(self):
        with patch("sys.argv", ["pcm_monitor", "COM3", "--check", "0"]), \
                patch.object(monitor, "Speaker") as speaker, patch("sys.stderr"):
            with self.assertRaises(SystemExit):
                monitor.main()
            speaker.assert_not_called()


if __name__ == "__main__":
    unittest.main()
