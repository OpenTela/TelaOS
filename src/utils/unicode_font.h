#pragma once

#ifndef LVGL_MOCK_ENABLED
#include "lvgl.h"

namespace UI::UnicodeFont {
// Reserved bit of the substitution adapter's code point, never a Unicode scalar.
constexpr uint32_t bitmapFlag = 0x80000000u;
bool describe(const lv_font_t* face, uint32_t cp, lv_font_glyph_dsc_t* out);
const void* bitmap(const lv_font_glyph_dsc_t& glyph, lv_draw_buf_t* scratch);
}
#endif
