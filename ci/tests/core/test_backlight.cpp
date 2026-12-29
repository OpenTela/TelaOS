#include "hal/device.h"
#include "hal/boards/esp4848s040/esp4848s040_config.h"
#include <cassert>
#include <cstdio>

namespace {
constexpr unsigned period = 1u << BACKLIGHT_PWM_BITS;

class Panel final : public Device {
public:
    explicit Panel(uint8_t floor = 0) : Device(floor) {}
    bool initPanel() override { return true; }
    bool initTouch() override { return true; }
    void setBrightness(uint8_t) override {}
    lv_display_flush_cb_t getFlushCallback() override { return nullptr; }
    lv_indev_read_cb_t getTouchCallback() override { return nullptr; }
    unsigned duty(uint8_t value) const { return backlightDuty(value, period); }
};
}

int main() {
    Panel other;
    Panel panel(BACKLIGHT_MIN_DUTY_PERCENT);
    assert(other.backlightFloor() == 0);
    assert(panel.backlightFloor() == 7);
    assert(panel.duty(0) == 0 && panel.duty(255) == period);
    assert(panel.duty(1) * 100 >= 7 * period);
    for (unsigned level = 1; level <= 255; ++level)
        assert(panel.duty(level) >= panel.duty(level - 1));

    panel.setBacklightFloor(4);
    assert(panel.backlightFloor() == 4);
    panel.beginBacklightProbe();
    assert(panel.duty(128) == other.duty(128));
    panel.setBacklightFloor(12);
    assert(panel.backlightFloor() == 12);
    for (int value : {0, -1, 101}) {
        panel.setBacklightFloor(value);
        assert(panel.backlightFloor() == BACKLIGHT_MIN_DUTY_PERCENT);
    }
    assert(other.backlightFloor() == 0);
    std::puts("Backlight defaults and panel calibration OK");
}
