#pragma once
#include <lvgl.h>
#include <string_view>

namespace UI::Jpeg {
lv_obj_t* create(lv_obj_t* parent, std::string_view bytes);
}
