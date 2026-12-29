"""Replay static snapshots in TelaOS and review painted bounds. No browser required."""
import argparse
import concurrent.futures
import hashlib
import json
import re
from pathlib import Path
import subprocess
import threading
from http.server import ThreadingHTTPServer

from web_compat import Replay, prepare_replay, run_probe
from web_bounds import field_target, inspect_frame, inspect_input, scroll_warning, webview

# The document load event precedes the visible lazy image requests.
IMAGES = "waitfor @frame :images 6500; "
LOAD = "waitfor @status load 6500; wait 600; " + IMAGES
MOVE = "drag 230,410 230,86 580; wait 550; " + IMAGES
STEPS = LOAD + "shot top; tree top bounds; " + MOVE + "shot moved; tree moved bounds; quit"
RETRY = (LOAD + "wheel 142,289 0 5; wait 500; drag 110,371 110,93 350; wait 500; "
         + IMAGES + "shot retry; tree retry bounds; quit")
MODES = {"device": (), "desktop": ("--desktop-scale", "100")}


def repeat_scroll(trees):
    # The release velocity of the first drag depends on the input poll.
    # Replay its measured displacement and hold still before releasing.
    def y(tree):
        host = webview(tree)["children"][0]
        return host["children"][0]["y"]

    delta = y(trees["top"]) - y(trees["moved"])
    if not 0 < delta <= 410:
        return MOVE
    return f"press 230,410; wait 120; move 230,{410-delta}; wait 650; release; wait 350; " + IMAGES


def missing_glyphs(folder):
    # LVGL can draw a missing letter on every repaint. Count distinct
    # code points across all actions, including the keyboard and retry.
    codes = set()
    for path in folder.rglob("sim.log"):
        text = path.read_text("utf-8", errors="replace")
        for value in re.findall(r"glyph dsc\. not found for U\+([0-9a-fA-F]{1,6})\b", text):
            codes.add(int(value, 16))
    return [f"U+{value:04X}" for value in sorted(codes)]


def review_mode(exe, app, out, mode):
    out.mkdir(parents=True, exist_ok=True)
    proc = run_probe(exe, app, out, STEPS, display=MODES[mode], timeout=45)
    proc.check_returncode()
    trees = {s: json.loads((out/f"{s}.json").read_text("utf-8")) for s in ("top", "moved")}
    frames = {s: inspect_frame(tree) for s, tree in trees.items()}
    row = {"frames": frames}
    # Repeat from a fresh page with different input before warning about
    # inaccessible content. A short page may legitimately stay still.
    warning = scroll_warning(trees["top"], trees["moved"])
    if warning:
        repeat = out / "repeat"
        repeat.mkdir(exist_ok=True)
        run_probe(exe, app, repeat, RETRY, display=MODES[mode], timeout=30).check_returncode()
        retry = json.loads((repeat/"retry.json").read_text("utf-8"))
        if scroll_warning(trees["top"], retry):
            row["scroll"] = warning
    target = field_target(trees)
    if target:
        stage, x, y = target
        folder = out / "input"
        folder.mkdir(exist_ok=True)
        script = LOAD + (repeat_scroll(trees) if stage == "moved" else "") + (
            f'tree target bounds; tap {x},{y}; wait 250; {IMAGES}shot focus; type "Python"; '
            f'wait 450; {IMAGES}shot typed; tree typed bounds; quit')
        run_probe(exe, app, folder, script, display=MODES[mode], timeout=45).check_returncode()
        before, after = [json.loads((folder/f"{s}.json").read_text("utf-8")) for s in ("target", "typed")]
        row["input"] = dict(stage=stage, **inspect_input(before, after, x, y, folder/"typed.png"))
    row["missing_glyphs"] = missing_glyphs(out)
    return row


def review_site(exe, folder, dest, modes):
    site = json.loads((folder/"site.json").read_text("utf-8"))
    row = {"id": folder.name, "url": site["url"], "sha256": site.get("sha256"), "modes": {}}
    if "error" in site:
        row["skipped"] = site["error"]
        return row
    dest.mkdir(parents=True, exist_ok=True)
    errors = (OSError, ValueError, KeyError, subprocess.SubprocessError)
    with ThreadingHTTPServer(("127.0.0.1", 0), Replay) as server:
        try:
            app, _, row["assets_sha256"] = prepare_replay(folder, site, server, dest)
        except errors as e:
            row["error"] = str(e)
            return row
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            for mode in modes:
                try:
                    row["modes"][mode] = review_mode(exe, app, dest/mode, mode)
                except errors as e:
                    row["modes"][mode] = {"error": str(e)}
        finally:
            server.shutdown()
    return row


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sites", type=Path, required=True)
    parser.add_argument("--additional", type=Path, help="Alternate captures by ID, marked in the report")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--mode", choices=MODES, action="append", help="Default: both display modes")
    parser.add_argument("--only", nargs="+")
    parser.add_argument("--jobs", type=int, default=3)
    opts = parser.parse_args()
    folders = {f.parent.name: f.parent for f in opts.sites.glob("*/site.json")}
    if opts.additional:
        folders.update({f.parent.name: f.parent for f in opts.additional.glob("*/site.json")})
    keys = sorted(set(opts.only or folders))
    if not keys or not set(keys).issubset(folders) or opts.jobs <= 0:
        parser.error("check snapshot directory, requested IDs and job count")
    if opts.out.exists() and any(opts.out.iterdir()):
        parser.error("choose an empty --out directory to preserve previous shots")
    opts.out.mkdir(exist_ok=True, parents=True)

    digest = hashlib.sha256(opts.exe.read_bytes()).hexdigest()

    def review(key):
        try:
            row = review_site(opts.exe, folders[key], opts.out/key, opts.mode or MODES)
        except (OSError, ValueError, KeyError) as e:
            row = {"id": key, "url": "", "modes": {}, "error": str(e)}
        row["simulator_sha256"] = digest
        if folders[key].parent == opts.additional:
            row["additional"] = True
        print(key, row.get("error", row.get("skipped", row["url"])), flush=True)
        return row

    with concurrent.futures.ThreadPoolExecutor(opts.jobs) as pool:
        rows = list(pool.map(review, keys))
    write_report(opts.out, rows)
    results = [m for r in rows for m in r["modes"].values()]
    if not results or any("error" in x for x in rows + results):
        raise SystemExit(1)


def write_report(dest, rows):
    (dest/"review.json").write_text(json.dumps(rows, ensure_ascii=False, indent=2), encoding="utf-8")
    template = Path(__file__).with_name("web_review.html").read_text("utf-8")
    payload = json.dumps(rows, ensure_ascii=True).replace("<", r"\u003c")
    (dest/"index.html").write_text(template.replace("__RESULTS__", payload), encoding="utf-8")


if __name__ == "__main__":
    main()
