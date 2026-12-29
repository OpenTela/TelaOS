"""Decode a TelaOS sys screen response from either serial or BLE."""


def _rgb565(value):
    return ((value >> 11) * 255 // 31, ((value >> 5) & 63) * 255 // 63,
            (value & 31) * 255 // 31)


def decode_screenshot(data, w, h, color, fmt, raw_size):
    """Return a Pillow image. RGB565 words are little endian, packed bits are MSB first."""
    import lz4.block
    from PIL import Image

    if fmt != "lz4" or not (0 < w <= 4096 and 0 < h <= 4096):
        raise ValueError("Invalid screenshot dimensions or encoding")
    pixels = w * h
    if not 0 < raw_size <= max(2 * pixels, pixels + 513):
        raise ValueError("Invalid screenshot size")
    raw = lz4.block.decompress(bytes(data), uncompressed_size=raw_size)
    if len(raw) != raw_size:
        raise ValueError("Truncated screenshot")

    if color == "rgb16" and len(raw) == pixels * 2:
        return Image.frombytes("RGB", (w, h), raw, "raw", "BGR;16")
    if color == "gray" and len(raw) == pixels:
        return Image.frombytes("L", (w, h), raw)
    if color == "bw" and len(raw) == (pixels + 7) // 8:
        # Firmware packs the whole frame continuously, even for odd scanline widths.
        return Image.frombytes("1", (w, h), raw, "raw", "1") if w % 8 == 0 else _unpack_bw(raw, w, h)
    if color == "rgb8" and len(raw) == pixels:
        colors = [((i >> 5) * 255 // 7, ((i >> 2) & 7) * 255 // 7, (i & 3) * 255 // 3)
                  for i in range(256)]
        indices = raw
    elif color == "pal":
        count = raw[0] or 256
        offset = 1 + 2 * count
        packed = count <= 16
        index_size = (pixels + 1) // 2 if packed else pixels
        if len(raw) != offset + index_size:
            raise ValueError("Invalid palette length")
        colors = [_rgb565(raw[i] | raw[i + 1] << 8) for i in range(1, offset, 2)]
        indices = raw[offset:]
        if packed:
            indices = bytes(i for b in indices for i in (b >> 4, b & 15))[:pixels]
        if max(indices) >= count:
            raise ValueError("Invalid palette index")
    else:
        raise ValueError(f"Invalid frame for {color!r}")
    image = Image.frombytes("P", (w, h), indices)
    image.putpalette(bytes(c for rgb in colors for c in rgb))
    return image.convert("RGB")


def _unpack_bw(raw, width, height):
    from PIL import Image

    image = Image.new("1", (width, height))
    image.putdata([255 if raw[i // 8] & (128 >> (i % 8)) else 0
                   for i in range(width * height)])
    return image
