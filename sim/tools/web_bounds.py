"""Visible overflow and potential clipping in a robot 'tree <name> bounds' dump.

All boxes are in screen pixels, with exclusive right/bottom endpoints. This
collects evidence for review, not a usability score or a browser conformance test.
"""
import math
from statistics import median

from sim_screens import read_png

SIDES = ("left", "top", "right", "bottom")
CONTROLS = {"textarea", "btn", "dropdown", "checkbox", "slider", "switch", "roller"}
TEXT = {"span", "label"}


def kind(node):
    style = node["bounds"]
    if node["type"] in CONTROLS:
        return "control"
    if node["type"] in ("canvas", "image") or style.get("background_image"):
        return "image"
    if style.get("border"):
        return "border"
    if style.get("fill"):
        return "fill"
    if node["type"] in TEXT and node.get("value", "").strip():
        return "text"
    return None


def excess(box, parent):
    return [parent[0]-box[0], parent[1]-box[1], box[2]-parent[2], box[3]-parent[3]]


def outside(box, parent, axes):
    return {side: d for i, (side, d) in enumerate(zip(SIDES, excess(box, parent)))
            if d > 0 and i % 2 in axes}


def corners(rows, parent, radius):
    """Measure radial intrusion at the *painted* ends of each scanline."""
    x0, y0, x1, y1 = parent
    result = {}
    for y, left, right in rows:
        dy = max(y0+radius-y-.5, y+.5-y1+radius)
        if dy <= 0 or dy >= radius:
            continue
        for edge, dx in (("left", x0+radius-left-.5), ("right", right-.5-x1+radius)):
            if 0 < dx < radius:
                distance = math.hypot(dx, dy) - radius
                if distance > 1:  # corner antialiasing
                    key = ("top_" if y < y0+radius else "bottom_") + edge
                    result[key] = max(result.get(key, 0), math.ceil(distance))
    return result


def inspect_node(node, parents, path):
    style = node["bounds"]
    ink = style.get("ink")
    category = kind(node)
    if not ink or not category:
        return
    rows = list(zip(ink[::3], ink[1::3], ink[2::3]))
    painted = [min(ink[1::3]), ink[0], max(ink[2::3]), ink[-3]+1]
    box = style["box"]
    axes = {0, 1}
    findings = {}
    # Test the content wrapper and every painted/clipping ancestor. Prefer
    # a real frame over an anonymous wrapper around the same overflowing item.
    for parent_path, ancestor in reversed(parents):
        p = ancestor["bounds"]
        boundary = p["box"]
        for i, axis in enumerate("xy"):
            if p.get("scroll_"+axis) and ancestor.get("overflow_"+axis, 0) > 0:
                axes.discard(i)
        if not axes:
            break
        surface = kind(ancestor)
        spill = outside(painted, boundary, axes)
        if not spill and surface and p.get("radius") and len(axes) == 2:
            spill = corners(rows, boundary, p["radius"])
        # Exposed paint is evidence. Missing paint only suggests clipping:
        # check for content reaching the edge before flagging an oversized box.
        # Even overflow:visible has a finite draw area in LVGL.
        pad = p.get("clip_pad", 0) if parent_path else 0
        x, y, right, bottom = boundary
        limit = [x-pad, y-pad, right+pad, bottom+pad]
        lost = outside(box, limit, axes)
        edge = dict(zip(SIDES, excess(painted, limit)))
        clip = {s: n for s, n in lost.items() if -2 <= edge[s] <= 0}
        for issue, sides in (("spill", spill), ("clip", clip)):
            if not sides:
                continue
            # Keep the effective (innermost) cut, including LVGL's finite
            # drawing margin. A border is the best reference for a spill.
            priority = max(sides.values()) if issue == "clip" else (2 if surface else 1)
            if issue in findings and findings[issue][0] >= priority:
                continue
            entry = dict(issue=issue, kind=category, path=path, box=box, painted=painted,
                         parent=boundary, parent_path=parent_path, parent_kind=surface or ("wrapper" if parent_path else "viewport"),
                         sides=sides)
            if issue == "clip" and pad:
                entry["clip_box"] = limit
            if category == "text":
                entry["text"] = node["value"][:80]
            findings[issue] = priority, entry
        if p.get("detached"):
            break
    for _, entry in findings.values():
        yield entry


