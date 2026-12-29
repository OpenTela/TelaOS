/**
 * css_layout.cpp — see css_layout.h
 *
 * LVGL's flex is CSS flexbox without stretch and order. position: relative is a translation;
 * absolute and fixed take the object out of its parent's layout (fixed out of its scrolling too)
 * and place it by its parent's edges.
 */
#include "ui/css_layout.h"
#include "core/core.h"
#include "ui/css_box.h"
#include "ui/css_values.h"
#include "ui/ui_webview.h"
#include "hal/display_hal.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace UI {

// Internal LVGL flex wrappers are not CSS flex containers or positioned ancestors.
namespace {
enum LayoutFlag { Positioned = 1, AnchorLeft = 2, AnchorTop = 4, FlexContainer = 8, Middle = 16, InlineLink = 32,
                  Floated = 64, AutoFloat = 128, InlineBlock = 256 };
#ifndef LVGL_MOCK_ENABLED
lv_style_prop_t layoutProp() {
    static const auto prop = lv_style_register_prop(0);
    return prop;
}
#endif

int layoutFlags(lv_obj_t* o) {
#ifndef LVGL_MOCK_ENABLED
    lv_style_value_t v{};
    const auto prop = layoutProp();
    const bool hasLayoutFlags = o && prop != LV_STYLE_PROP_INV &&
        lv_obj_get_local_style_prop(o, prop, &v, 0) == LV_STYLE_RES_FOUND;
    if (hasLayoutFlags)
        return v.num;
#else
    (void)o;
#endif
    return 0;
}
}  // namespace

bool cssInlineBlock(lv_obj_t* o) { return layoutFlags(o) & InlineBlock; }
bool cssFloated(lv_obj_t* o) { return layoutFlags(o) & Floated; }
bool cssAutoFloat(lv_obj_t* o) { return layoutFlags(o) & AutoFloat; }
bool cssInlineLink(lv_obj_t* o) { return layoutFlags(o) & InlineLink; }
bool cssMiddle(lv_obj_t* o) { return layoutFlags(o) & Middle; }

void markMiddle(lv_obj_t* o) {
#ifndef LVGL_MOCK_ENABLED
    if (layoutProp() == LV_STYLE_PROP_INV)
        return;
    lv_style_value_t v{};
    v.num = layoutFlags(o) | Middle;
    lv_obj_set_local_style_prop(o, layoutProp(), v, 0);
#else
    (void)o;
#endif
}

bool cssPositioned(lv_obj_t* o) { return layoutFlags(o) & Positioned; }
bool cssFlexContainer(lv_obj_t* o) { return layoutFlags(o) & FlexContainer; }

// LVGL aligns to the immediate parent. An absolute descendant can instead
// be anchored across several static wrappers, once their positions are known.
void alignAbsolute(lv_obj_t* o) {
#ifndef LVGL_MOCK_ENABLED
    const auto flags = layoutFlags(o);
    if (!(flags & (AnchorLeft | AnchorTop)))
        return;
    auto* host = lv_obj_get_parent(o);
    auto* anchor = host;
    while (anchor && !cssPositioned(anchor))
        anchor = lv_obj_get_parent(anchor);
    if (!anchor || anchor == host)
        return;
    lv_area_t origin, box;
    lv_obj_get_content_coords(host, &origin);
    lv_obj_get_content_coords(anchor, &box);
    const auto dx = box.x1 - lv_obj_get_style_pad_left(anchor, 0) - origin.x1;
    const auto dy = box.y1 - lv_obj_get_style_pad_top(anchor, 0) - origin.y1;
    const bool moveX = (flags & AnchorLeft) && lv_obj_get_style_translate_x(o, 0) != dx;
    if (moveX)
        lv_obj_set_style_translate_x(o, dx, 0);
    const bool moveY = (flags & AnchorTop) && lv_obj_get_style_translate_y(o, 0) != dy;
    if (moveY)
        lv_obj_set_style_translate_y(o, dy, 0);
#else
    (void)o;
#endif
}

