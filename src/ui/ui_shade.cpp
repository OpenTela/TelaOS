/**
 * ui_shade.cpp — System shade implementation
 */

#include "ui/ui_shade.h"
#include "hal/display_hal.h"
#include "ble/ble_bridge.h"
#include "core/app_manager.h"
#include "core/power.h"
#include "utils/log_config.h"
#include "utils/font.h"
#include <Arduino.h>
#include <string>

static const char* TAG = "Shade";

static const int SHADE_H         = 180;
static const int ANIM_MS         = 250;
static const uint8_t MAX_BRIGHTNESS = 255;
static const uint8_t NUDGE_BRIGHTNESS = 230;
static const uint8_t DIM_BRIGHTNESS   = 90;

static const uint32_t BG_COLOR      = 0x1a1a2e;
static const uint32_t BT_ON_COLOR   = 0x1565C0;
static const uint32_t BT_OFF_COLOR  = 0x333333;
static const uint32_t AUTO_ON_COLOR = 0x2E7D32;
static const uint32_t AUTO_OFF_COLOR= 0x333333;
static const uint32_t SCRIM_COLOR   = 0x000000;

Shade& Shade::instance() {
    static Shade s;
    return s;
}

// ============================================
// Public API
// ============================================

void Shade::init() {
    if (m_initialized) return;
    createUI();
    m_inactTimer = lv_timer_create(onInactivityTimer, 1000, this);
    m_initialized = true;
    LOG_I(Log::UI, "Shade UI created");
}

void Shade::applyConfig() {
    auto& cfg = App::Manager::instance().systemConfig;
    m_autoOff        = cfg.getBool("power.auto_sleep");
    m_userBrightness = (uint8_t)cfg.getInt("display.brightness");
    m_nudgeTimeout   = cfg.getInt("power.nudge_timeout");
    m_dimTimeout     = cfg.getInt("power.dim_timeout");
    m_sleepTimeout   = cfg.getInt("power.sleep_timeout");
    Power::setLightSleep(cfg.getBool("power.light_sleep"));

    // asleep, the backlight stays off: waking sets it
    if (m_userBrightness > 0 && !display_is_asleep())
        display_set_brightness(m_userBrightness);

    BLEBridge::setPairing(cfg.getBool("bluetooth.pairing"));
    if (cfg.getBool("bluetooth.enabled") && !BLEBridge::isInitialized()) {
        BLEBridge::init();
        LOG_I(Log::BLE, "BLE enabled from config");
    }

    updateAutoOffButton();
    updateBTButton();
    LOG_I(Log::UI, "Shade config applied (auto_sleep=%d, brightness=%d, light_sleep=%d)", m_autoOff,
          m_userBrightness, cfg.getBool("power.light_sleep"));
}

void Shade::open() {
    if (m_open) return;
    m_open = true;
    restoreBrightness();

    lv_obj_remove_flag(m_scrim, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_opa(m_scrim, LV_OPA_TRANSP, 0);

    updateBTButton();
    updateAutoOffButton();

    lv_obj_remove_flag(m_panel, LV_OBJ_FLAG_HIDDEN);
    animY(m_panel, -SHADE_H, 0, ANIM_MS);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, m_scrim);
    lv_anim_set_values(&a, 0, 180);
    lv_anim_set_time(&a, ANIM_MS);
    lv_anim_set_exec_cb(&a, [](void* obj, int32_t v) {
        lv_obj_set_style_opa((lv_obj_t*)obj, v, 0);
    });
    lv_anim_start(&a);
    LOG_D(Log::UI, "Shade opened");
}

void Shade::close() {
    if (!m_open) return;
    m_open = false;

    animY(m_panel, 0, -SHADE_H, ANIM_MS);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, m_scrim);
    lv_anim_set_values(&a, 180, 0);
    lv_anim_set_time(&a, ANIM_MS);
    lv_anim_set_exec_cb(&a, [](void* obj, int32_t v) {
        lv_obj_set_style_opa((lv_obj_t*)obj, v, 0);
    });
    lv_anim_set_completed_cb(&a, [](lv_anim_t* a) {
        auto& sh = Shade::instance();
        lv_obj_add_flag(sh.m_scrim, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(sh.m_panel, LV_OBJ_FLAG_HIDDEN);
    });
    lv_anim_start(&a);
    LOG_D(Log::UI, "Shade closed");
}

