"""Pack GNU Unifont HEX files into the paged LittleFS fallback font (see docs/ICONS.md)."""
import argparse
import gzip
import hashlib
from pathlib import Path
import struct
import unicodedata
import zlib

SOURCES = {
    "unifont-17.0.04.hex.gz": "e808096f98ff04294f0d49452cad51964e2930b7be046ac8e1efadc46b2bab0f",
    "unifont_upper-17.0.04.hex.gz": "12b2cc9c6e1bc62ba110c08ef48f924bb6b47208dd0145c3e74114be946c18a6",
}
OUTPUT = Path(__file__).resolve().parents[1] / "data/system/fonts/Unicode.bin"


def glyphs(folder):
    for name, digest in SOURCES.items():
        data = (folder / name).read_bytes()
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError(f"Unexpected font version in {name}")
        for line in gzip.decompress(data).splitlines():
            key, bits = line.split(b":")
            cp = int(key, 16)
            # Omit private codes, missing-code boxes and control illustrations.
            if not (0xa0 <= cp < 0x3400 or 0x4e00 <= cp < 0xd800 or
                    0xf900 <= cp < 0xfff0 or 0x1f000 <= cp < 0x1fb00):
                continue
            if unicodedata.category(chr(cp))[0] in "CZ" or 0xfe00 <= cp <= 0xfe0f:
                continue
            bitmap = bytes.fromhex(bits.decode("ascii"))
            if len(bitmap) not in (16, 32):
                raise ValueError(f"Unexpected width for U+{cp:04X}")
            yield cp, bitmap


PAGE = 64
PAGES = 0x20000 // PAGE


def pack(entries):
    # Adjacent little-endian offsets delimit a raw DEFLATE stream.
    # An empty page has equal offsets and costs no flash beyond the index.
    result = bytearray(b"TLF2") + bytearray((PAGES + 1) * 4)
    for page in range(PAGES):
        struct.pack_into("<I", result, 4 + page * 4, len(result))
        tags, data = bytearray(PAGE), bytearray()
        for i in range(PAGE):
            cp = page * PAGE + i
            bitmap = entries.get(cp)
            if bitmap:
                tags[i] = len(bitmap) // 16
                if unicodedata.category(chr(cp)) in ("Mn", "Me"):
                    tags[i] |= 0x80
                data.extend(bitmap)
        if not data:
            continue
        # Keep repeating left and right halves of ideographs together.
        raw = tags + data[::2] + data[1::2]
        encoder = zlib.compressobj(9, wbits=-15)
        packed = encoder.compress(raw) + encoder.flush()
        if len(packed) > PAGE * 33:
            raise ValueError(f"Page {page} exceeds the device input buffer")
        result.extend(packed)
    struct.pack_into("<I", result, 4 + PAGES * 4, len(result))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path, help="directory with the two upstream .hex.gz files")
    parser.add_argument("--out", type=Path, default=OUTPUT)
    args = parser.parse_args()
    entries = dict(glyphs(args.folder))
    size = args.out.write_bytes(pack(entries))
    print(f"{len(entries)} glyphs, {size} bytes, Unicode {unicodedata.unidata_version}")
