#include "ui/ui_svg.h"
#include "ui/ui_png.h"

#include "ui/css_parser.h"
#include "ui/css_values.h"
#include "ui/ui_tag_reader.h"
#include "utils/font.h"
#ifndef LVGL_MOCK_ENABLED
#include "src/draw/lv_image_decoder_private.h"
#endif
#include <algorithm>
#include <cmath>

namespace UI::Svg {
namespace {
using Text = std::string_view;

// One ARGB surface per live drawing. Scratch storage lasts only until rasterisation.
constexpr int maxSide = 512;
constexpr int maxPixels = 65536;
constexpr int maxEdges = 2048;
constexpr float tau = 6.28318530718f;
int livePixels = 0;

struct Bitmap {
    int width = 0, height = 0;
    uint32_t* data = nullptr;
    bool trimX = false, trimY = false;

    ~Bitmap() {
        if (data) {
            livePixels -= width * height;
            heap_caps_free(data);
        }
    }

    bool allocate(bool external) {
        const int size = width * height;
        const int limit = external ? 2 * maxPixels : maxPixels;
        if (size > limit || livePixels + size > 2 * maxPixels)
            return false;
        data = static_cast<uint32_t*>(heap_caps_malloc(size * sizeof(uint32_t), MALLOC_CAP_SPIRAM));
        if (!data)
            return false;
        livePixels += size;
        std::fill_n(data, size, 0u);
        return true;
    }
};

struct Point {
    float x = 0, y = 0;
    Point operator+(Point b) const { return {x + b.x, y + b.y}; }
    Point operator-(Point b) const { return {x - b.x, y - b.y}; }
    Point operator*(float f) const { return {x * f, y * f}; }
    float dot(Point b) const { return x * b.x + y * b.y; }
    float span() const { return std::max(std::abs(x), std::abs(y)); }
};

struct Numbers {
    Text text;
    size_t i = 0;

    char next() {
        i = text.find_first_not_of(" ,\n\t\r", i);
        return i == text.npos ? 0 : text[i];
    }
    bool read(float& x) {
        return next() && cssNumber(text, i, x) && std::abs(x) <= 1000000;
    }
    bool flag(bool& value) {
        const auto token = next();
        if (token != '0' && token != '1')
            return false;
        value = token == '1';
        ++i;
        return true;
    }
    bool read(Point& p) { return read(p.x) && read(p.y); }
};

bool length(Text value, float& x) {
    Numbers n{value};
    if (!n.read(x))
        return false;
    const auto unit = value.substr(n.i);
    if (unit.empty() || unit == "px")
        return true;
    if (unit == "mm")
        x *= 96.f / 25.4f;
    else if (unit == "cm")
        x *= 96.f / 2.54f;
    else if (unit == "in")
        x *= 96;
    else if (unit == "pt")
        x *= 96.f / 72;
    else if (unit == "pc")
        x *= 16;
    else if (unit == "Q" || unit == "q")
        x *= 96.f / 101.6f;
    else
        return false;
    return std::abs(x) <= 1000000;
}

Text valueOf(const Attrs& attrs, Text name) {
    Text value;
    Css::findAttr(attrs.text(), name, value);
    return value;
}

bool coord(const Attrs& a, const char* key, float& x) {
    const auto value = valueOf(a, key);
    return value.empty() || length(value, x);
}

// Column vectors of the local axes, followed by the translated origin.
struct Transform {
    Point x{1, 0}, y{0, 1}, origin;

    Point vector(Point p) const { return x * p.x + y * p.y; }
    Point map(Point p) const { return vector(p) + origin; }
    float determinant() const { return x.x * y.y - x.y * y.x; }
    float scale() const { return std::sqrt(std::max(x.dot(x), y.dot(y))); }

    bool append(const Transform& t) {
        *this = {vector(t.x), vector(t.y), map(t.origin)};
        return x.span() <= 1000000 && y.span() <= 1000000 && origin.span() <= 1000000;
    }

    bool parse(Text list) {
        Numbers n{list};
        while (n.next()) {
            const size_t start = n.i;
            const size_t end = list.find_first_of("( \n\t\r", start);
            if (end == list.npos)
                return false;
            const auto name = list.substr(start, end - start);
            n.i = end;
            if (n.next() != '(')
                return false;
            ++n.i;
            float a[6]{};
            int count = 0;
            while (n.next() != ')') {
                if (count == 6 || !n.read(a[count++]))
                    return false;
            }
            ++n.i;
            Transform t;
            if (name == "matrix" && count == 6) {
                t = {{a[0], a[1]}, {a[2], a[3]}, {a[4], a[5]}};
            } else if (name == "translate" && (count == 1 || count == 2)) {
                t.origin = {a[0], a[1]};
            } else if (name == "scale" && (count == 1 || count == 2)) {
                t.x.x = a[0];
                t.y.y = count == 1 ? a[0] : a[1];
            } else if (name == "rotate" && (count == 1 || count == 3)) {
                const float angle = std::fmod(a[0], 360.f) * (tau / 360);
                t.x = {std::cos(angle), std::sin(angle)};
                t.y = {-t.x.y, t.x.x};
                const Point pivot{a[1], a[2]};
                t.origin = pivot - t.vector(pivot);
            } else if ((name == "skewX" || name == "skewY") && count == 1) {
                const float slope = std::tan(std::fmod(a[0], 180.f) * (tau / 360));
                (name == "skewX" ? t.y.x : t.x.y) = slope;
            } else {
                return false;
            }
            if (!append(t))
                return false;
        }
        return true;
    }
};

bool fraction(Text value, float& x, float basis = 1) {
    if (value.empty())
        return true;
    if (value.back() == '%') {
        if (!length(value.substr(0, value.size() - 1), x))
            return false;
        x *= 0.01f * basis;
        return true;
    }
    return length(value, x);
}

struct Stop {
    float offset = 0;
    CssColor color;

    bool read(const Attrs& a, float minimum) {
        if (!fraction(valueOf(a, "offset"), offset))
            return false;
        offset = std::clamp(offset, minimum, 1.f);
        float opacity = 1;
        const auto c = valueOf(a, "stop-color");
        if (!c.empty() && !cssColor(c, color))
            return false;
        if (!fraction(valueOf(a, "stop-opacity"), opacity))
            return false;
        for (const auto& d : Css::declarations(valueOf(a, "style"))) {
            if (d.name == "stop-color" && !cssColor(d.value, color))
                return false;
            const bool alpha = d.name == "stop-opacity";
            if (alpha && !fraction(d.value, opacity))
                return false;
        }
        color.alpha = uint8_t(color.alpha * std::clamp(opacity, 0.f, 1.f) + 0.5f);
        return true;
    }
};

struct Gradient {
    Text id;
    Transform transform;
    Point start, axis;
    bool radial = false, relative = true;
    Stop stops[12];
    int count = 0;