def webview(tree):
    frame = next((child for main in tree["screen"].get("children", [])
                  for child in main.get("children", []) if child.get("name") == "frame"), None)
    if not frame or "bounds" not in frame or not frame.get("children"):
        raise ValueError("WebView bounds missing, rebuild the simulator and use tree <name> bounds")

    return frame


def covered_text(labels, controls):
    """Report a label contributing no pixels where a separate control is drawn."""
    for path, label in labels:
        box = label["bounds"]["box"]
        x, y, right, bottom = box
        for other_path, other in controls:
            if path[:len(other_path)] == other_path or other_path[:len(path)] == path:
                continue  # e.g. a button caption
            rect = other["bounds"]["box"]
            if any(d > 0 for d in excess(box, rect)):
                continue
            ink = other["bounds"]["ink"]
            if not any(y <= row < bottom and left < right and end > x
                       for row, left, end in zip(ink[::3], ink[1::3], ink[2::3])):
                continue
            yield dict(issue="covered", kind="text", path=path, box=box,
                       text=label["value"][:80], other_kind="control", other=rect, other_path=other_path)
            break


def overlaps(items):
    """Two independent elements have intersecting painted runs on several rows.

    Each run is a scanline envelope, including gaps between glyphs. This is
    evidence worth looking at, not proof that the same pixels are obscured.
    """
    previous = []
    for path, node in items:
        ink = node["bounds"]["ink"]
        runs = dict(zip(ink[::3], zip(ink[1::3], ink[2::3])))
        painted = [min(ink[1::3]), ink[0], max(ink[2::3]), ink[-3]+1]
        for other_path, other, rect, lines in previous:
            if path[:len(other_path)] == other_path:
                continue
            if painted[0] >= rect[2] or painted[2] <= rect[0] or painted[1] >= rect[3] or painted[3] <= rect[1]:
                continue
            shared = []
            for y in runs.keys() & lines.keys():
                left = max(runs[y][0], lines[y][0])
                right = min(runs[y][1], lines[y][1])
                if right - left >= 3:
                    shared.append((y, left, right))
            if len(shared) < 3:
                continue
            ys, xs, ends = zip(*shared)
            yield dict(issue="overlap", kind=kind(node), path=path, painted=painted,
                       text=node.get("value", "")[:80], other_kind=kind(other),
                       other_text=other.get("value", "")[:80], other_path=other_path, other=rect,
                       intersection=[min(xs), min(ys), max(ends), max(ys)+1], rows=len(ys))
        previous.append((path, node, painted, runs))


def inspect_frame(tree):
    """Limit the walk to the WebView, excluding the robot status and OS layers."""
    items = []
    missing = []

    def walk(node, parents, path):
        if not node.get("visible", True):
            return
        style = node.get("bounds")
        if style and parents and not style.get("detached"):
            yield from inspect_node(node, parents, path)
        if style and not style.get("detached") and "ink" in style:
            if style["ink"] and kind(node) in ("control", "text", "image"):
                items.append((path, node))
            elif not style["ink"] and kind(node) == "text":
                missing.append((path, node))
        if node["type"] in ("textarea", "dropdown", "roller"):
            return  # internal text scrolls with the field
        chain = parents+[(path, node)] if style else parents
        for i, child in enumerate(node.get("children", [])):
            yield from walk(child, chain, path+[i])

    findings = list(walk(webview(tree), [], []))
    controls = [(p, n) for p, n in items if kind(n) == "control"]
    return list(covered_text(missing, controls)) + findings + list(overlaps(items))


def scroll_warning(before, after):
    """Look for real text under the viewport of a document with no scroll range."""
    def document(tree):
        view = webview(tree)
        host = view["children"][0]
        return view, host, host["children"][0] if host.get("children") else None

    frame, host, root = document(before)
    other = document(after)[2]
    if not root or not other or root["y"] != other["y"] or host.get("overflow_y", 0):
        return None
    left, _, right, bottom = frame["bounds"]["box"]

    def below(n):
        if n.get("hidden") or n.get("overflow_y", 0):
            return  # hidden by CSS or inside a separate scroll area
        if n["type"] in TEXT and any(c.isalnum() for c in n.get("value", "")) and n["y"] >= bottom:
            if n["x"] < right and n["x"]+n["w"] > left and n["h"] > 0:
                yield n
        for child in n.get("children", []):
            yield from below(child)

    first = min(below(root), key=lambda n: n["y"], default=None)
    if first:
        return {"text": first["value"][:80], "y": first["y"], "height": root["h"]}
    return None


