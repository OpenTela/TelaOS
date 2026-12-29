/**
 * css_text.cpp — see css_text.h
 *
 * line-height becomes the space LVGL adds between lines (text_line_space): the line height asked
 * for minus the font's own. LVGL labels wrap at their width, so one line (white-space: nowrap) is
 * a label as wide as its text, or one line high when its width is set: cut there (LONG_CLIP), or
 * with dots (text-overflow: ellipsis, LONG_DOT).
 */
#include "ui/css_text.h"
#include "core/core.h"
#include "ui/css_values.h"
#include "utils/font.h"

#include <algorithm>
#include <cmath>

namespace UI {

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

// text-decoration: underline, line-through, both, none; a color or a style in it is not drawn
bool decorValue(std::string_view v, lv_text_decor_t& d) {
    const P::Array<std::string_view> parts = cssParts(v);
    if (parts.empty()) return false;
    int out = LV_TEXT_DECOR_NONE;
    bool line = false;
    for (std::string_view p : parts) {
        CssColor c;
        if (equalsNoCase(p, "none")) {
            line = true;
        } else if (equalsNoCase(p, "underline")) {
            out |= LV_TEXT_DECOR_UNDERLINE;
            line = true;
        } else if (equalsNoCase(p, "line-through")) {
            out |= LV_TEXT_DECOR_STRIKETHROUGH;
            line = true;
        } else if (equalsNoCase(p, "overline") || equalsNoCase(p, "solid") || equalsNoCase(p, "double") ||
                   equalsNoCase(p, "dotted") || equalsNoCase(p, "dashed") || equalsNoCase(p, "wavy") ||
                   cssColor(p, c)) {
            // LVGL has no overline, styles or colors of the line: the line itself still counts
        } else {
            return false;
        }
    }
    if (!line) return false;
    d = static_cast<lv_text_decor_t>(out);
    return true;
}

// A number inherits as a multiplier, a length or percentage as a pixel height.
// Keep this distinction when a child changes fonts. A negative value encodes
// a multiplier in thousandths, zero means normal and positive values are 1/64 px.
#ifndef LVGL_MOCK_ENABLED
lv_style_prop_t systemSizeProp() {
    static const auto prop = lv_style_register_prop(LV_STYLE_PROP_FLAG_INHERITABLE | LV_STYLE_PROP_FLAG_LAYOUT_UPDATE);
    return prop;
}

lv_style_prop_t lineHeightProp() {
    static const auto prop = lv_style_register_prop(LV_STYLE_PROP_FLAG_INHERITABLE | LV_STYLE_PROP_FLAG_LAYOUT_UPDATE);
    return prop;
}
#endif

int32_t lineUnits(int32_t rule, int32_t size) {
    const int64_t units = rule < 0 ? (int64_t(size) * -rule * kLineUnits + 500) / 1000 : rule;
    return std::clamp<int64_t>(units, kLineUnits, INT16_MAX * kLineUnits);
}

int32_t leadingFor(int32_t rule, int32_t fontPx, const lv_font_t* font) {
    if (!rule)
        return 0;
    const int32_t height = (lineUnits(rule, fontPx) + kLineUnits / 2) / kLineUnits;
    // Keep a positive line advance in LVGL, including for a CSS height of zero.
    return std::clamp<int32_t>(height, 1, INT16_MAX) - lv_font_get_line_height(font);
}

}  // namespace

bool cssLineHeight(std::string_view v, float fontPx, int32_t& rule) {
    v = trimmed(v);
    if (equalsNoCase(v, "normal")) {
        rule = 0;
        return true;
    }
    size_t i = 0;
    float n = 0;
    if (cssNumber(v, i, n) && i == v.size()) {
        if (n < 0) return false;
        rule = -std::max<int32_t>(1, std::lround(std::min(n, 1000.0f) * 1000));
        return true;
    }
    if (cssPercent(v, n))
        n = n * fontPx / 100;
    else if (!cssLengthPx(v, fontPx, n))
        return false;
    if (n < 0 || !std::isfinite(n))
        return false;
    rule = std::lround(std::clamp(n, 1.f, float(INT16_MAX)) * kLineUnits);
    return true;
}

void setLineHeightRule(lv_obj_t* text, int32_t rule, lv_style_selector_t sel) {
#ifndef LVGL_MOCK_ENABLED
    const auto prop = lineHeightProp();
    if (prop == LV_STYLE_PROP_INV)
        return;
    lv_style_value_t v{};
    v.num = rule;
    lv_obj_set_local_style_prop(text, prop, v, sel);
#else
    (void)text;
    (void)rule;
    (void)sel;
#endif
}

