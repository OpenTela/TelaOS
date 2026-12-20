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


def check(exe, root, bits, embedded):
    page = root / "resources" / "drawing.html"
    page.parent.mkdir(exist_ok=True)
    page.write_text(PAGE, encoding="utf-8")
    target, scope = page, ""
    if embedded:
        target = root / "graphics.bax"
        target.write_text('<app title="Graphics"><ui default="/main"><page id="main">'
                          '<webview id="frame" src="drawing.html" w="100%" h="100%"/>'
                          '<button id="refresh" y="200" w="80" h="36" onclick="refresh">Reload</button>'
                          '</page></ui><script>function refresh() webview.reload("frame") end</script></app>',
                          encoding="utf-8")
        scope = "frame::"
    out = root / f"result-{bits}-{embedded}"
    # The ten previous canvases would exceed the shared pixel budget if retained.
    refresh = "tap @refresh; wait 150; " * 10 if embedded else ""
    steps = "wait 500; " + refresh + "; ".join(f"expect @{scope}{cmd}" for cmd in
            ("map :w 160", "map :h 100", 'unsupported "[svg]"', 'bad "[svg]"', 'huge "[svg]"', "tail After"))
    result = subprocess.run([exe, "--ephemeral", "--headless", "--open", target,
                             "--screen", "240x240", "--color-depth", str(bits),
                             "--run", steps + "; shot svg", "--out", out], capture_output=True, timeout=16)
    if result.returncode:
        raise RuntimeError((result.stdout + result.stderr).decode("utf-8", "replace")[-1700:])
    width, _, pixels = read_png(out / "svg.png")
    for x, y, expected in [(8, 24, "ffffff"), (25, 5, "204060"), (40, 20, "ff0000"),
                           (64, 18, "ff0000"), (76, 20, "204060"), (116, 20, "0000ff"),
                           (40, 62, "00ff00"), (76, 64, "ffff00"), (116, 64, "00ffff"),
                           (48, 90, "ffffff"), (116, 86, "ffffff")]:
        i = 3 * (width * y + x)
        actual = pixels[i:i + 3]
        if max(abs(a - b) for a, b in zip(actual, bytes.fromhex(expected))) > 8:
            raise AssertionError(f"{bits}bpp {scope}({x},{y}) #{actual.hex()}, expected #{expected}")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        check(sys.argv[1], Path(folder), 16, False)
        check(sys.argv[1], Path(folder), 32 if sys.argv[2] == "ON" else 16, True)
