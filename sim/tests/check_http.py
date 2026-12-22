"""Exercise the real HTTP transport, scripts and WebView against a local origin."""
import base64
import json
import os
import struct
from contextlib import ExitStack
import subprocess
import sys
import tempfile
import threading
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from sim_screens import read_png

requests = []


def chunk(name, data):
    return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))


def png(mode, row, palette=b"", width=24, height=16):
    header = struct.pack(">IIBBBBB", width, height, 8, mode, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + palette +
            chunk(b"IDAT", zlib.compress((b"\0" + row) * height)) + chunk(b"IEND", b""))


# A single 8x8 red JPEG block. Quantizer 8, DC differences -52, -43, +127.
def red_jpeg():
    def segment(marker, data):
        return b"\xff" + bytes([marker]) + struct.pack(">H", len(data) + 2) + data

    tables = b"".join(bytes([n, 0, 2]) + bytes(14) + b"\x06\x07" +
                      bytes([n + 16, 1]) + bytes(16) for n in (0, 1))
    bits = "000010110" + "000101000" + "0111111110" + "1111"
    return (b"\xff\xd8" + segment(0xdb, bytes([0]) + bytes([8])*64) +
            segment(0xc0, bytes.fromhex("08 0008 0008 03 011100 021100 031100")) +
            segment(0xc4, tables) + segment(0xda, bytes.fromhex("03 0100 0211 0311 003f00")) +
            int(bits, 2).to_bytes(4, "big") + b"\xff\xd9")


JPEG = red_jpeg()

GREEN = chunk(b"PLTE", b"\0\xff\0")
PNGS = {
    "stripes.png": png(6, b"\xff\0\0\xff" * 8 + b"\0\xff\0\x80" * 8 + b"\xff\xff\xff\0" * 8),
    # 64 KiB after decoding, larger than LVGL's 48 KiB cache.
    "rgb.png": png(2, b"\xff\x80\0" * 128, width=128, height=128),
    "gray.png": png(0, b"\x80" * 24),
    "gray-alpha.png": png(4, b"\xff\x80" * 24),
    "palette.png": png(3, b"\0" * 24, GREEN),
    "palette-alpha.png": png(3, b"\0" * 24, GREEN + chunk(b"tRNS", b"\x80")),
}


BAD_SVG = b'<svg width="20" height="20"><script src="/never.js"/></svg>'
ART = b"""<?xml version="1.0"?>
<svg xmlns="http://www.w3.org/2000/svg" width="48" height="24" viewBox="0 0 48 24">
  <rect width="24" height="24" fill="url(#sunCopy)"/>
  <rect x="24" width="24" height="24" style="fill:url(#moon)"/>
  <defs>
    <linearGradient id="sun">
      <stop stop-color="#f00"/><stop offset="50%" style="stop-color:lime"/>
      <stop offset="1" stop-color="#00f"/>
    </linearGradient>
    <linearGradient id="sunCopy" href="#sun"/>
    <radialGradient id="moon">
      <stop stop-color="white"/><stop offset="1" stop-color="white" stop-opacity="0"/>
    </radialGradient>
  </defs>
</svg>"""

PICTURES = """<body style="margin:0;background:#0000ff">
<img id="png" src="stripes.png" width="72" height="48" alt="missing"><img
id="narrow" src="stripes.png" width="12"><img id="art" src="art.svg?v=2" width="96" alt="absent"><img
src="rgb.png" width="24" height="16"><img src="gray.png"><img src="gray-alpha.png"><img src="palette.png"><img
src="palette-alpha.png"><img id="photo" loading="eager" alt="JPEG" width="32" src="photo.JPEG"><img
src="short.jpg" id="short" alt="invalid"><img id="broken" src="bad.svg" alt="fallback"><p id="done">Ready</p></body>"""


def check_pixels(path, probes):
    width, _, pixels = read_png(path)
    errors = []
    for x, y, color in probes:
        start = 3 * (width * y + x)
        actual = pixels[start:start + 3]
        if max(abs(a - b) for a, b in zip(actual, bytes.fromhex(color))) > 9:
            errors.append(f"{path.stem} ({x},{y}) #{actual.hex()}, expected #{color}")
    if errors:
        raise AssertionError(", ".join(errors))