def widgets(root):
    yield root
    for child in root.get("children", []):
        yield from widgets(child)


def field_target(trees):
    """First painted empty text field. Aim left of any drop-down or search icon."""
    for name, tree in trees.items():
        for node in widgets(webview(tree)):
            if node["type"] != "textarea" or node.get("value"):
                continue
            bounds = node.get("bounds", {})
            ink = bounds.get("ink", [])
            runs = [(y, l, r) for y, l, r in zip(ink[::3], ink[1::3], ink[2::3]) if r-l >= 8]
            # An empty field may paint only a thin outline. Require both
            # horizontal edges, then tap inside their common visible span.
            if bounds.get("border") and len(runs) >= 2:
                _, top, _, bottom = bounds["box"]
                y1, l1, r1 = runs[0]
                y2, l2, r2 = runs[-1]
                left, right = max(l1, l2), min(r1, r2)
                if y1 == top and y2 == bottom-1 and y2-y1 >= 4 and right-left >= 8:
                    return name, left+(right-left)//4, (y1+y2+1)//2
            if len(runs) >= 4:
                y, left, right = runs[len(runs)//2]
                return name, left+(right-left)//4, y
    return None


def field_contrast(frame, label):
    """Estimate local contrast on each painted line, avoiding the field border."""
    width, height, rgb = read_png(frame)

    def linear(c):
        v = c/255
        return v/12.92 if v <= .04045 else ((v+.055)/1.055)**2.4

    def luminance(x, y):
        pos = 3*(y*width+x)
        r, g, b = map(linear, rgb[pos:pos+3])
        return .2126*r + .7152*g + .0722*b

    ink = label["bounds"]["ink"]
    ratios = []
    for y, left, right in zip(ink[::3], ink[1::3], ink[2::3]):
        if not (0 < left < right < width and 0 <= y < height):
            continue
        a, b = luminance(left-1, y), luminance(right, y)
        if abs(a-b) > .02:
            continue
        bg = (a+b)/2 + .05
        pixels = [luminance(x, y)+.05 for x in range(left, right)]
        ratios.append(max(max(pixels)/bg, bg/min(pixels)))
    return round(median(ratios), 2) if ratios else None


def inspect_input(target, typed, x, y, image):
    """Verify the actual tap destination, stored value and visible label separately."""
    def field(node, path):
        if node["type"] == "textarea" and "bounds" in node:
            left, top, right, bottom = node["bounds"]["box"]
            if left <= x < right and top <= y < bottom:
                return node, path
        for index, child in enumerate(node.get("children", [])):
            match = field(child, path+[index])
            if match:
                return match
        return None

    result = {"tap": [x, y]}
    match = field(webview(target), [])
    if not match or match[0].get("value"):
        return dict(result, state="miss")
    before, path = match
    result.update(box=before["bounds"]["box"], path=path)
    # Focusing a field can scroll the document. Check the same node, not
    # its old coordinates or an unrelated field with the same value.
    after = webview(typed)
    for index in path:
        children = after.get("children", [])
        if index >= len(children):
            return dict(result, state="unconfirmed")
        after = children[index]
    keyboard = next((w["bounds"]["box"] for w in widgets(typed["screen"])
                     if w["type"] == "keyboard" and "bounds" in w), None)
    if keyboard:
        result["keyboard_box"] = keyboard
    if after["type"] != "textarea" or after.get("value") != "Python":
        return dict(result, state="unconfirmed")
    result["state"] = "unpainted"
    if "bounds" not in after:
        return result
    result["focused_box"] = after["bounds"]["box"]
    if keyboard and all(d <= 0 for d in excess(result["focused_box"], keyboard)):
        return dict(result, state="keyboard")
    for child in after.get("children", []):
        if child.get("value") == "Python" and child.get("bounds", {}).get("ink"):
            result["state"] = "painted"
            result["contrast"] = field_contrast(image, child)
    return result
