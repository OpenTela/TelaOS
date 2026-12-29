"""Bounds diagnostics on real HTML plus small negative geometry controls."""
from pathlib import Path
import json
import sys
import threading
import tempfile
from http.server import ThreadingHTTPServer

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from check_http import png
from web_compat import APP, Replay, decode_html, run_probe
from web_bounds import covered_text, field_target, inspect_frame, overlaps, scroll_warning, widgets
from web_review import missing_glyphs, review_mode, write_report

HTML = b"""<!doctype html><meta charset="utf-8">
<style>
body { margin: 8px; background:white }
.outer { width:80px; height:32px; border:2px solid #444; margin:4px; }
.wide { width:120px; height:24px; }
</style>
<div class="outer"><div class="wide" style="border:2px solid red"></div></div>
<div class="outer"><div class="wide" style="background:blue"></div></div>
<div class="outer" style="overflow:hidden"><div class="wide" style="background:blue"></div></div>
<div class="outer"><img src="r0"></div>
<div class="outer"><img src="r1"></div>
<div class="outer"><svg width="120" height="24" viewBox="0 0 120 24"><rect width="120" height="24" fill="red"/></svg></div>
<div class="outer"><div style="width:76px;height:24px;background:#888;box-shadow:8px 0 5px red"></div></div>
<div class="outer" style="overflow:auto"><div class="wide" style="background:#404040"></div></div>
<div class="outer" style="border-radius:16px"><div style="width:80px;height:28px;background:green"></div></div>
<div class="outer"><div style="display:none;width:140px;background:#ff6868;height:35px"></div></div>
<div class="outer"><div style="width:200px">Very wide text here</div></div>
<div class="outer"><input style="width:118px" value="Search"></div>"""


def probe(exe, out, server):
    out.mkdir(exist_ok=True, parents=True)
    app = out/"page.bax"
    app.write_text(APP.replace("URL", f"http://127.0.0.1:{server.server_port}/index.html"), encoding="utf-8")
    run_probe(exe, app, out, "waitfor @status load 6500; wait 600; shot before; tree plain; "
              "tree measured bounds; shot after; tree again; quit").check_returncode()
    assert (out/"before.png").read_bytes() == (out/"after.png").read_bytes()
    plain, tree, again = [json.loads((out/(s+".json")).read_text("utf-8")) for s in ("plain", "measured", "again")]
    assert plain["screen"] == again["screen"]
    assert "bounds" not in plain["screen"]
    assert scroll_warning(tree, tree) is None
    return inspect_frame(tree)


