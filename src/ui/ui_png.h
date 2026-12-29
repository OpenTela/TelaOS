#pragma once

#include <cstdint>
#include <string_view>
#include "lvgl.h"

namespace UI {
#ifndef LVGL_MOCK_ENABLED
lv_draw_buf_t* decodeLargeRgba(const lv_image_dsc_t& image);
#endif
inline bool validPng(std::string_view bytes, uint32_t side, uint32_t pixels) {
    const auto* p = reinterpret_cast<const uint8_t*>(bytes.data());
    const bool valid = bytes.size() >= 33 && !bytes.compare(0, 8, "\x89PNG\r\n\x1a\n");
    if (!valid)
        return false;
    const auto dimension = [p](size_t i) {
        return (uint32_t(p[i]) << 24) | (p[i + 1] << 16) | (p[i + 2] << 8) | p[i + 3];
    };
    const auto w = dimension(16), h = dimension(20);
    return w && h && w <= side && h <= side && w * h <= pixels;
}
}