void Shade::setAutoOff(bool enabled) {
    m_autoOff = enabled;
    if (!enabled) restoreBrightness();
    updateAutoOffButton();
    App::Manager::instance().systemConfig.set("power.auto_sleep", enabled);
    LOG_I(Log::UI, "Auto-off: %s", enabled ? "ON" : "OFF");
}

// ============================================
// UI Construction
// ============================================

static lv_obj_t* createToggleBtn(lv_obj_t* parent, const char* text,
                                  lv_event_cb_t cb, int x_ofs) {
    lv_obj_t* btn = lv_obj_create(parent);
    lv_obj_set_size(btn, 120, 90);
    lv_obj_align(btn, LV_ALIGN_TOP_MID, x_ofs, 50);
    lv_obj_set_style_radius(btn, 16, 0);
    lv_obj_set_style_border_width(btn, 0, 0);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
    lv_obj_set_style_text_font(lbl, Font::get(16), 0);
    lv_obj_center(lbl);

    return btn;
}

void Shade::createUI() {
    lv_obj_t* layer = lv_layer_top();

    m_blocker = lv_obj_create(layer);
    lv_obj_set_size(m_blocker, display_get_width(), display_get_height());
    lv_obj_set_pos(m_blocker, 0, 0);
    lv_obj_set_style_opa(m_blocker, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(m_blocker, 0, 0);
    lv_obj_set_style_pad_all(m_blocker, 0, 0);
    lv_obj_remove_flag(m_blocker, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(m_blocker, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(m_blocker, onBlockerClick, LV_EVENT_CLICKED, this);
    lv_obj_add_flag(m_blocker, LV_OBJ_FLAG_HIDDEN);

    m_scrim = lv_obj_create(layer);
    lv_obj_set_size(m_scrim, display_get_width(), display_get_height());
    lv_obj_set_pos(m_scrim, 0, 0);
    lv_obj_set_style_bg_color(m_scrim, lv_color_hex(SCRIM_COLOR), 0);
    lv_obj_set_style_bg_opa(m_scrim, LV_OPA_70, 0);
    lv_obj_set_style_border_width(m_scrim, 0, 0);
    lv_obj_set_style_radius(m_scrim, 0, 0);
    lv_obj_set_style_pad_all(m_scrim, 0, 0);
    lv_obj_remove_flag(m_scrim, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(m_scrim, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(m_scrim, onScrimClick, LV_EVENT_CLICKED, this);
    lv_obj_add_flag(m_scrim, LV_OBJ_FLAG_HIDDEN);

    m_panel = lv_obj_create(layer);
    lv_obj_set_size(m_panel, display_get_width(), SHADE_H);
    lv_obj_set_pos(m_panel, 0, -SHADE_H);
    lv_obj_set_style_bg_color(m_panel, lv_color_hex(BG_COLOR), 0);
    lv_obj_set_style_bg_opa(m_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(m_panel, 0, 0);
    lv_obj_set_style_radius(m_panel, 0, 0);
    lv_obj_set_style_pad_all(m_panel, 0, 0);
    lv_obj_remove_flag(m_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(m_panel, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t* handle = lv_obj_create(m_panel);
    lv_obj_set_size(handle, 40, 4);
    lv_obj_align(handle, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_style_bg_color(handle, lv_color_hex(0x555555), 0);
    lv_obj_set_style_bg_opa(handle, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(handle, 2, 0);
    lv_obj_set_style_border_width(handle, 0, 0);
    lv_obj_remove_flag(handle, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(handle, LV_OBJ_FLAG_CLICKABLE);

    m_btnBT = createToggleBtn(m_panel, "BT", onBTClick, -70);
    m_btnAutoOff = createToggleBtn(m_panel, "Auto\nOff", onAutoOffClick, 70);

    updateBTButton();
    updateAutoOffButton();
}

// ============================================
// Button state updates
// ============================================

void Shade::updateBTButton() {
    bool on = BLEBridge::isInitialized();
    lv_obj_set_style_bg_color(m_btnBT, lv_color_hex(on ? BT_ON_COLOR : BT_OFF_COLOR), 0);
    lv_obj_set_style_bg_opa(m_btnBT, LV_OPA_COVER, 0);
}

void Shade::updateAutoOffButton() {
    lv_obj_set_style_bg_color(m_btnAutoOff,
        lv_color_hex(m_autoOff ? AUTO_ON_COLOR : AUTO_OFF_COLOR), 0);
    lv_obj_set_style_bg_opa(m_btnAutoOff, LV_OPA_COVER, 0);
}

// ============================================
// Event handlers
// ============================================

void Shade::onScrimClick(lv_event_t* e) {
    lv_indev_t* indev = lv_indev_active();
    if (indev) {
        lv_point_t p;
        lv_indev_get_point(indev, &p);
        if (p.y > SHADE_H) instance().close();
    }
}

void Shade::onBTClick(lv_event_t* e) {
    if (BLEBridge::isInitialized()) {
        BLEBridge::deinit();
        LOG_I(Log::BLE, "BT toggled OFF from shade");
    } else {
        BLEBridge::init();
        LOG_I(Log::BLE, "BT toggled ON from shade");
    }
    instance().updateBTButton();
    App::Manager::instance().systemConfig.set("bluetooth.enabled", BLEBridge::isInitialized());
}

void Shade::onAutoOffClick(lv_event_t* e) {
    auto& sh = instance();
    sh.setAutoOff(!sh.m_autoOff);
}

// ============================================
// Touch blocker
// ============================================

void Shade::onBlockerClick(lv_event_t* e) {
    LOG_D(Log::UI, "Wake tap (blocked)");
    instance().restoreBrightness();
}

void Shade::showBlocker() {
    if (m_blocker) lv_obj_remove_flag(m_blocker, LV_OBJ_FLAG_HIDDEN);
}

void Shade::hideBlocker() {
    if (m_blocker) lv_obj_add_flag(m_blocker, LV_OBJ_FLAG_HIDDEN);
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

// ============================================
// Inactivity tracker
// ============================================

void Shade::restoreBrightness() {
    if (m_inactState == Sleeping) {
        display_wake();
    } else if (m_inactState != Active) {
        display_set_brightness(m_userBrightness);
    }
    m_inactState = Active;
    hideBlocker();
}

void Shade::onInactivityTimer(lv_timer_t* t) {
    auto& sh = instance();
    if (!sh.m_autoOff || sh.m_open) return;

    uint32_t inactS = lv_display_get_inactive_time(lv_display_get_default()) / 1000;

    if (inactS >= (uint32_t)sh.m_sleepTimeout) {
        if (sh.m_inactState != Sleeping) {
            LOG_I(Log::UI, "Inactivity %us — sleep", inactS);
            display_sleep();
            sh.m_inactState = Sleeping;
            sh.showBlocker();
        }
    } else if (inactS >= (uint32_t)sh.m_dimTimeout) {
        if (sh.m_inactState != Dimmed) {
            LOG_D(Log::UI, "Inactivity %us — dim", inactS);
            display_set_brightness(DIM_BRIGHTNESS);
            sh.m_inactState = Dimmed;
            sh.showBlocker();
        }
    } else if (inactS >= (uint32_t)sh.m_nudgeTimeout) {
        if (sh.m_inactState != Nudged) {
            LOG_D(Log::UI, "Inactivity %us — nudge", inactS);
            display_set_brightness(NUDGE_BRIGHTNESS);
            sh.m_inactState = Nudged;
            sh.showBlocker();
        }
    } else {
        sh.restoreBrightness();
    }
}

// ============================================
// Animation helper
// ============================================

void Shade::animY(lv_obj_t* obj, int32_t start, int32_t end, uint32_t ms) {
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_values(&a, start, end);
    lv_anim_set_time(&a, ms);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_exec_cb(&a, [](void* obj, int32_t v) {
        lv_obj_set_y((lv_obj_t*)obj, v);
    });
    lv_anim_start(&a);
}
