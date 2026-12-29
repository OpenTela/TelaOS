#pragma once
/**
 * css_text.h — the text of an element from CSS: text-decoration, letter-spacing, line-height,
 * white-space: nowrap and text-overflow: ellipsis. LVGL inherits these, so a block's settings
 * reach the text inside it. What maps to what: docs/CSS.md.
 */

#include "lvgl.h"
#include "ui/css_parser.h"

namespace UI {

// The text properties among an element's winning declarations (cascade order); em is its font size
// For a state (:active...) the decoration and the spacings go on that state; one line (nowrap,
// ellipsis) belongs to the element itself (state 0)
void applyCssText(lv_obj_t* o, const P::Array<CssDecl>& decls, float em, uint16_t state = 0);

// Extra pixels in an HTML line box, resolved against the actual font of this run.
struct LineSpacing {
    int32_t total = 0;
    int32_t above = 0;
};
LineSpacing cssLineSpacing(lv_obj_t* text, float headingEm = 0);
inline int32_t cssLeading(lv_obj_t* text) { return cssLineSpacing(text).total; }
void setSystemMetrics(lv_obj_t* text, bool familySpecified, bool systemMetrics, int requestedPx);
void zoomTextMetrics(lv_obj_t* text, int percent);
// Signed part lost when LVGL snaps one CSS line to a whole pixel.
constexpr int kLineUnits = 64;
int32_t lineRemainder(lv_obj_t* text);
// Inline runs have no object until they are split into words. Preserve the
// computed rule so the word can still resolve a multiplier against its font.
bool cssLineHeight(std::string_view value, float fontPx, int32_t& rule);
void setLineHeightRule(lv_obj_t* text, int32_t rule, lv_style_selector_t sel = LV_PART_MAIN);

// ::placeholder: color (with its alpha), opacity, letter-spacing and text-decoration of the hint a
// text field shows while it is empty (LV_PART_TEXTAREA_PLACEHOLDER)
void applyCssPlaceholder(lv_obj_t* o, const P::Array<CssDecl>& decls, float em);

}  // namespace UI
