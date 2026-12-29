// sim_robot.cpp — robot finger: script runner, selectors, checks, tree dump.
#include "sim_robot.h"
#include "sim_bounds.h"
#include "sim_host_path.h"
#include "sim_stack.h"
#if __has_include("ui/ui_clipboard.h")
#include "ui/ui_clipboard.h"
#endif
#if __has_include("ui/ui_webview.h")
#include "ui/ui_webview.h"
#endif
#include <cmath>

#include "lvgl.h"
// Private headers (test tooling only): object boxes, class names, button-matrix key areas.
// Per-module paths exist in LVGL 9.2 and 9.4 alike.
#include "src/core/lv_obj_class_private.h"
#include "src/core/lv_obj_private.h"
#include "src/widgets/buttonmatrix/lv_buttonmatrix_private.h"
#if LV_USE_SPAN
#include "src/widgets/span/lv_span_private.h"
#endif

#ifndef LV_USE_OBJ_NAME
#define LV_USE_OBJ_NAME 0  // LVGL < 9.3
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace Sim {
namespace {

constexpr uint32_t kTapHoldMs = 80;  // longer than one LVGL input read period (33 ms)
constexpr uint32_t kSettleMs = 60;   // let LVGL see the release and fire CLICKED

std::vector<std::string> splitCommands(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false;
    for (char c : line) {
        if (c == '"') quoted = !quoted;
        if (c == ';' && !quoted) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    out.push_back(cur);
    return out;
}

// Splits by spaces; a "quoted string" stays one token and keeps its quotes
// (quotes mark a text selector).
std::vector<std::string> tokenize(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        if (i >= s.size()) break;
        size_t j = i;
        if (s[i] == '"') {
            j = s.find('"', i + 1);
            j = (j == std::string::npos) ? s.size() : j + 1;
        } else {
            while (j < s.size() && !std::isspace(static_cast<unsigned char>(s[j]))) ++j;
        }
        out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

std::string unquote(const std::string& s) {
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') return s.substr(1, s.size() - 2);
    return s;
}

std::string jsonEscape(const char* s) {
    std::string out = "\"";
    for (; s && *s; ++s) {
        const unsigned char c = static_cast<unsigned char>(*s);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c == '\n') {
            out += "\\n";
        } else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            out += buf;
        } else {
            out += static_cast<char>(c);
        }
    }
    return out + "\"";
}

lv_obj_t* const* layers() {
    // Same order LVGL uses to find the pressed object: sys, top, active screen.
    static lv_obj_t* roots[3];
    roots[0] = lv_layer_sys();
    roots[1] = lv_layer_top();
    roots[2] = lv_screen_active();
    return roots;
}

lv_obj_t* findByObjName(const std::string& name) {
#if LV_USE_OBJ_NAME
    lv_obj_t* const* roots = layers();
    for (int i = 0; i < 3; ++i) {
        if (!roots[i]) continue;
        if (lv_obj_t* o = lv_obj_find_by_name(roots[i], name.c_str())) return o;
    }
#else
    (void)name;
#endif
    return nullptr;
}

const char* objName(const lv_obj_t* o) {
#if LV_USE_OBJ_NAME
    return lv_obj_get_name(o);
#else
    (void)o;
    return nullptr;
#endif
}

lv_obj_t* hitTest(int x, int y) {
    lv_point_t pt{x, y};
    lv_obj_t* const* roots = layers();
    for (int i = 0; i < 3; ++i) {
        if (!roots[i]) continue;
        if (lv_obj_t* o = lv_indev_search_obj(roots[i], &pt)) return o;
    }
    return nullptr;
}

bool isAncestor(const lv_obj_t* anc, const lv_obj_t* o) {
    for (; o; o = lv_obj_get_parent(o)) {
        if (o == anc) return true;
    }
    return false;
}

std::string describe(const lv_obj_t* o) {
    if (!o) return "nothing";
    const lv_obj_class_t* cls = lv_obj_get_class(o);
    std::string s = (cls && cls->name) ? cls->name : "obj";
    if (const char* n = objName(o)) s += std::string(" @") + n;
    return s;
}

// Text of a spangroup: all its spans in order
std::string spanText(lv_obj_t* o) {
    std::string s;
#if LV_USE_SPAN
    const uint32_t n = lv_spangroup_get_span_count(o);
    for (uint32_t i = 0; i < n; ++i) {
        lv_span_t* sp = lv_spangroup_get_child(o, static_cast<int32_t>(i));
        if (sp && sp->txt) s += sp->txt;
    }
#else
    (void)o;
#endif
    return s;
}

bool isSpangroup(const lv_obj_t* o) {
#if LV_USE_SPAN
    return lv_obj_check_type(o, &lv_spangroup_class);
#else
    (void)o;
    return false;
#endif
}

// Widget value as text. Each widget is guarded: the firmware's lv_conf may disable it.
std::string stateOf(lv_obj_t* o) {
    char buf[128] = {0};
    (void)buf;
    if (lv_obj_check_type(o, &lv_label_class)) return lv_label_get_text(o);
    if (isSpangroup(o)) return spanText(o);
#if LV_USE_SPINBOX
    if (lv_obj_check_type(o, &lv_spinbox_class)) return std::to_string(lv_spinbox_get_value(o));
#endif
#if LV_USE_TEXTAREA
    if (lv_obj_check_type(o, &lv_textarea_class)) return lv_textarea_get_text(o);
#endif
#if LV_USE_SLIDER
    if (lv_obj_check_type(o, &lv_slider_class)) return std::to_string(lv_slider_get_value(o));
#endif
#if LV_USE_BAR
    if (lv_obj_check_type(o, &lv_bar_class)) return std::to_string(lv_bar_get_value(o));
#endif
#if LV_USE_ARC
    if (lv_obj_check_type(o, &lv_arc_class)) return std::to_string(lv_arc_get_value(o));
#endif
#if LV_USE_LED
    if (lv_obj_check_type(o, &lv_led_class)) return std::to_string(lv_led_get_brightness(o));
#endif
#if LV_USE_TABVIEW
    if (lv_obj_check_type(o, &lv_tabview_class)) return std::to_string(lv_tabview_get_tab_active(o));
#endif
#if LV_USE_DROPDOWN
    if (lv_obj_check_type(o, &lv_dropdown_class)) {
        lv_dropdown_get_selected_str(o, buf, sizeof buf);
        return buf;
    }
#endif
#if LV_USE_ROLLER
    if (lv_obj_check_type(o, &lv_roller_class)) {
        lv_roller_get_selected_str(o, buf, sizeof buf);
        return buf;
    }
#endif
    if (lv_obj_check_type(o, &lv_buttonmatrix_class)) {
        auto* bm = reinterpret_cast<lv_buttonmatrix_t*>(o);
        for (uint32_t i = 0; i < bm->btn_cnt; ++i) {
            if (lv_buttonmatrix_has_button_ctrl(o, i, LV_BUTTONMATRIX_CTRL_CHECKED)) {
                return lv_buttonmatrix_get_button_text(o, i);
            }
        }
        return "";
    }
    bool checkable = lv_obj_has_flag(o, LV_OBJ_FLAG_CHECKABLE);
#if LV_USE_SWITCH
    checkable = checkable || lv_obj_check_type(o, &lv_switch_class);
#endif
#if LV_USE_CHECKBOX
    checkable = checkable || lv_obj_check_type(o, &lv_checkbox_class);
#endif
    if (checkable) return lv_obj_has_state(o, LV_STATE_CHECKED) ? "on" : "off";
    return "";
}

// Visible text of a container (HTML innerText, roughly): labels and spangroups in tree order,
// hidden subtrees skipped, pieces joined by one space. The words of an HTML line (a row-wrap
// line box, ui_html_flow.cpp) touch: each keeps its own space, H<sub>2</sub>O reads "H2O".
void collectText(lv_obj_t* o, std::string& out) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    const bool line = lv_obj_get_style_flex_flow(o, LV_PART_MAIN) == LV_FLEX_FLOW_ROW_WRAP;
    const uint32_t n = lv_obj_get_child_count(o);
    std::string piece;
    if (lv_obj_check_type(o, &lv_label_class)) {
        piece = lv_label_get_text(o);
    } else if (isSpangroup(o)) {
        piece = spanText(o);
    } else if (line) {
        for (uint32_t i = 0; i < n; ++i) {
            std::string part;
            collectText(lv_obj_get_child(o, i), part);
            piece += part;
        }
    }
    if (!piece.empty()) {
        if (!out.empty() && !std::isspace(static_cast<unsigned char>(out.back())) &&
            !std::isspace(static_cast<unsigned char>(piece.front()))) {
            out += ' ';
        }
        out += piece;
    }
    if (line) return;  // its children are in the piece
    for (uint32_t i = 0; i < n; ++i) collectText(lv_obj_get_child(o, i), out);
}

std::string textContent(lv_obj_t* o) {
    std::string s;
    collectText(o, s);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

bool valueMatches(const std::string& actual, const std::string& expected, bool contains = false) {
    if (contains) return actual.find(expected) != std::string::npos;
    // "lo..hi": numeric range. Parse each side separately: strtod("25..35") would eat "25."
    auto number = [](const std::string& s, double& out) {
        char* end = nullptr;
        out = std::strtod(s.c_str(), &end);
        return !s.empty() && end == s.c_str() + s.size();
    };
    const size_t dots = expected.find("..");
    double lo = 0, hi = 0, v = 0;
    if (dots != std::string::npos && number(expected.substr(0, dots), lo) &&
        number(expected.substr(dots + 2), hi) && number(actual, v)) {
        return v >= lo && v <= hi;
    }
    return actual == expected;
}

// A label matches when its whole text equals `text`, or one of its lines does
// (dropdown lists and rollers keep all options in one multi-line label).
bool matchLabel(lv_obj_t* o, const std::string& text, int& x, int& y) {
    const char* s = lv_label_get_text(o);
    if (!s) return false;
    lv_area_t c;
    lv_obj_get_content_coords(o, &c);
    std::string trimmed = s;  // word labels carry their trailing space
    while (!trimmed.empty() && trimmed.back() == ' ') trimmed.pop_back();
    if (text == s || text == trimmed) {
        x = (c.x1 + c.x2) / 2;
        y = (c.y1 + c.y2) / 2;
        return true;
    }
    if (!std::strchr(s, '\n')) return false;
    const int32_t line_h = lv_font_get_line_height(lv_obj_get_style_text_font(o, LV_PART_MAIN));
    uint32_t char_id = 0;
    const char* line = s;
    for (;;) {
        const char* end = std::strchr(line, '\n');
        const size_t len = end ? static_cast<size_t>(end - line) : std::strlen(line);
        if (len == text.size() && std::memcmp(line, text.data(), len) == 0) {
            lv_point_t pos;
            lv_label_get_letter_pos(o, char_id, &pos);
            x = (c.x1 + c.x2) / 2;
            y = c.y1 + pos.y + line_h / 2;
            return true;
        }
        if (!end) return false;
        for (size_t k = 0; k < len; ++k) {
            if ((static_cast<unsigned char>(line[k]) & 0xC0) != 0x80) ++char_id;  // UTF-8 chars
        }
        ++char_id;  // '\n'
        line = end + 1;
    }
}

lv_obj_t* findText(lv_obj_t* o, const std::string& text, int& x, int& y) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return nullptr;
    // has_class, not check_type: rollers use a label subclass for their options
    if (lv_obj_has_class(o, &lv_label_class) && lv_obj_is_visible(o) && matchLabel(o, text, x, y)) {
        return o;
    }
    // formatted paragraph: whole text, or one of its spans (a link) — tap its centre
    if (isSpangroup(o) && lv_obj_is_visible(o)) {
        bool hit = spanText(o) == text;
#if LV_USE_SPAN
        for (uint32_t i = 0; !hit && i < lv_spangroup_get_span_count(o); ++i) {
            lv_span_t* sp = lv_spangroup_get_child(o, static_cast<int32_t>(i));
            hit = sp && sp->txt && text == sp->txt;
        }
#endif
        if (hit) {
            lv_area_t c;
            lv_obj_get_content_coords(o, &c);
            x = (c.x1 + c.x2) / 2;
            y = (c.y1 + c.y2) / 2;
            return o;
        }
    }
    bool is_matrix = lv_obj_check_type(o, &lv_buttonmatrix_class);
#if LV_USE_KEYBOARD
    is_matrix = is_matrix || lv_obj_check_type(o, &lv_keyboard_class);
#endif
    if (is_matrix && lv_obj_is_visible(o)) {
        auto* bm = reinterpret_cast<lv_buttonmatrix_t*>(o);
        for (uint32_t i = 0; i < bm->btn_cnt; ++i) {
            const char* bt = lv_buttonmatrix_get_button_text(o, i);
            if (!bt || text != bt) continue;
            if (lv_buttonmatrix_has_button_ctrl(o, i, LV_BUTTONMATRIX_CTRL_HIDDEN)) continue;
            const lv_area_t& a = bm->button_areas[i];
            x = o->coords.x1 + (a.x1 + a.x2) / 2;
            y = o->coords.y1 + (a.y1 + a.y2) / 2;
            return o;
        }
    }
    const uint32_t n = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < n; ++i) {
        if (lv_obj_t* hit = findText(lv_obj_get_child(o, i), text, x, y)) return hit;
    }
    return nullptr;
}

