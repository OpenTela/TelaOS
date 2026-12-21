#pragma once

#include <lvgl.h>
#include <string_view>

namespace UI::Svg {
constexpr size_t maxDocumentBytes = 96 * 1024;
lv_obj_t* document(lv_obj_t* parent, std::string_view xml, int width, int height);
// The caller keeps its ordinary HTML fallback if the drawing cannot be rendered.
lv_obj_t* create(lv_obj_t* parent, std::string_view attributes, std::string_view source);
}