namespace {

constexpr char lowerAscii(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }
constexpr bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

bool equalsNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (lowerAscii(a[i]) != lowerAscii(b[i])) return false;
    }
    return true;
}

std::string_view trimmed(std::string_view s) {
    while (!s.empty() && isSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isSpace(s.back())) s.remove_suffix(1);
    return s;
}

// ============ Flex container ============

struct Flow {
    bool column = false;
    bool wrap = false;
    bool reverse = false;
};

Flow flowOf(lv_flex_flow_t f) {
    switch (f) {
        case LV_FLEX_FLOW_COLUMN: return {true, false, false};
        case LV_FLEX_FLOW_ROW_WRAP: return {false, true, false};
        case LV_FLEX_FLOW_COLUMN_WRAP: return {true, true, false};
        case LV_FLEX_FLOW_ROW_REVERSE: return {false, false, true};
        case LV_FLEX_FLOW_COLUMN_REVERSE: return {true, false, true};
        case LV_FLEX_FLOW_ROW_WRAP_REVERSE: return {false, true, true};
        case LV_FLEX_FLOW_COLUMN_WRAP_REVERSE: return {true, true, true};
        default: return {};
    }
}

lv_flex_flow_t lvFlow(const Flow& f) {
    if (f.column) {
        if (f.wrap) return f.reverse ? LV_FLEX_FLOW_COLUMN_WRAP_REVERSE : LV_FLEX_FLOW_COLUMN_WRAP;
        return f.reverse ? LV_FLEX_FLOW_COLUMN_REVERSE : LV_FLEX_FLOW_COLUMN;
    }
    if (f.wrap) return f.reverse ? LV_FLEX_FLOW_ROW_WRAP_REVERSE : LV_FLEX_FLOW_ROW_WRAP;
    return f.reverse ? LV_FLEX_FLOW_ROW_REVERSE : LV_FLEX_FLOW_ROW;
}

// flex-direction: row, row-reverse, column, column-reverse
bool direction(std::string_view v, Flow& f) {
    v = trimmed(v);
    if (equalsNoCase(v, "row")) f.column = false, f.reverse = false;
    else if (equalsNoCase(v, "row-reverse")) f.column = false, f.reverse = true;
    else if (equalsNoCase(v, "column")) f.column = true, f.reverse = false;
    else if (equalsNoCase(v, "column-reverse")) f.column = true, f.reverse = true;
    else return false;
    return true;
}

// flex-wrap: nowrap, wrap; wrap-reverse wraps (LVGL wraps the lines one way only)
bool wrapping(std::string_view v, bool& wrap) {
    v = trimmed(v);
    if (equalsNoCase(v, "nowrap")) wrap = false;
    else if (equalsNoCase(v, "wrap") || equalsNoCase(v, "wrap-reverse")) wrap = true;
    else return false;
    return true;
}

// justify-content, align-content
bool contentPlace(std::string_view v, lv_flex_align_t& a) {
    v = trimmed(v);
    if (equalsNoCase(v, "flex-start") || equalsNoCase(v, "start") || equalsNoCase(v, "left") ||
        equalsNoCase(v, "normal") || equalsNoCase(v, "stretch")) {
        a = LV_FLEX_ALIGN_START;
    } else if (equalsNoCase(v, "flex-end") || equalsNoCase(v, "end") || equalsNoCase(v, "right")) {
        a = LV_FLEX_ALIGN_END;
    } else if (equalsNoCase(v, "center")) {
        a = LV_FLEX_ALIGN_CENTER;
    } else if (equalsNoCase(v, "space-between")) {
        a = LV_FLEX_ALIGN_SPACE_BETWEEN;
    } else if (equalsNoCase(v, "space-around")) {
        a = LV_FLEX_ALIGN_SPACE_AROUND;
    } else if (equalsNoCase(v, "space-evenly")) {
        a = LV_FLEX_ALIGN_SPACE_EVENLY;
    } else {
        return false;
    }
    return true;
}

