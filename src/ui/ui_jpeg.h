#pragma once
#include <lvgl.h>
#include <string_view>

namespace UI::Jpeg {
bool enabled();
lv_obj_t* create(lv_obj_t* parent, std::string_view bytes, int32_t& width, int32_t& height);
}
