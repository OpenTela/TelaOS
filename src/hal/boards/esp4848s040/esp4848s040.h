#pragma once
/**
 * Esp4848S040 — Device implementation
 *
 * ESP32-S3 + ST7701 (RGB panel) + GT911 (capacitive touch)
 * 4.0" IPS 480x480
 */

#include "hal/boards/esp4848s040/esp4848s040_config.h"
#include "hal/device.h"
#if TELA_AUDIO_RECORDER
#include <atomic>
#include <mutex>
#endif

class Esp4848S040 : public Device {
public:
    Esp4848S040() : Device(BACKLIGHT_MIN_DUTY_PERCENT) {}

    bool initPanel() override;
    bool initTouch() override;
    bool canDimBacklight() const override { return true; }
    void setBrightness(uint8_t level) override;

    bool mountSdCard() override;
#if TELA_AUDIO_NS4168 || TELA_AUDIO_RECORDER
    Audio::Output* audioOutput() override;
#endif
#if TELA_AUDIO_RECORDER
    unsigned setPanelTone(unsigned hz, bool sequence = false);
    bool tunePanelSequence(unsigned hz);
    unsigned panelHz() const { return measuredHz_.load(); }
#endif

    lv_display_flush_cb_t  getFlushCallback() override;
    lv_indev_read_cb_t     getTouchCallback() override;

private:
    void applyBrightness(uint8_t level);
    bool pwmAttached_ = false;
#if TELA_AUDIO_RECORDER
    void stopPanelTone();
    bool tunePanel(unsigned hz);
    std::mutex panelLock_;
    std::atomic<unsigned> measuredHz_{0};
    unsigned sequenceLimit_ = 0;
    uint8_t brightness_ = 0;
    bool toneInterrupted_ = false;
    unsigned toneHz_ = 0;
#endif
};
