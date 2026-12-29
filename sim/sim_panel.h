// sim_panel.h — virtual display panel of the watch, with its touch controller.
//
// The firmware's display HAL creates the LVGL display and takes flushCb / touchReadCb from
// its Device (sim_tela_device.cpp). The panel keeps what was flushed:
//  - the final image in the display's pixel format: screenshots and SDL read it
//  - single-point touch controller
#pragma once

#include "lvgl.h"

#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <vector>

namespace Sim {

struct PanelConfig {
    int width = 480;  // esp4848s040
    int height = 480;
    lv_color_format_t format = LV_COLOR_FORMAT_RGB565;
};

constexpr lv_color_format_t panelFormat(int colorBits, bool desktop) {
#ifdef TELA_SUPPORT_32BPP
    if (colorBits == 32 || (colorBits == 0 && desktop))
        return LV_COLOR_FORMAT_XRGB8888;
#else
    (void)colorBits;
    (void)desktop;
#endif
    return LV_COLOR_FORMAT_RGB565;
}

class Panel {
public:
    void init(const PanelConfig& cfg);

    static void flushCb(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map);
    static void touchReadCb(lv_indev_t* indev, lv_indev_data_t* data);

    static void setBrightness(uint8_t level);
    uint8_t brightness() const { return brightness_; }
    int width() const { return cfg_.width; }
    int height() const { return cfg_.height; }
    PanelConfig config() const { return cfg_; }
    int colorBits() const { return lv_color_format_get_bpp(cfg_.format); }
    int pitch() const { return cfg_.width * lv_color_format_get_size(cfg_.format); }
    const uint8_t* gram() const { return gram_.data(); }

    // Keep press/release edges even when several arrive in one LVGL read period.
    void touch(int x, int y, bool pressed);
    void cancelTouch();
    bool touchPressed() const { return touch_pressed_; }
    bool releasePending() const { return !touch_pressed_ && !samples_.empty(); }
    int touchX() const { return touch_x_; }
    int touchY() const { return touch_y_; }

    uint32_t frames() const { return frames_; }    // completed refreshes
    uint32_t flushes() const { return flushes_; }  // flush calls (partial areas)
    bool takeDirty();                              // GRAM changed since last call?

    // While set, called on every flush: the area, and whether it is the last of a refresh
    using FlushWatch = std::function<void(const lv_area_t& area, bool last)>;
    void watchFlushes(FlushWatch watch) { watch_ = std::move(watch); }

    // Redirect a diagnostic repaint away from GRAM and the frame counters.
    std::vector<uint8_t> probeRedraw(const lv_area_t& area);
    bool savePng(const std::filesystem::path& path) const;

private:
    static Panel* s_active;  // one panel per process, like one screen per watch

    PanelConfig cfg_;
    std::vector<uint8_t> gram_;
    std::vector<uint8_t>* probe_ = nullptr;
    int touch_x_ = 0;
    int touch_y_ = 0;
    bool touch_pressed_ = false;
    enum class Phase { Down, Move, Up, Cancel };
    struct Sample { int x, y; Phase phase; };
    std::deque<Sample> samples_;
    uint32_t frames_ = 0;
    uint32_t flushes_ = 0;
    uint8_t brightness_ = 255;
    bool dirty_ = true;
    FlushWatch watch_;
};

}  // namespace Sim
