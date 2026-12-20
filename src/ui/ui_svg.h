#pragma once

#include <lvgl.h>
#include <string_view>

namespace UI::Svg {
lv_obj_t* document(lv_obj_t* parent, std::string_view xml, int width, int height);
// The caller keeps its ordinary HTML fallback if the drawing cannot be rendered.
lv_obj_t* create(lv_obj_t* parent, std::string_view attributes, std::string_view source);
}