    bool read(const StartTag& tag, Text body, Point viewport, const Gradient* base) {
        const auto& a = tag.attrs;
        id = valueOf(a, "id");
        const auto units = valueOf(a, "gradientUnits");
        const auto spread = valueOf(a, "spreadMethod");
        if (!spread.empty() && spread != "pad")
            return false;
        if (base && !a.has("gradientTransform"))
            transform = base->transform;
        relative = units.empty() ? !base || base->relative : units == "objectBoundingBox";
        if (!units.empty() && !relative && units != "userSpaceOnUse")
            return false;
        if (!transform.parse(valueOf(a, "gradientTransform")))
            return false;
        const Point size = relative ? Point{1, 1} : viewport;
        radial = tag.name == "radialgradient";
        if (radial) {
            start = size * 0.5f;
            const float diagonal = std::sqrt(size.dot(size) * 0.5f);
            axis.x = diagonal * 0.5f;
            const bool ok = fraction(valueOf(a, "cx"), start.x, size.x) &&
                            fraction(valueOf(a, "cy"), start.y, size.y) &&
                            fraction(valueOf(a, "r"), axis.x, diagonal);
            if (!ok || axis.x < 0 || a.has("fr"))
                return false;
            Point focus = start;
            const bool centered = fraction(valueOf(a, "fx"), focus.x, size.x) &&
                                  fraction(valueOf(a, "fy"), focus.y, size.y) &&
                                  focus.x == start.x && focus.y == start.y;
            if (!centered)
                return false;
        } else {
            Point end{size.x, 0};
            const bool ok = fraction(valueOf(a, "x1"), start.x, size.x) &&
                            fraction(valueOf(a, "y1"), start.y, size.y) &&
                            fraction(valueOf(a, "x2"), end.x, size.x) &&
                            fraction(valueOf(a, "y2"), end.y, size.y);
            if (!ok)
                return false;
            axis = end - start;
        }
        TagReader reader(body);
        StartTag stop;
        while (!reader.done()) {
            if (reader.next(stop) != TagReader::Step::Tag)
                continue;
            if (stop.name != "stop" || count == 12)
                return false;
            const float min = count ? stops[count-1].offset : 0;
            if (!stops[count].read(stop.attrs, min))
                return false;
            ++count;
        }
        if (!count && base) {
            count = base->count;
            std::copy_n(base->stops, count, stops);
        }
        return count != 0;
    }

    CssColor sample(Point p) const {
        const Point d = p - start;
        const float norm = axis.dot(axis);
        if (norm < 1e-20f)
            return stops[count-1].color;
        const float t = radial ? std::sqrt(d.dot(d) / norm) : d.dot(axis) / norm;
        int i = 0;
        while (i < count && stops[i].offset <= t)
            ++i;
        if (i == 0 || i == count)
            return stops[i ? i-1 : 0].color;
        const auto& a = stops[i-1];
        const auto& b = stops[i];
        const float weight = (t - a.offset) / (b.offset - a.offset);
        const auto mix = [weight](uint8_t l, uint8_t r) {
            return uint8_t(l + (int(r) - l) * weight + 0.5f);
        };
        CssColor result{0, mix(a.color.alpha, b.color.alpha)};
        for (int shift = 0; shift < 24; shift += 8)
            result.rgb |= uint32_t(mix(a.color.rgb >> shift, b.color.rgb >> shift)) << shift;
        return result;
    }
};

bool gradientTag(Text name) {
    return name == "lineargradient" || name == "radialgradient";
}

// Resolve local references in either order. Views stay valid during this render only.
struct Gradients {
    Css styles;
    size_t styleBytes = 0;
    static constexpr int limit = 32;
    Gradient entries[limit];
    int count = 0;

    bool collect(Text source, Point viewport) {
        const bool plain = source.find("url(") == source.npos && source.find("<style") == source.npos;
        if (plain)
            return true;
        TagReader reader(source);
        StartTag tag;
        while (!reader.done()) {
            if (reader.next(tag) != TagReader::Step::Tag)
                continue;
            if (tag.name == "style") {
                const auto css = reader.content(tag);
                styleBytes += css.size();
                if (styleBytes > 8192)
                    return false;
                styles.parse(css);
                continue;
            }
            if (!gradientTag(tag.name))
                continue;
            if (count == limit)
                return false;
            auto href = valueOf(tag.attrs, "href");
            if (href.empty())
                href = valueOf(tag.attrs, "xlink:href");
            const auto body = reader.content(tag);
            const auto* base = href.substr(0, 1) == "#" ? find(href.substr(1)) : nullptr;
            if (!href.empty() && !base)
                continue;
            if (entries[count].read(tag, body, viewport, base))
                ++count;
            else
                entries[count] = {};
        }
        return true;
    }

    const Gradient* find(Text id) const {
        for (int i = 0; i < count; ++i) {
            if (!id.empty() && entries[i].id == id)
                return &entries[i];
        }
        return nullptr;
    }
};

struct Paint {
    const Gradients* palette = nullptr;
    const Gradient *fillGradient = nullptr, *strokeGradient = nullptr;
    Transform transform;
    CssColor fill, stroke{0, 0}, color;
    float width = 1, fontSize = 16;
    bool bold = false;
    bool evenOdd = false;
    Text clipId, maskId;
    Transform clipTransform, maskTransform;

    bool property(Text name, Text value) {
        if (name == "font-size")
            return length(value, fontSize) && fontSize > 0 && fontSize <= 512;
        if (name == "font-weight")
            bold = value == "bold" || value == "700" || value == "800" || value == "900";
        if (name == "stroke-width")
            return length(value, width) && width >= 0;
        if (name == "fill-rule")
            evenOdd = value == "evenodd";
        if (name == "transform" || name == "clip-path" || name == "mask")
            return false;
        if (name != "stroke" && name != "fill" && name != "color")
            return true;
        CssColor& paint = name == "fill" ? fill : name == "stroke" ? stroke : color;
        if (name != "color") {
            auto& gradient = name == "fill" ? fillGradient : strokeGradient;
            gradient = nullptr;
            if (value.substr(0, 4) == "url(" && value.back() == ')') {
                auto ref = value.substr(4, value.size() - 5);
                const bool quoted = ref.size() >= 2 && ref.front() == ref.back() &&
                                    (ref.front() == '"' || ref.front() == '\'');
                if (quoted)
                    ref = ref.substr(1, ref.size() - 2);
                if (ref.empty() || ref.front() != '#')
                    return false;
                gradient = palette->find(ref.substr(1));
                return gradient != nullptr;
            }
        }
        if (value == "none")
            paint.alpha = 0;
        else if (value == "currentColor" || value == "currentcolor")
            paint = color;
        else
            return cssColor(value, paint);
        return true;
    }