using NameOf = std::function<std::string(const lv_obj_t*)>;

void dumpObj(std::ostream& f, lv_obj_t* o, int depth, const NameOf& nameOf, Panel* bounds) {
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    const lv_obj_class_t* cls = lv_obj_get_class(o);
    const std::string pad(depth * 2, ' ');
    f << pad << "{\"type\": " << jsonEscape(cls && cls->name ? cls->name : "obj");
    if (const char* n = objName(o)) {
        f << ", \"name\": " << jsonEscape(n);
    } else if (nameOf) {
        const std::string id = nameOf(o);
        if (!id.empty()) f << ", \"name\": " << jsonEscape(id.c_str());
    }
    f << ", \"x\": " << a.x1 << ", \"y\": " << a.y1 << ", \"w\": " << lv_area_get_width(&a)
      << ", \"h\": " << lv_area_get_height(&a);
    if (!lv_obj_is_visible(o)) {
        f << ", \"visible\": false";
        if (bounds && lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN))
            f << ", \"hidden\": true";
    } else if (bounds) {
        dumpBounds(f, o, *bounds);
    }
    // Overflow a robot should notice: content taller/wider than the box (shows a scrollbar)
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE)) {
        const int32_t sy = lv_obj_get_scroll_top(o) + lv_obj_get_scroll_bottom(o);
        const int32_t sx = lv_obj_get_scroll_left(o) + lv_obj_get_scroll_right(o);
        if (sy > 0) f << ", \"overflow_y\": " << sy;
        if (sx > 0) f << ", \"overflow_x\": " << sx;
    }
    const std::string v = stateOf(o);
    if (!v.empty()) f << ", \"value\": " << jsonEscape(v.c_str());
    const uint32_t n = lv_obj_get_child_count(o);
    if (n) {
        f << ", \"children\": [\n";
        for (uint32_t i = 0; i < n; ++i) {
            dumpObj(f, lv_obj_get_child(o, i), depth + 1, nameOf, bounds);
            f << (i + 1 < n ? ",\n" : "\n");
        }
        f << pad << "]";
    }
    f << "}";
}