def check_findings(rows):
    # Each outer container starts a new row every 40 px, starting at y=8.
    found = {(r["box"][1] // 40, r["issue"]): r for r in rows}
    for index, kind in [(0, "border"), (1, "fill"), (3, "image"), (5, "image"),
                        (10, "text"), (11, "control")]:
        spill = found[index, "spill"]
        assert spill["kind"] == kind and spill["sides"]["right"] > 0, spill
    assert (2, "spill") not in found
    assert found[2, "clip"]["sides"]["right"] > 0
    assert "clip_box" in found[1, "clip"]  # overflow:visible has finite draw padding
    assert set(found[8, "spill"]["sides"]) == {"top_left", "top_right"}
    # Transparent tail, shadow alone, scrollable content and display:none.
    assert not {4, 6, 7, 9}.intersection(i for i, _ in found), rows


def check_encoding():
    meta = b'<META CONTENT="text/html; charset=iso-8859-1" HTTP-EQUIV="content-type">'
    assert decode_html(meta + b"portugu\xeas", None).endswith("português")
    assert decode_html(meta + "Привет".encode(), "utf-8").endswith("Привет")
    assert decode_html(b"\xef\xbb\xbf" + "日本".encode(), "cp1252") == "日本"
    prefix = b'<!--<meta charset=cp1252>--><meta charset=windows-1251>'
    assert decode_html(prefix + "Мир".encode("cp1251"), None).endswith("Мир")
    assert decode_html(b'<meta charset=unknown>' + "中文".encode(), None).endswith("中文")
    assert decode_html(b'<meta charset=unicode_escape>\\u0041', None).endswith(r"\u0041")


def check_outline():
    bounds = {"box": [10, 20, 110, 50], "border": 1, "ink": [20, 10, 110, 25, 10, 11, 49, 10, 110]}
    field = {"type": "textarea", "bounds": bounds}
    frame = {"type": "obj", "name": "frame", "bounds": {}, "children": [field]}
    trees = {"top": {"screen": {"children": [{"children": [frame]}]}}}
    assert field_target(trees) == ("top", 35, 35)
    bounds["ink"][-3] = 21
    assert field_target(trees) is None
    bounds["ink"][-3:] = [49, 108, 120]
    assert field_target(trees) is None


def check_document_flow(exe, folder, server):
    def page(name, html, steps=""):
        server.files["/index.html"] = ("text/html", html.encode("utf-8"))
        dest = folder/name
        dest.mkdir()
        script = "waitfor @status load 6500; wait 300; tree initial; " + steps + "tree final; quit"
        run_probe(exe, folder/"page.bax", dest, script, timeout=25).check_returncode()
        return [json.loads((dest/f"{s}.json").read_text("utf-8"))["screen"] for s in ("initial", "final")]

    def text(root, value):
        return next(n for n in widgets(root) if n.get("value") == value)

    # A full-height body may have an auto-height parent. A height cap on
    # html and body must not discard the remainder of an ordinary document.
    for i, style in enumerate(("body{height:100%}", "html,body{min-height:100vh;max-height:100%}")):
        html = (f"<style>body{{margin:0}}{style}</style><body><div style='height:590px'></div>"
                "<div>Destination</div></body>")
        before, after = page(f"tall{i}", html, "drag 240,410 240,90 500; wait 600; ")
        assert text(before, "Destination")["y"] >= 480
        assert 0 <= text(after, "Destination")["y"] < 480

    # Translated footers must be reachable without covering the heading.
    html = """<style>body{margin:0;position:relative}footer{position:absolute;left:0}
        @supports (transform: translate(0,100%)){footer{bottom:0;transform:translate(0,100%)}}
        </style><body><div style="height:600px">Start</div>
        <footer style="height:80px">Translated</footer></body>"""
    before, after = page("tail", html, "drag 240,410 240,90 500; wait 600; ")
    assert text(before, "Translated")["y"] >= 600
    assert 0 <= text(after, "Translated")["y"] < 450

    html = """<style>body,ul{margin:0;padding:0}ul{display:flex;flex-wrap:wrap}
        li{flex:1 1 45%}a{display:inline-block}p{width:128px}</style>
        <body><ul><li>First</li><li>Second</li><li>Third</li></ul>
        <p><a href="#x">A long link that wraps to another line</a></p></body>"""
    first, _ = page("columns", html)
    a, b, c = [text(first, name) for name in ("First", "Second", "Third")]
    assert a["y"] == b["y"] and c["y"] >= a["y"]+a["h"]
    link = text(first, "A long link that wraps to another line")
    assert link["w"] <= 128 and link["h"] > 24, link

    # A relative root uses the initial 16px even in an embedded document.
    # Preserve the fractional root size when evaluating descendant lengths.
    html = """<style>html{font-size:65.625%}body{margin:0;font:20px sans-serif}
        div{height:2rem;width:10rem}section{font-size:1.5rem}</style>
        <body><section><div id="unit">Scale</div></section><div>Below</div></body>"""
    initial, _ = page("rem", html)
    unit = next(n for n in widgets(initial) if n["type"] == "obj" and
                any(child.get("value") == "Scale" for child in n.get("children", [])))
    assert (unit["w"], unit["h"]) == (105, 21), unit
    assert text(initial, "Below")["y"] == 21

    html = """<style>html{font-size:62.5%}body{margin:0}
        form{width:360px}.line{display:inline-block;width:100%;margin-right:-6rem}
        input{width:100%;height:4rem}button{position:relative;float:right;right:-5rem;height:4rem}
        nav div{float:left;position:relative;width:33%;height:4rem;margin-bottom:1rem}
        </style><body><form><input type="hidden"><div class="line"><input></div>
        <button>Search</button></form>
        <nav><div>Alpha</div><div>Beta</div><div>Gamma</div><div>Delta</div></nav></body>"""
    initial, _ = page("floats", html)
    field = next(n for n in widgets(initial) if n["type"] == "textarea")
    submit = next(n for n in widgets(initial) if n["type"] == "btn")
    assert field["x"] + field["w"] == submit["x"] and field["w"] > 200, (field, submit)
    assert field["y"] == submit["y"] and submit["x"] + submit["w"] == 410, submit
    a, b, c, last = [text(initial, value) for value in ("Alpha", "Beta", "Gamma", "Delta")]
    assert a["y"] == b["y"] == c["y"] and a["x"] < b["x"] < c["x"]
    assert a["y"] >= submit["y"] + submit["h"] and last["y"] >= a["y"] + 50

    # The short heading and its subtitle belong next to the logo.
    # An oversized native select must not lose the start of its caption.
    html = """<style>body{margin:0}.hero{height:80px;text-align:center}
        img{display:inline-block;width:48px;height:40px}
        h1{margin:0;display:inline-block;font-size:22px}
        strong{display:block;font-size:14px}
        .lang{width:72px;overflow:hidden;text-align:right}
        select{width:120px}</style>
        <body><div class="hero"><img src="r0"><h1><span>Project</span>
        <strong>Subtitle</strong></h1></div>
        <div class="lang"><select><option>English</option></select></div></body>"""
    initial, _ = page("caption", html)
    logo = next(n for n in widgets(initial) if n["type"] == "image")
    heading, subtitle = text(initial, "Project"), text(initial, "Subtitle")
    assert logo["x"] + logo["w"] <= heading["x"], (logo, heading)
    assert heading["y"] < subtitle["y"] and subtitle["y"] + subtitle["h"] <= 80, subtitle
    dropdown = next(n for n in widgets(initial) if n["type"] == "dropdown")
    assert 0 <= dropdown["x"] < dropdown["x"] + dropdown["w"] <= 72, dropdown

    # Fragment links use DOM handles supplied by the active document.
    # Visiting a second target also restyles the previously selected one.
    html = """<style>body{margin:0}div{height:80px}div:target{height:100px}</style>
        <body><a href="#section">Menu</a><div style="height:600px"></div>
        <div id="section"><a href="#end">Next</a></div>
        <div id="end">Finish</div></body>"""
    before, after = page("anchors", html, 'tap "Menu"; wait 200; tap "Next"; wait 200; ')
    assert text(before, "Finish")["y"] > 480
    assert 0 <= text(after, "Finish")["y"] < 480

    # Focusing a disabled HTML control must not open the on-screen keyboard.
    _, clicked = page("disabled", '<body><input disabled></body>', 'tap 50,16; wait 200; ')
    assert not any(n["type"] == "keyboard" and n.get("visible", True) for n in widgets(clicked))


def check_overlap():
    def label(left, right):
        ink = [v for i in range(5) for v in (i, left, right)]
        return dict(type="label", value="label", bounds=dict(box=[0, 0, 100, 10], ink=ink))

    first = ([0], label(1, 25))
    second = label(12, 31)
    # Both layout boxes are full width. Only painted runs count.
    assert not list(overlaps([first, ([1], label(29, 55))]))
    assert not list(overlaps([first, ([0, 1], second)]))
    hit, = overlaps([first, ([1], second)])
    assert hit["intersection"] == [12, 0, 25, 5]
    second["bounds"]["ink"] = []
    control = dict(type="btn", bounds=dict(box=[0, 0, 120, 20], ink=[1, 0, 120]))
    assert not list(covered_text([([1, 0], second)], [([1], control)]))
    hit, = covered_text([([0], second)], [([1], control)])
    assert hit["text"] == "label" and hit["issue"] == "covered"


def check_scroll():
    label = dict(type="label", value="next", x=8, y=500, w=45, h=20)
    root = dict(type="obj", y=0, h=480, children=[label])
    host = dict(children=[root])
    frame = dict(name="frame", bounds={"box": [0, 0, 480, 480]}, children=[host])
    page = {"screen": {"children": [{"children": [frame]}]}}
    assert scroll_warning(page, page)["text"] == "next"
    for node, key, value in [(host, "overflow_y", 40), (label, "hidden", True),
                             (label, "y", 300), (label, "x", 510), (root, "overflow_y", 30)]:
        original = node.copy()
        node[key] = value
        assert scroll_warning(page, page) is None
        node.clear()
        node.update(original)


if __name__ == "__main__":
    check_scroll()
    check_encoding()
    check_outline()
    check_overlap()
    with ThreadingHTTPServer(("127.0.0.1", 0), Replay) as server, tempfile.TemporaryDirectory() as tmp:
        server.hits = []
        red, clear = bytes((255, 0, 0, 255)), bytes(4)
        server.files = {"/index.html": ("text/html", HTML), "/r0": ("image/png", png(6, red*120, width=120)),
                        "/r1": ("image/png", png(6, red*60 + clear*60, width=120))}
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            folder = Path(tmp)
            check_findings(probe(sys.argv[1], folder, server))
            logs = folder/"glyph-check"
            (logs/"input").mkdir(parents=True)
            warning = "draw_letter: glyph dsc. not found for U+"
            (logs/"sim.log").write_text(warning + "4E2D" + "\n" + warning + "4E2D")
            (logs/"input"/"sim.log").write_text(warning + "1f680")
            assert missing_glyphs(logs) == ["U+4E2D", "U+1F680"]

            # A real tap and SDL text event must reach an unobstructed field.
            check_document_flow(sys.argv[1], folder, server)
            server.files["/index.html"] = ("text/html", b'<body style="color:white;background:#101010">'
                                           b'<div style="height:395px"></div>'
                                           b'<input style="color:inherit;background:#101010;width:160px"></body>')
            mode = review_mode(sys.argv[1], folder/"page.bax", folder/"input-case", "device")
            assert mode.get("input", {}).get("state") == "painted", mode
            assert mode["input"]["contrast"] > 5
            assert mode["input"]["box"][1] > 380
            assert mode["input"]["focused_box"][3] <= mode["input"]["keyboard_box"][1]
            assert "scroll" not in mode
            rows = [{"id": "01", "url": "</script><b>page", "modes": {"device": mode}}]
            write_report(folder, rows)
            assert "</script><b>page" not in (folder/"index.html").read_text("utf-8")
            assert json.loads((folder/"review.json").read_text("utf-8")) == rows
        finally:
            server.shutdown()
