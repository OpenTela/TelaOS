"""Pack LVGL binary fonts for the read-only loader in src/utils/font_file.cpp."""
import argparse
from pathlib import Path
import struct
import zlib

MAGIC = b"TFZ1"
BLOCK = 4096
MAX_SIZE = 256 * BLOCK
FONTS = Path(__file__).resolve().parents[1] / "data/system/fonts"


def pack_font(raw):
    if raw[4:8] != b"head" or len(raw) > MAX_SIZE:
        raise ValueError("Expected an LVGL font up to 1 MiB")
    count = (len(raw) + BLOCK - 1) // BLOCK
    result = bytearray(MAGIC + struct.pack("<I", len(raw))) + bytearray(4 * (count + 1))
    for page in range(count):
        struct.pack_into("<I", result, 8 + 4 * page, len(result))
        result.extend(zlib.compress(raw[page * BLOCK:(page + 1) * BLOCK], 9))
    struct.pack_into("<I", result, 8 + 4 * count, len(result))
    return bytes(result)


def unpack_font(data):
    if data[4:8] == b"head":
        return data
    if data[:4] != MAGIC or len(data) < 8:
        raise ValueError("Unrecognized font format")
    size, = struct.unpack_from("<I", data, 4)
    if not 0 < size <= MAX_SIZE:
        raise ValueError("Invalid font size")
    count = (size + BLOCK - 1) // BLOCK
    offsets = struct.unpack_from(f"<{count + 1}I", data, 8)
    if offsets[0] != 8 + 4 * len(offsets) or offsets[-1] != len(data):
        raise ValueError("Invalid font directory")
    raw = bytearray()
    for start, end in zip(offsets, offsets[1:]):
        if not 6 < end - start <= BLOCK + 64:
            raise ValueError("Invalid block length")
        stream = zlib.decompressobj()
        block = stream.decompress(data[start:end], BLOCK + 1)
        if not stream.eof or stream.unused_data or len(block) != min(BLOCK, size - len(raw)):
            raise ValueError("Invalid font block")
        raw.extend(block)
    if raw[4:8] != b"head":
        raise ValueError("Missing LVGL header")
    return bytes(raw)


def write_font(path, raw):
    packed = pack_font(raw)
    if unpack_font(packed) != raw:
        raise ValueError(f"{path}: font changed during compression")
    path.write_bytes(packed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path, nargs="?", default=FONTS)
    parser.add_argument("--check", action="store_true", help="Verify packed fonts without writing")
    args = parser.parse_args()
    files = sorted(args.folder.glob("*_*px.bin"))
    if not files:
        parser.error("No LVGL fonts found")
    original = stored = 0
    for path in files:
        data = path.read_bytes()
        raw = unpack_font(data)
        if not data.startswith(MAGIC):
            if args.check:
                parser.error(f"{path}: uncompressed font")
            write_font(path, raw)
        original += len(raw)
        stored += path.stat().st_size
    print(f"{len(files)} fonts: {original} bytes raw, {stored} bytes packed")


if __name__ == "__main__":
    main()