// What a finger presses: a button, a field, a list, a box, a slider, a switch, a roller. What is in
// one (a button's text, a field's line) is the control itself
bool isControl(const lv_obj_t* o) {
    const bool pressed = lv_obj_has_class(o, &lv_button_class) || lv_obj_has_class(o, &lv_checkbox_class);
    const bool typed = lv_obj_has_class(o, &lv_textarea_class) || lv_obj_has_class(o, &lv_dropdown_class);
    const bool moved = lv_obj_has_class(o, &lv_slider_class) || lv_obj_has_class(o, &lv_switch_class) ||
                       lv_obj_has_class(o, &lv_roller_class);
    return pressed || typed || moved;
}

// The controls under o, not hidden (scrolled away counts: a whole page is checked, not its window)
void collectControls(lv_obj_t* o, std::vector<lv_obj_t*>& out) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN))
        return;
    if (isControl(o)) {
        out.push_back(o);
        return;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i)
        collectControls(lv_obj_get_child(o, static_cast<int32_t>(i)), out);
}

// How far apart two boxes are, px: across the gap along the axis they do not overlap on; 0 they
// touch, below 0 they overlap
int apartBy(const lv_area_t& a, const lv_area_t& b) {
    const int across = std::max(b.x1 - a.x2 - 1, a.x1 - b.x2 - 1);
    const int down = std::max(b.y1 - a.y2 - 1, a.y1 - b.y2 - 1);
    return std::max(across, down);
}

// Hidden: it or a parent of it (lv_obj_is_visible says no to what is only scrolled away too)
bool hiddenInTree(const lv_obj_t* o) {
    for (; o; o = lv_obj_get_parent(o)) {
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return true;
    }
    return false;
}

std::string hexColor(lv_color_t c) {
    char s[8];
    std::snprintf(s, sizeof s, "#%02X%02X%02X", c.red, c.green, c.blue);
    return s;
}