class Site(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def send(self, body, code=200, mime="text/html"):
        self.send_response(code)
        self.send_header("Content-Type", mime)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        requests.append(self.path)
        if self.path == "/api":
            self.send(b'{"value":"GET"}', mime="application/json")
        elif self.path == "/redirect":
            self.send_response(302)
            self.send_header("Location", "/dir/home")
            self.end_headers()
        elif self.path == "/dir/home":
            self.send(b'<link rel="StyleSheet" href="style.css"><body>'
                      b'<p id="title">Remote</p><p id="link"><a href="second">More</a></p>'
                      b'<img src="/image.png" width="12" height="12">'
                      b'<script>window.first="inline"</script><script src="client.js"></script>'
                      b'<script>runPage(first)</script></body>')
        elif self.path == "/dir/client.js":
            self.send(b"""async function runPage(prefix) {
                const title = document.getElementById("title");
                if (navigator.languages[0] !== "ru") throw Error("language");
                title.insertAdjacentHTML("afterend", '<p id="added" lang="ru">Added</p>');
                document.body.prepend(document.getElementById("added"));
                const reply = await fetch('/api');
                const result = await reply.json();
                title.textContent = prefix + result.value + typeof window.TelaOS;
                title.addEventListener("click", () => { title.textContent = 'Clicked'; });
            }""", mime="text/javascript")
        elif self.path == "/policy":
            page = """
              <p id="result">start</p><p id="relay">closed</p>
              <script src="PEER/other.js"></script>
              <script>
                window.onmessage = event => document.getElementById("relay").textContent = event.data;
                (async () => {
                  const output = document.getElementById('result');
                  let value = window.peer || 'isolated';
                  for (const path of ['allow', 'all', 'wrong', 'duplicate', 'missing']) {
                    try {
                      const response = await fetch('PEER/' + path);
                      value += await response.text();
                    } catch (_) { value += '-'; }
                  }
                  if (location.origin === 'ORIGIN') output.textContent = value;
                  if (window.TelaOS) TelaOS.postMessage("ready");
                })();
              </script>"""
            self.send(page.replace("PEER", peer).replace("ORIGIN", origin).encode())
        elif self.path in ("/other.js", "/allow", "/all", "/wrong", "/duplicate"):
            self.send_response(200)
            self.send_header("Content-Type", "text/javascript" if self.path == "/other.js" else "text/plain")
            allowed = {"/wrong": "https://example.org", "/all": "*"}
            self.send_header("Access-Control-Allow-Origin", allowed.get(self.path, self.headers.get("Origin", "none")))
            if self.path == "/duplicate":
                self.send_header("Access-Control-Allow-Origin", "*")
            self.end_headers()
            self.wfile.write(b'window.peer="peer"' if self.path == "/other.js" else b'Y')
        elif self.path == "/dir/style.css":
            self.send(b'#title{width:123px}', mime="text/css")
        elif self.path == "/art.svg?v=2":
            self.send(ART, mime="image/svg+xml")
        elif self.path == "/bad.svg":
            self.send(BAD_SVG, mime="image/svg+xml")
        elif self.path in ("/photo.JPEG", "/short.jpg"):
            self.send(JPEG if self.path == "/photo.JPEG" else JPEG[:60], mime="image/jpeg")
        elif self.path == "/centered":
            self.send(b'<body style="margin:16px auto;padding:32px;border:1px solid;width:90%">'
                      b'<table id="center" style="margin:30px auto"><tr><td><span>Some text above</span>'
                      b'<p><a href="/"><img id="inside" src="gray.png" width="120"></a></table></body>')
        elif self.path == "/large-logo":
            self.send(b'<body style="margin:0"><img id="logo" src="/logo.png" width="120"></body>')
        elif self.path == "/logo.png":
            row = b"\xff\0\0\xff" * 523 + b"\0\0\xff\xff" * 523
            self.send(png(6, row, width=1046, height=689), mime="image/png")
        elif self.path == "/lazy":
            self.send(b'<body style="margin:0"><p id="start">Ready</p><div style="height:850px">Gap</div>'
                      b'<img id="bottom" loading="lazy" src="/later.png" width="100" height="100">'
                      b'<p id="tail">End</p></body>')
        elif self.path == "/later.png":
            self.send(PNGS["rgb.png"], mime="image/png")
        elif self.path == "/responsive":
            self.send(b'<style>.logo{width:48px;height:32px}</style><body style="margin:0">'
                      b'<picture><source media="(min-width:800px)" srcset="not-wide.png">'
                      b'<source type="image/webp" srcset="no.webp">'
                      b'<source srcset="gray.png 2x, palette.png 1x">'
                      b'<img id="icon" class="logo" src="not-fallback.png"></picture>'
                      b'<img id="orange" sizes="(max-width:500px) 25vw, 480px" '
                      b'srcset="not-small.png 60w, rgb.png 128w, not-large.png 400w" width="32">'
                      b'<p id="end">Ready</p></body>')
        elif self.path == "/pictures":
            images = '<div style="height:600px">Gap</div>' + "".join(f'<img src="/extra{i}">' for i in range(18))
            aliases = '<img src="/photo.JPEG#same"><img src="photo.JPEG">'
            style = '<link rel="stylesheet" href="/late.css">'
            self.send(PICTURES.replace("</body>", aliases + images + style + "</body>").encode())
        elif self.path == "/late.css":
            self.send(b"#done {width:101px}", mime="text/css")
        elif self.path.startswith("/extra"):
            self.send(PNGS["gray.png"], mime="image/png")
        elif self.path[1:] in PNGS:
            self.send(PNGS[self.path[1:]], mime="image/png")
        elif self.path == "/image.png":
            self.send(base64.b64decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII="), mime="image/png")
        elif self.path == "/dir/second":
            self.send(b'<p id="next">Next</p>')
        elif self.path == "/large":
            self.send(b'x' * 262145)
        else:
            self.send(b'missing', 404)

    def do_POST(self):
        requests.append(self.path)
        self.send(self.rfile.read(int(self.headers['Content-Length'])), 201, "text/plain")


def check(path, content, steps, extra=()):
    if content is not None:
        path.write_text(content.replace("ORIGIN", origin), encoding="utf-8")
        source = path
    else:
        source = Path(__file__).resolve().parents[2] / "data/apps/web/web.bax"
    script = path.with_suffix(".sim")
    script.write_text(steps.replace("; ", "\n") + "\nshot page\nquit\n", encoding="utf-8")
    result = subprocess.run([exe, "--ephemeral", *extra, "--open", source, "--screen", "480x480",
                             "--script", script, "--out", path.parent / path.stem],
                            env=dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software",
                                     NO_PROXY="127.0.0.1", no_proxy="127.0.0.1"),
                            capture_output=True, timeout=22)
    if result.returncode:
        print(requests)
        print((result.stdout + result.stderr).decode("utf-8", "replace")[-2300:])
        raise RuntimeError(f"{path.name} exited with {result.returncode}")


if __name__ == "__main__":
    exe, js = sys.argv[1:3]
    jpeg = sys.argv[3:4] != ["OFF"]
    photo_check = ":h 32" if jpeg else "JPEG"
    with ExitStack() as cleanup:
        site = cleanup.enter_context(ThreadingHTTPServer(("127.0.0.1", 0), Site))
        tmp = cleanup.enter_context(tempfile.TemporaryDirectory())
        origin = "http://127.0.0.1:%d" % site.server_port
        threading.Thread(target=site.serve_forever, daemon=True).start()
        cleanup.callback(site.shutdown)
        second = cleanup.enter_context(ThreadingHTTPServer(("127.0.0.1", 0), Site))
        peer = "http://127.0.0.1:%d" % second.server_port
        threading.Thread(target=second.serve_forever, daemon=True).start()
        cleanup.callback(second.shutdown)
        folder = Path(tmp)
        # Many short links keep both Action objects and flow registry nodes alive.
        links = ''.join(f'<div><a href="#end">Link {i}</a></div>' for i in range(420))
        check(folder / "links.html", '<body>' + links + '<div id="end">End</div></body>',
              "expect @end :h 1..100; tree links")
        memory = json.loads((folder / "links/links.json").read_text(encoding="utf-8"))["mem"]
        if memory.get("runtime") != "native":
            if memory["dram"]["min_free"] < 32000 or any(memory[k]["failed"] for k in ("dram", "psram")):
                raise AssertionError(memory)
        for name, data in PNGS.items():
            (folder / name).write_bytes(data)
        check(folder / "palette.html", '<html style="color-scheme:light dark"><style>'
              'html{background:light-dark(#eee,#222)}.hero{background-color:#eee;height:52px;'
              'background-image:linear-gradient(rgba(0,0,0,.5),rgba(0,0,0,.5)),url(ignored.png)}'
              '</style><body style="margin:0"><div class="hero">Header</div>Dark</body></html>', "wait 50")
        check_pixels(folder / "palette/page.png", [(350, 22, "777777"), (350, 88, "222222")])
        check(folder / "old.html", '<body bgcolor="#001122" text="#00ff00" link="red">'
              'Hello <a href="/">World</a></body>', "wait 50")
        old = folder / "old/page.png"
        check_pixels(old, [(350, 250, "001122")])
        _, _, pixels = read_png(old)
        top = pixels[:480*60*3]
        for c in (0, 1):
            if max(top[c::3]) < 200:
                raise AssertionError("Missing HTML body text or link color")
        check(folder / "override.html", '<body bgcolor="red" style="background:light-dark(blue,black)">'
              'Light default</body>', "wait 50")
        check_pixels(folder / "override/page.png", [(250, 210, "0000ff")])
        check(folder / "mask.html", '<body style="margin:0;background:white">'
              '<svg id="large" width="600" height="160" viewBox="0 0 600 160">'
              '<mask id="fade"><linearGradient id="t"><stop offset="0" stop-color="white"/>'
              '<stop offset="1" stop-color="black"/></linearGradient>'
              '<rect width="400" height="160" fill="url(#t)"/></mask>'
              '<rect width="600" height="160" mask="url(#fade)" fill="blue"/></svg></body>',
              "expect @large :w 600; expect @large :h 160")
        check_pixels(folder / "mask/page.png", [(8, 60, "0505ff"), (200, 60, "8080ff"),
                                                (435, 60, "ffffff")])
        # Empty clearing divs must not consume a growing column. A sticky
        # header stays before it even with a positive stacking order.
        check(folder / "columns.html", '<html lang="en-US"><style>body:lang(en){margin:0 10%}'
              'header{height:30px;background:red;position:sticky;z-index:5}'
              'input:not(:checked) ~ .drawer{left:-160px}</style><body>'
              '<header id="head"></header><div style="display:flex">'
              '<div id="article" style="flex:1;background:lime;height:40px"></div>'
              '<div hidden style="width:80px"></div><div></div></div>'
              '<input type="checkbox" style="display:none">'
              '<div class="drawer" style="position:fixed;top:0;width:80px;height:80px;background:blue"></div>'
              '<div style="width:300px;height:40px;position:fixed;top:0;left:0;background:red;'
              'transform:translateX(calc(-100% - 10px))"></div>'
              '</body></html>', "expect @head :y 0; expect @article :w 384; expect @article :x 0")
        check_pixels(folder / "columns/page.png", [(20, 10, "ffffff"), (55, 10, "ff0000"), (60, 42, "00ff00")])
        # A fixed bar can sit entirely outside the body's normal 24px paint allowance.
        check(folder / "fixed.html", '<style>body{margin:48px 36px}</style>'
              '<body><div style="position:fixed;top:0;inset-inline-start:0;'
              'height:40px;width:100%;background:red"></div></body>', "")
        check_pixels(folder / "fixed/page.png", [(1, 1, "ff0000"), (478, 35, "ff0000"), (50, 42, "ffffff")])
        check(folder / "menu.html", '<style>body,ul,p{margin:0;padding:0}'
              'li{display:inline}li a{display:inline-block;width:90px;height:30px;background:red}'
              'li+li a{background:lime}p a{position:fixed;top:-200px}'
              '@supports selector(:target){#nav{background:blue}}#nav:target{background:red}</style>'
              '<body><p><a href="#nav">Skip</a></p><ul id="nav">'
              '<li><a href="#nav">One</a></li><li><a href="#nav">Two</a></li></ul></body>',
              "expect @nav :y 0; expect @nav :h 30")
        check_pixels(folder / "menu/page.png", [(75, 12, "ff0000"), (160, 12, "00ff00"),
                                                (260, 12, "0000ff")])
        check(folder / "cells.html", '<body style="margin:0"><table style="border-spacing:0">'
              '<tr><td style="background:red"><p>one<td style="background:lime"><b>Second</b></td>'
              '<br><td style="background:blue">Third</td></tr></table></body>', 'wait 30')
        check_pixels(folder / "cells/page.png", [(5, 3, "ffffff"), (5, 21, "ff0000"), (62, 21, "00ff00"),
                                                  (122, 21, "0000ff")])
        check(folder / "tracks.html", '<body style="margin:0"><div style="display:grid;'
              'grid-template-columns:3fr minmax(100px, 1fr);column-gap:16px">'
              '<div id="left" style="grid-column:1/2;height:60px;background:red"></div>'
              '<div id="wide" style="grid-column:1/3;height:20px;background:blue"></div>'
              '<div id="right" style="grid-column:2/3;grid-row:1/2;height:40px;background:lime"></div>'
              '</div></body>', 'expect @left :w 348; expect @right :w 116; expect @wide :y 60')
        check_pixels(folder / "tracks/page.png", [(310, 5, "ff0000"), (435, 10, "00ff00"), (400, 70, "0000ff")])
        (folder / "tall.svg").write_text('<svg width="20" height="100" viewBox="0 0 20 100">'
                                         '<rect width="20" height="20" fill="red"/></svg>', encoding="utf-8")
        check(folder / "cover.html", '<body style="margin:0"><a href="#icon">\n<img src="tall.svg" '
              'style="width:100%;max-width:80px;height:80px;object-fit:cover;object-position:50% 0">\n</a>'
              '<svg id="icon" width="600" height="300" viewBox="0 0 600 300" '
              'style="width:min(100%,calc(clamp(80px,25vw,140px) * 2/1));height:auto">'
              '<rect width="600" height="300" fill="blue"/></svg></body>',
              'expect @icon :w 240; expect @icon :h 120')
        check_pixels(folder / "cover/page.png", [(6, 12, "ff0000"), (68, 66, "ff0000"), (218, 130, "0000ff")])
        check(folder / "empty.html", '<body><label id="menu"><span class="icon"></span></label></body>',
              'expect @menu ""')
        check(folder / "hidden.html", '<style>.box span{display:none}.skip{position:absolute;left:-1000px}'
              '</style><body style="margin:0"><a class="skip" href="#next">Skip</a>'
              '<div class="box"><p id="caption" style="margin:0">Before<span><b>omit</b></span>After</p>'
              '</div></body>', 'expect @caption BeforeAfter; expect @caption :y 0')
        check(folder / "clip.html", '<body style="margin:0"><h1 style="height:40px;margin:0;background:blue">'
              '<span style="display:none">Logo</span></h1>'
              '<a style="position:absolute;top:0;left:0;background:red;clip:rect(0 0 0 0)" href="/">Skip</a>'
              '<div id="next" style="height:10px;background:lime"></div></body>', "expect @next :y 40")
        check_pixels(folder / "clip/page.png", [(8, 8, "0000ff"), (25, 45, "00ff00")])
        # Pure HTML wrappers must keep their children in the document flow.
        check(folder / "wrappers.html", '<body style="margin:0">'
              '<div><div><div id="stripe" style="height:25px;background:red"></div>'
              '<div id="band" style="height:32px;background:blue">Next</div></div></div>'
              '<div style="background:lime;height:8px"></div></body>',
              "expect @stripe :w 480; expect @band :w 480; expect @band :y 25")
        check_pixels(folder / "wrappers/page.png", [(350, 12, "ff0000"), (350, 40, "0000ff"),
                                                   (350, 61, "00ff00")])
        (folder / "wide.png").write_bytes(png(6, b"\xff\0\0\xff"*525 + b"\0\xff\0\xff"*525,
                                                width=1050, height=350))
        check(folder / "wide.html", '<body style="margin:0"><img id="wide" width="120" src="wide.png"></body>',
              "expect @wide :h 40")
        check_pixels(folder / "wide/page.png", [(5, 15, "ff0000"), (98, 15, "00ff00")])
        (folder / "units.svg").write_bytes(b'<svg width="25.4mm" height="36pt" viewBox="0 0 96 48">'
            b'<!--' + b' ' * 33000 + b'--><defs><clipPath id="cut"><path d="M0 0H44V48H0Z"/>'
            b'</clipPath><path id="box" d="M0 0H44V48H0Z"/><mask id="m" fill="white">'
            b'<use href="#box" x="8"/></mask><g id="part"><rect width="92" height="48"/></g></defs>'
            b'<g transform="translate(4 0)" clip-path="url(#cut)" mask="url(#m)">'
            b'<use xlink:href="#part" fill="red" x="2"/></g></svg>')
        check(folder / "units.html", '<body style="margin:0;background:#0000ff">'
              '<img id="u" alt="missing" src="units.svg"></body>', "expect @u :w 96; expect @u :h 48")
        check_pixels(folder / "units/page.png", [(9, 24, "0000ff"), (13, 24, "ff0000"), (46, 24, "ff0000"), (50, 24, "0000ff")])
        (folder / "tile.svg").write_text('<svg width="12" height="12">'
            '<rect x="1" y="1" width="10" height="10" fill="red"/></svg>', encoding="utf-8")
        tiles = ''.join(f'<img id="t{i}" width="116" height="116" src="tile.svg">' for i in range(12))
        check(folder / "tiles.html", '<body style="margin:0;background:white">' + tiles + '</body>',
              "expect @t11 :w 116; expect @t11 :h 116")
        check_pixels(folder / "tiles/page.png", [(20, 20, "ff0000"), (370, 265, "ff0000"),
                                                (438, 315, "ff0000"), (460, 315, "ffffff")])
        (folder / "logo.svg").write_text('<svg width="5in" height="5in" viewBox="0 0 20 20">'
            '<rect width="20" height="20" fill="blue"/></svg>', encoding="utf-8")
        check(folder / "logo.html", '<style>.box{display:block;width:clamp(60px,40px + 6.25vw,120px)}'
              'img{max-inline-size:100%;block-size:auto}</style><body style="margin:0">'
              '<span class="box"><img id="logo" src="logo.svg"><img id="small" src="tile.svg"></span></body>',
              "expect @logo :w 70; expect @logo :h 70; expect @small :w 12")
        check_pixels(folder / "logo/page.png", [(12, 12, "0000ff"), (96, 12, "ffffff")])
        check(folder / "auto-wrapper.html", '<style>img{width:75%;height:75%}</style>'
              '<body style="margin:0"><header><div><div style="float:left">'
              '<a href="/"><img id="relative" src="logo.svg"></a></div></div></header></body>',
              "expect @relative :w 360; expect @relative :h 360")
        check(folder / "padded.html", '<style>img{width:75%;height:75%}</style>'
              '<body style="margin:0"><header style="padding:0 24px"><div><a href="/">'
              '<img id="padded" src="logo.svg"></a></div></header></body>',
              "expect @padded :w 324; expect @padded :h 360")
        check(folder / "linked.html", '<body style="margin:0"><a href="/">'
              '<img style="margin:2px" src="tile.svg"></a><div id="after">After</div></body>',
              "expect @after :y 16")
        check(folder / "bounded.html", '<style>img{max-height:100%}</style><body style="margin:0">'
              '<div style="height:100px"></div><div style="position:relative;height:90px">'
              '<div style="position:absolute;top:-80px;left:0;height:60px">'
              '<a href="/"><img id="tall" src="logo.svg"></a><img id="tiny" src="tile.svg">'
              '</div></div></body>', "expect @tall :h 60; expect @tall :w 60; expect @tiny :h 12")
        check_pixels(folder / "bounded/page.png", [(12, 32, "0000ff"), (12, 90, "ffffff")])
        check(folder / "nav.html", '<style>body,ul{margin:0;padding:0}ul{display:flex;flex-wrap:wrap;'
              'padding-inline:20px}li{flex-basis:100%;height:44px;border-block-end:solid 2px red}'
              '.hint:not(:focus):not(:active){clip-path:inset(50%)}'
              '.avatar{inline-size:32px;block-size:32px}.avatar img{block-size:100%;inline-size:100%}'
              '</style><body><ul><li id="row"><a href="/">Menu<span class="hint">Hidden</span></a></li>'
              '<li id="next"><span class="avatar"><img id="icon" src="logo.svg"></span></li></ul></body>',
              "expect @row :w 440; expect @next :y 46; expect @icon :h 32; expect @icon :w 32; tree nav")
        check_pixels(folder / "nav/page.png", [(32, 45, "ff0000"), (472, 45, "ffffff")])
        if 'Hidden' in (folder / "nav/nav.json").read_text(encoding="utf-8"):
            raise AssertionError("Clipped helper text leaked into menu")
        encoded = base64.b64encode(png(6, bytes.fromhex("00ff00ff") * 24)).decode()
        (folder / "badge.svg").write_text(
            '<svg width="96" height="48" viewBox="0 0 96 48" preserveAspectRatio="xMidYMid">'
            '<defs><style>.word{fill:#ff0000;font-size:24px}</style>'
            '<image id="icon" width="24" height="16" href="data:image/png;base64,' + encoded + '"/>'
            '<symbol id="mark"><rect x="28" width="10" height="12" fill="blue"/></symbol></defs>'
            '<use href="#icon" x="4" y="12"/><use href="#mark" y="12"/>'
            '<text class="word" transform="translate(52 32) rotate(-12)">A</text></svg>', encoding="utf-8")
        check(folder / "badge.html", '<body style="margin:0;background:white"><img id="b" src="badge.svg">'
              '</body>', "expect @b :w 96; expect @b :h 48")
        badge = folder / "badge/page.png"
        check_pixels(badge, [(8, 15, "00ff00"), (35, 18, "0000ff"), (41, 18, "ffffff")])
        width, _, pixels = read_png(badge)
        red = sum(pixels[p] > 200 and pixels[p+1] < 100 and pixels[p+2] < 100
                  for y in range(48) for x in range(44, 96) for p in [3*(y*width+x)])
        if red < 8:
            raise AssertionError("SVG text missing or stylesheet ignored")
        for href in ("#loop", "ORIGIN/external.svg"):
            check(folder / "loop.html", '<body><svg id="loop" width="24" height="24">'
                  '<defs><g id="loop"><use href="#loop"/></g></defs><use href="' + href + '"/></svg>'
                  '</body>', 'expect @loop "[svg]"')
        if "/external.svg" in requests:
            raise AssertionError("external SVG subrequest")
        if jpeg and sys.argv[4:5] != ["OFF"]:
            for name in ("progressive.jpg", "large.jpg"):
                path = Path(__file__).parent / "fixtures" / "web" / name
                (folder / name).write_bytes(path.read_bytes())
            check(folder / "photos.html", '<body style="margin:0"><img id="p" src="progressive.jpg" '
                  'width="64" alt="progressive"><img id="l" src="large.jpg" width="162" alt="big"></body>',
                  "expect @p :h 32; expect @l :h 100")
            check_pixels(folder / "photos/page.png", [(8, 84, "ff0000"), (50, 84, "00ff00"),
                                                      (80, 84, "ff0000"), (210, 84, "00ff00")])
        (folder / "photo.JPEG").write_bytes(JPEG)
        (folder / "short.jpg").write_bytes(JPEG[:60])
        (folder / "art.svg").write_bytes(ART)
        (folder / "bad.svg").write_bytes(BAD_SVG)
        check(folder / "local.html", PICTURES, "waitfor @done Ready 5000; expect @png :w 72; expect @narrow :h 8; "
              f"expect @art :h 48; expect @broken fallback; expect @photo {photo_check}; expect @short invalid",
              ("--color-depth", "16"))
        lazy = """<app title="Scroll"><ui default="/main"><page id="main">
            <webview id="a" w="100%" h="100%" network="true" src="ORIGIN/lazy"/>
          </page></ui></app>"""
        check(folder / "large.bax", lazy.replace("ORIGIN/lazy", "ORIGIN/large-logo"),
              "waitfor @a::logo :image 5000; wait 50; tree logo")
        check_pixels(folder / "large/page.png", [(10, 20, "ff0000"), (98, 20, "0000ff")])
        memory = json.loads((folder / "large/logo.json").read_text(encoding="utf-8"))["mem"]
        if memory.get("runtime") != "native" and memory["psram"]["min_free"] < 1024 * 1024:
            raise AssertionError(memory)
        check(folder / "centered.bax", lazy.replace("ORIGIN/lazy", "ORIGIN/centered"),
              "waitfor @a::inside :visible 5000; expect @a::inside :w 120")
        ready = "waitfor @a::start Ready 5000; wait 150"
        check(folder / "above.bax", lazy, ready)
        if "/later.png" in requests:
            raise AssertionError("Offscreen image was fetched before scrolling")
        show = "; scroll @a::bottom; waitfor @a::bottom :image 5000; wait 50"
        check(folder / "below.bax", lazy, ready + show)
        if requests.count("/later.png") != 1:
            raise AssertionError(requests)
        check_pixels(folder / "below/page.png", [(5, 385, "ff8000"), (94, 470, "ff8000")])
        check(folder / "again.bax", lazy, ready + show + "; scroll @a::start; wait 250" + show)
        if requests.count("/later.png") != 3:
            raise AssertionError("Offscreen image was not released and loaded again")
        check_pixels(folder / "again/page.png", [(35, 430, "ff8000")])
        check(folder / "responsive.bax", """
          <app title="Sources"><ui default="/main"><page id="main">
            <webview id="a" w="100%" h="100%" network="true" src="ORIGIN/responsive"/>
          </page></ui></app>""", "waitfor @a::end Ready 5000; expect @a::icon :w 48; expect @a::orange :h 32")
        if requests[requests.index("/responsive")+1:] != ["/palette.png", "/rgb.png"]:
            raise AssertionError(requests)
        check_pixels(folder / "responsive/page.png", [(12, 12, "00ff00"), (60, 12, "ff8000")])
        check(folder / "pictures.bax", """
          <app title="Pictures"><ui default="/main"><page id="main">
            <webview id="a" w="100%" h="100%" network="true" src="ORIGIN/pictures"/>
          </page></ui></app>""", "waitfor @a::done Ready 9000; expect @a::done :w 101; expect @a::png :w 72; expect @a::narrow :h 8; "
          f"expect @a::art :h 48; expect @a::broken fallback; expect @a::photo {photo_check}; expect @a::short invalid")
        images = requests[requests.index("/pictures")+1:]
        if len(images) != 24 or images[0] != "/late.css" or images.count("/photo.JPEG") != 1:
            raise RuntimeError(f"Incorrect resource scheduling: {images}")
        if "/short.jpg" not in images or "/bad.svg" not in images or "/extra12" not in images:
            raise RuntimeError(f"Missing late resources: {images}")
        if requests.count("/art.svg?v=2") != 1 or "/never.js" in requests:
            raise RuntimeError(f"Unexpected image requests: {requests}")
        for name in ("local", "pictures"):
            check_pixels(folder / name / "page.png", [(10, 8, "ff0000"), (35, 25, "00807f"),
                                                      (60, 25, "0000ff"), (10, 40, "ff0000"),
                                                      (95, 10, "857a00"), (119, 10, "00857a"),
                                                      (155, 23, "f7f7ff"), (167, 23, "8585ff"),
                                                      (177, 2, "0000ff"), (192, 40, "ff8000"),
                                                      (216, 40, "808080"), (240, 40, "8080ff"),
                                                      (264, 40, "00ff00"), (288, 40, "00807f")])
            if jpeg:
                check_pixels(folder / name / "page.png", [(316, 29, "ff0000")])
        if js == "ON":
            check(folder / "fetch.html", """
              <p id="result">start</p><script>
              (async () => {
                const a = await fetch("ORIGIN/api");
                const b = await fetch("ORIGIN/echo", {method:"POST",body:"posted"});
                const c = await fetch("ORIGIN/missing");
                if (!a.ok || b.status !== 201 || c.ok || c.status !== 404) return;
                const text = (await a.json()).value + await b.text();
                try { await fetch("file:///local"); } catch (e) {
                  document.getElementById("result").textContent = text;
                }
              })().catch(console.error);
              </script>""", "waitfor @result GETposted 5000")
        check(folder / "net.bax", """
          <app title="HTTP"><ui default="/main"><page id="main">
            <label id="status" w="100%" h="10%">Lua</label>
            <webview id="a" y="12%" w="100%" h="70%" network="true" src="ORIGIN/redirect"/>
            <button id="large" y="84%" w="50%" h="14%" onclick="large">Large</button>
          </page></ui><script>
          local status = document.getElementById("status")
          assert(net.connected("http") and not net.connected())
          net.fetch({url="ORIGIN/api",format="json"},function(r) status.textContent = r.body.value end)
          webview.on("a",function(event,value)
            if event == "error" then status.textContent = "failed" end
          end)
          function large() webview.load("a","ORIGIN/large") end
          </script></app>""", "waitfor @status GET 5000; waitfor @a::title Remote 5000; expect @a::title :w 123; "
          "tap @a::link; waitfor @a::next Next 5000; tap @large; "
          "waitfor @status failed 5000; expect @a::next Next")
        if "/dir/client.js" in requests:
            raise RuntimeError("Static WebView fetched scripts")
        expected = "inlineGETundefined" if js == "ON" else "Remote"
        click = "expect @one::added Added; tap @one::title; wait 250; expect @one::title Clicked; " if js == "ON" else ""
        check(folder / "browser.bax", None,
              'waitfor @one::heading "TelaOS Web" 5000; '
              f"text @url {origin}/redirect; tap @go; waitfor @one::title {expected} 5000; {click}"
              "tap @tab2; wait 200; expect @two::heading \"TelaOS Web\"; "
              "tap @tab1; wait 200; expect @one :visible; tap @recent; wait 250; "
              f"tap @list::row1; waitfor @go :visible 5000; waitfor @one::title {expected} 5000")
        if requests.count("/dir/client.js") != (2 if js == "ON" else 0):
            raise RuntimeError(f"Incorrect script load count: {requests}")
        if js == "ON":
            fixture = """
              <app title="Policy"><ui default="/main"><page id="main">
                <webview id="frame" w="100%" h="100%" src="ORIGIN/policy" network="true"
                         javascript="true" GRANTS/>
              </page></ui><script>
                webview.on("frame",function(event, value)
                  if event == "message" and value == "ready" then webview.postMessage("frame","ack") end
                end)
              </script></app>"""
            start = len(requests)
            check(folder / "restricted.bax", fixture.replace("GRANTS", 'bridge-origin="https://example.org"'),
                  "waitfor @frame::result isolated----- 5000; expect @frame::relay closed")
            if requests[start:] != ["/policy"]:
                raise RuntimeError(f"Unapproved LAN traffic: {requests[start:]}")
            grants = 'local-network="true" bridge-origin="ORIGIN"'
            # This page awaits five separate responses in order, then exchanges a message
            # with Lua. The local servers use real time while the robot runs on virtual time.
            start = len(requests)
            check(folder / "granted.bax", fixture.replace("GRANTS", grants),
                  "waitfor @frame::result peerYY--- 5000; waitfor @frame::relay ack 5000")
            expected = ["/policy", "/other.js", "/allow", "/all", "/wrong", "/duplicate", "/missing"]
            if requests[start:] != expected:
                raise RuntimeError(f"Incomplete policy check: {requests[start:]}")
        if "/image.png" not in requests:
            raise RuntimeError("Missing PNG fetch")
        print("HTTP passed", requests)