    bool reference(Text value, Text& id, Transform& map) const {
        if (value.empty() || value == "none")
            return true;
        const bool local = value.size() > 6 && value.substr(0, 5) == "url(#" && value.back() == ')';
        if (!local || !id.empty())
            return false;
        id = value.substr(5, value.size() - 6);
        map = transform;
        return true;
    }

    bool apply(const Attrs& a, Text tag = {}) {
        const auto inlineStyle = valueOf(a, "style");
        const CssElement el{tag, valueOf(a, "id"), valueOf(a, "class"), a.text(), {}};
        const bool match = palette->styleBytes && !tag.empty();
        const auto style = match ? palette->styles.cascade(el, inlineStyle) : Css::declarations(inlineStyle);
        // currentColor is independent of attribute order.
        const auto c = valueOf(a, "color");
        if (!c.empty() && !property("color", c))
            return false;
        for (const auto& d : style) {
            if (d.name == "color" && !property(d.name, d.value))
                return false;
        }
        size_t pos = 0;
        Text name, value;
        while (a.next(pos, name, value)) {
            if (name == "clip-path" || name == "mask")
                continue;
            if (name == "transform") {
                if (!transform.parse(value))
                    return false;
                continue;
            }
            if (name != "color" && !property(name, value))
                return false;
        }
        const bool validClip = reference(valueOf(a, "clip-path"), clipId, clipTransform);
        if (!validClip)
            return false;
        if (!reference(valueOf(a, "mask"), maskId, maskTransform))
            return false;
        for (const auto& d : style) {
            if (!property(d.name, d.value))
                return false;
        }
        return true;
    }
};

struct Viewport {
    Point origin, units, layout;
    Point scale{1, 1};

    bool init(const Attrs& attrs, Bitmap& bitmap, Point target, bool external, ImageStyle style, bool trim) {
        Point size, min, box;
        const auto viewBox = valueOf(attrs, "viewBox");
        if (!viewBox.empty()) {
            Numbers n{viewBox};
            if (!n.read(min) || !n.read(box) || n.next())
                return false;
            if (box.x < 0.001f || box.y < 0.001f)
                return false;
            const auto aspect = valueOf(attrs, "preserveAspectRatio");
            const bool centered = aspect == "xMidYMid" || aspect == "xMidYMid meet";
            if (!aspect.empty() && !centered)
                return false;
        }
        const bool sized = coord(attrs, "width", size.x) && coord(attrs, "height", size.y);
        if (!sized)
            return false;
        if (!viewBox.empty()) {
            if (!attrs.has("width"))
                size.x = size.y > 0 ? size.y * box.x / box.y : box.x;
            if (!attrs.has("height"))
                size.y = size.x * box.y / box.x;
        }
        // A replaced image without viewBox scales from its natural dimensions.
        const Point natural = size;
        const bool autoWidth = target.x <= 0;
        if (target.x > 0 || target.y > 0) {
            const Point ratio = size.x > 0 && size.y > 0 ? size : box;
            if (target.x <= 0 || target.y <= 0) {
                if (ratio.x <= 0 || ratio.y <= 0)
                    return false;
                if (target.x <= 0)
                    target.x = target.y * ratio.x / ratio.y;
                else
                    target.y = target.x * ratio.y / ratio.x;
            }
            size = target;
        }
        if (style.maxHeight > 0 && size.y > style.maxHeight) {
            if (autoWidth)
                size.x *= style.maxHeight / size.y;
            size.y = style.maxHeight;
        }
        const bool scalable = external || (!viewBox.empty() && size.span() <= 4096);
        const bool fit = scalable && size.x > 0 && size.y > 0;
        if (fit && viewBox.empty())
            box = natural.x > 0 && natural.y > 0 ? natural : size;
        layout = size;
        if (fit) {
            const int available = 2*maxPixels - livePixels;
            if (available < 1)
                return false;

            const float share = std::min<float>(maxPixels, std::max(1024, available/2));
            // Rounding both sides up must not put an inline surface over budget.
            const float limit = external ? share : std::min<float>(share, maxPixels - maxSide);
            // A centered viewBox can leave most of the viewport transparent.
            // Keep the original pixel grid and omit equal whole-pixel strips
            // only if the resulting bitmap fits at native resolution.
            const bool canTrimToFit = trim && !viewBox.empty() && style.mode == Fit::Contain &&
                size.span() <= 4096 && (size.x * size.y > limit || size.span() > maxSide);
            if (canTrimToFit) {
                const Point content = box * std::min(size.x / box.x, size.y / box.y);
                const Point gap = (size - content) * .5f;
                const Point cut{std::max(0.f, std::floor(gap.x) - 1), std::max(0.f, std::floor(gap.y) - 1)};
                const Point cropped = size - cut * 2;
                const bool fitsBitmap = cropped.span() <= maxSide &&
                    std::round(cropped.x) * std::round(cropped.y) <= limit;
                if (fitsBitmap) {
                    bitmap.trimX = cut.x > 0;
                    bitmap.trimY = cut.y > 0;
                    size = cropped;
                }
            }
            const float edge = maxSide / size.span();
            const float area = std::sqrt(limit / (size.x * size.y));
            if (!bitmap.trimX && !bitmap.trimY)
                size = size * std::min({1.f, edge, area});
        }
        if (size.x < 1 || size.y < 1 || size.span() > maxSide)
            return false;
        units = fit || !viewBox.empty() ? box : size;
        bitmap.width = int(size.x + 0.5f);
        bitmap.height = int(size.y + 0.5f);
        if (fit || !viewBox.empty()) {
            if (box.x <= 0 || box.y <= 0)
                return false;
            scale = {size.x / box.x, size.y / box.y};
            if (!viewBox.empty()) {
                const bool cover = style.mode != Fit::Contain;
                const float k = cover ? std::max(scale.x, scale.y) : std::min(scale.x, scale.y);
                scale = {k, k};
                origin = (size - box * k) * 0.5f - min * k;
                if (style.mode == Fit::CoverTop)
                    origin.y = -min.y * k;
            }
        }
        return bitmap.allocate(external);
    }
};

struct Edge {
    Point a, b;
    bool implicit;
};

struct Path {
    Transform transform;
    float scale = 1;
    Edge edges[maxEdges];
    int count = 0;
    Point first, cursor, low, high;
    bool bounds = false;