// What moves on an element, as LVGL has it now (mid-transition too): opa and the colors' opa
// 0..255, scale 256 = 1, rotation in 0.1°, translate in px (a % of the object's own size too)
void dumpMotion(std::ostream& f, const lv_obj_t* o) {
    int32_t tx = lv_obj_get_style_translate_x(o, LV_PART_MAIN), ty = lv_obj_get_style_translate_y(o, LV_PART_MAIN);
    if (LV_COORD_IS_PCT(tx)) tx = LV_COORD_GET_PCT(tx) * lv_obj_get_width(o) / 100;
    if (LV_COORD_IS_PCT(ty)) ty = LV_COORD_GET_PCT(ty) * lv_obj_get_height(o) / 100;
    f << ", \"style\": {\"opa\": " << int(lv_obj_get_style_opa(o, LV_PART_MAIN))
      << ", \"bg\": \"" << hexColor(lv_obj_get_style_bg_color(o, LV_PART_MAIN))
      << "\", \"bg_opa\": " << int(lv_obj_get_style_bg_opa(o, LV_PART_MAIN))
      << ", \"color\": \"" << hexColor(lv_obj_get_style_text_color(o, LV_PART_MAIN))
      << "\", \"color_opa\": " << int(lv_obj_get_style_text_opa(o, LV_PART_MAIN))
      << ", \"translate\": [" << tx << ", " << ty << "]"
      << ", \"scale\": [" << lv_obj_get_style_transform_scale_x(o, LV_PART_MAIN) << ", "
      << lv_obj_get_style_transform_scale_y(o, LV_PART_MAIN) << "]"
      << ", \"rotation\": " << lv_obj_get_style_transform_rotation(o, LV_PART_MAIN) << "}";
}

// The elements as nested JSON: each one with the box of its object, if it has one, and, if it
// has an id, what moves on it (anim_judge.py)
void dumpDom(std::ostream& f, const std::vector<DomNode>& nodes) {
    f << "[";
    int open = -1;  // the depth of the element written last: its "}" is not written yet
    for (const DomNode& n : nodes) {
        if (n.depth > open) {
            if (open >= 0) f << ", \"children\": [";
            f << "\n";
        } else {
            f << "}";
            for (int d = open; d > n.depth; --d) f << "]}";
            f << ",\n";
        }
        open = n.depth;
        f << std::string(2 * (n.depth + 1), ' ') << "{\"tag\": " << jsonEscape(n.tag.c_str());
        if (!n.id.empty()) f << ", \"id\": " << jsonEscape(n.id.c_str());
        if (n.obj) {
            lv_area_t a;
            lv_obj_get_coords(n.obj, &a);
            f << ", \"x\": " << a.x1 << ", \"y\": " << a.y1 << ", \"w\": " << lv_area_get_width(&a)
              << ", \"h\": " << lv_area_get_height(&a);
            if (hiddenInTree(n.obj)) f << ", \"hidden\": true";
            if (!n.id.empty()) dumpMotion(f, n.obj);
        }
    }
    if (open >= 0) {
        f << "}";
        for (int d = open; d > 0; --d) f << "]}";
        f << "\n";
    }
    f << "]";
}

// What the panel redrew during `idle`. LVGL flushes an area it redraws in stripes of its draw
// buffer: the stripes of one area are put back together, and an area redrawn again is counted
// again, not listed again
class Redraw {
public:
    void add(const lv_area_t& a, bool last) {
        px_ += static_cast<uint64_t>(lv_area_get_size(&a));
        if (open_ && a.x1 == box_.x1 && a.x2 == box_.x2 && a.y1 == box_.y2 + 1) {
            box_.y2 = a.y2;
        } else {
            close();
            box_ = a;
            open_ = true;
        }
        if (last) {
            close();
            ++frames_;
        }
    }

    uint64_t px() const { return px_; }
    uint32_t frames() const { return frames_; }

    // {"ms": 2000, "px": 3360, "frames": 2, "areas": [{"x": 200, "y": 12, "w": 84, "h": 20,
    //  "times": 2}]} - the areas that took the most pixels first, kMaxAreas of them
    bool save(const std::filesystem::path& path, uint32_t ms) {
        close();
        std::sort(areas_.begin(), areas_.end(), [](const Area& p, const Area& q) {
            return pixels(p) != pixels(q) ? pixels(p) > pixels(q)
                 : p.box.y1 != q.box.y1   ? p.box.y1 < q.box.y1
                                          : p.box.x1 < q.box.x1;
        });
        std::ofstream f(path);
        if (!f) return false;
        f << "{\"ms\": " << ms << ", \"px\": " << px_ << ", \"frames\": " << frames_ << ", \"areas\": [";
        for (size_t i = 0; i < areas_.size() && i < kMaxAreas; ++i) {
            const lv_area_t& b = areas_[i].box;
            f << (i ? ",\n  " : "\n  ") << "{\"x\": " << b.x1 << ", \"y\": " << b.y1 << ", \"w\": "
              << lv_area_get_width(&b) << ", \"h\": " << lv_area_get_height(&b) << ", \"times\": "
              << areas_[i].times << "}";
        }
        f << "]}\n";
        f.close();
        return static_cast<bool>(f);
    }

private:
    struct Area {
        lv_area_t box;
        uint32_t times;
    };
    static constexpr size_t kMaxAreas = 10;

    static uint64_t pixels(const Area& e) {
        return static_cast<uint64_t>(lv_area_get_size(&e.box)) * e.times;
    }

    void close() {
        if (!open_) return;
        open_ = false;
        for (Area& e : areas_) {
            if (e.box.x1 == box_.x1 && e.box.y1 == box_.y1 && e.box.x2 == box_.x2 && e.box.y2 == box_.y2) {
                ++e.times;
                return;
            }
        }
        areas_.push_back({box_, 1});
    }

    uint64_t px_ = 0;
    uint32_t frames_ = 0;
    std::vector<Area> areas_;
    lv_area_t box_{};
    bool open_ = false;
};

}  // namespace

Robot::Robot(Panel& panel, Advance advance, std::filesystem::path out_dir, RobotHooks hooks)
    : panel_(panel), advance_(std::move(advance)), out_dir_(std::move(out_dir)), hooks_(std::move(hooks)) {}

lv_obj_t* Robot::findById(const std::string& id) const {
#if __has_include("ui/ui_clipboard.h")
    if (UI::ClipboardMenu::active()) {
        using namespace UI::ClipboardMenu;
        if (id == "clipboard.selectAll")
            return control(Action::SelectAll);
        if (id == "clipboard.copy")
            return control(Action::Copy);
        if (id == "clipboard.cut")
            return control(Action::Cut);
        if (id == "clipboard.paste")
            return control(Action::Paste);
    }
#endif
    if (hooks_.findById) {
        if (lv_obj_t* o = hooks_.findById(id)) return o;
    }
    return findByObjName(id);
}