// Keep the CSS size independently of the nearest bitmap face. Inherit
// the metrics with the family, including when a child changes only size.
void setSystemMetrics(lv_obj_t* text, bool familySpecified, bool systemMetrics, int requestedPx) {
#ifndef LVGL_MOCK_ENABLED
    const auto prop = systemSizeProp();
    if (prop == LV_STYLE_PROP_INV)
        return;
    const auto* parent = lv_obj_get_parent(text);
    const int inherited = parent ? lv_obj_get_style_prop(parent, 0, prop).num : 0;
    const bool use = familySpecified ? systemMetrics : inherited > 0;
    if (!use && !inherited)
        return;
    const int current = Font::sizeOf(lv_obj_get_style_text_font(text, 0));
    const bool sameSize = inherited && (inherited == current || Font::nearest(inherited) == current);
    const int size = requestedPx > 0 ? requestedPx : sameSize ? inherited : current;
    lv_style_value_t v{};
    v.num = use ? std::clamp(size, 1, 200) : 0;
    lv_obj_set_local_style_prop(text, prop, v, 0);
#else
    (void)text;
    (void)familySpecified;
    (void)systemMetrics;
    (void)requestedPx;
#endif
}

#ifndef LVGL_MOCK_ENABLED
void zoomTextMetrics(lv_obj_t* text, int percent) {
    // Negative line-height rules are multipliers of the new font size.
    for (auto property : {systemSizeProp(), lineHeightProp()}) {
        lv_style_value_t v{};
        if (property == LV_STYLE_PROP_INV)
            continue;
        const auto result = lv_obj_get_local_style_prop(text, property, &v, 0);
        if (result != LV_STYLE_RES_FOUND || v.num <= 0)
            continue;
        v.num = (v.num * percent + 50) / 100;
        lv_obj_set_local_style_prop(text, property, v, 0);
    }
}

// A child can have a different size from its parent without CSS (e.g.
// an HTML heading). Only use the declared size if the face matches.
static int systemSize(lv_obj_t* text, int size) {
    const auto metrics = systemSizeProp();
    const int requested = metrics == LV_STYLE_PROP_INV ? 0 : lv_obj_get_style_prop(text, 0, metrics).num;
    if (!requested)
        return 0;
    return requested == size || Font::nearest(requested) == size ? requested : size;
}
#endif

int32_t lineRemainder(lv_obj_t* text) {
#ifndef LVGL_MOCK_ENABLED
    const auto prop = lineHeightProp();
    if (prop == LV_STYLE_PROP_INV)
        return 0;
    const int32_t rule = lv_obj_get_style_prop(text, LV_PART_MAIN, prop).num;
    if (!rule)
        return 0;
    const int size = Font::sizeOf(lv_obj_get_style_text_font(text, LV_PART_MAIN));
    const int px = systemSize(text, size);
    const int units = lineUnits(rule, px ? px : size);
    return (units + kLineUnits / 2) % kLineUnits - kLineUnits / 2;
#else
    (void)text;
    return 0;
#endif
}

LineSpacing cssLineSpacing(lv_obj_t* text, float headingEm) {
#ifndef LVGL_MOCK_ENABLED
    const auto prop = lineHeightProp();
    if (prop == LV_STYLE_PROP_INV)
        return {};
    const int32_t rule = lv_obj_get_style_prop(text, LV_PART_MAIN, prop).num;
    const lv_font_t* font = lv_obj_get_style_text_font(text, LV_PART_MAIN);
    const int size = Font::sizeOf(font);
    const int px = systemSize(text, size);
    if (px) {
        // Segoe UI hhea units per em, ascent and descent rounded separately.
        const int ascent = (2210 * px + 1024) / 2048;
        const int normal = ascent + (514 * px + 1024) / 2048;
        const int height = rule ? (lineUnits(rule, px) + kLineUnits / 2) / kLineUnits : normal;
        const int baseline = ascent + (height - normal) / 2;
        return {height - lv_font_get_line_height(font), baseline - (lv_font_get_line_height(font) - font->base_line)};
    }
    // A heading's fractional em survives the choice of a bitmap face.
    // Use Verdana's hhea metrics for its DejaVu Sans substitute.
    const bool useHeadingMetrics = !rule && headingEm > 0 && g_core.app().isHtmlDocument() &&
        Font::familyOf(font) == FontFamily::DejaVu;
    if (useHeadingMetrics) {
        const int ascent = static_cast<int>(2059 * headingEm / 2048 + .5f);
        const int descent = static_cast<int>(430 * headingEm / 2048 + .5f);
        const int h = lv_font_get_line_height(font);
        return {ascent + descent - h, ascent - (h - font->base_line)};
    }
    int leading = leadingFor(rule, size, font);
#if LV_USE_SPAN
    // LVGL measures spans with their own fonts. An explicit CSS length
    // still describes the entire line, even with a larger inline face.
    const bool fixed = rule > 0 && g_core.app().isHtmlDocument();
    const bool spans = fixed && lv_obj_check_type(text, &lv_spangroup_class);
    // Mixed runs may have different maxima on different lines. A
    // correction for the tallest one must not squeeze all the others.
    if (spans && lv_spangroup_get_span_count(text) == 1) {
        const int tallest = lv_spangroup_get_max_line_height(text);
        if (tallest > lv_font_get_line_height(font))
            leading -= tallest - lv_font_get_line_height(font);
    }
#endif
    // Keep the 12px compact face in a normal HTML line box.
    if (!rule && size == 12 && g_core.app().isHtmlDocument())
        leading = std::max(0, 15 - lv_font_get_line_height(font));
    return {leading, leading / 2};
#else
    (void)headingEm;
    (void)text;
    return {};
#endif
}