    bool line(Point p, bool implicit = false) {
        const Point a = transform.map(cursor);
        const Point b = transform.map(p);
        if (count == maxEdges || b.span() > 1000000)
            return false;
        if (a.x != b.x || a.y != b.y) {
            if (bounds) {
                low = {std::min({low.x, cursor.x, p.x}), std::min({low.y, cursor.y, p.y})};
                high = {std::max({high.x, cursor.x, p.x}), std::max({high.y, cursor.y, p.y})};
            }
            edges[count++] = {a, b, implicit};
        }
        cursor = p;
        return true;
    }

    bool move(Point p) {
        if (!line(first, true))
            return false;
        first = cursor = p;
        return transform.map(p).span() <= 1000000;
    }

    bool cubic(Point c, Point d, Point end) {
        const auto start = cursor;
        const float span = (start - c).span() + (c - d).span() + (d - end).span();
        const int steps = int(std::clamp(std::sqrt(span * scale) * 2, 4.f, 48.f));
        for (int i = 1; i <= steps; ++i) {
            const float t = float(i) / steps, u = 1 - t;
            const Point p = start * (u*u*u) + c * (3*u*u*t) + d * (3*u*t*t) + end * (t*t*t);
            if (!line(p))
                return false;
        }
        return true;
    }

    // SVG 2, appendix B.2. Map the chord to a unit circle, then choose its centre.
    bool arc(Point r, float degrees, bool large, bool sweep, Point end) {
        if (end.x == cursor.x && end.y == cursor.y)
            return true;
        if (!r.x || !r.y)
            return line(end);
        const float angle = std::fmod(degrees, 360.f) * (tau / 360);
        const Point x{std::cos(angle), std::sin(angle)}, y{-x.y, x.x};
        const Point half = (cursor - end) * 0.5f;
        double rx = std::abs(r.x), ry = std::abs(r.y);
        double u = half.dot(x) / rx, v = half.dot(y) / ry;
        double length = std::sqrt(u*u + v*v);
        if (length > 1) {
            rx *= length;
            ry *= length;
            u /= length;
            v /= length;
            length = 1;
        }
        if (!length || std::max(rx, ry) > 1000000)
            return false;
        const double side = (large == sweep ? -1 : 1) * std::sqrt(1 - length*length);
        const double cx = side * v / length, cy = -side * u / length;
        const Point center = (cursor + end) * 0.5f + x * float(rx*cx) + y * float(ry*cy);
        const float start = std::atan2(float(v - cy), float(u - cx));
        float span = 2 * std::asin(float(length));
        if (large)
            span = tau - span;
        if (!sweep)
            span = -span;
        const float size = float(std::max(rx, ry)) * scale;
        const int steps = int(std::ceil(std::clamp(std::sqrt(size), 3.f, 24.f) * std::abs(span)));
        for (int i = 1; i < steps; ++i) {
            const float a = start + span * i / steps;
            const auto p = center + x * (float(rx)*std::cos(a)) + y * (float(ry)*std::sin(a));
            if (!line(p))
                return false;
        }
        return line(end);
    }

    bool commands(Text text) {
        Numbers n{text};
        char command = 0, previous = 0;
        Point control;
        while (const char token = n.next()) {
            const bool letter = (token >= 'A' && token <= 'Z') || (token >= 'a' && token <= 'z');
            if (letter) {
                command = token;
                ++n.i;
            }
            const bool relative = command >= 'a';
            const char op = relative ? command - 'a' + 'A' : command;
            if (!previous && op != 'M')
                return false;
            const Point offset = relative ? cursor : Point{};
            Point p, a, b;
            if (op == 'Z') {
                if (!line(first))
                    return false;
                command = 0;
            } else if (op == 'H' || op == 'V') {
                float v;
                if (!n.read(v))
                    return false;
                p = op == 'H' ? Point{v + offset.x, cursor.y} : Point{cursor.x, v + offset.y};
                if (!line(p))
                    return false;
            } else if (op == 'M' || op == 'L') {
                if (!n.read(p))
                    return false;
                if (op == 'M') {
                    if (!move(p + offset))
                        return false;
                    command = relative ? 'l' : 'L';
                } else if (!line(p + offset))
                    return false;
            } else if (op == 'A') {
                float rotation;
                bool large, sweep;
                if (!n.read(a) || !n.read(rotation))
                    return false;
                if (!n.flag(large) || !n.flag(sweep) || !n.read(p))
                    return false;
                if (!arc(a, rotation, large, sweep, p + offset))
                    return false;
            } else if (op == 'Q' || op == 'T' || op == 'S' || op == 'C') {
                if (op == 'Q' || op == 'C') {
                    if (!n.read(a))
                        return false;
                    a = a + offset;
                } else {
                    const bool smooth = op == 'T' ? previous == 'T' || previous == 'Q'
                                                   : previous == 'S' || previous == 'C';
                    a = smooth ? cursor * 2 - control : cursor;
                }
                const bool quadratic = op == 'Q' || op == 'T';
                if (!quadratic && !n.read(b))
                    return false;
                if (!n.read(p))
                    return false;
                p = p + offset;
                control = quadratic ? a : b + offset;
                b = quadratic ? (p + a * 2) * (1.f / 3) : control;
                if (quadratic)
                    a = (cursor + a * 2) * (1.f / 3);
                if (!cubic(a, b, p))
                    return false;
            } else {
                return false;
            }
            previous = op;
        }
        return previous && line(first, true);
    }

