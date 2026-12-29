#pragma once

#include <lvgl.h>
#include <ctime>
#include <string_view>
#include "utils/psram_alloc.h"

namespace UI {

// The settings app shares the shade's overlay. It owns its BAX page and
// unfinished edits, never the active app's controls, script or store.
class Settings {
public:
    static Settings& instance();
    void render(lv_obj_t* root);
    bool back();
    void reset();
    bool onDisplayPage() const;
    void updateClock();
    void endCalibration();

private:
    enum class Page { Main, Display, Clock, About, Date, Time, Zone, Calibration };
    struct View;
    P::Ptr<View> view;
    Page page = Page::Main;
    std::tm draft{};
    int zone = 0;
    bool invalid = false;

    const char* pageId() const;
    void navigate(Page target);
    void activate(std::string_view action);
    void changeField(int index, int delta);
    void apply();
    enum class Probe { Idle, Ready, Testing, Answer, Done };
    Probe probe = Probe::Idle;
    lv_timer_t* testTimer = nullptr;
    int lower = 0;
    int upper = 100;
    int sample = 0;
    void buildCalibration();
    void previewMinimum();
    void answer(bool visible);
    void updateCalibration();
    void buildEditor();
    void refreshEditor();
    void buildRows();
    void styleButton(lv_obj_t* button, lv_obj_t* label, const char* id);
    void setValue(const char* id, const char* text);
    bool editing() const;
};

} // namespace UI
