"""Play an opt-in live TelaOS USB feed. Synthesis and sequencing stay on the ESP32."""
import argparse
import ctypes as ct
import ctypes.util
import math
import os
from pathlib import Path
import struct
import sys
import time

RATE = 24000
FRAMES = 128
MAGIC = b"TPCM"
HEADER = struct.Struct("<4sHH")
SAMPLES = struct.Struct("<128h")
PACKET = HEADER.size + SAMPLES.size
HELLO = b"TPCM 1 921600 24000 128"


class Decoder:
    """Resynchronise after log lines, a damaged frame or a cable interruption."""
    def __init__(self):
        self.buffer = bytearray()
        self.block = None
        self.lost = 0
        self.corrupt = 0

    def feed(self, data):
        self.buffer.extend(data)
        while len(self.buffer) >= PACKET:
            offset = self.buffer.find(MAGIC)
            if offset < 0:
                del self.buffer[:-3]
                return
            del self.buffer[:offset]
            if len(self.buffer) < PACKET:
                return
            _, block, checksum = HEADER.unpack_from(self.buffer)
            pcm = SAMPLES.unpack_from(self.buffer, HEADER.size)
            if (sum(pcm) + block) & 0xFFFF != checksum:
                self.corrupt += 1
                del self.buffer[:1]
                continue
            del self.buffer[:PACKET]
            if self.block is not None:
                self.lost += (block - self.block - 1) & 0xFFFF
            self.block = block
            yield pcm


class Spec(ct.Structure):
    _fields_ = [
        ("freq", ct.c_int), ("format", ct.c_uint16), ("channels", ct.c_uint8),
        ("silence", ct.c_uint8), ("samples", ct.c_uint16), ("padding", ct.c_uint16),
        ("size", ct.c_uint32), ("callback", ct.c_void_p), ("userdata", ct.c_void_p),
    ]


def library():
    if os.name == "nt":
        root = Path(__file__).resolve().parents[1]
        folder = root / "build" / "sim-win"
        with os.add_dll_directory(str(folder)):
            # sdl2-compat calls LoadLibrary("SDL3.dll") from DllMain. Load the
            # adjacent runtime by absolute path before Windows looks in Python's dir.
            if (folder / "SDL3.dll").is_file():
                ct.CDLL(str(folder / "SDL3.dll"))
            return ct.CDLL(str(folder / "SDL2.dll"))
    path = ctypes.util.find_library("SDL2") or ctypes.util.find_library("SDL2-2.0")
    if not path:
        raise OSError("SDL2 is required for playback")
    return ct.CDLL(path)


class Speaker:
    def __init__(self, volume):
        self.volume = volume
        self.sdl = lib = library()
        lib.SDL_GetError.restype = ct.c_char_p
        lib.SDL_QueueAudio.argtypes = [ct.c_uint32, ct.c_void_p, ct.c_uint32]
        lib.SDL_OpenAudioDevice.argtypes = [ct.c_char_p, ct.c_int, ct.POINTER(Spec),
                                            ct.POINTER(Spec), ct.c_int]
        lib.SDL_OpenAudioDevice.restype = ct.c_uint32
        if lib.SDL_InitSubSystem(0x10):
            raise OSError(lib.SDL_GetError().decode(errors="replace"))
        self.device = lib.SDL_OpenAudioDevice(None, 0, ct.byref(Spec(RATE, 0x8010, 1, 0, 256)), None, 0)
        if not self.device:
            lib.SDL_QuitSubSystem(0x10)
            raise OSError(lib.SDL_GetError().decode(errors="replace"))
        self.buffering = True

    def queue(self, samples):
        # This gain affects our own stream only. Never change OS volume or mute state.
        data = SAMPLES.pack(*(int(v * self.volume / 100) for v in samples))
        pending = self.sdl.SDL_GetQueuedAudioSize(self.device)
        if pending > RATE * 2 * .12:
            self.sdl.SDL_ClearQueuedAudio(self.device)
            pending = 0
        if not pending and not self.buffering:
            self.sdl.SDL_PauseAudioDevice(self.device, 1)
            self.buffering = True
        if self.sdl.SDL_QueueAudio(self.device, data, len(data)):
            raise OSError(self.sdl.SDL_GetError().decode(errors="replace"))
        if self.buffering and pending >= 6 * SAMPLES.size:
            self.sdl.SDL_PauseAudioDevice(self.device, 0)
            self.buffering = False

    def close(self):
        self.sdl.SDL_CloseAudioDevice(self.device)
        self.sdl.SDL_QuitSubSystem(0x10)


