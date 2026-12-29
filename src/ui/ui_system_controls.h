#pragma once

#include <lvgl.h>
#include "utils/font.h"
#include "utils/string_utils.h"

namespace UI::SystemControls {

constexpr uint32_t panelColor = 0x151b29;
constexpr uint32_t buttonColor = 0x273144;
constexpr uint32_t accent = 0x3064d8;
constexpr uint32_t muted = 0xb8c6df;
constexpr uint32_t white = 0xf6f9ff;

inline P::String durationText(int seconds) {
    P::String text;
    const bool minutes = seconds % 60 == 0;
    StringUtils::appendInt(text, minutes ? seconds / 60 : seconds);
    text += minutes ? " мин" : " с";
    return text;
}

inline lv_obj_t* surface(lv_obj_t* parent, int w, int h, uint32_t color, int radius = 14) {
    auto* obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    return obj;
}

inline lv_obj_t* label(lv_obj_t* parent, const char* text, const lv_font_t* font, uint32_t color) {
    auto* obj = lv_label_create(parent);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_label_set_text(obj, text);
    return obj;
}

inline lv_obj_t* caption(lv_obj_t* parent, const char* text, int size, uint32_t color = white, bool bold = false) {
    return label(parent, text, Font::get(size, bold), color);
}

inline lv_obj_t* icon(lv_obj_t* parent, const char* name, int pixels, uint32_t color = white) {
    const auto code = Font::iconCode(name);
    if (!code)
        return caption(parent, "", 16, color);
    P::String glyph;
    StringUtils::appendUtf8(glyph, code);
    return label(parent, glyph.c_str(), Font::iconFace(pixels), color);
}

} // namespace UI::SystemControls
