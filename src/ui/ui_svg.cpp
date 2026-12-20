#include "ui/ui_svg.h"

#include "ui/css_parser.h"
#include "ui/css_values.h"
#include "ui/ui_tag_reader.h"
#include <algorithm>
#include <cmath>

namespace UI::Svg {
namespace {
using Text = std::string_view;

// One ARGB surface per live drawing. Scratch storage lasts only until rasterisation.
constexpr int maxSide = 512;
constexpr int maxPixels = 65536;
constexpr int maxEdges = 512;
constexpr float tau = 6.28318530718f;
int livePixels = 0;

struct Bitmap {
    int width = 0, height = 0;
    uint32_t* data = nullptr;

    ~Bitmap() {
        if (data) {
            livePixels -= width * height;
            heap_caps_free(data);
        }
    }

    bool allocate() {
        const int size = width * height;
        if (size > maxPixels || livePixels + size > 2 * maxPixels)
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
    bool read(Point& p) { return read(p.x) && read(p.y); }
};

bool length(Text value, float& x) {
    Numbers n{value};
    return n.read(x) && (n.i == value.size() || value.substr(n.i) == "px");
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

struct Paint {
    CssColor fill, stroke{0, 0}, color;
    float width = 1;
    bool evenOdd = false;

    bool property(Text name, Text value) {
        if (name == "stroke-width")
            return length(value, width) && width >= 0;
        if (name == "fill-rule")
            evenOdd = value == "evenodd";
        if (name == "transform" || name == "clip-path" || name == "mask")
            return false;
        if (name != "stroke" && name != "fill" && name != "color")
            return true;
        CssColor& paint = name == "fill" ? fill : name == "stroke" ? stroke : color;
        if (value == "none")
            paint.alpha = 0;
        else if (value == "currentColor" || value == "currentcolor")
            paint = color;
        else
            return cssColor(value, paint);
        return true;
    }

    bool apply(const Attrs& a) {
        const auto style = Css::declarations(valueOf(a, "style"));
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
            if (name != "color" && !property(name, value))
                return false;
        }
        for (const auto& d : style) {
            if (!property(d.name, d.value))
                return false;
        }
        return true;
    }
};

struct Viewport {
    Point origin;
    float scale = 1;

    bool init(const Attrs& attrs, Bitmap& bitmap) {
        Point size, min, box;
        const auto viewBox = valueOf(attrs, "viewBox");
        if (!viewBox.empty()) {
            Numbers n{viewBox};
            if (!n.read(min) || !n.read(box) || n.next())
                return false;
            if (box.x < 0.001f || box.y < 0.001f)
                return false;
            const auto aspect = valueOf(attrs, "preserveAspectRatio");
            if (!aspect.empty() && aspect != "xMidYMid meet")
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
        if (size.x < 1 || size.y < 1 || size.span() > maxSide)
            return false;
        bitmap.width = int(size.x + 0.5f);
        bitmap.height = int(size.y + 0.5f);
        if (!viewBox.empty()) {
            scale = std::min(size.x / box.x, size.y / box.y);
            origin = (size - box * scale) * 0.5f - min * scale;
        }
        return bitmap.allocate();
    }
};

struct Edge {
    Point a, b;
    bool implicit;
};

struct Path {
    Viewport view;
    Edge edges[maxEdges];
    int count = 0;
    Point first, cursor;

    bool line(Point p, bool implicit = false) {
        const Point a = cursor * view.scale + view.origin;
        const Point b = p * view.scale + view.origin;
        if (count == maxEdges || b.span() > 1000000)
            return false;
        if (a.x != b.x || a.y != b.y)
            edges[count++] = {a, b, implicit};
        cursor = p;
        return true;
    }

    bool move(Point p) {
        if (!line(first, true))
            return false;
        first = cursor = p;
        return (p * view.scale + view.origin).span() <= 1000000;
    }

