#include "ui/ui_shade.h"
#include "ui/ui_system_controls.h"
#include "ui/ui_settings.h"
#include "hal/device.h"
#include "hal/display_hal.h"
#include "ble/ble_bridge.h"
#include "core/app_manager.h"
#include <algorithm>
#include <iterator>
#include "core/power.h"
#include "utils/log_config.h"
#include "utils/font.h"
#include <Arduino.h>
#include <string>

namespace {
using namespace UI::SystemControls;
constexpr int minimumPercent = 5;

int asPercent(int level) {
    return std::clamp((level * 100 + 127) / 255, minimumPercent, 100);
}

uint8_t asLevel(int percent) {
    return (percent * 255 + 50) / 100;
}

void showPercent(lv_obj_t* label, int percent) {
    P::String text;
    UI::StringUtils::appendInt(text, percent);
    text += "%";
    lv_label_set_text(label, text.c_str());
}

void swipeUp(lv_event_t*) {
    auto* pointer = lv_indev_active();
    const bool closing = pointer && lv_indev_get_gesture_dir(pointer) == LV_DIR_TOP;
    if (!closing)
        return;
#ifndef LVGL_MOCK_ENABLED
    lv_indev_wait_release(pointer);
#endif
    Shade::instance().close();
}

void onClose(lv_event_t*) {
    Shade::instance().close();
}
} // namespace

Shade& Shade::instance() {
    static Shade shade;
    return shade;
}