    bool shape(const StartTag& tag) {
        count = 0;
        first = cursor = {};
        low = {1e30f, 1e30f};
        high = {-1e30f, -1e30f};
        scale = transform.scale();
        const auto& a = tag.attrs;
        const auto& name = tag.name;
        if (name == "path")
            return commands(valueOf(a, "d"));
        if (name == "polyline" || name == "polygon") {
            const auto points = valueOf(a, "points");
            Numbers n{points};
            Point p;
            if (!n.read(p) || !move(p))
                return false;
            while (n.next()) {
                if (!n.read(p) || !line(p))
                    return false;
            }
            return count && line(first, name == "polyline");
        }
        Point p, end;
        if (name == "line") {
            return coord(a, "x1", p.x) && coord(a, "y1", p.y) && coord(a, "x2", end.x) &&
                   coord(a, "y2", end.y) && move(p) && line(end) && line(p, true);
        }
        if (name == "rect") {
            const bool valid = coord(a, "x", p.x) && coord(a, "y", p.y) &&
                               coord(a, "width", end.x) && coord(a, "height", end.y);
            if (!valid || end.x <= 0 || end.y <= 0)
                return false;
            end = p + end;
            Point r;
            if (!coord(a, "rx", r.x) || !coord(a, "ry", r.y))
                return false;
            if (!a.has("rx"))
                r.x = r.y;
            if (!a.has("ry"))
                r.y = r.x;
            if (r.x <= 0 || r.y <= 0)
                return move(p) && line({end.x, p.y}) && line(end) && line({p.x, end.y}) && line(p);
            const float x = std::min(r.x, (end.x - p.x) / 2);
            const float y = std::min(r.y, (end.y - p.y) / 2);
            constexpr float k = 0.44771525f;
            return move({p.x + x, p.y}) && line({end.x - x, p.y}) &&
                   cubic({end.x - x*k, p.y}, {end.x, p.y + y*k}, {end.x, p.y + y}) &&
                   line({end.x, end.y - y}) &&
                   cubic({end.x, end.y - y*k}, {end.x - x*k, end.y}, {end.x - x, end.y}) &&
                   line({p.x + x, end.y}) &&
                   cubic({p.x + x*k, end.y}, {p.x, end.y - y*k}, {p.x, end.y - y}) &&
                   line({p.x, p.y + y}) &&
                   cubic({p.x, p.y + y*k}, {p.x + x*k, p.y}, first);
        }
        if (name != "ellipse" && name != "circle")
            return false;
        if (!coord(a, "cx", p.x) || !coord(a, "cy", p.y))
            return false;
        Point r;
        if (name == "circle") {
            if (!coord(a, "r", r.x))
                return false;
            r.y = r.x;
        } else if (!coord(a, "rx", r.x) || !coord(a, "ry", r.y))
            return false;
        if (r.x <= 0 || r.y <= 0 || !move({p.x + r.x, p.y}))
            return false;
        const int steps = int(std::clamp(std::sqrt(r.span() * scale) * 6, 16.f, 96.f));
        for (int i = 1; i < steps; ++i) {
            const float a = tau * i / steps;
            if (!line({p.x + r.x * std::cos(a), p.y + r.y * std::sin(a)}))
                return false;
        }
        return line(first);
    }
};

// Blend a covered sample into a straight-alpha ARGB canvas.
void blend(uint32_t& dst, CssColor paint, unsigned coverage) {
    const unsigned alpha = (paint.alpha * coverage + 2) / 4;
    if (!alpha)
        return;
    const unsigned tail = ((dst >> 24) * (255 - alpha) + 127) / 255;
    const unsigned out = alpha + tail;
    uint32_t color = out << 24;
    for (unsigned shift = 0; shift < 24; shift += 8) {
        const unsigned src = (paint.rgb >> shift) & 255;
        const unsigned old = (dst >> shift) & 255;
        color |= ((src * alpha + old * tail + out / 2) / out) << shift;
    }
    dst = color;
}

struct Raster {
    Gradients palette;
    Path path;
    Paint paints[9];
    P::Ptr<Path> clip, stencil;
    uint8_t mask[maxSide * 2];
    Text document;
    int shapes = 0;

    // Look up fragments in the same document. Every scan costs the full document size.
    bool lookup(Text id, StartTag& def, Text& content) {
        budget -= int(document.size());
        if (budget < 0 || id.empty())
            return false;
        TagReader reader(document);
        while (!reader.done()) {
            if (reader.next(def) != TagReader::Step::Tag)
                continue;
            if (valueOf(def.attrs, "id") == id) {
                content = reader.content(def);
                return true;
            }
        }
        return false;
    }

    bool instance(StartTag& tag, Text& content, Transform& map) {
        auto href = valueOf(tag.attrs, "href");
        if (href.empty())
            href = valueOf(tag.attrs, "xlink:href");
        Transform offset;
        const bool placed = coord(tag.attrs, "x", offset.origin.x) && coord(tag.attrs, "y", offset.origin.y);
        const bool local = href.substr(0, 1) == "#";
        if (!local || !placed || !map.append(offset))
            return false;
        return lookup(href.substr(1), tag, content);
    }

    // A single mask shape supplies coverage. Its fill controls the opacity.
    const Gradient* maskGradient = nullptr;
    Transform maskMap;
    CssColor maskColor;
    bool alphaOnly = false;
    bool prepareClip(P::Ptr<Path>& out, Text id, Transform map, bool isMask) {
        if (id.empty())
            return true;
        StartTag def;
        Text content;
        if (!lookup(id, def, content))
            return false;
        if (def.name != (isMask ? "mask" : "clippath"))
            return false;
        const auto units = valueOf(def.attrs, isMask ? "maskContentUnits" : "clipPathUnits");
        if (!units.empty() && units != "userSpaceOnUse")
            return false;
        Paint region;
        region.palette = &palette;
        region.transform = map;
        if (!region.apply(def.attrs))
            return false;
        if (isMask) {
            alphaOnly = valueOf(def.attrs, "mask-type") == "alpha";
            for (const auto& decl : Css::declarations(valueOf(def.attrs, "style"))) {
                if (decl.name == "mask-type")
                    alphaOnly = decl.value == "alpha";
            }
        }
        TagReader children(content);
        StartTag child;
        bool seen = false;
        while (!children.done()) {
            if (children.next(child) != TagReader::Step::Tag)
                continue;
            if (gradientTag(child.name) || child.name == "defs") {
                children.content(child);
                continue;
            }
            if (seen || !region.apply(child.attrs))
                return false;
            if (child.name == "use") {
                Text body;
                if (!instance(child, body, region.transform))
                    return false;
                if (!region.apply(child.attrs))
                    return false;
            }
            if (!out)
                out = P::create<Path>();
            if (!out)
                return false;
            out->transform = region.transform;
            out->bounds = isMask && region.fillGradient;
            if (!out->shape(child))
                return false;
            if (isMask) {
                maskColor = region.fill;
                maskGradient = region.fillGradient;
                const bool valid = !maskGradient || gradientMap(*out, *maskGradient, maskMap);
                if (!valid)
                    return false;
            }
            seen = true;
        }
        return seen;
    }

    struct Crossing { float x; int winding; };
    Crossing hits[maxEdges];
    uint8_t samples[maxSide * 2];
    uint8_t coverage[maxSide];
    int budget = 4000000;

