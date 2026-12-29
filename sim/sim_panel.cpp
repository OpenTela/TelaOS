// sim_panel.cpp — virtual display panel: GRAM + touch.
#include "sim_panel.h"

#include "sim_png.h"

#include <algorithm>
#include <cstring>

namespace Sim {

Panel* Panel::s_active = nullptr;

void Panel::setBrightness(uint8_t level) {
    if (s_active && s_active->brightness_ != level) {
        s_active->brightness_ = level;
        s_active->dirty_ = true;
    }
}

void Panel::init(const PanelConfig& cfg) {
    cfg_ = cfg;
    gram_.assign(static_cast<size_t>(pitch()) * cfg.height, 0);
    s_active = this;
    // The window may already have queued Cancel. A color-only change keeps
    // LVGL's pressed widget alive, so a plain Up at (0,0) would click it.
    const bool interrupted = touch_pressed_ || !samples_.empty();
    samples_.clear();
    touch_pressed_ = false;
    touch_x_ = touch_y_ = 0;
    if (interrupted)
        samples_.push_back({0, 0, Phase::Cancel});
    dirty_ = true;
}

std::vector<uint8_t> Panel::probeRedraw(const lv_area_t& area) {
    auto copy = gram_;
    struct Reset {
        std::vector<uint8_t>*& target;
        ~Reset() { target = nullptr; }
    } reset{probe_};
    probe_ = &copy;
    lv_obj_invalidate_area(lv_screen_active(), &area);
    lv_refr_now(nullptr);
    return copy;
}

void Panel::flushCb(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map) {
    Panel* self = s_active;
    const int w = lv_area_get_width(area);
    const auto format = self->cfg_.format;
    const auto bytesPerPixel = lv_color_format_get_size(format);
    const uint32_t src_stride = lv_draw_buf_width_to_stride(w, format);
    const size_t dstStride = self->pitch();
    auto& target = self->probe_ ? *self->probe_ : self->gram_;
    for (int y = area->y1; y <= area->y2; ++y) {
        std::memcpy(&target[y * dstStride + area->x1 * bytesPerPixel], px_map,
                    static_cast<size_t>(w) * bytesPerPixel);
        px_map += src_stride;
    }
    if (self->probe_) {
        lv_display_flush_ready(disp);
        return;
    }
    self->flushes_++;
    self->dirty_ = true;
    const bool last = lv_display_flush_is_last(disp);
    if (last) self->frames_++;
    if (self->watch_) self->watch_(*area, last);
    lv_display_flush_ready(disp);
}

void Panel::touch(int x, int y, bool pressed) {
    const bool wasPressed = touch_pressed_;
    const int oldX = touch_x_, oldY = touch_y_;
    touch_x_ = std::clamp(x, 0, cfg_.width - 1);
    touch_y_ = std::clamp(y, 0, cfg_.height - 1);
    touch_pressed_ = pressed;
    if (!pressed && !wasPressed)
        return;
    if (samples_.size() >= 128) {
        samples_.clear();
        samples_.push_back({oldX, oldY, Phase::Cancel});
    }
    if (wasPressed && (oldX != touch_x_ || oldY != touch_y_)) {
        // A release can carry the last motion. Preserve the start of even a
        // fast drag but coalesce intermediate trackpad samples between reads.
        const bool sameMove = !samples_.empty() && samples_.back().phase == Phase::Move;
        if (sameMove)
            samples_.pop_back();
        samples_.push_back({touch_x_, touch_y_, Phase::Move});
    }
    if (wasPressed != pressed)
        samples_.push_back({touch_x_, touch_y_, pressed ? Phase::Down : Phase::Up});
}

void Panel::cancelTouch() {
    if (touch_pressed_)
        samples_.push_back({touch_x_, touch_y_, Phase::Cancel});
    touch_pressed_ = false;
}

void Panel::touchReadCb(lv_indev_t* indev, lv_indev_data_t* data) {
    Panel* self = s_active;
    Sample sample{self->touch_x_, self->touch_y_, self->touch_pressed_ ? Phase::Move : Phase::Up};
    if (!self->samples_.empty()) {
        sample = self->samples_.front();
        self->samples_.pop_front();
    }
    if (sample.phase == Phase::Cancel)
        lv_indev_wait_release(indev);
    data->point = {sample.x, sample.y};
    const bool pressed = sample.phase == Phase::Down || sample.phase == Phase::Move;
    data->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    // Drain a complete gesture, then let loop() dispatch its script callbacks.
    // CallQueue deduplicates identical calls within a single firmware turn.
    data->continue_reading = pressed && !self->samples_.empty();
}

bool Panel::takeDirty() {
    const bool d = dirty_;
    dirty_ = false;
    return d;
}

bool Panel::savePng(const std::filesystem::path& path) const {
    const auto pixels = static_cast<size_t>(cfg_.width) * cfg_.height;
    std::vector<uint8_t> rgb(pixels * 3);
#ifdef TELA_SUPPORT_32BPP
    if (cfg_.format == LV_COLOR_FORMAT_XRGB8888) {
        for (size_t i = 0; i < pixels; ++i) {
            rgb[i * 3 + 0] = gram_[i * 4 + 2];
            rgb[i * 3 + 1] = gram_[i * 4 + 1];
            rgb[i * 3 + 2] = gram_[i * 4 + 0];
        }
        return writePng(path, cfg_.width, cfg_.height, rgb.data());
    }
#endif
    for (size_t i = 0; i < pixels; ++i) {
        uint16_t c;
        std::memcpy(&c, &gram_[i * 2], sizeof(c));
        const uint8_t r5 = c >> 11, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
        rgb[i * 3 + 0] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
        rgb[i * 3 + 1] = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
        rgb[i * 3 + 2] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
    }
    return writePng(path, cfg_.width, cfg_.height, rgb.data());
}

}  // namespace Sim
