#pragma once

#include "lvgl.h"

namespace UI {

// Use the full row (or column), including the gaps, as adjacent hit targets.
// The dots themselves stay small and have no callbacks or per-dot allocations.
inline int indicatorIndex(lv_event_t* event, bool horizontal) {
    auto* input = lv_indev_active();
    if (!input || lv_indev_get_gesture_dir(input) != LV_DIR_NONE)
        return -1;
    auto* bar = static_cast<lv_obj_t*>(lv_event_get_current_target(event));
    lv_point_t point{};
    lv_area_t area{};
    lv_indev_get_point(input, &point);
    lv_obj_get_coords(bar, &area);
    const int offset = horizontal ? point.x - area.x1 : point.y - area.y1;
    const int extent = horizontal ? area.x2 - area.x1 + 1 : area.y2 - area.y1 + 1;
    const int count = lv_obj_get_child_count(bar);
    if (extent <= 0 || count == 0)
        return -1;
    if (offset <= 0)
        return 0;
    return offset >= extent ? count - 1 : offset * count / extent;
}

} // namespace UI