    // Sample at the centres of four subpixels. Fill by crossing count or winding.
    void fillRow(const Path& shape, uint8_t* row, float y, int width, bool evenOdd) {
        int n = 0;
        for (int i = 0; i < shape.count; ++i) {
            const auto& e = shape.edges[i];
            if ((e.a.y > y) == (e.b.y > y))
                continue;
            const float t = (y - e.a.y) / (e.b.y - e.a.y);
            hits[n++] = {e.a.x + t * (e.b.x - e.a.x), e.b.y > e.a.y ? 1 : -1};
        }
        std::sort(hits, hits + n, [](Crossing a, Crossing b) { return a.x < b.x; });
        int winding = 0;
        int left = 0;
        for (int i = 0; i < n; ++i) {
            const int right = std::clamp(int(std::ceil(hits[i].x * 2 - 0.5f)), 0, width * 2);
            if (evenOdd ? (winding & 1) : winding)
                std::fill(row + left, row + right, 1);
            winding += hits[i].winding;
            left = right;
        }
    }

    // Union the segments first so overlapping round joins keep the stroke's opacity.
    bool strokeRow(float y, int width, float radius, Point margin, const Transform& inverse) {
        for (int i = 0; i < path.count; ++i) {
            const auto& e = path.edges[i];
            if (e.implicit)
                continue;
            const float low = std::min(e.a.y, e.b.y) - margin.y;
            const float high = std::max(e.a.y, e.b.y) + margin.y;
            if (y < low || y > high)
                continue;
            // Measure distances in the path's own coordinates, even under shear.
            const Point d = inverse.vector(e.b - e.a);
            const float size = d.dot(d);
            if (size < 1e-10f)
                continue;
            const float start = std::min(e.a.x, e.b.x) - margin.x;
            const float end = std::max(e.a.x, e.b.x) + margin.x;
            const int left = std::clamp(int(start * 2), 0, width * 2);
            const int right = std::clamp(int(end * 2 + 1), 0, width * 2);
            budget -= right - left;
            if (budget < 0)
                return false;
            for (int x = left; x < right; ++x) {
                const Point p = inverse.vector(Point{x * 0.5f + 0.25f, y} - e.a);
                const auto delta = p - d * std::clamp(p.dot(d) / size, 0.f, 1.f);
                if (delta.dot(delta) <= radius * radius)
                    samples[x] = 1;
            }
        }
        return true;
    }

    bool gradientMap(const Path& shape, const Gradient& gradient, Transform& inverse) const {
        auto t = shape.transform;
        if (gradient.relative) {
            const Point extent = shape.high - shape.low;
            const Transform box{{extent.x, 0}, {0, extent.y}, shape.low};
            if (!t.append(box))
                return false;
        }
        if (!t.append(gradient.transform))
            return false;
        const float det = t.determinant();
        if (std::abs(det) < 1e-12f)
            return false;
        inverse.x = {t.y.y / det, -t.x.y / det};
        inverse.y = {-t.y.x / det, t.x.x / det};
        inverse.origin = inverse.vector(t.origin) * -1;
        return true;
    }

    bool draw(Bitmap& bitmap, const Paint& paint, bool stroke) {
        const auto color = stroke ? paint.stroke : paint.fill;
        const float radius = paint.width / 2;
        const auto* gradient = stroke ? paint.strokeGradient : paint.fillGradient;
        const bool invisible = !gradient && !color.alpha;
        if (invisible || !path.count || (stroke && !radius))
            return true;
        Transform map;
        if (gradient && !gradientMap(path, *gradient, map))
            return false;
        Point margin;
        Transform inverse;
        if (stroke) {
            const auto& t = path.transform;
            const float k = 1 / t.determinant();
            inverse.x = {t.y.y * k, -t.x.y * k};
            inverse.y = {-t.y.x * k, t.x.x * k};
            const Point dx{t.x.x, t.y.x}, dy{t.x.y, t.y.y};
            margin.x = std::min(radius * std::sqrt(dx.dot(dx)), 2000000.f);
            margin.y = std::min(radius * std::sqrt(dy.dot(dy)), 2000000.f);
        }
        const int w = bitmap.width;
        float top = float(bitmap.height), bottom = 0;
        for (int i = 0; i < path.count; ++i) {
            top = std::min({top, path.edges[i].a.y, path.edges[i].b.y});
            bottom = std::max({bottom, path.edges[i].a.y, path.edges[i].b.y});
        }
        // The viewBox is not a clip. Retry with the full viewport if any
        // geometry, including a transformed stroke, reaches a removed strip.
        const bool outsideVerticalBounds = bitmap.trimY && (top < margin.y || bottom + margin.y > bitmap.height);
        if (outsideVerticalBounds)
            return false;
        if (bitmap.trimX) {
            for (int i = 0; i < path.count; ++i) {
                const auto& edge = path.edges[i];
                const bool outsideHorizontalBounds = std::min(edge.a.x, edge.b.x) < margin.x || std::max(edge.a.x, edge.b.x) + margin.x > w;
                if (outsideHorizontalBounds)
                    return false;
            }
        }
        const int first = std::max(0, int(std::floor(top - margin.y)));
        const int end = std::min(bitmap.height, int(std::ceil(bottom + margin.y)));
        if (first >= end)
            return true;
        const Path* regions[] = {paint.clipId.empty() ? nullptr : clip.get(),
                                 paint.maskId.empty() ? nullptr : stencil.get()};
        int clipping = 0;
        for (auto* region : regions) {
            if (region)
                clipping += region->count + w;
        }
        budget -= (end - first) * (w + path.count + clipping) * 2;
        if (budget < 0)
            return false;
        for (int y = first; y < end; ++y) {
            std::fill_n(coverage, w, 0);
            for (int row = 0; row < 2; ++row) {
                std::fill_n(samples, 2 * w, 0);
                const float sy = y + row * 0.5f + 0.25f;
                if (!stroke)
                    fillRow(path, samples, sy, w, paint.evenOdd);
                else if (!strokeRow(sy, w, radius, margin, inverse))
                    return false;
                for (auto* region : regions) {
                    if (!region)
                        continue;
                    std::fill_n(mask, 2 * w, 0);
                    fillRow(*region, mask, sy, w, false);
                    for (int x = 0; x < 2*w; ++x)
                        samples[x] &= mask[x];
                }
                for (int x = 0; x < w; ++x)
                    coverage[x] += samples[2*x] + samples[2*x+1];
            }
            for (int x = 0; x < w; ++x) {
                if (!coverage[x])
                    continue;
                const Point p{x + 0.5f, y + 0.5f};
                auto sample = gradient ? gradient->sample(map.map(p)) : color;
                if (!paint.maskId.empty()) {
                    auto m = maskGradient ? maskGradient->sample(maskMap.map(p)) : maskColor;
                    if (!alphaOnly) {
                        const unsigned luma = 54 * (m.rgb >> 16) + 183 * ((m.rgb >> 8) & 255) + 19 * (m.rgb & 255);
                        m.alpha = uint8_t((m.alpha * luma + 32640) / 65280);
                    }
                    sample.alpha = uint8_t((sample.alpha * m.alpha + 127) / 255);
                }
                blend(bitmap.data[y*w+x], sample, coverage[x]);
            }
        }
        return true;
    }

#ifndef LVGL_MOCK_ENABLED
    // Map the destination pixel centres back into a glyph or a decoded PNG.
    bool stamp(Bitmap& dst, const lv_draw_buf_t& src, Transform map, CssColor ink) {
        const bool glyph = src.header.cf == LV_COLOR_FORMAT_A8;
        if (!glyph && src.header.cf != LV_COLOR_FORMAT_ARGB8888)
            return false;
        const float det = map.determinant();
        if (std::abs(det) < 1e-20f)
            return true;
        const Point u = map.x * src.header.w, v = map.y * src.header.h;
        Point lo = map.origin, hi = lo;
        for (auto p : {lo + u, lo + v, lo + u + v}) {
            lo.x = std::min(lo.x, p.x);
            lo.y = std::min(lo.y, p.y);
            hi.x = std::max(hi.x, p.x);
            hi.y = std::max(hi.y, p.y);
        }
        const int x0 = int(std::clamp(lo.x, 0.f, float(dst.width)));
        const int x1 = int(std::clamp(std::ceil(hi.x), 0.f, float(dst.width)));
        const int y0 = int(std::clamp(lo.y, 0.f, float(dst.height)));
        const int y1 = int(std::clamp(std::ceil(hi.y), 0.f, float(dst.height)));
        budget -= (x1 - x0) * (y1 - y0);
        if (budget < 0)
            return false;
        const Transform inv{{map.y.y / det, -map.x.y / det}, {-map.y.x / det, map.x.x / det}, {}};
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                const Point p = inv.vector(Point{x + 0.5f, y + 0.5f} - map.origin);
                const bool inside = p.x >= 0 && p.y >= 0 && p.x < src.header.w && p.y < src.header.h;
                if (!inside)
                    continue;
                const auto* row = src.data + int(p.y) * src.header.stride;
                CssColor color = ink;
                if (glyph)
                    color.alpha = uint8_t(ink.alpha * row[int(p.x)] / 255);
                else {
                    const auto* b = row + 4 * int(p.x);
                    color = {uint32_t(b[2] << 16 | b[1] << 8 | b[0]), b[3]};
                }
                blend(dst.data[y*dst.width+x], color, 4);
            }
        }
        return true;
    }

