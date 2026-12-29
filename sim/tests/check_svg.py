"""Check actual SVG pixels on both panel formats, including an isolated WebView."""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from sim_screens import read_png

PAGE = """<body style="margin:0;background:#fff">
<svg id="map" width="160" height="100" viewBox="10 10 60 50" color="#00f">
  <title>Geometry</title>
  <rect x="10" y="10" width="60" height="50" fill="#204060"/>
  <g fill="#f00">
    <circle cx="20" cy="20" r="6"/>
    <path d="M30 14h16v12H30z m4 4h8v4h-8z" fill-rule="evenodd"/>
    <ellipse cx="58" cy="20" rx="8" ry="5" style="fill:currentColor"/>
  </g>
  <polygon points="14,45 20,32 26,45" fill="lime"/>
  <path d="M30 45 Q38 25 46 45 Z" fill="yellow"/>
  <path d="M50 45c0-16 16-16 16 0z" fill="aqua"/>
  <polyline points="14 51 24 55 42 51" fill="none" stroke="#fff" stroke-width="2"/>
  <line x1="52" x2="65" y1="53" y2="53" stroke="#fff" stroke-width="2"/>
</svg>
<svg id="unsupported" width="28" height="28"><image href="absent.png"/></svg>
<svg id="bad" width="40" height="30"><path d="M0 0 L1e300 0"/></svg>
<svg id="huge" width="300" height="300"><circle r="1"/></svg>
<p id="tail">After</p></body>"""


# The reload arrow uses the actual icon path from tools/web.svg.
CURVES = """<body style="margin:0;background:#fff">
<svg id="map" width="200" height="120" viewBox="0 0 100 60">
  <path fill="red" d="M4 14A10 10 0 0124 14Z"/>
  <path fill="blue" d="M28 14a2 2 0 0 0 20 0z"/>
  <path fill="lime" d="M52 14a10 10 0 1 1 10 10L62 14z"/>
  <path fill="purple" d="M84 4a10 5 90 0 1 0 20 10 5 90 0 1 0-20Z"/>
  <g transform="translate(2 32)" fill="none" stroke="#344667" stroke-width="2">
    <path transform="scale(.833333)" d="M20 10a8.3 8.3 0 1 0-.8 6M20 4v6h-6"/>
  </g>
  <g transform="translate(36 41) rotate(90)">
    <g transform="scale(2 1)"><rect x="-3" y="-2" width="6" height="4" fill="orange"/></g>
    <circle cx="0" cy="-7" r="2" fill="aqua"/>
  </g>
  <path transform="matrix(1 0 0 1 51 35)" fill="yellow" d="M0 0A0 6 0 1 1 12 0A2 2 0 0 0 12 0V12H0Z"/>
  <path transform="translate(70 42) scale(3 1)" d="M0-6V6" fill="none" stroke="red" stroke-width="2"/>
  <rect x="80" y="34" width="12" height="4" transform="rotate(90 80 34)" fill="#204060"/>
  <rect transform="translate(82 42) skewX(45)" width="4" height="10" fill="blue"/>
  <rect transform="translate(52 48) skewY(45)" width="8" height="3" fill="red"/>
  <rect transform="scale(0)" width="100" height="60"/>
  <defs>
    <linearGradient id="tint" gradientUnits="userSpaceOnUse" x2="100%">
      <stop stop-color="#f00"/><stop offset="1" stop-color="#00f"/>
    </linearGradient>
    <linearGradient id="stripe" gradientTransform="rotate(90 .5 .5)">
      <stop stop-color="black"/><stop offset="1" stop-color="white"/>
    </linearGradient>
  </defs>
  <path d="M5 57H95" stroke="url(#tint)" stroke-width="2"/>
  <g transform="translate(40 3)" fill="url('#stripe')"><rect width="8" height="8"/></g>
</svg>
<svg id="flag" width="20" height="20"><path d="M0 0A3 3 0 2 1 10 10"/></svg>
<svg id="matrix" width="20" height="20"><g transform="matrix(1 2)"><circle r="8"/></g></svg>
<svg id="overflow" width="20" height="20"><circle transform="scale(1e6) scale(1e6)" r="2"/></svg>
</body>"""