    bool cubic(Point c, Point d, Point end) {
        const auto start = cursor;
        const float span = (start - c).span() + (c - d).span() + (d - end).span();
        const int steps = int(std::clamp(std::sqrt(span * view.scale) * 2, 4.f, 48.f));
        for (int i = 1; i <= steps; ++i) {
            const float t = float(i) / steps, u = 1 - t;
            const Point p = start * (u*u*u) + c * (3*u*u*t) + d * (3*u*t*t) + end * (t*t*t);
            if (!line(p))
                return false;
        }
        return true;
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
        const int steps = int(std::clamp(std::sqrt(r.span() * view.scale) * 6, 16.f, 96.f));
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
    Path path;
    struct Crossing { float x; int winding; };
    Crossing hits[maxEdges];
    uint8_t samples[maxSide * 2];
    uint8_t coverage[maxSide];
    int budget = 2000000;

    // Sample at the centres of four subpixels. Fill by crossing count or winding.
    void fillRow(float y, int width, bool evenOdd) {
        int n = 0;
        for (int i = 0; i < path.count; ++i) {
            const auto& e = path.edges[i];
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
                std::fill(samples + left, samples + right, 1);
            winding += hits[i].winding;
            left = right;
        }
    }

    // Union the segments first so overlapping round joins keep the stroke's opacity.
    bool strokeRow(float y, int width, float radius) {
        for (int i = 0; i < path.count; ++i) {
            const auto& e = path.edges[i];
            if (e.implicit)
                continue;
            const float low = std::min(e.a.y, e.b.y) - radius;
            const float high = std::max(e.a.y, e.b.y) + radius;
            if (y < low || y > high)
                continue;
            const Point d = e.b - e.a;
            const float size = d.dot(d);
            if (size < 1e-10f)
                continue;
            const float start = std::min(e.a.x, e.b.x) - radius;
            const float end = std::max(e.a.x, e.b.x) + radius;
            const int left = std::clamp(int(start * 2), 0, width * 2);
            const int right = std::clamp(int(end * 2 + 1), 0, width * 2);
            budget -= right - left;
            if (budget < 0)
                return false;
            for (int x = left; x < right; ++x) {
                const Point p = Point{x * 0.5f + 0.25f, y} - e.a;
                const auto delta = p - d * std::clamp(p.dot(d) / size, 0.f, 1.f);
                if (delta.dot(delta) <= radius * radius)
                    samples[x] = 1;
            }
        }
        return true;
    }

    bool draw(Bitmap& bitmap, const Paint& paint, bool stroke) {
        const auto color = stroke ? paint.stroke : paint.fill;
        const float radius = std::min(paint.width * path.view.scale / 2, 2000000.f);
        if (!color.alpha || !path.count || (stroke && !radius))
            return true;
        const int w = bitmap.width;
        budget -= bitmap.height * (w + path.count) * 2;
        if (budget < 0)
            return false;
        for (int y = 0; y < bitmap.height; ++y) {
            std::fill_n(coverage, w, 0);
            for (int row = 0; row < 2; ++row) {
                std::fill_n(samples, 2 * w, 0);
                const float sy = y + row * 0.5f + 0.25f;
                if (!stroke)
                    fillRow(sy, w, paint.evenOdd);
                else if (!strokeRow(sy, w, radius))
                    return false;
                for (int x = 0; x < w; ++x)
                    coverage[x] += samples[2*x] + samples[2*x+1];
            }
            for (int x = 0; x < w; ++x) {
                if (coverage[x])
                    blend(bitmap.data[y*w+x], color, coverage[x]);
            }
        }
        return true;
    }

    bool render(Bitmap& bitmap, Text source, const Paint& base) {
        TagReader reader(source);
        StartTag tag;
        Paint paints[5];
        paints[0] = base;
        int depth = 0, shapes = 0;
        while (!reader.done()) {
            const auto rest = reader.rest();
            const auto step = reader.next(tag);
            if (step == TagReader::Step::End)
                break;
            if (step == TagReader::Step::Skip) {
                const auto start = rest.find('<');
                if (start != rest.npos && rest.substr(start, 4) == "</g>") {
                    if (!depth)
                        return false;
                    --depth;
                }
                continue;
            }
            if (tag.name == "title" || tag.name == "desc") {
                reader.content(tag);
                continue;
            }
            Paint paint = paints[depth];
            if (!paint.apply(tag.attrs))
                return false;
            if (tag.name == "g") {
                if (tag.attrs.selfClosing())
                    continue;
                if (depth == 4)
                    return false;
                paints[++depth] = paint;
                continue;
            }
            if (++shapes > 64 || !path.shape(tag))
                return false;
            if (!draw(bitmap, paint, false) || !draw(bitmap, paint, true))
                return false;
        }
        return shapes && !depth;
    }
};

void release(lv_event_t* event) {
    P::Ptr<Bitmap> bitmap(static_cast<Bitmap*>(lv_event_get_user_data(event)));
}
} // namespace

lv_obj_t* create(lv_obj_t* parent, Text attributes, Text source) {
    if (source.empty() || source.size() > 32768)
        return nullptr;
    auto bitmap = P::create<Bitmap>();
    auto raster = P::create<Raster>();
    Attrs attrs(attributes);
    Paint base;
    base.color.rgb = lv_color_to_u32(lv_obj_get_style_text_color(parent, LV_PART_MAIN)) & 0xffffff;
    if (!bitmap || !raster || !base.apply(attrs))
        return nullptr;
    if (!raster->path.view.init(attrs, *bitmap))
        return nullptr;
    if (!raster->render(*bitmap, source, base))
        return nullptr;
    auto* canvas = lv_canvas_create(parent);
    lv_canvas_set_buffer(canvas, bitmap->data, bitmap->width, bitmap->height, LV_COLOR_FORMAT_ARGB8888);
    lv_obj_add_event_cb(canvas, release, LV_EVENT_DELETE, bitmap.release());
    return canvas;
}

} // namespace UI::Svg