void Shade::init() {
    if (m_initialized)
        return;
    m_blocker = surface(lv_layer_top(), lv_pct(100), lv_pct(100), 0, 0);
    lv_obj_set_style_opa(m_blocker, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(m_blocker, onBlockerClick, LV_EVENT_CLICKED, this);
    lv_obj_add_flag(m_blocker, LV_OBJ_FLAG_HIDDEN);
    m_inactTimer = lv_timer_create(onInactivityTimer, 1000, this);
    m_initialized = true;
}

void Shade::applyConfig() {
    auto& cfg = App::Manager::instance().systemConfig;
    m_autoOff = cfg.getBool("power.auto_sleep");
    m_gradualDim = cfg.getBool("power.gradual_dim");
    Device::inst().setBacklightFloor(cfg.getInt("display.pwm_min"));
    const auto level = cfg.getInt("display.brightness");
    m_userBrightness = std::clamp(level, int(asLevel(minimumPercent)), 255);
    m_nudgeTimeout = cfg.getInt("power.nudge_timeout");
    m_dimTimeout = cfg.getInt("power.dim_timeout");
    m_sleepTimeout = cfg.getInt("power.sleep_timeout");
    Power::setLightSleep(cfg.getBool("power.light_sleep"));

    // asleep, the backlight stays off: waking sets it
    if (!display_is_asleep())
        display_set_brightness(m_userBrightness);

    BLEBridge::setPairing(cfg.getBool("bluetooth.pairing"));
    const bool startBluetooth = cfg.getBool("bluetooth.enabled") && !BLEBridge::isInitialized();
    if (startBluetooth)
        BLEBridge::init();
}

void Shade::open() {
    if (m_open)
        return;
    restoreBrightness();
    UI::Settings::instance().reset();
    m_open = true;
    if (!m_scrim)
        createUI();
    else
        show(Page::Controls);
    animate();
}

void Shade::close() {
    if (!m_open)
        return;
    UI::Settings::instance().endCalibration();
    saveBrightness();
#ifndef LVGL_MOCK_ENABLED
    // Dismissing from a hardware keyboard need not generate a touch event.
    lv_display_trigger_activity(lv_display_get_default());
#endif
    m_open = false;
    animate();
}

// The font renderer scales logical sizes. Scale the geometry once to match.
struct Shade::Layout {
#ifdef TELA_DESKTOP_FONTS
    const int scale = UI::desktopFontScale();
#else
    static constexpr int scale = 100;
#endif
    int px(int units) const { return (units * scale + 50) / 100; }

    const int width = display_get_width();
    const bool small = width < px(440) || display_get_height() < px(340);
    const bool adjustable = Device::inst().canDimBacklight();
    const int gap = px(small ? 8 : 14);
    const int margin = px(small ? 10 : 20);
    const int content = std::min(width - 2 * margin, px(560));
    const int left = (width - content) / 2;
    const int header = px(small ? 44 : 66);
    const int diameter = px(small ? 30 : 38);
    const int radius = px(small ? 14 : 20);
    const int tileWidth = (content - gap) / 2;
    const int tileHeight = px(small ? 80 : 86);
    const int sliderTop = header + tileHeight + gap;
    const int sliderHeight = px(small ? 62 : 82);
    const int bodyEnd = sliderTop + (adjustable ? sliderHeight : 0);
    const int height = bodyEnd + px(small ? 20 : 32);
};

void Shade::createUI() {
    m_scrim = surface(lv_layer_top(), lv_pct(100), lv_pct(100), 0x040810, 0);
    lv_obj_add_event_cb(m_scrim, onClose, LV_EVENT_CLICKED, nullptr);
    lv_obj_add_event_cb(m_scrim, swipeUp, LV_EVENT_GESTURE, nullptr);
    lv_obj_remove_flag(m_scrim, LV_OBJ_FLAG_GESTURE_BUBBLE);
    m_panel = surface(m_scrim, lv_pct(100), 0, panelColor, 0);
    lv_obj_add_flag(m_panel, LV_OBJ_FLAG_GESTURE_BUBBLE);
    show(Page::Controls);
    lv_obj_set_y(m_panel, -m_height);
}

void Shade::relayout() {
    if (!m_open)
        return;
    show(m_page);
#ifndef LVGL_MOCK_ENABLED
    lv_anim_delete(m_panel, nullptr);
#endif
    lv_obj_set_y(m_panel, 0);
    lv_obj_set_style_bg_opa(m_scrim, 160, 0);
}

void Shade::back() {
    if (!m_open)
        return;
    auto& settings = UI::Settings::instance();
    if (m_page == Page::Settings) {
        if (!settings.back())
            show(Page::Controls);
    } else if (m_page == Page::SleepDelay) {
        show(settings.onDisplayPage() ? Page::Settings : Page::Controls);
    } else {
        close();
    }
}

void Shade::show(Page page) {
    m_page = page;
    lv_obj_clean(m_panel);
    m_sleep = {};
    m_bluetooth = {};
    m_percentage = nullptr;
    if (page == Page::Settings) {
        m_height = display_get_height();
        lv_obj_set_height(m_panel, m_height);
        UI::Settings::instance().render(m_panel);
        return;
    }
    if (page == Page::Controls)
        UI::Settings::instance().reset();
    const Layout layout;
    m_height = layout.height;
    lv_obj_set_height(m_panel, m_height);
    if (page == Page::SleepDelay)
        buildSleepChoices(layout);
    else
        buildControls(layout);

    const int width = layout.px(layout.small ? 36 : 52);
    auto* handle = surface(m_panel, width, layout.px(4), 0x6a7891, layout.px(2));
    lv_obj_align(handle, LV_ALIGN_BOTTOM_MID, 0, -layout.px(layout.small ? 8 : 13));
    lv_obj_remove_flag(handle, LV_OBJ_FLAG_CLICKABLE);
}

void Shade::buildControls(const Layout& layout) {
    auto* title = caption(m_panel, "Настройки", layout.small ? 18 : 24, white, true);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, layout.left + layout.px(3), (layout.header - m_height) / 2);
    auto* close = surface(m_panel, layout.diameter, layout.diameter, buttonColor, LV_RADIUS_CIRCLE);
    lv_obj_set_pos(close, layout.left + layout.content - layout.diameter, (layout.header - layout.diameter) / 2);
    auto* cross = icon(close, "close", layout.px(layout.small ? 18 : 24));
    if (!UI::Font::iconCode("close"))
        lv_label_set_text(cross, "×");
    lv_obj_center(cross);
    lv_obj_add_event_cb(close, onClose, LV_EVENT_CLICKED, nullptr);

    auto* gear = surface(m_panel, layout.diameter, layout.diameter, buttonColor, LV_RADIUS_CIRCLE);
    const int gearLeft = layout.left + layout.content - 2 * layout.diameter - layout.gap;
    lv_obj_set_pos(gear, gearLeft, (layout.header - layout.diameter) / 2);
    auto* glyph = icon(gear, "settings", layout.px(layout.small ? 20 : 24));
    if (!UI::Font::iconCode("settings"))
        lv_label_set_text(glyph, "S");
    lv_obj_center(glyph);
    lv_obj_add_event_cb(gear, [](lv_event_t*) {
        instance().show(Page::Settings);
    }, LV_EVENT_CLICKED, nullptr);

    auto makeTile = [&](int x, const char* name, const char* symbol, lv_event_cb_t click) {
        Tile tile;
        tile.box = surface(m_panel, layout.tileWidth, layout.tileHeight, buttonColor, layout.radius);
        lv_obj_set_pos(tile.box, x, layout.header);
        lv_obj_add_event_cb(tile.box, click, LV_EVENT_CLICKED, nullptr);
        lv_obj_add_flag(tile.box, LV_OBJ_FLAG_GESTURE_BUBBLE);
        lv_obj_set_style_bg_color(tile.box, lv_color_hex(0x426799), LV_STATE_PRESSED);
        auto* glyph = icon(tile.box, symbol, layout.px(layout.small ? 24 : 32));
        auto* nameLabel = caption(tile.box, name, layout.small ? 14 : 18, white, true);
        tile.status = caption(tile.box, "", layout.small ? 12 : 14, muted);
        if (layout.small) {
            lv_obj_align(glyph, LV_ALIGN_TOP_MID, 0, layout.px(6));
            lv_obj_align(nameLabel, LV_ALIGN_TOP_MID, 0, layout.px(34));
            lv_obj_align(tile.status, LV_ALIGN_TOP_MID, 0, layout.px(54));
        } else {
            lv_obj_align(glyph, LV_ALIGN_LEFT_MID, layout.px(14), 0);
            lv_obj_align(nameLabel, LV_ALIGN_LEFT_MID, layout.px(56), -layout.px(11));
            lv_obj_align(tile.status, LV_ALIGN_LEFT_MID, layout.px(56), layout.px(13));
        }
        return tile;
    };
    m_bluetooth = makeTile(layout.left, "Bluetooth", "bluetooth", onBTClick);
    m_sleep = makeTile(layout.left + layout.tileWidth + layout.gap, "Автосон", "bedtime", onAutoOffClick);
    lv_obj_add_event_cb(m_sleep.box, onSleepOptions, LV_EVENT_LONG_PRESSED, nullptr);

    const int side = layout.px(layout.small ? 24 : 32);
    auto* options = surface(m_sleep.box, side, side, white, LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_opa(options, 38, 0);
    lv_obj_set_style_bg_opa(options, 85, LV_STATE_PRESSED);
    if (layout.small)
        lv_obj_align(options, LV_ALIGN_TOP_RIGHT, -layout.px(6), layout.px(6));
    else
        lv_obj_align(options, LV_ALIGN_RIGHT_MID, -layout.px(10), 0);
    lv_obj_set_ext_click_area(options, layout.px(6));
    auto* arrow = icon(options, "chevron_right", layout.px(layout.small ? 18 : 24));
    if (!UI::Font::iconCode("chevron_right"))
        lv_label_set_text(arrow, ">");
    lv_obj_center(arrow);
    lv_obj_add_event_cb(options, onSleepOptions, LV_EVENT_CLICKED, nullptr);
    updateBTButton();
    updateAutoOffButton();
    if (layout.adjustable)
        buildBrightness(layout, layout.sliderTop);
}

void Shade::buildDisplaySlider() {
    const Layout layout;
    if (layout.adjustable)
        buildBrightness(layout, display_get_height() - layout.sliderHeight - layout.margin);
}

void Shade::buildBrightness(const Layout& layout, int top) {
    auto* box = surface(m_panel, layout.content, layout.sliderHeight, buttonColor, layout.radius);
    lv_obj_set_pos(box, layout.left, top);
    lv_obj_add_flag(box, LV_OBJ_FLAG_GESTURE_BUBBLE);
    const int row = layout.px(layout.small ? 16 : 22) - layout.sliderHeight / 2;
    auto* sun = icon(box, "light_mode", layout.px(layout.small ? 18 : 24), 0xffd079);
    lv_obj_align(sun, LV_ALIGN_LEFT_MID, layout.px(layout.small ? 12 : 16), row);
    auto* name = caption(box, "Яркость", layout.small ? 14 : 16);
    lv_obj_align(name, LV_ALIGN_LEFT_MID, layout.px(layout.small ? 36 : 50), row);
    m_percentage = caption(box, "", layout.small ? 14 : 16, white, true);
    lv_obj_align(m_percentage, LV_ALIGN_RIGHT_MID, -layout.px(layout.small ? 12 : 18), row);
    const int percent = asPercent(m_userBrightness);
    showPercent(m_percentage, percent);
    auto* slider = lv_slider_create(box);
    lv_obj_remove_style_all(slider);
    lv_obj_set_size(slider, layout.content - layout.px(layout.small ? 42 : 56), layout.px(layout.small ? 8 : 10));
    lv_obj_align(slider, LV_ALIGN_BOTTOM_MID, 0, -layout.px(layout.small ? 15 : 21));
    lv_obj_set_ext_click_area(slider, layout.px(14));
    lv_slider_set_range(slider, minimumPercent, 100);
    lv_slider_set_value(slider, percent, LV_ANIM_OFF);
    for (auto part : {LV_PART_MAIN, LV_PART_INDICATOR, LV_PART_KNOB}) {
        lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, part);
        lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, part);
    }
    lv_obj_set_style_bg_color(slider, lv_color_hex(0x485671), LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, lv_color_hex(0x89b4ff), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider, layout.px(layout.small ? 6 : 8), LV_PART_KNOB);
    lv_obj_add_event_cb(slider, onBrightness, LV_EVENT_ALL, nullptr);
}

