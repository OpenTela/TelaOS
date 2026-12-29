"""Verify substitutions by comparing rendered pixels and original widget text."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from sim_screens import read_png


def render(folder, name, markup, original, desktop=False, action="", overlay=None):
    source = folder / name
    source.write_text(markup, encoding="utf-8")
    script = folder / "test.sim"
    if original is not None:
        action += f'expect @sample "{original}"\n'
    script.write_text(f'wait 500\n{action}shot sample\nquit\n', encoding="utf-8")
    cmd = [sys.argv[1], "--ephemeral", "--open", source, "--screen", "480x480",
           "--script", script, "--out", folder]
    if overlay:
        cmd += ["--extra-data", overlay]
    if desktop:
        cmd += ["--desktop-scale", "100"]
    result = subprocess.run(cmd, env=dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software"),
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=10)
    if result.returncode:
        raise AssertionError(result.stdout.decode("utf-8", "replace"))
    assert b"cache not allocated" not in result.stdout, (name, original, desktop)
    return read_png(folder / "sample.png")[2]


def check(folder, name, template, desktop):
    # Give every sample the same origin within its 30px band. Keeping all
    # variants on one screen also detects accidental mutation of a shared face.
    html = name.endswith(".html")
    lines, checks = [], []

    def add(text, mode="", transform=""):
        css = f"-tela-glyph-fallback:{mode}" if mode else ""
        if transform:
            css += f";text-transform:{transform}"
        i = len(lines)
        tag = f"line{i}"
        if html:
            lines.append(f'<div style="{css}"><p id="{tag}" style="margin:0;padding-top:4px;height:26px;'
                         f'font:bold 20px sans-serif">{text}</p></div>')
        else:
            lines.append(f'<label id="{tag}" y="{30*i+4}" style="font-size:20px;{css}">{text}</label>')
        original = text.replace("&equiv;", "≡")
        checks.append(f'expect @{tag} "{original}"')
        return i

    raw = add("🔍📁", "none")
    auto = add("🔍📁", "auto")
    icons = add("\uef7a\ue2c7", "none")
    default = add("🔍📁")
    existing = add("Ёж ¶ ×", "auto"), add("Ёж ¶ ×", "none")
    upper, lower = "AV ÉTÉ ЁЖ ІЇ Я 🔍", "av été ёж ії я 🔍"
    caps = add(upper), add(lower, transform="UPPERCASE")
    small = add(lower), add(upper, transform="lowercase")
    pairs = [existing, caps, small]
    if html and not desktop:
        pairs.extend([(add("▼▲&equiv;"), add("\ue5cf\ue5ce\ue5d2", "none")),
                      (add("�"), add("?", "none")), (add("Ａ"), add("A", "none"))])
    assert len(lines) <= 16
    pixels = render(folder, name, template.replace("LINES", "".join(lines)), None, desktop,
                    "\n".join(checks) + "\n")

    def band(index):
        stride = 480 * 30 * 3
        return pixels[index * stride:(index + 1) * stride]

    assert band(raw) != band(auto), (name, desktop, "icon substitution")
    assert band(auto) == band(icons) == band(default), (name, desktop, "icon fallback")
    assert band(caps[0]) != band(small[0]), (name, desktop, "distinct case")
    for a, b in pairs:
        assert band(a) == band(b), (name, desktop, checks[a], checks[b])


def check_unicode(folder, name, template, desktop):
    # A missing glyph and an empty outline can have different advances.
    # Require distinct ink for each character, plus unchanged widget text.
    lines, checks = [], []
    chars = "日本語简体中ก한글🚀"  # narrow and wide glyphs in both planes
    html = name.endswith(".html")
    for i, cp in enumerate([*chars, "日", "日", "1 2", "1\u00a02", "1\u200b2", "12"]):
        css = "font-size:16px"
        if i == len(chars):
            css += ";-tela-glyph-fallback:none"
        if html:
            lines.append(f'<p id="g{i}" style="{css};margin:0;height:30px">{cp}</p>')
        else:
            lines.append(f'<label id="g{i}" y="{30*i}" style="{css}">{cp}</label>')
        checks.append(f'expect @g{i} "{cp}"')
    pixels = render(folder, name, template.replace("LINES", "".join(lines)), None, desktop,
                    "\n".join(checks) + "\n")

    def ink(i):
        start = i * 30 * 480 * 3
        background = pixels[start + 400 * 3:start + 401 * 3]
        def painted(x, y):
            pos = start + (480 * y + x) * 3
            return pixels[pos:pos+3] != background
        return frozenset((x, y) for y in range(30) for x in range(24) if painted(x, y))

    shapes = [ink(i) for i in range(len(chars))]
    assert min(map(len, shapes)) > 8, (name, desktop, [len(s) for s in shapes])
    assert len(set(shapes)) == len(chars), (name, desktop, "identical glyphs")
    assert ink(len(chars)) != shapes[0] == ink(len(chars) + 1), (name, desktop, "fallback scope")
    assert ink(len(chars) + 2) == ink(len(chars) + 3), (name, desktop, "NBSP")
    assert ink(len(chars) + 4) == ink(len(chars) + 5), (name, desktop, "zero width space")


def check_font_data():
    # Digest the original masks, widths and mark flags, independent of zlib
    # version and compression level. Include the code point to detect shifts.
    data = (Path(__file__).resolve().parents[2]/"data/system/fonts/Unicode.bin").read_bytes()
    assert data[:4] == b"TLF2"
    offsets = struct.unpack_from("<2049I", data, 4)
    assert offsets[0] == 8200 and offsets[-1] == len(data)
    digest = hashlib.sha256()
    count = 0
    for page, (start, end) in enumerate(zip(offsets, offsets[1:])):
        assert 0 <= end - start <= 2112
        if start == end:
            continue
        block = zlib.decompress(data[start:end], -15)
        assert 64 <= len(block) <= 2112
        raw = bytearray(len(block) - 64)
        mid = 64 + len(raw) // 2
        raw[::2], raw[1::2] = block[64:mid], block[mid:]
        pos = 0
        for slot, tag in enumerate(block[:64]):
            if not tag:
                continue
            assert tag in (1, 2, 129, 130)
            size = 16 * (tag & 127)
            digest.update(struct.pack("<IBB", page * 64 + slot, tag >> 7, size))
            digest.update(raw[pos:pos+size])
            count += 1
            pos += size
        assert pos == len(raw)
    assert count == 51086
    assert digest.hexdigest() == "1d3ce94d237372f3633f805ca9909b97db73cd67debfaba99b861856fbbf3038"


def check_truncated_font(folder):
    # A missing or incomplete update must leave the ordinary face usable.
    # Replace only the simulated file. Never touch the staged system fonts.
    overlay = folder/"incomplete"
    asset = overlay/"system"/"fonts"/"Unicode.bin"
    asset.parent.mkdir(parents=True)
    markup = ('<body style="margin:0"><p id="sample" style="font-size:20px;'
              '-tela-glyph-fallback:MODE">Text 日</p></body>')
    def sample(mode, root=None):
        return render(folder, "broken.html", markup.replace("MODE", mode), "Text 日", overlay=root)
    plain = sample("none")
    assert sample("auto") != plain
    # A complete directory with a missing stream and a valid DEFLATE
    # stream with inconsistent widths both fall back to the original face.
    index = 4 + 4 * (ord("日") // 64)
    header = bytearray(b"TLF2") + bytearray(2049 * 4)
    bad = zlib.compress(bytes([2]) * 64 + bytes(16))[2:-4]
    struct.pack_into("<II", header, index, len(header), len(header) + len(bad))
    for data in (b"TLF", b"TLF2", header, header + bad):
        asset.write_bytes(data)
        assert sample("auto", overlay) == plain, data


def check_inheritance(folder, desktop):
    def html(mode, first, last):
        markup = f'''<body style="text-transform:{mode}">
            <h2>{first} <span style="text-transform:none">Keep</span></h2>
            <p><a href="#x">{first}</a> <a href="#y" style="text-transform:lowercase">{last}</a></p>
            <p id="sample" style="text-transform:none">Original</p></body>'''
        return render(folder, "case.html", markup, "Original", desktop)
    assert html("uppercase", "Av", "Ab") == html("none", "AV", "ab"), ("nested case", desktop)

    def bax(mode, text):
        markup = f'''<app><ui default="/main"><page id="main">
            <label id="sample" style="text-transform:{mode}">{{value}}</label>
            <button id="go" y="100" onclick="change">Go</button></page></ui>
            <state><string name="value" default="start"/></state>
            <script>function change() state.value = "{text}" end</script></app>'''
        return render(folder, "case.bax", markup, text, desktop, "tap @go\nwait 250\n")
    assert bax("uppercase", "ёжик") == bax("none", "ЁЖИК"), ("live state", desktop)


def check_baselines(folder, desktop):
    # The faces use the same hhea baseline, even though their coverage
    # differs. Probe the last ink row of straight stems, not a whole image.
    markup = """<body style="margin:0;color:black;background:white;font:16px 'Liberation Serif'">
    <div>xxx</div><div>HHH</div><div>ppp</div><div>ÉÉÉ</div>
    <div style="font-size:32px">HHH</div></body>"""
    pixels = render(folder, "baselines.html", markup, None, desktop)

    def ink(y):
        start = y * 480 * 3
        return min(pixels[start:start + 64 * 3:3]) < 225

    for bottom in (13, 31, 67, 100):
        assert ink(bottom) and not ink(bottom + 1), ("baseline", desktop, bottom)
    assert ink(53) and ink(55), ("descenders and accents", desktop)
    if desktop:
        assert not ink(6) and ink(7), "16px x-height"
        assert not ink(21) and ink(22), "16px cap height"


if __name__ == "__main__":
    check_font_data()
    with tempfile.TemporaryDirectory() as tmp:
        check_truncated_font(Path(tmp))
        for desktop in (False, True):
            check_unicode(Path(tmp), "unicode.html", '<body style="margin:0">LINES</body>', desktop)
            check_unicode(Path(tmp), "unicode.bax", '<app title="Glyphs"><ui default="/main">'
                          '<page id="main">LINES</page></ui></app>', desktop)
            check_baselines(Path(tmp), desktop)
            check_inheritance(Path(tmp), desktop)
            check(Path(tmp), "test.html", '<body style="margin:0">LINES</body>', desktop)
            check(Path(tmp), "test.bax", '<app title="Glyphs"><ui default="/main">'
                  '<page id="main">LINES</page></ui></app>', desktop)
