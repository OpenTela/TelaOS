"""Lossless font packing, plain LittleFS compatibility and damage handling."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
from pack_fonts import FONTS, MAGIC, pack_font, unpack_font

# Hash of the original lv_font_conv files including their names. Repacking or
# changing the compression level must not change any byte of those files.
RAW_DIGEST = "e23f52e1eb4dd066e9f70c6644cddd420542859316c8096b18c0119f6bceccc9"


def unpack_all(directory):
    fonts = directory / "system" / "fonts"
    fonts.mkdir(parents=True)
    digest = hashlib.sha256()
    # Preserve the original Windows ordering on case-sensitive hosts as well.
    for path in sorted(FONTS.glob("*_*px.bin"), key=lambda p: (p.name.casefold(), p.name)):
        data = path.read_bytes()
        assert data.startswith(MAGIC), path
        raw = unpack_font(data)
        assert unpack_font(pack_font(raw)) == raw, path
        digest.update(path.name.encode() + b"\0" + raw)
        (fonts / path.name).write_bytes(raw)
    assert digest.hexdigest() == RAW_DIGEST, digest.hexdigest()


def render(exe, folder, overlay=None):
    html = folder / "test.html"
    html.write_text("""<body style="margin:0;font:14px sans-serif">
        <p>AV To Ёж — 123</p><p style="font:bold 24px serif">Заголовок</p>
        <p style="font:italic 20px monospace">Hello world</p>
        <p style="font-size:16px">🔍 📁 ✓</p></body>""", encoding="utf-8")
    script = folder / "test.sim"
    script.write_text("wait 500\nshot sample\nquit\n", encoding="utf-8")
    cmd = [exe, "--ephemeral", "--open", html, "--screen", "480x480",
           "--script", script, "--out", folder]
    if overlay:
        cmd.extend(["--extra-data", overlay])
    result = subprocess.run(cmd, env=dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software"),
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=25)
    log = result.stdout.decode("utf-8", "replace")
    assert result.returncode == 0, log
    return (folder / "sample.png").read_bytes(), log


def check(exe, folder):
    original = folder / "plain"
    unpack_all(original)
    packed, log = render(exe, folder)
    plain, raw_log = render(exe, folder, original)
    for output in (log, raw_log):
        assert "font: no " not in output, output
        assert "font: Icons_16px.bin in " in output
        assert "font: Web" in output
    assert plain == packed, "compressed and original fonts rendered differently"

    # Replace three boot fonts only in the overlay. Bad directory, incomplete
    # stream and bad checksum must fail cleanly and leave the fourth usable.
    damaged = folder / "damaged" / "system" / "fonts"
    damaged.mkdir(parents=True)
    for size in (16, 32, 48):
        name = f"Icons_{size}px.bin"
        data = bytearray((FONTS / name).read_bytes())
        if size == 16:
            struct.pack_into("<I", data, 8, 0)
        elif size == 32:
            data.pop()
        else:
            end, = struct.unpack_from("<I", data, 12)
            data[end - 1] ^= 1
        (damaged / name).write_bytes(data)
    _, log = render(exe, folder, folder / "damaged")
    for size in (16, 32, 48):
        assert f"font: no /system/fonts/Icons_{size}px.bin" in log, log
    assert "font: Icons_72px.bin in " in log


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(sys.argv[1], Path(tmp))
