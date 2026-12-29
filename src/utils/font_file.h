#pragma once

#ifndef LVGL_MOCK_ENABLED
#include "lvgl.h"

namespace UI {
// Load a packed or plain lv_font_conv file from the system font directory.
lv_font_t* loadBinaryFont(const char* name);
}
#endif