// align-items; stretch (the CSS default) and baseline are not in LVGL: the items stay at the start
bool itemsPlace(std::string_view v, lv_flex_align_t& a) {
    v = trimmed(v);
    if (equalsNoCase(v, "flex-start") || equalsNoCase(v, "start") || equalsNoCase(v, "self-start") ||
        equalsNoCase(v, "normal") || equalsNoCase(v, "stretch") || equalsNoCase(v, "baseline")) {
        a = LV_FLEX_ALIGN_START;
    } else if (equalsNoCase(v, "flex-end") || equalsNoCase(v, "end") || equalsNoCase(v, "self-end")) {
        a = LV_FLEX_ALIGN_END;
    } else if (equalsNoCase(v, "center")) {
        a = LV_FLEX_ALIGN_CENTER;
    } else {
        return false;
    }
    return true;
}

// ============ Flex item ============

int growOf(float g) { return g > 0 ? std::min(255, std::max(1, static_cast<int>(std::lround(g)))) : 0; }

// flex-grow: 2; flex: 1, flex: 2 1 0, flex: 100px (that is 1 1 100px), auto, none
bool growValue(std::string_view name, std::string_view v, int& grow, std::string_view& basis) {
    v = trimmed(v);
    size_t i = 0;
    float g = 0;
    if (name == "flex-grow") {
        if (!cssNumber(v, i, g) || i != v.size() || g < 0) return false;
        grow = growOf(g);
        return true;
    }
    if (equalsNoCase(v, "none") || equalsNoCase(v, "initial")) {
        basis = {};
        grow = 0;
        return true;
    }
    if (equalsNoCase(v, "auto")) {
        basis = {};
        grow = 1;
        return true;
    }
    const P::Array<std::string_view> parts = cssParts(v);
    if (parts.empty() || parts.size() > 3) return false;
    if (cssNumber(parts[0], i, g) && i == parts[0].size()) {  // flex: <grow> [<shrink>] [<basis>]
        if (g < 0) return false;
        // A second bare number is shrink, not a basis.
        size_t end = 0;
        float shrink = 0;
        const bool pair = parts.size() == 2 && cssNumber(parts[1], end, shrink) && end == parts[1].size();
        basis = parts.size() == 1 || pair ? std::string_view{} : parts.back();
        grow = growOf(g);
        return true;
    }
    int32_t px = 0;
    float pct = 0;
    if (parts.size() == 1 && (cssLength(parts[0], kCssRemPx, px) || cssPercent(parts[0], pct))) {
        basis = parts[0];
        grow = 1;  // flex: <basis>
        return true;
    }
    return false;
}

// ============ Position ============

// The common offscreen alternative for accessible links is an empty
// rectangle. Only suppress a box when the clip has no area at all.
bool emptyClip(std::string_view value, float em) {
    const bool rect = value.size() >= 6 && equalsNoCase(value.substr(0, 5), "rect(") && value.back() == ')';
    if (!rect)
        return false;
    const auto body = value.substr(5, value.size() - 6);
    const auto parts = body.find(',') == body.npos ? cssParts(body) : cssList(body);
    if (parts.size() != 4)
        return false;
    int32_t edge[4];
    for (int i = 0; i < 4; ++i) {
        if (!cssLength(parts[i], em, edge[i]))
            return false;
    }
    return edge[0] >= edge[2] || edge[3] >= edge[1];
}

enum class Position { Static, Relative, Absolute, Fixed };

bool positionValue(std::string_view v, Position& p) {
    v = trimmed(v);
    if (equalsNoCase(v, "static") || equalsNoCase(v, "sticky")) p = Position::Static;  // LVGL has no sticky
    else if (equalsNoCase(v, "relative")) p = Position::Relative;
    else if (equalsNoCase(v, "absolute")) p = Position::Absolute;
    else if (equalsNoCase(v, "fixed")) p = Position::Fixed;
    else return false;
    return true;
}