void Shade::buildSleepChoices(const Layout& layout) {
    auto* back = surface(m_panel, layout.diameter, layout.diameter, buttonColor, LV_RADIUS_CIRCLE);
    lv_obj_set_pos(back, layout.left, (layout.header - layout.diameter) / 2);
    auto* arrow = icon(back, "arrow_back", layout.px(layout.small ? 18 : 24));
    if (!UI::Font::iconCode("arrow_back"))
        lv_label_set_text(arrow, "<");
    lv_obj_center(arrow);
    lv_obj_add_event_cb(back, [](lv_event_t*) { instance().back(); }, LV_EVENT_CLICKED, nullptr);
    auto* title = caption(m_panel, "Время до сна", layout.small ? 18 : 24, white, true);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, layout.left + layout.diameter + layout.gap, (layout.header - m_height) / 2);

    // Keep two full rows of targets even on boards without a brightness slider.
    static constexpr int delays[] = {15, 30, 60, 120, 300, 600};
    const int columns = layout.small && layout.adjustable ? 2 : 3;
    const int rows = std::size(delays) / columns;
    const int width = (layout.content + layout.gap) / columns - layout.gap;
    const int available = layout.bodyEnd - layout.header;
    const int height = (available + layout.gap) / rows - layout.gap;
    int index = 0;
    for (const int seconds : delays) {
        const bool selected = seconds == m_sleepTimeout;
        const auto color = selected ? accent : buttonColor;
        auto* option = surface(m_panel, width, height, color, layout.radius);
        const int x = layout.left + (index % columns) * (width + layout.gap);
        const int y = layout.header + (index / columns) * (height + layout.gap);
        lv_obj_set_pos(option, x, y);
        lv_obj_set_style_bg_color(option, lv_color_hex(0x426799), LV_STATE_PRESSED);
        const auto label = durationText(seconds);
        const int font = layout.small ? 14 : 18;
        lv_obj_center(caption(option, label.c_str(), font, white, true));
        auto* value = reinterpret_cast<void*>(static_cast<intptr_t>(seconds));
        lv_obj_add_event_cb(option, onChooseDelay, LV_EVENT_CLICKED, value);
        ++index;
    }
}

