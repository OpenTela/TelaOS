#include "sim_bounds.h"

#include <algorithm>
#include <cstring>
#include <ostream>
#include <vector>

// The diagnostic must omit one subtree from a redraw without triggering
// LVGL's normal hide/reflow/focus behaviour. See measure() below.
#include "src/core/lv_obj_private.h"
#include "src/core/lv_obj_draw_private.h"

namespace Sim {
namespace {

lv_area_t screenBox(lv_obj_t* obj) {
    lv_area_t box;
    lv_obj_get_coords(obj, &box);
    lv_obj_get_transformed_area(obj, &box, LV_OBJ_POINT_TRANSFORM_FLAG_RECURSIVE);
    // The vendored LVGL transforms the two exclusive end coordinates.
    --box.x2;
    --box.y2;
    return box;
}

int radius(lv_obj_t* obj, const lv_area_t& rect) {
    const int limit = std::min(lv_area_get_width(&rect), lv_area_get_height(&rect)) / 2;
    return std::min<int>(limit, lv_obj_get_style_radius(obj, LV_PART_MAIN));
}

// Plain boxes only need probing near an ancestor's edge.
bool nearEdge(lv_obj_t* obj, const lv_area_t& box) {
    for (auto* parent = lv_obj_get_parent(obj); parent; parent = lv_obj_get_parent(parent)) {
        const auto p = screenBox(parent);
        const int dx = std::min(box.x1 - p.x1, p.x2 - box.x2);
        const int dy = std::min(box.y1 - p.y1, p.y2 - box.y2);
        if (dx < 0 || dy < 0 || std::max(dx, dy) < radius(parent, p))
            return true;
    }
    return false;
}

// Compare the panel with and without this subtree at the same virtual time.
// A span of changed pixels per scanline suffices to check a convex parent
// (including its rounded corners). Transparent PNG padding contributes nothing.
void measure(std::ostream& out, lv_obj_t* obj, Panel& panel, const lv_area_t& box) {
    const int bytes = panel.colorBits() / 8;
    const int pitch = panel.pitch();
    // Use identical redraw regions for both passes. Comparing a partial
    // refresh to a full frame can include unrelated antialiasing differences.
    const auto before = panel.probeRedraw(box);
    const auto pixels = [&] {
        struct Restore {
            lv_obj_t* object;
            lv_obj_flag_t saved;
            ~Restore() { object->flags = saved; }
        } restore{obj, obj->flags};
        obj->flags = static_cast<lv_obj_flag_t>(obj->flags | LV_OBJ_FLAG_HIDDEN);
        return panel.probeRedraw(box);
    }();

    const int rgbBytes = std::min(bytes, 3);  // ignore X of XRGB8888
    std::vector<int> spans;
    for (int y = box.y1; y <= box.y2; ++y) {
        int left = box.x2 + 1;
        int right = box.x1 - 1;
        for (int x = box.x1; x <= box.x2; ++x) {
            const auto offset = y * pitch + x * bytes;
            const auto* original = before.data() + offset;
            if (std::memcmp(pixels.data() + offset, original, rgbBytes)) {
                left = std::min(left, x);
                right = x;
            }
        }
        if (right >= left)
            spans.insert(spans.end(), {y, left, right + 1});
    }
    out << ", \"ink\": [";
    for (size_t i = 0; i < spans.size(); ++i)
        out << (i ? "," : "") << spans[i];
    out << "]";
}

}  // namespace

void dumpBounds(std::ostream& out, lv_obj_t* obj, Panel& panel) {
    const auto rect = screenBox(obj);
    const bool empty = lv_area_get_width(&rect) <= 0 || lv_area_get_height(&rect) <= 0;
    if (empty)
        return;

    const bool bg = lv_obj_get_style_bg_opa(obj, 0) >= LV_OPA_MIN;
    const bool image = lv_obj_get_style_bg_image_src(obj, 0) && lv_obj_get_style_bg_image_opa(obj, 0) >= LV_OPA_MIN;
    const int border = lv_obj_get_style_border_opa(obj, 0) >= LV_OPA_MIN ? lv_obj_get_style_border_width(obj, 0) : 0;
    const bool detached = lv_obj_has_flag(obj, LV_OBJ_FLAG_FLOATING) || lv_obj_has_flag(obj, LV_OBJ_FLAG_IGNORE_LAYOUT);
    const auto dir = lv_obj_get_scroll_dir(obj);
    const auto r = radius(obj, rect);
    out << ", \"bounds\": {\"box\": [" << rect.x1 << "," << rect.y1 << "," << rect.x2 + 1 << "," << rect.y2 + 1 << "]";
    if (bg)
        out << ", \"fill\": true";
    if (image)
        out << ", \"background_image\": true";
    if (border)
        out << ", \"border\": " << border;
    if (detached)
        out << ", \"detached\": true";
    if (r > 0)
        out << ", \"radius\": " << r;
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_OVERFLOW_VISIBLE))
        out << ", \"clip_pad\": " << lv_obj_get_ext_draw_size(obj);
    if (dir & LV_DIR_HOR)
        out << ", \"scroll_x\": true";
    if (dir & LV_DIR_VER)
        out << ", \"scroll_y\": true";

    // Text, images and form controls may collide even inside a large parent.
    const bool content = image || !lv_obj_check_type(obj, &lv_obj_class);
    lv_area_t box = rect;
    box.x1 = std::max<int>(0, box.x1);
    box.y1 = std::max<int>(0, box.y1);
    box.x2 = std::min<int>(panel.width() - 1, box.x2);
    box.y2 = std::min<int>(panel.height() - 1, box.y2);
    const bool onScreen = box.x1 <= box.x2 && box.y1 <= box.y2;
    const bool candidate = content || ((bg || border) && nearEdge(obj, rect));
    if (onScreen && candidate)
        measure(out, obj, panel, box);
    out << "}";
}

}  // namespace Sim