// Explicit two-column grids can use a wrapping flex row. Keep track
// sizing on the container, so a resize always starts from its inner width.
#ifndef LVGL_MOCK_ENABLED
struct Tracks {
    float fraction;
    int32_t minimum, gap;
    lv_obj_t* first;
    lv_obj_t* second;
};

bool fraction(std::string_view value, float& f) {
    size_t i = 0;
    return cssNumber(value, i, f) && f > 0 && f <= 1000 && value.substr(i) == "fr";
}

bool twoColumns(std::string_view value, float em, Tracks& t) {
    const auto columns = cssParts(value);
    float a, b;
    if (columns.size() != 2 || !fraction(columns[0], a))
        return false;
    auto last = columns[1];
    if (last.substr(0, 7) == "minmax(" && last.back() == ')') {
        const auto bounds = cssList(last.substr(7, last.size() - 8));
        const bool ok = bounds.size() == 2 && cssLength(bounds[0], em, t.minimum) && t.minimum >= 0;
        if (!ok)
            return false;
        last = trimmed(bounds[1]);
    }
    if (!fraction(last, b))
        return false;
    t.fraction = b / (a + b);
    return true;
}

void gridLayout(lv_event_t* e) {
    const bool own = lv_event_get_target(e) == lv_event_get_current_target(e);
    if (!own)
        return;
    auto* tracks = static_cast<Tracks*>(lv_event_get_user_data(e));
    if (lv_event_get_code(e) == LV_EVENT_DELETE) {
        P::Ptr<Tracks> release(tracks);
        return;
    }
    if (lv_event_get_code(e) != LV_EVENT_LAYOUT_CHANGED)
        return;
    auto* box = static_cast<lv_obj_t*>(lv_event_get_current_target(e));
    const auto n = lv_obj_get_child_count(box);
    const int32_t room = lv_obj_get_content_width(box) - tracks->gap;
    if (n < 2 || room < tracks->minimum)
        return;
    // A row-1 item explicitly assigned to the second column precedes
    // full-width items in visual order even if it follows them in the DOM.
    const auto second = std::max(tracks->minimum, int32_t(room * tracks->fraction + 0.5f));
    if (lv_obj_get_child(box, 0) != tracks->first)
        return;
    uint32_t index = 1;
    while (index < n && lv_obj_get_child(box, index) != tracks->second)
        ++index;
    if (index >= n)
        return;
    if (index != 1)
        lv_obj_move_to_index(tracks->second, 1);
    for (int i = 0; i < 2; ++i) {
        auto* child = lv_obj_get_child(box, i);
        const int32_t size = i ? second : room - second;
        if (lv_obj_get_style_width(child, 0) != size)
            lv_obj_set_width(child, size);
    }
}

Tracks* tracksOf(lv_obj_t* o) {
    for (uint32_t i = 0; o && i < lv_obj_get_event_count(o); ++i) {
        auto* event = lv_obj_get_event_dsc(o, i);
        if (lv_event_dsc_get_cb(event) == gridLayout)
            return static_cast<Tracks*>(lv_event_dsc_get_user_data(event));
    }
    return nullptr;
}