def check(exe, root, bits, embedded, curves=False):
    page = root / "resources" / "drawing.html"
    page.parent.mkdir(exist_ok=True)
    page.write_text(CURVES if curves else PAGE, encoding="utf-8")
    target, scope = page, ""
    if embedded:
        target = root / "graphics.bax"
        target.write_text('<app title="Graphics"><ui default="/main"><page id="main">'
                          '<webview id="frame" src="drawing.html" w="100%" h="100%"/>'
                          '<button id="refresh" y="200" w="80" h="36" onclick="refresh">Reload</button>'
                          '</page></ui><script>function refresh() webview.reload("frame") end</script></app>',
                          encoding="utf-8")
        scope = "frame::"
    out = root / f"result-{bits}-{embedded}-{curves}"
    # The ten previous canvases would exceed the shared pixel budget if retained.
    refresh = "tap @refresh; wait 150; " * 10 if embedded else ""
    checks = ("map :w 200", "map :h 120", 'matrix "[svg]"', 'flag "[svg]"', 'overflow "[svg]"') if curves else (
        "map :w 160", "map :h 100", 'unsupported "[svg]"', 'bad "[svg]"', 'huge "[svg]"', "tail After")
    steps = "wait 500; " + refresh + "; ".join(f"expect @{scope}{cmd}" for cmd in checks)
    result = subprocess.run([exe, "--ephemeral", "--headless", "--open", target,
                             "--screen", "240x240", "--color-depth", str(bits),
                             "--run", steps + "; shot svg", "--out", out], capture_output=True, timeout=16)
    if result.returncode:
        raise RuntimeError((result.stdout + result.stderr).decode("utf-8", "replace")[-1700:])
    width, _, pixels = read_png(out / "svg.png")
    probes = [(8, 24, "ffffff"), (25, 5, "204060"), (40, 20, "ff0000"),
              (64, 18, "ff0000"), (76, 20, "204060"), (116, 20, "0000ff"),
              (40, 62, "00ff00"), (76, 64, "ffff00"), (116, 64, "00ffff"),
              (48, 90, "ffffff"), (116, 86, "ffffff")]
    if curves:
        probes = [(28, 16, "ff0000"), (28, 33, "ffffff"), (76, 15, "ffffff"),
                  (76, 38, "0000ff"), (134, 28, "00ff00"), (116, 36, "ffffff"),
                  (168, 13, "800080"), (182, 28, "ffffff"), (10, 84, "344667"),
                  (35, 80, "344667"), (24, 84, "ffffff"), (72, 91, "ffa500"),
                  (79, 82, "ffffff"), (86, 82, "00ffff"), (114, 80, "ffff00"),
                  (144, 84, "ff0000"), (148, 84, "ffffff"), (140, 100, "ffffff"),
                  (156, 88, "204060"), (184, 100, "0000ff"), (116, 110, "ff0000"),
                  (49, 114, "c0003f"), (149, 114, "4000bf"),
                  (87, 9, "383838"), (87, 18, "c7c7c7")]
    for x, y, expected in probes:
        i = 3 * (width * y + x)
        actual = pixels[i:i + 3]
        if max(abs(a - b) for a, b in zip(actual, bytes.fromhex(expected))) > 8:
            raise AssertionError(f"{bits}bpp {scope}({x},{y}) #{actual.hex()}, expected #{expected}")


def check_letterbox(exe, root, overflow):
    # A 400x400 bitmap exceeds the single-image budget. Only the middle
    # 40 rows contain artwork, unless another path extends outside viewBox.
    extra = '<rect x="10" y="-120" width="40" height="40" fill="#00f"/>' if overflow else ""
    page = root / "letterbox.html"
    page.write_text(f"""<body style="margin:0;background:#fff">
<svg id="box" width="400" height="400" viewBox="0 0 400 40">
<rect x="100" y="0" width="1" height="40" fill="#f00"/>{extra}</svg></body>""", encoding="utf-8")
    out = root / f"letterbox-{overflow}"
    subprocess.run([exe, "--ephemeral", "--headless", "--open", page, "--screen", "400x400",
                    "--run", "wait 300; expect @box :w 400; expect @box :h 400; shot box",
                    "--out", out], capture_output=True, timeout=16, check=True)
    width, _, pixels = read_png(out / "box.png")
    probes = [(30, 80, "0000ff")] if overflow else [
        (99, 200, "ffffff"), (100, 200, "ff0000"), (101, 200, "ffffff"), (100, 179, "ffffff")]
    for x, y, color in probes:
        offset = 3 * (width * y + x)
        actual = pixels[offset:offset + 3].hex()
        if actual != color:
            raise AssertionError(f"SVG ({x},{y}) #{actual}, expected #{color}")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        for overflow in (False, True):
            check_letterbox(sys.argv[1], Path(folder), overflow)
        for curves in (False, True):
            check(sys.argv[1], Path(folder), 16, False, curves)
            check(sys.argv[1], Path(folder), 32 if sys.argv[2] == "ON" else 16, True, curves)