    bool lettering(Bitmap& dst, const Paint& paint, Point pen, Text text) {
        if (text.empty() || text.size() > 512 || paint.fillGradient)
            return false;
        const auto* font = Font::get(std::min(32, int(paint.fontSize + 0.5f)), paint.bold);
        const float k = paint.fontSize / Font::sizeOf(font);
        while (!text.empty()) {
            uint32_t cp = uint8_t(text.front());
            text.remove_prefix(1);
            if (cp >= 128) {
                if (cp < 194 || cp > 244)
                    return false;
                const int n = cp < 224 ? 1 : cp < 240 ? 2 : 3;
                cp &= 63 >> n;
                for (int i = 0; i < n; ++i) {
                    if (text.empty() || (text.front() & 192) != 128)
                        return false;
                    cp = (cp << 6) | (text.front() & 63);
                    text.remove_prefix(1);
                }
            }
            if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
                return false;
            if (cp == '<' || cp == '&')
                return false;
            lv_font_glyph_dsc_t g{};
            if (!lv_font_get_glyph_dsc(font, &g, cp, 0))
                return false;
            bool ok = true;
            if (g.box_w && g.box_h) {
                const Point top{pen.x + k*g.ofs_x, pen.y - k*(g.box_h + g.ofs_y)};
                auto map = paint.transform;
                auto* scratch = lv_draw_buf_create(g.box_w, g.box_h, LV_COLOR_FORMAT_A8, 0);
                ok = scratch && map.append({{k, 0}, {0, k}, top}) && g.format < LV_FONT_GLYPH_FORMAT_IMAGE;
                if (ok) {
                    const auto* buf = static_cast<const lv_draw_buf_t*>(lv_font_get_glyph_bitmap(&g, scratch));
                    ok = buf && stamp(dst, *buf, map, paint.fill);
                }
                if (scratch)
                    lv_draw_buf_destroy(scratch);
            }
            lv_font_glyph_release_draw_data(&g);
            if (!ok)
                return false;
            pen.x += g.adv_w * k;
        }
        return true;
    }

    bool embed(Bitmap& dst, const Attrs& attrs, Transform map, Point pos) {
        auto href = valueOf(attrs, "href");
        if (href.empty())
            href = valueOf(attrs, "xlink:href");
        constexpr Text prefix = "data:image/png;base64,";
        if (href.substr(0, prefix.size()) != prefix)
            return false;
        href.remove_prefix(prefix.size());
        constexpr Text alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        P::String data;
        data.reserve(href.size() * 3 / 4);
        unsigned bits = 0, acc = 0;
        for (char c : href) {
            if (c == '=')
                break;
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                continue;
            const size_t index = alphabet.find(c);
            if (index == Text::npos)
                return false;
            acc = (acc << 6) | unsigned(index);
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                data.push_back(char(acc >> bits));
            }
        }
        if (!validPng(data, 256, 32768))
            return false;
        Point size;
        const bool sized = coord(attrs, "width", size.x) && coord(attrs, "height", size.y);
        if (!sized || size.x <= 0 || size.y <= 0)
            return false;
        budget -= int(data.size()) + 32768;
        const auto free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        if (budget < 0 || free < 512 * 1024)
            return false;
        lv_image_dsc_t image{};
        image.header.magic = LV_IMAGE_HEADER_MAGIC;
        image.header.cf = LV_COLOR_FORMAT_RAW_ALPHA;
        image.data = reinterpret_cast<const uint8_t*>(data.data());
        image.data_size = data.size();
        lv_image_decoder_dsc_t decoder{};
        lv_image_decoder_args_t args{};
        args.no_cache = true;
        const auto result = lv_image_decoder_open(&decoder, &image, &args);
        if (result != LV_RESULT_OK)
            return false;
        bool ok = false;
        if (const auto* buf = decoder.decoded) {
            const Point natural{float(buf->header.w), float(buf->header.h)};
            const float k = std::min(size.x / natural.x, size.y / natural.y);
            const Point offset = pos + (size - natural * k) * 0.5f;
            ok = map.append({{k, 0}, {0, k}, offset}) && stamp(dst, *buf, map, {});
        }
        lv_image_decoder_close(&decoder);
        return ok;
    }