void grid(lv_obj_t* o, const P::Array<CssDecl>& decls, float em) {
    bool enabled = false;
    std::string_view columns, col, row;
    Tracks t{};
    for (const auto& d : decls) {
        if (d.name == "display")
            enabled = equalsNoCase(d.value, "grid");
        else if (d.name == "grid-template-columns")
            columns = d.value;
        else if (d.name == "column-gap")
            cssLength(d.value, em, t.gap);
        else if (d.name == "grid-column")
            col = d.value;
        else if (d.name == "grid-row")
            row = d.value;
    }
    if (enabled && twoColumns(columns, em, t)) {
        auto* old = tracksOf(o);
        if (old) {
            old->fraction = t.fraction;
            old->minimum = t.minimum;
            old->gap = t.gap;
        } else {
            auto data = P::create<Tracks>(t);
            if (!data)
                return;
            lv_obj_add_event_cb(o, gridLayout, LV_EVENT_ALL, data.release());
        }
        lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_style_pad_column(o, t.gap, 0);
    }
    auto* parent = col.empty() ? nullptr : tracksOf(lv_obj_get_parent(o));
    if (!parent)
        return;
    lv_obj_set_flex_grow(o, 0);
    const auto range = [](std::string_view v, char start, char end) {
        const auto sep = v.find('/');
        const auto a = trimmed(v.substr(0, sep)), b = trimmed(v.substr(sep + 1));
        return sep != v.npos && a.size() == 1 && a.front() == start && b.size() == 1 && b.front() == end;
    };
    if (range(col, '1', '2'))
        parent->first = o;
    if (range(col, '2', '3') && range(row, '1', '2'))
        parent->second = o;
}
#endif

// A fixed header can land outside the body's normal overflow allowance.
// Keep the extra paint area local to its parent, bounded by the viewport.
void fixedRoom(lv_event_t* e) {
    auto* p = static_cast<lv_obj_t*>(lv_event_get_user_data(e));
    const int32_t x = lv_obj_get_style_margin_left(p, 0) + lv_obj_get_style_space_left(p, 0);
    const int32_t y = lv_obj_get_style_margin_top(p, 0) + lv_obj_get_style_space_top(p, 0);
    lv_event_set_ext_draw_size(e, std::min(std::max(x, y), std::max(display_get_width(), display_get_height())));
}

// Every intermediate visible-overflow box must let a positioned descendant
// paint above it. Stop at a clipping or scrolling boundary.
void positionedRoom(lv_event_t* e) {
    lv_event_set_ext_draw_size(e, std::max(display_get_width(), display_get_height()));
}

void allowOffset(lv_obj_t* o) {
    for (auto* p = lv_obj_get_parent(o); p; p = lv_obj_get_parent(p)) {
        if (!lv_obj_has_flag(p, LV_OBJ_FLAG_OVERFLOW_VISIBLE))
            break;
        lv_obj_remove_event_cb(p, positionedRoom);
        lv_obj_add_event_cb(p, positionedRoom, LV_EVENT_REFR_EXT_DRAW_SIZE, nullptr);
        lv_obj_refresh_ext_draw_size(p);
    }
}

enum Edge { kLeft, kTop, kRight, kBottom };
constexpr std::array<std::string_view, 4> kEdges{"left", "top", "right", "bottom"};

}  // namespace

