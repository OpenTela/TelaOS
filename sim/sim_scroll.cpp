#include "sim_scroll.h"

#include "core/app_manager.h"
#include "ui/ui_shade.h"
#if __has_include("ui/ui_webview.h")
#include "ui/ui_webview.h"
#endif
#include "lvgl.h"

#include <algorithm>
#include <cmath>

namespace Sim {
namespace {

lv_obj_t* activeTabs(lv_obj_t* root) {
    if (lv_obj_has_flag(root, LV_OBJ_FLAG_HIDDEN))
        return nullptr;
    if (lv_obj_check_type(root, &lv_tabview_class))
        return root;
    const auto count = lv_obj_get_child_count(root);
    for (uint32_t i = 0; i < count; ++i) {
        if (auto* tabs = activeTabs(lv_obj_get_child(root, i)))
            return tabs;
    }
    return nullptr;
}

bool scrollContent(lv_obj_t* obj, bool horizontal, float amount) {
    if (!lv_obj_has_flag(obj, LV_OBJ_FLAG_SCROLLABLE))
        return false;
    const auto axis = horizontal ? LV_DIR_HOR : LV_DIR_VER;
    if (!(lv_obj_get_scroll_dir(obj) & axis))
        return false;
    const auto before = horizontal ? lv_obj_get_scroll_left(obj) : lv_obj_get_scroll_top(obj);
    const auto after = horizontal ? lv_obj_get_scroll_right(obj) : lv_obj_get_scroll_bottom(obj);
    if (before + after <= 0)
        return false;
    const int unit = std::max(16, lv_display_get_vertical_resolution(nullptr) / 10);
    const int pixels = static_cast<int>(std::lround(std::clamp(amount, -12.f, 12.f) * unit));
    if (pixels)
        lv_obj_scroll_by_bounded(obj, horizontal ? -pixels : 0, horizontal ? 0 : -pixels, LV_ANIM_OFF);
#if __has_include("ui/ui_webview.h")
    if (!horizontal && pixels)
        UI::WebView::wheelScrolled(obj, before);
#endif
    return true; // Reaching the end of a list must not turn a page behind it.
}

} // namespace

int ScrollController::step(const ScrollInput& input, float amount, const void* target, bool horizontal) {
    // One discrete notch turns one page. Treat a burst of fractional motion and
    // its inertial tail as one gesture, even if it arrives over many SDL polls.
    const bool reset = input.timestamp - last_ > 180 || target != target_ ||
                       horizontal != horizontal_ || amount * fraction_ < 0;
    if (reset) {
        fraction_ = 0;
        stepped_ = false;
    }
    last_ = input.timestamp;
    target_ = target;
    horizontal_ = horizontal;
    if (input.shortcut || (std::abs(amount) == 1 && !fraction_))
        return amount > 0 ? 1 : -1;
    fraction_ += amount;
    if (stepped_ || std::abs(fraction_) < 1)
        return 0;
    stepped_ = true;
    return amount > 0 ? 1 : -1;
}

void ScrollController::apply(const ScrollInput& input) {
    if (!lv_display_get_default() || Shade::instance().isOpen())
        return;
    const bool horizontal = std::abs(input.right) > std::abs(input.down);
    const float amount = horizontal ? input.right : input.down;
    if (!std::isfinite(amount) || !amount)
        return;
    lv_point_t point{input.x, input.y};
    for (auto* overlay : {lv_layer_sys(), lv_layer_top()}) {
        if (overlay && lv_indev_search_obj(overlay, &point))
            return;
    }
    auto* screen = lv_screen_active();
#ifdef TELA_PAGE_INPUT
    auto& manager = App::Manager::instance();
    if (manager.inLauncher()) {
        const int delta = step(input, amount, screen, horizontal);
        if (delta)
            manager.stepLauncherPage(delta);
        return;
    }
#endif
    auto* hit = lv_indev_search_obj(screen, &point);
    lv_obj_t* tabs = nullptr;
    for (auto* obj = hit; obj && obj != screen; obj = lv_obj_get_parent(obj)) {
        if (lv_obj_check_type(obj, &lv_tileview_class))
            break;
        auto* parent = lv_obj_get_parent(obj);
        if (parent && lv_obj_check_type(parent, &lv_tabview_class)) {
            tabs = parent;
            break;
        }
        if (!input.shortcut && scrollContent(obj, horizontal, amount))
            return;
    }
    if (input.shortcut && !tabs)
        tabs = activeTabs(screen);
    if (tabs) {
        const int delta = step(input, amount, tabs, horizontal);
        const int current = lv_tabview_get_tab_active(tabs);
        const int next = current + delta;
        const int count = lv_tabview_get_tab_count(tabs);
        if (delta && next >= 0 && next < count) {
            // LVGL 9.2 emits SCROLL_END synchronously for LV_ANIM_OFF, before
            // tab_cur is updated. Outside an indev callback it can re-enter
            // set_active indefinitely. Let the scroll finish on the next frames.
            lv_tabview_set_active(tabs, next, LV_ANIM_ON);
            lv_obj_send_event(tabs, LV_EVENT_VALUE_CHANGED, nullptr);
        }
        return;
    }
#ifdef TELA_PAGE_INPUT
    auto& app = g_core.app();
    const int index = app.currentGroup();
    if (index >= 0 && index < app.groupsCount()) {
        auto& group = app.group(index);
        const int delta = step(input, amount, group.tileview, horizontal);
        if (delta)
            group.selectPage(group.current_page_idx + delta);
    }
#endif
}

} // namespace Sim
