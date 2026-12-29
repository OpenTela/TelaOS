#pragma once
// System quick settings and inactivity management.
#include <lvgl.h>
#include <cstdint>

namespace UI { class Settings; }

class Shade {
    friend class UI::Settings;
public:
    static Shade& instance();
    
    void init();
    void applyConfig();
    void open();
    void close();
    void back();
    void relayout();
    bool isOpen() const { return m_open; }
    
    void setAutoOff(bool enabled);
    bool autoOffEnabled() const { return m_autoOff; }

    // The screen on, as a touch would turn it on, without the touch
    void wake();
    // A BLE pairing's code over everything, the screen on; until hideCode()
    void showCode(uint32_t code);
    void hideCode();

private:
    Shade() = default;
    
    struct Tile {
        lv_obj_t* box = nullptr;
        lv_obj_t* status = nullptr;
        void update(bool enabled, const char* value);
    };

    struct Layout;
    enum class Page { Controls, SleepDelay, Settings };
    Page m_page = Page::Controls;

    void createUI();
    void show(Page page);
    void buildControls(const Layout& layout);
    void buildBrightness(const Layout& layout, int top);
    void buildDisplaySlider();
    void buildSleepChoices(const Layout& layout);
    void chooseSleepDelay(int seconds);
    void animate();
    void updateBTButton();
    void updateAutoOffButton();
    void previewBrightness(int percent);
    void saveBrightness();
    void restoreBrightness();

    static void onBlockerClick(lv_event_t* e);
    static void onBTClick(lv_event_t* e);
    static void onAutoOffClick(lv_event_t* e);
    static void onSleepOptions(lv_event_t* e);
    static void onChooseDelay(lv_event_t* e);
    static void onInactivityTimer(lv_timer_t* t);
    static void onBrightness(lv_event_t* e);

    enum InactState { Active, Nudged, Dimmed, Sleeping };
    
    // Config
    int      m_nudgeTimeout = 30;
    int      m_dimTimeout   = 45;
    int      m_sleepTimeout = 60;
    
    // State
    bool     m_initialized = false;
    bool     m_open        = false;
    bool     m_autoOff     = true;
    bool     m_gradualDim = true;
    uint8_t  m_userBrightness = 255;
    InactState m_inactState = Active;
    
    // LVGL objects
    lv_obj_t*   m_scrim      = nullptr;
    lv_obj_t*   m_panel      = nullptr;
    Tile m_bluetooth;
    Tile m_sleep;
    lv_obj_t*   m_percentage = nullptr;
    int m_height = 0;
    bool m_brightnessChanged = false;
    lv_obj_t*   m_blocker    = nullptr;
    lv_obj_t*   m_code       = nullptr;  // the pairing code: a panel
    lv_obj_t*   m_codeDigits = nullptr;
    lv_timer_t* m_inactTimer = nullptr;
};
