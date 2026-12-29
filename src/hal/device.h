#pragma once
/**
 * Device — Hardware Abstraction Layer
 *
 * Abstract base class for board-specific hardware.
 * Each board implements this interface in hal/boards/<board_name>/
 *
 * Design:
 *   - Compile-time constants (#define) live in board_config.h
 *   - Runtime behavior (init, callbacks) live in Device subclass
 *   - Hot-path callbacks (flush, touch) are raw C function pointers —
 *     registered once, called by LVGL directly, zero vtable overhead
 */

#include <lvgl.h>

#define TELA_DEVICE_BACKLIGHT_CALIBRATION 1

namespace Audio { class Output; }

class Device {
public:
    virtual ~Device() = default;

    // ---- One-time initialization (called during display_init) ----
    virtual bool initPanel() = 0;
    virtual bool initTouch() = 0;
    // Some boards only switch the backlight on and off.
    virtual bool canDimBacklight() const { return false; }
    // A saved panel calibration overrides the board default. Zero means no calibration.
    void setBacklightFloor(int percent) {
        m_floorPercent = percent > 0 && percent <= 100 ? percent : m_defaultFloor;
    }
    unsigned backlightFloor() const { return m_floorPercent; }
    // Calibration must be able to probe below both the stored and factory minimum.
    void beginBacklightProbe() { m_floorPercent = 0; }
    virtual void setBrightness(uint8_t level) = 0;  // 0=off, 255=max

    // ---- Optional storage (default: board has no SD card) ----
    virtual bool mountSdCard() { return false; }
    virtual Audio::Output* audioOutput() { return nullptr; }

    // ---- Optional power (default: the board does not light-sleep) ----
    // Light sleep for at most `ms`, or until a touch wakes the chip: false if the board cannot,
    // and the caller waits as usual. Called with the display asleep (Power::rest)
    virtual bool lightSleep(uint32_t ms) { (void)ms; return false; }

    // ---- Callback providers (called once, result stored by LVGL) ----
    virtual lv_display_flush_cb_t  getFlushCallback() = 0;
    virtual lv_indev_read_cb_t     getTouchCallback() = 0;

    // ---- Singleton ----
    static Device& inst();

protected:
    explicit Device(uint8_t defaultFloor = 0)
        : m_defaultFloor(defaultFloor), m_floorPercent(defaultFloor) {}

    // The logical scale and the PWM resolution are independent. Only sleep requests zero.
    unsigned backlightDuty(uint8_t level, unsigned full) const {
        if (level == 0)
            return 0;
        const unsigned minimum = (full * m_floorPercent + 99) / 100;
        return minimum + (level * (full - minimum) + 127) / 255;
    }

private:
    const uint8_t m_defaultFloor;
    uint8_t m_floorPercent;
};