void applyCssLayout(lv_obj_t* o, const P::Array<CssDecl>& decls, float em, CssLayout layout, bool link) {
    if (!o) return;
    const bool display = layout == CssLayout::Flex;
    Flow flow;
    bool hasDir = false, hasWrap = false;
    lv_flex_align_t mainPlace = LV_FLEX_ALIGN_START, crossPlace = LV_FLEX_ALIGN_START, trackPlace = LV_FLEX_ALIGN_START;
    bool hasMain = false, hasCross = false, hasTrack = false;
    int grow = 0;
    bool hasGrow = false;
    Position position = Position::Static;
    std::array<int32_t, 4> edge{};
    std::array<bool, 4> hasEdge{};
    bool hidden = false, clipped = false, middle = false, floated = false, inlineDisplay = true;
    bool inlineBlock = false;
    bool autoWidth = true;
    std::string_view basis;
    for (const CssDecl& d : decls) {
        const std::string_view name = d.name, value = d.value;
        lv_flex_align_t a = LV_FLEX_ALIGN_START;
        if (name == "display") {
            inlineDisplay = equalsNoCase(value, "inline");
            inlineBlock = equalsNoCase(value, "inline-block");
        } else if (name == "width") {
            autoWidth = equalsNoCase(value, "auto");
        } else if (name == "float") {
            floated = equalsNoCase(value, "left") || equalsNoCase(value, "right");
        } else if (name == "vertical-align") {
            middle = equalsNoCase(value, "middle");
        } else if (name == "flex-direction") {
            if (direction(value, flow)) hasDir = true;
        } else if (name == "flex-wrap") {
            if (wrapping(value, flow.wrap)) hasWrap = true;
        } else if (name == "flex-flow") {  // flex-flow: column wrap — each part at most once
            Flow f = flow;
            bool dir = false, wr = false, ok = true;
            const P::Array<std::string_view> parts = cssParts(value);
            for (std::string_view p : parts) {
                if (!dir && direction(p, f)) dir = true;
                else if (!wr && wrapping(p, f.wrap)) wr = true;
                else ok = false;
            }
            if (ok && !parts.empty()) {
                flow = f;
                hasDir = hasDir || dir;
                hasWrap = hasWrap || wr;
            }
        } else if (name == "justify-content") {
            if (contentPlace(value, a)) mainPlace = a, hasMain = true;
        } else if (name == "align-items") {
            if (itemsPlace(value, a)) crossPlace = a, hasCross = true;
        } else if (name == "align-content") {
            if (contentPlace(value, a)) trackPlace = a, hasTrack = true;
        } else if (name == "flex-basis") {
            basis = value;
        } else if (name == "flex-grow" || name == "flex") {
            if (growValue(name, value, grow, basis))
                hasGrow = true;
        } else if (name == "position") {
            positionValue(value, position);
        } else if (name == "clip") {
            clipped = emptyClip(value, em);
        } else if (name == "visibility") {
            const std::string_view v = trimmed(value);
            if (equalsNoCase(v, "hidden") || equalsNoCase(v, "collapse")) hidden = true;
            else if (equalsNoCase(v, "visible")) hidden = false;
        } else {
            for (size_t k = 0; k < kEdges.size(); ++k) {
                const bool start = k == kLeft && name == "inset-inline-start" &&
                                   lv_obj_get_style_base_dir(o, 0) != LV_BASE_DIR_RTL;
                if (name != kEdges[k] && !start)
                    continue;
                const int32_t screen = (k == kLeft || k == kRight) ? display_get_width() : display_get_height();
                if (cssCoord(value, em, screen, edge[k])) hasEdge[k] = true;
            }
        }
    }

    const bool nativeFlex = layout == CssLayout::Native && lv_obj_get_style_layout(o, LV_PART_MAIN) == LV_LAYOUT_FLEX;
    const bool isFlex = display || nativeFlex;
    Flow f = display ? Flow{} : flowOf(lv_obj_get_style_flex_flow(o, LV_PART_MAIN));  // display: flex is a row
    if (hasDir) f.column = flow.column, f.reverse = flow.reverse;
    if (hasWrap) f.wrap = flow.wrap;
    if (isFlex && (display || hasDir || hasWrap)) lv_obj_set_flex_flow(o, lvFlow(f));
    // In CSS a single line fills the container across, so align-items places the items in the
    // container; an LVGL track is as wide as its widest item, so the track goes there too
    if (hasCross && !f.wrap && !hasTrack) {
        trackPlace = crossPlace;
        hasTrack = true;
    }
    if (isFlex && (hasMain || hasCross || hasTrack)) {
        lv_obj_set_flex_align(o, hasMain ? mainPlace : lv_obj_get_style_flex_main_place(o, LV_PART_MAIN),
                              hasCross ? crossPlace : lv_obj_get_style_flex_cross_place(o, LV_PART_MAIN),
                              hasTrack ? trackPlace : lv_obj_get_style_flex_track_place(o, LV_PART_MAIN));
    }

    // A flex item grows into the room its container has along the main axis. A container sized by
    // its content has none, as in CSS, and LVGL would loop on it (grow is measured from it).
    if (hasGrow || !basis.empty()) {
        lv_obj_t* parent = lv_obj_get_parent(o);
        if (parent && lv_obj_get_style_layout(parent, LV_PART_MAIN) == LV_LAYOUT_FLEX) {
            const auto parentFlow = flowOf(lv_obj_get_style_flex_flow(parent, LV_PART_MAIN));
            const bool column = parentFlow.column;
            const int32_t size = column ? lv_obj_get_style_height(parent, LV_PART_MAIN)
                                        : lv_obj_get_style_width(parent, LV_PART_MAIN);
            // LVGL counts growers as zero while collecting lines. In a
            // wrapping row reserve non-zero percentage bases first, or
            // all items can land on one line and overlap their labels.
            float percent = 0;
            const bool wraps = !column && parentFlow.wrap && size != LV_SIZE_CONTENT;
            const bool relative = cssPercent(basis, percent) && percent > 0 && percent <= 100;
            if (wraps && relative) {
                grow = 0;
                hasGrow = true;
            }
            if (hasGrow && (grow == 0 || size != LV_SIZE_CONTENT))
                lv_obj_set_flex_grow(o, static_cast<uint8_t>(grow));
            // LVGL grows from zero. A non-growing item in a wrapping row
            // can instead use its CSS basis directly as the starting width.
            const bool fixedBasis = !column && !grow && !basis.empty();
            if (fixedBasis && size != LV_SIZE_CONTENT) {
                int32_t px = 0;
                if (cssPercent(basis, percent) && percent >= 0 && percent <= 100)
                    lv_obj_set_width(o, lv_pct(static_cast<int32_t>(std::lround(percent))));
                else if (cssLength(basis, em, px) && px >= 0)
                    lv_obj_set_width(o, px);
            }
        }
    }

#ifndef LVGL_MOCK_ENABLED
    const bool gridStyle = std::any_of(decls.begin(), decls.end(), [](const CssDecl& d) {
        return d.name == "grid-template-columns" || d.name == "grid-column";
    });
    if (gridStyle)
        grid(o, decls, em);
    const bool inlineLink = link && inlineDisplay && !floated && position == Position::Static;
    const bool marked = display || middle || inlineBlock || inlineLink || floated || position != Position::Static;
    const bool storeLayoutFlags = marked && g_core.app().isHtmlDocument() && layoutProp() != LV_STYLE_PROP_INV;
    if (storeLayoutFlags) {
        lv_style_value_t marker{};
        if (floated) {
            marker.num |= Floated;
            if (autoWidth && position == Position::Static)
                marker.num |= AutoFloat;
        }
        if (inlineBlock)
            marker.num |= InlineBlock;
        if (inlineLink)
            marker.num |= InlineLink;
        if (middle)
            marker.num |= Middle;
        if (display)
            marker.num |= FlexContainer;
        if (position != Position::Static)
            marker.num |= Positioned;
        const bool transform = std::any_of(decls.begin(), decls.end(), [](const CssDecl& d) {
            return d.name == "transform" || d.name == "translate";
        });
        if (position == Position::Absolute && !transform) {
            if (hasEdge[kLeft])
                marker.num |= AnchorLeft;
            if (hasEdge[kTop])
                marker.num |= AnchorTop;
        }
        lv_obj_set_local_style_prop(o, layoutProp(), marker, 0);
    }
#endif
    switch (position) {
        case Position::Static:  // TelaOS: left and top place the widget, as x= and y= do
            if (hasEdge[kLeft]) lv_obj_set_x(o, edge[kLeft]);
            if (hasEdge[kTop]) lv_obj_set_y(o, edge[kTop]);
            break;
        case Position::Relative:  // moved from its place in the layout; left wins over right, top over bottom
            if (hasEdge[kLeft] || hasEdge[kRight]) {
                lv_obj_set_style_translate_x(o, hasEdge[kLeft] ? edge[kLeft] : -edge[kRight], 0);
            }
            if (hasEdge[kTop] || hasEdge[kBottom]) {
                lv_obj_set_style_translate_y(o, hasEdge[kTop] ? edge[kTop] : -edge[kBottom], 0);
            }
            break;
        case Position::Absolute:
        case Position::Fixed: {
            hidden = hidden || clipped;
            lv_obj_add_flag(o, position == Position::Fixed ? LV_OBJ_FLAG_FLOATING : LV_OBJ_FLAG_IGNORE_LAYOUT);
            // LVGL includes ignored children in content height. A floating
            // child still moves with its parent when an ancestor scrolls.
            auto* const host = lv_obj_get_parent(o);
            const bool absolute = position == Position::Absolute && g_core.app().isHtmlDocument();
            const bool stationary = host && !lv_obj_has_flag(host, LV_OBJ_FLAG_SCROLLABLE);
            if (absolute && stationary)
                lv_obj_add_flag(o, LV_OBJ_FLAG_FLOATING);
            if (!hasEdge[kLeft] && !hasEdge[kTop] && !hasEdge[kRight] && !hasEdge[kBottom]) break;
            // A fixed box directly inside body starts at the viewport edge.
            // LVGL anchors a floating object to its parent's content instead.
            const auto& ancestors = CssScope::ancestors();
            const bool body = position == Position::Fixed && !ancestors.empty() && ancestors.back().tag == "body";
            if (body) {
                auto* parent = lv_obj_get_parent(o);
                if (lv_obj_has_flag(parent, LV_OBJ_FLAG_OVERFLOW_VISIBLE)) {
                    lv_obj_remove_event_cb(parent, fixedRoom);
                    lv_obj_add_event_cb(parent, fixedRoom, LV_EVENT_REFR_EXT_DRAW_SIZE, parent);
                    lv_obj_refresh_ext_draw_size(parent);
                }
                for (const CssDecl& d : decls) {
                    if (d.name != "width")
                        continue;
                    const auto value = trimmed(d.value);
                    int32_t width;
                    const bool percent = !value.empty() && value.back() == '%';
                    if (percent && cssCoord(value, em, WebView::width(), width))
                        lv_obj_set_width(o, width);
                }
                if (hasEdge[kLeft])
                    edge[kLeft] -= lv_obj_get_style_margin_left(parent, 0) + lv_obj_get_style_space_left(parent, 0);
                if (hasEdge[kTop])
                    edge[kTop] -= lv_obj_get_style_margin_top(parent, 0) + lv_obj_get_style_space_top(parent, 0);
            }
            const bool fromRight = hasEdge[kRight] && !hasEdge[kLeft];
            // CSS insets start at the padding edge. LVGL starts at the content edge.
            if (absolute && host && cssPositioned(host)) {
                if (hasEdge[kLeft])
                    edge[kLeft] -= lv_obj_get_style_pad_left(host, 0);
                if (hasEdge[kTop])
                    edge[kTop] -= lv_obj_get_style_pad_top(host, 0);
                if (hasEdge[kRight])
                    edge[kRight] -= lv_obj_get_style_pad_right(host, 0);
                if (hasEdge[kBottom])
                    edge[kBottom] -= lv_obj_get_style_pad_bottom(host, 0);
            }
            const bool outside = edge[kTop] < -kOverflowRoom || edge[kLeft] < -kOverflowRoom;
            if (position == Position::Absolute && outside)
                allowOffset(o);
            const bool fromBottom = hasEdge[kBottom] && !hasEdge[kTop];
            const lv_align_t align = fromBottom ? (fromRight ? LV_ALIGN_BOTTOM_RIGHT : LV_ALIGN_BOTTOM_LEFT)
                                                : (fromRight ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT);
            lv_obj_align(o, align, fromRight ? -edge[kRight] : edge[kLeft], fromBottom ? -edge[kBottom] : edge[kTop]);
            break;
        }
    }

    if (hidden) {  // visibility: hidden keeps its place in the layout; it is not seen and takes no taps
        lv_obj_set_style_opa(o, LV_OPA_TRANSP, 0);
        lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    }
}

}  // namespace UI