bool Robot::runFile(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) {
        std::fprintf(stderr, "[robot] cannot open script %s\n", pathUtf8(path).c_str());
        ++failed_;
        return false;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    return runText(ss.str(), pathUtf8(path.filename()));
}

bool Robot::runText(const std::string& text, const std::string& origin) {
    std::istringstream in(text);
    std::string line;
    int line_no = 0;
    while (std::getline(in, line)) {
        ++line_no;
        const std::string where = origin + ":" + std::to_string(line_no);
        // "> line": raw firmware console input, passed through untouched (no ';' split)
        const size_t first = line.find_first_not_of(" \t");
        if (first != std::string::npos && line[first] == '>') {
            const size_t start = line.find_first_not_of(" \t", first + 1);
            const std::string cmd = start == std::string::npos ? "" : line.substr(start);
            if (!hooks_.console) {
                std::printf("[robot %6u] ✗ %s no firmware console in this build\n", lv_tick_get(), where.c_str());
                ++failed_;
                return false;
            }
            std::printf("[robot %6u] > %s\n", lv_tick_get(), cmd.c_str());
            SimStack::setScenario(where.c_str(), line.c_str());
            hooks_.console(cmd);
            if (!advance_(20)) return false;  // let the firmware loop read and execute it
            continue;
        }
        for (const std::string& cmd : splitCommands(line)) {
            const std::vector<std::string> a = tokenize(cmd);
            if (a.empty() || a[0][0] == '#') continue;
            SimStack::setScenario(where.c_str(), cmd.c_str());
            if (!exec(a, where)) return false;
            if (quit_) return true;
        }
    }
    return true;
}

bool Robot::resolve(const std::string& t, Point& p, std::string& err) {
    lv_obj_t* target = nullptr;
    if (!t.empty() && t[0] == '@') {
        std::string name = t.substr(1);
        double fx = 0.5, fy = 0.5;
        // A WebView target can also have a local point: @reader::save:0.2,0.5.
        const auto scope = name.find("::");
        const size_t colon = name.find(':', scope == name.npos ? 0 : scope + 2);
        if (colon != std::string::npos) {
            if (std::sscanf(name.c_str() + colon + 1, "%lf,%lf", &fx, &fy) != 2) {
                err = "bad point in " + t + " (use @name:0.5,0.5)";
                return false;
            }
            name.resize(colon);
        }
        target = findById(name);
        if (!target) {
            err = "no widget @" + name;
            return false;
        }
        lv_obj_update_layout(target);
        lv_area_t a;
        lv_obj_get_coords(target, &a);
        p.x = a.x1 + static_cast<int>(fx * (lv_area_get_width(&a) - 1) + 0.5);
        p.y = a.y1 + static_cast<int>(fy * (lv_area_get_height(&a) - 1) + 0.5);
        if (!lv_obj_is_visible(target)) {
            err = "@" + name + " is not visible (hidden or scrolled away)";
            return false;
        }
    } else if (!t.empty() && t[0] == '"') {
        const std::string text = unquote(t);
        lv_obj_t* const* roots = layers();
        for (int i = 0; i < 3 && !target; ++i) {
            if (roots[i]) target = findText(roots[i], text, p.x, p.y);
        }
        if (!target) {
            err = "no visible text " + t;
            return false;
        }
    } else {
        if (std::sscanf(t.c_str(), "%d,%d", &p.x, &p.y) != 2) {
            err = "bad target '" + t + "' (use @name, \"text\" or x,y)";
            return false;
        }
        return true;  // raw coordinates: no actionability check, like a real finger
    }

    if (p.x < 0 || p.y < 0 || p.x >= panel_.width() || p.y >= panel_.height()) {
        err = t + " is off-screen at (" + std::to_string(p.x) + "," + std::to_string(p.y) + ")";
        return false;
    }
    // Actionability: the finger must land on the target (or its child/parent), not on
    // something that covers it.
    lv_obj_t* hit = hitTest(p.x, p.y);
    if (!hit || !(isAncestor(hit, target) || isAncestor(target, hit))) {
        err = t + " at (" + std::to_string(p.x) + "," + std::to_string(p.y) + ") is covered by " +
              describe(hit);
        return false;
    }
    return true;
}

bool Robot::tap(const Point& p, uint32_t hold_ms) {
    panel_.touch(p.x, p.y, true);
    if (!advance_(hold_ms)) return false;
    panel_.touch(p.x, p.y, false);
    return advance_(kSettleMs);
}

bool Robot::drag(const Point& from, const Point& to, uint32_t ms) {
    panel_.touch(from.x, from.y, true);
    if (!advance_(40)) return false;
    const uint32_t steps = std::max<uint32_t>(1, ms / 10);
    for (uint32_t i = 1; i <= steps; ++i) {
        const int x = from.x + static_cast<int>((to.x - from.x) * static_cast<int64_t>(i) / steps);
        const int y = from.y + static_cast<int>((to.y - from.y) * static_cast<int64_t>(i) / steps);
        panel_.touch(x, y, true);
        if (!advance_(std::max<uint32_t>(1, ms / steps))) return false;
    }
    if (!advance_(40)) return false;  // rest before lifting: no fling
    panel_.touch(to.x, to.y, false);
    return advance_(kSettleMs);
}

bool Robot::saveTree(const std::filesystem::path& path, bool bounds) {
    lv_refr_now(nullptr);
    std::ofstream f(path);
    if (!f) return false;
    f << "{\"time_ms\": " << lv_tick_get() << ",\n";
    if (hooks_.memJson) f << "\"mem\": " << hooks_.memJson() << ",\n";
    f << "\"screen\":\n";
    dumpObj(f, lv_screen_active(), 0, hooks_.nameOf, bounds ? &panel_ : nullptr);
    f << ",\n\"top\":\n";
    dumpObj(f, lv_layer_top(), 0, hooks_.nameOf, bounds ? &panel_ : nullptr);
    if (hooks_.domNodes) {
        f << ",\n\"dom\": ";
        dumpDom(f, hooks_.domNodes());
    }
    f << "\n}\n";
    f.close();
    return static_cast<bool>(f);
}