void Shade::onSleepOptions(lv_event_t* e) {
#ifndef LVGL_MOCK_ENABLED
    auto* pointer = lv_indev_active();
    if (pointer && lv_event_get_code(e) == LV_EVENT_LONG_PRESSED)
        lv_indev_wait_release(pointer);
#endif
    instance().show(Page::SleepDelay);
}

void Shade::onChooseDelay(lv_event_t* e) {
    const auto seconds = reinterpret_cast<intptr_t>(lv_event_get_user_data(e));
    instance().chooseSleepDelay(static_cast<int>(seconds));
    instance().back();
}

void Shade::chooseSleepDelay(int seconds) {
    // Re-selecting a duration preserves custom warning times in config.yml.
    if (seconds == m_sleepTimeout) {
        if (!m_autoOff)
            setAutoOff(true);
        return;
    }
    m_autoOff = true;
    m_sleepTimeout = seconds;
    m_nudgeTimeout = seconds - std::min(30, seconds / 2);
    m_dimTimeout = seconds - std::min(15, seconds / 4);
    App::Manager::instance().systemConfig.setMany({
        {"power.auto_sleep", m_autoOff},
        {"power.nudge_timeout", m_nudgeTimeout},
        {"power.dim_timeout", m_dimTimeout},
        {"power.sleep_timeout", m_sleepTimeout}
    });
}