void applyCssText(lv_obj_t* o, const P::Array<CssDecl>& decls, float em, uint16_t state) {
    if (!o) return;
    const lv_style_selector_t sel = LV_PART_MAIN | state;
    bool nowrap = false, ellipsis = false, width = false;
    for (const CssDecl& d : decls) {
        const std::string_view name = d.name, value = d.value;
        if (name == "text-decoration" || name == "text-decoration-line") {
            lv_text_decor_t decor = LV_TEXT_DECOR_NONE;
            if (decorValue(value, decor)) lv_obj_set_style_text_decor(o, decor, sel);
        } else if (name == "letter-spacing") {
            const std::string_view v = trimmed(value);
            int32_t px = 0;
            if (equalsNoCase(v, "normal")) lv_obj_set_style_text_letter_space(o, 0, sel);
            else if (cssLength(v, em, px)) lv_obj_set_style_text_letter_space(o, px, sel);
        } else if (name == "line-height") {
            int32_t rule = 0;
            if (cssLineHeight(value, em, rule)) {
                // LVGL adds this much between lines; normal is the font's own line
                const int32_t px = static_cast<int32_t>(em);
                lv_obj_set_style_text_line_space(o, leadingFor(rule, px, lv_obj_get_style_text_font(o, LV_PART_MAIN)), sel);
                setLineHeightRule(o, rule, sel);
            }
        } else if (name == "white-space") {
            nowrap = equalsNoCase(trimmed(value), "nowrap");
        } else if (name == "text-overflow") {
            ellipsis = equalsNoCase(trimmed(value), "ellipsis");
        } else if (name == "width" || name == "w") {
            width = true;
        }
    }
    if (state != 0 || !nowrap || !lv_obj_check_type(o, &lv_label_class)) return;
    if (!width && !ellipsis) {  // as wide as its text; the parent cuts what does not fit
        lv_obj_set_width(o, LV_SIZE_CONTENT);
        return;
    }
    lv_label_set_long_mode(o, ellipsis ? LV_LABEL_LONG_DOT : LV_LABEL_LONG_CLIP);
    lv_obj_set_height(o, lv_font_get_line_height(lv_obj_get_style_text_font(o, LV_PART_MAIN)));
}

void applyCssPlaceholder(lv_obj_t* o, const P::Array<CssDecl>& decls, float em) {
    if (!o) return;
    const lv_style_selector_t sel = LV_PART_TEXTAREA_PLACEHOLDER;
    int alpha = LV_OPA_COVER, opacity = LV_OPA_COVER;
    bool fade = false;
    for (const CssDecl& d : decls) {
        const std::string_view name = d.name, value = d.value;
        if (name == "color") {
            CssColor c;
            if (cssColor(value, c)) {
                lv_obj_set_style_text_color(o, lv_color_hex(c.rgb), sel);
                alpha = c.alpha;
                fade = true;
            }
        } else if (name == "opacity") {
            float v = 0;
            size_t i = 0;
            const std::string_view t = trimmed(value);
            if (cssPercent(t, v)) v /= 100;
            else if (!cssNumber(t, i, v) || i != t.size()) continue;
            opacity = static_cast<int>(std::lround(std::min(std::max(v, 0.0f), 1.0f) * LV_OPA_COVER));
            fade = true;
        } else if (name == "letter-spacing") {
            const std::string_view v = trimmed(value);
            int32_t px = 0;
            if (equalsNoCase(v, "normal")) lv_obj_set_style_text_letter_space(o, 0, sel);
            else if (cssLength(v, em, px)) lv_obj_set_style_text_letter_space(o, px, sel);
        } else if (name == "text-decoration" || name == "text-decoration-line") {
            lv_text_decor_t decor = LV_TEXT_DECOR_NONE;
            if (decorValue(value, decor)) lv_obj_set_style_text_decor(o, decor, sel);
        }
    }
    // a hint has no box of its own: its opacity is its text's, with the color's alpha
    if (fade) lv_obj_set_style_text_opa(o, static_cast<lv_opa_t>(alpha * opacity / LV_OPA_COVER), sel);
}

}  // namespace UI