def connect(port):
    import serial
    uart = serial.Serial(None, 115200, timeout=.03, write_timeout=.35)
    uart.dtr = uart.rts = False
    uart.port = port
    uart.open()
    try:
        # Only send the firmware-specific request after identifying a TelaOS console.
        uart.reset_input_buffer()
        uart.write(b"sys info\n")
        reply = bytearray()
        start = time.monotonic()
        while time.monotonic() - start < 3:
            reply.extend(uart.read(uart.in_waiting or 1))
            if b"  psram_free = " in reply and b"  chip = " in reply and b"  ble = " in reply:
                break
        else:
            raise OSError("No TelaOS response. Close any other console and retry.")
        uart.write(b"audio monitor\n")
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline:
            if uart.readline().strip() == HELLO:
                uart.baudrate = 921600
                return uart
        raise OSError("This firmware does not expose USB audio")
    except BaseException:
        uart.close()
        raise


def monitor(uart, speaker=None, seconds=0):
    stream = Decoder()
    start = time.monotonic()
    heartbeat = 0
    peak = blocks = 0
    try:
        while not seconds or time.monotonic() - start < seconds:
            now = time.monotonic()
            if now >= heartbeat:
                uart.write(b"audio keep\n")
                heartbeat = now + .45
            for samples in stream.feed(uart.read(uart.in_waiting or 1)):
                if speaker:
                    speaker.queue(samples)
                peak = max(peak, max(samples), -min(samples))
                blocks += 1
    except KeyboardInterrupt:
        pass
    finally:
        try:
            uart.write(b"audio off\n")
            uart.flush()
            time.sleep(.09)
        finally:
            uart.close()
    print(f"{blocks} blocks, {blocks * FRAMES / RATE:.3f} s, peak {peak}, "
          f"missing {stream.lost}, invalid {stream.corrupt}")
    return blocks, peak, stream.lost, stream.corrupt


def check_stream(result, seconds):
    blocks, peak, missing, invalid = result
    # Sequence gaps cannot reveal a truncated tail. Allow two UART timeouts
    # for startup and an incomplete final read, bounded for short probes.
    received = blocks * FRAMES / RATE
    tolerance = min(seconds * .1, .06)
    if received + tolerance < seconds:
        print(f"Short stream: {received:.3f} s of {seconds:.3f} s", file=sys.stderr)
        return False
    return peak > 0 and not missing and not invalid


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="TelaOS serial port, e.g. COM3")
    parser.add_argument("--volume", type=int, default=20, help="Local gain in percent (default 20)")
    duration = parser.add_mutually_exclusive_group()
    duration.add_argument("--check", type=float, metavar="SECONDS",
                        help="Measure the stream without opening a playback device")
    duration.add_argument("--seconds", type=float, default=0, help="Stop playback after N seconds")
    args = parser.parse_args()
    if args.check is not None and (not math.isfinite(args.check) or args.check <= 0):
        parser.error("--check needs a positive duration")
    if not 0 <= args.volume <= 100 or not math.isfinite(args.seconds) or args.seconds < 0:
        parser.error("Use 0..100 percent and nonnegative durations")
    speaker = None if args.check else Speaker(args.volume)
    try:
        uart = connect(args.port)
        print("TelaOS / USB / 24 kHz. Press PLAY on the board. Ctrl+C to disconnect.", flush=True)
        result = monitor(uart, speaker, args.check or args.seconds)
        if args.check and not check_stream(result, args.check):
            return 1
    finally:
        if speaker:
            speaker.close()
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ImportError) as error:
        print(error, file=sys.stderr)
        sys.exit(1)