#endif

    bool render(Bitmap& bitmap, Text source, const Paint& base, int floor = 0) {
        TagReader reader(source);
        StartTag tag;
        if (!floor)
            document = source;
        paints[floor] = base;
        int depth = floor;
        const int before = shapes;
        while (!reader.done()) {
            const auto rest = reader.rest();
            const auto step = reader.next(tag);
            if (step == TagReader::Step::End)
                break;
            if (step == TagReader::Step::Skip) {
                const auto start = rest.find('<');
                if (start != rest.npos && rest.substr(start, 4) == "</g>") {
                    if (depth == floor)
                        return false;
                    --depth;
                }
                continue;
            }
            const bool definition = tag.name == "defs" || gradientTag(tag.name) ||
                                    tag.name == "symbol" || tag.name == "mask" ||
                                    tag.name == "metadata" || tag.name == "clippath" || tag.name == "filter" ||
                                    tag.name == "sodipodi:namedview" || tag.name == "style";
            const bool info = tag.name == "title" || tag.name == "desc";
            if (definition || info) {
                reader.content(tag);
                continue;
            }
            Paint paint = paints[depth];
            if (!paint.apply(tag.attrs, tag.name))
                return false;
            if (tag.name == "use") {
                // Expand one level only. Nested instances and cycles fail closed.
                Text body;
                if (floor || !instance(tag, body, paint.transform))
                    return false;
                if (!paint.apply(tag.attrs, tag.name))
                    return false;
                if (tag.name == "g" || tag.name == "symbol") {
                    if (depth == 8)
                        return false;
                    if (!render(bitmap, body, paint, depth + 1))
                        return false;
                    continue;
                }
            }
            if (tag.name == "g") {
                if (tag.attrs.selfClosing())
                    continue;
                if (depth == 8)
                    return false;
                paints[++depth] = paint;
                continue;
            }
            path.transform = paint.transform;
            if (++shapes > 128)
                return false;
            // A singular transform suppresses this shape, not its siblings.
            if (std::abs(path.transform.determinant()) < 1e-20f)
                continue;
#ifndef LVGL_MOCK_ENABLED
            if (tag.name == "text" || tag.name == "image") {
                if (!paint.maskId.empty() || !paint.clipId.empty())
                    return false;
                Point pos;
                const bool placed = coord(tag.attrs, "x", pos.x) && coord(tag.attrs, "y", pos.y);
                if (!placed)
                    return false;
                if (tag.name == "text") {
                    const auto text = reader.content(tag);
                    if (!lettering(bitmap, paint, pos, text))
                        return false;
                } else if (!embed(bitmap, tag.attrs, paint.transform, pos))
                    return false;
                continue;
            }
#endif
            path.bounds = paint.fillGradient || paint.strokeGradient;
            if (!path.shape(tag))
                return false;
            const bool clipped = prepareClip(clip, paint.clipId, paint.clipTransform, false);
            if (!clipped)
                return false;
            const bool masked = prepareClip(stencil, paint.maskId, paint.maskTransform, true);
            if (!masked)
                return false;
            const bool drawn = draw(bitmap, paint, false) && draw(bitmap, paint, true);
            if (!drawn)
                return false;
        }
        return shapes > before && depth == floor;
    }
};

void release(lv_event_t* event) {
    P::Ptr<Bitmap> bitmap(static_cast<Bitmap*>(lv_event_get_user_data(event)));
}

lv_obj_t* renderOnce(lv_obj_t* parent, Text attributes, Text source, Point target, bool external,
                     ImageStyle style, bool allowTrim, bool& trimmed) {
    if (source.empty() || source.size() > maxDocumentBytes)
        return nullptr;
    auto bitmap = P::create<Bitmap>();
    auto raster = P::create<Raster>();
    Attrs attrs(attributes);
    Paint base;
    if (!external)
        base.color.rgb = lv_color_to_u32(lv_obj_get_style_text_color(parent, LV_PART_MAIN)) & 0xffffff;
    Viewport view;
    const bool ready = bitmap && raster && view.init(attrs, *bitmap, target, external, style, allowTrim);
    trimmed = bitmap && (bitmap->trimX || bitmap->trimY);
    if (!ready)
        return nullptr;
    if (!raster->palette.collect(source, view.units))
        return nullptr;
    base.palette = &raster->palette;
    if (!base.apply(attrs, "svg"))
        return nullptr;
    const Transform viewport{{view.scale.x, 0}, {0, view.scale.y}, view.origin};
    if (!base.transform.append(viewport))
        return nullptr;
    if (!raster->render(*bitmap, source, base))
        return nullptr;
    auto* canvas = lv_canvas_create(parent);
    lv_canvas_set_buffer(canvas, bitmap->data, bitmap->width, bitmap->height, LV_COLOR_FORMAT_ARGB8888);
#ifndef LVGL_MOCK_ENABLED
    // Sharing the raster budget must not shrink the image in the HTML layout.
    if (view.layout.span() <= 4096) {
        const int w = int(view.layout.x + 0.5f), h = int(view.layout.y + 0.5f);
        if (w != bitmap->width || h != bitmap->height) {
            lv_obj_set_size(canvas, w, h);
            lv_obj_update_layout(canvas);
            lv_image_set_inner_align(canvas, trimmed ? LV_IMAGE_ALIGN_CENTER : LV_IMAGE_ALIGN_STRETCH);
        }
    }
#endif
    lv_obj_add_event_cb(canvas, release, LV_EVENT_DELETE, bitmap.release());
    return canvas;
}

lv_obj_t* render(lv_obj_t* parent, Text attributes, Text source, Point target, bool external, ImageStyle style = {}) {
    bool trimmed = false;
    auto* image = renderOnce(parent, attributes, source, target, external, style, true, trimmed);
    if (image || !trimmed)
        return image;
    return renderOnce(parent, attributes, source, target, external, style, false, trimmed);
}

} // namespace

lv_obj_t* create(lv_obj_t* parent, Text attributes, Text source, int width) {
    return render(parent, attributes, source, {float(width), 0}, false);
}

// Image documents use only the SVG rasteriser. Never enter the HTML or script engine.
lv_obj_t* document(lv_obj_t* parent, Text xml, int width, int height, ImageStyle style) {
    if (xml.size() > maxDocumentBytes || xml.find('\0') != xml.npos)
        return nullptr;
    TagReader reader(xml);
    StartTag tag;
    while (!reader.done()) {
        if (reader.next(tag) != TagReader::Step::Tag)
            continue;
        if (tag.name == "?xml")
            continue;
        if (tag.name != "svg")
            return nullptr;
        const Point target{float(width), float(height)};
        return render(parent, tag.attrs.text(), reader.content(tag), target, true, style);
    }
    return nullptr;
}

} // namespace UI::Svg
