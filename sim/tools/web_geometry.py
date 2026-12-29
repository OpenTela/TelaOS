"""Pair unique text blocks from Chromium and the simulator's tree dump."""
from collections import defaultdict
import re


# Use the content box of a visible block with no nested text blocks.
MEASURE = """() => {
    const rows = [];
    for (const e of document.querySelectorAll('body *')) {
        const b = e.getBoundingClientRect();
        if (!b.width || !b.height || b.bottom <= 0 || b.top >= innerHeight ||
            b.right <= 0 || b.left >= innerWidth) continue;
        const s = getComputedStyle(e);
        if (s.visibility !== 'visible' || s.display === 'inline' || !e.innerText?.trim()) continue;
        if (Array.from(e.children).some(c => c.getClientRects().length &&
            c.innerText?.trim() && !getComputedStyle(c).display.startsWith('inline'))) continue;
        const range = document.createRange();
        range.selectNodeContents(e);
        const rects = Array.from(range.getClientRects()).filter(r => r.width && r.height);
        if (!rects.length) continue;
        const px = key => parseFloat(s[key]) || 0;
        const x = b.left + px('borderLeftWidth') + px('paddingLeft');
        const right = b.right - px('borderRightWidth') - px('paddingRight');
        const y = b.top + px('borderTopWidth') + px('paddingTop');
        const bottom = b.bottom - px('borderBottomWidth') - px('paddingBottom');
        rows.push({tag:e.localName, id:e.id, text:e.innerText, x,y,w:right-x,h:bottom-y,
                   display:s.display, lineHeight:s.lineHeight, font:s.fontSize});
    }
    return rows;
}"""


def blocks(node):
    if node.get("visible", True):
        if node["type"] in ("label", "span") and node.get("value"):
            yield dict(text=node["value"], **{k: node[k] for k in "xywh"})
        for child in node.get("children", []):
            yield from blocks(child)


def index(rows):
    lookup = defaultdict(list)
    for row in rows:
        key = re.sub(r"[\s\u00ad\u200b]+", "", row["text"]).casefold()
        if len(key) >= 3:
            lookup[key].append(row)
    return lookup


def compare_geometry(reference, tree):
    """Signed errors in CSS pixels. A shared translation leaves the gap unchanged."""
    chrome, tela = index(reference), index(blocks(tree["screen"]))
    matches = []
    for key, candidates in chrome.items():
        if len(candidates) != 1 or len(tela.get(key, [])) != 1:
            continue
        ref, actual = candidates[0], tela[key][0]
        delta = {k: round(actual[k] - ref[k], 2) for k in "xywh"}
        matches.append(dict(chrome=ref, tela=actual, delta=delta))
    matches.sort(key=lambda m: m["chrome"]["y"])
    for i, item in enumerate(matches):
        b = item["chrome"]
        for prev in reversed(matches[:i]):
            a = prev["chrome"]
            if a["y"] + a["h"] <= b["y"] + .5 and abs(a["x"] - b["x"]) <= 2:
                item["gap_delta"] = round(item["delta"]["y"] - prev["delta"]["y"] - prev["delta"]["h"], 2)
                item["after"] = a["text"][:60]
                break
    return dict(reference=len(reference), matched=len(matches), blocks=matches)