static std::string displayedValue(lv_obj_t* object) {
    std::string value = stateOf(object);
    const bool container = lv_obj_get_child_count(object) && !lv_obj_check_type(object, &lv_textarea_class);
    if (value.empty() && container)
        value = textContent(object);
    return value;
}

bool Robot::exec(const std::vector<std::string>& a, const std::string& where) {
    const std::string& cmd = a[0];
    const unsigned t = lv_tick_get();
    auto fail = [&](const std::string& msg) {
        std::printf("[robot %6u] ✗ %s %s\n", t, where.c_str(), msg.c_str());
        ++failed_;
        return false;
    };
    auto argMs = [&](size_t i, uint32_t def) {
        return i < a.size() ? static_cast<uint32_t>(std::strtoul(a[i].c_str(), nullptr, 10)) : def;
    };
    auto need = [&](size_t n) { return a.size() >= n; };
    std::string err;
    Point p, q;

    if (cmd == "waitfor") {
        const bool syntax = a.size() == 4 && a[1].size() > 1 && a[1][0] == '@';
        if (!syntax)
            return fail("waitfor @id <value> <ms>");
        const auto id = a[1].substr(1);
        const auto expected = unquote(a[2]);
        const uint32_t limit = argMs(3, 0);
        if (!limit || limit > 60000)
            return fail("waitfor: timeout must be 1..60000 ms");
        std::string actual;
        for (;;) {
            // Navigation can replace the whole DOM between two passes.
            auto* object = findById(id);
            if (object) {
                if (expected == ":image") {
                    // A lazy image starts as a visible slot without decoded pixels.
                    auto* child = lv_obj_get_child(object, 0);
                    const bool loaded = lv_obj_has_class(object, &lv_image_class) ||
                                        (child && lv_obj_has_class(child, &lv_image_class));
                    actual = loaded && lv_obj_is_visible(object) ? ":image" : "no visible image";
#if __has_include("ui/ui_webview.h")
                } else if (expected == ":images") {
                    const bool ready = UI::WebView::visibleImagesReady(object);
                    actual = ready ? ":images" : "waiting for WebView images";
#endif
                } else if (expected == ":visible") {
                    actual = lv_obj_is_visible(object) ? ":visible" : ":hidden";
                } else {
                    actual = displayedValue(object);
                }
                if (valueMatches(actual, expected, false)) {
                    ++passed_;
                    return true;
                }
            } else {
                actual = "no widget";
            }
            const uint32_t elapsed = lv_tick_get() - t;
            if (elapsed >= limit)
                return fail(a[1] + " after " + a[3] + " ms: " + actual + ", expected " + expected);
            if (!advance_(std::min<uint32_t>(20, limit - elapsed)))
                return false;
        }
    }
    if (cmd == "wait") {
        if (!need(2)) return fail("wait <ms>");
        return advance_(argMs(1, 0));
    }
    if (cmd == "focusout" || cmd == "focusin") {
        if (!hooks_.pointer || a.size() != 1)
            return fail(cmd + " needs a window and no arguments");
        hooks_.pointer(cmd, 0, 0, 0, 0);
        return advance_(80);
    }
    const bool mouse = cmd == "click" || cmd == "rightclick" || cmd == "doubleclick" || cmd == "mousedown" || cmd == "mouseup";
    if (mouse || cmd == "finger" || cmd == "wheel") {
        const auto count = cmd == "wheel" ? 4u : 2u;
        if (!hooks_.pointer || a.size() != count)
            return fail(cmd + " needs a window, a target and, for wheel, right and down steps");
        if (!resolve(a[1], p, err))
            return fail(cmd + ": " + err);
        float right = 0, down = 0;
        if (cmd == "wheel") {
            const auto delta = [](const std::string& value, float& out) {
                char* end = nullptr;
                out = std::strtof(value.c_str(), &end);
                return !value.empty() && end == value.c_str() + value.size() && std::isfinite(out) && std::abs(out) <= 100;
            };
            if (!delta(a[2], right) || !delta(a[3], down))
                return fail("wheel needs two numbers from -100 to 100");
        }
        if (cmd == "doubleclick") {
            // Both clicks reach the panel before the next LVGL read.
            hooks_.pointer("click", p.x, p.y, 0, 0);
            hooks_.pointer("click", p.x, p.y, 0, 0);
        } else {
            hooks_.pointer(cmd, p.x, p.y, right, down);
        }
        return advance_(80);
    }
    if (cmd == "mode") {
        const bool valid = a.size() == 2 && (a[1] == "desktop" || a[1] == "device");
        if (!valid || !hooks_.displayMode)
            return fail("mode device|desktop needs a simulator window");
        if (!hooks_.displayMode(a[1] == "desktop"))
            return fail("cannot switch display mode");
        return advance_(100);
    }
    if (cmd == "type" || cmd == "key") {
        if (a.size() != 2 || !hooks_.keyboard)
            return fail(cmd + " needs one argument and a simulator window");
        if (!hooks_.keyboard(cmd == "type", unquote(a[1])))
            return fail(cmd + ": could not queue the SDL event");
        return advance_(40);
    }
    if (cmd == "tap" || cmd == "longpress" || cmd == "press" || cmd == "move") {
        if (!need(2)) return fail(cmd + " <target>");
        if (!resolve(a[1], p, err)) return fail(cmd + ": " + err);
        std::printf("[robot %6u] %s %s → (%d,%d)\n", t, cmd.c_str(), a[1].c_str(), p.x, p.y);
        if (cmd == "tap") return tap(p, kTapHoldMs);
        if (cmd == "longpress") return tap(p, argMs(2, 800));
        panel_.touch(p.x, p.y, cmd == "press" ? true : panel_.touchPressed());
        return advance_(1);
    }
    if (cmd == "release") {
        panel_.touch(panel_.touchX(), panel_.touchY(), false);
        return advance_(kSettleMs);
    }
    if (cmd == "drag") {
        if (!need(3)) return fail("drag <from> <to> [ms]");
        if (!resolve(a[1], p, err) || !resolve(a[2], q, err)) return fail("drag: " + err);
        std::printf("[robot %6u] drag (%d,%d) → (%d,%d)\n", t, p.x, p.y, q.x, q.y);
        return drag(p, q, argMs(3, 300));
    }
    // expect @id :x | :y | :w | :h <value | lo..hi>   its box in its parent's content, laid out now
    if (cmd == "expect" && a.size() >= 3 && (a[2] == ":x" || a[2] == ":y" || a[2] == ":w" || a[2] == ":h")) {
        if (!need(4) || a[1][0] != '@') return fail("expect @id " + a[2] + " <px>");
        lv_obj_t* o = findById(a[1].substr(1));
        if (!o) return fail("no widget " + a[1]);
        lv_obj_update_layout(o);
        const int v = a[2] == ":x" ? lv_obj_get_x(o) : a[2] == ":y" ? lv_obj_get_y(o)
                    : a[2] == ":w" ? lv_obj_get_width(o) : lv_obj_get_height(o);
        const std::string actual = std::to_string(v), expected = unquote(a[3]);
        if (valueMatches(actual, expected)) {
            ++passed_;
            std::printf("[robot %6u] ✓ %s %s = %s\n", t, a[1].c_str(), a[2].c_str(), actual.c_str());
        } else {
            fail(a[1] + " " + a[2] + " = " + actual + ", expected " + expected);
        }
        return true;
    }
    // The panel backlight is independent of the raw pixel buffer.
    if (cmd == "expect" && need(3) && a[1] == "backlight") {
        const auto actual = std::to_string(panel_.brightness());
        if (actual != a[2])
            return fail("expected backlight " + a[2] + ", got " + actual);
        ++passed_;
        return true;
    }
    // expect [@id] apart <px>   every two controls on the screen (in @id) at least <px> apart: none
    // sticks to another or covers it (isControl; a page that scrolls is checked whole)
    const bool apartAll = cmd == "expect" && need(3) && a[1] == "apart";
    const bool apartIn = cmd == "expect" && need(4) && a[1][0] == '@' && a[2] == "apart";
    if (apartAll || apartIn) {
        std::vector<lv_obj_t*> controls;
        if (apartIn) {
            lv_obj_t* scope = findById(a[1].substr(1));
            if (!scope)
                return fail("no widget " + a[1]);
            lv_obj_update_layout(scope);
            collectControls(scope, controls);
        } else {
            lv_obj_t* const* roots = layers();
            for (int i = 1; i < 3; ++i) {  // the top layer and the screen
                if (!roots[i])
                    continue;
                lv_obj_update_layout(roots[i]);
                collectControls(roots[i], controls);
            }
        }
        const int least = std::atoi(a[apartIn ? 3 : 2].c_str());
        auto name = [&](lv_obj_t* o) {
            const std::string id = hooks_.nameOf ? hooks_.nameOf(o) : "";
            lv_area_t c;
            lv_obj_get_coords(o, &c);
            const std::string what = id.empty() ? std::string(o->class_p->name ? o->class_p->name : "?") : "@" + id;
            return what + " (" + std::to_string(c.x1) + "," + std::to_string(c.y1) + ")";
        };
        std::string close;
        int count = 0;
        for (size_t i = 0; i < controls.size(); ++i) {
            for (size_t j = i + 1; j < controls.size(); ++j) {
                lv_area_t p1, p2;
                lv_obj_get_coords(controls[i], &p1);
                lv_obj_get_coords(controls[j], &p2);
                const int gap = apartBy(p1, p2);
                if (gap >= least)
                    continue;
                if (++count <= 3)
                    close += "; " + name(controls[i]) + " and " + name(controls[j]) + " " + std::to_string(gap) + " px";
            }
        }
        if (!count) {
            ++passed_;
            std::printf("[robot %6u] ✓ %zu controls %d px apart or more\n", t, controls.size(), least);
        } else {
            fail(std::to_string(count) + " pairs of controls closer than " + std::to_string(least) + " px" + close);
        }
        return true;
    }
    // expect <@id|"text"> :visible | :hidden
    if (cmd == "expect" && need(3) && (a[2] == ":visible" || a[2] == ":hidden")) {
        lv_obj_t* o = nullptr;
        if (a[1][0] == '@') {
            o = findById(a[1].substr(1));
        } else {
            int x = 0, y = 0;
            lv_obj_t* const* roots = layers();
            for (int i = 0; i < 3 && !o; ++i) {
                if (roots[i]) o = findText(roots[i], unquote(a[1]), x, y);
            }
        }
        const bool visible = o && lv_obj_is_visible(o);
        const bool want = a[2] == ":visible";
        if (visible == want) {
            ++passed_;
            std::printf("[robot %6u] ✓ %s %s\n", t, a[1].c_str(), a[2].c_str());
        } else {
            fail(a[1] + (o ? (visible ? " is visible" : " is hidden") : " not found") + ", expected " + a[2]);
        }
        return true;
    }
    if (cmd == "dram-until") {
        if (a.size() != 2 || !hooks_.dramUntil)
            return fail("dram-until <free bytes|release> requires a board heap");
        if (!hooks_.dramUntil(a[1]))
            return fail("dram-until: could not reach " + a[1]);
        return true;
    }
    // expect mem.<heap>_<field> <value | lo..hi>   e.g. expect mem.dram_free 40000..999999
    if (cmd == "expect" && need(3) && a[1].rfind("mem.", 0) == 0) {
        double v = 0;
        if (!hooks_.memValue) return fail("no memory model in this build");
        if (!hooks_.memValue(a[1].substr(4), v)) {
            fail(a[1] + ": no such memory figure (display_lines or dram_|psram_ + free, min_free, largest, total, blocks, failed)");
            return true;
        }
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.0f", v);
        if (valueMatches(buf, unquote(a[2]))) {
            ++passed_;
            std::printf("[robot %6u] ✓ %s = %s\n", t, a[1].c_str(), buf);
        } else {
            fail(a[1] + " = " + buf + ", expected " + unquote(a[2]));
        }
        return true;
    }
    // expect idle.px | idle.frames <value | lo..hi>   what the last `idle` saw redrawn
    const bool expectIdle = cmd == "expect" && need(3) && (a[1] == "idle.px" || a[1] == "idle.frames");
    if (expectIdle) {
        if (!idle_measured_)
            return fail(a[1] + ": no idle before it");
        const std::string actual = std::to_string(a[1] == "idle.px" ? idle_px_ : idle_frames_);
        if (valueMatches(actual, unquote(a[2]))) {
            ++passed_;
            std::printf("[robot %6u] ✓ %s = %s\n", t, a[1].c_str(), actual.c_str());
        } else {
            fail(a[1] + " = " + actual + ", expected " + unquote(a[2]));
        }
        return true;
    }
    // expect slept.ms <value | lo..hi>   how long the board light-slept since power-on
    if (cmd == "expect" && need(3) && a[1] == "slept.ms") {
        if (!hooks_.sleptMs)
            return fail("no light sleep in this build");
        const std::string actual = std::to_string(hooks_.sleptMs());
        if (valueMatches(actual, unquote(a[2]))) {
            ++passed_;
            std::printf("[robot %6u] ✓ slept.ms = %s\n", t, actual.c_str());
        } else {
            fail("slept.ms = " + actual + ", expected " + unquote(a[2]));
        }
        return true;
    }
    // expect <target> [contains] <value>
    const bool contains = cmd == "expect" && a.size() >= 4 && a[2] == "contains";
    if (cmd == "expect" && need(3) && a[1][0] == '$') {
        const std::string expected = unquote(a[contains ? 3 : 2]);
        std::string actual;
        if (!hooks_.stateVar) return fail("no app state in this build");
        if (!hooks_.stateVar(a[1].substr(1), actual)) {
            fail(a[1] + " is not defined in app state");
            return true;
        }
        if (valueMatches(actual, expected, contains)) {
            ++passed_;
            std::printf("[robot %6u] ✓ %s = \"%s\"\n", t, a[1].c_str(), actual.c_str());
        } else {
            fail(a[1] + " = \"" + actual + "\", expected \"" + expected + "\"");
        }
        return true;
    }
    if (cmd == "scroll" || cmd == "text" || cmd == "expect") {
        if (!need(cmd == "scroll" ? 2 : 3) || a[1][0] != '@') return fail(cmd + " @id ...");
        lv_obj_t* o = findById(a[1].substr(1));
        if (!o) return fail("no widget " + a[1]);
        if (cmd == "scroll") {
            lv_obj_scroll_to_view_recursive(o, LV_ANIM_OFF);
            return advance_(1);
        }
        const std::string value = unquote(a[2]);
        if (cmd == "text") {
            if (lv_obj_check_type(o, &lv_textarea_class)) {
                lv_textarea_set_text(o, value.c_str());
            } else if (lv_obj_check_type(o, &lv_label_class)) {
                lv_label_set_text(o, value.c_str());
            } else {
                return fail("text: " + describe(o) + " has no text");
            }
            std::printf("[robot %6u] text %s = \"%s\"\n", t, a[1].c_str(), value.c_str());
            return advance_(1);
        }
        const std::string actual = displayedValue(o);
        const std::string expected = contains ? unquote(a[3]) : value;
        if (valueMatches(actual, expected, contains)) {
            ++passed_;
            std::printf("[robot %6u] ✓ %s = \"%s\"\n", t, a[1].c_str(), actual.c_str());
        } else {
            fail(a[1] + " = \"" + actual + "\", expected " + (contains ? "to contain " : "") + "\"" +
                 expected + "\"");
        }
        return true;  // a failed check does not stop the script
    }
    if (cmd == "shot" || cmd == "tree") {
        const bool bounds = cmd == "tree" && a.size() == 3 && a[2] == "bounds";
        if (a.size() != 2 && !bounds)
            return fail(cmd == "shot" ? "shot <name>" : "tree <name> [bounds]");
        const auto path = out_dir_ / hostPath(a[1] + (cmd == "shot" ? ".png" : ".json")).relative_path();
        bool ok;
        if (cmd == "shot") {
            lv_refr_now(nullptr);  // render pending changes first: the shot is what the panel shows now
            ok = panel_.savePng(path);
        } else {
            ok = saveTree(path, bounds);
        }
        const auto name = pathUtf8(path);
        if (!ok)
            return fail("cannot write " + name);
        std::printf("[robot %6u] %s %s\n", t, cmd.c_str(), name.c_str());
        return true;
    }
    if (cmd == "idle") {  // <ms> without a touch: what the panel redrew meanwhile
        if (!need(3) || argMs(2, 0) == 0) return fail("idle <name> <ms>");
        const uint32_t ms = argMs(2, 0);
        lv_refr_now(nullptr);  // what was pending is the screen being drawn, not its rest
        Redraw redraw;
        panel_.watchFlushes([&redraw](const lv_area_t& area, bool last) { redraw.add(area, last); });
        const bool going = advance_(ms);
        panel_.watchFlushes(nullptr);
        const auto path = out_dir_ / hostPath(a[1] + ".idle.json").relative_path();
        idle_px_ = redraw.px();
        idle_frames_ = redraw.frames();
        idle_measured_ = true;
        if (!redraw.save(path, ms))
            return fail("cannot write " + pathUtf8(path));
        std::printf("[robot %6u] idle %s: %llu px in %u frames, %u ms\n", t, a[1].c_str(),
                    static_cast<unsigned long long>(redraw.px()), redraw.frames(), ms);
        return going;
    }
    if (cmd == "mem") {  // the watch's heaps right now, in the log
        if (!hooks_.memJson) return fail("no memory model in this build");
        std::printf("[robot %6u] mem %s\n", t, hooks_.memJson().c_str());
        return true;
    }
    if (cmd == "log") {
        std::string msg;
        for (size_t i = 1; i < a.size(); ++i) msg += (i > 1 ? " " : "") + unquote(a[i]);
        std::printf("[robot %6u] %s\n", t, msg.c_str());
        return true;
    }
    if (cmd == "quit") {
        quit_ = true;
        return true;
    }
    return fail("unknown command '" + cmd + "'");
}

}  // namespace Sim
