#pragma once

#include <lvgl.h>
#include <string_view>

namespace UI::Svg {
// The caller keeps its ordinary HTML fallback if the drawing cannot be rendered.
lv_obj_t* create(lv_obj_t* parent, std::string_view attributes, std::string_view source);
}