void Shade::Tile::update(bool enabled, const char* value) {
    if (!box)
        return;
    lv_obj_set_style_bg_color(box, lv_color_hex(enabled ? accent : buttonColor), 0);
    lv_obj_set_style_text_color(status, lv_color_hex(enabled ? 0xe7efff : muted), 0);
    lv_label_set_text(status, value);
}

void Shade::updateBTButton() {
    const bool on = BLEBridge::isInitialized();
    m_bluetooth.update(on, on ? "Включён" : "Выключен");
}

void Shade::updateAutoOffButton() {
    if (!m_autoOff) {
        m_sleep.update(false, "Выключен");
        return;
    }
    P::String value = "Через ";
    value += durationText(m_sleepTimeout);
    m_sleep.update(true, value.c_str());
}

void Shade::onBTClick(lv_event_t*) {
    if (BLEBridge::isInitialized())
        BLEBridge::deinit();
    else
        BLEBridge::init();
    instance().updateBTButton();
    App::Manager::instance().systemConfig.set("bluetooth.enabled", BLEBridge::isInitialized());
}

void Shade::setAutoOff(bool enabled) {
    m_autoOff = enabled;
    if (!enabled)
        restoreBrightness();
    updateAutoOffButton();
    App::Manager::instance().systemConfig.set("power.auto_sleep", enabled);
}

void Shade::onAutoOffClick(lv_event_t*) {
    auto& shade = instance();
    shade.setAutoOff(!shade.m_autoOff);
}

void Shade::previewBrightness(int percent) {
    const auto level = asLevel(percent);
    if (m_userBrightness == level)
        return;
    m_userBrightness = level;
    m_brightnessChanged = true;
    display_set_brightness(level);
    showPercent(m_percentage, percent);
}

void Shade::saveBrightness() {
    if (!m_brightnessChanged)
        return;
    App::Manager::instance().systemConfig.set("display.brightness", int(m_userBrightness));
    m_brightnessChanged = false;
}

// ============================================
// Pairing code
// ============================================

void Shade::wake() {
    lv_display_trigger_activity(nullptr);  // or the next inactivity tick would put it back to sleep
    restoreBrightness();
}

