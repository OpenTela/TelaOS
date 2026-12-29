"""Capture static HTML once, replay identical pages in Chromium and a real TelaOS WebView."""
import argparse
import codecs
from email.message import Message
from contextlib import ExitStack
from collections import Counter
import concurrent.futures
import hashlib
import html
from html.parser import HTMLParser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import threading
import time
from urllib.parse import urljoin, urlsplit, urldefrag
import urllib.request

from sim_screens import read_png
from web_geometry import MEASURE, compare_geometry

SITES = Path(__file__).with_name("web_sites.txt")
LIMIT = 256 * 1024
SIZE = 480
VIEWPORT = [SIZE, SIZE, 1, "dark"]
DEFAULT_THRESHOLD = 3


class SameHost(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        if urlsplit(newurl)[:2] != urlsplit(req.full_url)[:2]:
            raise ValueError("redirect to another origin")
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def fetch(url, limit):
    req = urllib.request.Request(url, headers={"User-Agent": "TelaOS-Web-compat/1.0 (+https://github.com/OpenTela/TelaOS)"})
    with urllib.request.build_opener(SameHost()).open(req, timeout=9) as response:
        data = response.read(limit + 1)
        if len(data) > limit:
            raise ValueError("size limit")
        return response.geturl(), response.headers.get_content_type(), response.headers.get_content_charset(), data


class MetaCharset(HTMLParser):
    """Read encoding declarations before Snapshot drops the meta elements."""
    encoding = None

    def handle_starttag(self, tag, attrs):
        if tag != "meta" or self.encoding:
            return
        attrs = {key: value or "" for key, value in attrs}
        name = attrs.get("charset")
        if not name and attrs.get("http-equiv", "").strip().lower() == "content-type":
            header = Message()
            header["Content-Type"] = attrs.get("content", "")
            name = header.get_content_charset()
        if not name:
            return
        try:
            codec = codecs.lookup(name.strip()).name
        except (ValueError, LookupError):
            return
        # A document can name a web character set, never a Python transform.
        if re.fullmatch(r"utf-8|ascii|cp125[0-8]|iso8859-[0-9]+|koi8-[ru]|gb18030|gbk|"
                        r"big5|shift_jis|euc_jp|euc_kr|iso2022_jp|mac-roman", codec):
            self.encoding = codec


def decode_html(data, charset):
    if data.startswith(codecs.BOM_UTF8):
        return data.decode("utf-8-sig", "replace")
    if data.startswith((codecs.BOM_UTF16_LE, codecs.BOM_UTF16_BE)):
        return data.decode("utf-16", "replace")
    if not charset:
        head = MetaCharset()
        head.feed(data[:1024].decode("latin-1"))
        charset = head.encoding
    charset = codecs.lookup(charset or "utf-8").name
    if charset in ("ascii", "iso8859-1"):
        charset = "cp1252"
    return data.decode(charset, "replace")


class Snapshot(HTMLParser):
    """Preserve text and layout, replace image and stylesheet addresses by local routes."""
    def __init__(self, base):
        super().__init__(convert_charrefs=False)
        self.base = base
        self.links = {}
        self.parts = []
        self.script = False

    def asset(self, ref):
        url = urldefrag(urljoin(self.base, ref))[0]
        if urlsplit(url)[:2] != urlsplit(self.base)[:2]:
            return None
        if url not in self.links and len(self.links) >= 96:
            return None
        return self.links.setdefault(url, f"r{len(self.links)}")

    def handle_decl(self, decl):
        if decl.lower().startswith("doctype html"):
            self.parts.append("<!doctype html>")

    def handle_starttag(self, tag, attrs):
        if tag == "script":
            self.script = True
        if self.script or tag in ("base", "meta", "iframe", "embed", "object"):
            return
        attrs = dict(attrs)
        if tag == "link" and (attrs.get("rel") or "").lower() != "stylesheet":
            return
        key = {"img": "src", "link": "href"}.get(tag)
        if key and attrs.get(key):
            route = self.asset(attrs[key])
            if route:
                attrs[key] = route
            else:
                attrs.pop(key)
        if tag in ("img", "source") and attrs.get("srcset"):
            candidates = []
            for part in attrs["srcset"].split(","):
                fields = part.split()
                if not fields or len(fields) > 2:
                    continue
                route = self.asset(fields[0])
                if route:
                    candidates.append(" ".join([route] + fields[1:]))
            attrs["srcset"] = ", ".join(candidates)
        if tag == "source":
            attrs.pop("src", None)
        self.parts.append("<" + tag)
        for k, v in attrs.items():
            if k.startswith("on") or k in ("srcdoc", "ping", "action", "poster"):
                continue
            self.parts.append(" " + k + ("" if v is None else '="' + html.escape(v, quote=True) + '"'))
        self.parts.append(">")

    def handle_startendtag(self, tag, attrs):
        self.handle_starttag(tag, attrs)
        if tag not in ("img", "input", "link", "meta", "br", "hr", "source"):
            self.handle_endtag(tag)

    def handle_endtag(self, tag):
        if tag == "script":
            self.script = False
        elif tag not in ("iframe", "object"):
            self.parts.append("</" + tag + ">")

    def handle_data(self, data):
        if not self.script:
            self.parts.append(data)

    def handle_entityref(self, name):
        self.parts.append(f"&{name};")

    def handle_charref(self, name):
        self.parts.append(f"&#{name};")


def capture(item):
    folder, url = item
    folder.mkdir(parents=True, exist_ok=True)
    metadata = folder / "site.json"
    if metadata.exists() and json.loads(metadata.read_text("utf-8"))["url"] == url:
        return
    record = {"url": url, "resources": {}}
    try:
        base, mime, charset, data = fetch(url, LIMIT)
        if mime != "text/html":
            raise ValueError(mime)
        parser = Snapshot(base)
        parser.feed(decode_html(data, charset))
        parser.close()
        page = "".join(parser.parts).encode()
        if len(page) > LIMIT:
            raise ValueError("snapshot size limit")
        (folder / "index.html").write_bytes(page)
        record["sha256"] = hashlib.sha256(page).hexdigest()
        remaining = 2 * LIMIT
        for address, name in parser.links.items():
            if not remaining:
                break
            try:
                _, mime, _, body = fetch(address, min(remaining, LIMIT))
                if mime not in ("text/css", "image/jpeg", "image/svg+xml", "image/png"):
                    record.setdefault("skipped", {})[name] = mime
                    continue
                (folder / name).write_bytes(body)
                remaining -= len(body)
                record["resources"][name] = {"mime": mime, "sha256": hashlib.sha256(body).hexdigest()}
            except (OSError, ValueError) as e:
                record.setdefault("skipped", {})[name] = str(e)
        record["references"] = len(parser.links)
    except (OSError, ValueError, LookupError) as e:
        record["error"] = str(e)
    metadata.write_text(json.dumps(record, indent=2), encoding="utf-8")
    print(folder.name, url, record.get("error", len(record["resources"])), flush=True)


def collect(root):
    urls = SITES.read_text("utf-8").splitlines()
    with concurrent.futures.ThreadPoolExecutor(5) as pool:
        list(pool.map(capture, [(root / f"{index:02}", url) for index, url in enumerate(urls, 1)]))


class Replay(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        item = self.server.files.get(self.path)
        if item is None:
            self.send_error(404)
            return
        mime, data = item
        self.server.hits.append(self.path)
        self.send_response(200)
        self.send_header("Content-Type", mime)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Content-Security-Policy", "default-src 'none'; img-src 'self'; style-src 'self' 'unsafe-inline'; base-uri 'none'")
        self.end_headers()
        self.wfile.write(data)


APP = """<app title="Test"><ui default="/main"><page id="main">
<label id="status" w="1" h="1">start</label>
<webview id="frame" w="100%" h="100%" network="true" src="URL"/>
</page></ui><script>
webview.on("frame",function(event,value)
    if event=="load" or event=="error" then
        document.getElementById("status").textContent=event
    end
end)
</script></app>"""


def compare(a, b):
    w, h, first = read_png(a)
    x, y, second = read_png(b)
    if (w, h) != (SIZE, SIZE) or (x, y) != (w, h):
        raise ValueError(f"size mismatch {w}x{h} / {x}x{y}")
    delta = bytes(abs(i-j) for i, j in zip(first, second))
    changed = sum(max(rgb) > 32 for rgb in zip(delta[::3], delta[1::3], delta[2::3]))
    return {"diff_pixels": changed, "mae": round(sum(delta)/len(delta), 3), "diff_pct": round(changed*100/(w*h), 2),
            "uniform_tela": first == first[:3]*(w*h), "uniform_chrome": second == second[:3]*(w*h)}


def capture_reference(browser, url, ref):
    page = browser.new_page(viewport={"width": SIZE, "height": SIZE}, device_scale_factor=1, color_scheme="dark")
    try:
        response = page.goto(url, timeout=20000)
        if not response or not response.ok or page.url != url:
            raise ValueError("Chromium failed to load snapshot")
        actual = page.evaluate("""[innerWidth, innerHeight, devicePixelRatio,
            matchMedia('(prefers-color-scheme: dark)').matches ? 'dark' : 'light']""")
        if actual != VIEWPORT:
            raise ValueError(f"unexpected Chromium viewport {actual}")
        page.screenshot(path=ref, timeout=20000)
        return page.evaluate(MEASURE)
    finally:
        page.context.close()


def prepare_replay(folder, site, server, out):
    """Verify all bytes before serving the static copy to either reviewer."""
    files = {"/index.html": ("text/html; charset=utf-8", (folder/"index.html").read_bytes())}
    for key, resource in site["resources"].items():
        if not re.fullmatch(r"r\d+", key):
            raise ValueError("invalid resource name")
        files["/" + key] = (resource["mime"], (folder/key).read_bytes())
    for name, (_, data) in files.items():
        manifest = site if name == "/index.html" else site["resources"][name[1:]]
        if hashlib.sha256(data).hexdigest() != manifest["sha256"]:
            raise ValueError("changed snapshot")
    server.files = files
    server.hits = []
    url = f"http://127.0.0.1:{server.server_port}/index.html"
    app = out / "probe.bax"
    app.write_text(APP.replace("URL", url), encoding="utf-8")
    fingerprint = hashlib.sha256(json.dumps(site["resources"], sort_keys=True).encode()).hexdigest()
    return app, url, fingerprint


def run_probe(exe, app, out, script, *, display=(), timeout=16):
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software",
               NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    with (out/"sim.log").open("wb") as log:
        return subprocess.run([exe, "--ephemeral", "--open", app.resolve(), *display,
                               "--screen", f"{SIZE}x{SIZE}", "--run", script, "--out", out.resolve()],
                              env=env, stdout=log, stderr=subprocess.STDOUT, timeout=timeout)


def run_site(opts, folder, site, server, browser):
    out = opts.out / folder.name
    out.mkdir(parents=True, exist_ok=True)
    app, url, fingerprint = prepare_replay(folder, site, server, out)
    row = {"id": folder.name, "url": site["url"], "sha256": site["sha256"],
           "assets_sha256": fingerprint, "available": len(server.files)-1}
    start = time.monotonic()
    try:
        proc = run_probe(opts.exe, app, out, "waitfor @status load 6500; wait 600; shot tela; tree tela; quit")
    except subprocess.TimeoutExpired:
        proc = None
    row["wall_ms"] = round((time.monotonic()-start)*1000)
    row["served"] = sorted(path[1:] for path in set(server.hits) if path != "/index.html")
    row["loaded"] = len(row["served"])
    if proc is None:
        row["error"] = "load timeout"
    elif proc.returncode:
        row["error"] = f"simulator exit {proc.returncode}"
    else:
        tree = json.loads((out/"tela.json").read_text("utf-8"))
        row.update(virtual_ms=tree["time_ms"], memory=tree["mem"])
    ref = out / "chrome.png"
    if opts.base:
        baseline = opts.base / folder.name
        prev = json.loads((baseline/"result.json").read_text("utf-8"))
        if prev["sha256"] != site["sha256"] or prev["assets_sha256"] != fingerprint:
            raise ValueError("different baseline")
        if prev.get("viewport") != VIEWPORT:
            raise ValueError("unverified viewport, rebuild baseline with --chrome")
        ref.write_bytes((baseline/"chrome.png").read_bytes())
        saved = baseline/"chrome-blocks.json"
        blocks = json.loads(saved.read_text("utf-8")) if saved.exists() else None
    else:
        blocks = capture_reference(browser, url, ref)
    if blocks is not None:
        (out/"chrome-blocks.json").write_text(json.dumps(blocks), encoding="utf-8")
    row["viewport"] = VIEWPORT
    if proc is not None and not proc.returncode:
        row.update(compare(out/"tela.png", ref))
        if blocks is not None:
            geometry = compare_geometry(blocks, tree)
            (out/"geometry.json").write_text(json.dumps(geometry, indent=2, ensure_ascii=False), encoding="utf-8")
            row["matched_blocks"] = geometry["matched"]
            row["reference_blocks"] = geometry["reference"]
    return row


def classify(row, threshold):
    """Use the exact count even if the displayed percentage rounds to the limit."""
    if "diff_pixels" in row:
        row["threshold_pct"] = threshold
        row["above_threshold"] = row["diff_pixels"] * 100 > threshold * SIZE * SIZE
        row["within_goal"] = not (row["above_threshold"] or row.get("uniform_tela") or row.get("uniform_chrome"))


def report(out, rows, threshold):
    """Keep the report local. Only links to captured pixels, never the source markup."""
    good = [row for row in rows if "diff_pct" in row]
    skipped = [row for row in rows if "skipped" in row]
    failed = [row for row in rows if "error" in row]
    uniform = sum(bool(r.get("uniform_tela") or r.get("uniform_chrome")) for r in good)
    major = sum(r["above_threshold"] for r in good)
    passed = sum(r["within_goal"] for r in good)
    modeled = [r["memory"] for r in good if r["memory"].get("runtime") != "native"]
    summary = ""
    if modeled:
        minima = [min(m[heap]["min_free"] for m in modeled) for heap in ("dram", "psram")]
        failures = sum(m[heap]["failed"] for m in modeled for heap in ("dram", "psram"))
        summary = (f"<p>Минимум свободной памяти на модели платы · DRAM {minima[0]:,} Б · "
                   f"PSRAM {minima[1]:,} Б · Отказов выделения {failures}</p>").replace(",", " ")
    cards = []
    for row in sorted(good, key=lambda x: -x["diff_pixels"]):
        key = html.escape(row["id"], quote=True)
        name = html.escape(row["url"])
        mem = row["memory"]
        dram, psram = mem["dram"], mem["psram"]
        stack = mem["stack"]
        notes = []
        if row.get("uniform_tela"):
            notes.append("Одноцветный кадр TelaOS")
        if row.get("uniform_chrome"):
            notes.append("Одноцветный эталон Chromium")
        native = mem.get("runtime") == "native"
        budget = "Память хоста" if native else (
            f'Минимум свободно · DRAM {dram["min_free"]/1024:.1f} КиБ · PSRAM {psram["min_free"]/1024:.1f} КиБ')
        if not native and dram["min_free"] < 8192:
            notes.append(f'Минимум свободной DRAM — {dram["min_free"]} Б')
        if row.get("glyphs"):
            notes.append(f'Пропущено разных символов — {row["glyphs"]}')
        if row.get("images"):
            notes.append(f'Ошибок открытия изображений — {row["images"]}')
        if row.get("image_states"):
            counts = Counter(row["image_states"].values())
            notes.append("Файлы изображений — " + ", ".join(
                f"{html.escape(reason)} {n}" for reason, n in sorted(counts.items())))
        if row.get("no_source"):
            notes.append(f'Без источника в снимке — {row["no_source"]}')
        if row.get("not_saved"):
            notes.append(f'Нет файла в снимке — {row["not_saved"]}')
        if row.get("sources"):
            notes.append("По порядку — " + ", ".join(
                html.escape(source) + (" ×" if row["image_states"].get(key) != "ready" else "")
                for key, source in row["sources"].items()))
        if "matched_blocks" in row:
            notes.append(f'<a href="{key}/geometry.json">Геометрия · {row["matched_blocks"]}'
                         f' из {row["reference_blocks"]} блоков</a>')
        warnings = " · ".join(notes)
        status = "major" if row["above_threshold"] else "minor"
        cards.append(f"""<article class="{status}" id="p{key}">
          <header><b>{name}</b><strong>{row["diff_pct"]:.2f} %</strong></header>
          <div class="shots"><a href="{key}/tela.png">TelaOS<img loading="lazy" src="{key}/tela.png" alt="TelaOS"></a>
          <a href="{key}/chrome.png">Chromium<img loading="lazy" src="{key}/chrome.png" alt="Chromium"></a></div>
          <footer>Ресурсы {row["loaded"]}/{row["available"]} · Время {row["wall_ms"]} мс ·
          {budget} ·
          Стек {stack["used"]/1024:.1f} КиБ · <a href="{key}/result.json">JSON</a></footer>
          <aside>{warnings}</aside></article>""")
    other = "".join("<li>" + html.escape(r["url"]+" — "+r.get("error", r.get("skipped", ""))) + "</li>"
                    for r in failed + skipped)
    page = """<!doctype html><html lang="ru"><meta charset="utf-8">
    <meta name="viewport" content="width=device-width, initial-scale=1">
    <title>TelaOS Web · Пиксельный контроль</title><style>
    body{margin:0 auto;padding:32px 18px;font:16px/1.5 system-ui;color:#17233c;background:#eef2f8;max-width:1000px}
    article{padding:18px;border-radius:16px;background:white;margin:20px auto}
    .major strong{color:#ae3d10}.major{border-left:4px solid #d35120}
    body:has(#major:checked) .minor{display:none}
    header,.shots{display:flex;justify-content:space-between;gap:12px}
    b{overflow-wrap:anywhere}strong{color:#394ee2;white-space:nowrap}h1{margin:0}
    .shots a{width:49%;margin:12px 0}img{display:block;width:100%;aspect-ratio:1;border:1px solid #e6eaf0}
    footer,li{color:#485872;font-size:14px}a{color:#304cb0;text-decoration:none}
    aside{color:#983f10;font-size:14px}aside:not(:empty){margin-top:8px}summary{cursor:pointer}
    </style>"""
    page += f"""<h1>Пиксельный контроль WebView · 480 × 480</h1>
    <p>Сравниваем только первый экран. Читаемость, прокрутку и действия проверяем отдельно.</p>
    <p>Порог расхождения ≤ {threshold:g}% · <b>В пределах порога {passed} из {len(good)}</b>
    · Одноцветные кадры требуют проверки и в зачёт не идут.</p>
    <label><input id="major" type="checkbox"> Показать только страницы с расхождением выше {threshold:g}% ({major} из {len(good)})</label>
    <p>Получено пар кадров — <b>{len(good)}</b> · С одноцветным кадром — {uniform} · Ошибок — {len(failed)} · Пропущено — {len(skipped)}</p>
    {summary}
    <p>Статические страницы без JavaScript. Процент показывает долю пикселей с разницей
    более 32 из 255 хотя бы по одному каналу RGB. На разницу влияют шрифты и тема.
    Ресурсы посчитаны по ответам сервера. Для картинок ready означает, что создан виджет,
    deferred — загрузка отложена до прокрутки. Видимость и положение проверяйте по кадру.
    Для отдельных файлов смотрите image_states в JSON. Одноцветные кадры требуют отдельной проверки.
    Время включает запуск симулятора и сохранение кадра. Нажмите на кадр для просмотра в полном размере.</p>
    <details><summary>Пропуски и ошибки</summary><ul>{other}</ul></details>"""
    (out/"index.html").write_text(page + "".join(cards) + "</html>", encoding="utf-8")
    (out/"report.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")


class ImageRefs(HTMLParser):
    def __init__(self):
        super().__init__()
        self.refs = set()
        self.absent = 0

    def handle_starttag(self, tag, attrs):
        if tag not in ("img", "source"):
            return
        attrs = dict(attrs)
        if attrs.get("src"):
            self.refs.add(attrs["src"])
        if attrs.get("srcset"):
            self.refs.update(s.split()[0] for s in attrs["srcset"].split(",") if s.strip())
        elif tag == "img" and not attrs.get("src"):
            self.absent += 1


def warnings(row, out, folder, site):
    if "diff_pct" in row:
        log = (out/row["id"]/"sim.log").read_text("utf-8", errors="replace")
        row["glyphs"] = len(set(re.findall(r"glyph dsc. not found for (U\+[0-9A-Fa-f]+)", log)))
        row["images"] = log.count("Failed to open image")
        refs = ImageRefs()
        refs.feed((folder/"index.html").read_text("utf-8"))
        states = dict(re.findall(r"image\[(r\d+)\] ([a-z-]+)", log))
        row["no_source"] = refs.absent
        row["not_saved"] = len(refs.refs - set(site["resources"]))
        for key in sorted(refs.refs):
            if key not in site["resources"]:
                states[key] = "snapshot-missing"
            elif key not in states:
                states[key] = "unused" if key in row["served"] else "not-requested"
        row["image_states"] = states


def image_sheets(sites, dest):
    """Exercise all saved images, including ones below the fold or in hidden elements."""
    group = []
    size = index = 0

    def write_sheet():
        folder = dest / f"{index:02}"
        folder.mkdir(parents=True)
        page = ['<!doctype html><body style="margin:0;background:#d7e3ed">']
        resources, sources = {}, {}
        for n, (source, name, data, meta) in enumerate(group):
            key = f"r{n}"
            sources[key] = f"{source}/{name}"
            resources[key] = meta
            (folder/key).write_bytes(data)
            page.append(f'<img src="{key}" loading="eager" width="116" height="116" alt="{key}">')
        page = "".join(page).encode()
        (folder/"index.html").write_bytes(page)
        record = {"url": f"Лист {index} · " + " · ".join(dict.fromkeys(x[0] for x in group)),
                  "resources": resources, "sources": sources, "sha256": hashlib.sha256(page).hexdigest()}
        (folder/"site.json").write_text(json.dumps(record), encoding="utf-8")

    for path in sorted(sites.glob("*/site.json")):
        site = json.loads(path.read_text("utf-8"))
        if "error" in site:
            continue
        for key, meta in site["resources"].items():
            if not meta["mime"].startswith("image/") or not re.fullmatch(r"r\d+", key):
                continue
            data = (path.parent/key).read_bytes()
            if hashlib.sha256(data).hexdigest() != meta["sha256"]:
                raise ValueError(f"changed image in {path.parent.name}/{key}")
            # Decoding a large PNG needs transient space for the original raster.
            # Measure it without unrelated live textures from other sites.
            large = False
            if data.startswith(b"\x89PNG") and len(data) >= 24:
                pixels = int.from_bytes(data[16:20], "big") * int.from_bytes(data[20:24], "big")
                large = pixels > 512 * 1024
            if group and (large or len(group) >= 12 or size + len(data) > LIMIT):
                index += 1
                write_sheet()
                group.clear()
                size = 0
            group.append((path.parent.name, key, data, meta))
            size += len(data)
            if large:
                index += 1
                write_sheet()
                group.clear()
                size = 0
    if group:
        index += 1
        write_sheet()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sites", type=Path, required=True)
    parser.add_argument("--capture", action="store_true")
    parser.add_argument("--images-only", action="store_true", help="Render sheets of all captured images")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--exe", type=Path)
    parser.add_argument("--chrome", type=Path)
    parser.add_argument("--base", type=Path)
    parser.add_argument("--only", nargs="+")
    parser.add_argument("--threshold", type=float, default=DEFAULT_THRESHOLD,
                        help="Highlight pages above this percentage (default: %(default)s)")
    opts = parser.parse_args()
    if not 0 <= opts.threshold <= 100:
        parser.error("--threshold must be between 0 and 100")
    if opts.capture:
        collect(opts.sites)
    if not opts.out and opts.capture:
        return
    if opts.base and opts.out and opts.out.resolve() == opts.base.resolve():
        parser.error("--base and --out must differ")
    if not opts.exe or not opts.out or not (opts.chrome or opts.base):
        parser.error("replay needs --exe --out and either --chrome or --base")
    opts.out.mkdir(exist_ok=True, parents=True)
    results = []
    with ThreadingHTTPServer(("127.0.0.1", 0), Replay) as server, tempfile.TemporaryDirectory() as profile, ExitStack() as stack:
        browser = None
        errors = (ValueError, KeyError, OSError, subprocess.SubprocessError)
        if not opts.base:
            try:
                from playwright.sync_api import Error, sync_playwright
            except ImportError:
                parser.error("--chrome requires python -m pip install playwright")
            errors += (Error,)
            engine = stack.enter_context(sync_playwright())
            browser = engine.chromium.launch(executable_path=str(opts.chrome), args=[
                "--disable-gpu", "--hide-scrollbars", "--no-proxy-server",
                "--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1"])
            stack.callback(browser.close)
        if opts.images_only:
            sheets = Path(profile)/"sheets"
            image_sheets(opts.sites, sheets)
            opts.sites = sheets
        threading.Thread(target=server.serve_forever, daemon=True).start()
        for path in sorted(opts.sites.glob("*/site.json")):
            folder = path.parent
            if opts.only and folder.name not in opts.only:
                continue
            site = json.loads(path.read_text("utf-8"))
            row = {"id": folder.name, "url": site["url"], "sha256": site.get("sha256")}
            if "error" in site:
                row["skipped"] = site["error"]
            else:
                try:
                    row = run_site(opts, folder, site, server, browser)
                except errors as e:
                    row["error"] = str(e)
            warnings(row, opts.out, folder, site)
            if "sources" in site:
                row["sources"] = site["sources"]
            classify(row, opts.threshold)
            results.append(row)
            dest = opts.out/folder.name
            dest.mkdir(exist_ok=True)
            (dest/"result.json").write_text(json.dumps(row, indent=2), encoding="utf-8")
            print(folder.name, site["url"], row.get("error", row.get("skipped", row.get("diff_pct"))), flush=True)
        server.shutdown()
    report(opts.out, results, opts.threshold)
    measured = [r for r in results if "above_threshold" in r]
    count = sum(r["above_threshold"] for r in measured)
    print(f"Above {opts.threshold:g}%: {count}/{len(measured)}")
    print(f"Within pixel threshold (excluding uniform frames): {sum(r['within_goal'] for r in measured)}/{len(measured)}")
    if not any("diff_pct" in row for row in results) or any("error" in row for row in results):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