void Shade::showCode(uint32_t code) {
    wake();
    if (!m_code) {
        m_code = lv_obj_create(lv_layer_top());
        lv_obj_set_size(m_code, SCREEN_WIDTH, SCREEN_HEIGHT);
        lv_obj_set_pos(m_code, 0, 0);
        lv_obj_set_style_bg_color(m_code, lv_color_hex(BG_COLOR), 0);
        lv_obj_set_style_bg_opa(m_code, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(m_code, 0, 0);
        lv_obj_set_style_radius(m_code, 0, 0);
        lv_obj_remove_flag(m_code, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t* title = lv_label_create(m_code);
        lv_label_set_text(title, "Bluetooth: код");
        lv_obj_set_style_text_color(title, lv_color_white(), 0);
        lv_obj_set_style_text_font(title, &Ubuntu_16px, 0);
        lv_obj_align(title, LV_ALIGN_CENTER, 0, -SCREEN_HEIGHT / 6);

        m_codeDigits = lv_label_create(m_code);
        lv_obj_set_style_text_color(m_codeDigits, lv_color_white(), 0);
        lv_obj_set_style_text_font(m_codeDigits, SCREEN_WIDTH >= 400 ? &Ubuntu_72px : &Ubuntu_48px, 0);
        lv_obj_align(m_codeDigits, LV_ALIGN_CENTER, 0, 0);
    }
    std::string digits = std::to_string(code % 1000000 + 1000000).substr(1);  // six, leading zeros
    digits.insert(3, " ");
    lv_label_set_text(m_codeDigits, digits.c_str());
    lv_obj_align(m_codeDigits, LV_ALIGN_CENTER, 0, 0);
    lv_obj_remove_flag(m_code, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(m_code);
    LOG_I(Log::UI, "Pairing code shown");
}

void Shade::hideCode() {
    if (!m_code)
        return;
    lv_obj_add_flag(m_code, LV_OBJ_FLAG_HIDDEN);
    LOG_I(Log::UI, "Pairing code hidden");
}

void Shade::onBrightness(lv_event_t* e) {
    const auto code = lv_event_get_code(e);
    auto* slider = static_cast<lv_obj_t*>(lv_event_get_target(e));
    if (code == LV_EVENT_VALUE_CHANGED)
        instance().previewBrightness(lv_slider_get_value(slider));
    if (code == LV_EVENT_RELEASED)
        instance().saveBrightness();
}

void Shade::animate() {
    lv_obj_update_layout(m_panel);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, m_panel);
    lv_anim_set_values(&a, lv_obj_get_y(m_panel), m_open ? 0 : -m_height);
    lv_anim_set_time(&a, 200);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_exec_cb(&a, [](void* obj, int32_t y) {
        auto& sh = instance();
        lv_obj_set_y(static_cast<lv_obj_t*>(obj), y);
        const int opacity = 160 * (sh.m_height + y) / sh.m_height;
        lv_obj_set_style_bg_opa(sh.m_scrim, opacity, 0);
    });
    lv_anim_set_completed_cb(&a, [](lv_anim_t*) {
        auto& sh = instance();
        if (sh.m_open)
            return;
        auto* old = sh.m_scrim;
        sh.m_scrim = sh.m_panel = sh.m_percentage = nullptr;
        sh.m_sleep = {};
        sh.m_bluetooth = {};
        UI::Settings::instance().reset();
        lv_obj_delete_async(old);
    });
    lv_anim_start(&a);
}

void Shade::onBlockerClick(lv_event_t*) {
    instance().restoreBrightness();
}

void Shade::restoreBrightness() {
    if (m_inactState == Sleeping)
        display_wake(m_userBrightness);
    else if (m_inactState != Active)
        display_set_brightness(m_userBrightness);
    m_inactState = Active;
    lv_obj_add_flag(m_blocker, LV_OBJ_FLAG_HIDDEN);
}

void Shade::onInactivityTimer(lv_timer_t*) {
    auto& sh = instance();
    if (sh.m_open) {
        if (sh.m_page == Page::Settings)
            UI::Settings::instance().updateClock();
        return;
    }
    if (!sh.m_autoOff)
        return;
    const auto idle = lv_display_get_inactive_time(lv_display_get_default()) / 1000;
    InactState next = Active;
    const bool adjustable = sh.m_gradualDim && Device::inst().canDimBacklight();
    if (idle >= uint32_t(sh.m_sleepTimeout))
        next = Sleeping;
    else if (adjustable && idle >= uint32_t(sh.m_dimTimeout))
        next = Dimmed;
    else if (adjustable && idle >= uint32_t(sh.m_nudgeTimeout))
        next = Nudged;
    if (next == sh.m_inactState)
        return;
    if (next == Active) {
        sh.restoreBrightness();
        return;
    }
    if (next == Sleeping) {
        display_sleep();
    } else {
        const int percent = next == Dimmed ? 35 : 90;
        display_set_brightness(std::max(1, sh.m_userBrightness * percent / 100));
    }
    sh.m_inactState = next;
    lv_obj_move_foreground(sh.m_blocker);
    lv_obj_remove_flag(sh.m_blocker, LV_OBJ_FLAG_HIDDEN);
}
